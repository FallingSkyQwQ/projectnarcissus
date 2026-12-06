// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_VERSIONS_ARTIFACT_PLANNER_H_
#define NARCISSUS_QT_VERSIONS_ARTIFACT_PLANNER_H_
#include "qt/versions/version_types.h"
namespace narcissus::qt {
enum class ArtifactKind {
  kClient,
  kLibrary,
  kNativeJar,
  kAssetIndex,
  kAsset,
  kLoggingConfig
};
enum class NativeHandling { kNone, kExtractLegacy, kOnClasspath };
struct PlannedArtifact {
  ArtifactKind kind = ArtifactKind::kLibrary;
  QString relative_path;  // Relative to the caller's installation root.
  QUrl url;
  QByteArray sha1;
  qint64 size = -1;
  bool requires_integrity_resolution = false;
  NativeHandling native_handling = NativeHandling::kNone;
  QStringList extract_excludes;
};
enum class AssetProjectionRoot { kInstallation, kGameDirectory };
struct AssetProjection {
  QString object_path, relative_path;
  AssetProjectionRoot root = AssetProjectionRoot::kInstallation;
};
struct ArtifactPlan {
  QString version_id;
  QList<PlannedArtifact> artifacts;
  QStringList
      classpath;  // Ordered relative paths; includes modern native jars.
  QList<AssetProjection> asset_projections;  // Intent only, never copy/migrate.
  QString legacy_assets_path;
  AssetProjectionRoot legacy_assets_root = AssetProjectionRoot::kInstallation;
};
class ArtifactPlanner {
 public:
  static VersionResult<ArtifactPlan> Build(const VersionMetadata& metadata,
                                           const RuleEnvironment& environment,
                                           MetadataLimits limits = {});
  // Returns a NEW complete plan after validating all assets/projections. On
  // failure the caller's base plan is untouched and the result has no plan.
  static VersionResult<ArtifactPlan> WithAssets(
      const VersionMetadata& metadata, const RuleEnvironment& environment,
      const AssetIndexMetadata& index, MetadataLimits limits = {});
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_VERSIONS_ARTIFACT_PLANNER_H_
