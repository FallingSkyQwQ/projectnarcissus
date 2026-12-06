// SPDX-License-Identifier: GPL-3.0-only
#include "qt/network/http_client.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>
#include <limits>

#include "qt/diagnostics/error.h"
namespace narcissus::qt {
namespace {
bool HasCredentials(const QUrl& url) {
  if (!url.userInfo().isEmpty()) return true;
  for (const auto& pair : QUrlQuery(url).queryItems()) {
    if (CredentialKey(pair.first)) return true;
  }
  return false;
}
bool SameOrigin(const QUrl& a, const QUrl& b) {
  return a.scheme() == b.scheme() && a.host() == b.host() &&
         a.port(a.scheme() == "https" ? 443 : 80) ==
             b.port(b.scheme() == "https" ? 443 : 80);
}
bool RedirectHasSecrets(const QUrl& url) {
  if (HasCredentials(url)) return true;
  for (const auto& pair : QUrlQuery(url).queryItems()) {
    const QString key = NormalizeCredentialKey(pair.first);
    if (key == "jwt" || key == "sig" || key.contains("signature") ||
        key.contains("credential") || key.contains("accesskey"))
      return true;
  }
  return false;
}
}  // namespace
void NetworkCounter::Add(qint64 bytes, TaskContext& context) {
  if (bytes > 0 && received <= std::numeric_limits<qint64>::max() - bytes) {
    received += bytes;
    if (aggregate) {
      std::lock_guard lock(aggregate->mutex);
      if (aggregate->received <= std::numeric_limits<qint64>::max() - bytes) {
        aggregate->received += bytes;
        context.ReportProgress(aggregate->received, -1);
      }
    } else {
      context.ReportProgress(received, -1);
    }
  }
}
HttpClient::HttpClient(HttpPolicy policy) : policy_(policy) {}
bool HttpClient::AllowedUrl(const QUrl& url, const HttpPolicy& policy) {
  if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
      !url.fragment().isEmpty() || HasCredentials(url))
    return false;
  if (url.scheme() == "https") return true;
  return url.scheme() == "http" && policy.allow_loopback_http_for_tests &&
         QHostAddress(url.host()).isLoopback();
}
bool HttpClient::AllowedRedirect(const QUrl& from, const QUrl& to,
                                 const HttpPolicy& policy) {
  return AllowedUrl(from, policy) && AllowedUrl(to, policy) &&
         !(from.scheme() == "https" && to.scheme() != "https") &&
         (SameOrigin(from, to) || !RedirectHasSecrets(from));
}
HttpResult HttpClient::Get(const QUrl& initial, TaskContext& context,
                           NetworkCounter& counter, qint64 max_bytes,
                           QMap<QByteArray, QByteArray> headers, Head head,
                           Sink sink,
                           std::function<domain::Error()> interrupt) const {
  HttpResult result;
  if (QThread::currentThread() == QCoreApplication::instance()->thread()) {
    result.error = MakeError("http.thread", "Network work requires a worker.");
    return result;
  }
  if ((!sink && max_bytes > 8 * 1024 * 1024) || max_bytes < 0 ||
      max_bytes > 4LL * 1024 * 1024 * 1024 || policy_.timeout_ms <= 0 ||
      policy_.timeout_ms > 120000 || policy_.idle_timeout_ms <= 0 ||
      policy_.max_redirects < 0 || policy_.max_redirects > 10 ||
      HasCredentials(initial)) {
    result.error = MakeError("http.policy", "Invalid public network request.");
    return result;
  }
  for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
    const auto key = it.key().toLower();
    if ((key != "range" && key != "if-range" && key != "accept") ||
        it.value().contains('\r') || it.value().contains('\n')) {
      result.error =
          MakeError("http.credentials", "Sensitive request rejected.");
      return result;
    }
  }
  QNetworkAccessManager manager;
  QUrl url = initial;
  QElapsedTimer elapsed;
  elapsed.start();
  for (int redirects = 0; redirects <= policy_.max_redirects; ++redirects) {
    if (auto error = context.Checkpoint()) {
      result.error = error;
      return result;
    }
    if (!AllowedUrl(url, policy_) || elapsed.elapsed() >= policy_.timeout_ms) {
      result.error = MakeError("http.policy", "Unsafe URL or expired request.");
      return result;
    }
    result.headers = {};
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,
                         QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,
                         QNetworkRequest::Manual);
    request.setRawHeader("User-Agent",
                         "narcissus/0.1 (+Minecraft Java launcher)");
    request.setRawHeader("Accept-Encoding", "identity");
    for (auto it = headers.cbegin(); it != headers.cend(); ++it)
      request.setRawHeader(it.key(), it.value());
    auto tls = QSslConfiguration::defaultConfiguration();
    tls.setProtocol(QSsl::TlsV1_2OrLater);
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    request.setSslConfiguration(tls);
    auto* reply = manager.get(request);
    reply->setReadBufferSize(64 * 1024);
    QEventLoop loop;
    QTimer poll;
    poll.setInterval(20);
    QElapsedTimer idle;
    idle.start();
    bool inspected = false;
    bool redirect = false;
    qint64 read = 0;
    auto consume = [&] {
      if (result.error) return;
      if (!inspected) {
        if (!reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                 .isValid())
          return;
        inspected = true;
        result.headers = {};
        result.headers.status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.headers.url = url;
        for (const auto& pair : reply->rawHeaderPairs())
          result.headers.fields.insert(pair.first.toLower(), pair.second);
        result.latency_ms = elapsed.elapsed();
        redirect = result.headers.status >= 300 && result.headers.status < 400;
        if (redirect) {
          reply->abort();
          return;
        }
        const QByteArray length = result.headers.fields.value("content-length");
        bool ok = false;
        const qint64 size = length.toLongLong(&ok);
        if ((!length.isEmpty() && (!ok || size < 0 || size > max_bytes)) ||
            (!result.headers.fields.value("content-encoding").isEmpty() &&
             result.headers.fields.value("content-encoding") != "identity"))
          result.error =
              MakeError("http.size", "Response exceeds network limits.");
        if (!result.error && head) result.error = head(result.headers);
        if (result.error) {
          reply->abort();
          return;
        }
      }
      if (redirect) return;
      while (reply->bytesAvailable() > 0 && !result.error) {
        const QByteArray data = reply->read(64 * 1024);
        if (data.isEmpty()) break;
        counter.Add(data.size(), context);
        read += data.size();
        idle.restart();
        if (auto error = context.Checkpoint())
          result.error = error;
        else if (read > max_bytes)
          result.error =
              MakeError("http.size", "Response exceeds network limits.");
        else if (sink)
          result.error = sink(data);
        else
          result.body.append(data);
      }
      if (result.error) reply->abort();
    };
    QObject::connect(
        reply, &QNetworkReply::sslErrors, &loop, [&](const QList<QSslError>&) {
          result.error =
              MakeError("http.tls", "TLS certificate verification failed.");
          reply->abort();
          loop.quit();
        });
    QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, consume);
    QObject::connect(reply, &QIODevice::readyRead, &loop, consume);
    QObject::connect(reply, &QNetworkReply::finished, &loop, [&] {
      consume();
      loop.quit();
    });
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
      if (auto error = context.Checkpoint())
        result.error = error;
      else if (interrupt && (result.error = interrupt())) {
      } else if (elapsed.elapsed() >= policy_.timeout_ms ||
                 idle.elapsed() >= policy_.idle_timeout_ms)
        result.error =
            MakeError("http.timeout", "The network request timed out.");
      if (result.error) {
        reply->abort();
        loop.quit();
      }
    });
    poll.start();
    loop.exec();
    poll.stop();
    if (!result.error && !redirect &&
        reply->error() != QNetworkReply::NoError && result.headers.status < 400)
      result.error = MakeError("http.network", "The network request failed.");
    const QUrl location = url.resolved(
        reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
    delete reply;
    if (result.error) return result;
    if (redirect) {
      if (redirects == policy_.max_redirects ||
          !AllowedRedirect(url, location, policy_)) {
        result.error =
            MakeError("http.redirect", "Unsafe or excessive redirect.");
        return result;
      }
      if (!SameOrigin(url, location)) {
        for (auto it = headers.begin(); it != headers.end();) {
          if (it.key().compare("if-range", Qt::CaseInsensitive) == 0)
            it = headers.erase(it);
          else
            ++it;
        }
      }
      url = location;
      continue;
    }
    if (result.headers.status >= 400 && !head)
      result.error =
          MakeError("http.status", "The source returned an HTTP error.");
    if (result.error || result.headers.status == 0) {
      if (!result.error)
        result.error = MakeError("http.network", "No HTTP response.");
    }
    return result;
  }
  return result;
}
}  // namespace narcissus::qt
