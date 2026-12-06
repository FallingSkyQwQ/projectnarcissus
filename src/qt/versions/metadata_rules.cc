// SPDX-License-Identifier: GPL-3.0-only
#include "qt/versions/metadata_rules.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QVector>
#include <algorithm>

#include "qt/versions/metadata_validation.h"

namespace narcissus::qt {
namespace {
using versions_internal::Error;
using versions_internal::Text;
bool Keys(const QJsonObject& object, const QStringList& allowed) {
  for (auto it = object.begin(); it != object.end(); ++it)
    if (!allowed.contains(it.key())) return false;
  return true;
}
struct RegexAtom {
  QRegularExpression character;
  int minimum = 1, maximum = 1;
};
struct BoundedRegex {
  QList<RegexAtom> atoms;
  bool start = false, end = false;
};
// Linear-time regular subset used by official OS rules: anchors, literals,
// dot, character classes, character escapes and quantifiers. Unsupported
// grouping/lookaround/backreferences fail closed rather than running an
// attacker-controlled backtracking expression in a supposedly pure core.
VersionResult<BoundedRegex> CompilePattern(const QString& pattern) {
  BoundedRegex output;
  if (!Text(pattern, 256)) return {{}, Error("versions.rule.regex")};
  qsizetype i = 0;
  if (pattern.startsWith('^')) {
    output.start = true;
    ++i;
  }
  while (i < pattern.size()) {
    if (pattern[i] == '$' && i + 1 == pattern.size()) {
      output.end = true;
      ++i;
      break;
    }
    const qsizetype begin = i;
    if (pattern[i] == '\\') {
      if (++i == pattern.size()) return {{}, Error("versions.rule.regex")};
      const QChar escaped = pattern[i++];
      if (escaped.isLetterOrNumber() && !QString("dDsSwW").contains(escaped))
        return {{}, Error("versions.rule.regex")};
    } else if (pattern[i] == '[') {
      ++i;
      bool closed = false;
      while (i < pattern.size()) {
        if (pattern[i] == '\\') {
          if (++i == pattern.size()) return {{}, Error("versions.rule.regex")};
          ++i;
        } else if (pattern[i++] == ']') {
          closed = true;
          break;
        }
      }
      if (!closed) return {{}, Error("versions.rule.regex")};
    } else {
      if (QString("^$()|*+?{}]").contains(pattern[i]))
        return {{}, Error("versions.rule.regex")};
      ++i;
    }
    RegexAtom atom{
        QRegularExpression("\\A(?:" + pattern.mid(begin, i - begin) + ")\\z")};
    if (!atom.character.isValid()) return {{}, Error("versions.rule.regex")};
    if (i < pattern.size()) {
      const QChar quantifier = pattern[i];
      if (quantifier == '*' || quantifier == '+' || quantifier == '?') {
        atom.minimum = quantifier == '+' ? 1 : 0;
        atom.maximum = quantifier == '?' ? 1 : 128;
        ++i;
      } else if (quantifier == '{') {
        const qsizetype closing = pattern.indexOf('}', i);
        if (closing < 0) return {{}, Error("versions.rule.regex")};
        const auto range = pattern.mid(i + 1, closing - i - 1).split(',');
        bool ok = false;
        atom.minimum = range[0].toInt(&ok);
        if (!ok || atom.minimum < 0 || atom.minimum > 128 || range.size() > 2)
          return {{}, Error("versions.rule.regex")};
        atom.maximum = atom.minimum;
        if (range.size() == 2) {
          atom.maximum = range[1].isEmpty() ? 128 : range[1].toInt(&ok);
          if (!ok || atom.maximum < atom.minimum || atom.maximum > 128)
            return {{}, Error("versions.rule.regex")};
        }
        i = closing + 1;
      }
    }
    output.atoms.append(atom);
  }
  return {output, {}};
}
bool MatchPattern(const BoundedRegex& pattern, const QString& input) {
  const int n = int(input.size());  // Environment strings are limited to 128.
  QVector<int> previous(n + 1, pattern.start ? 0 : 1);
  previous[0] = 1;
  for (const auto& atom : pattern.atoms) {
    QVector<int> prefix(n + 2, 0), next(n + 1, 0);
    for (int i = 0; i <= n; ++i) prefix[i + 1] = prefix[i] + previous[i];
    int run = 0;
    for (int i = 0; i <= n; ++i) {
      if (i > 0)
        run =
            atom.character.match(input.mid(i - 1, 1)).hasMatch() ? run + 1 : 0;
      const int low = i - std::min(atom.maximum, run);
      const int high = i - atom.minimum;
      if (high >= low && high >= 0) next[i] = prefix[high + 1] > prefix[low];
    }
    previous = std::move(next);
  }
  if (pattern.end) return previous[n] != 0;
  return std::any_of(previous.begin(), previous.end(),
                     [](int v) { return v != 0; });
}
VersionResult<QList<int>> VersionParts(const QString& version) {
  static const QRegularExpression valid(
      R"(\A[0-9]{1,9}(?:\.[0-9]{1,9}){0,7}\z)");
  if (!versions_internal::SingleLineText(version, 128) ||
      !valid.match(version).hasMatch())
    return {{}, Error("versions.rule.version")};
  QList<int> parts;
  for (const auto& piece : version.split('.')) parts.append(piece.toInt());
  return {parts, {}};
}
int CompareVersions(QList<int> a, QList<int> b) {
  const qsizetype count = std::max(a.size(), b.size());
  a.resize(count);
  b.resize(count);
  for (qsizetype i = 0; i < count; ++i) {
    if (a[i] < b[i]) return -1;
    if (a[i] > b[i]) return 1;
  }
  return 0;
}
VersionResult<MetadataRule> ParseRule(const QJsonValue& value) {
  if (!value.isObject()) return {{}, Error("versions.rule")};
  const auto object = value.toObject();
  if (!Keys(object, {"action", "os", "features"}) ||
      !object.value("action").isString())
    return {{}, Error("versions.rule")};
  const auto action = object.value("action").toString();
  if (action != "allow" && action != "disallow")
    return {{}, Error("versions.rule")};
  MetadataRule rule;
  rule.allow = action == "allow";
  if (object.contains("os")) {
    if (!object.value("os").isObject()) return {{}, Error("versions.rule")};
    const auto os = object.value("os").toObject();
    if (!Keys(os, {"name", "arch", "version", "versionRange"}))
      return {{}, Error("versions.rule")};
    for (const auto& key : {"name", "arch", "version"}) {
      if (os.contains(key) &&
          (!os.value(key).isString() || !Text(os.value(key).toString(), 256)))
        return {{}, Error("versions.rule")};
    }
    rule.os_name = os.value("name").toString();
    if (!rule.os_name.isEmpty() &&
        !QStringList{"windows", "linux", "osx"}.contains(rule.os_name))
      return {{}, Error("versions.rule")};
    rule.os_arch = os.value("arch").toString();
    rule.os_version = os.value("version").toString();
    for (const auto& pattern : {rule.os_arch, rule.os_version})
      if (!pattern.isEmpty()) {
        auto compiled = CompilePattern(pattern);
        if (!compiled) return {{}, compiled.error};
      }
    if (os.contains("versionRange")) {
      if (!os.value("versionRange").isObject())
        return {{}, Error("versions.rule.version")};
      const auto range = os.value("versionRange").toObject();
      if (range.isEmpty() || !Keys(range, {"min", "max"}))
        return {{}, Error("versions.rule.version")};
      for (const auto& key : {"min", "max"}) {
        if (range.contains(key) && (!range.value(key).isString() ||
                                    !VersionParts(range.value(key).toString())))
          return {{}, Error("versions.rule.version")};
      }
      rule.minimum_os_version = range.value("min").toString();
      rule.maximum_os_version = range.value("max").toString();
      if (!rule.minimum_os_version.isEmpty() &&
          !rule.maximum_os_version.isEmpty() &&
          CompareVersions(VersionParts(rule.minimum_os_version).value,
                          VersionParts(rule.maximum_os_version).value) >= 0)
        return {{}, Error("versions.rule.version")};
    }
  }
  if (object.contains("features")) {
    if (!object.value("features").isObject())
      return {{}, Error("versions.rule.features")};
    const auto features = object.value("features").toObject();
    if (features.size() > 128) return {{}, Error("versions.bounds")};
    for (auto it = features.begin(); it != features.end(); ++it) {
      if (!versions_internal::Identifier(it.key()) || !it.value().isBool())
        return {{}, Error("versions.rule.features")};
      rule.features.insert(it.key(), it.value().toBool());
    }
  }
  return {rule, {}};
}
}  // namespace
QString MetadataOsName(LaunchOs os) {
  switch (os) {
    case LaunchOs::kWindows:
      return "windows";
    case LaunchOs::kLinux:
      return "linux";
    case LaunchOs::kOsx:
      return "osx";
  }
  return {};
}
QString NativeArchBits(LaunchArchitecture architecture) {
  switch (architecture) {
    case LaunchArchitecture::kX86:
      return "32";
    case LaunchArchitecture::kX64:
    case LaunchArchitecture::kArm64:
      return "64";
  }
  return {};
}
VersionResult<RuleSet> ParseMetadataRules(const QJsonValue& json,
                                          MetadataLimits limits) {
  if (!versions_internal::ValidLimits(limits))
    return {{}, Error("versions.bounds")};
  if (json.isUndefined()) return {RuleSet{}, {}};
  if (!json.isArray()) return {{}, Error("versions.rule")};
  const auto array = json.toArray();
  if (array.size() > limits.max_rules) return {{}, Error("versions.bounds")};
  RuleSet rules;
  rules.present = true;
  for (const auto& entry : array) {
    auto parsed = ParseRule(entry);
    if (!parsed) return {{}, parsed.error};
    rules.entries.append(parsed.value);
  }
  return {rules, {}};
}
VersionResult<bool> RulesAllow(const RuleSet& rules,
                               const RuleEnvironment& environment) {
  if (!versions_internal::ValidRuleEnvironment(environment) ||
      rules.entries.size() > 128 ||
      (!rules.present && !rules.entries.isEmpty()))
    return {false, Error("versions.rule.environment")};
  bool allowed = !rules.present;
  for (const auto& rule : rules.entries) {
    if (rule.features.size() > 128) return {false, Error("versions.rule")};
    // Validate the complete rule independently of the current host. Invalid
    // dormant bounds/regex/features fail closed, but a valid Windows range
    // must never try to parse a Linux kernel release as a Windows version.
    if (!rule.os_name.isEmpty() &&
        !QStringList{"windows", "linux", "osx"}.contains(rule.os_name))
      return {false, Error("versions.rule")};
    std::optional<BoundedRegex> arch, version;
    if (!rule.os_arch.isEmpty()) {
      auto pattern = CompilePattern(rule.os_arch);
      if (!pattern) return {false, pattern.error};
      pattern.value.start = true;
      pattern.value.end = true;
      arch = pattern.value;
    }
    if (!rule.os_version.isEmpty()) {
      auto pattern = CompilePattern(rule.os_version);
      if (!pattern) return {false, pattern.error};
      version = pattern.value;
    }
    std::optional<QList<int>> minimum, maximum;
    if (!rule.minimum_os_version.isEmpty()) {
      auto parsed = VersionParts(rule.minimum_os_version);
      if (!parsed) return {false, parsed.error};
      minimum = parsed.value;
    }
    if (!rule.maximum_os_version.isEmpty()) {
      auto parsed = VersionParts(rule.maximum_os_version);
      if (!parsed) return {false, parsed.error};
      maximum = parsed.value;
    }
    if (minimum && maximum && CompareVersions(*minimum, *maximum) >= 0)
      return {false, Error("versions.rule.version")};
    for (auto it = rule.features.begin(); it != rule.features.end(); ++it)
      if (!versions_internal::Identifier(it.key()))
        return {false, Error("versions.rule.features")};
    if ((!rule.os_name.isEmpty() &&
         rule.os_name != MetadataOsName(environment.os)) ||
        (arch && !MatchPattern(*arch, environment.os_arch)) ||
        (version && !MatchPattern(*version, environment.os_version)))
      continue;
    bool matches = true;
    for (auto it = rule.features.begin(); it != rule.features.end(); ++it)
      matches &= environment.features.value(it.key(), false) == it.value();
    if (!matches) continue;
    if (minimum || maximum) {
      auto current = VersionParts(environment.os_version);
      if (!current) return {false, current.error};
      if (minimum) matches &= CompareVersions(current.value, *minimum) >= 0;
      if (maximum) matches &= CompareVersions(current.value, *maximum) < 0;
    }
    if (matches) allowed = rule.allow;  // Last applicable rule wins.
  }
  return {allowed, {}};
}
VersionResult<QStringList> TokenizeLegacyArguments(const QString& arguments,
                                                   MetadataLimits limits) {
  if (!versions_internal::ValidLimits(limits) || !Text(arguments, 65536))
    return {{}, Error("versions.arguments")};
  QStringList tokens;
  QString token;
  QChar quote;
  bool started = false;
  for (qsizetype i = 0; i < arguments.size(); ++i) {
    const QChar c = arguments[i];
    if (c == '\\') {
      // Preserve path separators. Runs immediately before a quote obey
      // odd/even escaping, so a quoted Windows path can end in a backslash.
      qsizetype end = i;
      while (end < arguments.size() && arguments[end] == '\\') ++end;
      const bool before_quote = end < arguments.size() &&
                                ((quote.isNull() && (arguments[end] == '"' ||
                                                     arguments[end] == '\'')) ||
                                 (!quote.isNull() && arguments[end] == quote));
      if (before_quote) {
        const qsizetype count = end - i;
        token += QString(count / 2, '\\');
        if (count % 2) {
          token += arguments[end];
          i = end;
        } else {
          i = end - 1;  // The next iteration consumes the delimiter quote.
        }
      } else if (quote.isNull() && end == i + 1 && end < arguments.size() &&
                 arguments[end].isSpace()) {
        token += arguments[end];
        i = end;
      } else {
        token += QString(end - i, '\\');
        i = end - 1;
      }
      started = true;
    } else if (c == '"' || c == '\'') {
      if (quote.isNull())
        quote = c;
      else if (quote == c)
        quote = QChar();
      else
        token += c;
      started = true;
    } else if (quote.isNull() && c.isSpace()) {
      if (started) {
        tokens.append(token);
        token.clear();
        started = false;
      }
    } else {
      token += c;
      started = true;
    }
    if (tokens.size() > limits.max_arguments || token.size() > 16384)
      return {{}, Error("versions.bounds")};
  }
  if (!quote.isNull()) return {{}, Error("versions.arguments.quote")};
  if (started) tokens.append(token);
  if (tokens.size() > limits.max_arguments)
    return {{}, Error("versions.bounds")};
  return {tokens, {}};
}
namespace versions_internal {
bool ValidRuleEnvironment(const RuleEnvironment& environment) {
  if (MetadataOsName(environment.os).isEmpty() ||
      NativeArchBits(environment.architecture).isEmpty() ||
      !Text(environment.os_version, 128) || !Text(environment.os_arch, 128) ||
      environment.features.size() > 128)
    return false;
  for (auto it = environment.features.begin(); it != environment.features.end();
       ++it)
    if (!Identifier(it.key())) return false;
  return true;
}
VersionResult<QList<MetadataArgument>> ParseArgumentArray(
    const QJsonValue& json, const MetadataLimits& limits) {
  if (json.isUndefined()) return {QList<MetadataArgument>{}, {}};
  if (!json.isArray() || json.toArray().size() > limits.max_arguments)
    return {{}, Error("versions.arguments")};
  QList<MetadataArgument> output;
  int count = 0;
  for (const auto& value : json.toArray()) {
    MetadataArgument argument;
    QJsonValue values = value;
    if (value.isObject()) {
      const auto object = value.toObject();
      if (!Keys(object, {"rules", "value"}))
        return {{}, Error("versions.arguments")};
      auto rules = ParseMetadataRules(object.value("rules"), limits);
      if (!rules) return {{}, rules.error};
      argument.rules = rules.value;
      values = object.value("value");
    }
    if (values.isString())
      argument.values.append(values.toString());
    else if (values.isArray()) {
      if (values.toArray().isEmpty()) return {{}, Error("versions.arguments")};
      for (const auto& item : values.toArray()) {
        if (!item.isString()) return {{}, Error("versions.arguments")};
        argument.values.append(item.toString());
      }
    } else
      return {{}, Error("versions.arguments")};
    for (const auto& item : argument.values) {
      if (!Text(item, 16384, true) ||
          item.contains(QRegularExpression(R"([\x00-\x1f\x7f])")))
        return {{}, Error("versions.arguments")};
      if (++count > limits.max_arguments) return {{}, Error("versions.bounds")};
    }
    output.append(argument);
  }
  return {output, {}};
}
}  // namespace versions_internal
}  // namespace narcissus::qt
