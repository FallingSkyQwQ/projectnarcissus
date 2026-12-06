// SPDX-License-Identifier: GPL-3.0-only
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSemaphore>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTranslator>
#include <QtConcurrentRun>
#include <atomic>
#include <stdexcept>
#include <thread>

#include "qt/platform/helper_console.h"
#include "qt/platform/shutdown_guard.h"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "qt/application/application_facade.h"

namespace narcissus::qt {
namespace {
bool WaitForUnlock(const QString& path) {
  QElapsedTimer timer;
  timer.start();
  while (QFileInfo::exists(path + ".lock") && timer.elapsed() < 5000)
    QTest::qWait(1);
  return !QFileInfo::exists(path + ".lock");
}
class TestProfile : public QTemporaryDir {
 public:
  ~TestProfile() {
    // The application never joins a SQL worker on a live UI. Tests wait here,
    // after local services die, so temporary directories cannot race shutdown.
    QElapsedTimer timer;
    timer.start();
    for (;;) {
      bool locked = false;
      QDirIterator locks(path(), {"*.lock"}, QDir::Files,
                         QDirIterator::Subdirectories);
      while (locks.hasNext()) {
        locks.next();
        locked = true;
      }
      if (!locked && QSqlDatabase::connectionNames().isEmpty()) break;
      if (timer.elapsed() >= 5000) break;
      QTest::qWait(1);
    }
  }
};
struct SqlResult {
  bool ok = false;
  QVariantList values;
  Qt::HANDLE thread = nullptr;
};
// Fixture connections, like production connections, never live on the UI
// thread.
SqlResult FixtureSql(const QString& path, const QStringList& commands,
                     const QString& select = {}) {
  auto future = QtConcurrent::run([path, commands, select] {
    SqlResult result;
    result.thread = QThread::currentThreadId();
    const QString name = "fixture-" + NewId();
    {
      auto db = QSqlDatabase::addDatabase("QSQLITE", name);
      db.setDatabaseName(path);
      result.ok = db.open();
      {
        QSqlQuery query(db);
        for (const auto& command : commands)
          result.ok = result.ok && query.exec(command);
        if (!select.isEmpty()) {
          result.ok = result.ok && query.exec(select) && query.next();
          if (result.ok) result.values.append(query.value(0));
        }
      }
      db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return result;
  });
  while (!future.isFinished()) QTest::qWait(1);
  return future.result();
}
QByteArray Bytes(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
RepositorySnapshot Load(AsyncRepository& repository) {
  QSignalSpy spy(&repository, &AsyncRepository::loaded);
  repository.Start();
  if (spy.isEmpty() && !spy.wait(5000))
    return {{}, {}, MakeError("test.timeout", "Load timed out.")};
  return qvariant_cast<RepositorySnapshot>(spy.front().front());
}
domain::Error Await(QSignalSpy& spy, const QString& request) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < 5000) {
    for (const auto& args : spy) {
      if (args[0].toString() == request)
        return qvariant_cast<domain::Error>(args[1]);
    }
    QTest::qWait(5);
  }
  return MakeError("test.timeout", "Request timed out.");
}
domain::InstanceSummary Instance(const QString& directory) {
  return {NewId().toStdString(), "Instance", "1.21", directory.toStdString(),
          QDateTime::currentMSecsSinceEpoch()};
}
domain::TaskSummary Task() {
  domain::TaskSummary task;
  task.id = NewId().toStdString();
  task.title = "Measured operation";
  task.created_at = QDateTime::currentMSecsSinceEpoch();
  task.updated_at = task.created_at;
  return task;
}
QStringList VersionOne() {
  return {
      QString("PRAGMA application_id=%1").arg(AsyncRepository::kApplicationId),
      "PRAGMA user_version=1",
      "CREATE TABLE instances(id TEXT PRIMARY KEY,name TEXT,version "
      "TEXT,directory TEXT,created_at INTEGER)",
      "CREATE TABLE tasks(id TEXT PRIMARY KEY,title TEXT,state "
      "INTEGER,completed INTEGER,total INTEGER,"
      "created_at INTEGER,finished_at INTEGER,error_code TEXT,error_message "
      "TEXT,error_context TEXT)"};
}
}  // namespace
class FoundationTests : public QObject {
  Q_OBJECT
 private slots:
  void initTestCase() { QTest::failOnWarning(); }
  void CredentialOptionsReachSafeLogs_data();
  void CredentialOptionsReachSafeLogs();
#ifdef Q_OS_WIN
  void JunctionProfileBoundaries_data();
  void JunctionProfileBoundaries();
  void JunctionStorageOutputs();
#endif
  void TerminalPersistenceRequiresAcknowledgment();
  void DeadlineAndAdmissionDuringShutdown();
  void WholeProcessShutdownIsBounded_data();
  void WholeProcessShutdownIsBounded();
#ifdef NARCISSUS_TEST_CATALOGS
  void KnownErrorsTranslateAtBoundary();
#endif
  void ProfileModes();
  void UnsafeProfilePaths_data();
  void UnsafeProfilePaths();
  void EmptyDatabaseAndConnectionOwnership();
  void NewerSchemaIsUntouched();
  void UnknownDatabaseIsUntouched();
  void MigrationPreservesRecords();
  void MigrationRollsBackOnFailure();
  void InvalidOldDataIsUntouched();
  void InstanceTransactionsAndDuplicates();
  void TasksValidateAndRejectLateTransitions();
  void RuntimeNewerSchemaIsProtected();
  void StartupInterruption();
  void DatabaseLockAndResponsiveOwner();
  void RepositoryDestructionDoesNotBlock();
  void CoordinatorRunsMeasuredWork();
  void ProgressIsBoundedAndNotWrittenPerTick();
  void QueuedCancellationDoesNotRun();
  void LateSuccessLosesToAcceptedCancellation();
  void WorkerFailureAndException();
  void TaskRejectionDoesNotInventHistory();
  void ReentrantModelConsumer();
  void CoordinatorDestructionDoesNotWaitForWork();
  void AnotherProcessCannotRecoverLiveTasks();
  void Redaction_data();
  void Redaction();
  void StructuredRedaction();
  void LoggerRotatesAndBoundsConcurrentWrites();
  void LoggerFailureIsSafe();
  void IncrementalModelSignals();
  void FacadeLoadsAndPublishesRealRecords();
  void UnsupportedPreferencesBlockInitialization();
#ifdef NARCISSUS_TEST_APP
  void SmokeOverridesProfileArguments();
#endif
};
void FoundationTests::CredentialOptionsReachSafeLogs_data() {
  QTest::addColumn<QString>("input");
  for (const auto& input :
       {"--accessToken keep-me-private", "secret: keep-me-private",
        "--clientSecret 'keep-me-private with spaces'",
        "--password \"keep-me-private\"", "sessionKey keep-me-private",
        "credentials_secret=keep-me-private", "Set-Cookie keep-me-private",
        "--authorization keep-me-private", "refreshToken keep-me-private",
        "\"session.id\": keep-me-private",
        "\"custom secret\": keep-me-private"}) {
    QTest::newRow(input) << QString(input);
  }
}
void FoundationTests::CredentialOptionsReachSafeLogs() {
  QFETCH(QString, input);
  const auto safe = SafeError({"operation.failed",
                               input.toStdString(),
                               {{"command", input.toStdString()}}});
  QVERIFY(safe.message.find("keep-me-private") == std::string::npos);
  QVERIFY(safe.context.at("command").find("keep-me-private") ==
          std::string::npos);
  TestProfile temp;
  {
    LocalLogger logger(temp.path());
    QVERIFY(logger.Log("info", input,
                       {{"command", input}, {"secret", "keep-me-private"}}));
    QVERIFY(logger.LogError({"operation.failed",
                             input.toStdString(),
                             {{"command", input.toStdString()}}}));
    QVERIFY(logger.WaitForIdle());
    QVERIFY(!logger.lastError());
  }
  const auto bytes = Bytes(temp.filePath("narcissus.0.jsonl"));
  QVERIFY(!bytes.isEmpty());
  QVERIFY(!bytes.contains("keep-me-private"));
  for (const auto& line : bytes.split('\n'))
    if (!line.isEmpty()) QVERIFY(QJsonDocument::fromJson(line).isObject());
}
#ifdef Q_OS_WIN
class Junction {
 public:
  bool Create(QString link, const QString& target) {
    link_ = std::move(link);
    QProcess process;
    narcissus::qt::ConfigureConsoleOnlyHelper(process);
    process.start("cmd.exe",
                  {"/d", "/c", "mklink", "/J", QDir::toNativeSeparators(link_),
                   QDir::toNativeSeparators(target)});
    return process.waitForFinished(5000) && process.exitCode() == 0 &&
           QFileInfo(link_).isJunction();
  }
  ~Junction() {
    // Remove ONLY the reparse directory itself. Never recursively traverse it.
    if (!link_.isEmpty() && QFileInfo(link_).isJunction())
      RemoveDirectoryW(
          reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(link_).utf16()));
  }

 private:
  QString link_;
};
void FoundationTests::JunctionProfileBoundaries_data() {
  QTest::addColumn<QString>("entry");
  for (const auto& entry : {"root", "ancestor", "logs", "games",
                            "settings.json", "narcissus.sqlite"})
    QTest::newRow(entry) << QString(entry);
}
void FoundationTests::JunctionProfileBoundaries() {
  QFETCH(QString, entry);
  TestProfile base, outside;
  QFile marker(outside.filePath("marker"));
  QVERIFY(marker.open(QIODevice::WriteOnly));
  marker.write("untouched");
  marker.close();
  QFile log(outside.filePath("narcissus.0.jsonl"));
  QVERIFY(log.open(QIODevice::WriteOnly));
  log.write(QByteArray(20000, 'x'));
  log.close();
  const auto names =
      QDir(outside.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
  const auto original = Bytes(log.fileName());
  QString root = base.filePath("profile");
  QVERIFY(QDir().mkpath(root));
  auto paths = ResolveProfilePaths(root).paths;
  Junction junction;
  if (entry == "root" || entry == "ancestor") {
    const auto link = base.filePath("link");
    QVERIFY(junction.Create(link, outside.path()));
    root = entry == "root" ? link : link + "/nested";
    paths = {root,
             root + "/settings.json",
             root + "/narcissus.sqlite",
             root + "/games",
             root + "/logs",
             {},
             false};
  } else {
    QVERIFY(junction.Create(root + '/' + entry, outside.path()));
  }
  QVERIFY(ResolveProfilePaths(root).error);
  {
    ApplicationFacade facade(paths);
    QTRY_VERIFY(!facade.loading());
    QVERIFY(!facade.ready());
    QVERIFY(facade.errorCode() == "profile.link" ||
            facade.errorCode() == "profile.unsupported");
    QVERIFY(
        !facade.settings()->setTheme("dark") ||
        (entry != "root" && entry != "ancestor" && entry != "settings.json"));
    QVERIFY(facade.logger()->WaitForIdle());
  }
  if (entry == "root" || entry == "ancestor" || entry == "logs") {
    LocalLogger logger(paths.logs, {16384, 2, 256});
    for (int i = 0; i < 30; ++i)
      logger.Log("info", "event", {{"body", QString(1000, 'x')}});
    QTRY_VERIFY(logger.lastError());
    QVERIFY(logger.WaitForIdle());
  }
  QCOMPARE(Bytes(marker.fileName()), "untouched");
  QCOMPARE(Bytes(log.fileName()), original);
  QCOMPARE(
      QDir(outside.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
      names);
}
void FoundationTests::JunctionStorageOutputs() {
  TestProfile base, outside;
  QFile marker(outside.filePath("marker"));
  QVERIFY(marker.open(QIODevice::WriteOnly));
  marker.write("untouched");
  marker.close();
  const auto names =
      QDir(outside.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
  const QString logs = base.filePath("logs");
  QVERIFY(QDir().mkpath(logs));
  for (const auto& entry : {"writer.lock", "narcissus.0.jsonl"}) {
    Junction junction;
    QVERIFY(junction.Create(logs + '/' + entry, outside.path()));
    LocalLogger logger(logs);
    logger.Log("info", "event");
    QTRY_VERIFY(logger.lastError());
    QVERIFY(logger.WaitForIdle());
  }
  for (const auto& suffix : {".lock", "-journal", "-wal", "-shm"}) {
    const QString path = base.filePath("narcissus.sqlite");
    Junction junction;
    QVERIFY(junction.Create(path + suffix, outside.path()));
    AsyncRepository repository(path);
    QCOMPARE(Load(repository).error.code, "storage.path");
  }
  QCOMPARE(Bytes(marker.fileName()), "untouched");
  QCOMPARE(
      QDir(outside.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot),
      names);
}
#endif
void FoundationTests::TerminalPersistenceRequiresAcknowledgment() {
  TestProfile temp;
  const auto profile = ResolveProfilePaths(temp.path());
  ApplicationFacade facade(profile.paths);
  QTRY_VERIFY(facade.ready());
  QVERIFY(FixtureSql(
              profile.paths.database,
              {"CREATE TRIGGER refuse_success BEFORE UPDATE OF state ON tasks "
               "WHEN NEW.state=2 BEGIN SELECT RAISE(ABORT,'blocked'); END;"})
              .ok);
  QSignalSpy changed(facade.coordinator(), &TaskCoordinator::taskChanged);
  QSignalSpy done(facade.coordinator(), &TaskCoordinator::taskFinished);
  std::atomic<int> runs{0};
  const QString id =
      facade.coordinator()->Submit("Measured work", [&](TaskContext& context) {
        ++runs;
        context.ReportProgress(3, 3);
        return domain::Error{};
      });
  QTRY_COMPARE(done.count(), 1);
  auto failed = qvariant_cast<domain::TaskSummary>(done.front().front());
  QCOMPARE(failed.state, domain::TaskState::kFailed);
  QCOMPARE(failed.error.code, "task.persistence");
  QCOMPARE(facade.errorCode(), "task.persistence");
  QVERIFY(!failed.history_persisted);
  QVERIFY(failed.can_retry_persistence);
  QCOMPARE(facade.tasks()->Find(id)->state, domain::TaskState::kFailed);
  for (const auto& args : changed)
    QVERIFY(qvariant_cast<domain::TaskSummary>(args[0]).state !=
            domain::TaskState::kSucceeded);
  QCOMPARE(FixtureSql(profile.paths.database, {}, "SELECT state FROM tasks")
               .values.front()
               .toInt(),
           1);
  QVERIFY(facade.retryTaskPersistence(id));
  QVERIFY(!facade.retryTaskPersistence(id));
  QTRY_COMPARE(done.count(), 2);
  QCOMPARE(qvariant_cast<domain::TaskSummary>(done.back()[0]).error.code,
           "task.persistence");
  QVERIFY(
      FixtureSql(profile.paths.database, {"DROP TRIGGER refuse_success"}).ok);
  QVERIFY(facade.retryTaskPersistence(id));
  QTRY_COMPARE(done.count(), 3);
  const auto result = qvariant_cast<domain::TaskSummary>(done.back()[0]);
  QCOMPARE(result.state, domain::TaskState::kSucceeded);
  QVERIFY(result.history_persisted);
  QVERIFY(!result.error);
  QVERIFY(!facade.retryTaskPersistence(id));
  QVERIFY(facade.error().isEmpty());
  QCOMPARE(runs.load(), 1);
  for (const auto& args : changed) {
    const auto task = qvariant_cast<domain::TaskSummary>(args[0]);
    if (task.state == domain::TaskState::kSucceeded)
      QVERIFY(task.history_persisted && !task.finalizing);
  }
}
void FoundationTests::DeadlineAndAdmissionDuringShutdown() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  QVERIFY(!Load(repository).error);
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  QSignalSpy done(&coordinator, &TaskCoordinator::taskFinished);
  std::atomic<bool> saw_deadline{false};
  coordinator.Submit("Bounded work",
                     [&](TaskContext& context) {
                       while (!context.Checkpoint()) QThread::msleep(5);
                       saw_deadline = context.DeadlineExceeded();
                       return context.Checkpoint();
                     },
                     {100});
  QTRY_COMPARE(done.count(), 1);
  QVERIFY(saw_deadline.load());
  QCOMPARE(qvariant_cast<domain::TaskSummary>(done.front()[0]).error.code,
           "task.deadline");
  coordinator.BeginShutdown();
  coordinator.SetReady(true);
  QVERIFY(coordinator
              .Submit("Rejected", [](TaskContext&) { return domain::Error{}; })
              .isEmpty());
  QVERIFY(coordinator.shutdownReady());
}
void FoundationTests::WholeProcessShutdownIsBounded_data() {
  QTest::addColumn<QString>("mode");
  QTest::newRow("live-coordinator") << QString("--shutdown-probe");
  QTest::newRow("destroyed-services-live-worker")
      << QString("--orphan-shutdown-probe");
}
void FoundationTests::WholeProcessShutdownIsBounded() {
  QFETCH(QString, mode);
  TestProfile temp;
  QProcess process;
  narcissus::qt::ConfigureConsoleOnlyHelper(process);
  QElapsedTimer timer;
  timer.start();
  process.start(QCoreApplication::applicationFilePath(), {mode, temp.path()});
  QVERIFY(process.waitForStarted(5000));
  QTRY_VERIFY(QFileInfo::exists(temp.filePath("worker-entered")));
  QCOMPARE(Bytes(temp.filePath("worker-entered")), "uncooperative-6000ms");
  {
    AsyncRepository contender(temp.filePath("tasks.sqlite"));
    QCOMPARE(Load(contender).error.code, "storage.busy");
  }
  QVERIFY(process.waitForFinished(4500));
  QCOMPARE(process.exitCode(), ProcessShutdownGuard::kTimeoutExitCode);
  qInfo(
      "Whole-process exit with a 6000ms uncooperative worker: %lldms, exit=%d",
      static_cast<long long>(timer.elapsed()), process.exitCode());
  QVERIFY2(timer.elapsed() < 4000,
           qPrintable(QString::number(timer.elapsed())));
  // The process actually exited, including its production guard. The worker
  // was never released/replaced by a cooperative fixture. Dead-owner recovery
  // must now work, with the original uncommitted task marked interrupted.
  {
    AsyncRepository recovered(temp.filePath("tasks.sqlite"));
    const auto snapshot = Load(recovered);
    QVERIFY(!snapshot.error);
    QCOMPARE(snapshot.tasks.size(), size_t(1));
    QCOMPARE(snapshot.tasks[0].state, domain::TaskState::kInterrupted);
  }
}
#ifdef NARCISSUS_TEST_CATALOGS
void FoundationTests::KnownErrorsTranslateAtBoundary() {
  TestProfile temp;
  ApplicationFacade facade(ResolveProfilePaths(temp.path()).paths);
  QTRY_VERIFY(facade.ready());
  const domain::Error error{"storage.busy",
                            "--accessToken keep-me-private",
                            {{"secret", "keep-me-private"},
                             {"command", "--accessToken keep-me-private"}}};
  emit facade.coordinator()->errorOccurred(error);
  QCOMPARE(facade.error(), "The profile database is in use.");
  const auto context = facade.errorContext();
  QVERIFY(!context["command"].toString().contains("keep-me-private"));
  QCOMPARE(context["secret"].toString(), "[redacted]");
  auto task = Task();
  task.error = MakeError("task.persistence", "unused safe source");
  task.state = domain::TaskState::kFailed;
  QVERIFY(facade.tasks()->Upsert(task));
  QTranslator translator;
  QVERIFY(translator.load(":/i18n/narcissus_zh_CN.qm"));
  QVERIFY(QCoreApplication::installTranslator(&translator));
  facade.settings()->Retranslate();
  QCOMPARE(facade.error(), QString::fromUtf8("此配置正在被另一个启动器使用。"));
  QCOMPARE(facade.errorCode(), "storage.busy");
  QCOMPARE(facade.errorContext(), context);
  QCOMPARE(facade.tasks()
               ->data(facade.tasks()->index(0), TaskModel::kErrorMessageRole)
               .toString(),
           QString::fromUtf8("无法保存任务结果，请重试。"));
  emit facade.coordinator()->errorOccurred(
      {"custom.problem", "secret: keep-me-private", {}});
  QVERIFY(!facade.error().contains("keep-me-private"));
  QCOMPARE(facade.errorCode(), "custom.problem");
  QVERIFY(QCoreApplication::removeTranslator(&translator));
  facade.settings()->Retranslate();
}
#endif
void FoundationTests::ProfileModes() {
  TestProfile temp;
  QVERIFY(temp.isValid());
  const auto normal = ResolveProfilePaths();
  QVERIFY(!normal.error);
  QCOMPARE(normal.paths.root, QStandardPaths::writableLocation(
                                  QStandardPaths::AppLocalDataLocation));
  const QString explicit_path =
      temp.filePath(QString::fromUtf8("配置 空间 🌼"));
  const auto explicit_profile = ResolveProfilePaths(explicit_path);
  QVERIFY(!explicit_profile.error);
  QCOMPARE(explicit_profile.paths.settings, explicit_path + "/settings.json");
  QVERIFY(!QFileInfo::exists(explicit_path));
  const auto portable = ResolveProfilePaths({}, true, temp.path());
  QVERIFY(!portable.error);
  QVERIFY(portable.paths.portable);
  QCOMPARE(portable.paths.database,
           temp.filePath("user-data/narcissus.sqlite"));
  QVERIFY(!portable.paths.account_tokens.startsWith(portable.paths.root + '/'));
  QVERIFY(ResolveProfilePaths(explicit_path, true, temp.path()).error);
  QFile blocker(temp.filePath("blocked"));
  QVERIFY(blocker.open(QIODevice::WriteOnly));
  blocker.write("old data");
  blocker.close();
  QVERIFY(ResolveProfilePaths(blocker.fileName()).error);
  QCOMPARE(Bytes(blocker.fileName()), "old data");
}
void FoundationTests::UnsafeProfilePaths_data() {
  QTest::addColumn<QString>("path");
  QTest::newRow("relative") << QString("relative");
  QTest::newRow("traversal") << QDir::tempPath() + "/a/../b";
  QTest::newRow("dot") << QDir::tempPath() + "/./b";
  QTest::newRow("nul") << QDir::tempPath() + QChar::Null + "secret";
#ifdef Q_OS_WIN
  QTest::newRow("device") << QString("//?/C:/profile");
  QTest::newRow("ads") << QString("C:/profile:alternate");
  QTest::newRow("reserved") << QString("C:/profile/NUL.txt");
  QTest::newRow("trailing") << QString("C:/profile/dir.");
#endif
}
void FoundationTests::UnsafeProfilePaths() {
  QFETCH(QString, path);
  QVERIFY(!IsSafeAbsolutePath(path));
  QVERIFY(ResolveProfilePaths(path).error);
}
void FoundationTests::EmptyDatabaseAndConnectionOwnership() {
  TestProfile temp;
  const auto before = QSqlDatabase::connectionNames();
  {
    AsyncRepository repository(temp.filePath("narcissus.sqlite"));
    bool owner_callback = false;
    connect(&repository, &AsyncRepository::loaded, this,
            [&](const RepositorySnapshot&) {
              owner_callback = QThread::currentThread() == thread();
            });
    const auto snapshot = Load(repository);
    QVERIFY(!snapshot.error);
    QVERIFY(owner_callback);
    QVERIFY(snapshot.instances.empty());
    QVERIFY(snapshot.tasks.empty());
  }
  QTRY_COMPARE(QSqlDatabase::connectionNames(), before);
  const auto fixture =
      FixtureSql(temp.filePath("narcissus.sqlite"), {}, "PRAGMA user_version");
  QVERIFY(fixture.ok);
  QCOMPARE(fixture.values.front().toInt(), AsyncRepository::kSchemaVersion);
  QVERIFY(fixture.thread != QThread::currentThreadId());
}
void FoundationTests::NewerSchemaIsUntouched() {
  TestProfile temp;
  const auto path = temp.filePath("newer.sqlite");
  QVERIFY(FixtureSql(path, {"PRAGMA user_version=999",
                            "CREATE TABLE future(payload TEXT)",
                            "INSERT INTO future VALUES('preserve')"})
              .ok);
  const auto before = Bytes(path);
  {
    AsyncRepository repository(path);
    QCOMPARE(Load(repository).error.code, "storage.newer_schema");
    QSignalSpy finished(&repository, &AsyncRepository::finished);
    QVERIFY(Await(finished, repository.InsertInstances(
                                {Instance(temp.filePath("games"))})));
  }
  QCOMPARE(Bytes(path), before);
  QVERIFY(!QFileInfo::exists(path + "-wal"));
}
void FoundationTests::UnknownDatabaseIsUntouched() {
  TestProfile temp;
  const auto path = temp.filePath("unknown.sqlite");
  QVERIFY(FixtureSql(path, {"CREATE TABLE unrelated(id TEXT)"}).ok);
  const auto before = Bytes(path);
  {
    AsyncRepository repository(path);
    QCOMPARE(Load(repository).error.code, "storage.schema");
  }
  QCOMPARE(Bytes(path), before);
}
void FoundationTests::MigrationPreservesRecords() {
  TestProfile temp;
  const auto path = temp.filePath("old.sqlite");
  const auto id = NewId();
  auto commands = VersionOne();
  commands.append(QString("INSERT INTO tasks VALUES('%1','Existing "
                          "task',2,7,-1,1,2,'','','{}')")
                      .arg(id));
  QVERIFY(FixtureSql(path, commands).ok);
  QVERIFY(WaitForUnlock(path));
  {
    AsyncRepository repository(path);
    const auto snapshot = Load(repository);
    QVERIFY(!snapshot.error);
    QCOMPARE(snapshot.tasks.size(), size_t(1));
    QCOMPARE(snapshot.tasks[0].id, id.toStdString());
    QCOMPARE(snapshot.tasks[0].completed, 7);
    QCOMPARE(snapshot.tasks[0].updated_at, 2);
    QVERIFY(snapshot.tasks[0].history_persisted);
  }
  QCOMPARE(FixtureSql(path, {}, "PRAGMA user_version").values.front().toInt(),
           2);
}
void FoundationTests::MigrationRollsBackOnFailure() {
  TestProfile temp;
  const auto path = temp.filePath("old.sqlite");
  auto commands = VersionOne();
  commands.append("ALTER TABLE tasks ADD COLUMN updated_at INTEGER");
  QVERIFY(FixtureSql(path, commands).ok);
  const auto before = Bytes(path);
  {
    AsyncRepository repository(path);
    QVERIFY(Load(repository).error);
  }
  QCOMPARE(Bytes(path), before);
  QCOMPARE(FixtureSql(path, {}, "PRAGMA user_version").values.front().toInt(),
           1);
}
void FoundationTests::InvalidOldDataIsUntouched() {
  TestProfile temp;
  const auto path = temp.filePath("old.sqlite");
  auto commands = VersionOne();
  commands.append(
      "INSERT INTO tasks VALUES('invalid','Old',1,0,-1,1,0,'','','{}')");
  QVERIFY(FixtureSql(path, commands).ok);
  const auto before = Bytes(path);
  {
    AsyncRepository repository(path);
    QCOMPARE(Load(repository).error.code, "storage.invalid");
  }
  QCOMPARE(Bytes(path), before);
}
void FoundationTests::InstanceTransactionsAndDuplicates() {
  TestProfile temp;
  const QString root = temp.filePath(QString::fromUtf8("实例 🌼"));
  QVERIFY(QDir().mkpath(root));
  const auto path = root + "/narcissus.sqlite";
  auto first = Instance(root + QString::fromUtf8("/游戏"));
  first.name = QString::fromUtf8("实例一 🌼").toStdString();
  auto second = Instance(root + "/games-two");
  {
    AsyncRepository repository(path);
    QVERIFY(!Load(repository).error);
    QSignalSpy finished(&repository, &AsyncRepository::finished);
    QSignalSpy saved(&repository, &AsyncRepository::instancesSaved);
    QVERIFY(!Await(finished, repository.InsertInstances({first})));
    QCOMPARE(saved.count(), 1);
    // Failure of the second insert rolls back the first insert in this batch.
    QCOMPARE(Await(finished, repository.InsertInstances({second, first})).code,
             "instance.conflict");
    QCOMPARE(saved.count(), 1);
    auto invalid = second;
    invalid.directory = root.toStdString() + "/../escape";
    QCOMPARE(Await(finished, repository.InsertInstances({invalid})).code,
             "instance.invalid");
    invalid = second;
    invalid.id = "not-uuid";
    QCOMPARE(Await(finished, repository.InsertInstances({invalid})).code,
             "instance.invalid");
    QCOMPARE(Await(finished, repository.UpdateInstance(second)).code,
             "instance.conflict");
    first.name = "Renamed";
    QVERIFY(!Await(finished, repository.UpdateInstance(first)));
  }
  QVERIFY(WaitForUnlock(path));
  {
    AsyncRepository repository(path);
    const auto snapshot = Load(repository);
    QVERIFY(!snapshot.error);
    QCOMPARE(snapshot.instances.size(), size_t(1));
    QCOMPARE(snapshot.instances.front(), first);
  }
}
void FoundationTests::TasksValidateAndRejectLateTransitions() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  QVERIFY(!Load(repository).error);
  QSignalSpy finished(&repository, &AsyncRepository::finished);
  auto task = Task();
  QVERIFY(!Await(finished, repository.SaveTask(task, true)));
  QCOMPARE(Await(finished, repository.SaveTask(task, true)).code,
           "task.conflict");
  task.state = domain::TaskState::kRunning;
  task.completed = 3;
  task.total = -1;
  QVERIFY(!Await(finished, repository.SaveTask(task)));
  auto invalid = task;
  invalid.completed = -1;
  QCOMPARE(Await(finished, repository.SaveTask(invalid)).code, "task.invalid");
  invalid = task;
  invalid.total = 2;
  QCOMPARE(Await(finished, repository.SaveTask(invalid)).code, "task.invalid");
  invalid = task;
  invalid.completed = 2;
  QCOMPARE(Await(finished, repository.SaveTask(invalid)).code,
           "task.transition");
  task.state = domain::TaskState::kSucceeded;
  task.finished_at = task.updated_at;
  QVERIFY(!Await(finished, repository.SaveTask(task)));
  task.state = domain::TaskState::kCanceled;
  QCOMPARE(Await(finished, repository.SaveTask(task)).code, "task.transition");
}
void FoundationTests::RuntimeNewerSchemaIsProtected() {
  TestProfile temp;
  const auto path = temp.filePath("runtime.sqlite");
  AsyncRepository repository(path);
  QVERIFY(!Load(repository).error);
  QVERIFY(FixtureSql(path, {"PRAGMA user_version=999"}).ok);
  QSignalSpy finished(&repository, &AsyncRepository::finished);
  QCOMPARE(Await(finished,
                 repository.InsertInstances({Instance(temp.filePath("games"))}))
               .code,
           "storage.newer_schema");
  QCOMPARE(FixtureSql(path, {}, "SELECT COUNT(*) FROM instances")
               .values.front()
               .toInt(),
           0);
}
void FoundationTests::StartupInterruption() {
  TestProfile temp;
  const auto path = temp.filePath("tasks.sqlite");
  auto queued = Task(), running = Task(), completed = Task();
  {
    AsyncRepository repository(path);
    QVERIFY(!Load(repository).error);
    QSignalSpy finished(&repository, &AsyncRepository::finished);
    for (const auto& task : {queued, running, completed})
      QVERIFY(!Await(finished, repository.SaveTask(task, true)));
    running.state = domain::TaskState::kRunning;
    running.completed = 11;
    running.total = 99;
    QVERIFY(!Await(finished, repository.SaveTask(running)));
    completed.state = domain::TaskState::kSucceeded;
    completed.finished_at = completed.updated_at;
    QVERIFY(!Await(finished, repository.SaveTask(completed)));
  }
  QVERIFY(WaitForUnlock(path));
  {
    AsyncRepository repository(path);
    const auto snapshot = Load(repository);
    QVERIFY(!snapshot.error);
    QCOMPARE(snapshot.tasks.size(), size_t(3));
    for (const auto& task : snapshot.tasks) {
      QVERIFY(task.history_persisted);
      if (task.id == completed.id)
        QCOMPARE(task.state, domain::TaskState::kSucceeded);
      else {
        QCOMPARE(task.state, domain::TaskState::kInterrupted);
        QCOMPARE(task.error.code, "task.interrupted");
        QVERIFY(task.finished_at > 0);
      }
      if (task.id == running.id) {
        QCOMPARE(task.completed, 11);
        QCOMPARE(task.total, 99);
      }
    }
  }
}
void FoundationTests::DatabaseLockAndResponsiveOwner() {
  TestProfile temp;
  const auto path = temp.filePath("lock.sqlite");
  {
    AsyncRepository repository(path);
    QVERIFY(!Load(repository).error);
  }
  QVERIFY(WaitForUnlock(path));
  QSemaphore locked;
  auto holding = QtConcurrent::run([&] {
    const QString name = "lock-fixture-" + NewId();
    bool ok;
    {
      auto db = QSqlDatabase::addDatabase("QSQLITE", name);
      db.setDatabaseName(path);
      ok = db.open();
      {
        QSqlQuery query(db);
        ok = ok && query.exec("PRAGMA journal_mode=DELETE") &&
             query.exec("BEGIN EXCLUSIVE");
        locked.release();
        QThread::msleep(450);
        ok = query.exec("ROLLBACK") && ok;
      }
      db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
  });
  QVERIFY(locked.tryAcquire(1, 5000));
  int beats = 0;
  QTimer heartbeat;
  heartbeat.setInterval(10);
  connect(&heartbeat, &QTimer::timeout, this, [&] { ++beats; });
  heartbeat.start();
  QVERIFY(WaitForUnlock(path));
  {
    AsyncRepository repository(path);
    const auto snapshot = Load(repository);
    QVERIFY(!snapshot.error);
  }
  QVERIFY(holding.result());
  QVERIFY(beats >= 5);
  QVERIFY(WaitForUnlock(path));
  {
    AsyncRepository first(path);
    QVERIFY(!Load(first).error);
    AsyncRepository second(path);
    QCOMPARE(Load(second).error.code, "storage.busy");
  }
}
void FoundationTests::RepositoryDestructionDoesNotBlock() {
  TestProfile temp;
  const auto path = temp.filePath("pending.sqlite");
  QVERIFY(FixtureSql(path, {"PRAGMA user_version=0"}).ok);
  QSemaphore locked;
  auto holding = QtConcurrent::run([&] {
    const QString name = "pending-fixture-" + NewId();
    bool ok = false;
    {
      auto db = QSqlDatabase::addDatabase("QSQLITE", name);
      db.setDatabaseName(path);
      ok = db.open();
      {
        QSqlQuery query(db);
        ok = ok && query.exec("BEGIN EXCLUSIVE");
        locked.release();
        QThread::msleep(350);
        ok = query.exec("ROLLBACK") && ok;
      }
      db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
  });
  QVERIFY(locked.tryAcquire(1, 5000));
  auto repository = std::make_unique<AsyncRepository>(path);
  repository->Start();
  QTest::qWait(30);
  QElapsedTimer timer;
  timer.start();
  repository.reset();
  QVERIFY(timer.elapsed() < 100);
  // Disconnected queued notifications and the worker's self-owned lifetime
  // must safely finish after its receiver has already been destroyed.
  while (!holding.isFinished()) QTest::qWait(1);
  QVERIFY(holding.result());
  QVERIFY(WaitForUnlock(path));
  QTRY_VERIFY(QSqlDatabase::connectionNames().isEmpty());
}
void FoundationTests::CoordinatorRunsMeasuredWork() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  QVERIFY(!Load(repository).error);
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  QSignalSpy changed(&coordinator, &TaskCoordinator::taskChanged);
  QSignalSpy done(&coordinator, &TaskCoordinator::taskFinished);
  std::atomic<bool> worker{false}, valid{false};
  const auto owner = QThread::currentThreadId();
  const QString id =
      coordinator.Submit("Read real bytes", [&](TaskContext& context) {
        worker = QThread::currentThreadId() != owner;
        valid = context.ReportProgress(7) && !context.ReportProgress(6) &&
                !context.ReportProgress(8, 7);
        return domain::Error{};
      });
  QVERIFY(!id.isEmpty());
  QTRY_COMPARE(done.count(), 1);
  QVERIFY(worker.load());
  QVERIFY(valid.load());
  const auto task = qvariant_cast<domain::TaskSummary>(done.front().front());
  QCOMPARE(task.id, id.toStdString());
  QCOMPARE(task.completed, 7);
  QCOMPARE(task.total, -1);
  QCOMPARE(task.state, domain::TaskState::kSucceeded);
  QVERIFY(task.history_persisted);
  QVERIFY(!coordinator.Cancel(id));
  QVERIFY(changed.count() >= 3);
}
void FoundationTests::ProgressIsBoundedAndNotWrittenPerTick() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  QVERIFY(!Load(repository).error);
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  QSignalSpy changed(&coordinator, &TaskCoordinator::taskChanged);
  QSignalSpy persisted(&repository, &AsyncRepository::finished);
  QSignalSpy done(&coordinator, &TaskCoordinator::taskFinished);
  std::atomic<bool> valid{true};
  QVERIFY(!coordinator
               .Submit("Count bytes",
                       [&](TaskContext& context) {
                         for (int i = 0; i <= 500; ++i) {
                           if (!context.ReportProgress(i, 500)) valid = false;
                           if (i % 100 == 0) QThread::msleep(80);
                         }
                         return domain::Error{};
                       })
               .isEmpty());
  QTRY_COMPARE(done.count(), 1);
  QVERIFY(valid.load());
  QCOMPARE(persisted.count(), 3);
  QVERIFY(changed.count() >= 5);
  QVERIFY(changed.count() < 25);
  const auto task = qvariant_cast<domain::TaskSummary>(done.front().front());
  QCOMPARE(task.completed, 500);
  QCOMPARE(task.total, 500);
}
void FoundationTests::QueuedCancellationDoesNotRun() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  QVERIFY(!Load(repository).error);
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  QSignalSpy done(&coordinator, &TaskCoordinator::taskFinished);
  std::atomic<int> ran{0};
  const auto id = coordinator.Submit("Pending", [&](TaskContext&) {
    ++ran;
    return domain::Error{};
  });
  QVERIFY(coordinator.Cancel(id));
  QTRY_COMPARE(done.count(), 1);
  QCOMPARE(ran.load(), 0);
  const auto task = qvariant_cast<domain::TaskSummary>(done.front().front());
  QCOMPARE(task.state, domain::TaskState::kCanceled);
  QVERIFY(task.history_persisted);
}
void FoundationTests::LateSuccessLosesToAcceptedCancellation() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  QVERIFY(!Load(repository).error);
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  QSignalSpy done(&coordinator, &TaskCoordinator::taskFinished);
  std::atomic<bool> entered{false}, allow_return{false}, returned{false};
  const auto id = coordinator.Submit("Race", [&](TaskContext& context) {
    entered = true;
    while (!allow_return.load()) QThread::msleep(1);
    context.ReportProgress(4);
    returned = true;
    return domain::Error{};
  });
  QTRY_VERIFY(entered.load());
  allow_return = true;
  // Hold the returned-success notification until the owner accepts
  // cancellation.
  QElapsedTimer timer;
  timer.start();
  while (!returned.load() && timer.elapsed() < 5000) QTest::qSleep(1);
  QVERIFY(returned.load());
  QTest::qSleep(30);
  QVERIFY(coordinator.Cancel(id));
  QTRY_COMPARE(done.count(), 1);
  const auto task = qvariant_cast<domain::TaskSummary>(done.front().front());
  QCOMPARE(task.state, domain::TaskState::kCanceled);
  QCOMPARE(task.completed, 4);
  QVERIFY(!coordinator.Cancel(id));
}
void FoundationTests::WorkerFailureAndException() {
  TestProfile temp;
  const auto path = temp.filePath("tasks.sqlite");
  {
    AsyncRepository repository(path);
    QVERIFY(!Load(repository).error);
    TaskCoordinator coordinator(&repository);
    coordinator.SetReady(true);
    QSignalSpy done(&coordinator, &TaskCoordinator::taskFinished);
    coordinator.Submit("Failure", [](TaskContext&) {
      return domain::Error{"download.read",
                           "password=do-not-store",
                           {{"client_secret", "secret"}}};
    });
    coordinator.Submit("Exception", [](TaskContext&) -> domain::Error {
      throw std::runtime_error("token=exception-secret");
    });
    QTRY_COMPARE(done.count(), 2);
    for (const auto& args : done) {
      const auto task = qvariant_cast<domain::TaskSummary>(args[0]);
      QCOMPARE(task.state, domain::TaskState::kFailed);
      QVERIFY(task.error);
      QVERIFY(task.history_persisted);
    }
  }
  QVERIFY(WaitForUnlock(path));
  {
    AsyncRepository repository(path);
    const auto snapshot = Load(repository);
    QVERIFY(!snapshot.error);
    QCOMPARE(snapshot.tasks.size(), size_t(2));
    for (const auto& task : snapshot.tasks) {
      QVERIFY(task.error.message.find("do-not-store") == std::string::npos);
      QVERIFY(task.error.message.find("exception-secret") == std::string::npos);
      if (task.title == "Failure")
        QCOMPARE(task.error.context.at("client_secret"), "[redacted]");
    }
  }
}
void FoundationTests::TaskRejectionDoesNotInventHistory() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  TaskCoordinator coordinator(&repository);
  QSignalSpy errors(&coordinator, &TaskCoordinator::errorOccurred);
  QSignalSpy rejected(&coordinator, &TaskCoordinator::taskRejected);
  QSignalSpy changed(&coordinator, &TaskCoordinator::taskChanged);
  std::atomic<int> ran{0};
  QVERIFY(coordinator
              .Submit("Not ready", [](TaskContext&) { return domain::Error{}; })
              .isEmpty());
  coordinator.SetReady(true);
  const auto id = coordinator.Submit("Unavailable database", [&](TaskContext&) {
    ++ran;
    return domain::Error{};
  });
  QTRY_COMPARE(rejected.count(), 1);
  QCOMPARE(rejected.front()[0].toString(), id);
  QCOMPARE(changed.count(), 0);
  QCOMPARE(ran.load(), 0);
  QCOMPARE(errors.count(), 2);
}
void FoundationTests::ReentrantModelConsumer() {
  TestProfile temp;
  AsyncRepository repository(temp.filePath("tasks.sqlite"));
  QVERIFY(!Load(repository).error);
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  QSignalSpy done(&coordinator, &TaskCoordinator::taskFinished);
  int submitted = 0;
  connect(&coordinator, &TaskCoordinator::taskChanged, this,
          [&](const domain::TaskSummary&) {
            if (submitted++ == 0)
              for (int i = 0; i < 24; ++i)
                coordinator.Submit("Independent", [](TaskContext&) {
                  return domain::Error{};
                });
          });
  coordinator.Submit("First", [](TaskContext&) { return domain::Error{}; });
  QTRY_COMPARE(done.count(), 25);
}
void FoundationTests::CoordinatorDestructionDoesNotWaitForWork() {
  TestProfile temp;
  const auto path = temp.filePath("tasks.sqlite");
  struct WorkerState {
    std::atomic<bool> entered{false}, exited{false}, release{false};
  };
  const auto state = std::make_shared<WorkerState>();
  struct ReleaseOnExit {
    std::shared_ptr<WorkerState> state;
    ~ReleaseOnExit() { state->release = true; }
  } cleanup{state};
  {
    AsyncRepository repository(path);
    QVERIFY(!Load(repository).error);
    auto coordinator = std::make_unique<TaskCoordinator>(&repository);
    coordinator->SetReady(true);
    coordinator->Submit("Cancelable worker", [state](TaskContext& context) {
      state->entered = true;
      while (!context.cancellation().IsCancellationRequested())
        QThread::msleep(1);
      while (!state->release.load()) QThread::msleep(1);
      state->exited = true;
      return domain::Error{};
    });
    QTRY_VERIFY(state->entered.load());
    QElapsedTimer timer;
    timer.start();
    coordinator.reset();
    QVERIFY(timer.elapsed() < 100);
  }
  // The old repository and QObject are gone, but the canceled worker has not
  // yet exited. Its independent lease still protects recovery/instance writes.
  {
    AsyncRepository contender(path);
    QCOMPARE(Load(contender).error.code, "storage.busy");
  }
  QCOMPARE(
      FixtureSql(path, {}, "SELECT state FROM tasks").values.front().toInt(),
      1);
  state->release = true;
  QTRY_VERIFY(state->exited.load());
  QTRY_VERIFY(!QFileInfo::exists(path + ".lock"));
  QVERIFY(WaitForUnlock(path));
  {
    AsyncRepository repository(path);
    const auto snapshot = Load(repository);
    QVERIFY(!snapshot.error);
    QCOMPARE(snapshot.tasks.size(), size_t(1));
    QCOMPARE(snapshot.tasks[0].state, domain::TaskState::kInterrupted);
  }
}
void FoundationTests::AnotherProcessCannotRecoverLiveTasks() {
  TestProfile temp;
  const auto path = temp.filePath("tasks.sqlite");
  AsyncRepository repository(path);
  QVERIFY(!Load(repository).error);
  QSignalSpy finished(&repository, &AsyncRepository::finished);
  auto task = Task();
  QVERIFY(!Await(finished, repository.SaveTask(task, true)));
  task.state = domain::TaskState::kRunning;
  QVERIFY(!Await(finished, repository.SaveTask(task)));
  QProcess child;
  narcissus::qt::ConfigureConsoleOnlyHelper(child);
  child.start(QCoreApplication::applicationFilePath(),
              {"--profile-probe", path});
  QVERIFY(child.waitForFinished(10000));
  QCOMPARE(child.exitCode(), 23);
  QCOMPARE(
      FixtureSql(path, {}, "SELECT state FROM tasks").values.front().toInt(),
      1);
}
void FoundationTests::Redaction_data() {
  QTest::addColumn<QString>("input");
  QTest::addColumn<QString>("secret");
  QTest::newRow("bearer") << QString("Bearer keep-me-private")
                          << QString("keep-me-private");
  QTest::newRow("header-basic") << QString("Authorization: Basic dXNlcjpwYXNz")
                                << QString("dXNlcjpwYXNz");
  QTest::newRow("token") << QString("access_token=keep-me-private&scope=x")
                         << QString("keep-me-private");
  QTest::newRow("camel") << QString("refreshToken: keep-me-private")
                         << QString("keep-me-private");
  QTest::newRow("password") << QString("password=\"private with spaces\"")
                            << QString("private with spaces");
  QTest::newRow("unquoted-spaces") << QString("password=private with spaces")
                                   << QString("private with spaces");
  QTest::newRow("escaped-json")
      << QString("\\\"password\\\":\\\"private with spaces\\\"")
      << QString("private with spaces");
  QTest::newRow("escaped-quote-tail")
      << QString("password=\"prefix\\\"private-tail\"")
      << QString("private-tail");
  QTest::newRow("multiline")
      << QString("password=prefix\nprivate-tail") << QString("private-tail");
  QTest::newRow("encrypted-jwt")
      << QString("eyJhbGciOiJkaXIifQ..ivsegment.private-ciphertext.tagsegment")
      << QString("private-ciphertext");
  QTest::newRow("secret") << QString("client_secret='keep-me-private'")
                          << QString("keep-me-private");
  QTest::newRow("session") << QString("session_id: keep-me-private")
                           << QString("keep-me-private");
  QTest::newRow("jwt")
      << QString("eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0In0.abcd_efg-")
      << QString("eyJzdWIiOiIxMjM0In0");
  QTest::newRow("encoded") << QString(
                                  "https://x/?access%5Ftoken%3Dkeep-me-private")
                           << QString("keep-me-private");
  QTest::newRow("userinfo") << QString("https://user:keep-me-private@x/file")
                            << QString("keep-me-private");
  QTest::newRow("cookie")
      << QString("Cookie: session=value; secret=keep-me-private")
      << QString("keep-me-private");
}
void FoundationTests::Redaction() {
  QFETCH(QString, input);
  QFETCH(QString, secret);
  const auto redacted = RedactText(input);
  QVERIFY2(!redacted.contains(secret), qPrintable(redacted));
  QVERIFY(redacted.contains("redacted"));
}
void FoundationTests::StructuredRedaction() {
  const QJsonObject input{
      {"nested", QJsonArray{QJsonObject{{"session", "private-session"},
                                        {"note", "Bearer private-bearer"}}}},
      {"Password", "private-password"},
      {"client_secret", "private-secret"},
      {"Set-Cookie", "private-cookie"},
      {"count", 12}};
  const auto output = RedactJson(input).toObject();
  const auto bytes = QJsonDocument(output).toJson();
  QVERIFY(!bytes.contains("private-"));
  QCOMPARE(output["count"].toInt(), 12);
  const auto error = SafeError({"bad code",
                                "token=private-token",
                                {{"session", "private-session"},
                                 {"note", "password=private-password"}}});
  QCOMPARE(error.code, "operation.failed");
  QVERIFY(error.message.find("private") == std::string::npos);
  QCOMPARE(error.context.at("session"), "[redacted]");
  QCOMPARE(RedactText(QString(65537, 'a')), "[redacted: oversized]");
}
void FoundationTests::LoggerRotatesAndBoundsConcurrentWrites() {
  TestProfile temp;
  const QString path = temp.filePath(QString::fromUtf8("日志 🌼"));
  {
    LocalLogger logger(path, {16384, 3, 8});
    for (int i = 0; i < 90; ++i) {
      QVERIFY(logger.Log(
          "info", "measured",
          {{"payload", QString(1000, 'x')}, {"token", "private-token"}}));
      QVERIFY(logger.WaitForIdle());
    }
    std::vector<std::thread> producers;
    std::atomic<int> accepted{0};
    for (int i = 0; i < 4; ++i)
      producers.emplace_back([&] {
        for (int j = 0; j < 100; ++j)
          if (logger.Log("warning", "Bearer private-bearer",
                         {{"password", "private-password"}}))
            ++accepted;
      });
    for (auto& producer : producers) producer.join();
    QVERIFY(logger.WaitForIdle());
    QVERIFY(!logger.lastError());
    QCOMPARE(static_cast<quint64>(accepted.load()) + logger.dropped(),
             quint64(400));
  }
  const auto names = QDir(path).entryList({"*.jsonl"}, QDir::Files);
  QCOMPARE(names.size(), 3);
  for (const auto& name : names) {
    QFile file(QDir(path).filePath(name));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.size() <= 16384);
    while (!file.atEnd()) {
      const auto line = file.readLine();
      QVERIFY(line.size() <= 8192);
      QVERIFY(!line.contains("private-"));
      QVERIFY(QJsonDocument::fromJson(line).isObject());
    }
  }
}
void FoundationTests::LoggerFailureIsSafe() {
  TestProfile temp;
  QFile blocker(temp.filePath("blocked"));
  QVERIFY(blocker.open(QIODevice::WriteOnly));
  blocker.write("do not overwrite");
  blocker.close();
  LocalLogger logger(blocker.fileName());
  QTRY_VERIFY(logger.lastError());
  QVERIFY(!logger.Log("info", "event", {{"token", "private-token"}}));
  QCOMPARE(logger.lastError().code, "log.write");
  QCOMPARE(Bytes(blocker.fileName()), "do not overwrite");
}
void FoundationTests::IncrementalModelSignals() {
  InstanceModel instances;
  TaskModel tasks;
  QSignalSpy resets(&tasks, &QAbstractItemModel::modelReset);
  QSignalSpy inserts(&tasks, &QAbstractItemModel::rowsInserted);
  QSignalSpy changes(&tasks, &QAbstractItemModel::dataChanged);
  QSignalSpy counts(&tasks, &TaskModel::countChanged);
  auto task = Task();
  QVERIFY(tasks.Upsert(task));
  QCOMPARE(inserts.count(), 1);
  QCOMPARE(counts.count(), 1);
  task.completed = 10;
  QVERIFY(tasks.Update(task));
  QCOMPARE(changes.count(), 1);
  const auto roles = qvariant_cast<QList<int>>(changes.front()[2]);
  QVERIFY(roles.contains(TaskModel::kCompletedRole));
  QVERIFY(!roles.contains(TaskModel::kTitleRole));
  QVERIFY(tasks.Upsert(task));
  QCOMPARE(changes.count(), 1);
  task.total = 20;
  QVERIFY(tasks.Upsert(task));
  QCOMPARE(changes.count(), 2);
  QVERIFY(qvariant_cast<QList<int>>(changes.back()[2])
              .contains(TaskModel::kProgressKnownRole));
  QCOMPARE(counts.count(), 1);
  QCOMPARE(resets.count(), 0);
  bool wrong_thread_result = true;
  std::thread wrong_thread([&] { wrong_thread_result = tasks.Update(task); });
  wrong_thread.join();
  QVERIFY(!wrong_thread_result);
  QVERIFY(tasks.Remove(QString::fromStdString(task.id)));
  QCOMPARE(tasks.count(), 0);
  TestProfile temp;
  auto entry = Instance(temp.filePath("games"));
  QSignalSpy instance_changes(&instances, &QAbstractItemModel::dataChanged);
  QSignalSpy instance_resets(&instances, &QAbstractItemModel::modelReset);
  QVERIFY(instances.Upsert(entry));
  entry.name = "Renamed";
  QVERIFY(instances.Update(entry));
  QCOMPARE(instance_changes.count(), 1);
  QCOMPARE(instance_resets.count(), 0);
  QCOMPARE(instances.Find(QString::fromStdString(entry.id))->name, "Renamed");
  QVERIFY(!tasks.Update(task));
}
void FoundationTests::FacadeLoadsAndPublishesRealRecords() {
  TestProfile temp;
  const auto profile = ResolveProfilePaths(temp.path());
  QVERIFY(!profile.error);
  auto entry = Instance(temp.filePath("games/one"));
  {
    AsyncRepository repository(profile.paths.database);
    QVERIFY(!Load(repository).error);
    QSignalSpy finished(&repository, &AsyncRepository::finished);
    QVERIFY(!Await(finished, repository.InsertInstances({entry})));
  }
  QVERIFY(WaitForUnlock(profile.paths.database));
  ApplicationFacade facade(profile.paths);
  QVERIFY(facade.loading());
  QVERIFY(!facade.ready());
  QCOMPARE(facade.instances()->count(), 0);
  QTRY_VERIFY(facade.ready());
  QVERIFY(!facade.loading());
  QCOMPARE(facade.instances()->count(), 1);
  QCOMPARE(facade.tasks()->count(), 0);
  entry.name = "Updated";
  QSignalSpy finished(facade.repository(), &AsyncRepository::finished);
  QVERIFY(!Await(finished, facade.repository()->UpdateInstance(entry)));
  QCOMPARE(facade.instances()
               ->data(facade.instances()->index(0), InstanceModel::kNameRole)
               .toString(),
           "Updated");
  QSignalSpy done(facade.coordinator(), &TaskCoordinator::taskFinished);
  const auto id = facade.coordinator()->Submit("Actual test operation",
                                               [](TaskContext& context) {
                                                 context.ReportProgress(2, 2);
                                                 return domain::Error{};
                                               });
  QVERIFY(!id.isEmpty());
  QTRY_COMPARE(done.count(), 1);
  QCOMPARE(facade.tasks()->count(), 1);
  QCOMPARE(facade.tasks()
               ->data(facade.tasks()->index(0), TaskModel::kStateRole)
               .toString(),
           "succeeded");
}
void FoundationTests::UnsupportedPreferencesBlockInitialization() {
  TestProfile temp;
  const auto profile = ResolveProfilePaths(temp.path());
  QFile settings(profile.paths.settings);
  QVERIFY(settings.open(QIODevice::WriteOnly));
  settings.write("{\"schemaVersion\":999}");
  settings.close();
  const auto before = Bytes(settings.fileName());
  ApplicationFacade facade(profile.paths);
  QTRY_VERIFY(!facade.loading());
  QVERIFY(!facade.ready());
  QCOMPARE(facade.errorCode(), "profile.unsupported");
  QVERIFY(!QFileInfo::exists(profile.paths.database));
  QCOMPARE(Bytes(settings.fileName()), before);
  QVERIFY(facade.settings()->resetPreferences());
  QTRY_VERIFY(facade.ready());
  QVERIFY(facade.error().isEmpty());
}
#ifdef NARCISSUS_TEST_APP
void FoundationTests::SmokeOverridesProfileArguments() {
  TestProfile temp;
  const QString data = temp.filePath("user-profile");
  QVERIFY(QDir().mkpath(data));
  const QString path = data + "/settings.json";
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("{\"schemaVersion\":999}");
  file.close();
  const auto before = Bytes(path);
  QProcess process;
  narcissus::qt::ConfigureConsoleOnlyHelper(process);
  auto env = QProcessEnvironment::systemEnvironment();
  env.insert("QT_QPA_PLATFORM", "offscreen");
  env.insert("QT_QUICK_BACKEND", "software");
  env.insert("QSG_RHI_BACKEND", "software");
  env.insert("QT_OPENGL", "software");
  env.remove("NARCISSUS_ALLOW_DESKTOP_TESTS");
  env.remove("NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP");
  process.setProcessEnvironment(env);
  process.start(QCoreApplication::applicationDirPath() + "/narcissus",
                {"--smoke-test", "--data-dir", data, "--portable"});
  QVERIFY(process.waitForFinished(10000));
  QCOMPARE(process.exitCode(), 0);
  QCOMPARE(Bytes(path), before);
  QVERIFY(!QFileInfo::exists(data + "/narcissus.sqlite"));
  QVERIFY(!QFileInfo::exists(data + "/logs"));
}
#endif
}  // namespace narcissus::qt
int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  const auto arguments = application.arguments();
  if (arguments.size() == 3 && arguments[1] == "--profile-probe") {
    narcissus::qt::AsyncRepository repository(arguments[2]);
    const auto snapshot = narcissus::qt::Load(repository);
    return snapshot.error.code == "storage.busy" ? 23
                                                 : (snapshot.error ? 24 : 0);
  }
  if (arguments.size() == 3 && (arguments[1] == "--shutdown-probe" ||
                                arguments[1] == "--orphan-shutdown-probe")) {
    narcissus::qt::ProcessShutdownGuard shutdown_guard;
    auto repository = std::make_unique<narcissus::qt::AsyncRepository>(
        arguments[2] + "/tasks.sqlite");
    if (narcissus::qt::Load(*repository).error) return 90;
    auto coordinator =
        std::make_unique<narcissus::qt::TaskCoordinator>(repository.get());
    coordinator->SetReady(true);
    const auto entered = std::make_shared<std::atomic<bool>>(false);
    coordinator->Submit("Uncooperative fixture",
                        [entered](narcissus::qt::TaskContext&) {
                          entered->store(true);
                          QThread::msleep(6000);
                          return narcissus::domain::Error{};
                        });
    QElapsedTimer startup;
    startup.start();
    while (!entered->load() && startup.elapsed() < 5000) QTest::qWait(1);
    if (!entered->load()) return 91;
    QFile marker(arguments[2] + "/worker-entered");
    if (!marker.open(QIODevice::WriteOnly)) return 92;
    marker.write("uncooperative-6000ms");
    marker.close();
    if (arguments[1] == "--orphan-shutdown-probe") {
      coordinator.reset();
      repository.reset();
      narcissus::qt::ProcessShutdownGuard::DrainOrTerminate();
    } else {
      coordinator->BeginShutdown();
      narcissus::qt::ProcessShutdownGuard::DrainOrTerminate(
          narcissus::qt::ProcessShutdownGuard::kGraceMs,
          [&] { return coordinator->shutdownReady(); });
    }
    return 93;  // Natural six-second completion must NOT pass this regression.
  }
  narcissus::qt::FoundationTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "foundation_tests.moc"
