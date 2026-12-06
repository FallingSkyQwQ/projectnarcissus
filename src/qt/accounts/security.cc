// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/security.h"

#include <QByteArray>
#include <QRandomGenerator>
#include <algorithm>
#include <utility>
namespace narcissus::qt::accounts {
Secret::Secret(QByteArrayView bytes) {
  if (!bytes.empty()) bytes_.assign(bytes.begin(), bytes.end());
}
Secret::Secret(Secret&& other) noexcept { bytes_.swap(other.bytes_); }
Secret& Secret::operator=(Secret&& other) noexcept {
  if (this != &other) {
    Clear();
    bytes_.swap(other.bytes_);
  }
  return *this;
}
Secret::~Secret() { Clear(); }
void Secret::Clear() {
  volatile char* data = bytes_.data();
  for (size_t i = 0; i < bytes_.size(); ++i) data[i] = 0;
  bytes_.clear();
}
QByteArrayView Secret::TransportView() const {
  return {bytes_.data(), qsizetype(bytes_.size())};
}
QDebug operator<<(QDebug debug, const Secret&) {
  QDebugStateSaver saver(debug);
  return debug.nospace() << "[redacted]";
}
bool ConstantTimeEqual(QByteArrayView a, QByteArrayView b) {
  constexpr qsizetype kMaximum = 16384;
  if (a.size() > kMaximum || b.size() > kMaximum) return false;
  volatile quint32 different = quint32(a.size() ^ b.size());
  for (qsizetype i = 0; i < kMaximum; ++i) {
    const auto left = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
    const auto right = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
    different = different | quint32(left ^ right);
  }
  return different == 0;
}
Secret RandomUrlSecret() {
  quint32 words[8];
  QRandomGenerator::system()->fillRange(words);
  QByteArray raw(reinterpret_cast<const char*>(words), sizeof(words));
  auto encoded = raw.toBase64(QByteArray::Base64UrlEncoding |
                              QByteArray::OmitTrailingEquals);
  Secret result(encoded);
  raw.fill(0);
  encoded.fill(0);
  volatile quint32* wipe = words;
  for (int i = 0; i < 8; ++i) wipe[i] = 0;
  return result;
}
}  // namespace narcissus::qt::accounts
