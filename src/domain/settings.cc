// SPDX-License-Identifier: GPL-3.0-only
#include "domain/settings.h"

namespace narcissus::domain {

std::string_view ThemeKey(Theme theme) {
  switch (theme) {
    case Theme::kSystem:
      return "system";
    case Theme::kLight:
      return "light";
    case Theme::kDark:
      return "dark";
  }
  return "system";
}

std::optional<Theme> ParseTheme(std::string_view key) {
  if (key == "system") return Theme::kSystem;
  if (key == "light") return Theme::kLight;
  if (key == "dark") return Theme::kDark;
  return std::nullopt;
}

std::string_view LanguageKey(Language language) {
  switch (language) {
    case Language::kSystem:
      return "system";
    case Language::kEnglish:
      return "en";
    case Language::kChinese:
      return "zh_CN";
  }
  return "system";
}

std::optional<Language> ParseLanguage(std::string_view key) {
  if (key == "system") return Language::kSystem;
  if (key == "en") return Language::kEnglish;
  if (key == "zh_CN") return Language::kChinese;
  return std::nullopt;
}

}  // namespace narcissus::domain
