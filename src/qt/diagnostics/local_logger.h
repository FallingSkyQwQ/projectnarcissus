// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_DIAGNOSTICS_LOCAL_LOGGER_H_
#define NARCISSUS_QT_DIAGNOSTICS_LOCAL_LOGGER_H_

#include <QJsonObject>
#include <QString>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "qt/diagnostics/error.h"

namespace narcissus::qt {
struct LoggerOptions {
  qint64 max_file_bytes = 256 * 1024;
  int file_count = 4;
  int queue_capacity = 256;
};
// Producer calls never perform disk IO. Overflow drops new records rather than
// growing memory or blocking the UI. Rotation keeps file_count files total.
class LocalLogger {
 public:
  explicit LocalLogger(QString directory, LoggerOptions options = {});
  ~LocalLogger();
  LocalLogger(const LocalLogger&) = delete;
  LocalLogger& operator=(const LocalLogger&) = delete;
  bool Log(QString level, QString event, QJsonObject context = {});
  bool LogError(const domain::Error& error);
  quint64 dropped() const;
  domain::Error lastError() const;
  bool WaitForIdle(int timeout_ms = 5000);  // Tests/shutdown, not UI actions.

 private:
  void Run();
  QString directory_;
  LoggerOptions options_;
  mutable std::mutex mutex_;
  std::condition_variable ready_;
  std::condition_variable idle_;
  std::deque<QByteArray> queue_;
  domain::Error error_;
  quint64 dropped_ = 0;
  bool stopping_ = false;
  bool writing_ = false;
  std::thread writer_;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_DIAGNOSTICS_LOCAL_LOGGER_H_
