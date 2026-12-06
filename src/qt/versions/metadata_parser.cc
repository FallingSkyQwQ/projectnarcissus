// SPDX-License-Identifier: GPL-3.0-only
#include "qt/versions/metadata_parser.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

#include "qt/versions/metadata_rules.h"
#include "qt/versions/metadata_validation.h"

namespace narcissus::qt {
namespace {
using namespace versions_internal;
bool VersionType(const QString& type) {
  return QStringList{"release", "snapshot", "old_alpha", "old_beta"}.contains(
      type);
}
QDateTime Date(const QJsonValue& value) {
  if (!value.isString() || !Text(value.toString(), 64) ||
      !QRegularExpression(R"((Z|[+-][0-9]{2}:[0-9]{2})$)")
           .match(value.toString())
           .hasMatch())
    return {};
  return QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
}
VersionResult<MetadataDownload> Download(const QJsonValue& value,
                                         const QString& fallback_path,
                                         const MetadataLimits& limits) {
  if (!value.isObject()) return {{}, Error("versions.download")};
  const auto object = value.toObject();
  MetadataDownload output;
  output.path = fallback_path;
  if (object.contains("path")) {
    if (!object.value("path").isString()) return {{}, Error("versions.path")};
    output.path = object.value("path").toString();
  }
  if (!SafeMetadataPath(output.path) || !object.value("url").isString() ||
      !DownloadUrl(object.value("url").toString(), &output.url) ||
      !object.value("sha1").isString() ||
      !Sha1(object.value("sha1").toString().toLatin1()) ||
      !Integer(object.value("size"), limits.max_artifact_bytes, &output.size))
    return {{}, Error("versions.download")};
  output.sha1 = object.value("sha1").toString().toLatin1().toLower();
  return {output, {}};
}
VersionResult<AssetIndexReference> AssetReference(
    const QJsonValue& value, const MetadataLimits& limits) {
  if (!value.isObject()) return {{}, Error("versions.asset_index")};
  const auto object = value.toObject();
  if (!object.value("id").isString() ||
      !Identifier(object.value("id").toString()))
    return {{}, Error("versions.asset_index")};
  AssetIndexReference reference;
  reference.id = object.value("id").toString();
  auto download =
      Download(value, "assets/indexes/" + reference.id + ".json", limits);
  if (!download) return {{}, download.error};
  if (download.value.path != "assets/indexes/" + reference.id + ".json" ||
      download.value.size <= 0 || download.value.size > limits.max_json_bytes)
    return {{}, Error("versions.asset_index")};
  reference.download = download.value;
  if (object.contains("totalSize") &&
      !Integer(object.value("totalSize"), limits.max_total_asset_bytes,
               &reference.total_size))
    return {{}, Error("versions.asset_index")};
  return {reference, {}};
}
VersionResult<LoggingClient> ParseLoggingClient(const QJsonValue& value,
                                                const MetadataLimits& limits) {
  if (!value.isObject()) return {{}, Error("versions.logging")};
  const auto logging = value.toObject();
  if (logging.size() != 1 || !logging.value("client").isObject())
    return {{}, Error("versions.logging")};
  const auto client = logging.value("client").toObject();
  for (auto it = client.begin(); it != client.end(); ++it)
    if (it.key() != "type" && it.key() != "argument" && it.key() != "file")
      return {{}, Error("versions.logging")};
  // Only this supported type/template may add a JVM option. Arbitrary logging
  // arguments must not become a second launch selector or unsafe config URL.
  if (!client.value("type").isString() ||
      client.value("type").toString() != "log4j2-xml" ||
      !client.value("argument").isString() ||
      client.value("argument").toString() !=
          "-Dlog4j.configurationFile=${path}" ||
      !client.value("file").isObject())
    return {{}, Error("versions.logging")};
  const auto file = client.value("file").toObject();
  const QString id = file.value("id").toString();
  if (!file.value("id").isString() || !Identifier(id))
    return {{}, Error("versions.logging")};
  for (auto it = file.begin(); it != file.end(); ++it)
    if (!QStringList{"id", "url", "sha1", "size"}.contains(it.key()))
      return {{}, Error("versions.logging")};
  auto download =
      Download(client.value("file"), "assets/log_configs/" + id, limits);
  if (!download || download.value.size <= 0)
    return {{}, Error("versions.logging")};
  return {
      LoggingClient{client.value("type").toString(),
                    client.value("argument").toString(), id, download.value},
      {}};
}
bool NativeClassifier(const QString& classifier) {
  static const QRegularExpression valid(
      R"(\A[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}\z)");
  QString expanded = classifier;
  expanded.replace("${arch}", "64");
  return SingleLineText(expanded, 128) && valid.match(expanded).hasMatch() &&
         SafeMetadataPath(expanded);
}
VersionResult<VersionLibrary> Library(const QJsonValue& value,
                                      const MetadataLimits& limits) {
  if (!value.isObject()) return {{}, Error("versions.library")};
  const auto object = value.toObject();
  if (!object.value("name").isString()) return {{}, Error("versions.library")};
  auto coordinate = ParseMavenCoordinate(object.value("name").toString());
  if (!coordinate) return {{}, coordinate.error};
  auto rules = ParseMetadataRules(object.value("rules"), limits);
  if (!rules) return {{}, rules.error};
  VersionLibrary library;
  library.coordinate = coordinate.value;
  library.rules = rules.value;
  if (object.contains("natives")) {
    if (!object.value("natives").isObject())
      return {{}, Error("versions.library.natives")};
    const auto natives = object.value("natives").toObject();
    for (auto it = natives.begin(); it != natives.end(); ++it) {
      if (!QStringList{"windows", "linux", "osx"}.contains(it.key()) ||
          !it.value().isString() || !NativeClassifier(it.value().toString()))
        return {{}, Error("versions.library.natives")};
      library.natives.insert(it.key(), it.value().toString());
    }
  }
  if (object.contains("extract")) {
    if (!object.value("extract").isObject())
      return {{}, Error("versions.library.extract")};
    const auto extract = object.value("extract").toObject();
    for (auto it = extract.begin(); it != extract.end(); ++it)
      if (it.key() != "exclude") return {{}, Error("versions.library.extract")};
    if (extract.contains("exclude")) {
      if (!extract.value("exclude").isArray() ||
          extract.value("exclude").toArray().size() > 128)
        return {{}, Error("versions.library.extract")};
      for (const auto& exclusion : extract.value("exclude").toArray()) {
        QString path = exclusion.toString();
        if (path.endsWith('/')) path.chop(1);
        if (!exclusion.isString() || !SafeMetadataPath(path))
          return {{}, Error("versions.library.extract")};
        library.extract_excludes.append(exclusion.toString());
      }
    }
  }
  if (object.contains("downloads")) {
    if (!object.value("downloads").isObject())
      return {{}, Error("versions.download")};
    const auto downloads = object.value("downloads").toObject();
    if (downloads.contains("artifact")) {
      auto artifact = Download(downloads.value("artifact"),
                               library.coordinate.RelativePath(), limits);
      if (!artifact) return {{}, artifact.error};
      library.artifact = artifact.value;
    }
    if (downloads.contains("classifiers")) {
      if (!downloads.value("classifiers").isObject() ||
          downloads.value("classifiers").toObject().size() > 128)
        return {{}, Error("versions.download")};
      const auto classifiers = downloads.value("classifiers").toObject();
      for (auto it = classifiers.begin(); it != classifiers.end(); ++it) {
        if (!NativeClassifier(it.key()) || it.key().contains("${"))
          return {{}, Error("versions.library.natives")};
        auto classified = library.coordinate;
        classified.classifier = it.key();
        auto artifact = Download(it.value(), classified.RelativePath(), limits);
        if (!artifact) return {{}, artifact.error};
        library.classifiers.insert(it.key(), artifact.value);
      }
    }
    for (auto it = downloads.begin(); it != downloads.end(); ++it)
      if (it.key() != "artifact" && it.key() != "classifiers")
        return {{}, Error("versions.download")};
    if (!library.artifact && library.classifiers.isEmpty())
      return {{}, Error("versions.download")};
  } else {
    QUrl repository("https://libraries.minecraft.net/");
    if (object.contains("url") &&
        (!object.value("url").isString() ||
         !DownloadUrl(object.value("url").toString(), &repository)))
      return {{}, Error("versions.download")};
    if (!repository.path().endsWith('/'))
      return {{}, Error("versions.download")};
    QByteArray checksum;
    if (object.contains("checksums")) {
      if (!object.value("checksums").isArray() ||
          object.value("checksums").toArray().isEmpty() ||
          object.value("checksums").toArray().size() > 128)
        return {{}, Error("versions.download")};
      for (const auto& hash : object.value("checksums").toArray()) {
        if (!hash.isString() || !Sha1(hash.toString().toLatin1()))
          return {{}, Error("versions.download")};
        if (checksum.isEmpty()) checksum = hash.toString().toLatin1().toLower();
      }
    }
    auto derived = [&](const MavenCoordinate& c, const QByteArray& digest) {
      const QString path = c.RelativePath();
      return MetadataDownload{repository.resolved(QUrl(path)), path, digest, -1,
                              true};
    };
    if (library.natives.isEmpty())
      library.artifact = derived(library.coordinate, checksum);
    // Both widths are explicit candidates. Selection is later environment-only.
    for (const auto& classifier : library.natives) {
      for (const auto& bits : {"32", "64"}) {
        auto native = library.coordinate;
        native.classifier = classifier;
        native.classifier.replace("${arch}", bits);
        if (!SafeMetadataPath(native.RelativePath()))
          return {{}, Error("versions.path")};
        library.classifiers.insert(native.classifier, derived(native, {}));
      }
    }
  }
  // Validate optional repository/checksum fields even if downloads supersede
  // them; a malformed dormant field must not become active after a merge.
  if (object.contains("url")) {
    QUrl ignored;
    if (!object.value("url").isString() ||
        !DownloadUrl(object.value("url").toString(), &ignored))
      return {{}, Error("versions.download")};
  }
  return {library, {}};
}
VersionResult<VersionData> ReadVersion(const QJsonObject& object, bool partial,
                                       const MetadataLimits& limits) {
  VersionData data;
  if (!object.value("id").isString() ||
      !VersionIdentifier(object.value("id").toString()))
    return {{}, Error("versions.identity")};
  data.id = object.value("id").toString();
  data.client_id = data.id;
  if (object.contains("inheritsFrom") &&
      (!object.value("inheritsFrom").isString() ||
       !VersionIdentifier(object.value("inheritsFrom").toString())))
    return {{}, Error("versions.inheritance")};
  if (object.contains("type") || !partial) {
    if (!object.value("type").isString() ||
        !VersionType(object.value("type").toString()))
      return {{}, Error("versions.type")};
    data.type = object.value("type").toString();
  }
  if (object.contains("mainClass") || !partial) {
    static const QRegularExpression main_class(
        R"(\A[A-Za-z_$][A-Za-z0-9_$]*(?:\.[A-Za-z_$][A-Za-z0-9_$]*)*\z)");
    if (!object.value("mainClass").isString() ||
        !SingleLineText(object.value("mainClass").toString(), 512) ||
        !main_class.match(object.value("mainClass").toString()).hasMatch())
      return {{}, Error("versions.main_class")};
    data.main_class = object.value("mainClass").toString();
  }
  if (object.contains("javaVersion")) {
    if (!object.value("javaVersion").isObject())
      return {{}, Error("versions.java")};
    const auto java = object.value("javaVersion").toObject();
    qint64 major = 0;
    if (!Integer(java.value("majorVersion"), 255, &major) || major < 1 ||
        (java.contains("component") &&
         (!java.value("component").isString() ||
          !Identifier(java.value("component").toString()))))
      return {{}, Error("versions.java")};
    data.java_major = int(major);
    data.java_component = java.value("component").toString();
  }
  if (object.contains("assets")) {
    if (!object.value("assets").isString() ||
        !Identifier(object.value("assets").toString()))
      return {{}, Error("versions.asset_index")};
    data.assets = object.value("assets").toString();
  }
  if (object.contains("assetIndex") || !partial) {
    auto index = AssetReference(object.value("assetIndex"), limits);
    if (!index) return {{}, index.error};
    data.asset_index = index.value;
  }
  if (object.contains("logging")) {
    auto logging = ParseLoggingClient(object.value("logging"), limits);
    if (!logging) return {{}, logging.error};
    data.logging_client = logging.value;
  }
  if (object.contains("downloads")) {
    if (!object.value("downloads").isObject())
      return {{}, Error("versions.download")};
    const auto downloads = object.value("downloads").toObject();
    for (auto it = downloads.begin(); it != downloads.end(); ++it) {
      auto download = Download(
          it.value(),
          "versions/" + data.id + '/' + data.id + '-' + it.key() + ".jar",
          limits);
      if (!Identifier(it.key()) || !download)
        return {{}, Error("versions.download")};
      if (it.key() == "client") {
        data.client = download.value;
        // Caller controls the client destination, never a metadata path alias.
        data.client.path = "versions/" + data.id + '/' + data.id + ".jar";
      }
    }
  }
  if (!partial && data.client.url.isEmpty())
    return {{}, Error("versions.client")};
  PathRegistry paths;
  QMap<QString, QString> owners;
  QMap<QString, MetadataDownload> seen_downloads;
  auto register_download = [&](const VersionLibrary& library,
                               const MetadataDownload& download,
                               const QString& role) {
    const QString path = "libraries/" + download.path;
    const QString owner = library.coordinate.RelativePath() + ':' + role;
    const bool duplicate = owners.contains(path);
    if (!paths.Add(path, duplicate)) return false;
    if (duplicate) {
      const auto& previous = seen_downloads[path];
      if (owners[path] != owner || previous.url != download.url ||
          previous.sha1 != download.sha1 || previous.size != download.size)
        return false;
    }
    owners.insert(path, owner);
    seen_downloads.insert(path, download);
    return true;
  };
  if (object.contains("libraries")) {
    if (!object.value("libraries").isArray() ||
        object.value("libraries").toArray().size() > limits.max_libraries)
      return {{}, Error("versions.library")};
    for (const auto& value : object.value("libraries").toArray()) {
      auto library = Library(value, limits);
      if (!library) return {{}, library.error};
      if (library.value.artifact &&
          !register_download(library.value, *library.value.artifact,
                             "artifact"))
        return {{}, Error("versions.path_collision")};
      for (auto it = library.value.classifiers.cbegin();
           it != library.value.classifiers.cend(); ++it)
        if (!register_download(library.value, it.value(), it.key()))
          return {{}, Error("versions.path_collision")};
      data.libraries.append(library.value);
    }
  }
  if (object.contains("minecraftArguments")) {
    if (!object.value("minecraftArguments").isString())
      return {{}, Error("versions.arguments")};
    auto tokens = TokenizeLegacyArguments(
        object.value("minecraftArguments").toString(), limits);
    if (!tokens) return {{}, tokens.error};
    data.legacy_game_arguments = tokens.value;
  }
  if (object.contains("arguments")) {
    if (!object.value("arguments").isObject())
      return {{}, Error("versions.arguments")};
    data.modern_arguments = true;
    const auto arguments = object.value("arguments").toObject();
    for (auto it = arguments.begin(); it != arguments.end(); ++it)
      if (!QStringList{"jvm", "game", "default-user-jvm"}.contains(it.key()))
        return {{}, Error("versions.arguments")};
    auto jvm = ParseArgumentArray(arguments.value("jvm"), limits);
    auto game = ParseArgumentArray(arguments.value("game"), limits);
    auto defaults =
        ParseArgumentArray(arguments.value("default-user-jvm"), limits);
    if (!jvm) return {{}, jvm.error};
    if (!game) return {{}, game.error};
    if (!defaults) return {{}, defaults.error};
    data.jvm_arguments = jvm.value;
    data.game_arguments = game.value;
    data.default_user_jvm = defaults.value;
    if (!arguments.contains("game") && !partial &&
        data.legacy_game_arguments.isEmpty())
      return {{}, Error("versions.arguments")};
  } else if (!partial && !object.contains("minecraftArguments")) {
    return {{}, Error("versions.arguments")};
  }
  for (const auto& key : {"time", "releaseTime"})
    if (object.contains(key) && !Date(object.value(key)).isValid())
      return {{}, Error("versions.date")};
  return {data, {}};
}
QJsonArray MergeLibraries(const QJsonArray& base, const QJsonArray& patch) {
  if (base.isEmpty()) return patch;
  QMap<QString, QJsonArray> groups;
  QStringList order;
  for (const auto& value : patch) {
    const QString key =
        ParseMavenCoordinate(value.toObject().value("name").toString())
            .value.MergeKey();
    if (!groups.contains(key)) order.append(key);
    groups[key].append(value);
  }
  QSet<QString> replaced;
  QJsonArray output;
  for (const auto& value : base) {
    const QString key =
        ParseMavenCoordinate(value.toObject().value("name").toString())
            .value.MergeKey();
    if (!groups.contains(key))
      output.append(value);
    else if (!replaced.contains(key)) {
      for (const auto& entry : groups[key]) output.append(entry);
      replaced.insert(key);
    }
  }
  for (const auto& key : order)
    if (!replaced.contains(key))
      for (const auto& value : groups[key]) output.append(value);
  return output;
}
QJsonObject Merge(const QJsonObject& base, const QJsonObject& patch) {
  QJsonObject output = base;
  for (auto it = patch.begin(); it != patch.end(); ++it) {
    if (it.key() == "inheritsFrom") continue;
    if (it.key() == "libraries") {
      output.insert(it.key(), MergeLibraries(base.value(it.key()).toArray(),
                                             it.value().toArray()));
    } else if (it.key() == "arguments") {
      QJsonObject arguments = base.value("arguments").toObject();
      const auto updates = it.value().toObject();
      for (auto item = updates.begin(); item != updates.end(); ++item) {
        if (item.key() == "default-user-jvm") {
          arguments.insert(item.key(), item.value());
        } else {
          QJsonArray array = arguments.value(item.key()).toArray();
          for (const auto& entry : item.value().toArray()) array.append(entry);
          arguments.insert(item.key(), array);
        }
      }
      output.insert(it.key(), arguments);
    } else if (it.key() == "downloads" || it.key() == "javaVersion") {
      QJsonObject fields = base.value(it.key()).toObject();
      const auto updates = it.value().toObject();
      for (auto item = updates.begin(); item != updates.end(); ++item)
        fields.insert(item.key(), item.value());
      output.insert(it.key(), fields);
    } else {
      output.insert(it.key(), it.value());
    }
  }
  output.remove("inheritsFrom");
  return output;
}
}  // namespace
VersionResult<VersionCatalogue> MetadataParser::ParseCatalogue(
    const QByteArray& bytes, MetadataLimits limits) {
  auto json = ReadJson(bytes, limits);
  if (!json) return {{}, json.error};
  const auto object = json.value;
  if (!object.value("latest").isObject() ||
      !object.value("versions").isArray() ||
      object.value("versions").toArray().isEmpty() ||
      object.value("versions").toArray().size() > limits.max_catalogue_entries)
    return {{}, Error("versions.catalogue")};
  VersionCatalogue catalogue;
  const auto latest = object.value("latest").toObject();
  if (!latest.value("release").isString() ||
      !latest.value("snapshot").isString())
    return {{}, Error("versions.catalogue")};
  catalogue.latest_release = latest.value("release").toString();
  catalogue.latest_snapshot = latest.value("snapshot").toString();
  QSet<QString> ids, folded;
  bool release_found = false;
  for (const auto& value : object.value("versions").toArray()) {
    if (!value.isObject()) return {{}, Error("versions.catalogue")};
    const auto entry = value.toObject();
    CatalogueEntry version;
    version.id = entry.value("id").toString();
    version.type = entry.value("type").toString();
    version.sha1 = entry.value("sha1").toString().toLatin1().toLower();
    version.time = Date(entry.value("time"));
    version.release_time = Date(entry.value("releaseTime"));
    if (!entry.value("id").isString() || !VersionIdentifier(version.id) ||
        !VersionType(version.type) || !entry.value("url").isString() ||
        !DownloadUrl(entry.value("url").toString(), &version.url) ||
        !Sha1(version.sha1) || !version.time.isValid() ||
        !version.release_time.isValid() || ids.contains(version.id) ||
        folded.contains(version.id.toCaseFolded()))
      return {{}, Error("versions.catalogue")};
    ids.insert(version.id);
    folded.insert(version.id.toCaseFolded());
    release_found |=
        version.id == catalogue.latest_release && version.type == "release";
    catalogue.entries.append(version);
  }
  if (!release_found || !ids.contains(catalogue.latest_snapshot))
    return {{}, Error("versions.catalogue")};
  return {catalogue, {}};
}
VersionResult<VerifiedVersionJson> MetadataParser::ParseVerifiedVersion(
    const QByteArray& bytes, const QString& expected_id,
    const QByteArray& expected_sha1, MetadataLimits limits) {
  if (!ValidLimits(limits) || bytes.size() > limits.max_json_bytes)
    return {{}, Error("versions.bounds")};
  if (!VersionIdentifier(expected_id) || !Sha1(expected_sha1) ||
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex() !=
          expected_sha1.toLower())
    return {{}, Error("versions.checksum")};
  auto json = ReadJson(bytes, limits);
  if (!json) return {{}, json.error};
  if (json.value.value("id").toString() != expected_id)
    return {{}, Error("versions.identity")};
  auto data =
      ReadVersion(json.value, json.value.contains("inheritsFrom"), limits);
  if (!data) return {{}, data.error};
  VerifiedVersionJson result;
  result.object_ = json.value;
  result.valid_ = true;
  return {result, {}};
}
VersionResult<VersionMetadata> MetadataParser::Resolve(
    const QString& id, const QMap<QString, VerifiedVersionJson>& documents,
    MetadataLimits limits) {
  if (!ValidLimits(limits) || !VersionIdentifier(id) ||
      documents.size() > limits.max_catalogue_entries)
    return {{}, Error("versions.bounds")};
  QList<const VerifiedVersionJson*> chain;
  QSet<QString> visited;
  QString current = id;
  while (!current.isEmpty()) {
    if (visited.contains(current))
      return {{}, Error("versions.inheritance.cycle")};
    if (chain.size() >= limits.max_inheritance_depth)
      return {{}, Error("versions.inheritance.depth")};
    visited.insert(current);
    const auto document = documents.constFind(current);
    if (document == documents.cend() || !document.value().valid_ ||
        document.value().id() != current)
      return {{}, Error("versions.inheritance.missing")};
    // Respect the current (possibly stricter) limits, not just parse-time ones.
    auto validated =
        ReadVersion(document.value().object_,
                    !document.value().inherits_from().isEmpty(), limits);
    if (!validated) return {{}, validated.error};
    chain.append(&document.value());
    current = document.value().inherits_from();
  }
  QJsonObject merged;
  QString client_id;
  for (auto it = chain.crbegin(); it != chain.crend(); ++it) {
    const auto& patch = (*it)->object_;
    if (patch.value("downloads").toObject().contains("client"))
      client_id = (*it)->id();
    merged = Merge(merged, patch);
    // Bound intermediate growth before the next merge; no explosive arrays.
    auto data = ReadVersion(merged, true, limits);
    if (!data) return {{}, data.error};
  }
  auto data = ReadVersion(merged, false, limits);
  if (!data) return {{}, data.error};
  VersionMetadata result;
  result.data_ = data.value;
  result.data_.client_id = client_id;
  result.data_.client.path = "versions/" + client_id + '/' + client_id + ".jar";
  result.valid_ = true;
  return {result, {}};
}
VersionResult<AssetIndexMetadata> MetadataParser::ParseAssetIndex(
    const QByteArray& bytes, const AssetIndexReference& reference,
    MetadataLimits limits) {
  QUrl checked;
  if (!ValidLimits(limits) || bytes.size() > limits.max_json_bytes)
    return {{}, Error("versions.bounds")};
  if (!Identifier(reference.id) || !Sha1(reference.download.sha1) ||
      reference.download.size != bytes.size() ||
      !DownloadUrl(reference.download.url.toString(), &checked) ||
      reference.download.path != "assets/indexes/" + reference.id + ".json" ||
      reference.total_size < -1 ||
      reference.total_size > limits.max_total_asset_bytes ||
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex() !=
          reference.download.sha1.toLower())
    return {{}, Error("versions.checksum")};
  auto json = ReadJson(bytes, limits);
  if (!json) return {{}, json.error};
  const auto object = json.value;
  if (!object.value("objects").isObject() ||
      object.value("objects").toObject().size() > limits.max_assets)
    return {{}, Error("versions.asset_index")};
  for (const auto& key : {"virtual", "map_to_resources"})
    if (object.contains(key) && !object.value(key).isBool())
      return {{}, Error("versions.asset_index")};
  AssetIndexMetadata index;
  index.id_ = reference.id;
  index.source_sha1_ = reference.download.sha1.toLower();
  index.virtual_ = object.value("virtual").toBool();
  index.map_to_resources_ = object.value("map_to_resources").toBool();
  PathRegistry names;
  QMap<QByteArray, qint64> hashes;
  qint64 total = 0;
  const auto objects = object.value("objects").toObject();
  for (auto it = objects.begin(); it != objects.end(); ++it) {
    if (!names.Add(it.key()) || !it.value().isObject())
      return {{}, Error("versions.asset_name")};
    const auto asset = it.value().toObject();
    AssetObject entry;
    entry.logical_name = it.key();
    entry.sha1 = asset.value("hash").toString().toLatin1().toLower();
    if (!asset.value("hash").isString() || !Sha1(entry.sha1) ||
        !Integer(asset.value("size"), limits.max_artifact_bytes, &entry.size) ||
        entry.size > limits.max_total_asset_bytes - total ||
        (hashes.contains(entry.sha1) && hashes.value(entry.sha1) != entry.size))
      return {{}, Error("versions.asset_object")};
    total += entry.size;
    hashes.insert(entry.sha1, entry.size);
    index.objects_.append(entry);  // QJsonObject sorts keys, deterministic.
  }
  index.valid_ = true;
  return {index, {}};
}
}  // namespace narcissus::qt
