// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_MINECRAFT_MINECRAFT_SERVICE_H_
#define NARCISSUS_QT_MINECRAFT_MINECRAFT_SERVICE_H_
#include <QAbstractListModel>
#include <QObject>
#include <optional>

#include "qt/instances/instance_model.h"
#include "qt/minecraft/game_process_service.h"
#include "qt/settings/settings_controller.h"
namespace narcissus::qt {
class MinecraftCatalogueModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ count NOTIFY changed)
  Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY changed)
  Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY changed)
 public:
  enum Role { IdRole = Qt::UserRole + 1, TypeRole, ReleaseTimeRole };
  explicit MinecraftCatalogueModel(QObject* parent = nullptr);
  int count() const;
  int rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  void SetCatalogue(const VersionCatalogue& catalogue);
  QString search() const;
  QString filter() const;
  void setSearch(const QString& search);
  void setFilter(const QString& filter);
 signals:
  void changed();

 private:
  void Apply();
  QList<CatalogueEntry> all_, visible_;
  QString search_, filter_ = "release";
};
class MinecraftService : public QObject {
  Q_OBJECT
  Q_PROPERTY(
      narcissus::qt::MinecraftCatalogueModel* catalogue READ catalogue CONSTANT)
  Q_PROPERTY(narcissus::qt::AsyncGameProcessService* game READ game CONSTANT)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(QString status READ status NOTIFY changed)
  Q_PROPERTY(QString error READ error NOTIFY changed)
  Q_PROPERTY(QString taskId READ taskId NOTIFY changed)
  Q_PROPERTY(QString currentId READ currentId NOTIFY changed)
  Q_PROPERTY(QString currentName READ currentName NOTIFY changed)
  Q_PROPERTY(QString currentVersion READ currentVersion NOTIFY changed)
  Q_PROPERTY(bool canLaunch READ canLaunch NOTIFY changed)
  Q_PROPERTY(qint64 received READ received NOTIFY changed)
  Q_PROPERTY(QString actualSource READ actualSource NOTIFY changed)
 public:
  MinecraftService(TaskCoordinator* coordinator, AsyncRepository* repository,
                   InstanceModel* instances, SettingsController* settings,
                   QString profile, QObject* parent = nullptr);
  MinecraftCatalogueModel* catalogue();
  AsyncGameProcessService* game();
  bool busy() const;
  QString status() const;
  QString error() const;
  QString taskId() const;
  QString currentId() const;
  QString currentName() const;
  QString currentVersion() const;
  bool canLaunch() const;
  qint64 received() const;
  QString actualSource() const;
  void Initialize();
  void BeginShutdown();
  Q_INVOKABLE QString refresh();
  Q_INVOKABLE QString install(const QString& version, const QString& name,
                              const QString& player = "Player",
                              const QString& source = "automatic",
                              const QString& java = {});
  Q_INVOKABLE bool cancel();
  Q_INVOKABLE bool pause();
  Q_INVOKABLE QString retry();
  Q_INVOKABLE bool choose(const QString& id);
  Q_INVOKABLE QString launch();
  Q_INVOKABLE QString rename(const QString& id, const QString& name);
  Q_INVOKABLE QString recover();
  // Immutable fixture transport; can be set only before any job is submitted.
  void SetFixtureIo(MinecraftIo io);
 signals:
  void changed();

 private:
  enum class Operation { kCatalogue, kInstall, kRecovery, kPrepare, kRename };
  struct Result {
    MinecraftCatalogue catalogue;
    QList<MinecraftInstalled> installed;
    MinecraftPrepared prepared;
  };
  QString Submit(Operation operation, QString title, TaskCoordinator::Job job,
                 std::shared_ptr<Result> result, bool finalize = false);
  QString RecoverAt(const QString& root);
  void Register();
  void RegisterNext();
  void AcceptRegistered(const MinecraftInstalled& installed);
  TaskCoordinator* coordinator_;
  AsyncRepository* repository_;
  InstanceModel* instances_;
  SettingsController* settings_;
  QString profile_, task_id_, registration_, current_, status_ = "idle";
  QList<MinecraftInstalled> registration_queue_;
  MinecraftCatalogueModel catalogue_;
  AsyncGameProcessService game_;
  QByteArray catalogue_bytes_;
  std::shared_ptr<Result> pending_;
  MinecraftInstallRequest retry_request_;
  MinecraftIo io_;
  QTimer source_timer_;
  QString actual_source_;
  Operation operation_ = Operation::kCatalogue;
  std::optional<Operation> failed_operation_;
  QString recovery_root_;
  domain::Error error_;
  qint64 received_ = 0;
  bool initialized_ = false, closing_ = false, paused_ = false;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_MINECRAFT_MINECRAFT_SERVICE_H_
