// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_MICROSOFT_H_
#define NARCISSUS_QT_ACCOUNTS_MICROSOFT_H_
#include "qt/accounts/oauth.h"
namespace narcissus::qt::accounts {
struct XboxToken {
  Secret token;
  Secret user_hash;
  QString xuid;  // Required for XSTS, may be absent from user-auth response.
  Expiry expiry;
};
struct MinecraftToken {
  Secret token;
  Expiry expiry;
};
Result<XboxToken> ParseXboxToken(QByteArrayView json, const QDateTime& now,
                                 bool xsts, const Limits& limits = {});
Result<MinecraftToken> ParseMinecraftToken(QByteArrayView json,
                                           const QDateTime& now,
                                           const Limits& limits = {});
Result<Entitlements> ParseEntitlements(QByteArrayView json,
                                       const Limits& limits = {});
Result<MinecraftProfile> ParseMinecraftProfile(QByteArrayView json,
                                               const Limits& limits = {});
// Five explicit, allowlisted provider exchanges after OAuth redemption. Only
// publishes an Account after tokens, matching Xbox hash, entitlement AND
// profile have passed; no fallback/fake Microsoft account on any failure.
Result<Account> CompleteMicrosoftAccount(OAuthTokens tokens,
                                         const MicrosoftConfig& config,
                                         AccountTransport& transport,
                                         Clock& clock,
                                         const Cancellation& cancellation,
                                         const Limits& limits = {});
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_MICROSOFT_H_
