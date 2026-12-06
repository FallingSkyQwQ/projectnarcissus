// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_OAUTH_H_
#define NARCISSUS_QT_ACCOUNTS_OAUTH_H_
#include <QHostAddress>

#include "qt/accounts/transport.h"
namespace narcissus::qt::accounts {
struct MicrosoftConfig {
  QString client_id;  // Public runtime input. No embedded ID or client_secret.
  QUrl redirect_uri;  // http://localhost[:port][/], registered by the user.
};
bool ValidMicrosoftConfig(const MicrosoftConfig& config);
QString MicrosoftScopes();
Result<QByteArray> PkceChallenge(const Secret& verifier);
struct OAuthGrant {
  MicrosoftConfig config;
  Secret code;
  Secret verifier;
  Expiry expiry;
};
// Pure request parser and single-use session; NO listening socket or browser.
// Caller must bind the peer address to the accepted socket, not
// X-Forwarded-For.
class OAuthSession {
 public:
  OAuthSession() = default;
  OAuthSession(const OAuthSession&) = delete;
  OAuthSession& operator=(const OAuthSession&) = delete;
  OAuthSession(OAuthSession&& other) noexcept;
  OAuthSession& operator=(OAuthSession&& other) noexcept;
  static Result<OAuthSession> Begin(MicrosoftConfig config,
                                    const QDateTime& now);
  // Contains one-time CSRF state: explicit browser handoff only, never log.
  Result<QUrl> AuthorizationUrl(const QDateTime& now) const;
  Result<OAuthGrant> ConsumeCallback(QByteArrayView raw_http,
                                     const QHostAddress& peer,
                                     const QDateTime& now,
                                     const Limits& limits = {});
  void Cancel();
  // Non-secret state query for socket-bound callback lifecycle orchestration.
  bool pending() const { return status_ == State::kAwaiting; }

 private:
  enum class State { kEmpty, kAwaiting, kConsumed, kCanceled };
  MicrosoftConfig config_;
  Secret verifier_, state_;
  Expiry expiry_;
  State status_ = State::kEmpty;
};
struct OAuthTokens {
  Secret access_token;
  Secret refresh_token;
  Expiry access_expiry;
  Expiry refresh_expiry;  // Unknown, never inferred from expires_in.
};
Result<OAuthTokens> ParseOAuthTokens(QByteArrayView json, const QDateTime& now,
                                     const Limits& limits = {});
// Consumes the grant even on failure. Retrying a used code is not supported.
Result<OAuthTokens> RedeemOAuthGrant(OAuthGrant grant,
                                     AccountTransport& transport, Clock& clock,
                                     const Cancellation& cancellation,
                                     const Limits& limits = {});
Result<OAuthTokens> RefreshOAuthTokens(const MicrosoftConfig& config,
                                       const Secret& refresh_token,
                                       AccountTransport& transport,
                                       Clock& clock,
                                       const Cancellation& cancellation,
                                       const Limits& limits = {});
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_OAUTH_H_
