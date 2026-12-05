// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_APP_TRANSLATION_MANAGER_H_
#define NARCISSUS_APP_TRANSLATION_MANAGER_H_

#include <QObject>
#include <QTranslator>

class QQmlApplicationEngine;
namespace narcissus::qt {
class SettingsController;
}
namespace narcissus::app {

class TranslationManager : public QObject {
  Q_OBJECT

 public:
  TranslationManager(QQmlApplicationEngine* engine,
                     qt::SettingsController* settings,
                     QObject* parent = nullptr);

 private:
  void Apply();
  QQmlApplicationEngine* engine_;
  qt::SettingsController* settings_;
  QTranslator translator_;
  QString language_;
};

}  // namespace narcissus::app

#endif  // NARCISSUS_APP_TRANSLATION_MANAGER_H_
