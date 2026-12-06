// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_CALLBACK_EXCLUSIVE_LOOPBACK_INTERNAL_H_
#define NARCISSUS_QT_ACCOUNTS_CALLBACK_EXCLUSIVE_LOOPBACK_INTERNAL_H_
#include <QTcpServer>
namespace narcissus::qt::accounts::internal {
// Creates only exact 127.0.0.1 / ::1 sockets, never wildcard interfaces.
// Windows exclusive binding, Unix no address/port reuse; IPv6-only socket.
bool ListenExclusiveLoopback(QTcpServer& server, bool ipv6, quint16 port);
}  // namespace narcissus::qt::accounts::internal
#endif  // NARCISSUS_QT_ACCOUNTS_CALLBACK_EXCLUSIVE_LOOPBACK_INTERNAL_H_
