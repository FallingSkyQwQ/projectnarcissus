// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/callback/exclusive_loopback_internal.h"
#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
namespace narcissus::qt::accounts::internal {
namespace {
#ifdef Q_OS_WIN
using Handle = SOCKET;
constexpr Handle kInvalid = INVALID_SOCKET;
void Close(Handle fd) { closesocket(fd); }
struct Winsock {
  Winsock() {
    WSADATA data{};
    valid = WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }
  ~Winsock() {
    if (valid) WSACleanup();
  }
  bool valid = false;
};
#else
using Handle = int;
constexpr Handle kInvalid = -1;
void Close(Handle fd) { close(fd); }
#endif
struct SocketGuard {
  Handle fd = kInvalid;
  ~SocketGuard() {
    if (fd != kInvalid) Close(fd);
  }
};
}  // namespace
bool ListenExclusiveLoopback(QTcpServer& server, bool ipv6, quint16 port) {
  if (server.isListening()) return false;
#ifdef Q_OS_WIN
  Winsock winsock;
  if (!winsock.valid) return false;
  SocketGuard socket{
      WSASocketW(ipv6 ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr,
                 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT)};
#else
  SocketGuard socket{
      ::socket(ipv6 ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP)};
#endif
  if (socket.fd == kInvalid) return false;
  const auto option = [&](int level, int name, int value) {
    return setsockopt(socket.fd, level, name,
                      reinterpret_cast<const char*>(&value),
                      sizeof(value)) == 0;
  };
#ifdef Q_OS_WIN
  if (!option(SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1)) return false;
  u_long nonblocking = 1;
  if (ioctlsocket(socket.fd, FIONBIO, &nonblocking) != 0) return false;
#else
  if (!option(SOL_SOCKET, SO_REUSEADDR, 0)) return false;
#ifdef SO_REUSEPORT
  if (!option(SOL_SOCKET, SO_REUSEPORT, 0)) return false;
#endif
  const auto flags = fcntl(socket.fd, F_GETFL, 0);
  if (flags < 0 || fcntl(socket.fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
      fcntl(socket.fd, F_SETFD, FD_CLOEXEC) < 0)
    return false;
#endif
  if (ipv6) {
    if (!option(IPPROTO_IPV6, IPV6_V6ONLY, 1)) return false;
    sockaddr_in6 address{};
    address.sin6_family = AF_INET6;
    address.sin6_addr = in6addr_loopback;
    address.sin6_port = htons(port);
    if (::bind(socket.fd, reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) != 0)
      return false;
  } else {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (::bind(socket.fd, reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) != 0)
      return false;
  }
  if (::listen(socket.fd, 4) != 0) return false;
  // Valid, listening, nonblocking native descriptor. Qt takes ownership on
  // adoption; do not close twice if its socket engine rejects initialization.
  const auto fd = socket.fd;
  socket.fd = kInvalid;
  if (!server.setSocketDescriptor(static_cast<qintptr>(fd))) {
    server.close();
    return false;
  }
  if (server.serverAddress() != QHostAddress(ipv6 ? "::1" : "127.0.0.1")) {
    server.close();
    return false;
  }
  return true;
}
}  // namespace narcissus::qt::accounts::internal
