// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_VERSIONS_METADATA_VALIDATION_H_
#define NARCISSUS_QT_VERSIONS_METADATA_VALIDATION_H_
#include <QSet>

#include "qt/versions/version_types.h"

namespace narcissus::qt {
// Portable Windows-safe relative FILE paths, including on non-Windows hosts.
// Rejects, never cleans/normalizes, an unsafe spelling.
bool SafeMetadataPath(const QString& path);
VersionResult<MavenCoordinate> ParseMavenCoordinate(const QString& name);
namespace versions_internal {
domain::Error Error(const char* code);
bool ValidLimits(const MetadataLimits& limits);
bool Text(const QString& text, int maximum = 16384, bool empty = false);
bool SingleLineText(const QString& text, int maximum = 16384,
                    bool empty = false);
bool Identifier(const QString& text);
// Official historical version IDs include embedded ASCII spaces. Other IDs
// (assets/logging/Maven/rules) intentionally keep the stricter policy.
bool VersionIdentifier(const QString& text);
bool Sha1(const QByteArray& hash);
bool DownloadUrl(const QString& text, QUrl* url);
bool Integer(const QJsonValue& value, qint64 maximum, qint64* output);
VersionResult<QJsonObject> ReadJson(const QByteArray& bytes,
                                    const MetadataLimits& limits);
// Tracks every component's canonical spelling plus file/directory conflicts,
// not merely complete filenames (A/x and a/y are a Windows collision too).
class PathRegistry {
 public:
  bool Add(const QString& path, bool allow_exact_duplicate = false);

 private:
  QMap<QString, QString> spellings_;
  QSet<QString> files_, directories_;
};
}  // namespace versions_internal
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_VERSIONS_METADATA_VALIDATION_H_
