// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/network/network_io_internal.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QHostInfo>
#include <QNetworkProxy>
#include <QSslCertificate>
#include <QSslCipher>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QThread>
#include <QTimer>
#include <algorithm>

#include "qt/accounts/network/address_policy_internal.h"
#include "qt/accounts/network/http_response_internal.h"
namespace narcissus::qt::accounts::internal {
IoBudget::IoBudget(MonotonicTime& time, const Cancellation& cancel,
                   int total_ms)
    : time_(time),
      cancel_(cancel),
      start_(time.Milliseconds()),
      last_(start_),
      total_(total_ms) {}
NetworkFailure IoBudget::Check() const {
  if (cancel_.canceled()) return NetworkFailure::kCanceled;
  const auto now = time_.Milliseconds();
  if (now - start_ >= total_) return NetworkFailure::kDeadline;
  if (now - last_ >= 5000) return NetworkFailure::kIdle;
  return NetworkFailure::kNone;
}
int IoBudget::Slice() const {
  return static_cast<int>(std::clamp<qint64>(
      std::min(start_ + total_, last_ + 5000) - time_.Milliseconds(), 1, 10));
}
void IoBudget::Progress() { last_ = time_.Milliseconds(); }
NetworkFailure AwaitSocketPhase(QAbstractSocket& socket, SocketPhase phase,
                                IoBudget& budget) {
  if (QThread::currentThread() != socket.thread())
    return NetworkFailure::kWrongThread;
  auto* ssl = qobject_cast<QSslSocket*>(&socket);
  if (phase == SocketPhase::kEncrypted && !ssl) return NetworkFailure::kTls;
  QEventLoop loop;
  NetworkFailure failure = NetworkFailure::kNone;
  bool done = false;
  const auto failed_phase = phase == SocketPhase::kConnected
                                ? NetworkFailure::kIo
                                : NetworkFailure::kTls;
  const auto check = [&] {
    if (done) return;
    if (auto f = budget.Check(); f != NetworkFailure::kNone)
      failure = f;
    else if ((phase == SocketPhase::kConnected &&
              socket.state() == QAbstractSocket::ConnectedState) ||
             (phase == SocketPhase::kEncrypted && ssl->isEncrypted())) {
      done = true;
      budget.Progress();
      loop.quit();
      return;
    } else if (socket.state() == QAbstractSocket::UnconnectedState ||
               socket.state() == QAbstractSocket::ClosingState)
      failure = failed_phase;
    if (failure != NetworkFailure::kNone) {
      done = true;
      loop.quit();
    }
  };
  QObject::connect(&socket, &QAbstractSocket::connected, &loop, check);
  QObject::connect(&socket, &QAbstractSocket::stateChanged, &loop, check);
  QObject::connect(&socket, &QAbstractSocket::errorOccurred, &loop,
                   [&](QAbstractSocket::SocketError) {
                     if (done) return;
                     failure = budget.Check();
                     if (failure == NetworkFailure::kNone)
                       failure = failed_phase;
                     done = true;
                     loop.quit();
                   });
  if (ssl) QObject::connect(ssl, &QSslSocket::encrypted, &loop, check);
  QTimer tick;
  tick.setTimerType(Qt::PreciseTimer);
  QObject::connect(&tick, &QTimer::timeout, &loop, check);
  check();
  if (!done) {
    tick.start(budget.Slice());
    loop.exec();
  }
  if (!done) failure = failed_phase;
  if (auto f = budget.Check(); f != NetworkFailure::kNone) failure = f;
  if (failure != NetworkFailure::kNone) socket.abort();
  return failure;
}
namespace {
class NativeDns final : public AccountDns {
 public:
  DnsResult Resolve(const QString& host, IoBudget& budget) override {
    if (auto f = budget.Check(); f != NetworkFailure::kNone) return {{}, f};
    QEventLoop loop;
    DnsResult result;
    bool done = false;
    // Context lifetime prevents canceled asynchronous lookups calling our
    // stack.
    const int id =
        QHostInfo::lookupHost(host, &loop, [&](const QHostInfo& info) {
          done = true;
          result.addresses = info.addresses();
          if (info.error() != QHostInfo::NoError)
            result.failure = NetworkFailure::kDns;
          loop.quit();
        });
    QTimer tick;
    tick.setTimerType(Qt::PreciseTimer);
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
      if (auto f = budget.Check(); f != NetworkFailure::kNone) {
        result.failure = f;
        loop.quit();
      }
    });
    tick.start(budget.Slice());
    loop.exec();
    if (!done) QHostInfo::abortHostLookup(id);
    if (auto f = budget.Check(); f != NetworkFailure::kNone) result.failure = f;
    return result;
  }
};
class NativeChannel final : public AccountChannel {
 public:
  NetworkFailure Encrypt(const QHostAddress& pinned, quint16 port,
                         const QString& peer_name, IoBudget& budget) override {
    if (auto f = budget.Check(); f != NetworkFailure::kNone) return f;
    // Schannel performs synchronous chain/revocation fetches and has ambient
    // default-credential environment switches. Never alter the global backend
    // or silently fall back; only the audited OpenSSL backend is supported.
    if (!QSslSocket::supportsSsl() || QSslSocket::activeBackend() != "openssl")
      return NetworkFailure::kTls;
    socket_.setProxy(QNetworkProxy::NoProxy);
    socket_.setReadBufferSize(4096);
    // Do not inherit application-default TLS certs, private keys, backend
    // options, session tickets, ALPN or weakened trust/verification settings.
    QSslConfiguration tls;
    tls.setCaCertificates(QSslConfiguration::systemCaCertificates());
    tls.setProtocol(QSsl::TlsV1_2OrLater);
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls.setPeerVerifyDepth(8);
    tls.setLocalCertificateChain({});
    tls.setPrivateKey(QSslKey());
    tls.setAllowedNextProtocols({QSslConfiguration::NextProtocolHttp1_1});
    tls.setSslOption(QSsl::SslOptionDisableCompression, true);
    tls.setSslOption(QSsl::SslOptionDisableServerNameIndication, false);
    tls.setSslOption(QSsl::SslOptionDisableLegacyRenegotiation, true);
    tls.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
    tls.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
    tls.setSslOption(QSsl::SslOptionDisableSessionPersistence, true);
    tls.setHandshakeMustInterruptOnError(true);
    tls.setMissingCertificateIsFatal(true);
    QList<QSslCipher> ciphers;
    for (const auto& cipher : QSslConfiguration::supportedCiphers())
      if (cipher.usedBits() >= 128 &&
          !cipher.name().contains("PSK", Qt::CaseInsensitive) &&
          !cipher.name().contains("anon", Qt::CaseInsensitive))
        ciphers.append(cipher);
    if (ciphers.isEmpty()) return NetworkFailure::kTls;
    tls.setCiphers(ciphers);
    socket_.setSslConfiguration(tls);
    // OpenSSL Qt on Windows may fetch missing issuer/root certificates via
    // WinCrypt even with an explicit CA list. Abort BEFORE its AIA fetch path:
    // Qt checks socket state after every early peerVerifyError notification.
    QObject::connect(
        &socket_, &QSslSocket::peerVerifyError, &socket_,
        [&](const QSslError&) {
          tls_failed_ = true;
          socket_.abort();
        },
        Qt::DirectConnection);
    QObject::connect(&socket_, &QSslSocket::sslErrors, &socket_,
                     [&](const QList<QSslError>&) { tls_failed_ = true; });
    QObject::connect(&socket_, &QSslSocket::handshakeInterruptedOnError,
                     &socket_, [&](const QSslError&) { tls_failed_ = true; });
    QObject::connect(
        &socket_, &QSslSocket::alertReceived, &socket_,
        [&](QSsl::AlertLevel level, QSsl::AlertType type, const QString&) {
          if (type == QSsl::AlertType::CloseNotify)
            clean_eof_ = true;
          else if (level == QSsl::AlertLevel::Fatal)
            tls_failed_ = true;
        });
    if (auto f = budget.Check(); f != NetworkFailure::kNone) return f;
    // Qt's sslPeerName supplies certificate verification AND backend SNI.
    // The TCP destination is already numeric: no second hostname lookup.
    socket_.connectToHostEncrypted(pinned.toString(), port, peer_name,
                                   QIODevice::ReadWrite, pinned.protocol());
    // A short waitForEncrypted while TCP is ConnectingState internally calls
    // destructive waitForConnected. Signals keep the ONE numeric attempt alive
    // across ticks; only a real error or our shared IO budget aborts it.
    if (auto f = AwaitSocketPhase(socket_, SocketPhase::kConnected, budget);
        f != NetworkFailure::kNone)
      return tls_failed_ && f == NetworkFailure::kIo ? NetworkFailure::kTls : f;
    if (auto f = AwaitSocketPhase(socket_, SocketPhase::kEncrypted, budget);
        f != NetworkFailure::kNone)
      return f;
    if (auto f = budget.Check(); f != NetworkFailure::kNone) return f;
    const auto protocol = socket_.sessionProtocol();
    const auto alpn = socket_.sslConfiguration().nextNegotiatedProtocol();
    if (tls_failed_ || !socket_.sslHandshakeErrors().isEmpty() ||
        socket_.peerAddress() != pinned ||
        socket_.peerVerifyName() != peer_name ||
        socket_.peerCertificate().isNull() ||
        (protocol != QSsl::TlsV1_2 && protocol != QSsl::TlsV1_3) ||
        (!alpn.isEmpty() && alpn != QSslConfiguration::NextProtocolHttp1_1))
      return NetworkFailure::kTls;
    verified_ = true;
    return NetworkFailure::kNone;
  }
  NetworkFailure Write(QByteArrayView bytes, IoBudget& budget) override {
    if (!verified_ || !socket_.isEncrypted()) return NetworkFailure::kTls;
    qsizetype offset = 0;
    while (offset < bytes.size()) {
      if (auto f = budget.Check(); f != NetworkFailure::kNone) return f;
      const auto count =
          socket_.write(bytes.data() + offset,
                        std::min<qsizetype>(4096, bytes.size() - offset));
      if (count <= 0) return NetworkFailure::kIo;
      offset += count;
      socket_.flush();
      qint64 previous =
          socket_.bytesToWrite() + socket_.encryptedBytesToWrite();
      while (socket_.bytesToWrite() || socket_.encryptedBytesToWrite()) {
        if (auto f = budget.Check(); f != NetworkFailure::kNone) return f;
        if (socket_.state() != QAbstractSocket::ConnectedState || tls_failed_)
          return NetworkFailure::kIo;
        socket_.waitForBytesWritten(budget.Slice());
        const auto pending =
            socket_.bytesToWrite() + socket_.encryptedBytesToWrite();
        if (pending < previous) budget.Progress();
        previous = pending;
      }
      if (auto f = budget.Check(); f != NetworkFailure::kNone) return f;
      budget.Progress();
    }
    return budget.Check();
  }
  ChannelRead Read(IoBudget& budget) override {
    while (true) {
      if (auto f = budget.Check(); f != NetworkFailure::kNone)
        return {{}, false, f};
      if (tls_failed_) return {{}, false, NetworkFailure::kTls};
      if (socket_.bytesAvailable()) {
        auto bytes = socket_.read(4096);
        if (auto f = budget.Check(); f != NetworkFailure::kNone) {
          bytes.fill('\0');
          return {{}, false, f};
        }
        if (bytes.isEmpty()) return {{}, false, NetworkFailure::kIo};
        budget.Progress();
        return {std::move(bytes), false, NetworkFailure::kNone};
      }
      if (socket_.state() == QAbstractSocket::UnconnectedState) {
        // TLS/backend errors are not usable close-delimited EOF.
        if (socket_.error() != QAbstractSocket::RemoteHostClosedError)
          return {{}, false, NetworkFailure::kIo};
        // Close-delimited responses require authenticated TLS close_notify.
        // Backends without alert reporting fail closed for this framing mode.
        if (!clean_eof_) return {{}, false, NetworkFailure::kTruncated};
        return {{}, true, NetworkFailure::kNone};
      }
      socket_.waitForReadyRead(budget.Slice());
      if (socket_.error() != QAbstractSocket::SocketTimeoutError &&
          socket_.error() != QAbstractSocket::UnknownSocketError &&
          socket_.error() != QAbstractSocket::RemoteHostClosedError &&
          socket_.state() == QAbstractSocket::UnconnectedState)
        return {{}, false, NetworkFailure::kIo};
    }
  }
  void Abort() override { socket_.abort(); }

 private:
  QSslSocket socket_;
  bool tls_failed_ = false, verified_ = false, clean_eof_ = false;
};
SecureTransportResult Failure(const TransportRequest& r, NetworkFailure f) {
  ErrorCode code = ErrorCode::kTransport;
  switch (f) {
    case NetworkFailure::kCanceled:
      code = ErrorCode::kCanceled;
      break;
    case NetworkFailure::kDeadline:
    case NetworkFailure::kIdle:
      code = ErrorCode::kExpired;
      break;
    case NetworkFailure::kRedirect:
      code = ErrorCode::kRedirect;
      break;
    case NetworkFailure::kMalformed:
    case NetworkFailure::kTruncated:
      code = ErrorCode::kMalformed;
      break;
    case NetworkFailure::kBounds:
      code = ErrorCode::kBounds;
      break;
    default:
      break;
  }
  return {{{}, {code, EndpointStage(r.endpoint)}}, f};
}
struct AbortGuard {
  AccountChannel& channel;
  ~AbortGuard() { channel.Abort(); }
};
struct WipeGuard {
  QByteArray& bytes;
  ~WipeGuard() { bytes.fill('\0'); }
};
}  // namespace
SecureTransportResult ExchangePinned(const TransportRequest& r,
                                     const Cancellation& cancel,
                                     AccountDns& dns, AccountChannel& channel,
                                     MonotonicTime& time) {
  AbortGuard abort{channel};
  if (!QCoreApplication::instance() ||
      QThread::currentThread() == QCoreApplication::instance()->thread())
    return Failure(r, NetworkFailure::kWrongThread);
  if (auto e = ValidateRequest(r); e)
    return {{{}, e}, NetworkFailure::kInvalidRequest};
  IoBudget budget(time, cancel, r.timeout_ms);
  if (auto f = budget.Check(); f != NetworkFailure::kNone) return Failure(r, f);
  const auto host = r.url.host(QUrl::FullyEncoded);
  auto resolved = dns.Resolve(host, budget);
  if (auto f = budget.Check(); f != NetworkFailure::kNone) return Failure(r, f);
  if (resolved.failure != NetworkFailure::kNone)
    return Failure(r, resolved.failure);
  if (resolved.addresses.isEmpty()) return Failure(r, NetworkFailure::kDns);
  if (resolved.addresses.size() > 64)
    return Failure(r, NetworkFailure::kBounds);
  // Reject the ENTIRE answer set if any entry is unsafe, even if the first
  // address is public. One connection only; no fallback or retry.
  for (const auto& address : resolved.addresses)
    if (!GlobalAccountAddress(address))
      return Failure(r, NetworkFailure::kUnsafeAddress);
  budget.Progress();
  const auto pinned = resolved.addresses.front();
  const auto port = static_cast<quint16>(r.url.port(443));
  if (auto f = channel.Encrypt(pinned, port, host, budget);
      f != NetworkFailure::kNone)
    return Failure(r, f);
  if (auto f = budget.Check(); f != NetworkFailure::kNone) return Failure(r, f);
  budget.Progress();
  QByteArray wire = r.method == HttpMethod::kGet ? "GET " : "POST ";
  WipeGuard wipe{wire};
  auto path = r.url.path(QUrl::FullyEncoded).toLatin1();
  if (path.isEmpty()) path = "/";
  wire += path + " HTTP/1.1\r\nHost: " + host.toLatin1();
  if (port != 443) wire += ':' + QByteArray::number(port);
  wire +=
      "\r\nAccept: application/json\r\nAccept-Encoding: "
      "identity\r\nConnection: close\r\n";
  if (!r.bearer_token.empty()) {
    wire += "Authorization: Bearer ";
    wire.append(r.bearer_token.TransportView());
    wire += "\r\n";
  }
  if (r.method == HttpMethod::kPost) {
    wire += r.content_type == MediaType::kJson
                ? "Content-Type: application/json\r\n"
                : "Content-Type: application/x-www-form-urlencoded\r\n";
    wire +=
        "Content-Length: " + QByteArray::number(r.body.TransportView().size()) +
        "\r\n";
  }
  wire += "\r\n";
  wire.append(r.body.TransportView());
  if (auto f = channel.Write(wire, budget); f != NetworkFailure::kNone)
    return Failure(r, f);
  if (auto f = budget.Check(); f != NetworkFailure::kNone) return Failure(r, f);
  budget.Progress();
  HttpResponseParser parser(r.max_response_bytes);
  while (!parser.complete()) {
    if (auto f = budget.Check(); f != NetworkFailure::kNone)
      return Failure(r, f);
    auto read = channel.Read(budget);
    WipeGuard wipe_read{read.bytes};
    if (auto f = budget.Check(); f != NetworkFailure::kNone)
      return Failure(r, f);
    if (read.failure != NetworkFailure::kNone) return Failure(r, read.failure);
    if (read.bytes.size() > 4096) return Failure(r, NetworkFailure::kBounds);
    if (!read.bytes.isEmpty()) {
      if (auto f = parser.Feed(read.bytes); f != NetworkFailure::kNone)
        return Failure(r, f);
      budget.Progress();
    }
    if (read.eof) {
      if (auto f = parser.EndOfStream(); f != NetworkFailure::kNone)
        return Failure(r, f);
    }
  }
  if (auto f = budget.Check(); f != NetworkFailure::kNone) return Failure(r, f);
  TransportResponse response;
  response.status = parser.status();
  response.effective_url = r.url;
  response.complete = true;
  response.content_type = MediaType::kJson;
  response.body = parser.TakeBody();
  return {{std::move(response), {}}, NetworkFailure::kNone};
}
SecureTransportResult ExchangeNative(const TransportRequest& request,
                                     const Cancellation& cancel) {
  if (!QCoreApplication::instance() ||
      QThread::currentThread() == QCoreApplication::instance()->thread())
    return Failure(request, NetworkFailure::kWrongThread);
  if (auto e = ValidateRequest(request); e)
    return {{{}, e}, NetworkFailure::kInvalidRequest};
  if (cancel.canceled()) return Failure(request, NetworkFailure::kCanceled);
  NativeDns dns;
  NativeChannel channel;
  RealMonotonicTime time;
  return ExchangePinned(request, cancel, dns, channel, time);
}
}  // namespace narcissus::qt::accounts::internal
