// SPDX-License-Identifier: GPL-3.0-only
#include "qt/minecraft/game_process_service.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>

#include "qt/platform/helper_console.h"
#include "qt/storage/profile_paths.h"
namespace narcissus::qt {
namespace {
int HexDigit(char byte) {
  if (byte >= '0' && byte <= '9') return byte - '0';
  if (byte >= 'a' && byte <= 'f') return byte - 'a' + 10;
  if (byte >= 'A' && byte <= 'F') return byte - 'A' + 10;
  return -1;
}
std::optional<QString> CanonicalOutput(QString text) {
  if (text.size() > 32768) return {};
  // Decode valid percent octets only. Ordinary percentages are useful log
  // data, not malformed escape sequences to be consumed by QUrl decoding.
  for (int pass = 0; pass <= 16; ++pass) {
    const auto bytes = text.toUtf8();
    QByteArray decoded;
    decoded.reserve(bytes.size());
    bool changed = false;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
      const int high = i + 2 < bytes.size() ? HexDigit(bytes[i + 1]) : -1;
      const int low = i + 2 < bytes.size() ? HexDigit(bytes[i + 2]) : -1;
      if (bytes[i] == '%' && high >= 0 && low >= 0) {
        decoded.append(char((high << 4) | low));
        i += 2;
        changed = true;
      } else
        decoded.append(bytes[i]);
    }
    if (!changed) return text;
    if (pass == 16) return {};  // Reject, never expose partially decoded data.
    text = QString::fromUtf8(decoded);
  }
  return {};
}
}  // namespace
GameOutputRedactor::GameOutputRedactor(QStringList secrets) {
  for (const auto& secret : secrets) {
    auto canonical = CanonicalOutput(secret);
    if (!canonical)
      invalid_secrets_ = true;
    else if (!canonical->isEmpty())
      secrets_.append(*canonical);
  }
  secrets_.removeDuplicates();
  std::sort(
      secrets_.begin(), secrets_.end(),
      [](const QString& a, const QString& b) { return a.size() > b.size(); });
}
QString GameOutputRedactor::Clean(const QByteArray& bytes) const {
  auto canonical = CanonicalOutput(QString::fromUtf8(bytes));
  if (!canonical || invalid_secrets_) return "[redacted: encoded identity]";
  QString text = *canonical;
  static const QRegularExpression uuid(
      "\\A(?:[0-9a-fA-F]{32}|[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{"
      "12})\\z");
  for (const auto& secret : secrets_)
    text.replace(secret, "[redacted]",
                 uuid.match(secret).hasMatch() ? Qt::CaseInsensitive
                                               : Qt::CaseSensitive);
  return RedactCanonicalText(text);
}
QStringList GameOutputRedactor::Feed(const QByteArray& bytes, bool final) {
  QStringList lines;
  for (const char c : bytes) {
    if (c == '\n') {
      lines.append(dropping_ ? QString("[redacted: oversized line]")
                             : Clean(pending_));
      pending_.clear();
      dropping_ = false;
    } else if (!dropping_) {
      if (pending_.size() >= 32768) {
        pending_.clear();
        dropping_ = true;
      } else
        pending_.append(c);
    }
  }
  if (final && (!pending_.isEmpty() || dropping_)) {
    lines.append(dropping_ ? QString("[redacted: oversized line]")
                           : QString("[redacted: incomplete line]"));
    pending_.clear();
    dropping_ = false;
  }
  return lines;
}
QByteArray GameMessage(const QJsonObject& message) {
  return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}
AsyncGameProcessService::AsyncGameProcessService(QObject* parent)
    : QObject(parent), server_(this), startup_(this) {
  server_.setSocketOptions(QLocalServer::UserAccessOption);
  startup_.setSingleShot(true);
  startup_.setInterval(15000);
  connect(&startup_, &QTimer::timeout, this, [this] { End("startFailed"); });
  connect(&server_, &QLocalServer::newConnection, this, [this] {
    auto* client = server_.nextPendingConnection();
    if (!client) return;
    if (socket_) {
      client->disconnectFromServer();
      client->deleteLater();
      return;
    }
    socket_ = client;
    socket_->setParent(this);
    connect(socket_, &QLocalSocket::readyRead, this,
            &AsyncGameProcessService::Consume);
    connect(socket_, &QLocalSocket::disconnected, this, [this] {
      if (active()) End(started_ ? "connectionLost" : "startFailed");
    });
    socket_->write(GameMessage(launch_));
    launch_ = {};  // No on-disk IPC payload or raw argv log.
    server_.close();
  });
}
AsyncGameProcessService::~AsyncGameProcessService() { Detach(); }
bool AsyncGameProcessService::Start(const MinecraftPrepared& p,
                                    const QString& custom_host) {
  if (active()) return false;
  Detach();
  const QString host = custom_host.isEmpty()
                           ? QDir(QCoreApplication::applicationDirPath())
                                 .filePath("narcissus_game_host.exe")
                           : custom_host;
  if (!IsSafeStoragePath(host) || !QFileInfo(host).isFile() ||
      !IsSafeStoragePath(p.arguments.java_executable) ||
      !IsSafeStoragePath(p.game_directory) || !IsSafeStoragePath(p.log_file)) {
    state_ = "startFailed";
    emit changed();
    return false;
  }
  const QString name = "narcissus-game-" + NewId();
  if (!server_.listen(name)) {
    End("startFailed");
    return false;
  }
  QJsonArray args, secrets;
  for (const auto& argument : p.arguments.process_arguments)
    args.append(argument);
  for (const auto& secret : p.secrets) secrets.append(secret);
  launch_ = {{"op", "launch"},    {"program", p.arguments.java_executable},
             {"args", args},      {"cwd", p.game_directory},
             {"log", p.log_file}, {"secrets", secrets}};
  output_.clear();
  log_file_ = p.log_file;
  pid_ = 0;
  exit_code_ = 0;
  started_ = false;
  state_ = "starting";
  startup_.start();
  emit changed();
  // Detached helper owns QProcess until the game exits. Launcher/window
  // destruction merely disconnects IPC; it cannot destroy or kill that child.
  QProcess helper;
  ConfigureConsoleOnlyHelper(helper);
  helper.setProgram(host);
  helper.setArguments({"--pipe", name});
  if (!helper.startDetached()) {
    End("startFailed");
    return false;
  }
  return true;
}
void AsyncGameProcessService::Consume() {
  if (!socket_) return;
  while (socket_->bytesAvailable()) {
    pending_ += socket_->read(65536);
    if (pending_.size() > 256 * 1024) {
      End("connectionLost");
      return;
    }
    qsizetype end;
    while ((end = pending_.indexOf('\n')) >= 0) {
      const auto message = QJsonDocument::fromJson(pending_.left(end)).object();
      pending_.remove(0, end + 1);
      const QString event = message.value("event").toString();
      if (event == "started") {
        startup_.stop();
        pid_ = message.value("pid").toInteger();
        if (pid_ <= 0) {
          End("startFailed");
          return;
        }
        started_ = true;
        state_ = "running";
        emit changed();
        emit gameStarted();
      } else if (event == "line") {
        // Defense in depth: the helper already applies known + generic policy.
        output_ += RedactCanonicalText(message.value("text").toString()) + '\n';
        if (output_.size() > 65536) {
          const auto cut = output_.indexOf('\n', output_.size() - 65536);
          output_.remove(0, cut >= 0 ? cut + 1 : output_.size());
        }
        emit changed();
      } else if (event == "exit") {
        exit_code_ = message.value("code").toInt();
        End(message.value("stopped").toBool()                    ? "stopped"
            : message.value("crash").toBool() || exit_code_ != 0 ? "crashed"
                                                                 : "exited");
        return;
      } else if (event == "failed") {
        End("startFailed");
        return;
      }
    }
  }
}
void AsyncGameProcessService::End(QString state) {
  const bool was_active = active();
  startup_.stop();
  server_.close();
  launch_ = {};
  state_ = std::move(state);
  Detach();
  emit changed();
  if (was_active) emit gameEnded();
}
void AsyncGameProcessService::Detach() {
  startup_.stop();
  server_.close();
  launch_ = {};
  if (socket_) {
    socket_->disconnect(this);
    socket_->abort();
    socket_->deleteLater();
    socket_ = nullptr;
  }
  pending_.clear();
}
bool AsyncGameProcessService::stop() {
  if (!active() || !socket_ || !started_) return false;
  socket_->write(GameMessage({{"op", "stop"}}));
  return true;
}
QString AsyncGameProcessService::state() const { return state_; }
QString AsyncGameProcessService::output() const { return output_; }
QString AsyncGameProcessService::logFile() const { return log_file_; }
qint64 AsyncGameProcessService::processId() const { return pid_; }
int AsyncGameProcessService::exitCode() const { return exit_code_; }
bool AsyncGameProcessService::active() const {
  return state_ == "starting" || state_ == "running";
}
}  // namespace narcissus::qt
