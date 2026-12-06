// SPDX-License-Identifier: GPL-3.0-only
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>
#include <memory>

#include "qt/minecraft/game_process_service.h"
#include "qt/platform/helper_console.h"
#include "qt/storage/profile_paths.h"
using narcissus::qt::GameMessage;
using narcissus::qt::GameOutputRedactor;
int main(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);
  QCommandLineParser parser;
  parser.addOption({"pipe", "Owned launcher IPC name", "name"});
  parser.process(app);
  const QString name = parser.value("pipe");
  if (!name.startsWith("narcissus-game-") || name.size() > 128) return 2;
  QLocalSocket socket;
  QProcess game;
  narcissus::qt::ConfigureGameConsole(game);
  QFile log;
  QTimer deadline;
  deadline.setSingleShot(true);
  deadline.setInterval(15000);
  QByteArray pending;
  bool launched = false, started = false, disk_full = false,
       stop_requested = false;
  qint64 logged = 0;
  auto redactor = std::make_unique<GameOutputRedactor>();
  auto send = [&](const QJsonObject& object) {
    if (socket.state() == QLocalSocket::ConnectedState &&
        (object.value("event") != "line" || socket.bytesToWrite() < 256 * 1024))
      socket.write(GameMessage(object));
  };
  auto output = [&](bool final) {
    while (game.bytesAvailable() > 0 || final) {
      const auto bytes = game.read(65536);
      const auto lines = redactor->Feed(bytes, final && !game.bytesAvailable());
      for (const auto& line : lines) {
        send({{"event", "line"}, {"text", line}});
        const auto safe = line.toUtf8() + '\n';
        if (!disk_full && logged + safe.size() <= 8 * 1024 * 1024) {
          if (log.write(safe) != safe.size())
            disk_full = true;
          else
            logged += safe.size();
        }
      }
      if (bytes.isEmpty() || !game.bytesAvailable()) break;
    }
    log.flush();
  };
  QObject::connect(&game, &QIODevice::readyRead, &app, [&] { output(false); });
  QObject::connect(&game, &QProcess::started, &app, [&] {
    started = true;
    deadline.stop();
    send({{"event", "started"}, {"pid", game.processId()}});
  });
  QObject::connect(&game, &QProcess::errorOccurred, &app,
                   [&](QProcess::ProcessError error) {
                     if (error == QProcess::FailedToStart) {
                       send({{"event", "failed"}});
                       socket.flush();
                       QTimer::singleShot(100, &app, [&] { app.exit(3); });
                     }
                   });
  QObject::connect(&game, &QProcess::finished, &app,
                   [&](int code, QProcess::ExitStatus status) {
                     output(true);
                     send({{"event", "exit"},
                           {"code", code},
                           {"crash", status == QProcess::CrashExit},
                           {"stopped", stop_requested}});
                     socket.flush();
                     QTimer::singleShot(100, &app, [&] { app.exit(0); });
                   });
  QObject::connect(&socket, &QLocalSocket::readyRead, &app, [&] {
    pending += socket.readAll();
    if (pending.size() > 256 * 1024) {
      socket.abort();
      if (!launched) app.exit(2);
      return;
    }
    qsizetype end;
    while ((end = pending.indexOf('\n')) >= 0) {
      auto message = QJsonDocument::fromJson(pending.left(end)).object();
      pending.remove(0, end + 1);
      if (message.value("op") == "stop" && launched) {
        stop_requested = true;
        game.kill();
        continue;
      }
      if (message.value("op") != "launch" || launched) continue;
      const QString program = message.value("program").toString(),
                    cwd = message.value("cwd").toString(),
                    logfile = message.value("log").toString();
      if (!narcissus::qt::IsSafeStoragePath(program) ||
          !narcissus::qt::IsSafeStoragePath(cwd) ||
          !narcissus::qt::IsSafeStoragePath(logfile) ||
          !message.value("args").isArray() ||
          message.value("args").toArray().size() > 8192) {
        send({{"event", "failed"}});
        app.exit(2);
        return;
      }
      QStringList args, secrets;
      for (const auto& value : message.value("args").toArray()) {
        if (!value.isString() || value.toString().contains(QChar::Null)) {
          app.exit(2);
          return;
        }
        args.append(value.toString());
      }
      for (const auto& value : message.value("secrets").toArray())
        secrets.append(value.toString());
      redactor = std::make_unique<GameOutputRedactor>(secrets);
      log.setFileName(logfile);
      if (!log.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        send({{"event", "failed"}});
        app.exit(2);
        return;
      }
      auto environment = QProcessEnvironment::systemEnvironment();
      for (const auto& key : {"JAVA_TOOL_OPTIONS", "_JAVA_OPTIONS",
                              "JDK_JAVA_OPTIONS", "CLASSPATH"})
        environment.remove(key);
      game.setProcessEnvironment(environment);
      game.setWorkingDirectory(cwd);
      game.setProcessChannelMode(QProcess::MergedChannels);
      launched = true;
      game.start(program, args);  // Exact vector; no native arguments or shell.
      message = {};
    }
  });
  QObject::connect(&socket, &QLocalSocket::disconnected, &app, [&] {
    if (!launched) app.exit(2);
    // A running game's owner survives launcher IPC/window destruction.
  });
  QObject::connect(&deadline, &QTimer::timeout, &app, [&] {
    if (!started) {
      if (launched) game.kill();
      send({{"event", "failed"}});
      app.exit(3);
    }
  });
  socket.connectToServer(name);
  deadline.start();
  return app.exec();
}
