// SPDX-License-Identifier: GPL-3.0-only
#include "qt/storage/repository.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <utility>

#include "qt/storage/profile_paths.h"

namespace narcissus::qt {
namespace {
bool ValidId(const std::string& id) {
  const QString value = QString::fromStdString(id);
  const QUuid uuid(value);
  return !uuid.isNull() && uuid.toString(QUuid::WithoutBraces) == value;
}
bool ValidText(const std::string& text, int limit, bool empty = false) {
  const QString value = QString::fromStdString(text);
  return (empty || !value.trimmed().isEmpty()) && value.size() <= limit &&
         !value.contains(QChar::Null) && value.toUtf8().toStdString() == text;
}
domain::Error SqlFailure() {
  // Driver text may contain paths, credentials or SQL bindings.
  return MakeError("storage.sql", "Could not complete the database operation.");
}
QByteArray ErrorContext(const domain::Error& error) {
  QJsonObject context;
  for (const auto& [key, value] : error.context) {
    context.insert(QString::fromStdString(key), QString::fromStdString(value));
  }
  return QJsonDocument(context).toJson(QJsonDocument::Compact);
}
}  // namespace
QString NewId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool ValidInstance(const domain::InstanceSummary& instance) {
  return ValidId(instance.id) && ValidText(instance.name, 256) &&
         ValidText(instance.version, 128, true) &&
         ValidText(instance.directory, 32767) && instance.created_at > 0 &&
         IsSafeAbsolutePath(QString::fromStdString(instance.directory));
}
bool ValidTask(const domain::TaskSummary& task) {
  const auto state = static_cast<int>(task.state);
  return ValidId(task.id) && ValidText(task.title, 256) && state >= 0 &&
         state <= 5 && task.completed >= 0 && task.total >= -1 &&
         (task.total == -1 || task.completed <= task.total) &&
         task.created_at > 0 && task.updated_at >= task.created_at &&
         (domain::IsTerminal(task.state) ? task.finished_at >= task.updated_at
                                         : task.finished_at == 0) &&
         (task.state != domain::TaskState::kSucceeded || !task.error) &&
         (task.state != domain::TaskState::kFailed ||
          static_cast<bool>(task.error));
}

// Never exposed outside the worker. Every SQL query/connection is constructed,
// used and destroyed on this object's thread, including startup and shutdown.
// The independent owner lease may outlive the connection until canceled work
// exits.
class RepositoryWorker : public QObject {
  Q_OBJECT
 public:
  explicit RepositoryWorker(QString path) : path_(std::move(path)) {}
  ~RepositoryWorker() override { Close(); }
  RepositorySnapshot Open() {
    AssertThread();
    RepositorySnapshot result;
    if (opened_) {
      result.error =
          MakeError("storage.started", "The database is already open.");
      return result;
    }
    auto fail = [&](domain::Error error) {
      result.error = std::move(error);
      return result;
    };
    if (!SafePaths()) {
      return fail(MakeError("storage.path", "The database path is unsafe."));
    }
    if (!QDir().mkpath(QFileInfo(path_).absolutePath()))
      return fail(SqlFailure());
    if (!SafePaths())
      return fail(MakeError("storage.path", "The database path is unsafe."));
    lock_ = std::make_shared<QLockFile>(path_ + ".lock");
    lock_->setStaleLockTime(0);
    if (!lock_->tryLock(0)) {
      return fail(MakeError("storage.busy", "The profile database is in use."));
    }
    // Inspect existing databases read-only before setting any write PRAGMAs.
    if (QFileInfo::exists(path_)) {
      Connect(true);
      if (!db_.open()) return fail(SqlFailure());
      auto error = CheckSchema(true);
      if (!error) error = CheckStoredData();
      Disconnect();
      if (error) return fail(error);
    }
    Connect(false);
    if (!db_.open()) return fail(SqlFailure());
    if (auto error = CheckSchema(true)) return fail(error);
    if (auto error = CheckStoredData()) return fail(error);
    if (auto error = Migrate()) return fail(error);
    // Schema validation also detects missing/renamed columns before writes.
    if (auto error = CheckSchema(false)) return fail(error);
    QSqlQuery query(db_);
    if (!query.exec("PRAGMA foreign_keys=ON") ||
        !query.exec("PRAGMA journal_mode=WAL"))
      return fail(SqlFailure());
    // Atomically recover unfinished records and read the initial snapshot.
    if (!db_.transaction()) return fail(SqlFailure());
    query.prepare(
        "UPDATE tasks SET state=5, finished_at=MAX(updated_at,created_at,?), "
        "updated_at=MAX(updated_at,created_at,?), "
        "error_code='task.interrupted', "
        "error_message='The previous session ended before completion.', "
        "error_context='{}' WHERE state IN (0,1)");
    const auto now = QDateTime::currentMSecsSinceEpoch();
    query.addBindValue(now);
    query.addBindValue(now);
    if (!query.exec()) {
      db_.rollback();
      return fail(SqlFailure());
    }
    if (!query.exec(
            "SELECT id,name,version,directory,created_at FROM instances "
            "ORDER BY created_at,id")) {
      db_.rollback();
      return fail(SqlFailure());
    }
    while (query.next()) {
      domain::InstanceSummary entry{query.value(0).toString().toStdString(),
                                    query.value(1).toString().toStdString(),
                                    query.value(2).toString().toStdString(),
                                    query.value(3).toString().toStdString(),
                                    query.value(4).toLongLong()};
      if (!ValidInstance(entry)) {
        db_.rollback();
        return fail(MakeError("storage.invalid", "Invalid instance metadata."));
      }
      result.instances.push_back(std::move(entry));
    }
    if (!query.exec(
            "SELECT id,title,state,completed,total,created_at,updated_at,"
            "finished_at,error_code,error_message,error_context FROM tasks "
            "ORDER BY created_at,id")) {
      db_.rollback();
      return fail(SqlFailure());
    }
    while (query.next()) {
      auto entry = ReadTask(query);
      if (!ValidTask(entry)) {
        db_.rollback();
        return fail(MakeError("storage.invalid", "Invalid task history."));
      }
      result.tasks.push_back(std::move(entry));
    }
    query.finish();
    if (!db_.commit()) {
      db_.rollback();
      return fail(SqlFailure());
    }
    opened_ = true;
    return result;
  }
  void Release() { Close(); }
  void Load() {
    auto snapshot = Open();
    if (snapshot.error) Release();
    auto lease = snapshot.error ? std::shared_ptr<void>{} : lock_;
    emit loaded(std::move(snapshot), std::move(lease));
  }
  void Insert(QString id, std::vector<domain::InstanceSummary> entries,
              bool update) {
    auto error = WriteInstances(entries, update);
    if (!error) emit instancesSaved(entries);
    emit finished(id, error);
  }
  void StoreTask(QString id, domain::TaskSummary task, bool insert) {
    emit finished(id, WriteTask(std::move(task), insert));
  }
 signals:
  void loaded(narcissus::qt::RepositorySnapshot snapshot,
              std::shared_ptr<void> lease);
  void finished(QString request_id, narcissus::domain::Error error);
  void instancesSaved(
      std::vector<narcissus::domain::InstanceSummary> instances);

 public:
  domain::Error WriteInstances(
      const std::vector<domain::InstanceSummary>& entries, bool update) {
    AssertThread();
    for (const auto& entry : entries) {
      if (!ValidInstance(entry))
        return MakeError("instance.invalid", "Invalid instance metadata.");
    }
    if (auto error = Begin()) return error;
    for (const auto& entry : entries) {
      QSqlQuery query(db_);
      query.prepare(
          update
              ? "UPDATE instances SET name=?,version=?,directory=? WHERE id=? "
                "AND created_at=?"
              : "INSERT INTO instances(name,version,directory,id,created_at) "
                "VALUES(?,?,?,?,?)");
      query.addBindValue(QString::fromStdString(entry.name));
      query.addBindValue(QString::fromStdString(entry.version));
      query.addBindValue(QString::fromStdString(entry.directory));
      query.addBindValue(QString::fromStdString(entry.id));
      query.addBindValue(static_cast<qint64>(entry.created_at));
      if (!query.exec() || (update && query.numRowsAffected() != 1)) {
        db_.rollback();
        return MakeError("instance.conflict",
                         "Instance metadata conflicts with the stored record.");
      }
    }
    return Commit();
  }
  domain::Error WriteTask(domain::TaskSummary task, bool insert) {
    AssertThread();
    task.error = SafeError(std::move(task.error));
    if (!ValidTask(task) ||
        (insert && task.state != domain::TaskState::kQueued)) {
      return MakeError("task.invalid", "Invalid task history record.");
    }
    if (auto error = Begin()) return error;
    QSqlQuery query(db_);
    if (!insert) {
      query.prepare(
          "SELECT id,title,state,completed,total,created_at,updated_at,"
          "finished_at,error_code,error_message,error_context FROM tasks WHERE "
          "id=?");
      query.addBindValue(QString::fromStdString(task.id));
      if (!query.exec() || !query.next()) {
        db_.rollback();
        return MakeError("task.missing", "Task history was not found.");
      }
      const auto old = ReadTask(query);
      const bool transition = (old.state == domain::TaskState::kQueued &&
                               (task.state == domain::TaskState::kRunning ||
                                domain::IsTerminal(task.state))) ||
                              (old.state == domain::TaskState::kRunning &&
                               (task.state == domain::TaskState::kRunning ||
                                domain::IsTerminal(task.state)));
      if (!transition || task.created_at != old.created_at ||
          task.title != old.title || task.completed < old.completed ||
          task.updated_at < old.updated_at) {
        db_.rollback();
        return MakeError("task.transition", "Invalid task state transition.");
      }
      query.finish();
    }
    query.prepare(
        insert
            ? "INSERT INTO "
              "tasks(title,state,completed,total,created_at,updated_at,"
              "finished_at,"
              "error_code,error_message,error_context,id) "
              "VALUES(?,?,?,?,?,?,?,?,?,?,?)"
            : "UPDATE tasks SET "
              "title=?,state=?,completed=?,total=?,created_at=?,updated_at=?,"
              "finished_at=?,error_code=?,error_message=?,error_context=? "
              "WHERE id=?");
    query.addBindValue(QString::fromStdString(task.title));
    query.addBindValue(static_cast<int>(task.state));
    query.addBindValue(static_cast<qint64>(task.completed));
    query.addBindValue(static_cast<qint64>(task.total));
    query.addBindValue(static_cast<qint64>(task.created_at));
    query.addBindValue(static_cast<qint64>(task.updated_at));
    query.addBindValue(static_cast<qint64>(task.finished_at));
    query.addBindValue(QString::fromStdString(task.error.code));
    query.addBindValue(QString::fromStdString(task.error.message));
    query.addBindValue(QString::fromUtf8(ErrorContext(task.error)));
    query.addBindValue(QString::fromStdString(task.id));
    if (!query.exec()) {
      db_.rollback();
      return MakeError("task.conflict",
                       "Task history conflicts with the stored record.");
    }
    return Commit();
  }

 private:
  void AssertThread() const {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(QThread::currentThread() !=
             QCoreApplication::instance()->thread());
  }
  void Connect(bool readonly) {
    connection_ = "narcissus-" + NewId();
    db_ = QSqlDatabase::addDatabase("QSQLITE", connection_);
    db_.setDatabaseName(path_);
    db_.setConnectOptions(
        readonly ? "QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=1000"
                 : "QSQLITE_BUSY_TIMEOUT=1000");
  }
  void Disconnect() {
    if (db_.isValid()) db_.close();
    db_ = QSqlDatabase();
    if (!connection_.isEmpty()) QSqlDatabase::removeDatabase(connection_);
    connection_.clear();
  }
  void Close() {
    AssertThread();
    Disconnect();
    lock_.reset();
    opened_ = false;
  }
  int Pragma(const QString& sql) {
    QSqlQuery query(db_);
    return query.exec(sql) && query.next() ? query.value(0).toInt() : -1;
  }
  domain::Error CheckSchema(bool migrating) {
    const int version = Pragma("PRAGMA user_version");
    const int app = Pragma("PRAGMA application_id");
    if (version > AsyncRepository::kSchemaVersion) {
      return MakeError("storage.newer_schema",
                       "This profile requires a newer launcher.");
    }
    if (version < 0 ||
        (version > 0 && app != AsyncRepository::kApplicationId)) {
      return MakeError("storage.schema", "The database schema is unsupported.");
    }
    QSqlQuery query(db_);
    if (version == 0) {
      if (!query.exec("SELECT name FROM sqlite_master WHERE type='table' AND "
                      "name NOT LIKE 'sqlite_%'") ||
          query.next() ||
          (app != 0 && app != AsyncRepository::kApplicationId)) {
        return MakeError("storage.schema",
                         "The database schema is unsupported.");
      }
      return migrating
                 ? domain::Error{}
                 : MakeError("storage.schema", "The database schema changed.");
    }
    if (!migrating && version != AsyncRepository::kSchemaVersion) {
      return MakeError("storage.schema", "The database schema changed.");
    }
    if (!query.exec("SELECT id,name,version,directory,created_at FROM "
                    "instances LIMIT 0") ||
        !query.exec(
            version == 1
                ? "SELECT "
                  "id,title,state,completed,total,created_at,finished_at,error_"
                  "code,error_message,error_context FROM tasks LIMIT 0"
                : "SELECT "
                  "id,title,state,completed,total,created_at,updated_at,"
                  "finished_at,error_code,error_message,error_context FROM "
                  "tasks LIMIT 0")) {
      return MakeError("storage.schema", "The database schema is unsupported.");
    }
    return {};
  }
  domain::Error CheckStoredData() {
    const int version = Pragma("PRAGMA user_version");
    if (version == 0) return {};
    QSqlQuery query(db_);
    if (!query.exec(
            "SELECT id,name,version,directory,created_at FROM instances"))
      return SqlFailure();
    QSet<QString> instance_ids;
    while (query.next()) {
      const QString id = query.value(0).toString();
      if (instance_ids.contains(id))
        return MakeError("storage.invalid", "Duplicate instance identifiers.");
      instance_ids.insert(id);
      if (!ValidInstance({query.value(0).toString().toStdString(),
                          query.value(1).toString().toStdString(),
                          query.value(2).toString().toStdString(),
                          query.value(3).toString().toStdString(),
                          query.value(4).toLongLong()}))
        return MakeError("storage.invalid", "Invalid instance metadata.");
    }
    if (!query.exec(version == 1
                        ? "SELECT "
                          "id,title,state,completed,total,created_at,MAX("
                          "created_at,finished_at),finished_at,error_code,"
                          "error_message,error_context FROM tasks"
                        : "SELECT "
                          "id,title,state,completed,total,created_at,updated_"
                          "at,finished_at,error_code,error_message,error_"
                          "context FROM tasks"))
      return SqlFailure();
    QSet<QString> task_ids;
    while (query.next()) {
      const QString id = query.value(0).toString();
      if (task_ids.contains(id))
        return MakeError("storage.invalid", "Duplicate task identifiers.");
      task_ids.insert(id);
      const auto context =
          QJsonDocument::fromJson(query.value(10).toString().toUtf8());
      if (!context.isObject() || !ValidTask(ReadTask(query)))
        return MakeError("storage.invalid", "Invalid task history.");
    }
    return {};
  }
  domain::Error Migrate() {
    const int version = Pragma("PRAGMA user_version");
    if (version == AsyncRepository::kSchemaVersion) return {};
    if (!db_.transaction()) return SqlFailure();
    QSqlQuery query(db_);
    bool success = true;
    if (version == 0) {
      success = query.exec(
                    "CREATE TABLE instances(id TEXT PRIMARY KEY NOT NULL,name "
                    "TEXT NOT NULL,"
                    "version TEXT NOT NULL,directory TEXT NOT NULL,created_at "
                    "INTEGER NOT NULL CHECK(created_at>0))") &&
                query.exec(
                    "CREATE TABLE tasks(id TEXT PRIMARY KEY NOT NULL,title "
                    "TEXT NOT NULL,"
                    "state INTEGER NOT NULL CHECK(state BETWEEN 0 AND 5),"
                    "completed INTEGER NOT NULL CHECK(completed>=0),total "
                    "INTEGER NOT NULL CHECK(total>=-1),"
                    "created_at INTEGER NOT NULL,finished_at INTEGER NOT NULL,"
                    "error_code TEXT NOT NULL,error_message TEXT NOT "
                    "NULL,error_context TEXT NOT NULL,"
                    "CHECK(total=-1 OR completed<=total))");
    }
    success =
        success &&
        query.exec(
            "ALTER TABLE tasks ADD COLUMN updated_at INTEGER NOT NULL DEFAULT "
            "0") &&
        query.exec("UPDATE tasks SET updated_at=MAX(created_at,finished_at)") &&
        query.exec(QString("PRAGMA application_id=%1")
                       .arg(AsyncRepository::kApplicationId)) &&
        query.exec(QString("PRAGMA user_version=%1")
                       .arg(AsyncRepository::kSchemaVersion));
    if (!success) {
      db_.rollback();
      return SqlFailure();
    }
    return Commit();
  }
  bool SafePaths() const {
    for (const auto& suffix : {QString{}, QString(".lock"), QString("-journal"),
                               QString("-wal"), QString("-shm")})
      if (!IsSafeStoragePath(path_ + suffix)) return false;
    return true;
  }
  domain::Error Begin() {
    if (!SafePaths())
      return MakeError("storage.path", "The database path is unsafe.");
    if (!opened_)
      return MakeError("storage.unavailable",
                       "The profile database is unavailable.");
    if (!db_.transaction()) return SqlFailure();
    if (auto error = CheckSchema(false)) {
      db_.rollback();
      return error;
    }
    return {};
  }
  domain::Error Commit() {
    if (!db_.commit()) {
      db_.rollback();
      return SqlFailure();
    }
    return {};
  }
  static domain::TaskSummary ReadTask(QSqlQuery& query) {
    domain::TaskSummary task;
    task.id = query.value(0).toString().toStdString();
    task.title = query.value(1).toString().toStdString();
    task.state = static_cast<domain::TaskState>(query.value(2).toInt());
    task.completed = query.value(3).toLongLong();
    task.total = query.value(4).toLongLong();
    task.created_at = query.value(5).toLongLong();
    task.updated_at = query.value(6).toLongLong();
    task.finished_at = query.value(7).toLongLong();
    task.error.code = query.value(8).toString().toStdString();
    task.error.message = query.value(9).toString().toStdString();
    const auto context =
        QJsonDocument::fromJson(query.value(10).toString().toUtf8()).object();
    for (auto it = context.begin(); it != context.end(); ++it)
      task.error.context.emplace(it.key().toStdString(),
                                 it.value().toString().toStdString());
    task.error = SafeError(std::move(task.error));
    task.history_persisted = true;
    return task;
  }
  QString path_;
  QString connection_;
  QSqlDatabase db_;
  std::shared_ptr<QLockFile> lock_;
  bool opened_ = false;
};

AsyncRepository::AsyncRepository(QString database_path, QObject* parent)
    : QObject(parent),
      worker_thread_(new QThread),
      worker_(new RepositoryWorker(std::move(database_path))) {
  qRegisterMetaType<RepositorySnapshot>();
  qRegisterMetaType<domain::Error>();
  qRegisterMetaType<domain::TaskSummary>();
  qRegisterMetaType<std::vector<domain::InstanceSummary>>();
  qRegisterMetaType<std::shared_ptr<void>>();
  worker_->moveToThread(worker_thread_);
  connect(worker_, &RepositoryWorker::loaded, this,
          [this](RepositorySnapshot snapshot, std::shared_ptr<void> lease) {
            owner_lease_ = std::move(lease);
            emit loaded(std::move(snapshot));
          });
  connect(worker_, &RepositoryWorker::finished, this,
          &AsyncRepository::finished);
  connect(worker_, &RepositoryWorker::instancesSaved, this,
          &AsyncRepository::instancesSaved);
  connect(worker_thread_, &QThread::finished, worker_, &QObject::deleteLater);
  connect(worker_thread_, &QThread::finished, worker_thread_,
          &QObject::deleteLater);
  worker_thread_->setObjectName("narcissus-database");
  worker_thread_->start();
}
AsyncRepository::~AsyncRepository() {
  // Nonblocking destruction: accepted commands drain before quit. The worker
  // and its heap-owned thread delete themselves after SQL closes. Queued signal
  // delivery to this receiver is automatically disconnected on destruction.
  // No worker lambda ever captures this repository or an application QObject.
  QMetaObject::invokeMethod(
      worker_, [worker_thread = worker_thread_] { worker_thread->quit(); },
      Qt::QueuedConnection);
  owner_lease_.reset();
}
std::shared_ptr<void> AsyncRepository::taskOwnerLease() const {
  Q_ASSERT(QThread::currentThread() == thread());
  return owner_lease_;
}
void AsyncRepository::Start() {
  Q_ASSERT(QThread::currentThread() == thread());
  if (started_) return;
  started_ = true;
  QMetaObject::invokeMethod(
      worker_, [worker = worker_] { worker->Load(); }, Qt::QueuedConnection);
}
QString AsyncRepository::InsertInstances(
    std::vector<domain::InstanceSummary> instances) {
  Q_ASSERT(QThread::currentThread() == thread());
  const QString id = NewId();
  QMetaObject::invokeMethod(
      worker_,
      [worker = worker_, id, entries = std::move(instances)]() mutable {
        worker->Insert(id, std::move(entries), false);
      },
      Qt::QueuedConnection);
  return id;
}
QString AsyncRepository::UpdateInstance(domain::InstanceSummary instance) {
  Q_ASSERT(QThread::currentThread() == thread());
  const QString id = NewId();
  QMetaObject::invokeMethod(
      worker_,
      [worker = worker_, id, entry = std::move(instance)]() mutable {
        worker->Insert(id, {std::move(entry)}, true);
      },
      Qt::QueuedConnection);
  return id;
}
QString AsyncRepository::SaveTask(domain::TaskSummary task, bool insert) {
  Q_ASSERT(QThread::currentThread() == thread());
  const QString id = NewId();
  QMetaObject::invokeMethod(
      worker_,
      [worker = worker_, id, task = std::move(task), insert]() mutable {
        worker->StoreTask(id, std::move(task), insert);
      },
      Qt::QueuedConnection);
  return id;
}
}  // namespace narcissus::qt
#include "repository.moc"
