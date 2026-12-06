// SPDX-License-Identifier: GPL-3.0-only
#include "qt/application/application_facade.h"

#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <utility>
namespace narcissus::qt {
namespace {
ProfilePaths LegacyPaths(const QString& settings, const QString& games) {
  const QString root = QFileInfo(settings).absolutePath();
  ProfilePaths paths = ResolveProfilePaths(root).paths;
  paths.settings = QFileInfo(settings).absoluteFilePath();
  paths.games = games;
  return paths;
}
}  // namespace
ApplicationFacade::ApplicationFacade(QString settings_path,
                                     QString game_directory, QObject* parent)
    : ApplicationFacade(LegacyPaths(settings_path, game_directory), parent) {}
ApplicationFacade::ApplicationFacade(ProfilePaths paths, QObject* parent)
    : QObject(parent),
      paths_(std::move(paths)),
      settings_(paths_.settings, paths_.games, this),
      instances_(this),
      tasks_(this),
      logger_(paths_.logs),
      repository_(paths_.database, this),
      coordinator_(&repository_, this),
      java_(&coordinator_, paths_.root, this),
      minecraft_(&coordinator_, &repository_, &instances_, &settings_,
                 paths_.root, this) {
  connect(
      &repository_, &AsyncRepository::loaded, this,
      [this](RepositorySnapshot snapshot) {
        loading_ = false;
        if (snapshot.error) {
          SetError(snapshot.error);
          return;
        }
        if (!instances_.ReplaceEntries(std::move(snapshot.instances)) ||
            !tasks_.ReplaceEntries(std::move(snapshot.tasks))) {
          SetError(MakeError("storage.invalid", "Invalid profile records."));
          return;
        }
        if (closing_) {
          emit storageStateChanged();
          return;
        }
        ready_ = true;
        coordinator_.SetReady(true);
        QTimer::singleShot(0, &minecraft_, &MinecraftService::Initialize);
        emit storageStateChanged();
      });
  connect(&repository_, &AsyncRepository::instancesSaved, this,
          [this](const std::vector<domain::InstanceSummary>& entries) {
            for (const auto& entry : entries) instances_.Upsert(entry);
          });
  connect(&repository_, &AsyncRepository::finished, this,
          [this](const QString&, const domain::Error& error) {
            if (error) {
              const auto cause = error_.context.find("cause");
              if (error_.code == "task.persistence" &&
                  cause != error_.context.end() && cause->second == error.code)
                return;
              SetError(error);
            }
          });
  connect(&coordinator_, &TaskCoordinator::taskChanged, this,
          [this](domain::TaskSummary task) { tasks_.Upsert(std::move(task)); });
  connect(&coordinator_, &TaskCoordinator::errorOccurred, this,
          &ApplicationFacade::SetError);
  connect(&coordinator_, &TaskCoordinator::taskFinished, this,
          [this](const domain::TaskSummary& task) {
            const auto task_id = error_.context.find("taskId");
            if (task.history_persisted && error_.code == "task.persistence" &&
                task_id != error_.context.end() && task_id->second == task.id)
              SetError(task.error);
            if (task.error) logger_.LogError(task.error);
          });
  connect(&settings_, &SettingsController::errorChanged, this, [this] {
    tasks_.RetranslateErrors();
    emit storageStateChanged();
  });
  connect(&settings_, &SettingsController::changed, this, [this] {
    if (!initialization_started_ && !settings_.storageBlocked())
      QTimer::singleShot(0, this, &ApplicationFacade::Initialize);
  });
  QTimer::singleShot(0, this, &ApplicationFacade::Initialize);
}
void ApplicationFacade::Initialize() {
  if (closing_ || initialization_started_) return;
  for (const auto& path : {paths_.root, paths_.settings, paths_.database,
                           paths_.logs, paths_.games}) {
    if (!IsSafeStoragePath(path)) {
      loading_ = false;
      SetError(MakeError("profile.link",
                         "Profile entries cannot be links or junctions."));
      return;
    }
  }
  if (settings_.storageBlocked()) {
    loading_ = false;
    SetError(MakeError("profile.unsupported",
                       "The existing preferences cannot be read safely."));
    return;
  }
  initialization_started_ = true;
  loading_ = true;
  error_ = {};
  emit storageStateChanged();
  repository_.Start();
}
void ApplicationFacade::SetError(domain::Error error) {
  error_ = SafeError(std::move(error));
  logger_.LogError(error_);
  emit storageStateChanged();
}
SettingsController* ApplicationFacade::settings() { return &settings_; }
InstanceModel* ApplicationFacade::instances() { return &instances_; }
TaskModel* ApplicationFacade::tasks() { return &tasks_; }
JavaService* ApplicationFacade::java() { return &java_; }
MinecraftService* ApplicationFacade::minecraft() { return &minecraft_; }
AsyncRepository* ApplicationFacade::repository() { return &repository_; }
TaskCoordinator* ApplicationFacade::coordinator() { return &coordinator_; }
LocalLogger* ApplicationFacade::logger() { return &logger_; }
const ProfilePaths& ApplicationFacade::profilePaths() const { return paths_; }
bool ApplicationFacade::loading() const { return loading_; }
bool ApplicationFacade::ready() const { return ready_; }
QString ApplicationFacade::error() const { return PresentError(error_); }
QString ApplicationFacade::errorCode() const {
  return QString::fromStdString(error_.code);
}
QVariantMap ApplicationFacade::errorContext() const {
  QVariantMap context;
  for (const auto& [key, value] : error_.context)
    context.insert(QString::fromStdString(key), QString::fromStdString(value));
  return context;
}
void ApplicationFacade::BeginShutdown() {
  closing_ = true;
  ready_ = false;
  minecraft_.BeginShutdown();
  coordinator_.BeginShutdown();
  emit storageStateChanged();
}
bool ApplicationFacade::retryTaskPersistence(const QString& id) {
  return coordinator_.RetryPersistence(id);
}
bool ApplicationFacade::cancelTask(const QString& id) {
  return coordinator_.Cancel(id);
}
}  // namespace narcissus::qt
