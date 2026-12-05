// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_SETTINGS_SETTINGS_STORE_H_
#define NARCISSUS_QT_SETTINGS_SETTINGS_STORE_H_

#include <QString>
#include <functional>

#include "domain/settings.h"

namespace narcissus::qt {

enum class SettingsError { kNone, kRead, kInvalid, kWrite, kLocked };

struct SettingsLoadResult {
  domain::Settings settings;
  SettingsError error = SettingsError::kNone;
};

struct SettingsUpdateResult {
  domain::Settings settings;
  SettingsError error = SettingsError::kNone;
  bool applied = false;
};

class SettingsStore {
 public:
  explicit SettingsStore(QString file_path);
  SettingsLoadResult Load(const domain::Settings& defaults) const;
  SettingsUpdateResult Update(
      const domain::Settings& defaults,
      const std::function<bool(domain::Settings&)>& update) const;
  SettingsUpdateResult Reset(const domain::Settings& defaults) const;

 private:
  SettingsUpdateResult Transact(
      const domain::Settings& defaults,
      const std::function<bool(domain::Settings&)>& update, bool reset) const;
  bool Save(const domain::Settings& settings) const;

  QString file_path_;
};

}  // namespace narcissus::qt

#endif  // NARCISSUS_QT_SETTINGS_SETTINGS_STORE_H_
