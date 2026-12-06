// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_VERSIONS_VERSION_TYPES_H_
#define NARCISSUS_QT_VERSIONS_VERSION_TYPES_H_

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QStringList>
#include <QUrl>
#include <optional>

#include "qt/diagnostics/error.h"

namespace narcissus::qt {
// All APIs in this feature are bounded value transformations: no I/O, task,
// account service, archive extraction, QObject, or process execution.
template <typename T>
struct VersionResult {
  T value{};
  domain::Error error;
  explicit operator bool() const { return !error; }
};
struct MetadataLimits {
  qsizetype max_json_bytes = 16 * 1024 * 1024;
  int max_json_depth = 48;
  int max_json_nodes = 1000000;
  int max_catalogue_entries = 10000;
  int max_inheritance_depth = 16;
  int max_libraries = 4096;
  int max_arguments = 8192;
  int max_rules = 128;
  int max_assets = 200000;
  int max_artifacts = 300000;
  qint64 max_artifact_bytes = 4LL * 1024 * 1024 * 1024;
  qint64 max_total_asset_bytes = 512LL * 1024 * 1024 * 1024;
};
struct CatalogueEntry {
  QString id, type;
  QUrl url;
  QByteArray sha1;  // Lowercase hexadecimal, compatible with FileIntegrity.
  QDateTime time, release_time;
};
struct VersionCatalogue {
  QString latest_release, latest_snapshot;
  QList<CatalogueEntry> entries;  // Preserve official catalogue order.
};
enum class LaunchOs { kWindows, kLinux, kOsx };
enum class LaunchArchitecture { kX86, kX64, kArm64 };
struct RuleEnvironment {
  LaunchOs os = LaunchOs::kWindows;
  LaunchArchitecture architecture = LaunchArchitecture::kX64;
  QString os_version = "10.0.19045";
  // Java's os.arch spelling, not the ${arch} native bit-width substitution.
  QString os_arch = "amd64";
  QMap<QString, bool> features;
};
struct MetadataRule {
  bool allow = false;
  QString os_name, os_arch, os_version;
  QString minimum_os_version, maximum_os_version;  // Inclusive / exclusive.
  QMap<QString, bool> features;
};
struct RuleSet {
  bool present = false;  // Missing = allow; explicit empty = disallow.
  QList<MetadataRule> entries;
};
struct MetadataArgument {
  RuleSet rules;
  QStringList values;  // Already tokenized; array values remain separate.
};
struct MavenCoordinate {
  QString group, artifact, version, classifier, extension = "jar";
  QString RelativePath() const;
  QString MergeKey() const;  // group/artifact/classifier/extension, no version.
};
struct MetadataDownload {
  QUrl url;
  QString path;
  QByteArray sha1;
  qint64 size = -1;
  bool derived = false;  // Old Maven metadata has no trustworthy digest/size.
};
struct VersionLibrary {
  MavenCoordinate coordinate;
  RuleSet rules;
  std::optional<MetadataDownload> artifact;
  QMap<QString, MetadataDownload> classifiers;
  QMap<QString, QString> natives;
  QStringList extract_excludes;
};
struct AssetIndexReference {
  QString id;
  MetadataDownload download;
  qint64 total_size = -1;
};
struct LoggingClient {
  QString type, argument, file_id;
  MetadataDownload file;
};
struct VersionData {
  QString id, client_id, type, main_class, java_component;
  int java_major = 8;  // Legacy metadata without javaVersion, not "latest".
  MetadataDownload client;
  AssetIndexReference asset_index;
  QString assets;
  std::optional<LoggingClient> logging_client;
  QList<VersionLibrary> libraries;
  bool modern_arguments = false;
  QStringList legacy_game_arguments;
  QList<MetadataArgument> jvm_arguments, game_arguments, default_user_jvm;
};
class MetadataParser;
class VerifiedVersionJson {
 public:
  QString id() const { return object_.value("id").toString(); }
  QString inherits_from() const {
    return object_.value("inheritsFrom").toString();
  }
  bool valid() const { return valid_; }

 private:
  friend class MetadataParser;
  QJsonObject object_;
  bool valid_ = false;
};
class VersionMetadata {
 public:
  bool valid() const { return valid_; }
  const VersionData& data() const { return data_; }

 private:
  friend class MetadataParser;
  VersionData data_;
  bool valid_ = false;
};
struct AssetObject {
  QString logical_name;
  QByteArray sha1;
  qint64 size = 0;
};
class AssetIndexMetadata {
 public:
  bool valid() const { return valid_; }
  QString id() const { return id_; }
  bool is_virtual() const { return virtual_; }
  bool map_to_resources() const { return map_to_resources_; }
  const QList<AssetObject>& objects() const { return objects_; }

 private:
  friend class MetadataParser;
  QString id_;
  QByteArray source_sha1_;
  friend class ArtifactPlanner;
  bool valid_ = false, virtual_ = false, map_to_resources_ = false;
  QList<AssetObject> objects_;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_VERSIONS_VERSION_TYPES_H_
