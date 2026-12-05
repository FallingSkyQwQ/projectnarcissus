// SPDX-License-Identifier: GPL-3.0-only
#include "qt/diagnostics/local_logger.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <algorithm>
#include <chrono>

#include "qt/storage/profile_paths.h"

namespace narcissus::qt {
LocalLogger::LocalLogger(QString directory, LoggerOptions options)
    : directory_(std::move(directory)), options_(options) {
  options_.max_file_bytes = std::clamp(options_.max_file_bytes, qint64(16384),
                                       qint64(4 * 1024 * 1024));
  options_.file_count = std::clamp(options_.file_count, 1, 10);
  options_.queue_capacity = std::clamp(options_.queue_capacity, 1, 1024);
  writer_ = std::thread([this] { Run(); });
}
LocalLogger::~LocalLogger() {
  {
    std::lock_guard lock(mutex_);
    stopping_ = true;
  }
  ready_.notify_one();
  writer_.join();
}
bool LocalLogger::Log(QString level, QString event, QJsonObject context) {
  if (level != "error" && level != "warning" && level != "info") level = "info";
  QJsonObject record{
      {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
      {"level", level},
      {"event", RedactText(std::move(event)).left(512)},
      {"context", RedactJson(context)}};
  QByteArray bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
  if (bytes.size() > 8191) {
    record["context"] = "[redacted: oversized]";
    bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
  }
  bytes += '\n';
  std::lock_guard lock(mutex_);
  if (stopping_ || error_ ||
      queue_.size() >= static_cast<size_t>(options_.queue_capacity)) {
    ++dropped_;
    return false;
  }
  queue_.push_back(std::move(bytes));
  ready_.notify_one();
  return true;
}
bool LocalLogger::LogError(const domain::Error& input) {
  const auto error = SafeError(input);
  if (!error) return true;
  QJsonObject context{{"message", QString::fromStdString(error.message)}};
  for (const auto& [key, value] : error.context)
    context.insert(QString::fromStdString(key), QString::fromStdString(value));
  return Log("error", QString::fromStdString(error.code), context);
}
quint64 LocalLogger::dropped() const {
  std::lock_guard lock(mutex_);
  return dropped_;
}
domain::Error LocalLogger::lastError() const {
  std::lock_guard lock(mutex_);
  return error_;
}
bool LocalLogger::WaitForIdle(int timeout_ms) {
  std::unique_lock lock(mutex_);
  return idle_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                        [this] { return queue_.empty() && !writing_; });
}
void LocalLogger::Run() {
  auto failed = [this] {
    std::lock_guard lock(mutex_);
    error_ = MakeError("log.write", "Local logging is unavailable.");
    dropped_ += queue_.size();
    queue_.clear();
    writing_ = false;
    idle_.notify_all();
  };
  if (!IsSafeStoragePath(directory_) || !QDir().mkpath(directory_)) {
    failed();
    return;
  }
  if (!IsSafeStoragePath(directory_)) {
    failed();
    return;
  }
  const QDir dir(directory_);
  QLockFile lock(dir.filePath("writer.lock"));
  lock.setStaleLockTime(0);
  if (!IsSafeStoragePath(dir.filePath("writer.lock")) || !lock.tryLock(0)) {
    failed();
    return;
  }
  const auto path = [&](int index) {
    return dir.filePath(QString("narcissus.%1.jsonl").arg(index));
  };
  const auto safe_files = [&] {
    for (int i = 0; i < options_.file_count; ++i) {
      if (!IsSafeStoragePath(path(i)) ||
          (QFileInfo::exists(path(i)) && !QFileInfo(path(i)).isFile()))
        return false;
    }
    return true;
  };
  if (!safe_files()) {
    failed();
    return;
  }
  QFile file(path(0));
  if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
    failed();
    return;
  }
  for (;;) {
    QByteArray bytes;
    {
      std::unique_lock queue_lock(mutex_);
      ready_.wait(queue_lock, [this] { return stopping_ || !queue_.empty(); });
      if (queue_.empty() && stopping_) break;
      bytes = std::move(queue_.front());
      queue_.pop_front();
      writing_ = true;
    }
    if (file.size() + bytes.size() > options_.max_file_bytes) {
      file.close();
      if (!safe_files()) {
        failed();
        return;
      }
      const auto oldest = path(options_.file_count - 1);
      if (QFile::exists(oldest) && !QFile::remove(oldest)) {
        failed();
        return;
      }
      for (int i = options_.file_count - 2; i >= 0; --i) {
        if (QFile::exists(path(i)) && !QFile::rename(path(i), path(i + 1))) {
          failed();
          return;
        }
      }
      if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        failed();
        return;
      }
    }
    if (file.write(bytes) != bytes.size() || !file.flush()) {
      failed();
      return;
    }
    {
      std::lock_guard queue_lock(mutex_);
      writing_ = false;
      if (queue_.empty()) idle_.notify_all();
    }
  }
}
}  // namespace narcissus::qt
