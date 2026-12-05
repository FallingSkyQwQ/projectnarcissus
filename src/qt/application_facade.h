// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_APPLICATION_FACADE_H_
#define NARCISSUS_QT_APPLICATION_FACADE_H_

#include <QObject>

#include "qt/instance_model.h"
#include "qt/settings_controller.h"
#include "qt/task_model.h"

namespace narcissus::qt {

class ApplicationFacade : public QObject {
  Q_OBJECT
  Q_PROPERTY(narcissus::qt::SettingsController* settings READ settings CONSTANT)
  Q_PROPERTY(narcissus::qt::InstanceModel* instances READ instances CONSTANT)
  Q_PROPERTY(narcissus::qt::TaskModel* tasks READ tasks CONSTANT)

 public:
  ApplicationFacade(QString settings_path, QString game_directory,
                    QObject* parent = nullptr);
  SettingsController* settings();
  InstanceModel* instances();
  TaskModel* tasks();

 private:
  SettingsController settings_;
  InstanceModel instances_;
  TaskModel tasks_;
};

}  // namespace narcissus::qt

#endif  // NARCISSUS_QT_APPLICATION_FACADE_H_
