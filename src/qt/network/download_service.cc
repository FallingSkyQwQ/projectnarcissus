// SPDX-License-Identifier: GPL-3.0-only
#include "qt/network/download_service.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>
#include <algorithm>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include "qt/diagnostics/error.h"
#include "qt/storage/atomic_publish.h"
#include "qt/storage/profile_paths.h"
namespace narcissus::qt {
namespace {
bool PrivateFile(const QString& path) {
  if (!IsSafeStoragePath(path) || !QFileInfo(path).isFile()) return false;
#ifdef Q_OS_WIN
  HANDLE handle = CreateFileW(
      reinterpret_cast<const wchar_t*>(path.utf16()), FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  BY_HANDLE_FILE_INFORMATION info{};
  const bool ok = GetFileInformationByHandle(handle, &info) &&
                  !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                  info.nNumberOfLinks == 1;
  CloseHandle(handle);
  return ok;
#else
  struct stat info{};
  return ::lstat(QFile::encodeName(path).constData(), &info) == 0 &&
         S_ISREG(info.st_mode) && info.st_nlink == 1;
#endif
}
bool ValidHash(const QByteArray& hash, int length) {
  return hash.isEmpty() ||
         (hash.size() == length && QRegularExpression("^[a-fA-F0-9]+$")
                                       .match(QString::fromLatin1(hash))
                                       .hasMatch());
}
QByteArray Fingerprint(const DownloadSpec& spec) {
  return QCryptographicHash::hash(QByteArray::number(spec.integrity.size) +
                                      '\n' + spec.integrity.sha1.toLower() +
                                      '\n' + spec.integrity.sha256.toLower() +
                                      '\n' + spec.integrity.sha512.toLower(),
                                  QCryptographicHash::Sha256)
      .toHex();
}
domain::Error HashPrefix(QFile& file, TaskContext& context,
                         QCryptographicHash& hash, qint64 limit = -1) {
  if (!file.seek(0))
    return MakeError("download.io", "Cannot seek in the partial download.");
  qint64 remaining = limit < 0 ? file.size() : limit;
  while (remaining > 0) {
    if (auto error = context.Checkpoint()) return error;
    const auto data = file.read(qMin<qint64>(64 * 1024, remaining));
    if (data.isEmpty() && file.error() != QFileDevice::NoError)
      return MakeError("download.io", "Cannot read the partial download.");
    if (data.isEmpty())
      return MakeError("download.io", "Partial download ended unexpectedly.");
    remaining -= data.size();
    hash.addData(data);
  }
  return {};
}
struct ResumeSource {
  QByteArray identity;
  QString display;
};
ResumeSource SourceIdentity(const QUrl& url) {
  return {QCryptographicHash::hash(url.toEncoded(QUrl::FullyEncoded),
                                   QCryptographicHash::Sha256)
              .toHex(),
          SanitizedUrl(url)};
}
void Observe(const DownloadSpec& spec, DownloadCheckpoint checkpoint) {
  if (spec.checkpoint_observer) spec.checkpoint_observer(checkpoint);
}
domain::Error SavePartial(const QString& part, const QString& sidecar,
                          const DownloadSpec& spec, const QByteArray& validator,
                          const QByteArray& digest, qint64 committed = -1,
                          const ResumeSource* old_source = nullptr) {
  if (!IsSafeStoragePath(part) || !IsSafeStoragePath(sidecar))
    return MakeError("download.path", "Unsafe resume file.");
  if (committed < 0) committed = QFileInfo(part).size();
  if (committed < 0 || committed > QFileInfo(part).size())
    return MakeError("download.resume", "Invalid download checkpoint.");
  const auto source = old_source ? *old_source : SourceIdentity(spec.url);
  QSaveFile file(sidecar);
  const auto bytes =
      QJsonDocument(
          QJsonObject{{"owner", "narcissus-download-v2"},
                      {"spec", QString::fromLatin1(Fingerprint(spec))},
                      {"sourceId", QString::fromLatin1(source.identity)},
                      {"source", source.display},
                      {"bytes", committed},
                      {"prefix", QString::fromLatin1(digest)},
                      {"validator", QString::fromLatin1(validator)}})
          .toJson(QJsonDocument::Compact);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    return MakeError("download.io", "Cannot save the download checkpoint.");
  return {};
}
domain::Error SaveDataPartial(const QString& part, const QString& sidecar,
                              const DownloadSpec& spec,
                              const QByteArray& validator,
                              const QByteArray& digest) {
  Observe(spec, DownloadCheckpoint::kBeforeDataCheckpoint);
  if (auto error = SavePartial(part, sidecar, spec, validator, digest))
    return error;
  Observe(spec, DownloadCheckpoint::kAfterDataCheckpoint);
  return {};
}
domain::Error RestartPartial(QFile& file, const QString& sidecar,
                             const DownloadSpec& spec, TaskContext& context,
                             QCryptographicHash& prefix) {
  if (auto error = context.Checkpoint()) return error;
  Observe(spec, DownloadCheckpoint::kBeforeRestartCheckpoint);
  const auto empty =
      QCryptographicHash::hash({}, QCryptographicHash::Sha256).toHex();
  // Commit intent before destroying the old prefix. A crash on either side
  // leaves a valid old checkpoint, or a zero checkpoint with discardable tail.
  if (auto error = SavePartial(file.fileName(), sidecar, spec, {}, empty, 0))
    return error;
  Observe(spec, DownloadCheckpoint::kAfterRestartCheckpoint);
  prefix.reset();
  if (!PrivateFile(file.fileName()) || !file.resize(0) || !file.flush())
    return MakeError("download.io", "Cannot restart the partial download.");
  Observe(spec, DownloadCheckpoint::kAfterRestartTruncate);
  return {};
}
domain::Error Backoff(int ms, TaskContext& context,
                      const std::shared_ptr<TransferControl>& control) {
  while (ms >= 0) {
    if (auto error = context.Checkpoint()) return error;
    if (control && control->paused.load())
      return MakeError("download.paused", "Download paused.");
    if (ms == 0) break;
    const int slice = qMin(ms, 20);
    QThread::msleep(slice);
    ms -= slice;
  }
  return {};
}
}  // namespace
DownloadService::DownloadService(HttpPolicy policy) : policy_(policy) {}
domain::Error DownloadService::ValidateFile(const QString& path,
                                            const FileIntegrity& integrity,
                                            TaskContext& context) {
  if (!IsSafeStoragePath(path))
    return MakeError("download.path", "Unsafe download path.");
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return MakeError("download.io", "Cannot read the download.");
  if (integrity.size >= 0 && file.size() != integrity.size)
    return MakeError("download.size", "Download size does not match.");
  QCryptographicHash sha1(QCryptographicHash::Sha1),
      sha256(QCryptographicHash::Sha256), sha512(QCryptographicHash::Sha512);
  while (!file.atEnd()) {
    if (auto error = context.Checkpoint()) return error;
    const auto chunk = file.read(64 * 1024);
    if (chunk.isEmpty() && file.error() != QFileDevice::NoError)
      return MakeError("download.io", "Cannot read the download.");
    sha1.addData(chunk);
    sha256.addData(chunk);
    sha512.addData(chunk);
  }
  if ((!integrity.sha1.isEmpty() &&
       sha1.result().toHex() != integrity.sha1.toLower()) ||
      (!integrity.sha256.isEmpty() &&
       sha256.result().toHex() != integrity.sha256.toLower()) ||
      (!integrity.sha512.isEmpty() &&
       sha512.result().toHex() != integrity.sha512.toLower()))
    return MakeError("download.hash", "Download checksum does not match.");
  return {};
}
DownloadResult DownloadService::Run(
    const DownloadSpec& spec, TaskContext& context, NetworkCounter& counter,
    const std::shared_ptr<TransferControl>& control) const {
  DownloadResult result;
  auto publish_status = [&] {
    if (!spec.status) return;
    std::lock_guard lock(spec.status->mutex);
    spec.status->actual_source = result.actual_source;
    spec.status->fallback_errors = result.fallback_errors;
  };
  auto fail = [&](domain::Error error) {
    result.error = error;
    publish_status();
    return result;
  };
  if (QThread::currentThread() == QCoreApplication::instance()->thread() ||
      !HttpClient::AllowedUrl(spec.url, policy_) ||
      !IsSafeStoragePath(spec.destination) || spec.max_bytes <= 0 ||
      spec.max_bytes > 4LL * 1024 * 1024 * 1024 || spec.integrity.size < -1 ||
      spec.integrity.size > spec.max_bytes || spec.max_attempts < 1 ||
      spec.max_attempts > 5 || spec.backoff_ms < 0 || spec.backoff_ms > 2000 ||
      !ValidHash(spec.integrity.sha1, 40) ||
      !ValidHash(spec.integrity.sha256, 64) ||
      !ValidHash(spec.integrity.sha512, 128) ||
      (spec.integrity.sha1.isEmpty() && spec.integrity.sha256.isEmpty() &&
       spec.integrity.sha512.isEmpty()))
    return fail(MakeError("download.spec", "Invalid download specification."));
  if (auto error = context.Checkpoint()) return fail(error);
  const QString part = spec.destination + ".narcissus.part",
                sidecar = part + ".json", lockpath = part + ".lock";
  for (const auto& path : {part, sidecar, lockpath})
    if (!IsSafeStoragePath(path))
      return fail(MakeError("download.path", "Unsafe download path."));
  if (!QDir().mkpath(QFileInfo(spec.destination).absolutePath()))
    return fail(
        MakeError("download.io", "Cannot create the download directory."));
  QLockFile lock(lockpath);
  lock.setStaleLockTime(0);
  if (!lock.tryLock(0))
    return fail(MakeError("download.busy", "The download is in use."));
  if (QFileInfo::exists(spec.destination)) {
    if (QFileInfo(spec.destination).size() > spec.max_bytes)
      return fail(MakeError("download.exists",
                            "An existing file will not be replaced."));
    if (auto error = ValidateFile(spec.destination, spec.integrity, context))
      return fail(MakeError("download.exists",
                            "An existing file will not be replaced."));
    result.path = spec.destination;
    result.reused = true;
    return result;
  }
  QByteArray validator;
  qint64 offset = 0;
  QCryptographicHash prefix(QCryptographicHash::Sha256);
  if (QFileInfo::exists(part) || QFileInfo::exists(sidecar)) {
    QFile resume(sidecar);
    if (!resume.open(QIODevice::ReadOnly) || resume.size() > 32768)
      return fail(
          MakeError("download.resume", "Unowned or invalid resume files."));
    const auto data = QJsonDocument::fromJson(resume.readAll()).object();
    // Release the Windows read handle before atomic migration/replacement.
    resume.close();
    const qint64 recorded = data.value("bytes").toInteger(-1);
    const bool legacy = data.value("owner") == "narcissus-download-v1";
    if ((!legacy && data.value("owner") != "narcissus-download-v2") ||
        data.value("spec").toString().toLatin1() != Fingerprint(spec) ||
        !PrivateFile(part) || QFileInfo(part).size() > spec.max_bytes ||
        recorded < 0 || recorded > spec.max_bytes ||
        data.value("prefix").toString().size() != 64 ||
        !ValidHash(data.value("prefix").toString().toLatin1(), 64))
      return fail(
          MakeError("download.resume", "Unowned or invalid resume files."));
    const bool lost_prefix = recorded > QFileInfo(part).size();
    const qint64 committed = lost_prefix ? 0 : recorded;
    QFile existing(part);
    if (!existing.open(QIODevice::ReadOnly))
      return fail(
          MakeError("download.io", "Cannot read the partial download."));
    if (auto error = HashPrefix(existing, context, prefix, committed))
      return fail(error);
    if (!lost_prefix &&
        prefix.result().toHex() != data.value("prefix").toString().toLatin1())
      return fail(MakeError("download.resume",
                            "Partial download changed since its checkpoint."));
    ResumeSource stored;
    bool unsafe_source = false;
    if (legacy) {
      const QUrl previous(data.value("source").toString());
      stored = SourceIdentity(previous);
      unsafe_source = !HttpClient::AllowedUrl(previous, policy_);
    } else {
      stored.identity = data.value("sourceId").toString().toLatin1();
      if (stored.identity.size() != 64 || !ValidHash(stored.identity, 64))
        return fail(
            MakeError("download.resume", "Invalid resume source identity."));
      const QString display = data.value("source").toString();
      stored.display = SanitizedUrl(QUrl(display));
      unsafe_source = display != stored.display ||
                      !HttpClient::AllowedUrl(QUrl(display), policy_);
    }
    validator = data.value("validator").toString().toLatin1();
    if (unsafe_source) validator.clear();
    // Scrub owned legacy/suspect sidecars atomically, never echoing the raw
    // URL.
    if (legacy || unsafe_source || lost_prefix) {
      if (auto error = SavePartial(part, sidecar, spec, validator,
                                   prefix.result().toHex(), committed, &stored))
        return fail(error);
      if (unsafe_source)
        return fail(MakeError(
            "download.resume",
            "Unsafe legacy resume source was removed. Retry with a safe URL."));
    }
    if (stored.identity != SourceIdentity(spec.url).identity) validator.clear();
    offset = committed;
    existing.close();
    if (QFileInfo(part).size() != committed) {
      QFile recover(part);
      if (!PrivateFile(part) || !recover.open(QIODevice::ReadWrite) ||
          !recover.resize(committed))
        return fail(MakeError(
            "download.io", "Cannot recover the committed partial download."));
    }

  } else {
    QFile create(part);
    if (!create.open(QIODevice::WriteOnly | QIODevice::NewOnly))
      return fail(
          MakeError("download.io", "Cannot create the partial download."));
    create.close();
    if (auto error =
            SavePartial(part, sidecar, spec, {}, prefix.result().toHex()))
      return fail(error);
  }
  for (int attempt = 0; attempt < spec.max_attempts; ++attempt) {
    if (auto error = Backoff(
            attempt ? qMin(2000, spec.backoff_ms * (1 << (attempt - 1))) : 0,
            context, control))
      return fail(error);
    QFile file(part);
    if (!PrivateFile(part) || !file.open(QIODevice::ReadWrite))
      return fail(
          MakeError("download.io", "Cannot open the partial download."));
    QMap<QByteArray, QByteArray> headers;
    if (offset > 0) {
      headers.insert("Range", "bytes=" + QByteArray::number(offset) + "-");
      if (!validator.isEmpty()) headers.insert("If-Range", validator);
    }
    bool complete = false, restart = false, range_complete = false;
    qint64 checkpoint_bytes = offset;
    qint64 received = offset, expected_end = -1, expected_total = -1;
    auto response = HttpClient(policy_).Get(
        spec.url, context, counter, spec.max_bytes, headers,
        [&](const HttpHeaders& head) -> domain::Error {
          result.actual_source = head.url;
          publish_status();
          if (head.status == 416) {
            complete = true;
            const auto match = QRegularExpression(R"(^bytes \*/([0-9]+)$)")
                                   .match(QString::fromLatin1(
                                       head.fields.value("content-range")));
            range_complete =
                match.hasMatch() && match.captured(1).toLongLong() == offset;
            return MakeError("download.range", "Range not satisfiable.");
          }
          if (head.status != 200 && head.status != 206) {
            auto error =
                MakeError("http.status", "The source returned an HTTP error.");
            error.context["status"] = std::to_string(head.status);
            return error;
          }
          if (head.status == 206) {
            static const QRegularExpression range(
                "^bytes ([0-9]+)-([0-9]+)/([0-9]+)$");
            const auto match = range.match(
                QString::fromLatin1(head.fields.value("content-range")));
            bool a = false, b = false, c = false;
            const auto start = match.captured(1).toLongLong(&a),
                       end = match.captured(2).toLongLong(&b),
                       total = match.captured(3).toLongLong(&c);
            if (!match.hasMatch() || !a || !b || !c || start != offset ||
                end < start || end >= total || total > spec.max_bytes ||
                (spec.integrity.size >= 0 && total != spec.integrity.size) ||
                (!head.fields.value("content-length").isEmpty() &&
                 head.fields.value("content-length").toLongLong() !=
                     end - start + 1))
              return MakeError("download.range",
                               "The source returned an invalid byte range.");
            expected_end = end + 1;
            expected_total = total;
          } else {
            if (!head.fields.value("content-range").isEmpty())
              return MakeError("download.range", "Unexpected byte range.");
            if (offset > 0) {
              if (auto error =
                      RestartPartial(file, sidecar, spec, context, prefix))
                return error;
              offset = 0;
              received = 0;
              checkpoint_bytes = 0;
            }
            if (!head.fields.value("content-length").isEmpty())
              expected_end = head.fields.value("content-length").toLongLong();
          }
          if (!file.seek(offset))
            return MakeError("download.io",
                             "Cannot seek in the partial download.");
          validator = head.fields.value("etag");
          if (validator.startsWith("W/") || validator.size() > 1024)
            validator.clear();
          if (validator.isEmpty())
            validator = head.fields.value("last-modified").left(128);
          return {};
        },
        [&](const QByteArray& bytes) -> domain::Error {
          if (control && control->paused.load())
            return MakeError("download.paused", "Download paused.");
          if (received > spec.max_bytes - bytes.size() ||
              (spec.integrity.size >= 0 &&
               received + bytes.size() > spec.integrity.size) ||
              (expected_end >= 0 && received + bytes.size() > expected_end))
            return MakeError("download.size",
                             "Download exceeds its expected size.");
          if (file.write(bytes) != bytes.size())
            return MakeError("download.io",
                             "Cannot write the partial download.");
          prefix.addData(bytes);
          received += bytes.size();
          if (received - checkpoint_bytes >= 1024 * 1024) {
            if (!file.flush())
              return MakeError("download.io",
                               "Cannot flush the partial download.");
            if (auto error = SaveDataPartial(part, sidecar, spec, validator,
                                             prefix.result().toHex()))
              return error;
            checkpoint_bytes = received;
          }
          return {};
        },
        [&]() -> domain::Error {
          if (control && control->paused.load())
            return MakeError("download.paused", "Download paused.");
          return {};
        });
    if (!file.flush()) {
      file.close();
      return fail(
          MakeError("download.io", "Cannot flush the partial download."));
    }
    file.close();
    offset = QFileInfo(part).size();
    if (complete) {
      if (range_complete && !ValidateFile(part, spec.integrity, context))
        response.error = {};
      else if (!context.Checkpoint()) {
        QFile reset(part);
        if (!reset.open(QIODevice::ReadWrite))
          return fail(
              MakeError("download.io", "Cannot restart the partial download."));
        if (auto error = RestartPartial(reset, sidecar, spec, context, prefix))
          return fail(error);
        reset.close();
        offset = 0;
        validator.clear();
        received = 0;
        checkpoint_bytes = 0;
        restart = true;
      }
    }
    // Incremental prefix hashing lets cancellation save a small atomic sidecar
    // without a second scan. A crash-mismatched checkpoint is never trusted.
    if (auto error = SaveDataPartial(part, sidecar, spec, validator,
                                     prefix.result().toHex()))
      return fail(error);
    if (!response.error && expected_end >= 0 &&
        (offset != expected_end ||
         (expected_total >= 0 && offset != expected_total)))
      response.error = MakeError("http.network",
                                 "The source ended before the promised range.");
    if (response.error || restart) {
      const int status = response.headers.status;
      const bool retry = restart || response.error.code == "http.network" ||
                         response.error.code == "http.timeout" ||
                         status == 429 || status >= 500;
      result.fallback_errors.append(
          QString::fromStdString(response.error.code));
      if (retry && attempt + 1 < spec.max_attempts) continue;
      return fail(response.error);
    }
    if (auto error = ValidateFile(part, spec.integrity, context))
      return fail(error);
    if (auto error = context.Checkpoint()) return fail(error);
    if (!IsSafeStoragePath(spec.destination) ||
        QFileInfo::exists(spec.destination) ||
        !AtomicPublish(part, spec.destination))
      return fail(MakeError("download.publish",
                            "Cannot publish the validated download."));
    QFile::remove(sidecar);
    result.path = spec.destination;
    return result;
  }
  return fail(MakeError("download.retry", "Download retries exhausted."));
}
QUrl SourceSelector::KnownMirror(const QUrl& official) {
  if (official.scheme() != "https" || !official.userInfo().isEmpty() ||
      !official.query().isEmpty() || !official.fragment().isEmpty() ||
      (official.port() != -1 && official.port() != 443))
    return {};
  const QString host = official.host(), path = official.path();
  QString mapped;
  if (host == "libraries.minecraft.net" &&
      QRegularExpression("^/[A-Za-z0-9_./+-]+$").match(path).hasMatch())
    mapped = "/maven" + path;
  if (host == "resources.download.minecraft.net" &&
      QRegularExpression("^/[0-9a-f]{2}/[0-9a-f]{40}$").match(path).hasMatch())
    mapped = "/assets" + path;
  if ((host == "piston-meta.mojang.com" || host == "launchermeta.mojang.com") &&
      path == "/mc/game/version_manifest_v2.json")
    mapped = path;
  if (mapped.isEmpty() || path.contains("..") || path.contains('\\')) return {};
  return QUrl("https://bmclapi2.bangbang93.com" + mapped);
}
SourceSelection SourceSelector::Select(const QUrl& official, SourceLock lock,
                                       TaskContext& context,
                                       NetworkCounter& counter,
                                       HttpPolicy policy) {
  SourceSelection result;
  const auto mirror = KnownMirror(official);
  if (lock == SourceLock::kOfficial) {
    result.sources.append({official, 0});
    return result;
  }
  if (lock == SourceLock::kKnownMirror && mirror.isEmpty()) {
    result.error = MakeError("source.unsupported",
                             "This resource has no supported mirror.");
    return result;
  }
  if (lock == SourceLock::kKnownMirror) {
    result.sources.append({mirror, 0});
    return result;
  }
  if (mirror.isEmpty()) {
    result.sources.append({official, 0});
    return result;
  }
  policy.timeout_ms = qMin(policy.timeout_ms, 3000);
  policy.idle_timeout_ms = qMin(policy.idle_timeout_ms, 2000);
  for (const auto& url : {official, mirror}) {
    auto probe = HttpClient(policy).Get(
        url, context, counter, 4LL * 1024 * 1024 * 1024,
        {{"Range", "bytes=0-0"}},
        [](const HttpHeaders& h) -> domain::Error {
          if (h.status != 200 && h.status != 206)
            return MakeError("source.unavailable", "Source unavailable.");
          return {};
        },
        [](const QByteArray&) {
          return MakeError("source.probed", "Probe complete.");
        });
    if (probe.error.code == "source.probed" ||
        (!probe.error &&
         (probe.headers.status == 200 || probe.headers.status == 206)))
      result.sources.append({url, probe.latency_ms});
    else
      result.errors.append(url.host() + ": " +
                           QString::fromStdString(probe.error.code));
    if (auto error = context.Checkpoint()) {
      result.error = error;
      return result;
    }
  }
  std::stable_sort(
      result.sources.begin(), result.sources.end(),
      [](const auto& a, const auto& b) { return a.latency_ms < b.latency_ms; });
  if (result.sources.isEmpty())
    result.error = MakeError("source.unavailable", "No source is available.");
  return result;
}
DownloadResult SourceSelector::Download(const DownloadSpec& spec,
                                        SourceLock lock, TaskContext& context,
                                        NetworkCounter& counter,
                                        HttpPolicy policy) {
  auto selection = Select(spec.url, lock, context, counter, policy);
  DownloadResult result;
  result.fallback_errors = selection.errors;
  if (selection.error) {
    result.error = selection.error;
    return result;
  }
  for (const auto& source : selection.sources) {
    DownloadSpec candidate = spec;
    candidate.url = source.url;
    auto attempt = DownloadService(policy).Run(candidate, context, counter);
    attempt.fallback_errors = result.fallback_errors + attempt.fallback_errors;
    result = attempt;
    if (spec.status) {
      std::lock_guard guard(spec.status->mutex);
      spec.status->actual_source = result.actual_source;
      spec.status->fallback_errors = result.fallback_errors;
    }
    if (!result.error) return result;
    result.fallback_errors.append(source.url.host() + ": " +
                                  QString::fromStdString(result.error.code));
    if (context.Checkpoint() || result.error.code == "download.paused")
      return result;
  }
  return result;
}
}  // namespace narcissus::qt
