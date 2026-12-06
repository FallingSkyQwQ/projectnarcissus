// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/network/address_policy_internal.h"
namespace narcissus::qt::accounts::internal {
bool GlobalAccountAddress(const QHostAddress& a) {
  if (!a.scopeId().isEmpty()) return false;
  if (a.protocol() == QAbstractSocket::IPv4Protocol) {
    static const char* const excluded[] = {
        "0.0.0.0/8",       "10.0.0.0/8",     "100.64.0.0/10",
        "127.0.0.0/8",     "169.254.0.0/16", "172.16.0.0/12",
        "192.0.0.0/24",    "192.0.2.0/24",   "192.31.196.0/24",
        "192.52.193.0/24", "192.88.99.0/24", "192.168.0.0/16",
        "192.175.48.0/24", "198.18.0.0/15",  "198.51.100.0/24",
        "203.0.113.0/24",  "224.0.0.0/3"};
    for (const auto* net : excluded)
      if (a.isInSubnet(QHostAddress::parseSubnet(QString::fromLatin1(net))))
        return false;
    return true;
  }
  if (a.protocol() != QAbstractSocket::IPv6Protocol ||
      !a.isInSubnet(QHostAddress("2000::"), 3))
    return false;
  static const char* const excluded[] = {"2001::/23", "2001:db8::/32",
                                         "2002::/16", "2620:4f:8000::/48",
                                         "3fff::/20"};
  for (const auto* net : excluded)
    if (a.isInSubnet(QHostAddress::parseSubnet(QString::fromLatin1(net))))
      return false;
  return true;
}
}  // namespace narcissus::qt::accounts::internal
