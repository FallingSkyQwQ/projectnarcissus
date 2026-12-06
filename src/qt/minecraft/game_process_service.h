// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_MINECRAFT_GAME_PROCESS_SERVICE_H_
#define NARCISSUS_QT_MINECRAFT_GAME_PROCESS_SERVICE_H_
#include <QByteArray>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>
#include <QTimer>

#include "qt/minecraft/minecraft_install.h"
namespace narcissus::qt {
// Buffers until a whole line exists before any redaction or publication. An
// oversized line is discarded in its entirety, including across read chunks.
class GameOutputRedactor {
 public:
  explicit GameOutputRedactor(QStringList secrets = {});
  QStringList Feed(const QByteArray& bytes, bool final = false);

 private:
  QString Clean(const QByteArray& line) const;
  QStringList secrets_;
  QByteArray pending_;
  bool dropping_ = false;
  bool invalid_secrets_ = false;
};
QByteArray GameMessage(const QJsonObject& message);
class AsyncGameProcessService : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString state READ state NOTIFY changed)
  Q_PROPERTY(QString output READ output NOTIFY changed)
  Q_PROPERTY(QString logFile READ logFile NOTIFY changed)
  Q_PROPERTY(qint64 processId READ processId NOTIFY changed)
  Q_PROPERTY(int exitCode READ exitCode NOTIFY changed)
  Q_PROPERTY(bool active READ active NOTIFY changed)
 public:
  explicit AsyncGameProcessService(QObject* parent = nullptr);
  ~AsyncGameProcessService() override;
  bool Start(const MinecraftPrepared& prepared, const QString& host = {});
  void Detach();
  Q_INVOKABLE bool stop();
  QString state() const;
  QString output() const;
  QString logFile() const;
  qint64 processId() const;
  int exitCode() const;
  bool active() const;
 signals:
  void changed();
  // QProcess::started (real Java process, not game initialization evidence).
  void gameStarted();
  void gameEnded();

 private:
  void Consume();
  void End(QString state);
  QLocalServer server_;
  QLocalSocket* socket_ = nullptr;
  QTimer startup_;
  QJsonObject launch_;
  QByteArray pending_;
  QString state_ = "idle", output_, log_file_;
  qint64 pid_ = 0;
  int exit_code_ = 0;
  bool started_ = false;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_MINECRAFT_GAME_PROCESS_SERVICE_H_
