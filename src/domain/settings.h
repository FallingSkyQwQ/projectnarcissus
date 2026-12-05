// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_DOMAIN_SETTINGS_H_
#define NARCISSUS_DOMAIN_SETTINGS_H_

#include <optional>
#include <string>
#include <string_view>

namespace narcissus::domain {

enum class Theme { kSystem, kLight, kDark };
enum class Language { kSystem, kEnglish, kChinese };

struct Settings {
  Theme theme = Theme::kSystem;
  Language language = Language::kSystem;
  std::string game_directory;
  bool sound_enabled = false;
  bool sound_choice_made = false;
  bool first_run_completed = false;

  bool operator==(const Settings&) const = default;
};

std::string_view ThemeKey(Theme theme);
std::optional<Theme> ParseTheme(std::string_view key);
std::string_view LanguageKey(Language language);
std::optional<Language> ParseLanguage(std::string_view key);

}  // namespace narcissus::domain

#endif  // NARCISSUS_DOMAIN_SETTINGS_H_
