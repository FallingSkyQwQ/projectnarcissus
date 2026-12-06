// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_CREDENTIAL_STORE_H_
#define NARCISSUS_QT_ACCOUNTS_CREDENTIAL_STORE_H_
#include "qt/accounts/account_types.h"
namespace narcissus::qt::accounts {
struct CredentialKey {
  AccountKind kind = AccountKind::kMicrosoft;
  QString provider_id;
  QString profile_uuid;
};
bool ValidCredentialKey(const CredentialKey& key);
// Production adapter is intentionally NOT implemented in this bounded block.
// Never fall back to QSettings/JSON/plaintext. No ambient store instantiation.
// Implementations must validate keys, redact failures, use OS-protected storage
// and atomic replacement, and distinguish absent/revoked/unavailable results.
class SecureCredentialStore {
 public:
  virtual ~SecureCredentialStore() = default;
  virtual Result<Credentials> Read(const CredentialKey& key) = 0;
  virtual AccountError Write(const CredentialKey& key,
                             const Credentials& value) = 0;
  virtual AccountError Erase(const CredentialKey& key) = 0;
};
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_CREDENTIAL_STORE_H_
