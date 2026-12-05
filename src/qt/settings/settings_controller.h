// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_SETTINGS_SETTINGS_CONTROLLER_H_
#define NARCISSUS_QT_SETTINGS_SETTINGS_CONTROLLER_H_

#include <QObject>
#include <QString>
#include <QUrl>
#include <functional>

#include "qt/settings/settings_store.h"

namespace narcissus::qt {

class SettingsController : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString theme READ theme NOTIFY changed)
  Q_PROPERTY(QString language READ language NOTIFY changed)
  Q_PROPERTY(QString gameDirectory READ gameDirectory NOTIFY changed)
  Q_PROPERTY(QUrl gameDirectoryUrl READ gameDirectoryUrl NOTIFY changed)
  Q_PROPERTY(bool soundEnabled READ soundEnabled NOTIFY changed)
  Q_PROPERTY(bool soundChoiceMade READ soundChoiceMade NOTIFY changed)
  Q_PROPERTY(bool firstRun READ firstRun NOTIFY changed)
  Q_PROPERTY(QString error READ error NOTIFY errorChanged)
  Q_PROPERTY(bool storageBlocked READ storageBlocked NOTIFY errorChanged)

 public:
  SettingsController(QString file_path, QString default_game_directory,
                     QObject* parent = nullptr);
  QString theme() const;
  QString language() const;
  QString gameDirectory() const;
  QUrl gameDirectoryUrl() const;
  bool soundEnabled() const;
  bool soundChoiceMade() const;
  bool firstRun() const;
  QString error() const;
  bool storageBlocked() const;
  void Retranslate();

  Q_INVOKABLE bool setTheme(const QString& key);
  Q_INVOKABLE bool setLanguage(const QString& key);
  Q_INVOKABLE bool setGameDirectory(const QUrl& directory);
  Q_INVOKABLE bool setSoundEnabled(bool enabled);
  Q_INVOKABLE bool completeFirstRun();
  Q_INVOKABLE bool resetPreferences();

 signals:
  void changed();
  void errorChanged();

 private:
  bool Apply(const std::function<bool(domain::Settings&)>& update);
  void SetError(SettingsError error, bool storage_blocked);

  SettingsStore store_;
  domain::Settings defaults_;
  domain::Settings settings_;
  SettingsError error_ = SettingsError::kNone;
  bool storage_blocked_ = false;
};

}  // namespace narcissus::qt

#endif  // NARCISSUS_QT_SETTINGS_SETTINGS_CONTROLLER_H_
