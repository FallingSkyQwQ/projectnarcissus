// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_VERSIONS_METADATA_PARSER_H_
#define NARCISSUS_QT_VERSIONS_METADATA_PARSER_H_
#include "qt/versions/version_types.h"
namespace narcissus::qt {
class MetadataParser {
 public:
  static VersionResult<VersionCatalogue> ParseCatalogue(
      const QByteArray& bytes, MetadataLimits limits = {});
  // SHA1 is mandatory and must come from the trusted catalogue/patch source.
  // Each patch is validated before merging, even fields later overridden.
  static VersionResult<VerifiedVersionJson> ParseVerifiedVersion(
      const QByteArray& bytes, const QString& expected_id,
      const QByteArray& expected_sha1, MetadataLimits limits = {});
  // All parents are supplied as already verified values; never fetches them.
  static VersionResult<VersionMetadata> Resolve(
      const QString& id, const QMap<QString, VerifiedVersionJson>& documents,
      MetadataLimits limits = {});
  static VersionResult<AssetIndexMetadata> ParseAssetIndex(
      const QByteArray& bytes, const AssetIndexReference& reference,
      MetadataLimits limits = {});
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_VERSIONS_METADATA_PARSER_H_
