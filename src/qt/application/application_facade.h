// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_APPLICATION_APPLICATION_FACADE_H_
#define NARCISSUS_QT_APPLICATION_APPLICATION_FACADE_H_
#include <QObject>
#include <QVariantMap>

#include "qt/diagnostics/local_logger.h"
#include "qt/instances/instance_model.h"
#include "qt/java/java_runtime.h"
#include "qt/minecraft/minecraft_service.h"
#include "qt/settings/settings_controller.h"
#include "qt/storage/profile_paths.h"
#include "qt/tasks/task_coordinator.h"
#include "qt/tasks/task_model.h"
namespace narcissus::qt {
class ApplicationFacade : public QObject {
  Q_OBJECT
  Q_PROPERTY(narcissus::qt::SettingsController* settings READ settings CONSTANT)
  Q_PROPERTY(narcissus::qt::InstanceModel* instances READ instances CONSTANT)
  Q_PROPERTY(narcissus::qt::TaskModel* tasks READ tasks CONSTANT)
  Q_PROPERTY(narcissus::qt::JavaService* java READ java CONSTANT)
  Q_PROPERTY(narcissus::qt::MinecraftService* minecraft READ minecraft CONSTANT)
  Q_PROPERTY(bool loading READ loading NOTIFY storageStateChanged)
  Q_PROPERTY(bool ready READ ready NOTIFY storageStateChanged)
  Q_PROPERTY(QString error READ error NOTIFY storageStateChanged)
  Q_PROPERTY(QString errorCode READ errorCode NOTIFY storageStateChanged)
  Q_PROPERTY(
      QVariantMap errorContext READ errorContext NOTIFY storageStateChanged)
 public:
  explicit ApplicationFacade(ProfilePaths paths, QObject* parent = nullptr);
  ApplicationFacade(QString settings_path, QString game_directory,
                    QObject* parent = nullptr);
  SettingsController* settings();
  InstanceModel* instances();
  TaskModel* tasks();
  JavaService* java();
  MinecraftService* minecraft();
  AsyncRepository* repository();
  TaskCoordinator* coordinator();
  LocalLogger* logger();
  const ProfilePaths& profilePaths() const;
  bool loading() const;
  bool ready() const;
  QString error() const;
  QString errorCode() const;
  QVariantMap errorContext() const;
  void BeginShutdown();
  Q_INVOKABLE bool retryTaskPersistence(const QString& id);
  Q_INVOKABLE bool cancelTask(const QString& id);
 signals:
  void storageStateChanged();

 private:
  void Initialize();
  void SetError(domain::Error error);
  ProfilePaths paths_;
  SettingsController settings_;
  InstanceModel instances_;
  TaskModel tasks_;
  LocalLogger logger_;
  AsyncRepository repository_;
  TaskCoordinator coordinator_;
  JavaService java_;
  MinecraftService minecraft_;
  domain::Error error_;
  bool initialization_started_ = false;
  bool loading_ = true;
  bool ready_ = false;
  bool closing_ = false;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_APPLICATION_APPLICATION_FACADE_H_
