// SPDX-License-Identifier: GPL-3.0-only
#include "app/translation_manager.h"

#include <QCoreApplication>
#include <QDebug>
#include <QLocale>
#include <QQmlApplicationEngine>

#include "qt/settings/settings_controller.h"

namespace narcissus::app {

TranslationManager::TranslationManager(QQmlApplicationEngine* engine,
                                       qt::SettingsController* settings,
                                       QObject* parent)
    : QObject(parent), engine_(engine), settings_(settings) {
  connect(settings_, &qt::SettingsController::changed, this,
          &TranslationManager::Apply);
  Apply();
}

void TranslationManager::Apply() {
  QString language = settings_->language();
  if (language == "system") {
    language =
        QLocale::system().language() == QLocale::Chinese ? "zh_CN" : "en";
  }
  if (language == language_) return;
  QCoreApplication::removeTranslator(&translator_);
  if (translator_.load(":/i18n/narcissus_" + language + ".qm")) {
    QCoreApplication::installTranslator(&translator_);
  } else {
    qWarning() << "Could not load translation catalog:" << language;
  }
  language_ = language;
  engine_->setUiLanguage(language);
  engine_->retranslate();
  settings_->Retranslate();
}

}  // namespace narcissus::app
