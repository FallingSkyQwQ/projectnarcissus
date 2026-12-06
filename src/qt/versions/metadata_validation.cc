// SPDX-License-Identifier: GPL-3.0-only
#include "qt/versions/metadata_validation.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringDecoder>
#include <cmath>

namespace narcissus::qt {
bool SafeMetadataPath(const QString& path) {
  if (path.isEmpty() || path.size() > 1024 || path.endsWith('/') ||
      path.startsWith('/') || path.contains('\\') ||
      path.contains(QRegularExpression(R"([:<>"|?*\x00-\x1f\x7f])")))
    return false;
  static const QRegularExpression reserved(
      R"(^(CON|CONIN\$|CONOUT\$|CLOCK\$|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\.|$))",
      QRegularExpression::CaseInsensitiveOption);
  for (const auto& part : path.split('/')) {
    if (part.isEmpty() || part == "." || part == ".." || part.endsWith('.') ||
        part.endsWith(' ') || part.size() > 255 ||
        reserved.match(part).hasMatch())
      return false;
  }
  return versions_internal::Text(path, 1024);
}
QString MavenCoordinate::RelativePath() const {
  QString directory = group;
  directory.replace('.', '/');
  return directory + '/' + artifact + '/' + version + '/' + artifact + '-' +
         version + (classifier.isEmpty() ? QString() : '-' + classifier) + '.' +
         extension;
}
QString MavenCoordinate::MergeKey() const {
  return group + ':' + artifact + ':' + classifier + '@' + extension;
}
VersionResult<MavenCoordinate> ParseMavenCoordinate(const QString& name) {
  using namespace versions_internal;
  if (!SingleLineText(name, 512)) return {{}, Error("versions.maven")};
  const auto extended = name.split('@');
  if (extended.size() > 2) return {{}, Error("versions.maven")};
  const auto pieces = extended[0].split(':');
  if (pieces.size() < 3 || pieces.size() > 4)
    return {{}, Error("versions.maven")};
  static const QRegularExpression component(
      R"(\A[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}\z)");
  for (const auto& piece : pieces)
    if (!component.match(piece).hasMatch())
      return {{}, Error("versions.maven")};
  MavenCoordinate coordinate{pieces[0], pieces[1], pieces[2],
                             pieces.size() == 4 ? pieces[3] : QString(),
                             extended.size() == 2 ? extended[1] : "jar"};
  static const QRegularExpression extension(R"(\A[A-Za-z0-9]{1,16}\z)");
  if (!extension.match(coordinate.extension).hasMatch() ||
      !SafeMetadataPath(coordinate.RelativePath()))
    return {{}, Error("versions.maven")};
  return {coordinate, {}};
}
namespace versions_internal {
domain::Error Error(const char* code) {
  // Never include untrusted JSON, paths, arguments, identities or credentials.
  return SafeError(MakeError(code, "Minecraft metadata validation failed."));
}
bool ValidLimits(const MetadataLimits& l) {
  const MetadataLimits cap;
  return l.max_json_bytes > 0 && l.max_json_bytes <= cap.max_json_bytes &&
         l.max_json_depth > 0 && l.max_json_depth <= cap.max_json_depth &&
         l.max_json_nodes > 0 && l.max_json_nodes <= cap.max_json_nodes &&
         l.max_catalogue_entries > 0 &&
         l.max_catalogue_entries <= cap.max_catalogue_entries &&
         l.max_inheritance_depth > 0 &&
         l.max_inheritance_depth <= cap.max_inheritance_depth &&
         l.max_libraries > 0 && l.max_libraries <= cap.max_libraries &&
         l.max_arguments > 0 && l.max_arguments <= cap.max_arguments &&
         l.max_rules > 0 && l.max_rules <= cap.max_rules && l.max_assets > 0 &&
         l.max_assets <= cap.max_assets && l.max_artifacts > 0 &&
         l.max_artifacts <= cap.max_artifacts && l.max_artifact_bytes > 0 &&
         l.max_artifact_bytes <= cap.max_artifact_bytes &&
         l.max_total_asset_bytes > 0 &&
         l.max_total_asset_bytes <= cap.max_total_asset_bytes;
}
bool Text(const QString& text, int maximum, bool empty) {
  if ((!empty && text.isEmpty()) || text.size() > maximum) return false;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const QChar c = text[i];
    if (c.isNull() || (c.unicode() < 32 && c != '\t' && c != '\r' && c != '\n'))
      return false;
    if (c.isHighSurrogate()) {
      if (++i >= text.size() || !text[i].isLowSurrogate()) return false;
    } else if (c.isLowSurrogate()) {
      return false;
    }
  }
  return true;
}
bool SingleLineText(const QString& text, int maximum, bool empty) {
  if (!Text(text, maximum, empty)) return false;
  for (QChar c : text)
    if (c.category() == QChar::Other_Control) return false;
  return true;
}
bool Identifier(const QString& text) {
  static const QRegularExpression pattern(
      R"(\A[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}\z)");
  return SingleLineText(text, 128) && pattern.match(text).hasMatch() &&
         SafeMetadataPath(text);
}
bool VersionIdentifier(const QString& text) {
  static const QRegularExpression pattern(
      R"(\A[A-Za-z0-9_][A-Za-z0-9_. -]{0,127}\z)");
  return SingleLineText(text, 128) && text == text.trimmed() &&
         pattern.match(text).hasMatch() && SafeMetadataPath(text);
}
bool Sha1(const QByteArray& hash) {
  if (hash.size() != 40) return false;
  for (const char c : hash)
    if (!((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') ||
          (c >= '0' && c <= '9')))
      return false;
  return true;
}
bool DownloadUrl(const QString& text, QUrl* url) {
  if (!Text(text, 4096) ||
      text.contains(QRegularExpression(R"([\s\x00-\x1f\\])")))
    return false;
  const QUrl parsed(text, QUrl::StrictMode);
  if (!parsed.isValid() || parsed.isRelative() || parsed.scheme() != "https" ||
      parsed.host().isEmpty() || !parsed.userInfo().isEmpty() ||
      parsed.hasQuery() || parsed.hasFragment() || parsed.path().isEmpty() ||
      parsed.port(-1) == 0)
    return false;
  *url = parsed;
  return true;
}
bool Integer(const QJsonValue& value, qint64 maximum, qint64* output) {
  if (!value.isDouble()) return false;
  const double number = value.toDouble();
  if (!std::isfinite(number) || number < 0 || number > double(maximum) ||
      std::floor(number) != number)
    return false;
  *output = qint64(number);
  return true;
}
namespace {
// Scan before QJsonDocument allocation. QJsonDocument validates JSON grammar;
// this scanner imposes resource limits and rejects duplicate (decoded) keys,
// which Qt would otherwise silently overwrite, including escaped aliases.
class JsonBudgetScanner {
 public:
  JsonBudgetScanner(const QByteArray& bytes, const MetadataLimits& limits)
      : bytes_(bytes), limits_(limits) {}
  bool Run() { return Value(0) && (Whitespace(), position_ == bytes_.size()); }

 private:
  void Whitespace() {
    while (position_ < bytes_.size() &&
           (bytes_[position_] == ' ' || bytes_[position_] == '\r' ||
            bytes_[position_] == '\n' || bytes_[position_] == '\t'))
      ++position_;
  }
  bool Take(char c) {
    Whitespace();
    if (position_ >= bytes_.size() || bytes_[position_] != c) return false;
    ++position_;
    return true;
  }
  bool String(QString* decoded = nullptr) {
    Whitespace();
    const qsizetype start = position_;
    if (!Take('"')) return false;
    bool closed = false;
    while (position_ < bytes_.size()) {
      const char c = bytes_[position_++];
      if (c == '\\') {
        if (position_ == bytes_.size()) return false;
        ++position_;
      } else if (c == '"') {
        closed = true;
        break;
      }
      if (position_ - start > 65536) return false;
    }
    if (!closed) return false;
    if (decoded) {
      QJsonParseError error;
      const auto doc = QJsonDocument::fromJson(
          '[' + bytes_.mid(start, position_ - start) + ']', &error);
      if (error.error != QJsonParseError::NoError) return false;
      *decoded = doc.array()[0].toString();
      if (!Text(*decoded, 16384, true)) return false;
    }
    return true;
  }
  bool Value(int depth) {
    Whitespace();
    if (depth > limits_.max_json_depth || ++nodes_ > limits_.max_json_nodes ||
        position_ >= bytes_.size())
      return false;
    const char c = bytes_[position_];
    if (c == '"') return String();
    if (c == '{' || c == '[') {
      ++position_;
      const char closing = c == '{' ? '}' : ']';
      if (Take(closing)) return true;
      QSet<QString> keys;
      do {
        if (c == '{') {
          QString key;
          if (!String(&key) || keys.contains(key) || !Take(':')) return false;
          keys.insert(key);
        }
        if (!Value(depth + 1)) return false;
        if (Take(closing)) return true;
      } while (Take(','));
      return false;
    }
    const qsizetype start = position_;
    while (position_ < bytes_.size()) {
      const char token = bytes_[position_];
      if (token == ',' || token == ']' || token == '}' || token == ' ' ||
          token == '\t' || token == '\r' || token == '\n')
        break;
      ++position_;
      if (position_ - start > 128) return false;
    }
    return position_ > start;
  }
  const QByteArray& bytes_;
  const MetadataLimits& limits_;
  qsizetype position_ = 0;
  int nodes_ = 0;
};
}  // namespace
VersionResult<QJsonObject> ReadJson(const QByteArray& bytes,
                                    const MetadataLimits& limits) {
  if (!ValidLimits(limits) || bytes.isEmpty() ||
      bytes.size() > limits.max_json_bytes)
    return {{}, Error("versions.bounds")};
  QStringDecoder decoder(QStringDecoder::Utf8);
  const QString decoded = decoder(bytes);
  if (decoder.hasError() || !JsonBudgetScanner(bytes, limits).Run())
    return {{}, Error("versions.json")};
  QJsonParseError error;
  const auto document = QJsonDocument::fromJson(bytes, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return {{}, Error("versions.json")};
  return {document.object(), {}};
}
bool PathRegistry::Add(const QString& path, bool allow_exact_duplicate) {
  if (!SafeMetadataPath(path)) return false;
  QString prefix;
  const auto pieces = path.split('/');
  for (qsizetype i = 0; i < pieces.size(); ++i) {
    if (i) prefix += '/';
    prefix += pieces[i];
    const QString key =
        prefix.normalized(QString::NormalizationForm_C).toCaseFolded();
    const auto found = spellings_.constFind(key);
    if (found != spellings_.cend() && found.value() != prefix) return false;
    spellings_.insert(key, prefix);
    if (i + 1 == pieces.size()) {
      if (directories_.contains(key) ||
          (files_.contains(key) && !allow_exact_duplicate))
        return false;
      files_.insert(key);
    } else {
      if (files_.contains(key)) return false;
      directories_.insert(key);
    }
  }
  return true;
}
}  // namespace versions_internal
}  // namespace narcissus::qt
