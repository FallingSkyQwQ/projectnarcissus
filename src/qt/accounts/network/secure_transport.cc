// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/network/secure_transport.h"

#include "qt/accounts/network/network_io_internal.h"
namespace narcissus::qt::accounts {
Result<TransportResponse> SecureAccountTransport::Send(
    const TransportRequest& r, const Cancellation& c) {
  return SendDetailed(r, c).response;
}
SecureTransportResult SecureAccountTransport::SendDetailed(
    const TransportRequest& r, const Cancellation& c) {
  return internal::ExchangeNative(r, c);
}
}  // namespace narcissus::qt::accounts
