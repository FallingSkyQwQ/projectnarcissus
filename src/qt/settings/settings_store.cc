// SPDX-License-Identifier: GPL-3.0-only
#include "qt/settings/settings_store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLockFile>
#include <QSaveFile>
#include <utility>

#include "qt/storage/profile_paths.h"

namespace narcissus::qt {
namespace {
constexpr int kSchemaVersion = 1;
constexpr qint64 kMaxSettingsBytes = 64 * 1024;

QString ToQString(std::string_view value) {
  return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}
}  // namespace

SettingsStore::SettingsStore(QString file_path)
    : file_path_(QFileInfo(file_path).absoluteFilePath()) {}

SettingsLoadResult SettingsStore::Load(const domain::Settings& defaults) const {
  SettingsLoadResult result{defaults};
  if (!IsSafeStoragePath(file_path_)) {
    result.error = SettingsError::kRead;
    return result;
  }
  QFile file(file_path_);
  if (!QFileInfo::exists(file_path_)) return result;
  if (!file.open(QIODevice::ReadOnly)) {
    result.error = SettingsError::kRead;
    return result;
  }
  if (file.size() > kMaxSettingsBytes) {
    result.error = SettingsError::kInvalid;
    return result;
  }
  QJsonParseError parse_error;
  const auto document = QJsonDocument::fromJson(file.readAll(), &parse_error);
  const auto object = document.object();
  const auto theme =
      domain::ParseTheme(object.value("theme").toString().toStdString());
  const auto language =
      domain::ParseLanguage(object.value("language").toString().toStdString());
  const QString directory = object.value("gameDirectory").toString();
  if (parse_error.error != QJsonParseError::NoError || !document.isObject() ||
      object.value("schemaVersion").toInt(-1) != kSchemaVersion || !theme ||
      !language || !object.value("gameDirectory").isString() ||
      directory.isEmpty() || !QDir::isAbsolutePath(directory) ||
      directory.contains(QChar::Null) ||
      !object.value("soundEnabled").isBool() ||
      !object.value("soundChoiceMade").isBool() ||
      !object.value("firstRunCompleted").isBool() ||
      ((object.value("firstRunCompleted").toBool() ||
        object.value("soundEnabled").toBool()) &&
       !object.value("soundChoiceMade").toBool())) {
    result.error = SettingsError::kInvalid;
    return result;
  }
  result.settings = {*theme,
                     *language,
                     directory.toStdString(),
                     object.value("soundEnabled").toBool(),
                     object.value("soundChoiceMade").toBool(),
                     object.value("firstRunCompleted").toBool()};
  return result;
}

SettingsUpdateResult SettingsStore::Update(
    const domain::Settings& defaults,
    const std::function<bool(domain::Settings&)>& update) const {
  return Transact(defaults, update, false);
}

SettingsUpdateResult SettingsStore::Reset(
    const domain::Settings& defaults) const {
  return Transact(defaults, [](domain::Settings&) { return true; }, true);
}

SettingsUpdateResult SettingsStore::Transact(
    const domain::Settings& defaults,
    const std::function<bool(domain::Settings&)>& update, bool reset) const {
  SettingsUpdateResult result{defaults};
  if (!IsSafeStoragePath(file_path_) ||
      !IsSafeStoragePath(file_path_ + ".lock")) {
    result.error = SettingsError::kWrite;
    return result;
  }
  if (!QDir().mkpath(QFileInfo(file_path_).absolutePath())) {
    result.error = SettingsError::kWrite;
    return result;
  }
  QLockFile lock(file_path_ + ".lock");
  // Never expire an active writer by elapsed time; dead-process recovery
  // remains.
  lock.setStaleLockTime(0);
  if (!lock.tryLock(0)) {
    result.error = lock.error() == QLockFile::LockFailedError
                       ? SettingsError::kLocked
                       : SettingsError::kWrite;
    return result;
  }
  // Cached snapshots never authorize a write. Validate the current profile
  // under the same cooperative writer lock used for atomic save and reset.
  const auto loaded = reset ? SettingsLoadResult{defaults} : Load(defaults);
  result.settings = loaded.settings;
  result.error = loaded.error;
  if (result.error != SettingsError::kNone) return result;
  auto next = loaded.settings;
  if (!update(next)) return result;
  if ((reset || next != loaded.settings) && !Save(next)) {
    result.error = SettingsError::kWrite;
    return result;
  }
  result.settings = std::move(next);
  result.applied = true;
  return result;
}

bool SettingsStore::Save(const domain::Settings& settings) const {
  if (!IsSafeStoragePath(file_path_)) return false;
  const QString directory = ToQString(settings.game_directory);
  if (directory.isEmpty() || !QDir::isAbsolutePath(directory) ||
      directory.contains(QChar::Null) ||
      ((settings.first_run_completed || settings.sound_enabled) &&
       !settings.sound_choice_made)) {
    return false;
  }
  const QJsonObject object{
      {"schemaVersion", kSchemaVersion},
      {"theme", ToQString(domain::ThemeKey(settings.theme))},
      {"language", ToQString(domain::LanguageKey(settings.language))},
      {"gameDirectory", directory},
      {"soundEnabled", settings.sound_enabled},
      {"soundChoiceMade", settings.sound_choice_made},
      {"firstRunCompleted", settings.first_run_completed}};
  const QByteArray bytes =
      QJsonDocument(object).toJson(QJsonDocument::Indented);
  if (bytes.size() > kMaxSettingsBytes) return false;
  if (!QDir().mkpath(QFileInfo(file_path_).absolutePath())) return false;
  QSaveFile file(file_path_);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) {
    return false;
  }
  return file.commit();
}

}  // namespace narcissus::qt
