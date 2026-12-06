// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_MINECRAFT_MINECRAFT_INSTALL_H_
#define NARCISSUS_QT_MINECRAFT_MINECRAFT_INSTALL_H_
#include <QJsonObject>
#include <functional>

#include "qt/java/java_runtime.h"
#include "qt/versions/artifact_planner.h"
#include "qt/versions/launch_arguments.h"
#include "qt/versions/metadata_parser.h"
namespace narcissus::qt {
struct MinecraftIo {
  HttpPolicy http;
  SourceLock source = SourceLock::kAutomatic;
  int parallelism = 6;
  // Fixture transport only: metadata retains the exact authoritative URLs.
  // Accepted only with the explicit loopback HTTP test policy.
  QUrl fixture_origin;
};
struct MinecraftCatalogue {
  VersionCatalogue catalogue;
  QByteArray bytes;
  bool cached = false;
};
struct MinecraftInstallRequest {
  QString profile, game_root, instance_id, name, player = "Player";
  QString version, java_executable;
  QByteArray catalogue;
  MinecraftIo io;
  std::shared_ptr<DownloadStatus> download_status =
      std::make_shared<DownloadStatus>();
  std::shared_ptr<TransferControl> transfer =
      std::make_shared<TransferControl>();
  // In-process owned fixture observer; not configured from metadata/settings.
  std::function<void()> before_commit_observer;
  std::function<void(const QString&)> publication_observer;
};
struct MinecraftInstalled {
  domain::InstanceSummary instance;
  QString player;
};
struct MinecraftPrepared {
  MinecraftInstalled installed;
  LaunchArguments arguments;
  QString game_directory, log_file;
  QStringList secrets;
};
class MinecraftInstall {
 public:
  static VersionResult<MinecraftCatalogue> Catalogue(const QString& profile,
                                                     bool refresh,
                                                     TaskContext& context,
                                                     MinecraftIo io = {});
  static VersionResult<MinecraftInstalled> Install(
      const MinecraftInstallRequest& request, TaskContext& context);
  // Reconstructs verified metadata + plan from owned disk, rechecks essential
  // jars/index/log/native hashes and probes the selected exact Java major.
  static VersionResult<MinecraftPrepared> Prepare(
      const QString& profile, const QString& game_root,
      const domain::InstanceSummary& instance, TaskContext& context);
  static VersionResult<QList<MinecraftInstalled>> Recover(
      const QString& profile, const QString& game_root, TaskContext& context);
  static VersionResult<MinecraftInstalled> Rename(const QString& profile,
                                                  const QString& game_root,
                                                  const QString& id,
                                                  const QString& name,
                                                  TaskContext& context);
  static VersionResult<QByteArray> ParseMavenSha1(const QByteArray& bytes);
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_MINECRAFT_MINECRAFT_INSTALL_H_
