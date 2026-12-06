// SPDX-License-Identifier: GPL-3.0-only
#include "qt/versions/launch_arguments.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>

#include "qt/versions/metadata_rules.h"
#include "qt/versions/metadata_validation.h"

namespace narcissus::qt {
namespace {
using namespace versions_internal;
bool ArgumentText(const QString& text, int maximum = 16384,
                  bool empty = false) {
  return Text(text, maximum, empty) &&
         !text.contains(QRegularExpression(R"([\x00-\x1f\x7f])"));
}
bool PlayerName(const QString& name) {
  static const QRegularExpression valid(R"(\A[A-Za-z0-9_]{1,16}\z)");
  return ArgumentText(name, 16) && valid.match(name).hasMatch();
}
VersionResult<QString> IdentityUuid(const LaunchIdentity& identity) {
  if (!PlayerName(identity.player_name) ||
      !ArgumentText(identity.access_token, 8192) ||
      !ArgumentText(identity.client_id, 256, true) ||
      !ArgumentText(identity.xuid, 256, true) ||
      !ArgumentText(identity.user_properties, 16384))
    return {{}, Error("versions.identity")};
  QString uuid = identity.uuid;
  static const QRegularExpression valid(
      R"(\A(?:[0-9a-fA-F]{32}|[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})\z)");
  if (!ArgumentText(uuid, 36) || !valid.match(uuid).hasMatch())
    return {{}, Error("versions.identity")};
  uuid.remove('-');
  uuid = uuid.toLower();
  if (uuid == QString(32, '0')) return {{}, Error("versions.identity")};
  QJsonParseError error;
  if (!QJsonDocument::fromJson(identity.user_properties.toUtf8(), &error)
           .isObject() ||
      error.error != QJsonParseError::NoError)
    return {{}, Error("versions.identity")};
  if (identity.kind == LaunchIdentityKind::kOffline) {
    QString expected =
        MinecraftOfflineIdentity(identity.player_name).value.uuid;
    expected.remove('-');
    if (uuid != expected || identity.access_token != "0")
      return {{}, Error("versions.identity.offline")};
  } else if (identity.kind == LaunchIdentityKind::kMicrosoft) {
    // Only externally authenticated callers may select this kind. This core
    // never obtains, guesses, refreshes or fabricates an account token.
    if (identity.access_token == "0")
      return {{}, Error("versions.identity.microsoft")};
  } else
    return {{}, Error("versions.identity")};
  return {uuid, {}};
}
bool AbsoluteLaunchPath(const QString& path, LaunchOs os) {
  if (!ArgumentText(path, 4096)) return false;
  if (os != LaunchOs::kWindows) return path.startsWith('/');
  if (path.startsWith("\\\\?\\") || path.startsWith("\\\\.\\")) return false;
  return QRegularExpression(R"(^[A-Za-z]:[\\/])").match(path).hasMatch() ||
         QRegularExpression(R"(^\\\\[^\\/]+[\\/][^\\/]+)")
             .match(path)
             .hasMatch();
}
VersionResult<QStringList> SelectArguments(
    const QList<MetadataArgument>& arguments,
    const RuleEnvironment& environment, const MetadataLimits& limits) {
  QStringList output;
  qsizetype count = 0;
  for (const auto& argument : arguments) {
    count += argument.values.size();
    if (count > limits.max_arguments ||
        argument.rules.entries.size() > limits.max_rules)
      return {{}, Error("versions.bounds")};
    auto allowed = RulesAllow(argument.rules, environment);
    if (!allowed) return {{}, allowed.error};
    if (allowed.value) output.append(argument.values);
    if (output.size() > limits.max_arguments)
      return {{}, Error("versions.bounds")};
  }
  return {output, {}};
}
VersionResult<QString> Substitute(const QString& input,
                                  const QMap<QString, QString>& placeholders) {
  if (!ArgumentText(input, 65536, true))
    return {{}, Error("versions.arguments")};
  QString output;
  qsizetype position = 0;
  while (position < input.size()) {
    const qsizetype start = input.indexOf("${", position);
    if (start < 0) {
      output += input.mid(position);
      break;
    }
    output += input.mid(position, start - position);
    const qsizetype end = input.indexOf('}', start + 2);
    if (end < 0) return {{}, Error("versions.arguments.placeholder")};
    const auto value =
        placeholders.constFind(input.mid(start + 2, end - start - 2));
    if (value == placeholders.cend())
      return {{}, Error("versions.arguments.placeholder")};
    output += value.value();  // One pass: never reinterpret substituted values.
    if (output.size() > 1024 * 1024) return {{}, Error("versions.bounds")};
    position = end + 1;
  }
  if (!ArgumentText(output, 1024 * 1024, true))
    return {{}, Error("versions.arguments")};
  return {output, {}};
}
VersionResult<QStringList> Expand(const QStringList& input,
                                  const QMap<QString, QString>& placeholders,
                                  const MetadataLimits& limits) {
  if (input.size() > limits.max_arguments)
    return {{}, Error("versions.bounds")};
  QStringList output;
  qsizetype total = 0;
  for (const auto& item : input) {
    auto value = Substitute(item, placeholders);
    if (!value) return {{}, value.error};
    total += value.value.size();
    if (total > 1024 * 1024) return {{}, Error("versions.bounds")};
    output.append(value.value);
  }
  return {output, {}};
}
// Java's pre-main arguments are options, not an arbitrary token stream.
// Never forward a bare token or a selector/option-file to the Java launcher.
VersionResult<QStringList> NormalizeJvm(const QStringList& user,
                                        const QStringList& metadata,
                                        const QString& trusted_classpath,
                                        const QString& trusted_logging_path,
                                        const MetadataLimits& limits) {
  QStringList output;
  QMap<QString, QString> properties;
  if (user.size() + metadata.size() + 2 > limits.max_arguments)
    return {{}, Error("versions.bounds")};
  const QStringList classpath_options{"-cp", "-classpath", "--class-path"};
  const QStringList value_options{"--add-exports",   "--add-opens",
                                  "--add-reads",     "--enable-native-access",
                                  "--limit-modules", "--add-modules"};
  const QStringList forbidden_properties{
      "java.class.path",         "java.system.class.loader",
      "sun.boot.class.path",     "jdk.module.path",
      "jdk.module.main",         "jdk.module.main.class",
      "jdk.launcher.sourcefile", "jdk.launcher.addmods",
      "sun.java.command"};
  static const QRegularExpression property_key(R"(\A[A-Za-z0-9_.-]+\z)");
  static const QRegularExpression memory(
      R"(\A-X(?:ms|mx|ss)[0-9]+[kKmMgGtT]?\z)");
  static const QRegularExpression vm_option(
      R"(\A(?:[+-][A-Za-z][A-Za-z0-9_]*|[A-Za-z][A-Za-z0-9_]*=.+)\z)");
  static const QRegularExpression module_value(R"(\A[A-Za-z0-9_./,=+-]+\z)");
  for (int group = 0; group < 2; ++group) {
    const bool is_user = group == 0;
    const auto& arguments = is_user ? user : metadata;
    for (qsizetype i = 0; i < arguments.size(); ++i) {
      const auto& argument = arguments[i];
      if (!ArgumentText(argument, 1024 * 1024) || argument.startsWith('@'))
        return {{}, Error("versions.arguments.jvm_selector")};
      const qsizetype equals = argument.indexOf('=');
      const QString option = equals < 0 ? argument : argument.left(equals);
      if (classpath_options.contains(option)) {
        if (is_user) return {{}, Error("versions.arguments.jvm_selector")};
        QString value;
        if (equals >= 0)
          value = argument.mid(equals + 1);
        else if (i + 1 < arguments.size())
          value = arguments[++i];
        else
          return {{}, Error("versions.arguments.classpath")};
        // Every inherited/default occurrence must be trusted, even one that
        // a later option would override. Identical occurrences coalesce below.
        if (value != trusted_classpath)
          return {{}, Error("versions.arguments.classpath")};
        continue;
      }
      if (argument.startsWith("-D")) {
        if (is_user || equals < 3)
          return {{}, Error("versions.arguments.jvm_property")};
        const QString key = argument.mid(2, equals - 2);
        const QString value = argument.mid(equals + 1);
        if (!property_key.match(key).hasMatch() ||
            forbidden_properties.contains(key.toLower()) ||
            (key == "log4j.configurationFile" &&
             (trusted_logging_path.isEmpty() ||
              value != trusted_logging_path)) ||
            (properties.contains(key) && properties.value(key) != value))
          return {{}, Error("versions.arguments.jvm_property")};
        if (!properties.contains(key)) {
          properties.insert(key, value);
          output.append(argument);
        }
        continue;
      }
      if (value_options.contains(option)) {
        QString value;
        if (equals >= 0)
          value = argument.mid(equals + 1);
        else if (i + 1 < arguments.size())
          value = arguments[++i];
        else
          return {{}, Error("versions.arguments.jvm_selector")};
        if (!module_value.match(value).hasMatch() || value.startsWith('-'))
          return {{}, Error("versions.arguments.jvm_selector")};
        output.append(option + '=' + value);
        continue;
      }
      if (argument.startsWith("-XX:")) {
        const QString value = argument.mid(4);
        const QString key = value.section('=', 0, 0);
        // These delegate option parsing or commands outside this vector.
        if (!vm_option.match(value).hasMatch() ||
            QStringList{"Flags", "VMOptionsFile", "OnError",
                        "OnOutOfMemoryError"}
                .contains(key))
          return {{}, Error("versions.arguments.jvm_selector")};
      } else if (!memory.match(argument).hasMatch() &&
                 !QStringList{"-server", "-client", "-XstartOnFirstThread",
                              "-Xint", "-Xmixed", "-Xcomp", "-Xbatch",
                              "-Xincgc", "-Xnoclassgc", "-ea", "-da", "-esa",
                              "-dsa", "-verbose", "-verbose:gc",
                              "-verbose:class", "-verbose:jni"}
                      .contains(argument) &&
                 !argument.startsWith("-Xlog:")) {
        // This includes -jar, -m/--module, --source, -p/--module-path,
        // --patch-module, -Xbootclasspath, '--', early-exit flags, @argfiles,
        // and bare main-class tokens. No alternate entrypoint may survive.
        return {{}, Error("versions.arguments.jvm_selector")};
      }
      output.append(argument);
    }
  }
  output.append(
      {"-cp", trusted_classpath});  // Exactly one effective classpath.
  return {output, {}};
}
VersionResult<qsizetype> WindowsCommandLineUnits(const QString& executable,
                                                 const QStringList& arguments) {
  // Match qt_create_commandline in Qt 6.12.1 qprocess_win.cpp, with no native
  // arguments: program (possibly quoted) + its trailing space, one leading
  // space per argument, escaped embedded quotes/backslashes, wrapper quotes,
  // and the final UTF-16 NUL. QString::size counts surrogate pairs as two.
  qsizetype units = executable.size() + (executable.contains(' ') ? 2 : 0) + 2;
  for (const auto& argument : arguments) {
    units += 1 + argument.size();
    if (argument.isEmpty() || argument.contains(' ') || argument.contains('\t'))
      units += 2;
    qsizetype backslashes = 0;
    for (QChar c : argument) {
      if (c == '"') units += 1 + backslashes;
      backslashes = c == '\\' ? backslashes + 1 : 0;
    }
    if (units > 32767) return {0, Error("versions.arguments.windows_length")};
  }
  if (units > 32767) return {0, Error("versions.arguments.windows_length")};
  return {units, {}};
}
}  // namespace
VersionResult<LaunchIdentity> MinecraftOfflineIdentity(const QString& name) {
  if (!PlayerName(name)) return {{}, Error("versions.identity.name")};
  QByteArray bytes = QCryptographicHash::hash("OfflinePlayer:" + name.toUtf8(),
                                              QCryptographicHash::Md5);
  bytes[6] = char((static_cast<unsigned char>(bytes[6]) & 0x0f) | 0x30);
  bytes[8] = char((static_cast<unsigned char>(bytes[8]) & 0x3f) | 0x80);
  LaunchIdentity identity;
  identity.player_name = name;
  identity.uuid = QUuid::fromRfc4122(bytes).toString(QUuid::WithoutBraces);
  identity.access_token = "0";
  identity.client_id = "0";
  identity.xuid = "0";
  return {identity, {}};
}
VersionResult<LaunchArguments> LaunchArgumentBuilder::Build(
    const VersionMetadata& metadata, const LaunchEnvironment& environment,
    const LaunchIdentity& identity, MetadataLimits limits) {
  if (!ValidLimits(limits) || !metadata.valid() ||
      !ValidRuleEnvironment(environment.rules))
    return {{}, Error("versions.arguments.input")};
  auto uuid = IdentityUuid(identity);
  if (!uuid) return {{}, uuid.error};
  const auto& data = metadata.data();
  if (!AbsoluteLaunchPath(environment.java_executable, environment.rules.os) ||
      (environment.rules.os == LaunchOs::kWindows &&
       environment.java_executable.contains('"')) ||
      !AbsoluteLaunchPath(environment.game_directory, environment.rules.os) ||
      !AbsoluteLaunchPath(environment.assets_root, environment.rules.os) ||
      !AbsoluteLaunchPath(environment.natives_directory,
                          environment.rules.os) ||
      !AbsoluteLaunchPath(environment.library_directory,
                          environment.rules.os) ||
      (!environment.game_assets.isEmpty() &&
       !AbsoluteLaunchPath(environment.game_assets, environment.rules.os)) ||
      !ArgumentText(environment.launcher_name, 128) ||
      !ArgumentText(environment.launcher_version, 128) ||
      environment.classpath.isEmpty() ||
      environment.classpath.size() > limits.max_libraries + 1)
    return {{}, Error("versions.arguments.environment")};
  if (data.logging_client &&
      !AbsoluteLaunchPath(environment.logging_config_path,
                          environment.rules.os))
    return {{}, Error("versions.arguments.logging_path")};
  const QChar separator =
      environment.rules.os == LaunchOs::kWindows ? ';' : ':';
  qsizetype classpath_size = 0;
  for (const auto& path : environment.classpath) {
    if (!AbsoluteLaunchPath(path, environment.rules.os) ||
        path.contains(separator))
      return {{}, Error("versions.arguments.classpath")};
    classpath_size += path.size() + 1;
    if (classpath_size > 1024 * 1024) return {{}, Error("versions.bounds")};
  }
  RuleEnvironment rules = environment.rules;
  rules.features.insert("is_demo_user", environment.demo);
  rules.features.insert("has_custom_resolution",
                        environment.resolution.has_value());
  rules.features.insert("has_quick_plays_support",
                        environment.quick_play.has_value());
  rules.features.insert("is_quick_play_singleplayer",
                        environment.quick_play &&
                            !environment.quick_play->singleplayer.isEmpty());
  rules.features.insert(
      "is_quick_play_multiplayer",
      environment.quick_play && !environment.quick_play->multiplayer.isEmpty());
  rules.features.insert(
      "is_quick_play_realms",
      environment.quick_play && !environment.quick_play->realms.isEmpty());
  const bool offline = identity.kind == LaunchIdentityKind::kOffline;
  QMap<QString, QString> placeholders{
      {"auth_player_name", identity.player_name},
      {"auth_uuid", uuid.value},
      {"auth_access_token", identity.access_token},
      {"auth_session",
       offline ? QString("0")
               : "token:" + identity.access_token + ':' + uuid.value},
      {"user_type", offline ? "legacy" : "msa"},
      {"user_properties", identity.user_properties},
      {"profile_name", identity.player_name},
      {"version_name", data.id},
      {"version_type", data.type},
      {"game_directory", environment.game_directory},
      {"assets_root", environment.assets_root},
      {"assets_index_name", data.asset_index.id},
      {"natives_directory", environment.natives_directory},
      {"library_directory", environment.library_directory},
      {"classpath", environment.classpath.join(separator)},
      {"classpath_separator", QString(separator)},
      {"launcher_name", environment.launcher_name},
      {"launcher_version", environment.launcher_version},
      {"clientid", offline ? QString("0") : identity.client_id},
      {"auth_xuid", offline ? QString("0") : identity.xuid}};
  if (!offline) {
    if (identity.client_id.isEmpty()) placeholders.remove("clientid");
    if (identity.xuid.isEmpty()) placeholders.remove("auth_xuid");
  }
  if (!environment.game_assets.isEmpty())
    placeholders.insert("game_assets", environment.game_assets);
  if (environment.resolution) {
    if (environment.resolution->width() < 1 ||
        environment.resolution->height() < 1 ||
        environment.resolution->width() > 32768 ||
        environment.resolution->height() > 32768)
      return {{}, Error("versions.arguments.resolution")};
    placeholders.insert("resolution_width",
                        QString::number(environment.resolution->width()));
    placeholders.insert("resolution_height",
                        QString::number(environment.resolution->height()));
  }
  if (environment.quick_play) {
    const auto& quick = *environment.quick_play;
    const int choices = int(!quick.singleplayer.isEmpty()) +
                        int(!quick.multiplayer.isEmpty()) +
                        int(!quick.realms.isEmpty());
    if (choices > 1 || !AbsoluteLaunchPath(quick.path, environment.rules.os) ||
        !ArgumentText(quick.singleplayer, 4096, true) ||
        !ArgumentText(quick.multiplayer, 4096, true) ||
        !ArgumentText(quick.realms, 128, true))
      return {{}, Error("versions.arguments.quick_play")};
    placeholders.insert("quickPlayPath", quick.path);
    if (!quick.singleplayer.isEmpty())
      placeholders.insert("quickPlaySingleplayer", quick.singleplayer);
    if (!quick.multiplayer.isEmpty())
      placeholders.insert("quickPlayMultiplayer", quick.multiplayer);
    if (!quick.realms.isEmpty())
      placeholders.insert("quickPlayRealms", quick.realms);
  }
  auto selected_jvm = SelectArguments(data.jvm_arguments, rules, limits);
  auto selected_game = SelectArguments(data.game_arguments, rules, limits);
  auto selected_defaults =
      SelectArguments(data.default_user_jvm, rules, limits);
  if (!selected_jvm) return {{}, selected_jvm.error};
  if (!selected_game) return {{}, selected_game.error};
  if (!selected_defaults) return {{}, selected_defaults.error};
  QStringList metadata_jvm;
  if (!environment.user_jvm_arguments) metadata_jvm = selected_defaults.value;
  if (data.jvm_arguments.isEmpty())
    metadata_jvm.append("-Djava.library.path=${natives_directory}");
  else
    metadata_jvm.append(selected_jvm.value);
  auto expanded_metadata_jvm = Expand(metadata_jvm, placeholders, limits);
  if (!expanded_metadata_jvm) return {{}, expanded_metadata_jvm.error};
  if (data.logging_client) {
    // ${path} is scoped ONLY to the verified logging template, not game/JVM
    // metadata placeholders. Never guess/read a file or expose its contents.
    auto logging = Substitute(data.logging_client->argument,
                              {{"path", environment.logging_config_path}});
    if (!logging) return {{}, logging.error};
    expanded_metadata_jvm.value.append(logging.value);
  }
  auto expanded_user_jvm =
      Expand(environment.user_jvm_arguments.value_or(QStringList{}),
             placeholders, limits);
  if (!expanded_user_jvm) return {{}, expanded_user_jvm.error};
  auto expanded_jvm = NormalizeJvm(
      expanded_user_jvm.value, expanded_metadata_jvm.value,
      environment.classpath.join(separator),
      data.logging_client ? environment.logging_config_path : QString(),
      limits);
  if (!expanded_jvm) return {{}, expanded_jvm.error};
  const QStringList game = data.game_arguments.isEmpty()
                               ? data.legacy_game_arguments
                               : selected_game.value;
  auto expanded_game = Expand(game, placeholders, limits);
  if (!expanded_game) return {{}, expanded_game.error};
  if (expanded_jvm.value.size() + expanded_game.value.size() + 1 >
      limits.max_arguments)
    return {{}, Error("versions.bounds")};
  LaunchArguments result;
  result.required_java_major = data.java_major;
  result.main_class = data.main_class;
  result.java_executable = environment.java_executable;
  result.jvm = expanded_jvm.value;
  result.game = expanded_game.value;
  result.process_arguments = result.jvm;
  result.process_arguments.append(result.main_class);
  result.process_arguments.append(result.game);
  if (environment.rules.os == LaunchOs::kWindows) {
    auto length = WindowsCommandLineUnits(result.java_executable,
                                          result.process_arguments);
    if (!length) return {{}, length.error};
    result.windows_command_line_utf16_units = length.value;
  }
  return {result, {}};
}
}  // namespace narcissus::qt
