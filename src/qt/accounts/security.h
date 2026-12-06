// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_SECURITY_H_
#define NARCISSUS_QT_ACCOUNTS_SECURITY_H_
#include <QByteArrayView>
#include <QDateTime>
#include <QDebug>
#include <atomic>
#include <vector>
namespace narcissus::qt::accounts {
// Move-only, no implicit string/JSON conversion. Wipes its owned storage.
// Explicit transport views are short-lived and must never be logged/persisted.
// Qt JSON/form intermediates can still make plaintext copies: this is best-
// effort memory hygiene, not a claim of locked memory or whole-process wiping.
class Secret {
 public:
  Secret() = default;
  explicit Secret(QByteArrayView bytes);
  Secret(const Secret&) = delete;
  Secret& operator=(const Secret&) = delete;
  Secret(Secret&& other) noexcept;
  Secret& operator=(Secret&& other) noexcept;
  ~Secret();
  QByteArrayView TransportView() const;
  bool empty() const { return bytes_.empty(); }
  void Clear();

 private:
  std::vector<char> bytes_;
};
QDebug operator<<(QDebug debug, const Secret& secret);
// Fixed maximum scan, no early exit based on content or differing lengths.
// Not a hardware/optimizing-compiler side-channel certification.
bool ConstantTimeEqual(QByteArrayView a, QByteArrayView b);
Secret RandomUrlSecret();  // 256 bits from OS-backed QRandomGenerator::system.
class Cancellation {
 public:
  void Cancel() { canceled_.store(true, std::memory_order_release); }
  bool canceled() const { return canceled_.load(std::memory_order_acquire); }

 private:
  std::atomic_bool canceled_{false};
};
class Clock {
 public:
  virtual ~Clock() = default;
  virtual QDateTime NowUtc() const = 0;
};
class SystemClock final : public Clock {
 public:
  QDateTime NowUtc() const override { return QDateTime::currentDateTimeUtc(); }
};
}  // namespace narcissus::qt::accounts
#endif  // NARCISSUS_QT_ACCOUNTS_SECURITY_H_
