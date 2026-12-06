// SPDX-License-Identifier: GPL-3.0-only
#include "qt/minecraft/minecraft_install.h"

#include <archive.h>
#include <archive_entry.h>

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <array>
#include <atomic>
#include <thread>
#include <vector>

#include "qt/storage/atomic_publish.h"
#include "qt/storage/profile_paths.h"
#include "qt/versions/metadata_validation.h"
namespace narcissus::qt {
namespace {
constexpr qint64 kJsonLimit = 16 * 1024 * 1024;
constexpr char kOwner[] = "narcissus-minecraft-v1";
constexpr char kManifestUrl[] =
    "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";
domain::Error Failure(
    const char* code,
    const char* message = "Minecraft installation data is invalid.") {
  return MakeError(code, message);
}
QByteArray Hash(
    const QByteArray& bytes,
    QCryptographicHash::Algorithm algorithm = QCryptographicHash::Sha1) {
  return QCryptographicHash::hash(bytes, algorithm).toHex();
}
QString ProfileId(const QString& profile) {
  return QString::fromLatin1(
      Hash(QDir::cleanPath(profile).toCaseFolded().toUtf8(),
           QCryptographicHash::Sha256));
}
bool Uuid(const QString& id) {
  static const QRegularExpression re(
      "\\A[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\\z");
  return re.match(id).hasMatch() && !QUuid(id).isNull();
}
QString Inside(const QString& root, const QString& relative) {
  if (!IsSafeStoragePath(root) || !SafeMetadataPath(relative)) return {};
  const QString result = QDir(root).filePath(relative);
  return IsSafeStoragePath(result) ? result : QString();
}
VersionResult<QByteArray> Read(const QString& path, qint64 limit = kJsonLimit) {
  QFile file(path);
  if (!IsSafeStoragePath(path) || !QFileInfo(path).isFile() ||
      !file.open(QIODevice::ReadOnly) || file.size() > limit)
    return {{},
            Failure("minecraft.read", "Cannot read owned Minecraft files.")};
  const auto bytes = file.read(limit + 1);
  if (bytes.size() > limit || file.error() != QFileDevice::NoError)
    return {{}, Failure("minecraft.read")};
  return {bytes, {}};
}
domain::Error Write(const QString& path, const QByteArray& bytes) {
  if (!IsSafeStoragePath(path) ||
      !QDir().mkpath(QFileInfo(path).absolutePath()))
    return Failure("minecraft.path");
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    return Failure("minecraft.write", "Cannot save owned Minecraft files.");
  return {};
}
domain::Error Copy(const QString& from, const QString& to,
                   TaskContext& context) {
  if (auto error = context.Checkpoint()) return error;
  if (!IsSafeStoragePath(from) || !IsSafeStoragePath(to) ||
      QFileInfo::exists(to) || !QDir().mkpath(QFileInfo(to).absolutePath()) ||
      !QFile::copy(from, to))
    return Failure("minecraft.copy",
                   "Cannot project a verified Minecraft file.");
  return {};
}
VersionResult<QString> OwnedRoot(const QString& game_root, bool create) {
  const QString root = Inside(game_root, ".narcissus"),
                marker = Inside(root, "owner.json");
  if (root.isEmpty() || marker.isEmpty())
    return {{}, Failure("minecraft.path")};
  if (!QFileInfo::exists(root) && create) {
    if (!QDir().mkpath(root)) return {{}, Failure("minecraft.path")};
    // NewOnly refuses races or adoption of another application's directory.
    QFile file(marker);
    const QByteArray bytes = QJsonDocument(QJsonObject{{"owner", kOwner}})
                                 .toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        file.write(bytes) != bytes.size() || !file.flush())
      return {{}, Failure("minecraft.owner")};
  }
  auto bytes = Read(marker, 4096);
  if (!bytes ||
      QJsonDocument::fromJson(bytes.value).object().value("owner") != kOwner)
    return {
        {},
        Failure("minecraft.owner",
                "The game directory contains unowned installation storage.")};
  return {root, {}};
}
// One selection per origin/mirror class, never one probe per asset. All entries
// are resolved before parallel downloads; this object is worker-owned.
class OperationIo {
 public:
  OperationIo(MinecraftIo io, TaskContext& context)
      : io_(std::move(io)), context_(context) {
    counter.aggregate = std::make_shared<NetworkAggregate>();
  }
  QUrl Transport(const QUrl& url) const {
    if (io_.http.allow_loopback_http_for_tests &&
        !io_.fixture_origin.isEmpty() &&
        HttpClient::AllowedUrl(io_.fixture_origin, io_.http) &&
        io_.fixture_origin.scheme() == "http") {
      QUrl result = io_.fixture_origin;
      result.setPath(url.path());
      return result;
    }
    return url;
  }
  VersionResult<QByteArray> Get(const QUrl& url, qint64 limit) {
    QByteArray body;
    auto result = HttpClient(io_.http).Get(
        Transport(url), context_, counter, limit, {}, {},
        [&](const QByteArray& chunk) -> domain::Error {
          if (body.size() > limit - chunk.size())
            return Failure("minecraft.bounds");
          body += chunk;
          return {};
        });
    return {body, result.error};
  }
  VersionResult<qint64> Size(const QUrl& url) {
    qint64 size = -1;
    const auto result = HttpClient(io_.http).Get(
        Transport(url), context_, counter, 4LL * 1024 * 1024 * 1024,
        {{"Range", "bytes=0-0"}},
        [&](const HttpHeaders& headers) -> domain::Error {
          static const QRegularExpression decimal("\\A[0-9]{1,12}\\z");
          if (headers.status == 206) {
            static const QRegularExpression range(
                "\\Abytes 0-0/([0-9]{1,12})\\z");
            const auto match = range.match(
                QString::fromLatin1(headers.fields.value("content-range")));
            if (match.hasMatch()) size = match.captured(1).toLongLong();
            const auto length = headers.fields.value("content-length");
            if (!length.isEmpty() && length != "1") size = -1;
          } else if (headers.status == 200) {
            const auto length =
                QString::fromLatin1(headers.fields.value("content-length"));
            if (decimal.match(length).hasMatch()) size = length.toLongLong();
          }
          if (size <= 0 || size > 4LL * 1024 * 1024 * 1024)
            return Failure(
                "minecraft.integrity_size",
                "The legacy Maven source did not provide a verifiable size.");
          return {};
        },
        [](const QByteArray&) { return Failure("minecraft.size.probed"); });
    if (result.error && result.error.code != "minecraft.size.probed")
      return {{}, result.error};
    if (size <= 0) return {{}, Failure("minecraft.integrity_size")};
    return {size, {}};
  }
  SourceSelection Sources(const QUrl& url) {
    if (!io_.fixture_origin.isEmpty()) return {{{Transport(url), 0}}, {}, {}};
    const bool mapped = !SourceSelector::KnownMirror(url).isEmpty();
    if (!mapped)
      return {{{url, 0}}, {}, {}};  // Mirror cannot invent unmapped URLs.
    const QString key = url.host();
    if (!selections_.contains(key))
      selections_.insert(key, SourceSelector::Select(url, io_.source, context_,
                                                     counter, io_.http));
    auto result = selections_.value(key);
    for (auto& source : result.sources) {
      source.url = source.url.host() == url.host()
                       ? url
                       : SourceSelector::KnownMirror(url);
    }
    return result;
  }
  MinecraftIo io_;
  TaskContext& context_;
  NetworkCounter counter;

 private:
  QMap<QString, SourceSelection> selections_;
};
QString CachePath(const QString& root, const QByteArray& hash) {
  if (!versions_internal::Sha1(hash)) return {};
  return Inside(root, "cache/sha1/" + QString::fromLatin1(hash.left(2)) + '/' +
                          QString::fromLatin1(hash));
}
VersionResult<QByteArray> VerifiedJson(OperationIo& io, const QString& root,
                                       const QUrl& url, const QByteArray& sha1,
                                       qint64 size = -1) {
  const QString path = CachePath(root, sha1);
  DownloadSpec spec{
      .url = io.Transport(url),
      .destination = path,
      .integrity = {.size = size, .sha1 = sha1, .sha256 = {}, .sha512 = {}},
      .max_bytes = kJsonLimit};
  auto downloaded =
      DownloadService(io.io_.http).Run(spec, io.context_, io.counter);
  if (downloaded.error) return {{}, downloaded.error};
  return Read(path);
}
struct NativeDigest {
  QByteArray sha1;
  qint64 size = 0;
  bool operator==(const NativeDigest&) const = default;
};
using NativeInventory = QMap<QString, NativeDigest>;
VersionResult<NativeInventory> ExpectedNatives(const ArtifactPlan& plan,
                                               const QString& dir,
                                               TaskContext& context) {
  NativeInventory expected;
  versions_internal::PathRegistry paths;
  const ArchiveBudget budget;
  qint64 aggregate = 0;
  int aggregate_entries = 0;
  bool requires_natives = false;
  // Read-only archive walk. No temporary extraction, file adoption or cleanup.
  // The manifest supplies neither expected names nor expected native digests.
  for (const auto& artifact : plan.artifacts) {
    if (artifact.native_handling != NativeHandling::kExtractLegacy) continue;
    requires_natives = true;
    const QString jar = Inside(dir, "files/" + artifact.relative_path);
    const FileIntegrity integrity{artifact.size, artifact.sha1, {}, {}};
    if (auto error = DownloadService::ValidateFile(jar, integrity, context))
      return {{}, error};
    if (artifact.size <= 0 || artifact.size > budget.max_archive_bytes)
      return {{}, Failure("minecraft.natives")};
    using Reader =
        std::unique_ptr<struct archive, decltype(&archive_read_free)>;
    Reader reader(archive_read_new(), archive_read_free);
    if (!reader) return {{}, Failure("minecraft.natives")};
    archive_read_support_filter_none(reader.get());
    archive_read_support_format_zip(reader.get());
#ifdef Q_OS_WIN
    const int opened = archive_read_open_filename_w(
        reader.get(), reinterpret_cast<const wchar_t*>(jar.utf16()), 64 * 1024);
#else
    const int opened = archive_read_open_filename(
        reader.get(), QFile::encodeName(jar).constData(), 64 * 1024);
#endif
    if (opened != ARCHIVE_OK) return {{}, Failure("minecraft.natives")};
    struct archive_entry* entry = nullptr;
    int status = ARCHIVE_OK;
    int entries = 0;
    qint64 total = 0;
    std::array<char, 64 * 1024> buffer{};
    while ((status = archive_read_next_header(reader.get(), &entry)) ==
           ARCHIVE_OK) {
      if (auto error = context.Checkpoint()) return {{}, error};
      if (++entries > budget.max_entries ||
          ++aggregate_entries > budget.max_entries)
        return {{}, Failure("minecraft.bounds")};
      const char* raw = archive_entry_pathname_utf8(entry);
      if (!raw) raw = archive_entry_pathname(entry);
      const QString name = raw ? QString::fromUtf8(raw) : QString();
      const auto type = archive_entry_filetype(entry);
      if (!SafeArchive::SafeEntryName(name) ||
          name.count('/') > budget.max_depth || archive_entry_symlink(entry) ||
          archive_entry_hardlink(entry) || archive_entry_is_encrypted(entry) ||
          (type != AE_IFREG && type != AE_IFDIR))
        return {{}, Failure("minecraft.natives")};
      if (type == AE_IFDIR) continue;
      const qint64 declared = archive_entry_size(entry);
      if (declared < 0 || declared > budget.max_file_bytes)
        return {{}, Failure("minecraft.bounds")};
      bool excluded = false;
      for (const auto& prefix : artifact.extract_excludes)
        excluded |= name.startsWith(prefix, Qt::CaseInsensitive);
      if (!excluded && !paths.Add(name))
        return {{}, Failure("minecraft.native_collision")};
      QCryptographicHash hash(QCryptographicHash::Sha1);
      qint64 decoded = 0;
      for (;;) {
        if (auto error = context.Checkpoint()) return {{}, error};
        const la_ssize_t size =
            archive_read_data(reader.get(), buffer.data(), buffer.size());
        if (size < 0) return {{}, Failure("minecraft.natives")};
        if (!size) break;
        if (decoded > declared - size ||
            total > budget.max_total_bytes - size ||
            aggregate > budget.max_total_bytes - size ||
            total + size > artifact.size * budget.max_expansion_ratio)
          return {{}, Failure("minecraft.bounds")};
        hash.addData(QByteArrayView(buffer.data(), size));
        decoded += size;
        total += size;
        aggregate += size;
      }
      if (decoded != declared) return {{}, Failure("minecraft.natives")};
      if (!excluded) expected.insert(name, {hash.result().toHex(), decoded});
    }
    if (status != ARCHIVE_EOF || entries == 0 ||
        archive_read_close(reader.get()) != ARCHIVE_OK)
      return {{}, Failure("minecraft.natives")};
    // Never trust an archive that changed while its inventory was being read.
    if (auto error = DownloadService::ValidateFile(jar, integrity, context))
      return {{}, error};
  }
  if (requires_natives && expected.isEmpty())
    return {{}, Failure("minecraft.natives")};
  return {expected, {}};
}
domain::Error ValidateNatives(const ArtifactPlan& plan, const QString& dir,
                              const QJsonValue& inventory,
                              TaskContext& context) {
  auto expected = ExpectedNatives(plan, dir, context);
  if (!expected) return expected.error;
  if (!inventory.isArray()) return Failure("minecraft.natives");
  const auto records = inventory.toArray();
  if (records.size() != expected.value.size())
    return Failure("minecraft.natives");
  NativeInventory declared;
  versions_internal::PathRegistry manifest_paths;
  for (const auto& record : records) {
    const auto object = record.toObject();
    const QString name = object.value("path").toString();
    const auto hash = object.value("sha1").toString().toLatin1();
    qint64 size = 0;
    if (!record.isObject() || object.size() != 3 || !manifest_paths.Add(name) ||
        !versions_internal::Sha1(hash) ||
        !versions_internal::Integer(object.value("size"), 512LL * 1024 * 1024,
                                    &size))
      return Failure("minecraft.natives");
    declared.insert(name, {hash, size});
  }
  // Exact, case-sensitive names AND digests/sizes, independent of the manifest.
  if (declared != expected.value) return Failure("minecraft.natives");
  const QString root = Inside(dir, "natives");
  if (!IsSafeStoragePath(root) || !QFileInfo(root).isDir())
    return Failure("minecraft.natives");
  QSet<QString> directories;
  for (auto it = expected.value.cbegin(); it != expected.value.cend(); ++it) {
    const auto parts = it.key().split('/');
    QString prefix;
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
      prefix = prefix.isEmpty() ? parts[i] : prefix + '/' + parts[i];
      directories.insert(prefix);
    }
  }
  QSet<QString> seen;
  QDirIterator files(
      root,
      QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
      QDirIterator::Subdirectories);
  int entries = 0;
  while (files.hasNext()) {
    if (auto error = context.Checkpoint()) return error;
    files.next();
    const QString path = files.filePath();
    const QString name = QDir(root).relativeFilePath(path);
    if (++entries > 100000 || !IsSafeStoragePath(path) ||
        !SafeMetadataPath(name))
      return Failure("minecraft.natives");
    if (files.fileInfo().isDir()) {
      if (!directories.contains(name)) return Failure("minecraft.natives");
    } else {
      if (!files.fileInfo().isFile() || !expected.value.contains(name) ||
          seen.contains(name))
        return Failure("minecraft.natives");
      seen.insert(name);
      const auto digest = expected.value.value(name);
      if (auto error = DownloadService::ValidateFile(
              path, {digest.size, digest.sha1, {}, {}}, context))
        return error;
    }
  }
  if (seen.size() != expected.value.size()) return Failure("minecraft.natives");
  return {};
}
struct Loaded {
  MinecraftInstalled installed;
  VersionMetadata metadata;
  ArtifactPlan plan;
  QJsonObject manifest;
  QString directory;
};
VersionResult<Loaded> Load(const QString& profile, const QString& game_root,
                           const QString& id, TaskContext& context) {
  if (!IsSafeStoragePath(profile) || !Uuid(id))
    return {{}, Failure("minecraft.path")};
  auto owned = OwnedRoot(game_root, false);
  if (!owned) return {{}, owned.error};
  const QString dir = Inside(owned.value, "instances/" + id);
  auto bytes = Read(Inside(dir, "ready.json"));
  if (!bytes) return {{}, bytes.error};
  auto parsed = versions_internal::ReadJson(bytes.value, {});
  if (!parsed) return {{}, parsed.error};
  const auto m = parsed.value;
  if (m.value("schema").toInt() != 1 || m.value("owner") != kOwner ||
      m.value("profileId") != ProfileId(profile) || m.value("id") != id ||
      m.value("layout") != "isolated-v1")
    return {{}, Failure("minecraft.manifest")};
  auto catalogue_bytes = Read(Inside(dir, "metadata/catalogue.json"));
  if (!catalogue_bytes ||
      Hash(catalogue_bytes.value, QCryptographicHash::Sha256) !=
          m.value("catalogueSha256").toString().toLatin1())
    return {{}, Failure("minecraft.metadata")};
  auto catalogue = MetadataParser::ParseCatalogue(catalogue_bytes.value);
  if (!catalogue) return {{}, catalogue.error};
  QMap<QString, CatalogueEntry> entries;
  for (const auto& e : catalogue.value.entries) entries.insert(e.id, e);
  QMap<QString, VerifiedVersionJson> docs;
  QString current = m.value("version").toString();
  for (int depth = 0; !current.isEmpty(); ++depth) {
    if (auto error = context.Checkpoint()) return {{}, error};
    if (depth >= 16 || docs.contains(current) || !entries.contains(current))
      return {{}, Failure("minecraft.parents")};
    auto json = Read(Inside(dir, "metadata/" + current + ".json"));
    if (!json) return {{}, json.error};
    auto doc = MetadataParser::ParseVerifiedVersion(json.value, current,
                                                    entries[current].sha1);
    if (!doc) return {{}, doc.error};
    docs.insert(current, doc.value);
    current = doc.value.inherits_from();
  }
  auto metadata = MetadataParser::Resolve(m.value("version").toString(), docs);
  if (!metadata) return {{}, metadata.error};
  auto index_bytes =
      Read(Inside(dir, "files/assets/indexes/" +
                           metadata.value.data().asset_index.id + ".json"));
  if (!index_bytes) return {{}, index_bytes.error};
  auto index = MetadataParser::ParseAssetIndex(
      index_bytes.value, metadata.value.data().asset_index);
  if (!index) return {{}, index.error};
  auto plan = ArtifactPlanner::WithAssets(metadata.value, {}, index.value);
  if (!plan) return {{}, plan.error};
  const auto stored = m.value("artifacts").toArray();
  if (stored.size() != plan.value.artifacts.size())
    return {{}, Failure("minecraft.manifest")};
  for (qsizetype i = 0; i < stored.size(); ++i) {
    auto& a = plan.value.artifacts[i];
    const auto record = stored[i].toObject();
    const auto hash = record.value("sha1").toString().toLatin1();
    const auto size = record.value("size").toInteger(-1);
    if (record.value("path") != a.relative_path ||
        !versions_internal::Sha1(hash) || size < 0 ||
        size > 4LL * 1024 * 1024 * 1024 ||
        (!a.sha1.isEmpty() && a.sha1 != hash) ||
        (a.size >= 0 && a.size != size))
      return {{}, Failure("minecraft.manifest")};
    // Missing-integrity artifacts must have a saved strict official TLS .sha1
    // response, not just a digest invented by the ready manifest.
    if (a.requires_integrity_resolution) {
      const auto sidecar = Read(
          Inside(dir, "metadata/integrity/" + QString::number(i) + ".sha1"),
          512);
      if (!sidecar) return {{}, sidecar.error};
      const auto digest = MinecraftInstall::ParseMavenSha1(sidecar.value);
      if (!digest || digest.value != hash ||
          record.value("integrityUrl") != a.url.toString() + ".sha1")
        return {{}, Failure("minecraft.integrity")};
    }
    a.sha1 = hash;
    a.size = size;
    if (a.kind != ArtifactKind::kAsset) {
      auto error = DownloadService::ValidateFile(
          Inside(dir, "files/" + a.relative_path),
          {.size = size, .sha1 = hash, .sha256 = {}, .sha512 = {}}, context);
      if (error) return {{}, error};
    }
  }
  if (auto error =
          ValidateNatives(plan.value, dir, m.value("natives"), context))
    return {{}, error};
  MinecraftInstalled installed{
      {id.toStdString(), m.value("name").toString().toStdString(),
       metadata.value.data().id.toStdString(), dir.toStdString(),
       m.value("createdAt").toInteger()},
      m.value("player").toString()};
  if (!ValidInstance(installed.instance) ||
      !MinecraftOfflineIdentity(installed.player) ||
      m.value("javaMajor").toInt() != metadata.value.data().java_major ||
      !IsSafeStoragePath(m.value("javaExecutable").toString()))
    return {{}, Failure("minecraft.manifest")};
  return {{installed, metadata.value, plan.value, m, dir}, {}};
}
}  // namespace
VersionResult<MinecraftInstalled> MinecraftInstall::Rename(
    const QString& profile, const QString& game_root, const QString& id,
    const QString& name, TaskContext& context) {
  auto loaded = Load(profile, game_root, id, context);
  if (!loaded) return {{}, loaded.error};
  auto result = loaded.value.installed;
  result.instance.name = name.toStdString();
  if (!ValidInstance(result.instance)) return {{}, Failure("minecraft.input")};
  auto manifest = loaded.value.manifest;
  manifest.insert("name", name);
  if (auto error = context.Checkpoint()) return {{}, error};
  if (auto error =
          Write(Inside(loaded.value.directory, "ready.json"),
                QJsonDocument(manifest).toJson(QJsonDocument::Compact)))
    return {{}, error};
  return {result, {}};
}
VersionResult<QByteArray> MinecraftInstall::ParseMavenSha1(
    const QByteArray& bytes) {
  // Only one hexadecimal digest with an optional final LF/CRLF. No filenames,
  // HTML, whitespace, second line, or GNU/BSD checksum decorations accepted.
  static const QRegularExpression re("\\A([0-9a-fA-F]{40})(?:\\r?\\n)?\\z");
  const auto match = re.match(QString::fromLatin1(bytes));
  if (!match.hasMatch())
    return {{},
            Failure("minecraft.integrity",
                    "The legacy Maven checksum is missing or invalid.")};
  return {match.captured(1).toLatin1().toLower(), {}};
}
VersionResult<MinecraftCatalogue> MinecraftInstall::Catalogue(
    const QString& profile, bool refresh, TaskContext& context,
    MinecraftIo io) {
  if (!IsSafeStoragePath(profile)) return {{}, Failure("minecraft.path")};
  const QString path = Inside(profile, "minecraft/catalogue.json");
  if (!refresh) {
    if (!QFileInfo::exists(path)) return {{}, {}};
    auto cached = Read(path);
    if (!cached) return {{}, cached.error};
    auto catalogue = MetadataParser::ParseCatalogue(cached.value);
    if (!catalogue) return {{}, catalogue.error};
    return {{catalogue.value, cached.value, true}, {}};
  }
  OperationIo operation(io, context);
  // Catalogue authority is always Mojang, never supplied by a mirror.
  auto response = operation.Get(QUrl(kManifestUrl), kJsonLimit);
  if (!response) return {{}, response.error};
  auto catalogue = MetadataParser::ParseCatalogue(response.value);
  if (!catalogue) return {{}, catalogue.error};
  if (auto error = context.Checkpoint()) return {{}, error};
  if (auto error = Write(path, response.value)) return {{}, error};
  return {{catalogue.value, response.value, false}, {}};
}
VersionResult<MinecraftInstalled> MinecraftInstall::Install(
    const MinecraftInstallRequest& r, TaskContext& context) {
  if (!IsSafeStoragePath(r.profile) || !IsSafeStoragePath(r.game_root) ||
      !Uuid(r.instance_id) || r.io.parallelism < 4 || r.io.parallelism > 8 ||
      !MinecraftOfflineIdentity(r.player))
    return {{}, Failure("minecraft.input")};
  domain::InstanceSummary preliminary{
      r.instance_id.toStdString(), r.name.toStdString(),
      r.version.toStdString(), r.game_root.toStdString(),
      QDateTime::currentMSecsSinceEpoch()};
  if (!ValidInstance(preliminary)) return {{}, Failure("minecraft.input")};
  auto catalogue = MetadataParser::ParseCatalogue(r.catalogue);
  if (!catalogue) return {{}, catalogue.error};
  auto owned = OwnedRoot(r.game_root, true);
  if (!owned) return {{}, owned.error};
  const QString parent = Inside(owned.value, "instances"),
                destination = Inside(parent, r.instance_id);
  if (!QDir().mkpath(parent)) return {{}, Failure("minecraft.path")};
  if (QFileInfo::exists(destination)) {
    auto loaded = Load(r.profile, r.game_root, r.instance_id, context);
    if (!loaded ||
        loaded.value.installed.instance.version != r.version.toStdString())
      return {{}, loaded ? Failure("minecraft.exists") : loaded.error};
    if (auto error = context.CommitInstallation()) return {{}, error};
    return {loaded.value.installed,
            {}};  // Registration retry, never overwrite.
  }
  const QString stage =
      Inside(parent, ".stage-" + r.instance_id + '-' + NewId());
  if (stage.isEmpty() || !QDir().mkdir(stage))
    return {{}, Failure("minecraft.path")};
  // Staging is deliberately retained on failure/cancel/crash. No orphan
  // cleanup.
  if (auto error =
          Write(Inside(stage, "stage-owner.json"),
                QJsonDocument(QJsonObject{{"owner", kOwner},
                                          {"id", r.instance_id},
                                          {"profileId", ProfileId(r.profile)}})
                    .toJson()))
    return {{}, error};
  if (auto error = Write(Inside(stage, "metadata/catalogue.json"), r.catalogue))
    return {{}, error};
  OperationIo io(r.io, context);
  QMap<QString, CatalogueEntry> entries;
  for (const auto& e : catalogue.value.entries) entries.insert(e.id, e);
  QMap<QString, VerifiedVersionJson> docs;
  QString current = r.version;
  for (int depth = 0; !current.isEmpty(); ++depth) {
    if (auto error = context.Checkpoint()) return {{}, error};
    if (depth >= 16 || docs.contains(current) || !entries.contains(current))
      return {{}, Failure("minecraft.parents")};
    const auto e = entries[current];
    auto json = VerifiedJson(io, owned.value, e.url, e.sha1);
    if (!json) return {{}, json.error};
    auto doc =
        MetadataParser::ParseVerifiedVersion(json.value, current, e.sha1);
    if (!doc) return {{}, doc.error};
    if (auto error =
            Write(Inside(stage, "metadata/" + current + ".json"), json.value))
      return {{}, error};
    docs.insert(current, doc.value);
    current = doc.value.inherits_from();
  }
  auto metadata = MetadataParser::Resolve(r.version, docs);
  if (!metadata) return {{}, metadata.error};
  const auto ref = metadata.value.data().asset_index;
  auto index_bytes = VerifiedJson(io, owned.value, ref.download.url,
                                  ref.download.sha1, ref.download.size);
  if (!index_bytes) return {{}, index_bytes.error};
  auto index = MetadataParser::ParseAssetIndex(index_bytes.value, ref);
  if (!index) return {{}, index.error};
  auto plan = ArtifactPlanner::WithAssets(metadata.value, {}, index.value);
  if (!plan) return {{}, plan.error};
  struct DownloadItem {
    PlannedArtifact artifact;
    SourceSelection sources;
    QString cache;
  };
  QList<DownloadItem> items;
  QJsonArray artifact_records;
  // Resolve missing legacy integrity over its original trusted HTTPS origin,
  // not a mirror. A size absent in historical metadata is measured from the
  // received file and recorded only after mandatory SHA1 verification.
  for (qsizetype i = 0; i < plan.value.artifacts.size(); ++i) {
    auto a = plan.value.artifacts[i];
    if (a.requires_integrity_resolution) {
      const QSet<QString> trusted{"libraries.minecraft.net", "repo1.maven.org",
                                  "repo.maven.apache.org"};
      if (a.url.scheme() != "https" || !trusted.contains(a.url.host()) ||
          a.url.hasQuery())
        return {{}, Failure("minecraft.integrity")};
      auto sidecar = io.Get(QUrl(a.url.toString() + ".sha1"), 512);
      if (!sidecar) return {{}, sidecar.error};
      auto sha1 = ParseMavenSha1(sidecar.value);
      if (!sha1) return {{}, sha1.error};
      a.sha1 = sha1.value;
      if (a.size < 0) {
        // A digest alone is not a size verification. Resolve the expected size
        // via the same trusted TLS origin before downloading from any mirror.
        auto size = io.Size(a.url);
        if (!size) return {{}, size.error};
        a.size = size.value;
      }
      if (auto error = Write(Inside(stage, "metadata/integrity/" +
                                               QString::number(i) + ".sha1"),
                             sidecar.value))
        return {{}, error};
    }
    const QString cache = CachePath(owned.value, a.sha1);
    SourceSelection sources;
    // Do not probe at all when the shared object already exists.
    if (!QFileInfo::exists(cache)) {
      sources = io.Sources(a.url);
      if (sources.error) return {{}, sources.error};
    } else
      sources.sources.append({io.Transport(a.url), 0});
    items.append({a, sources, cache});
  }
  std::atomic<qsizetype> next{0};
  std::atomic<bool> failed{false};
  std::mutex result_mutex;
  domain::Error download_error;
  // Deduplicate identical hashes before concurrent cache writes. Different
  // paths may share one immutable object; cache copies are never hard links.
  QMap<QByteArray, qsizetype> unique;
  QList<qsizetype> work;
  for (qsizetype i = 0; i < items.size(); ++i) {
    const auto hash = items[i].artifact.sha1;
    if (!unique.contains(hash)) {
      unique.insert(hash, i);
      work.append(i);
    } else if (items[unique[hash]].artifact.size >= 0 &&
               items[i].artifact.size >= 0 &&
               items[unique[hash]].artifact.size != items[i].artifact.size)
      return {{}, Failure("minecraft.integrity")};
  }
  std::vector<std::jthread> workers;
  for (int worker = 0; worker < r.io.parallelism; ++worker) {
    workers.emplace_back([&] {
      NetworkCounter counter;
      counter.aggregate = io.counter.aggregate;
      while (!failed.load()) {
        const qsizetype w = next.fetch_add(1);
        if (w >= work.size()) break;
        const auto& item = items[work[w]];
        domain::Error error;
        for (const auto& source : item.sources.sources) {
          DownloadSpec spec{.url = source.url,
                            .destination = item.cache,
                            .integrity = {.size = item.artifact.size,
                                          .sha1 = item.artifact.sha1,
                                          .sha256 = {},
                                          .sha512 = {}},
                            .max_bytes = 4LL * 1024 * 1024 * 1024};
          spec.status = r.download_status;
          auto result = DownloadService(r.io.http).Run(spec, context, counter,
                                                       r.transfer);
          error = result.error;
          if (!error || context.Checkpoint() || error.code == "download.paused")
            break;
        }
        if (error) {
          std::lock_guard lock(result_mutex);
          if (!failed.exchange(true)) download_error = error;
          break;
        }
      }
    });
  }
  workers.clear();  // jthread joins bounded network units, only on this worker.
  if (download_error) return {{}, download_error};
  if (auto error = context.Checkpoint()) return {{}, error};
  QJsonArray native_records;
  versions_internal::PathRegistry native_paths;
  QDir().mkpath(Inside(stage, "natives"));
  QDir().mkpath(Inside(stage, "game"));
  for (qsizetype i = 0; i < items.size(); ++i) {
    const auto& item = items[i];
    auto a = item.artifact;
    if (auto error = DownloadService::ValidateFile(
            item.cache,
            {.size = a.size, .sha1 = a.sha1, .sha256 = {}, .sha512 = {}},
            context))
      return {{}, error};
    a.size = QFileInfo(item.cache).size();
    const QString target = Inside(stage, "files/" + a.relative_path);
    if (auto error = Copy(item.cache, target, context)) return {{}, error};
    QJsonObject record{{"path", a.relative_path},
                       {"sha1", QString::fromLatin1(a.sha1)},
                       {"size", a.size}};
    if (a.requires_integrity_resolution)
      record.insert("integrityUrl", a.url.toString() + ".sha1");
    artifact_records.append(record);
    if (a.native_handling != NativeHandling::kExtractLegacy) continue;
    auto extracted = SafeArchive::Extract(target, stage, context);
    if (extracted.error) return {{}, extracted.error};
    QDirIterator files(
        extracted.staging,
        QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
        QDirIterator::Subdirectories);
    int count = 0;
    while (files.hasNext()) {
      files.next();
      if (++count > 20000) return {{}, Failure("minecraft.bounds")};
      const QString path =
          QDir(extracted.staging).relativeFilePath(files.filePath());
      bool excluded = false;
      for (const auto& prefix : a.extract_excludes)
        excluded |= path.startsWith(prefix, Qt::CaseInsensitive);
      if (excluded) continue;
      if (!native_paths.Add(path))
        return {{},
                Failure("minecraft.native_collision",
                        "Native archives contain colliding paths.")};
      if (auto error =
              Copy(files.filePath(), Inside(stage, "natives/" + path), context))
        return {{}, error};
      auto bytes = Read(files.filePath(), 512LL * 1024 * 1024);
      if (!bytes) return {{}, bytes.error};
      native_records.append(
          QJsonObject{{"path", path},
                      {"sha1", QString::fromLatin1(Hash(bytes.value))},
                      {"size", qint64(bytes.value.size())}});
    }
    // Retain validated extraction staging too; never recursively delete paths.
  }
  for (const auto& projection : plan.value.asset_projections) {
    const QString target =
        (projection.root == AssetProjectionRoot::kGameDirectory ? "game/"
                                                                : "files/") +
        projection.relative_path;
    if (auto error = Copy(Inside(stage, "files/" + projection.object_path),
                          Inside(stage, target), context))
      return {{}, error};
  }
  JavaRuntime runtime;
  if (!r.java_executable.isEmpty()) {
    auto probe = JavaRuntimeManager::Probe(r.java_executable, context);
    if (probe.error) return {{}, probe.error};
    if (probe.runtime.major == metadata.value.data().java_major &&
        probe.runtime.architecture == "x64")
      runtime = probe.runtime;
  }
  if (runtime.executable.isEmpty()) {
    const auto discovered = JavaRuntimeManager::Discover(
        Inside(r.profile, "runtimes"), {}, context);
    for (const auto& candidate : discovered) {
      if (candidate.major == metadata.value.data().java_major &&
          candidate.architecture == "x64") {
        runtime = candidate;
        break;
      }
    }
  }
  if (runtime.executable.isEmpty()) {
    auto installed = JavaRuntimeManager::Install(
        metadata.value.data().java_major, "x64", Inside(r.profile, "runtimes"),
        Inside(r.profile, "cache/runtimes"), context, io.counter, r.io.http,
        r.download_status);
    if (installed.error) return {{}, installed.error};
    runtime = installed.runtime;
  }
  preliminary.directory = destination.toStdString();
  QJsonObject manifest{
      {"owner", kOwner},
      {"schema", 1},
      {"layout", "isolated-v1"},
      {"profileId", ProfileId(r.profile)},
      {"id", r.instance_id},
      {"name", r.name},
      {"player", r.player},
      {"version", r.version},
      {"createdAt", preliminary.created_at},
      {"catalogueSha256",
       QString::fromLatin1(Hash(r.catalogue, QCryptographicHash::Sha256))},
      {"javaExecutable", runtime.executable},
      {"javaMajor", runtime.major},
      {"artifacts", artifact_records},
      {"natives", native_records}};
  const auto manifest_bytes =
      QJsonDocument(manifest).toJson(QJsonDocument::Compact);
  auto checked_manifest = versions_internal::ReadJson(manifest_bytes, {});
  if (!checked_manifest) return {{}, checked_manifest.error};
  if (auto error = Write(Inside(stage, "ready.json"), manifest_bytes))
    return {{}, error};
  if (auto error = context.Checkpoint()) return {{}, error};
  if (r.transfer && r.transfer->paused.load())
    return {{}, Failure("download.paused", "Download paused.")};
  if (r.before_commit_observer) r.before_commit_observer();
  if (auto error = context.CommitInstallation()) return {{}, error};
  if (!AtomicPublish(stage, destination))
    return {{},
            Failure("minecraft.publish",
                    "Cannot publish the installed instance without overwriting "
                    "files.")};
  if (r.publication_observer) r.publication_observer(destination);
  return {{preliminary, r.player}, {}};
}
VersionResult<MinecraftPrepared> MinecraftInstall::Prepare(
    const QString& profile, const QString& game_root,
    const domain::InstanceSummary& instance, TaskContext& context) {
  auto loaded =
      Load(profile, game_root, QString::fromStdString(instance.id), context);
  if (!loaded) return {{}, loaded.error};
  const auto& l = loaded.value;
  if (l.directory != QString::fromStdString(instance.directory) ||
      l.installed.instance.version != instance.version)
    return {{}, Failure("minecraft.instance")};
  auto probe = JavaRuntimeManager::Probe(
      l.manifest.value("javaExecutable").toString(), context);
  if (probe.error) return {{}, probe.error};
  if (probe.runtime.major != l.metadata.data().java_major ||
      probe.runtime.architecture != "x64")
    return {{},
            Failure("minecraft.java",
                    "The instance requires a different Java runtime.")};
  auto identity = MinecraftOfflineIdentity(l.installed.player);
  if (!identity) return {{}, identity.error};
  LaunchEnvironment environment;
  environment.java_executable = probe.runtime.executable;
  environment.game_directory = Inside(l.directory, "game");
  environment.assets_root = Inside(l.directory, "files/assets");
  environment.game_assets =
      Inside(l.directory,
             (l.plan.legacy_assets_root == AssetProjectionRoot::kGameDirectory
                  ? "game/"
                  : "files/") +
                 l.plan.legacy_assets_path);
  environment.natives_directory = Inside(l.directory, "natives");
  environment.library_directory = Inside(l.directory, "files/libraries");
  for (const auto& path : l.plan.classpath)
    environment.classpath.append(Inside(l.directory, "files/" + path));
  if (l.metadata.data().logging_client)
    environment.logging_config_path = QDir::toNativeSeparators(Inside(
        l.directory, "files/" + l.metadata.data().logging_client->file.path));
  auto args =
      LaunchArgumentBuilder::Build(l.metadata, environment, identity.value);
  if (!args) return {{}, args.error};
  const QString log_dir = Inside(l.directory, "launcher-logs");
  if (!QDir().mkpath(log_dir)) return {{}, Failure("minecraft.path")};
  const QString log = Inside(log_dir, NewId() + ".log");
  return {{l.installed,
           args.value,
           environment.game_directory,
           log,
           {identity.value.uuid, identity.value.player_name}},
          {}};
}
VersionResult<QList<MinecraftInstalled>> MinecraftInstall::Recover(
    const QString& profile, const QString& game_root, TaskContext& context) {
  QList<MinecraftInstalled> result;
  if (!QFileInfo::exists(Inside(game_root, ".narcissus"))) return {result, {}};
  auto owned = OwnedRoot(game_root, false);
  if (!owned) return {{}, owned.error};
  QDirIterator dirs(Inside(owned.value, "instances"),
                    QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
  int count = 0;
  while (dirs.hasNext()) {
    dirs.next();
    if (++count > 4096) return {{}, Failure("minecraft.bounds")};
    if (!Uuid(dirs.fileName())) continue;  // Owned staging stays untouched.
    auto bytes = Read(Inside(dirs.filePath(), "ready.json"));
    if (!bytes) continue;
    // Other profiles are not adopted. Invalid same-profile manifests fail the
    // recovery gate rather than silently advertising launchable instances.
    if (QJsonDocument::fromJson(bytes.value).object().value("profileId") !=
        ProfileId(profile))
      continue;
    auto loaded = Load(profile, game_root, dirs.fileName(), context);
    if (!loaded) return {{}, loaded.error};
    result.append(loaded.value.installed);
  }
  return {result, {}};
}
}  // namespace narcissus::qt
