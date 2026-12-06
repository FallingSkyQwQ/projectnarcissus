// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/account_types.h"

#include "qt/accounts/credential_store.h"
#include "qt/accounts/protocol_validation.h"
#include "qt/accounts/transport.h"
#include "qt/versions/launch_arguments.h"
namespace narcissus::qt::accounts {
bool Expiry::UsableAt(const QDateTime& now, int leeway_seconds) const {
  const auto threshold = now.addSecs(leeway_seconds);
  return threshold.isValid() && at && at->isValid() && now.isValid() &&
         leeway_seconds >= 0 && leeway_seconds <= 3600 && threshold < *at;
}
bool ValidCredentialKey(const CredentialKey& key) {
  QString canonical;
  if (!internal::ProfileId(key.profile_uuid, &canonical) ||
      canonical != key.profile_uuid)
    return false;
  if (key.kind == AccountKind::kMicrosoft)
    return key.provider_id == "https://login.microsoftonline.com/consumers";
  return key.kind == AccountKind::kAuthlib &&
         ValidAuthlibBase(QUrl(key.provider_id, QUrl::StrictMode));
}
Result<Identity> DeterministicOfflineIdentity(const QString& name) {
  const auto offline = MinecraftOfflineIdentity(name);
  if (!offline) return {{}, {ErrorCode::kInvalidInput}};
  return {{AccountKind::kOffline,
           {QString(offline.value.uuid).remove('-'), offline.value.player_name},
           {},
           {}},
          {}};
}
}  // namespace narcissus::qt::accounts
