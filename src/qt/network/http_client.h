// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_NETWORK_HTTP_CLIENT_H_
#define NARCISSUS_QT_NETWORK_HTTP_CLIENT_H_
#include <QByteArray>
#include <QMap>
#include <QUrl>
#include <functional>

#include "qt/tasks/task_coordinator.h"
namespace narcissus::qt {
struct HttpPolicy {
  bool allow_loopback_http_for_tests = false;
  int timeout_ms = 30000;
  int idle_timeout_ms = 10000;
  int max_redirects = 8;
};
struct NetworkAggregate {
  std::mutex mutex;
  qint64 received = 0;
};
struct NetworkCounter {
  qint64 received = 0;
  std::shared_ptr<NetworkAggregate> aggregate;
  void Add(qint64 bytes, TaskContext& context);
};
struct HttpHeaders {
  int status = 0;
  QUrl url;
  QMap<QByteArray, QByteArray> fields;
};
struct HttpResult {
  HttpHeaders headers;
  QByteArray body;
  domain::Error error;
  qint64 latency_ms = 0;
};
// Public GET only: no Authorization/Cookie headers or URL user information.
// Constructed and executed within a worker, including QNAM and its event loop.
class HttpClient {
 public:
  using Head = std::function<domain::Error(const HttpHeaders&)>;
  using Sink = std::function<domain::Error(const QByteArray&)>;
  explicit HttpClient(HttpPolicy policy = {});
  static bool AllowedUrl(const QUrl& url, const HttpPolicy& policy);
  static bool AllowedRedirect(const QUrl& from, const QUrl& to,
                              const HttpPolicy& policy);
  HttpResult Get(const QUrl& url, TaskContext& context, NetworkCounter& counter,
                 qint64 max_bytes = 4 * 1024 * 1024,
                 QMap<QByteArray, QByteArray> headers = {}, Head head = {},
                 Sink sink = {},
                 std::function<domain::Error()> interrupt = {}) const;

 private:
  HttpPolicy policy_;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_NETWORK_HTTP_CLIENT_H_
