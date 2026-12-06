// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_NETWORK_SECURE_TRANSPORT_H_
#define NARCISSUS_QT_ACCOUNTS_NETWORK_SECURE_TRANSPORT_H_
#include "qt/accounts/transport.h"
namespace narcissus::qt::accounts {
// Safe diagnostics only: never socket error strings, URLs, headers or bodies.
enum class NetworkFailure {
  kNone,
  kWrongThread,
  kInvalidRequest,
  kCanceled,
  kDeadline,
  kIdle,
  kDns,
  kUnsafeAddress,
  kTls,
  kIo,
  kMalformed,
  kTruncated,
  kRedirect,
  kBounds
};
struct SecureTransportResult {
  Result<TransportResponse> response;
  NetworkFailure failure = NetworkFailure::kNone;
};
// Stateless synchronous worker-only adapter. No runtime backend, proxy, trust,
// destination or security-policy overrides. Each call owns one direct socket.
class SecureAccountTransport final : public AccountTransport {
 public:
  Result<TransportResponse> Send(const TransportRequest& request,
                                 const Cancellation& cancellation) override;
  SecureTransportResult SendDetailed(const TransportRequest& request,
                                     const Cancellation& cancellation);
};
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_NETWORK_SECURE_TRANSPORT_H_
