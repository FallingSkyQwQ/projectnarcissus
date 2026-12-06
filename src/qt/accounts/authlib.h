// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_AUTHLIB_H_
#define NARCISSUS_QT_ACCOUNTS_AUTHLIB_H_
#include "qt/accounts/transport.h"
namespace narcissus::qt::accounts {
struct AuthlibMetadata {
  QUrl base;
  QString server_name, implementation_name, implementation_version;
  QUrl homepage, registration;
  QStringList skin_domains;
  QByteArray signature_public_key_der;  // Parsed SPKI, NOT verified/trusted.
  bool non_email_login = false;
};
class ProfileSignatureVerifier {
 public:
  virtual ~ProfileSignatureVerifier() = default;
  // Future real cryptographic adapter. No permissive default/mock in
  // production.
  virtual bool Verify(QByteArrayView public_key_der, QByteArrayView payload,
                      QByteArrayView signature) const = 0;
};
struct AuthlibSession {
  QUrl approved_base;  // Bound by AuthenticateAuthlib; raw parser alone is
                       // unbound.
  Credentials credentials;
  std::vector<Profile> available_profiles;
  std::optional<Profile> selected_profile;  // Absent is NOT a playable account.
};
Result<AuthlibMetadata> ParseAuthlibMetadata(const QUrl& base,
                                             QByteArrayView json,
                                             const Limits& limits = {});
Result<AuthlibSession> ParseAuthlibAuthenticate(
    QByteArrayView json, const Secret& expected_client_token,
    const Limits& limits = {});
Result<AuthlibSession> ParseAuthlibRefresh(
    QByteArrayView json, const Secret& expected_client_token,
    const std::optional<Profile>& expected_profile, const Limits& limits = {});
Result<AuthlibMetadata> FetchAuthlibMetadata(const QUrl& base,
                                             AccountTransport& transport,
                                             const Cancellation& cancellation,
                                             const Limits& limits = {});
Result<AuthlibSession> AuthenticateAuthlib(
    const QUrl& base, const Secret& username, const Secret& password,
    const Secret& client_token, AccountTransport& transport,
    const Cancellation& cancellation, const Limits& limits = {});
Result<AuthlibSession> RefreshAuthlib(const QUrl& base,
                                      const AuthlibSession& session,
                                      const std::optional<Profile>& selection,
                                      AccountTransport& transport,
                                      const Cancellation& cancellation,
                                      const Limits& limits = {});
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_AUTHLIB_H_
