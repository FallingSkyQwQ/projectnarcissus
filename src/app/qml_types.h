// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_APP_QML_TYPES_H_
#define NARCISSUS_APP_QML_TYPES_H_

#include <QtQml/qqmlregistration.h>

#include "app/typography/brand_typography.h"
#include "app/window/window_controller.h"
#include "qt/application/application_facade.h"

namespace narcissus::app {

struct BrandTypographyForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::app::BrandTypography)
  QML_NAMED_ELEMENT(BrandTypography)
  QML_SINGLETON
};

struct WindowControllerForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::app::WindowController)
  QML_NAMED_ELEMENT(WindowController)
};

struct ApplicationFacadeForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::ApplicationFacade)
  QML_NAMED_ELEMENT(ApplicationFacade)
  QML_UNCREATABLE("Owned by the application")
};
struct SettingsControllerForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::SettingsController)
  QML_NAMED_ELEMENT(SettingsController)
  QML_UNCREATABLE("Owned by the application")
};
struct InstanceModelForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::InstanceModel)
  QML_NAMED_ELEMENT(InstanceModel)
  QML_UNCREATABLE("Owned by the application")
};
struct JavaServiceForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::JavaService)
  QML_NAMED_ELEMENT(JavaService)
  QML_UNCREATABLE("Owned by the application")
};
struct JavaModelForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::JavaModel)
  QML_NAMED_ELEMENT(JavaModel)
  QML_UNCREATABLE("Owned by the application")
};
struct MinecraftServiceForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::MinecraftService)
  QML_NAMED_ELEMENT(MinecraftService)
  QML_UNCREATABLE("Owned by the application")
};
struct MinecraftCatalogueModelForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::MinecraftCatalogueModel)
  QML_NAMED_ELEMENT(MinecraftCatalogueModel)
  QML_UNCREATABLE("Owned by the application")
};
struct AsyncGameProcessServiceForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::AsyncGameProcessService)
  QML_NAMED_ELEMENT(AsyncGameProcessService)
  QML_UNCREATABLE("Owned by the application")
};
struct TaskModelForeign {
  Q_GADGET
  QML_FOREIGN(narcissus::qt::TaskModel)
  QML_NAMED_ELEMENT(TaskModel)
  QML_UNCREATABLE("Owned by the application")
};

}  // namespace narcissus::app

#endif  // NARCISSUS_APP_QML_TYPES_H_
