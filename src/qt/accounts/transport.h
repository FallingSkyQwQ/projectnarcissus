// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_TRANSPORT_H_
#define NARCISSUS_QT_ACCOUNTS_TRANSPORT_H_
#include <QUrl>

#include "qt/accounts/account_types.h"
namespace narcissus::qt::accounts {
enum class Endpoint {
  kMicrosoftToken,
  kXbox,
  kXsts,
  kMinecraftToken,
  kEntitlements,
  kProfile,
  kAuthlibMetadata,
  kAuthlibAuthenticate,
  kAuthlibRefresh
};
enum class HttpMethod { kGet, kPost };
enum class MediaType { kNone, kJson, kForm };
struct TransportRequest {
  Endpoint endpoint = Endpoint::kMicrosoftToken;
  QUrl url;
  QUrl authlib_base;  // Explicit user-approved base, not provider-discovered.
  HttpMethod method = HttpMethod::kPost;
  MediaType content_type = MediaType::kJson;
  Secret body;
  Secret bearer_token;
  int max_response_bytes = 65536;
  int timeout_ms = 30000;
};
struct TransportResponse {
  int status = 0;
  QUrl effective_url;  // Mandatory: MUST be identical to the requested URL.
  bool redirect_seen = false;
  bool complete = false;  // False on truncation, deadline or canceled reads.
  MediaType content_type = MediaType::kNone;
  Secret body;
};
// Separate from the public-GET HttpClient. Future production adapter MUST:
// - disable redirects (all 3xx fail), cookies, ambient auth, caching and
// logging;
// - enforce TLS verification, explicit host policy, bounded *streaming* reads,
//   deadlines and cancellation (including during reads), not just after Send;
// - never forward Authorization/body on a redirected/retried URL;
// - reject authlib DNS answers targeting loopback/private/link-local networks.
// No retries, browser, listener or QNetworkAccessManager is created here.
class AccountTransport {
 public:
  virtual ~AccountTransport() = default;
  virtual Result<TransportResponse> Send(const TransportRequest& request,
                                         const Cancellation& cancellation) = 0;
};
QUrl ProviderUrl(Endpoint endpoint);
bool ValidAuthlibBase(const QUrl& base);
QUrl AuthlibUrl(const QUrl& base, Endpoint endpoint);
AccountError ValidateRequest(const TransportRequest& request,
                             const Limits& limits = {});
Stage EndpointStage(Endpoint endpoint);
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_TRANSPORT_H_
