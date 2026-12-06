// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_NETWORK_HTTP_RESPONSE_INTERNAL_H_
#define NARCISSUS_QT_ACCOUNTS_NETWORK_HTTP_RESPONSE_INTERNAL_H_
#include <QSet>

#include "qt/accounts/network/secure_transport.h"
namespace narcissus::qt::accounts::internal {
// Feed at most 4096 bytes per IO iteration; all bounds applied before append.
// Conservative HTTP/1.1 subset: no interim responses or transfer codings other
// than chunked; charset UTF-8. Reject duplicate fields, even equal CL values.
class HttpResponseParser {
 public:
  explicit HttpResponseParser(int max_body);
  ~HttpResponseParser();
  NetworkFailure Feed(QByteArrayView bytes);
  NetworkFailure EndOfStream();
  bool complete() const;
  int status() const { return status_; }
  Secret TakeBody();

 private:
  enum class State {
    kStatus,
    kHeaders,
    kLength,
    kClose,
    kChunkSize,
    kChunkBody,
    kChunkCr,
    kChunkLf,
    kTrailers,
    kDone
  };
  NetworkFailure Line();
  NetworkFailure Header(bool trailer);
  NetworkFailure Fail(NetworkFailure failure);
  State state_ = State::kStatus;
  NetworkFailure failure_ = NetworkFailure::kNone;
  int max_body_, status_ = 0, header_bytes_ = 0, header_count_ = 0;
  int trailer_bytes_ = 0, trailer_count_ = 0, chunks_ = 0;
  qint64 wire_bytes_ = 0, remaining_ = 0;
  bool has_length_ = false, chunked_ = false, json_ = false;
  QByteArray line_, body_;
  QSet<QByteArray> fields_, trailers_;
};
}  // namespace narcissus::qt::accounts::internal
#endif  // NARCISSUS_QT_ACCOUNTS_NETWORK_HTTP_RESPONSE_INTERNAL_H_
