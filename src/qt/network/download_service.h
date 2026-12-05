// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_NETWORK_DOWNLOAD_SERVICE_H_
#define NARCISSUS_QT_NETWORK_DOWNLOAD_SERVICE_H_
#include <QList>
#include <QStringList>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>

#include "qt/network/http_client.h"
namespace narcissus::qt {
struct FileIntegrity {
  qint64 size = -1;
  QByteArray sha1, sha256, sha512;
};
struct DownloadStatus {
  std::mutex mutex;
  QUrl actual_source;
  QStringList fallback_errors;
};
enum class DownloadCheckpoint {
  kBeforeRestartCheckpoint,
  kAfterRestartCheckpoint,
  kAfterRestartTruncate,
  kBeforeDataCheckpoint,
  kAfterDataCheckpoint
};
struct DownloadSpec {
  QUrl url;
  QString destination;
  FileIntegrity integrity;
  qint64 max_bytes = 512LL * 1024 * 1024;
  int max_attempts = 3;
  int backoff_ms = 200;
  std::shared_ptr<DownloadStatus> status = {};
  // Trusted in-process fault observation, never configured from URLs/settings.
  // Used to terminate real fixture children at durable checkpoint boundaries.
  std::function<void(DownloadCheckpoint)> checkpoint_observer = {};
};
struct TransferControl {
  std::atomic<bool> paused{false};
};
struct DownloadResult {
  QString path;
  QUrl actual_source;
  QStringList fallback_errors;
  bool reused = false;
  domain::Error error;
};
// Worker-only. Pause/cancel keeps an owned partial. Resume is another Run with
// the same integrity specification. Publishing never overwrites a target.
class DownloadService {
 public:
  explicit DownloadService(HttpPolicy policy = {});
  DownloadResult Run(
      const DownloadSpec& spec, TaskContext& context, NetworkCounter& counter,
      const std::shared_ptr<TransferControl>& control = {}) const;
  static domain::Error ValidateFile(const QString& path,
                                    const FileIntegrity& integrity,
                                    TaskContext& context);

 private:
  HttpPolicy policy_;
};
enum class SourceLock { kAutomatic, kOfficial, kKnownMirror };
struct SourceChoice {
  QUrl url;
  qint64 latency_ms = 0;
};
struct SourceSelection {
  QList<SourceChoice> sources;
  QStringList errors;
  domain::Error error;
};
class SourceSelector {
 public:
  static QUrl KnownMirror(const QUrl& official);
  static SourceSelection Select(const QUrl& official, SourceLock lock,
                                TaskContext& context, NetworkCounter& counter,
                                HttpPolicy policy = {});
  static DownloadResult Download(const DownloadSpec& spec, SourceLock lock,
                                 TaskContext& context, NetworkCounter& counter,
                                 HttpPolicy policy = {});
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_NETWORK_DOWNLOAD_SERVICE_H_
