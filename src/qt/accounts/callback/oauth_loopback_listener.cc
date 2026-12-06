// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/callback/oauth_loopback_listener.h"

#include <QElapsedTimer>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

#include "qt/accounts/callback/exclusive_loopback_internal.h"
namespace narcissus::qt::accounts {
namespace {
bool Valid(const LoopbackLimits& l) {
  return l.lifetime_ms > 0 && l.lifetime_ms <= 300000 && l.idle_ms > 0 &&
         l.idle_ms <= 2000 && l.connection_ms > 0 && l.connection_ms <= 5000 &&
         l.request_bytes > 0 && l.request_bytes <= 16384 && l.connections > 0 &&
         l.connections <= 4 && l.accepted_connections > 0 &&
         l.accepted_connections <= 32;
}
// No QTcpServer pending queue: accepted descriptors are bounded synchronously.
class LoopbackServer final : public QTcpServer {
 public:
  using QTcpServer::QTcpServer;
  std::function<void(qintptr)> accept;

 protected:
  void incomingConnection(qintptr descriptor) override { accept(descriptor); }
};
QByteArray Response(bool ok) {
  // Same fixed text for all errors, never reflect path, state, code or
  // provider.
  const QByteArray body =
      ok ? "Sign-in callback received. You may close this page.\n"
         : "Callback rejected. You may close this page.\n";
  return (ok ? QByteArray("HTTP/1.1 200 OK\r\n")
             : QByteArray("HTTP/1.1 400 Bad Request\r\n")) +
         "Content-Type: text/plain; charset=utf-8\r\nCache-Control: "
         "no-store\r\n"
         "Pragma: no-cache\r\nX-Content-Type-Options: nosniff\r\n"
         "Content-Security-Policy: default-src 'none'; frame-ancestors "
         "'none'\r\n"
         "Connection: close\r\nContent-Length: " +
         QByteArray::number(body.size()) + "\r\n\r\n" + body;
}
}  // namespace
class OAuthLoopbackListener::Impl {
 public:
  explicit Impl(OAuthLoopbackListener& owner) : owner_(owner) {
    for (auto* server : {&v4_, &v6_}) {
      server->setParent(&owner_);
      server->setProxy(QNetworkProxy::NoProxy);
      server->setMaxPendingConnections(1);
      server->setListenBacklogSize(4);
      server->accept = [this](qintptr descriptor) { Accept(descriptor); };
    }
    tick_.setParent(&owner_);
    tick_.setTimerType(Qt::PreciseTimer);
    QObject::connect(&tick_, &QTimer::timeout, &owner_, [this] { Tick(); });
  }
  ~Impl() { Shutdown(); }
  Result<OAuthLoopbackStart> Start(MicrosoftConfig config,
                                   const LoopbackLimits& limits) {
    if (QThread::currentThread() != owner_.thread() || started_ ||
        !ValidMicrosoftConfig(config))
      return {{}, {ErrorCode::kInvalidConfig, Stage::kOAuth}};
    if (!Valid(limits)) return {{}, {ErrorCode::kBounds, Stage::kOAuth}};
    limits_ = limits;
    const auto requested = static_cast<quint16>(config.redirect_uri.port(0));
    // No single-stack fallback: an alternate localhost family must not be
    // available for a different process to intercept a browser callback.
    if (!internal::ListenExclusiveLoopback(v4_, false, requested))
      return {{}, {ErrorCode::kTransport, Stage::kOAuth}};
    port_ = v4_.serverPort();
    if (!internal::ListenExclusiveLoopback(v6_, true, port_)) {
      v4_.close();
      v6_.close();
      port_ = 0;
      return {{}, {ErrorCode::kTransport, Stage::kOAuth}};
    }
    // Preserve explicit registered URI; fill only an omitted runtime port.
    if (config.redirect_uri.port() == -1) config.redirect_uri.setPort(port_);
    const auto now = QDateTime::currentDateTimeUtc();
    auto begin = OAuthSession::Begin(config, now);
    if (!begin) {
      Shutdown();
      return {{}, begin.error};
    }
    session_ = std::move(begin.value);
    auto url = session_.AuthorizationUrl(now);
    if (!url) {
      Shutdown();
      return {{}, url.error};
    }
    started_ = true;
    elapsed_.start();
    tick_.start(10);
    return {{std::move(config), std::move(url.value)}, {}};
  }
  void Drop(QTcpSocket* socket) {
    for (auto it = connections_.begin(); it != connections_.end(); ++it) {
      if (it->socket != socket) continue;
      it->request.fill('\0');
      QObject::disconnect(socket, nullptr, &owner_, nullptr);
      socket->abort();
      socket->deleteLater();
      connections_.erase(it);
      return;
    }
  }
  void Shutdown() {
    tick_.stop();
    v4_.close();
    v6_.close();
    while (!connections_.empty()) Drop(connections_.back().socket);
    session_.Cancel();
  }
  void Finish(AccountError error) {
    if (!started_ || done_) return;
    done_ = true;
    error_ = error;
    Shutdown();  // Release listeners/sockets BEFORE notifying user code.
    emit owner_.Finished();
  }
  bool Expired() const { return elapsed_.elapsed() >= limits_.lifetime_ms; }
  void Accept(qintptr descriptor) {
    // Count every descriptor already accepted by the server, BEFORE adoption
    // or active-cap/peer rejection. Saturate at one over-budget marker so
    // repeated rejected attempts cannot overflow the counter or reopen budget.
    accepted_ = std::min(accepted_ + 1, limits_.accepted_connections + 1);
    auto* socket = new QTcpSocket(&owner_);
    socket->setProxy(QNetworkProxy::NoProxy);
    socket->setReadBufferSize(limits_.request_bytes + 1);
    if (!socket->setSocketDescriptor(descriptor)) {
      socket->deleteLater();
      return;
    }
    if (!started_ || done_ || Expired() ||
        connections_.size() >= static_cast<size_t>(limits_.connections) ||
        accepted_ > limits_.accepted_connections ||
        !socket->peerAddress().isLoopback()) {
      socket->abort();
      socket->deleteLater();
      if (started_ && !done_ && Expired())
        Finish({ErrorCode::kExpired, Stage::kOAuth});
      return;
    }
    const auto now = elapsed_.elapsed();
    connections_.push_back({socket, {}, now, now});
    QObject::connect(socket, &QTcpSocket::readyRead, &owner_,
                     [this, socket] { Read(socket); });
    QObject::connect(socket, &QTcpSocket::disconnected, &owner_,
                     [this, socket] { Drop(socket); });
    QObject::connect(
        socket, &QTcpSocket::errorOccurred, &owner_,
        [this, socket](QAbstractSocket::SocketError) { Drop(socket); });
    if (socket->bytesAvailable()) Read(socket);
  }
  void Reject(QTcpSocket* socket) {
    socket->write(Response(false));
    socket->flush();
    Drop(socket);
  }
  void Read(QTcpSocket* socket) {
    if (done_) return;
    if (Expired()) {
      Finish({ErrorCode::kExpired, Stage::kOAuth});
      return;
    }
    for (auto& c : connections_) {
      if (c.socket != socket) continue;
      if (elapsed_.elapsed() - c.last >= limits_.idle_ms ||
          elapsed_.elapsed() - c.start >= limits_.connection_ms) {
        Reject(socket);
        return;
      }
      while (socket->bytesAvailable()) {
        auto bytes = socket->read(std::min<qint64>(
            4096, limits_.request_bytes + 1 - c.request.size()));
        if (bytes.isEmpty()) {
          Drop(socket);
          return;
        }
        c.request.append(bytes);
        bytes.fill('\0');
        c.last = elapsed_.elapsed();
        if (c.request.size() > limits_.request_bytes) {
          Reject(socket);
          return;
        }
      }
      const auto end = c.request.indexOf("\r\n\r\n");
      if (end < 0) return;
      // Pure parser checks exact end, all headers, state and socket-supplied
      // peer.
      auto result = session_.ConsumeCallback(c.request, socket->peerAddress(),
                                             QDateTime::currentDateTimeUtc());
      c.request.fill('\0');
      c.request.clear();
      if (!result && session_.pending()) {
        Reject(socket);
        return;
      }
      if (result) grant_.emplace(std::move(result.value));
      socket->write(Response(static_cast<bool>(result)));
      socket->flush();
      // Best-effort tiny response; never wait for the browser to drain. Abort
      // accepted sockets immediately so the owned port is released at terminal.
      Finish(result.error);
      return;
    }
  }
  void Tick() {
    if (Expired()) {
      Finish({ErrorCode::kExpired, Stage::kOAuth});
      return;
    }
    std::vector<QTcpSocket*> expired;
    const auto now = elapsed_.elapsed();
    for (const auto& c : connections_)
      if (now - c.last >= limits_.idle_ms ||
          now - c.start >= limits_.connection_ms)
        expired.push_back(c.socket);
    for (auto* socket : expired) Reject(socket);
  }
  struct Connection {
    QTcpSocket* socket;
    QByteArray request;
    qint64 start, last;
  };
  OAuthLoopbackListener& owner_;
  LoopbackServer v4_, v6_;
  QTimer tick_;
  QElapsedTimer elapsed_;
  OAuthSession session_;
  LoopbackLimits limits_;
  std::vector<Connection> connections_;
  std::optional<OAuthGrant> grant_;
  AccountError error_;
  quint16 port_ = 0;
  int accepted_ = 0;
  bool started_ = false, done_ = false;
};
OAuthLoopbackListener::OAuthLoopbackListener(QObject* parent)
    : QObject(parent), impl_(std::make_unique<Impl>(*this)) {}
OAuthLoopbackListener::~OAuthLoopbackListener() {
  impl_->Finish({ErrorCode::kCanceled, Stage::kOAuth});
}
Result<OAuthLoopbackStart> OAuthLoopbackListener::Start(
    MicrosoftConfig config, const LoopbackLimits& limits) {
  return impl_->Start(std::move(config), limits);
}
void OAuthLoopbackListener::Cancel() {
  if (QThread::currentThread() == thread())
    impl_->Finish({ErrorCode::kCanceled, Stage::kOAuth});
}
bool OAuthLoopbackListener::listening() const {
  return impl_->v4_.isListening() && impl_->v6_.isListening();
}
bool OAuthLoopbackListener::finished() const { return impl_->done_; }
quint16 OAuthLoopbackListener::port() const { return impl_->port_; }
AccountError OAuthLoopbackListener::error() const { return impl_->error_; }
std::optional<OAuthGrant> OAuthLoopbackListener::TakeGrant() {
  if (QThread::currentThread() != thread() || !impl_->done_ || impl_->error_)
    return std::nullopt;
  return std::exchange(impl_->grant_, std::nullopt);
}
}  // namespace narcissus::qt::accounts
