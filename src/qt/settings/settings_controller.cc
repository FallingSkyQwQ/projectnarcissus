// SPDX-License-Identifier: GPL-3.0-only
#include "qt/settings/settings_controller.h"

#include <QDir>
#include <utility>

namespace narcissus::qt {

SettingsController::SettingsController(QString file_path,
                                       QString default_game_directory,
                                       QObject* parent)
    : QObject(parent), store_(std::move(file_path)) {
  defaults_.game_directory =
      QDir::cleanPath(default_game_directory).toStdString();
  const auto result = store_.Load(defaults_);
  settings_ = result.settings;
  error_ = result.error;
  storage_blocked_ = error_ != SettingsError::kNone;
}

QString SettingsController::theme() const {
  const auto key = domain::ThemeKey(settings_.theme);
  return QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size()));
}

QString SettingsController::language() const {
  const auto key = domain::LanguageKey(settings_.language);
  return QString::fromUtf8(key.data(), static_cast<qsizetype>(key.size()));
}

QString SettingsController::gameDirectory() const {
  return QString::fromStdString(settings_.game_directory);
}

QUrl SettingsController::gameDirectoryUrl() const {
  return QUrl::fromLocalFile(gameDirectory());
}

bool SettingsController::soundEnabled() const {
  return settings_.sound_enabled;
}
bool SettingsController::soundChoiceMade() const {
  return settings_.sound_choice_made;
}
bool SettingsController::firstRun() const {
  return !settings_.first_run_completed;
}
bool SettingsController::storageBlocked() const { return storage_blocked_; }

void SettingsController::Retranslate() { emit errorChanged(); }

QString SettingsController::error() const {
  switch (error_) {
    case SettingsError::kNone:
      return {};
    case SettingsError::kRead:
      return tr("Could not read settings.");
    case SettingsError::kInvalid:
      return tr("Settings are invalid or unsupported.");
    case SettingsError::kWrite:
      return tr("Could not save settings.");
    case SettingsError::kLocked:
      return tr("Settings are busy. Try again.");
  }
  return {};
}

bool SettingsController::setTheme(const QString& key) {
  const auto value = domain::ParseTheme(key.toStdString());
  if (!value) return false;
  return Apply([theme = *value](domain::Settings& next) {
    next.theme = theme;
    return true;
  });
}

bool SettingsController::setLanguage(const QString& key) {
  const auto value = domain::ParseLanguage(key.toStdString());
  if (!value) return false;
  return Apply([language = *value](domain::Settings& next) {
    next.language = language;
    return true;
  });
}

bool SettingsController::setGameDirectory(const QUrl& directory) {
  if (!directory.isLocalFile()) return false;
  const auto path = directory.toLocalFile();
  if (path.isEmpty() || !QDir::isAbsolutePath(path) ||
      path.contains(QChar::Null)) {
    return false;
  }
  return Apply(
      [path = QDir::cleanPath(path).toStdString()](domain::Settings& next) {
        next.game_directory = path;
        return true;
      });
}

bool SettingsController::setSoundEnabled(bool enabled) {
  return Apply([enabled](domain::Settings& next) {
    next.sound_enabled = enabled;
    next.sound_choice_made = true;
    return true;
  });
}

bool SettingsController::completeFirstRun() {
  return Apply([](domain::Settings& next) {
    if (!next.sound_choice_made) return false;
    next.first_run_completed = true;
    return true;
  });
}

bool SettingsController::resetPreferences() {
  const auto result = store_.Reset(defaults_);
  if (result.error != SettingsError::kNone) {
    SetError(result.error, storage_blocked_);
    return false;
  }
  settings_ = result.settings;
  SetError(SettingsError::kNone, false);
  emit changed();
  return true;
}

bool SettingsController::Apply(
    const std::function<bool(domain::Settings&)>& update) {
  const auto result = store_.Update(defaults_, update);
  if (result.error != SettingsError::kNone) {
    const bool blocked =
        result.error == SettingsError::kRead ||
        result.error == SettingsError::kInvalid ||
        (result.error == SettingsError::kLocked && storage_blocked_);
    SetError(result.error, blocked);
    return false;
  }
  const bool preferences_changed = settings_ != result.settings;
  settings_ = result.settings;
  SetError(SettingsError::kNone, false);
  if (preferences_changed) emit changed();
  return result.applied;
}

void SettingsController::SetError(SettingsError error, bool storage_blocked) {
  if (error_ == error && storage_blocked_ == storage_blocked) return;
  error_ = error;
  storage_blocked_ = storage_blocked;
  emit errorChanged();
}

}  // namespace narcissus::qt
