// SPDX-License-Identifier: GPL-3.0-only
#include "qt/versions/artifact_planner.h"

#include <QSet>

#include "qt/versions/metadata_rules.h"
#include "qt/versions/metadata_validation.h"

namespace narcissus::qt {
namespace {
using namespace versions_internal;
PlannedArtifact Artifact(ArtifactKind kind, const MetadataDownload& download,
                         const QString& path,
                         NativeHandling native = NativeHandling::kNone,
                         const QStringList& exclusions = {}) {
  return {kind,          path,          download.url,
          download.sha1, download.size, download.sha1.isEmpty(),
          native,        exclusions};
}
class PlanCollector {
 public:
  explicit PlanCollector(const MetadataLimits& limits) : limits_(limits) {}
  bool Add(const PlannedArtifact& artifact, bool classpath = false) {
    QUrl checked;
    if (!DownloadUrl(artifact.url.toString(), &checked) || artifact.size < -1 ||
        artifact.size > limits_.max_artifact_bytes ||
        (!artifact.sha1.isEmpty() && !Sha1(artifact.sha1)) ||
        artifact.requires_integrity_resolution != artifact.sha1.isEmpty())
      return false;
    const auto existing = by_path_.constFind(artifact.relative_path);
    if (existing != by_path_.cend()) {
      const auto& previous = plan.artifacts[existing.value()];
      if (previous.url != artifact.url || previous.sha1 != artifact.sha1 ||
          previous.size != artifact.size || previous.kind != artifact.kind ||
          previous.native_handling != artifact.native_handling ||
          previous.extract_excludes != artifact.extract_excludes)
        return false;
    } else {
      if (plan.artifacts.size() >= limits_.max_artifacts ||
          !paths_.Add(artifact.relative_path))
        return false;
      by_path_.insert(artifact.relative_path, plan.artifacts.size());
      plan.artifacts.append(artifact);
    }
    if (classpath && !plan.classpath.contains(artifact.relative_path))
      plan.classpath.append(artifact.relative_path);
    return true;
  }
  ArtifactPlan plan;

 private:
  const MetadataLimits& limits_;
  PathRegistry paths_;
  QMap<QString, qsizetype> by_path_;
};
}  // namespace
VersionResult<ArtifactPlan> ArtifactPlanner::Build(
    const VersionMetadata& metadata, const RuleEnvironment& environment,
    MetadataLimits limits) {
  if (!ValidLimits(limits) || !metadata.valid() ||
      !ValidRuleEnvironment(environment))
    return {{}, Error("versions.plan.input")};
  const auto& data = metadata.data();
  if (data.libraries.size() > limits.max_libraries ||
      data.asset_index.download.size > limits.max_json_bytes)
    return {{}, Error("versions.bounds")};
  PlanCollector collector(limits);
  collector.plan.version_id = data.id;
  collector.plan.legacy_assets_path = "assets";
  for (const auto& library : data.libraries) {
    if (library.rules.entries.size() > limits.max_rules)
      return {{}, Error("versions.bounds")};
    auto allowed = RulesAllow(library.rules, environment);
    if (!allowed) return {{}, allowed.error};
    if (!allowed.value) continue;
    if (library.artifact) {
      const bool modern_native =
          library.coordinate.classifier.startsWith("natives-");
      if (!collector.Add(
              Artifact(modern_native ? ArtifactKind::kNativeJar
                                     : ArtifactKind::kLibrary,
                       *library.artifact, "libraries/" + library.artifact->path,
                       modern_native ? NativeHandling::kOnClasspath
                                     : NativeHandling::kNone),
              true))
        return {{}, Error("versions.plan.path")};
    }
    const auto native =
        library.natives.constFind(MetadataOsName(environment.os));
    if (native != library.natives.cend()) {
      QString classifier = native.value();
      classifier.replace("${arch}", NativeArchBits(environment.architecture));
      const auto download = library.classifiers.constFind(classifier);
      if (download == library.classifiers.cend())
        return {{}, Error("versions.plan.native_missing")};
      if (!collector.Add(Artifact(ArtifactKind::kNativeJar, download.value(),
                                  "libraries/" + download.value().path,
                                  NativeHandling::kExtractLegacy,
                                  library.extract_excludes)))
        return {{}, Error("versions.plan.path")};
    }
  }
  if (!collector.Add(
          Artifact(ArtifactKind::kClient, data.client, data.client.path),
          true) ||
      !collector.Add(
          Artifact(ArtifactKind::kAssetIndex, data.asset_index.download,
                   "assets/indexes/" + data.asset_index.id + ".json")))
    return {{}, Error("versions.plan.path")};
  if (data.logging_client &&
      !collector.Add(Artifact(ArtifactKind::kLoggingConfig,
                              data.logging_client->file,
                              data.logging_client->file.path)))
    return {{}, Error("versions.plan.path")};
  return {collector.plan, {}};
}
VersionResult<ArtifactPlan> ArtifactPlanner::WithAssets(
    const VersionMetadata& metadata, const RuleEnvironment& environment,
    const AssetIndexMetadata& index, MetadataLimits limits) {
  auto base = Build(metadata, environment, limits);
  if (!base) return base;
  if (!index.valid_ || index.id_ != metadata.data().asset_index.id ||
      index.source_sha1_ != metadata.data().asset_index.download.sha1 ||
      index.objects_.size() > limits.max_assets)
    return {{}, Error("versions.plan.asset_index")};
  PlanCollector collector(limits);
  collector.plan.version_id = base.value.version_id;
  collector.plan.legacy_assets_path = "assets";
  for (const auto& artifact : base.value.artifacts)
    if (!collector.Add(artifact,
                       base.value.classpath.contains(artifact.relative_path)))
      return {{}, Error("versions.plan.path")};
  PathRegistry installation, resources;
  for (const auto& artifact : base.value.artifacts)
    if (!installation.Add(artifact.relative_path))
      return {{}, Error("versions.plan.path")};
  QSet<QByteArray> seen_hashes;
  qint64 total = 0;
  for (const auto& asset : index.objects_) {
    if (asset.size > limits.max_artifact_bytes ||
        asset.size > limits.max_total_asset_bytes - total)
      return {{}, Error("versions.bounds")};
    total += asset.size;
    const QString hash = QString::fromLatin1(asset.sha1);
    const QString object_path = "assets/objects/" + hash.left(2) + '/' + hash;
    const MetadataDownload download{
        QUrl("https://resources.download.minecraft.net/" + hash.left(2) + '/' +
             hash),
        {},
        asset.sha1,
        asset.size,
        false};
    if (!collector.Add(Artifact(ArtifactKind::kAsset, download, object_path)))
      return {{}, Error("versions.plan.path")};
    if (!seen_hashes.contains(asset.sha1)) {
      if (!installation.Add(object_path))
        return {{}, Error("versions.plan.path")};
      seen_hashes.insert(asset.sha1);
    }
    if (index.virtual_) {
      const QString path =
          "assets/virtual/" + index.id_ + '/' + asset.logical_name;
      if (!installation.Add(path)) return {{}, Error("versions.plan.path")};
      collector.plan.asset_projections.append(
          {object_path, path, AssetProjectionRoot::kInstallation});
    }
    if (index.map_to_resources_) {
      const QString path = "resources/" + asset.logical_name;
      if (!resources.Add(path)) return {{}, Error("versions.plan.path")};
      collector.plan.asset_projections.append(
          {object_path, path, AssetProjectionRoot::kGameDirectory});
    }
  }
  if (index.map_to_resources_) {
    collector.plan.legacy_assets_path = "resources";
    collector.plan.legacy_assets_root = AssetProjectionRoot::kGameDirectory;
  } else if (index.virtual_) {
    collector.plan.legacy_assets_path = "assets/virtual/" + index.id_;
  }
  return {collector.plan, {}};
}
}  // namespace narcissus::qt
