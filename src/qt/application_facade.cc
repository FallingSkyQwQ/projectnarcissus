// SPDX-License-Identifier: GPL-3.0-only
#include "qt/application_facade.h"

#include <utility>

namespace narcissus::qt {

ApplicationFacade::ApplicationFacade(QString settings_path,
                                     QString game_directory, QObject* parent)
    : QObject(parent),
      settings_(std::move(settings_path), std::move(game_directory), this),
      instances_(this),
      tasks_(this) {}

SettingsController* ApplicationFacade::settings() { return &settings_; }
InstanceModel* ApplicationFacade::instances() { return &instances_; }
TaskModel* ApplicationFacade::tasks() { return &tasks_; }

}  // namespace narcissus::qt
