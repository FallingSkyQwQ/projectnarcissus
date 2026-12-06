// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_ACCOUNT_TYPES_H_
#define NARCISSUS_QT_ACCOUNTS_ACCOUNT_TYPES_H_
#include <QDateTime>
#include <QString>
#include <QUrl>
#include <optional>
#include <vector>

#include "qt/accounts/security.h"
namespace narcissus::qt::accounts {
enum class AccountKind { kOffline, kMicrosoft, kAuthlib };
enum class Stage {
  kNone,
  kOAuth,
  kXbox,
  kXsts,
  kMinecraftToken,
  kEntitlements,
  kProfile,
  kAuthlibMetadata,
  kAuthlibAuth,
  kAuthlibRefresh,
  kCredentialStore
};
enum class ErrorCode {
  kNone,
  kInvalidConfig,
  kInvalidInput,
  kBounds,
  kMalformed,
  kStateMismatch,
  kReplay,
  kExpired,
  kCanceled,
  kTransport,
  kRedirect,
  kProvider,
  kMissingField,
  kIdentityMismatch,
  kNotEntitled,
  kProfileMissing,
  kUnsupported,
  kCredentialMissing,
  kStoreUnavailable
};
// Only allowlisted codes, never provider descriptions, bodies, URLs or tokens.
enum class ProviderError {
  kNone,
  kUnknown,
  kAccessDenied,
  kInvalidGrant,
  kInvalidClient,
  kInvalidScope,
  kInteractionRequired,
  kTemporarilyUnavailable,
  kXboxNoAccount,
  kXboxRegion,
  kXboxAdultVerification,
  kXboxChild,
  kForbiddenOperation,
  kIllegalArgument,
  kUnauthorized,
  kNotFound
};
struct AccountError {
  ErrorCode code = ErrorCode::kNone;
  Stage stage = Stage::kNone;
  ProviderError provider = ProviderError::kNone;
  explicit operator bool() const { return code != ErrorCode::kNone; }
};
template <typename T>
struct Result {
  T value{};
  AccountError error{};
  explicit operator bool() const { return !error; }
};
struct Profile {
  QString uuid;  // Canonical lowercase, unhyphenated UUID.
  QString name;
  bool operator==(const Profile&) const = default;
};
struct Appearance {
  QString id;
  QUrl url;
  bool active = false;
  QString variant;  // CLASSIC/SLIM for skins, empty for capes.
};
struct MinecraftProfile {
  Profile identity;
  std::vector<Appearance> skins, capes;
};
struct Identity {
  AccountKind kind = AccountKind::kOffline;
  Profile profile;
  QString provider_id;  // Authlib origin/base or Microsoft consumers authority.
  QString xuid;
};
struct Expiry {
  // Unknown is not infinite; authlib and OAuth refresh tokens do not advertise
  // an expiry. Integration must validate/refresh them instead of guessing.
  std::optional<QDateTime> at;
  bool UsableAt(const QDateTime& now, int leeway_seconds = 30) const;
};
struct Credentials {
  Secret access_token;
  Secret refresh_token;
  Secret client_token;  // authlib only
  Expiry access_expiry;
  Expiry refresh_expiry;
};
struct Entitlements {
  bool owns_java = false;
  std::vector<QString> items;
};
struct Account {
  Identity identity;
  Credentials credentials;
  Entitlements entitlements;
  std::optional<MinecraftProfile> minecraft_profile;
};
struct Limits {
  int json_bytes = 65536;
  int json_depth = 8;
  int json_nodes = 2048;
  int string_bytes = 16384;
  int form_bytes = 8192;
  int callback_bytes = 16384;
  int profiles = 64;
  int entries = 128;
  int token_lifetime_seconds = 30 * 24 * 3600;
  int timeout_ms = 30000;
};
Result<Identity> DeterministicOfflineIdentity(const QString& name);
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_ACCOUNT_TYPES_H_
