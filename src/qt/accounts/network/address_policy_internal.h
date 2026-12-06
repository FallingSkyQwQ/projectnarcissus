// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_NETWORK_ADDRESS_POLICY_INTERNAL_H_
#define NARCISSUS_QT_ACCOUNTS_NETWORK_ADDRESS_POLICY_INTERNAL_H_
#include <QHostAddress>
namespace narcissus::qt::accounts::internal {
// Conservative IANA special-purpose exclusion, including global special-use
// exceptions. IPv6 only ordinary global-unicast 2000::/3, never transition IPs.
bool GlobalAccountAddress(const QHostAddress& address);
}  // namespace narcissus::qt::accounts::internal
#endif  // NARCISSUS_QT_ACCOUNTS_NETWORK_ADDRESS_POLICY_INTERNAL_H_
