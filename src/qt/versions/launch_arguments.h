// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_VERSIONS_LAUNCH_ARGUMENTS_H_
#define NARCISSUS_QT_VERSIONS_LAUNCH_ARGUMENTS_H_
#include <QSize>

#include "qt/versions/version_types.h"
namespace narcissus::qt {
enum class LaunchIdentityKind { kOffline, kMicrosoft };
struct LaunchIdentity {
  LaunchIdentityKind kind = LaunchIdentityKind::kOffline;
  QString player_name, uuid;
  QString access_token = "0";  // Sensitive: never logged by this feature.
  QString client_id, xuid;
  QString user_properties = "{}";
};
// Name validation: Minecraft's offline name contract, 1..16 ASCII [A-Za-z0-9_].
// UUID = MD5 UTF-8("OfflinePlayer:" + exact-case name), RFC 4122 v3 bits.
VersionResult<LaunchIdentity> MinecraftOfflineIdentity(const QString& name);
struct QuickPlay {
  QString path, singleplayer, multiplayer, realms;
};
struct LaunchEnvironment {
  RuleEnvironment rules;
  // Required: the trusted, selected runtime executable. The returned vector
  // and Windows length budget are valid only for this exact QProcess program.
  QString java_executable;
  // Required when metadata declares logging.client; supplied only after the
  // installer verifies the planned config's digest. Never guessed or read here.
  QString logging_config_path;
  QString game_directory, assets_root, game_assets, natives_directory;
  QString library_directory;
  QStringList
      classpath;  // Absolute trusted paths, never joined into a command.
  QString launcher_name = "Narcissus", launcher_version = "0.1.0";
  bool demo = false;
  std::optional<QSize> resolution;
  std::optional<QuickPlay> quick_play;
  // Replaces only default-user-jvm, NOT required metadata JVM arguments.
  // GC/memory flags are allowed; launch selectors, classpaths and -D property
  // overrides are not. Never use setNativeArguments() with this result.
  std::optional<QStringList> user_jvm_arguments;
};
struct LaunchArguments {
  int required_java_major = 0;
  QString main_class, java_executable;
  // Qt 6.12.1 Windows serialization size, including program and final NUL.
  // Zero for non-Windows targets. Build fails above CreateProcess's 32767
  // limit.
  qsizetype windows_command_line_utf16_units = 0;
  QStringList jvm, game;
  // Exact QProcess argument vector: JVM args + main class + game args.
  // Sensitive; do not persist or display this vector without redaction.
  QStringList process_arguments;
};
class LaunchArgumentBuilder {
 public:
  static VersionResult<LaunchArguments> Build(
      const VersionMetadata& metadata, const LaunchEnvironment& environment,
      const LaunchIdentity& identity, MetadataLimits limits = {});
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_VERSIONS_LAUNCH_ARGUMENTS_H_
