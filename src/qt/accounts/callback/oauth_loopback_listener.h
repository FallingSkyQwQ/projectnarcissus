// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_CALLBACK_OAUTH_LOOPBACK_LISTENER_H_
#define NARCISSUS_QT_ACCOUNTS_CALLBACK_OAUTH_LOOPBACK_LISTENER_H_
#include <QObject>
#include <memory>
#include <optional>

#include "qt/accounts/oauth.h"
namespace narcissus::qt::accounts {
struct LoopbackLimits {
  // Only tightening is accepted. Session expiry is monotonic as well as UTC.
  int lifetime_ms = 300000;
  int idle_ms = 2000;
  int connection_ms = 5000;
  int request_bytes = 16384;
  int connections = 4;
  int accepted_connections = 32;
};
struct OAuthLoopbackStart {
  MicrosoftConfig config;
  QUrl authorization_url;  // Explicit handoff only; contains state, NEVER log.
};
// Affinity-thread event-driven service; construction does not bind or browse.
// Both exact loopback interfaces must bind the same port or Start fails closed.
// One successful Start per instance; Finished has no secret/queued payload.
class OAuthLoopbackListener final : public QObject {
  Q_OBJECT
 public:
  explicit OAuthLoopbackListener(QObject* parent = nullptr);
  ~OAuthLoopbackListener() override;
  Result<OAuthLoopbackStart> Start(MicrosoftConfig config,
                                   const LoopbackLimits& limits = {});
  void Cancel();
  bool listening() const;
  bool finished() const;
  quint16 port() const;
  AccountError error() const;
  std::optional<OAuthGrant> TakeGrant();  // Move-only, exactly one take.
 signals:
  void Finished();

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_CALLBACK_OAUTH_LOOPBACK_LISTENER_H_
