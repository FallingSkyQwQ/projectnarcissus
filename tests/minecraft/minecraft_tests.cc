// SPDX-License-Identifier: GPL-3.0-only
#include <archive.h>
#include <archive_entry.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QtConcurrentRun>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "minecraft_fixture.h"
#include "qt/minecraft/minecraft_service.h"
#include "qt/platform/desktop_test_policy.h"
#include "qt/platform/helper_console.h"
#include "qt/storage/profile_paths.h"
namespace narcissus::qt {
namespace {
using namespace minecraft_test;
struct Harness {
  QTemporaryDir directory;
  QString profile, root;
  SettingsController settings;
  InstanceModel instances;
  AsyncRepository repository;
  TaskCoordinator coordinator;
  Harness()
      : profile(directory.path()),
        root(QDir(profile).filePath("games")),
        settings(QDir(profile).filePath("settings.json"), root),
        repository(QDir(profile).filePath("db.sqlite")),
        coordinator(&repository) {
    QSignalSpy loaded(&repository, &AsyncRepository::loaded);
    repository.Start();
    if (loaded.wait(5000) && !loaded[0][0].value<RepositorySnapshot>().error)
      coordinator.SetReady(true);
  }
  ~Harness() {
    coordinator.BeginShutdown();
    // Fixture storage must outlive the asynchronous SQL worker. Prevent test
    // temporary cleanup racing a profile lock; production never removes it.
    directory.setAutoRemove(false);
  }
  domain::TaskSummary Run(TaskCoordinator::Job job, int timeout = 15000) {
    domain::TaskSummary result;
    bool finished = false;
    const auto c =
        QObject::connect(&coordinator, &TaskCoordinator::taskFinished,
                         &repository, [&](const domain::TaskSummary& task) {
                           if (task.history_persisted) {
                             result = task;
                             finished = true;
                           }
                         });
    coordinator.Submit("Minecraft fixture", std::move(job), {timeout});
    QElapsedTimer timer;
    timer.start();
    while (!finished && timer.elapsed() < timeout + 3000) QTest::qWait(1);
    QObject::disconnect(c);
    return result;
  }
};
bool Sql(const QString& path, const QString& statement) {
  auto future = QtConcurrent::run([path, statement] {
    const QString name = "minecraft-fixture-" + NewId();
    bool ok = false;
    {
      auto db = QSqlDatabase::addDatabase("QSQLITE", name);
      db.setDatabaseName(path);
      if (db.open()) {
        QSqlQuery query(db);
        ok = query.exec(statement);
      }
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
  });
  future.waitForFinished();
  return future.result();
}
MinecraftInstallRequest Request(Harness& h, Fixture& f, const QString& java) {
  MinecraftInstallRequest r;
  r.profile = h.profile;
  r.game_root = h.root;
  r.instance_id = NewId();
  r.name = "Owned fixture";
  r.player = "TestPlayer";
  r.version = "fixture";
  r.catalogue = f.catalogue;
  r.java_executable = java;
  r.io = f.http.io();
  return r;
}
}  // namespace
class MinecraftTests : public QObject {
  Q_OBJECT
 private slots:
  void initTestCase();
  void CatalogueAndIncrementalModel();
  void InstallCachePrepareAndLaunch();
  void IntegrityAndUnownedPathsFailClosed();
  void UnsafeAssetsAndNativeCollisions();
  void CancelPauseAndResume();
  void RegistrationFailureAndCrashRecovery();
  void TerminalAcknowledgmentRetainsResult();
  void ProcessStartFailureCrashAndLifetime();
  void ChunkBoundarySecretRedaction();
  void FinalizationCancellationBoundary();
  void RealPublicationCrashRecovery();
  void OfficialCatalogueSpaceIds();
  void ServicePauseDeadlineAndBoundedRetry();
  void InstallationCommitFence();
  void RecoveryRetryKeepsOperation();
  void EncodedAndIncompleteSecretRedaction();
  void StoredEncodedIdentityRedaction();
  void NativeInventoryRequiresVerifiedArchive();

 private:
  QString java_;
  int major_ = 0;
};
void MinecraftTests::initTestCase() {
  java_ = qEnvironmentVariable("NARCISSUS_TEST_JAVA");
  if (java_.isEmpty()) java_ = QStandardPaths::findExecutable("java.exe");
  QVERIFY2(!java_.isEmpty(),
           "Local Java is required for the owned fixture, never downloaded by "
           "default tests.");
  Harness h;
  JavaProbeResult probe;
  auto task = h.Run([&](TaskContext& context) {
    probe = JavaRuntimeManager::Probe(java_, context);
    return probe.error;
  });
  QVERIFY2(!task.error, task.error.message.c_str());
  major_ = probe.runtime.major;
  QVERIFY(major_ >= 8);
  QCOMPARE(probe.runtime.architecture, QString("x64"));
}
void MinecraftTests::CatalogueAndIncrementalModel() {
  Harness h;
  Fixture f(major_);
  VersionResult<MinecraftCatalogue> catalogue;
  auto task = h.Run([&](TaskContext& context) {
    catalogue =
        MinecraftInstall::Catalogue(h.profile, true, context, f.http.io());
    return catalogue.error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  QCOMPARE(catalogue.value.catalogue.entries.size(), 1);
  const auto requests = f.http.counts;
  task = h.Run([&](TaskContext& context) {
    catalogue =
        MinecraftInstall::Catalogue(h.profile, false, context, f.http.io());
    return catalogue.error;
  });
  QVERIFY(!task.error);
  QVERIFY(catalogue.value.cached);
  QCOMPARE(f.http.counts, requests);
  f.http.files["/mc/game/version_manifest_v2.json"] = "not JSON";
  task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Catalogue(h.profile, true, context, f.http.io())
        .error;
  });
  QVERIFY(task.error);
  QCOMPARE(Bytes(QDir(h.profile).filePath("minecraft/catalogue.json")),
           f.catalogue);
  MinecraftCatalogueModel model;
  QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
  model.SetCatalogue(catalogue.value.catalogue);
  QCOMPARE(model.count(), 1);
  QPersistentModelIndex retained(model.index(0));
  model.SetCatalogue(catalogue.value.catalogue);
  QVERIFY(retained.isValid());
  QCOMPARE(resets.size(), 0);
  model.setSearch("missing");
  QCOMPARE(model.count(), 0);
  model.setSearch("FIX");
  QCOMPARE(model.count(), 1);
  for (const auto& filter : {"snapshot", "old_alpha", "old_beta"}) {
    model.setFilter(filter);
    QCOMPARE(model.count(), 0);
  }
  model.setFilter("all");
  QCOMPARE(model.count(), 1);
}
void MinecraftTests::InstallCachePrepareAndLaunch() {
  Harness h;
  Fixture f(major_);
  auto request = Request(h, f, java_);
  VersionResult<MinecraftInstalled> installed;
  auto task = h.Run([&](TaskContext& context) {
    installed = MinecraftInstall::Install(request, context);
    return installed.error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  QVERIFY(installed);
  QCOMPARE(task.completed,
           f.http.served);  // Shared byte counters, not thread-local maxima.
  const QString dir =
      QString::fromStdString(installed.value.instance.directory);
  QVERIFY(QFileInfo::exists(QDir(dir).filePath("natives/owned.dll")));
  QVERIFY(
      !QFileInfo::exists(QDir(dir).filePath("natives/META-INF/secret.txt")));
  QCOMPARE(Bytes(QDir(dir).filePath("game/resources/sound/test.ogg")),
           QByteArray("owned asset fixture"));
  QCOMPARE(
      Bytes(QDir(dir).filePath("files/assets/virtual/fixture/sound/test.ogg")),
      QByteArray("owned asset fixture"));
  const auto counts = f.http.counts;
  request.instance_id = NewId();
  task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(request, context).error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  QCOMPARE(f.http.counts, counts);
  QCOMPARE(task.completed, 0);
  VersionResult<MinecraftPrepared> prepared;
  task = h.Run([&](TaskContext& context) {
    prepared = MinecraftInstall::Prepare(h.profile, h.root,
                                         installed.value.instance, context);
    return prepared.error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  QVERIFY(prepared.value.arguments.process_arguments.contains("quoted space"));
  QVERIFY(prepared.value.arguments.process_arguments.contains("\"exact\""));
  QVERIFY(prepared.value.arguments.process_arguments.join(' ').contains(
      "log4j.configurationFile="));
  AsyncGameProcessService process;
  QSignalSpy started(&process, &AsyncGameProcessService::gameStarted);
  QVERIFY(process.Start(prepared.value));
  QTRY_COMPARE_WITH_TIMEOUT(started.size(), 1, 10000);
  QVERIFY(process.processId() > 0);
  QTRY_COMPARE_WITH_TIMEOUT(process.state(), QString("exited"), 10000);
  QCOMPARE(process.exitCode(), 0);
  QVERIFY(process.output().contains("OWNED_CLIENT_INITIALIZED"));
  QVERIFY(process.output().contains("ARG[4]=quoted space"));
  QVERIFY(process.output().contains("ARG[5]=\"exact\""));
  QVERIFY(!process.output().contains("fixture-sensitive-value"));
  QVERIFY(!process.output().contains("fixture-bearer-secret"));
  QVERIFY(!process.output().contains("TestPlayer"));
  QVERIFY(!process.output().contains(
      MinecraftOfflineIdentity("TestPlayer").value.uuid));
  QVERIFY(QFileInfo::exists(QDir(prepared.value.game_directory)
                                .filePath("owned-client-finished.txt")));
  QVERIFY(Bytes(process.logFile()).contains("OWNED_CLIENT_INITIALIZED"));
  QVERIFY(Write(QDir(dir).filePath("natives/owned.dll"), "tampered"));
  task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Prepare(h.profile, h.root,
                                     installed.value.instance, context)
        .error;
  });
  QVERIFY(task.error);
}
void MinecraftTests::IntegrityAndUnownedPathsFailClosed() {
  for (const auto& bytes :
       {QByteArray(), QByteArray("<html>"), QByteArray(40, 'a') + " file.jar",
        QByteArray(40, 'a') + "\n\n", QByteArray(39, 'a'), QByteArray(40, 'g')})
    QVERIFY(!MinecraftInstall::ParseMavenSha1(bytes));
  QVERIFY(MinecraftInstall::ParseMavenSha1(QByteArray(40, 'A') + "\r\n"));
  Harness h;
  Fixture f(major_);
  f.Build("sound/test.ogg", false, true);
  auto r = Request(h, f, java_);
  auto task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  f.http.files["/owned/legacy/1/legacy-1.jar.sha1"] = "<html>missing</html>";
  r.instance_id = NewId();
  task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QVERIFY(task.error);
  const QString cache = QDir(h.root).filePath(
      ".narcissus/cache/sha1/" + QString::fromLatin1(Sha1(f.client).left(2)) +
      '/' + QString::fromLatin1(Sha1(f.client)));
  QVERIFY(Write(cache, "bad"));
  f.http.files["/owned/legacy/1/legacy-1.jar.sha1"] =
      Sha1(f.http.files["/owned/legacy/1/legacy-1.jar"]);
  r.instance_id = NewId();
  task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QVERIFY(task.error);
  QCOMPARE(Bytes(cache), QByteArray("bad"));
  Harness other;
  r = Request(other, f, java_);
  QDir().mkpath(QDir(other.root).filePath(".narcissus"));
  task = other.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QCOMPARE(QString::fromStdString(task.error.code), QString("minecraft.owner"));
}
void MinecraftTests::UnsafeAssetsAndNativeCollisions() {
  for (const auto& logical : {"../outside", "AUX.txt", "a\\escape"}) {
    Harness h;
    Fixture f(major_);
    f.Build(logical);
    auto r = Request(h, f, java_);
    const auto task = h.Run([&](TaskContext& context) {
      return MinecraftInstall::Install(r, context).error;
    });
    QVERIFY(task.error);
    QVERIFY(!QFileInfo::exists(
        QDir(h.root).filePath(".narcissus/instances/" + r.instance_id)));
  }
  Harness h;
  Fixture f(major_);
  f.Build("safe.ogg", true);
  auto r = Request(h, f, java_);
  auto task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QCOMPARE(QString::fromStdString(task.error.code),
           QString("minecraft.native_collision"));
  QVERIFY(!QFileInfo::exists(
      QDir(h.root).filePath(".narcissus/instances/" + r.instance_id)));
  Fixture bad(major_);
  bad.native = Zip({{"../escape.dll", "bad"}});
  bad.Build();
  r = Request(h, bad, java_);
  task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QVERIFY(task.error);
}
void MinecraftTests::CancelPauseAndResume() {
  Harness h;
  Fixture f(major_);
  f.http.delay_path = "/client.jar";
  f.http.delay_ms = 400;
  auto r = Request(h, f, java_);
  domain::TaskSummary terminal;
  bool done = false;
  auto c = connect(&h.coordinator, &TaskCoordinator::taskFinished, this,
                   [&](const domain::TaskSummary& task) {
                     if (task.history_persisted) {
                       terminal = task;
                       done = true;
                     }
                   });
  QString id =
      h.coordinator.Submit("Cancel owned install", [r](TaskContext& context) {
        return MinecraftInstall::Install(r, context).error;
      });
  QTRY_VERIFY(f.http.counts.value("/client.jar") > 0);
  QVERIFY(h.coordinator.Cancel(id));
  QTRY_VERIFY(done);
  QCOMPARE(terminal.state, domain::TaskState::kCanceled);
  QVERIFY(!QFileInfo::exists(
      QDir(h.root).filePath(".narcissus/instances/" + r.instance_id)));
  QObject::disconnect(c);
  r.transfer->paused.store(true);
  auto task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QCOMPARE(QString::fromStdString(task.error.code), QString("download.paused"));
  r.transfer->paused.store(false);
  task = h.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
}
void MinecraftTests::RegistrationFailureAndCrashRecovery() {
  Harness h;
  Fixture f(major_);
  MinecraftService service(&h.coordinator, &h.repository, &h.instances,
                           &h.settings, h.profile);
  service.SetFixtureIo(f.http.io());
  QVERIFY(!service.refresh().isEmpty());
  QTRY_VERIFY(!service.busy());
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "CREATE TRIGGER reject_instances BEFORE INSERT ON instances "
              "BEGIN SELECT RAISE(FAIL,'fixture failure'); END"));
  QVERIFY(!service
               .install("fixture", "Registered fixture", "TestPlayer",
                        "official", java_)
               .isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 15000);
  QCOMPARE(service.status(), QString("failed"));
  QVERIFY(!service.error().isEmpty());
  QCOMPARE(h.instances.count(), 0);
  QVERIFY(!service.canLaunch());
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "DROP TRIGGER reject_instances"));
  QVERIFY(!service.recover().isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 15000);
  QCOMPARE(h.instances.count(), 1);
  QVERIFY(service.canLaunch());
  QCOMPARE(service.currentName(), QString("Registered fixture"));
  QVERIFY(!service.rename(service.currentId(), "Renamed fixture").isEmpty());
  QTRY_VERIFY(!service.busy());
  QCOMPARE(service.currentName(), QString("Renamed fixture"));
  // Simulate interruption at the durable publication boundary, before the
  // original job can report success or ever request SQL registration.
  Harness crashed;
  auto r = Request(crashed, f, java_);
  bool published = false;
  r.publication_observer = [&](const QString&) {
    published = true;
    throw 1;
  };
  auto task = crashed.Run([&](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QVERIFY(published);
  QVERIFY(task.error);
  QCOMPARE(crashed.instances.count(), 0);
  VersionResult<QList<MinecraftInstalled>> recovered;
  task = crashed.Run([&](TaskContext& context) {
    recovered =
        MinecraftInstall::Recover(crashed.profile, crashed.root, context);
    return recovered.error;
  });
  QVERIFY(!task.error);
  QCOMPARE(recovered.value.size(), 1);
}
void MinecraftTests::TerminalAcknowledgmentRetainsResult() {
  Harness h;
  Fixture f(major_);
  MinecraftService service(&h.coordinator, &h.repository, &h.instances,
                           &h.settings, h.profile);
  service.SetFixtureIo(f.http.io());
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "CREATE TRIGGER reject_terminal BEFORE UPDATE ON tasks WHEN "
              "NEW.state=2 BEGIN SELECT RAISE(FAIL,'terminal "
              "failure'); END"));
  QVERIFY(!service.refresh().isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(service.status(), QString("persistenceFailed"),
                            10000);
  QVERIFY(service.busy());
  QCOMPARE(service.catalogue()->count(), 0);
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "DROP TRIGGER reject_terminal"));
  QVERIFY(!service.retry().isEmpty());
  QTRY_VERIFY(!service.busy());
  QCOMPARE(service.catalogue()->count(), 1);
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "CREATE TRIGGER reject_terminal BEFORE UPDATE ON tasks WHEN "
              "NEW.state=2 BEGIN SELECT RAISE(FAIL,'terminal failure'); END"));
  QVERIFY(!service
               .install("fixture", "Retained instance", "TestPlayer",
                        "official", java_)
               .isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(service.status(), QString("persistenceFailed"),
                            15000);
  QVERIFY(service.busy());
  QVERIFY(!service.canLaunch());
  QCOMPARE(h.instances.count(), 1);
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "DROP TRIGGER reject_terminal"));
  QVERIFY(!service.retry().isEmpty());
  QTRY_VERIFY(!service.busy());
  QCOMPARE(service.currentName(), QString("Retained instance"));
  QVERIFY(service.canLaunch());
}
void MinecraftTests::ProcessStartFailureCrashAndLifetime() {
  Harness h;
  Fixture f(major_);
  auto r = Request(h, f, java_);
  VersionResult<MinecraftInstalled> installed;
  auto task = h.Run([&](TaskContext& context) {
    installed = MinecraftInstall::Install(r, context);
    return installed.error;
  });
  QVERIFY(!task.error);
  VersionResult<MinecraftPrepared> prepared;
  task = h.Run([&](TaskContext& context) {
    prepared = MinecraftInstall::Prepare(h.profile, h.root,
                                         installed.value.instance, context);
    return prepared.error;
  });
  QVERIFY(!task.error);
  auto p = prepared.value;
  p.arguments.java_executable = QDir(h.profile).filePath("missing-java.exe");
  AsyncGameProcessService failed;
  QVERIFY(failed.Start(p));
  QTRY_COMPARE_WITH_TIMEOUT(failed.state(), QString("startFailed"), 10000);
  QCOMPARE(failed.processId(), 0);
  p = prepared.value;
  p.log_file = QDir(h.profile).filePath("crash.log");
  p.arguments.process_arguments.append("--fail");
  AsyncGameProcessService crash;
  QVERIFY(crash.Start(p));
  QTRY_COMPARE_WITH_TIMEOUT(crash.state(), QString("crashed"), 10000);
  QCOMPARE(crash.exitCode(), 7);
  p = prepared.value;
  p.log_file = QDir(h.profile).filePath("detach.log");
  p.arguments.process_arguments.append("--hold");
  {
    AsyncGameProcessService detached;
    QVERIFY(detached.Start(p));
    QTRY_COMPARE_WITH_TIMEOUT(detached.state(), QString("running"), 10000);
    QVERIFY(detached.processId() > 0);
  }
  QTRY_VERIFY_WITH_TIMEOUT(
      QFileInfo::exists(
          QDir(p.game_directory).filePath("owned-client-finished.txt")),
      10000);
}
void MinecraftTests::ChunkBoundarySecretRedaction() {
  const QByteArray text =
      "KnownIdentity accessToken = sensitive-value\nBearer "
      "bearer-value\npassword=another-value\n";
  for (int split = 0; split <= text.size(); ++split) {
    GameOutputRedactor redactor({"KnownIdentity"});
    QStringList lines = redactor.Feed(text.left(split));
    lines += redactor.Feed(text.mid(split), true);
    const QString result = lines.join('\n');
    QVERIFY(!result.contains("KnownIdentity"));
    QVERIFY(!result.contains("sensitive-value"));
    QVERIFY(!result.contains("bearer-value"));
    QVERIFY(!result.contains("another-value"));
  }
  GameOutputRedactor oversized({"secret"});
  QVERIFY(oversized.Feed(QByteArray(32769, 'x') + "secret").isEmpty());
  const auto lines = oversized.Feed("tail\nokay\n");
  QCOMPARE(lines.size(), 2);
  QCOMPARE(lines[0], QString("[redacted: oversized line]"));
  QCOMPARE(lines[1], QString("okay"));
}
void MinecraftTests::ServicePauseDeadlineAndBoundedRetry() {
  Harness h;
  Fixture f(major_);
  f.http.delay_path = "/client.jar";
  f.http.delay_ms = 500;
  MinecraftService service(&h.coordinator, &h.repository, &h.instances,
                           &h.settings, h.profile);
  service.SetFixtureIo(f.http.io());
  QVERIFY(!service.refresh().isEmpty());
  QTRY_VERIFY(!service.busy());
  QVERIFY(!service
               .install("fixture", "Paused fixture", "TestPlayer", "official",
                        java_)
               .isEmpty());
  QTRY_VERIFY(f.http.counts.value("/client.jar") > 0);
  QVERIFY(service.pause());
  QTRY_COMPARE_WITH_TIMEOUT(service.status(), QString("paused"), 10000);
  QVERIFY(!service.busy());
  QCOMPARE(h.instances.count(), 0);
  QVERIFY(!service.retry().isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 15000);
  QVERIFY(service.canLaunch());
  QVERIFY(!service.actualSource().isEmpty());
  Harness deadline;
  Fixture slow(major_);
  slow.http.delay_path = "/client.jar";
  slow.http.delay_ms = 1000;
  auto r = Request(deadline, slow, java_);
  auto task = deadline.Run(
      [r](TaskContext& context) {
        return MinecraftInstall::Install(r, context).error;
      },
      150);
  QCOMPARE(QString::fromStdString(task.error.code), QString("task.deadline"));
  QVERIFY(!QFileInfo::exists(
      QDir(deadline.root).filePath(".narcissus/instances/" + r.instance_id)));
  Harness retry;
  Fixture flaky(major_);
  flaky.http.failures["/client.jar"] = 2;
  r = Request(retry, flaky, java_);
  task = retry.Run([r](TaskContext& context) {
    return MinecraftInstall::Install(r, context).error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  QCOMPARE(flaky.http.counts.value("/client.jar"), 3);
}
void MinecraftTests::OfficialCatalogueSpaceIds() {
  Fixture f(major_);
  auto catalogue = QJsonDocument::fromJson(f.catalogue).object();
  auto entries = catalogue.value("versions").toArray();
  auto base = entries[0].toObject();
  for (const auto& id : {"3D Shareware v1.34", "1.14.2 Pre-Release 4"}) {
    auto entry = base;
    entry.insert("id", id);
    entry.insert("type", "snapshot");
    entries.append(entry);
  }
  catalogue.insert("versions", entries);
  QVERIFY(MetadataParser::ParseCatalogue(Json(catalogue)));
  for (const auto& id : {" ../outside", "../outside", "a/b", "bad ", "a:stream",
                         "AUX", "a\\b"}) {
    auto bad = catalogue;
    auto invalid = entries;
    auto entry = base;
    entry.insert("id", id);
    invalid.append(entry);
    bad.insert("versions", invalid);
    QVERIFY(!MetadataParser::ParseCatalogue(Json(bad)));
  }
}
void MinecraftTests::RealPublicationCrashRecovery() {
  Harness h;
  Fixture f(major_);
  const QString profile = QDir(h.profile).filePath("abrupt-crash");
  QDir().mkpath(profile);
  QVERIFY(Write(QDir(profile).filePath("fixture-catalogue.json"), f.catalogue));
  QProcess child;
  narcissus::qt::ConfigureConsoleOnlyHelper(child);
  child.start(QCoreApplication::applicationFilePath(),
              {"--crash-minecraft-publication", profile,
               f.http.io().fixture_origin.toString(), java_});
  QTRY_COMPARE_WITH_TIMEOUT(child.state(), QProcess::NotRunning, 15000);
  QCOMPARE(child.exitCode(), 77);
  VersionResult<QList<MinecraftInstalled>> recovered;
  auto task = h.Run([&](TaskContext& context) {
    recovered = MinecraftInstall::Recover(
        profile, QDir(profile).filePath("games"), context);
    return recovered.error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  QCOMPARE(recovered.value.size(), 1);
  AsyncRepository repository(QDir(profile).filePath("crash.sqlite"));
  QSignalSpy loaded(&repository, &AsyncRepository::loaded);
  repository.Start();
  QVERIFY(loaded.wait(5000));
  const auto snapshot = loaded[0][0].value<RepositorySnapshot>();
  QVERIFY(!snapshot.error);
  QCOMPARE(snapshot.instances.size(), size_t(0));
  QSignalSpy ack(&repository, &AsyncRepository::finished);
  repository.InsertInstances({recovered.value[0].instance});
  QVERIFY(ack.wait(5000));
  QVERIFY(!ack[0][1].value<domain::Error>());
}
void MinecraftTests::InstallationCommitFence() {
  for (const bool before : {true, false}) {
    for (const bool pause : {false, true}) {
      Harness h;
      Fixture fixture(major_);
      auto request = Request(h, fixture, java_);
      std::atomic<bool> reached{false}, release{false}, published{false};
      auto wait = [&] {
        reached.store(true);
        QElapsedTimer timer;
        timer.start();
        while (!release.load() && timer.elapsed() < 5000) QThread::msleep(1);
      };
      if (before) request.before_commit_observer = wait;
      request.publication_observer = [&](const QString&) {
        published.store(true);
        if (!before) wait();
      };
      auto result = std::make_shared<VersionResult<MinecraftInstalled>>();
      int ready = 0;
      QString registration;
      bool done = false, acknowledged = false;
      domain::TaskSummary terminal;
      connect(&h.coordinator, &TaskCoordinator::jobReady, this,
              [&](const QString&) {
                ++ready;
                QVERIFY(*result);
                registration =
                    h.repository.InsertInstances({result->value.instance});
              });
      connect(&h.repository, &AsyncRepository::finished, this,
              [&](const QString& ack, const domain::Error& error) {
                if (registration.isEmpty() || ack != registration) return;
                acknowledged = !error;
                if (!error) {
                  h.instances.Upsert(result->value.instance);
                  h.instances.SetLaunchable(request.instance_id, true);
                }
                h.coordinator.Finalize(QString::fromStdString(terminal.id),
                                       error);
              });
      connect(&h.coordinator, &TaskCoordinator::taskFinished, this,
              [&](const domain::TaskSummary& task) {
                if (task.history_persisted) {
                  terminal = task;
                  done = true;
                }
              });
      const QString id = h.coordinator.Submit(
          "Install commit boundary",
          [request, result](TaskContext& context) {
            *result = MinecraftInstall::Install(request, context);
            return result->error;
          },
          {15000, true});
      terminal.id = id.toStdString();
      QTRY_VERIFY_WITH_TIMEOUT(reached.load(), 10000);
      QVERIFY(!h.instances.IsLaunchable(request.instance_id));
      const bool accepted =
          pause ? h.coordinator.Pause(id) : h.coordinator.Cancel(id);
      release.store(
          true);  // Always release the fixture even when an assertion fails.
      QCOMPARE(accepted, before);
      QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
      QCOMPARE(published.load(), !before);
      QCOMPARE(ready, before ? 0 : 1);
      QCOMPARE(acknowledged, !before);
      QCOMPARE(h.instances.IsLaunchable(request.instance_id), !before);
      if (before) {
        QCOMPARE(terminal.state, pause ? domain::TaskState::kFailed
                                       : domain::TaskState::kCanceled);
        if (pause)
          QCOMPARE(QString::fromStdString(terminal.error.code),
                   QString("task.paused"));
        QVERIFY(!QFileInfo::exists(QDir(h.root).filePath(
            ".narcissus/instances/" + request.instance_id)));
      } else {
        QCOMPARE(terminal.state, domain::TaskState::kSucceeded);
        QVERIFY(terminal.history_persisted);
      }
    }
  }
  // The installation fence must not change ordinary jobs' late cancellation.
  Harness ordinary;
  std::atomic<bool> work_done{false}, release{false};
  bool done = false;
  domain::TaskSummary terminal;
  connect(&ordinary.coordinator, &TaskCoordinator::taskFinished, this,
          [&](const domain::TaskSummary& task) {
            if (task.history_persisted) {
              terminal = task;
              done = true;
            }
          });
  const QString id =
      ordinary.coordinator.Submit("Ordinary late cancel", [&](TaskContext&) {
        work_done.store(true);
        QElapsedTimer timer;
        timer.start();
        while (!release.load() && timer.elapsed() < 5000) QThread::msleep(1);
        return domain::Error{};
      });
  QTRY_VERIFY(work_done.load());
  const bool accepted = ordinary.coordinator.Cancel(id);
  release.store(true);
  QVERIFY(accepted);
  QTRY_VERIFY(done);
  QCOMPARE(terminal.state, domain::TaskState::kCanceled);
}
void MinecraftTests::RecoveryRetryKeepsOperation() {
  Harness h;
  Fixture fixture(major_);
  MinecraftService service(&h.coordinator, &h.repository, &h.instances,
                           &h.settings, h.profile);
  service.SetFixtureIo(fixture.http.io());
  QVERIFY(!service.refresh().isEmpty());
  QTRY_VERIFY(!service.busy());
  QVERIFY(
      !service
           .install("fixture", "Registered A", "TestPlayer", "official", java_)
           .isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 15000);
  const QString first = service.currentId();
  QVERIFY(h.instances.IsLaunchable(first));
  auto second = Request(h, fixture, java_);
  second.name = "Published B";
  auto task = h.Run([second](TaskContext& context) {
    return MinecraftInstall::Install(second, context).error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  QVERIFY(!h.instances.Find(second.instance_id));
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "CREATE TRIGGER reject_recovery BEFORE INSERT ON instances BEGIN "
              "SELECT RAISE(FAIL,'fixture registration failure'); END"));
  QVERIFY(!service.recover().isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 15000);
  QCOMPARE(service.status(), QString("failed"));
  QCOMPARE(h.instances.count(), 1);
  QVERIFY(!h.instances.IsLaunchable(second.instance_id));
  QVERIFY(Sql(QDir(h.profile).filePath("db.sqlite"),
              "DROP TRIGGER reject_recovery"));
  const auto network = fixture.http.counts;
  bool sql_ack = false;
  connect(&h.repository, &AsyncRepository::instancesSaved, this,
          [&](const std::vector<domain::InstanceSummary>& entries) {
            for (const auto& entry : entries)
              if (entry.id == second.instance_id.toStdString()) sql_ack = true;
          });
  connect(&h.instances, &QAbstractItemModel::dataChanged, this,
          [&](const QModelIndex&, const QModelIndex&, const QList<int>&) {
            if (h.instances.IsLaunchable(second.instance_id)) QVERIFY(sql_ack);
          });
  domain::TaskSummary retried;
  connect(&h.coordinator, &TaskCoordinator::taskFinished, this,
          [&](const domain::TaskSummary& result) {
            if (result.history_persisted) retried = result;
          });
  const QString retry_id = service.retry();
  QVERIFY(!retry_id.isEmpty());
  QVERIFY(!h.instances.IsLaunchable(second.instance_id));
  QTRY_VERIFY_WITH_TIMEOUT(!service.busy(), 15000);
  QCOMPARE(QString::fromStdString(retried.id), retry_id);
  QCOMPARE(QString::fromStdString(retried.title),
           QString("Recover installed instances"));
  QCOMPARE(retried.state, domain::TaskState::kSucceeded);
  QVERIFY(sql_ack);
  QCOMPARE(h.instances.count(), 2);
  QVERIFY(h.instances.IsLaunchable(first));
  QVERIFY(h.instances.IsLaunchable(second.instance_id));
  QCOMPARE(fixture.http.counts, network);
}
void MinecraftTests::EncodedAndIncompleteSecretRedaction() {
  const auto identity = MinecraftOfflineIdentity("TestPlayer").value;
  const QString encoded_uuid =
      '%' +
      QString::fromLatin1(QByteArray(1, identity.uuid[0].toLatin1()).toHex()) +
      identity.uuid.mid(1);
  const QByteArray text =
      ("complete useful log\n%54estPlayer\n%2554estPlayer\n" + encoded_uuid +
       '\n' + identity.uuid.toUpper() + "\n100% useful\n")
          .toUtf8();
  for (int split = 0; split <= text.size(); ++split) {
    GameOutputRedactor redactor({"%54estPlayer", encoded_uuid});
    auto lines = redactor.Feed(text.left(split));
    lines += redactor.Feed(text.mid(split), true);
    const QString safe = lines.join('\n');
    QVERIFY(!safe.contains(identity.player_name));
    QVERIFY(!safe.contains(identity.uuid, Qt::CaseInsensitive));
    QVERIFY(!safe.contains("%54estPlayer"));
    QVERIFY(!safe.contains(encoded_uuid));
    QVERIFY(safe.contains("complete useful log"));
    QVERIFY(safe.contains("100% useful"));
  }
  for (const auto& partial :
       {QByteArray("TestPlay"), QByteArray("prefix %54estPlay"),
        QByteArray("known-sensitive-full")}) {
    for (int split = 0; split <= partial.size(); ++split) {
      GameOutputRedactor redactor(
          {identity.player_name, "known-sensitive-full-value"});
      auto lines =
          redactor.Feed("preserved complete log\n" + partial.left(split));
      lines += redactor.Feed(partial.mid(split), true);
      QCOMPARE(lines.size(), 2);
      QCOMPARE(lines[0], QString("preserved complete log"));
      QCOMPARE(lines[1], QString("[redacted: incomplete line]"));
      QVERIFY(!lines.join('\n').contains("TestPlay"));
      QVERIFY(!lines.join('\n').contains("known-sensitive-full"));
    }
  }
  GameOutputRedactor bytes({identity.player_name, identity.uuid});
  QStringList lines;
  for (const char byte : text) lines += bytes.Feed(QByteArray(1, byte));
  lines += bytes.Feed({}, true);
  QVERIFY(!lines.join('\n').contains(identity.player_name));
}
void MinecraftTests::StoredEncodedIdentityRedaction() {
  Harness h;
  const auto identity = MinecraftOfflineIdentity("TestPlayer").value;
  const QString encoded_uuid =
      '%' +
      QString::fromLatin1(QByteArray(1, identity.uuid[0].toLatin1()).toHex()) +
      identity.uuid.mid(1);
  MinecraftPrepared request;
  request.arguments.java_executable = java_;
  request.arguments.process_arguments = {
      "-cp",
      QString(NARCISSUS_MINECRAFT_FIXTURE_ROOT) + "/owned-client.jar",
      "OwnedClient",
      "%54estPlayer",
      encoded_uuid,
      "%2554estPlayer",
      "--secret-prefix"};
  request.game_directory = h.profile;
  request.log_file = QDir(h.profile).filePath("encoded-output.log");
  request.secrets = {identity.player_name, identity.uuid};
  AsyncGameProcessService process;
  QVERIFY(process.Start(request));
  QTRY_COMPARE_WITH_TIMEOUT(process.state(), QString("exited"), 10000);
  QCOMPARE(process.exitCode(), 0);
  const auto disk = Bytes(request.log_file);
  for (const auto& secret :
       {identity.player_name, identity.uuid, QString("%54estPlayer"),
        encoded_uuid, QString("TestPlay")}) {
    QVERIFY2(!process.output().contains(secret), qPrintable(secret));
    QVERIFY2(!disk.contains(secret.toUtf8()), qPrintable(secret));
  }
  QVERIFY(process.output().contains("OWNED_CLIENT_INITIALIZED"));
  QVERIFY(disk.contains("OWNED_CLIENT_INITIALIZED"));
  QVERIFY(disk.contains("[redacted: incomplete line]"));
  QVERIFY(!disk.contains("INCOMPLETE_PREFIX"));
}
void MinecraftTests::NativeInventoryRequiresVerifiedArchive() {
  Harness h;
  Fixture fixture(major_);
  fixture.native = Zip({{"META-INF/ignored.txt", "excluded"},
                        {"owned.dll", "verified native payload"},
                        {"readme.txt", "native readme"}});
  fixture.Build();
  auto request = Request(h, fixture, java_);
  VersionResult<MinecraftInstalled> installed;
  auto task = h.Run([request, &installed](TaskContext& context) {
    installed = MinecraftInstall::Install(request, context);
    return installed.error;
  });
  QVERIFY2(!task.error, task.error.code.c_str());
  const QString dir =
      QString::fromStdString(installed.value.instance.directory);
  const QString manifest_path = QDir(dir).filePath("ready.json");
  const QByteArray original = Bytes(manifest_path);
  const auto base = QJsonDocument::fromJson(original).object();
  const auto records = base.value("natives").toArray();
  QCOMPARE(records.size(), 2);
  auto validate = [&] {
    auto prepared = h.Run([&](TaskContext& context) {
      return MinecraftInstall::Prepare(h.profile, h.root,
                                       installed.value.instance, context)
          .error;
    });
    auto recovered = h.Run([&](TaskContext& context) {
      return MinecraftInstall::Recover(h.profile, h.root, context).error;
    });
    return std::pair(prepared, recovered);
  };
  auto valid = validate();
  QVERIFY(!valid.first.error);
  QVERIFY(!valid.second.error);
  for (const auto& mutation :
       {"missing", "extra", "case", "conflict", "digest", "size"}) {
    auto manifest = base;
    auto changed = records;
    int dll = 0;
    while (changed[dll].toObject().value("path") != "owned.dll") ++dll;
    auto entry = changed[dll].toObject();
    if (QString(mutation) == "missing") {
      changed.removeAt(dll);
      const QString from = QDir(dir).filePath("natives/owned.dll");
      const QString to = QDir(dir).filePath("owned.dll.fixture-held");
      QVERIFY(QFile::rename(from, to));
    } else if (QString(mutation) == "extra") {
      entry.insert("path", "extra.dll");
      changed.append(entry);
      QVERIFY(Write(QDir(dir).filePath("natives/extra.dll"),
                    "verified native payload"));
    } else if (QString(mutation) == "case") {
      entry.insert("path", "Owned.dll");
      changed[dll] = entry;
    } else if (QString(mutation) == "conflict") {
      entry.insert("path", "OWNED.dll");
      changed[(dll + 1) % changed.size()] = entry;
    } else if (QString(mutation) == "digest") {
      entry.insert("sha1", QString::fromLatin1(Sha1("tampered native")));
      changed[dll] = entry;
      QVERIFY(
          Write(QDir(dir).filePath("natives/owned.dll"), "tampered native"));
      entry.insert("size", 15);
      changed[dll] = entry;
    } else {
      entry.insert("size", entry.value("size").toInteger() + 1);
      changed[dll] = entry;
    }
    manifest.insert("natives", changed);
    QVERIFY(Write(manifest_path, Json(manifest)));
    const auto bad = validate();
    QVERIFY(bad.first.error);
    QVERIFY(bad.second.error);
    // Restore only explicitly named fixture data; no assets/build cleanup.
    if (QString(mutation) == "missing")
      QVERIFY(QFile::rename(QDir(dir).filePath("owned.dll.fixture-held"),
                            QDir(dir).filePath("natives/owned.dll")));
    if (QString(mutation) == "extra")
      QVERIFY(QFile::rename(QDir(dir).filePath("natives/extra.dll"),
                            QDir(dir).filePath("extra.dll.fixture-held")));
    if (QString(mutation) == "digest")
      QVERIFY(Write(QDir(dir).filePath("natives/owned.dll"),
                    "verified native payload"));
    QVERIFY(Write(manifest_path, original));
  }
  // Even with an unchanged manifest, an unexpected on-disk native is rejected.
  QVERIFY(Write(QDir(dir).filePath("natives/unlisted.dll"), "extra"));
  const auto bad = validate();
  QVERIFY(bad.first.error);
  QVERIFY(bad.second.error);
  QVERIFY(QFile::rename(QDir(dir).filePath("natives/unlisted.dll"),
                        QDir(dir).filePath("unlisted.dll.fixture-held")));
  valid = validate();
  QVERIFY(!valid.first.error);
  QVERIFY(!valid.second.error);
}
void MinecraftTests::FinalizationCancellationBoundary() {
  Harness h;
  QString id;
  bool ready = false;
  domain::TaskSummary terminal;
  bool done = false;
  connect(&h.coordinator, &TaskCoordinator::jobReady, this,
          [&](const QString& job) {
            QCOMPARE(job, id);
            ready = true;
          });
  connect(&h.coordinator, &TaskCoordinator::taskFinished, this,
          [&](const domain::TaskSummary& task) {
            if (task.history_persisted) {
              terminal = task;
              done = true;
            }
          });
  id = h.coordinator.Submit("Post-publication SQL gate",
                            [](TaskContext&) { return domain::Error{}; },
                            {10000, true});
  QTRY_VERIFY(ready);
  QVERIFY(!done);
  QVERIFY(!h.coordinator.Cancel(id));
  QVERIFY(h.coordinator.Finalize(
      id,
      MakeError("minecraft.registration", "Fixture rejected registration.")));
  QTRY_VERIFY(done);
  QCOMPARE(terminal.state, domain::TaskState::kFailed);
  QVERIFY(terminal.history_persisted);
}
}  // namespace narcissus::qt
// --live-minecraft-test is intentionally separate from default CTest. It uses
// the real catalogue/installer/process and keeps all evidence under
// build/.local.
namespace domain = narcissus::domain;
int LiveMinecraft(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  using namespace narcissus::qt;
  const QString root = argc > 4 ? QString::fromLocal8Bit(argv[4])
                                : QDir(QString(NARCISSUS_MINECRAFT_LIVE_ROOT))
                                      .filePath("minecraft-live-" + NewId());
  const QString allowed =
      QDir::cleanPath(QString(NARCISSUS_MINECRAFT_LIVE_ROOT));
  if (!IsSafeStoragePath(root) ||
      !QDir::cleanPath(root).startsWith(allowed + "/", Qt::CaseInsensitive))
    return 2;
  QDir().mkpath(root);
  AsyncRepository repository(QDir(root).filePath("narcissus.sqlite"));
  QSignalSpy loaded(&repository, &AsyncRepository::loaded);
  repository.Start();
  if (!loaded.wait(5000)) return 2;
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  MinecraftCatalogue catalogue;
  MinecraftInstalled installed;
  MinecraftPrepared prepared;
  domain::TaskSummary terminal;
  bool done = false;
  QObject::connect(&coordinator, &TaskCoordinator::taskFinished, &app,
                   [&](const domain::TaskSummary& task) {
                     if (task.history_persisted) {
                       terminal = task;
                       done = true;
                     }
                   });
  const QString version =
      argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString("rd-132211");
  const QString java = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
  auto id = coordinator.Submit(
      "Live Minecraft installation",
      [root, version, java, &catalogue, &installed,
       &prepared](TaskContext& context) {
        auto fetched = MinecraftInstall::Catalogue(root, true, context);
        if (!fetched) return fetched.error;
        catalogue = fetched.value;
        MinecraftInstallRequest r;
        r.profile = root;
        r.game_root = QDir(root).filePath("games");
        r.instance_id = NewId();
        r.name = version;
        r.player = "Player";
        r.version = version;
        r.catalogue = catalogue.bytes;
        r.java_executable = java;
        auto result = MinecraftInstall::Install(r, context);
        if (!result) return result.error;
        installed = result.value;
        auto launch = MinecraftInstall::Prepare(root, r.game_root,
                                                installed.instance, context);
        if (!launch) return launch.error;
        prepared = launch.value;
        return domain::Error{};
      },
      {60 * 60 * 1000, true});
  QObject::connect(
      &coordinator, &TaskCoordinator::jobReady, &app, [&](const QString& task) {
        const QString registration =
            repository.InsertInstances({installed.instance});
        auto request = std::make_shared<QString>(registration);
        QObject::connect(
            &repository, &AsyncRepository::finished, &coordinator,
            [&, request, task](const QString& ack, const domain::Error& error) {
              if (ack == *request) coordinator.Finalize(task, error);
            });
      });
  QElapsedTimer timer;
  timer.start();
  while (!done && timer.elapsed() < 60 * 60 * 1000) {
    QCoreApplication::processEvents();
    QThread::msleep(1);
  }
  QFile evidence(QDir(root).filePath("live-result.txt"));
  if (!evidence.open(QIODevice::WriteOnly)) return 6;
  evidence.write("Evidence root: " + root.toUtf8() + "\n");
  if (!done || terminal.error) {
    evidence.write("Installation: " +
                   QByteArray::fromStdString(terminal.error.code) + "\n");
    evidence.flush();
    coordinator.BeginShutdown();
    return 3;
  }
  AsyncGameProcessService process;
  if (!process.Start(prepared)) return 4;
  timer.restart();
  while (timer.elapsed() < 90000 && process.state() != "exited" &&
         process.state() != "crashed" && process.state() != "stopped" &&
         process.state() != "startFailed") {
    QCoreApplication::processEvents();
    QThread::msleep(2);
  }
  evidence.write(
      "Installed: " + QByteArray::fromStdString(installed.instance.directory) +
      "\nJava PID: " + QByteArray::number(process.processId()) +
      "\nState: " + process.state().toUtf8() +
      "\nExit: " + QByteArray::number(process.exitCode()) +
      "\nLauncher log: " + process.logFile().toUtf8() + "\nClient log: " +
      QDir(prepared.game_directory).filePath("logs/latest.log").toUtf8() +
      "\n");
  evidence.flush();
  if (process.active()) {
    evidence.write("Stop requested by live harness after observation\n");
    process.stop();
    timer.restart();
    while (process.active() && timer.elapsed() < 5000) {
      QCoreApplication::processEvents();
      QThread::msleep(2);
    }
  }
  evidence.write("Final state: " + process.state().toUtf8() + "\nFinal exit: " +
                 QByteArray::number(process.exitCode()) + "\n");
  evidence.flush();
  coordinator.BeginShutdown();
  return process.processId() > 0 ? 0 : 5;
}
int CrashPublication(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  using namespace narcissus::qt;
  if (argc != 5) return 2;
  const QString profile = QString::fromLocal8Bit(argv[2]);
  MinecraftInstallRequest request;
  request.profile = profile;
  request.game_root = QDir(profile).filePath("games");
  request.instance_id = NewId();
  request.name = "Crash fixture";
  request.version = "fixture";
  QFile catalogue(QDir(profile).filePath("fixture-catalogue.json"));
  if (!catalogue.open(QIODevice::ReadOnly) ||
      catalogue.size() > 16 * 1024 * 1024)
    return 2;
  request.catalogue = catalogue.readAll();
  request.java_executable = QString::fromLocal8Bit(argv[4]);
  request.io.http.allow_loopback_http_for_tests = true;
  request.io.fixture_origin = QUrl(QString::fromLocal8Bit(argv[3]));
  request.publication_observer = [](const QString&) {
#ifdef Q_OS_WIN
    TerminateProcess(GetCurrentProcess(), 77);
#else
    std::_Exit(77);
#endif
  };
  AsyncRepository repository(QDir(profile).filePath("crash.sqlite"));
  QSignalSpy loaded(&repository, &AsyncRepository::loaded);
  repository.Start();
  if (!loaded.wait(5000)) return 3;
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  QObject::connect(&coordinator, &TaskCoordinator::taskFinished, &app,
                   [&](const domain::TaskSummary&) { app.exit(4); });
  coordinator.Submit("Crash after publication",
                     [request](TaskContext& context) {
                       return MinecraftInstall::Install(request, context).error;
                     });
  QTimer::singleShot(15000, &app, [&] { app.exit(5); });
  return app.exec();
}
int main(int argc, char** argv) {
  if (narcissus::qt::HasTestArgument(argc, argv, "--live-minecraft-test") &&
      !narcissus::qt::LiveMinecraftTestAllowed(NARCISSUS_LIVE_TESTS_ENABLED)) {
    std::fputs(
        "Live Minecraft desktop test refused before application creation: "
        "requires NARCISSUS_LIVE_TESTS and explicit "
        "NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP=1.\n",
        stderr);
    return 64;
  }
  if (argc > 1 && QByteArray(argv[1]) == "--crash-minecraft-publication")
    return CrashPublication(argc, argv);
  if (argc > 1 && QByteArray(argv[1]) == "--live-minecraft-test")
    return LiveMinecraft(argc, argv);
  QCoreApplication app(argc, argv);
  narcissus::qt::MinecraftTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "minecraft_tests.moc"
