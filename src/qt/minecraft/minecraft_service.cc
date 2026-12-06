// SPDX-License-Identifier: GPL-3.0-only
#include "qt/minecraft/minecraft_service.h"

#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <algorithm>
namespace narcissus::qt {
MinecraftCatalogueModel::MinecraftCatalogueModel(QObject* parent)
    : QAbstractListModel(parent) {}
int MinecraftCatalogueModel::count() const { return visible_.size(); }
int MinecraftCatalogueModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : count();
}
QVariant MinecraftCatalogueModel::data(const QModelIndex& index,
                                       int role) const {
  if (!index.isValid() || index.model() != this || index.row() < 0 ||
      index.row() >= count())
    return {};
  const auto& e = visible_[index.row()];
  if (role == IdRole || role == Qt::DisplayRole) return e.id;
  if (role == TypeRole) return e.type;
  if (role == ReleaseTimeRole) return e.release_time;
  return {};
}
QHash<int, QByteArray> MinecraftCatalogueModel::roleNames() const {
  return {{IdRole, "versionId"},
          {TypeRole, "versionType"},
          {ReleaseTimeRole, "releaseTime"}};
}
void MinecraftCatalogueModel::SetCatalogue(const VersionCatalogue& catalogue) {
  all_ = catalogue.entries;
  Apply();
}
QString MinecraftCatalogueModel::search() const { return search_; }
QString MinecraftCatalogueModel::filter() const { return filter_; }
void MinecraftCatalogueModel::setSearch(const QString& value) {
  if (value.size() > 128 || value == search_) return;
  search_ = value;
  Apply();
}
void MinecraftCatalogueModel::setFilter(const QString& value) {
  if (!QStringList{"all", "release", "snapshot", "old_alpha", "old_beta"}
           .contains(value) ||
      value == filter_)
    return;
  filter_ = value;
  Apply();
}
void MinecraftCatalogueModel::Apply() {
  QList<CatalogueEntry> target;
  QSet<QString> keep;
  for (const auto& e : all_)
    if ((filter_ == "all" || e.type == filter_) &&
        e.id.contains(search_, Qt::CaseInsensitive)) {
      target.append(e);
      keep.insert(e.id);
    }
  for (int i = count() - 1; i >= 0; --i)
    if (!keep.contains(visible_[i].id)) {
      beginRemoveRows({}, i, i);
      visible_.removeAt(i);
      endRemoveRows();
    }
  for (int i = 0; i < target.size(); ++i) {
    if (i < count() && visible_[i].id == target[i].id) {
      visible_[i] = target[i];
      emit dataChanged(index(i), index(i));
      continue;
    }
    int found = -1;
    for (int j = i + 1; j < count(); ++j)
      if (visible_[j].id == target[i].id) {
        found = j;
        break;
      }
    if (found >= 0) {
      beginMoveRows({}, found, found, {}, i);
      visible_.move(found, i);
      endMoveRows();
      visible_[i] = target[i];
      emit dataChanged(index(i), index(i));
    } else {
      beginInsertRows({}, i, i);
      visible_.insert(i, target[i]);
      endInsertRows();
    }
  }
  emit changed();
}
MinecraftService::MinecraftService(TaskCoordinator* coordinator,
                                   AsyncRepository* repository,
                                   InstanceModel* instances,
                                   SettingsController* settings,
                                   QString profile, QObject* parent)
    : QObject(parent),
      coordinator_(coordinator),
      repository_(repository),
      instances_(instances),
      settings_(settings),
      profile_(std::move(profile)),
      catalogue_(this),
      game_(this),
      source_timer_(this) {
  source_timer_.setInterval(100);
  connect(&source_timer_, &QTimer::timeout, this, [this] {
    if (operation_ != Operation::kInstall || !retry_request_.download_status)
      return;
    QString source;
    {
      std::lock_guard lock(retry_request_.download_status->mutex);
      source = SanitizedUrl(retry_request_.download_status->actual_source);
    }
    if (source != actual_source_) {
      actual_source_ = source;
      emit changed();
    }
  });
  source_timer_.start();
  connect(coordinator_, &TaskCoordinator::jobReady, this,
          [this](const QString& id) {
            if (id == task_id_ && pending_) Register();
          });
  connect(repository_, &AsyncRepository::finished, this,
          [this](const QString& request, const domain::Error& error) {
            if (request != registration_ || !pending_) return;
            registration_.clear();
            if (error) {
              coordinator_->Finalize(
                  task_id_, MakeError("minecraft.registration",
                                      "The installed files could not be "
                                      "registered. Retry or recover."));
            } else if (!registration_queue_.isEmpty()) {
              AcceptRegistered(registration_queue_.takeFirst());
              RegisterNext();
            }
            emit changed();
          });
  connect(coordinator_, &TaskCoordinator::taskChanged, this,
          [this](const domain::TaskSummary& task) {
            if (QString::fromStdString(task.id) != task_id_) return;
            received_ = task.completed;
            if (task.finalizing) status_ = "finalizing";
            emit changed();
          });
  connect(coordinator_, &TaskCoordinator::taskRejected, this,
          [this](const QString& id, const domain::Error& error) {
            if (id != task_id_) return;
            failed_operation_ = operation_;
            pending_.reset();
            task_id_.clear();
            error_ = error;
            status_ = "failed";
            emit changed();
          });
  connect(
      coordinator_, &TaskCoordinator::taskFinished, this,
      [this](const domain::TaskSummary& task) {
        if (QString::fromStdString(task.id) != task_id_ || !pending_) return;
        error_ = task.error;
        if (!task.history_persisted) {
          // Retain catalogue/installed/launch data through
          // RetryPersistence. This event is provisional, not permission to
          // drop a job result or launch.
          status_ = "persistenceFailed";
          emit changed();
          return;
        }
        const auto result = pending_;
        const auto op = operation_;
        failed_operation_ = task.state == domain::TaskState::kSucceeded
                                ? std::optional<Operation>{}
                                : std::optional<Operation>{op};
        pending_.reset();
        task_id_.clear();
        if (task.state == domain::TaskState::kSucceeded) {
          error_ = {};
          status_ = "ready";
          if (op == Operation::kCatalogue) {
            catalogue_bytes_ = result->catalogue.bytes;
            catalogue_.SetCatalogue(result->catalogue.catalogue);
          } else if (op == Operation::kPrepare) {
            if (!closing_) game_.Start(result->prepared);
          }
        } else if (paused_ && (task.error.code == "download.paused" ||
                               task.error.code == "task.paused")) {
          status_ = "paused";
          error_ = {};
        } else
          status_ = task.state == domain::TaskState::kCanceled ? "canceled"
                                                               : "failed";
        emit changed();
        if (op == Operation::kCatalogue && initialized_ &&
            task.state == domain::TaskState::kSucceeded)
          QTimer::singleShot(0, this, [this] {
            if (!closing_ && !busy() &&
                QFileInfo::exists(
                    QDir(settings_->gameDirectory()).filePath(".narcissus")))
              recover();
          });
      });
  connect(&game_, &AsyncGameProcessService::changed, this,
          &MinecraftService::changed);
  connect(instances_, &QAbstractItemModel::dataChanged, this,
          &MinecraftService::changed);
}
void MinecraftService::Initialize() {
  if (initialized_ || closing_) return;
  initialized_ = true;
  const bool cached =
      QFileInfo::exists(QDir(profile_).filePath("minecraft/catalogue.json"));
  const bool owned = QFileInfo::exists(
      QDir(settings_->gameDirectory()).filePath(".narcissus"));
  // A clean first-run profile creates neither invented catalogue rows nor
  // background task history. Existing data is still read/validated off-thread.
  if (!cached) {
    if (owned) recover();
    return;
  }
  auto result = std::make_shared<Result>();
  const auto profile = profile_;
  const auto io = io_;
  Submit(
      Operation::kCatalogue, tr("Read version catalogue"),
      [profile, io, result](TaskContext& context) {
        auto read = MinecraftInstall::Catalogue(profile, false, context, io);
        if (read) result->catalogue = read.value;
        return read.error;
      },
      result);
}
QString MinecraftService::Submit(Operation operation, QString title,
                                 TaskCoordinator::Job job,
                                 std::shared_ptr<Result> result,
                                 bool finalize) {
  if (busy() || closing_) return {};
  const QString id = coordinator_->Submit(std::move(title), std::move(job),
                                          {60 * 60 * 1000, finalize});
  if (id.isEmpty()) return {};
  operation_ = operation;
  failed_operation_.reset();
  pending_ = std::move(result);
  task_id_ = id;
  error_ = {};
  actual_source_.clear();
  received_ = 0;
  status_ = "working";
  emit changed();
  return id;
}
void MinecraftService::AcceptRegistered(const MinecraftInstalled& installed) {
  instances_->Upsert(installed.instance);
  const QString id = QString::fromStdString(installed.instance.id);
  instances_->SetLaunchable(id, true);
  if (current_.isEmpty() || operation_ == Operation::kInstall) current_ = id;
}
void MinecraftService::Register() {
  if (!pending_) return;
  status_ = "registering";
  registration_queue_ = pending_->installed;
  RegisterNext();
}
void MinecraftService::RegisterNext() {
  // Every row is disk-validated and acknowledged before it becomes launchable.
  // Interrupted multi-row recovery is idempotent; earlier SQL acknowledgments
  // remain valid and the remaining owned files are never removed.
  while (!registration_queue_.isEmpty()) {
    const auto& item = registration_queue_.front();
    const auto existing =
        instances_->Find(QString::fromStdString(item.instance.id));
    if (existing) {
      if (existing->directory != item.instance.directory ||
          existing->created_at != item.instance.created_at) {
        coordinator_->Finalize(
            task_id_,
            MakeError(
                "minecraft.registration",
                "Instance registration conflicts with an existing record."));
        return;
      }
      if (*existing == item.instance) {
        AcceptRegistered(registration_queue_.takeFirst());
        continue;
      }
      registration_ = repository_->UpdateInstance(item.instance);
    } else
      registration_ = repository_->InsertInstances({item.instance});
    emit changed();
    return;
  }
  coordinator_->Finalize(task_id_);
  emit changed();
}
QString MinecraftService::refresh() {
  auto result = std::make_shared<Result>();
  const auto profile = profile_;
  const auto io = io_;
  return Submit(
      Operation::kCatalogue, tr("Refresh Minecraft versions"),
      [profile, io, result](TaskContext& context) {
        auto fetched = MinecraftInstall::Catalogue(profile, true, context, io);
        if (fetched) result->catalogue = fetched.value;
        return fetched.error;
      },
      result);
}
QString MinecraftService::install(const QString& version, const QString& name,
                                  const QString& player, const QString& source,
                                  const QString& java) {
  if (busy() || catalogue_bytes_.isEmpty() ||
      !MinecraftOfflineIdentity(player) ||
      !QStringList{"automatic", "official", "mirror"}.contains(source))
    return {};
  MinecraftInstallRequest request;
  request.profile = profile_;
  request.game_root = settings_->gameDirectory();
  request.instance_id = NewId();
  request.name = name;
  request.player = player;
  request.version = version;
  request.catalogue = catalogue_bytes_;
  request.java_executable = java;
  request.io = io_;
  request.io.source = source == "official" ? SourceLock::kOfficial
                      : source == "mirror" ? SourceLock::kKnownMirror
                                           : SourceLock::kAutomatic;
  retry_request_ = request;
  paused_ = false;
  auto result = std::make_shared<Result>();
  return Submit(
      Operation::kInstall, tr("Install Minecraft %1").arg(version),
      [request, result](TaskContext& context) {
        auto installed = MinecraftInstall::Install(request, context);
        if (installed) result->installed.append(installed.value);
        return installed.error;
      },
      result, true);
}
bool MinecraftService::cancel() {
  if (!coordinator_->Cancel(task_id_)) return false;
  paused_ = false;
  return true;
}
bool MinecraftService::pause() {
  if (!busy() || operation_ != Operation::kInstall ||
      status_ == "registering" || status_ == "finalizing")
    return false;
  if (!coordinator_->Pause(task_id_)) return false;
  paused_ = true;
  retry_request_.transfer->paused.store(true);
  return true;
}
QString MinecraftService::retry() {
  if (busy()) {
    coordinator_->RetryPersistence(task_id_);
    return task_id_;
  }
  if (failed_operation_ == Operation::kRecovery)
    return RecoverAt(recovery_root_);
  if (failed_operation_ == Operation::kCatalogue) return refresh();
  if (failed_operation_ != Operation::kInstall ||
      retry_request_.instance_id.isEmpty())
    return {};
  auto request = retry_request_;
  request.transfer = std::make_shared<TransferControl>();
  request.download_status = std::make_shared<DownloadStatus>();
  retry_request_ = request;
  paused_ = false;
  auto result = std::make_shared<Result>();
  return Submit(
      Operation::kInstall, tr("Install Minecraft %1").arg(request.version),
      [request, result](TaskContext& context) {
        auto installed = MinecraftInstall::Install(request, context);
        if (installed) result->installed.append(installed.value);
        return installed.error;
      },
      result, true);
}
bool MinecraftService::choose(const QString& id) {
  if (!instances_->IsLaunchable(id) || game_.active()) return false;
  current_ = id;
  emit changed();
  return true;
}
QString MinecraftService::launch() {
  if (!canLaunch()) return {};
  const auto instance = *instances_->Find(current_);
  const auto profile = profile_;
  const auto root = settings_->gameDirectory();
  auto result = std::make_shared<Result>();
  return Submit(
      Operation::kPrepare, tr("Prepare Minecraft"),
      [profile, root, instance, result](TaskContext& context) {
        auto prepared =
            MinecraftInstall::Prepare(profile, root, instance, context);
        if (prepared) result->prepared = prepared.value;
        return prepared.error;
      },
      result);
}
QString MinecraftService::rename(const QString& id, const QString& name) {
  if (busy() || game_.active() || !instances_->IsLaunchable(id)) return {};
  const auto profile = profile_;
  const auto root = settings_->gameDirectory();
  auto result = std::make_shared<Result>();
  return Submit(
      Operation::kRename, tr("Rename instance"),
      [profile, root, id, name, result](TaskContext& context) {
        auto renamed =
            MinecraftInstall::Rename(profile, root, id, name, context);
        if (renamed) result->installed.append(renamed.value);
        return renamed.error;
      },
      result, true);
}
QString MinecraftService::recover() {
  return RecoverAt(settings_->gameDirectory());
}
QString MinecraftService::RecoverAt(const QString& root) {
  if (busy() || closing_) return {};
  const auto profile = profile_;
  recovery_root_ = root;
  auto result = std::make_shared<Result>();
  return Submit(
      Operation::kRecovery, tr("Recover installed instances"),
      [profile, root, result](TaskContext& context) {
        auto recovered = MinecraftInstall::Recover(profile, root, context);
        if (recovered) result->installed = recovered.value;
        return recovered.error;
      },
      result, true);
}
void MinecraftService::BeginShutdown() {
  source_timer_.stop();
  closing_ = true;
  game_.Detach();
}
void MinecraftService::SetFixtureIo(MinecraftIo io) {
  if (!initialized_ && !busy()) io_ = std::move(io);
}
MinecraftCatalogueModel* MinecraftService::catalogue() { return &catalogue_; }
AsyncGameProcessService* MinecraftService::game() { return &game_; }
bool MinecraftService::busy() const { return bool(pending_); }
QString MinecraftService::status() const { return status_; }
QString MinecraftService::error() const { return PresentError(error_); }
QString MinecraftService::taskId() const { return task_id_; }
QString MinecraftService::currentId() const { return current_; }
QString MinecraftService::currentName() const {
  const auto instance = instances_->Find(current_);
  return instance ? QString::fromStdString(instance->name) : QString();
}
QString MinecraftService::currentVersion() const {
  const auto instance = instances_->Find(current_);
  return instance ? QString::fromStdString(instance->version) : QString();
}
bool MinecraftService::canLaunch() const {
  return !closing_ && !busy() && !game_.active() &&
         instances_->IsLaunchable(current_);
}
qint64 MinecraftService::received() const { return received_; }
QString MinecraftService::actualSource() const { return actual_source_; }
}  // namespace narcissus::qt
