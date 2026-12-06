// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_NETWORK_NETWORK_IO_INTERNAL_H_
#define NARCISSUS_QT_ACCOUNTS_NETWORK_NETWORK_IO_INTERNAL_H_
#include <QElapsedTimer>
#include <QHostAddress>

#include "qt/accounts/network/secure_transport.h"
namespace narcissus::qt::accounts::internal {
// Narrow internal engine seam, not configurable on SecureAccountTransport.
// Test doubles exercise framing/pinning contracts, NOT TLS verification.
class MonotonicTime {
 public:
  virtual ~MonotonicTime() = default;
  virtual qint64 Milliseconds() const = 0;
};
class RealMonotonicTime final : public MonotonicTime {
 public:
  RealMonotonicTime() { timer_.start(); }
  qint64 Milliseconds() const override { return timer_.elapsed(); }

 private:
  QElapsedTimer timer_;
};
class IoBudget {
 public:
  IoBudget(MonotonicTime& time, const Cancellation& cancel, int total_ms);
  NetworkFailure Check() const;
  int Slice() const;
  void Progress();

 private:
  MonotonicTime& time_;
  const Cancellation& cancel_;
  qint64 start_, last_;
  int total_;
};
enum class SocketPhase { kConnected, kEncrypted };
// Worker-affinity signal-driven wait shared by the native adapter and narrow
// Qt socket-phase tests. Does not initiate connections or change TLS policy.
// Never calls destructive waitForConnected / waitForEncrypted short waits.
NetworkFailure AwaitSocketPhase(QAbstractSocket& socket, SocketPhase phase,
                                IoBudget& budget);
struct DnsResult {
  QList<QHostAddress> addresses;
  NetworkFailure failure = NetworkFailure::kNone;
};
class AccountDns {
 public:
  virtual ~AccountDns() = default;
  virtual DnsResult Resolve(const QString& host, IoBudget& budget) = 0;
};
struct ChannelRead {
  QByteArray bytes;
  bool eof = false;
  NetworkFailure failure = NetworkFailure::kNone;
};
class AccountChannel {
 public:
  virtual ~AccountChannel() = default;
  virtual NetworkFailure Encrypt(const QHostAddress& pinned, quint16 port,
                                 const QString& peer_name,
                                 IoBudget& budget) = 0;
  virtual NetworkFailure Write(QByteArrayView bytes, IoBudget& budget) = 0;
  virtual ChannelRead Read(IoBudget& budget) = 0;
  virtual void Abort() = 0;
};
SecureTransportResult ExchangePinned(const TransportRequest& request,
                                     const Cancellation& cancel,
                                     AccountDns& dns, AccountChannel& channel,
                                     MonotonicTime& time);
SecureTransportResult ExchangeNative(const TransportRequest& request,
                                     const Cancellation& cancel);
}  // namespace narcissus::qt::accounts::internal
#endif  // NARCISSUS_QT_ACCOUNTS_NETWORK_NETWORK_IO_INTERNAL_H_
