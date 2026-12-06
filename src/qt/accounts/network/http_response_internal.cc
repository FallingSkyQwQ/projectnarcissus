// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/network/http_response_internal.h"

#include <QRegularExpression>
namespace narcissus::qt::accounts::internal {
namespace {
bool Token(QByteArrayView v) {
  if (v.empty()) return false;
  for (char c : v)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') ||
          QByteArrayView("!#$%&'*+-.^_`|~").contains(c)))
      return false;
  return true;
}
bool JsonType(const QByteArray& value) {
  const auto parts = value.toLower().split(';');
  if (parts[0].trimmed() != "application/json") return false;
  QSet<QByteArray> names;
  for (qsizetype i = 1; i < parts.size(); ++i) {
    const auto p = parts[i].trimmed();
    const auto eq = p.indexOf('=');
    if (eq <= 0) return false;
    const auto name = p.left(eq).trimmed();
    auto val = p.mid(eq + 1).trimmed();
    if (!Token(name) || names.contains(name)) return false;
    names.insert(name);
    if (val.startsWith('"') && val.endsWith('"') && val.size() >= 2)
      val = val.mid(1, val.size() - 2);
    if (!Token(val) || (name == "charset" && val != "utf-8")) return false;
  }
  return true;
}
}  // namespace
HttpResponseParser::HttpResponseParser(int max_body) : max_body_(max_body) {
  if (max_body <= 0 || max_body > 65536) Fail(NetworkFailure::kBounds);
}
HttpResponseParser::~HttpResponseParser() {
  line_.fill('\0');
  body_.fill('\0');
}
NetworkFailure HttpResponseParser::Fail(NetworkFailure f) {
  failure_ = f;
  body_.fill('\0');
  body_.clear();
  return f;
}
bool HttpResponseParser::complete() const {
  return failure_ == NetworkFailure::kNone && state_ == State::kDone;
}
Secret HttpResponseParser::TakeBody() {
  if (!complete()) return {};
  Secret out(body_);
  body_.fill('\0');
  body_.clear();
  return out;
}
NetworkFailure HttpResponseParser::Header(bool trailer) {
  const auto colon = line_.indexOf(':');
  if (colon <= 0 || !Token(QByteArrayView(line_).first(colon)))
    return Fail(NetworkFailure::kMalformed);
  const auto name = line_.left(colon).toLower();
  const auto value = line_.mid(colon + 1).trimmed();
  auto& fields = trailer ? trailers_ : fields_;
  if (fields.contains(name)) return Fail(NetworkFailure::kMalformed);
  fields.insert(name);
  if (trailer) {
    // Only benign extension trailers. No framing/routing/auth metadata.
    if (fields_.contains(name) || name == "content-length" ||
        name == "transfer-encoding" || name == "content-type" ||
        name == "content-encoding" || name == "host" || name == "location" ||
        name == "authorization" || name == "proxy-authenticate" ||
        name == "www-authenticate" || name == "set-cookie" ||
        name == "connection" || name == "trailer")
      return Fail(NetworkFailure::kMalformed);
    return NetworkFailure::kNone;
  }
  if (name == "content-length") {
    if (value.isEmpty() || value.size() > 10)
      return Fail(NetworkFailure::kMalformed);
    qint64 n = 0;
    for (char c : value) {
      if (c < '0' || c > '9') return Fail(NetworkFailure::kMalformed);
      n = n * 10 + c - '0';
      if (n > max_body_) return Fail(NetworkFailure::kBounds);
    }
    remaining_ = n;
    has_length_ = true;
    if (chunked_) return Fail(NetworkFailure::kMalformed);
  } else if (name == "transfer-encoding") {
    if (value.toLower() != "chunked" || has_length_)
      return Fail(NetworkFailure::kMalformed);
    chunked_ = true;
  } else if (name == "content-type") {
    if (!JsonType(value)) return Fail(NetworkFailure::kMalformed);
    json_ = true;
  } else if (name == "content-encoding" && value.toLower() != "identity") {
    return Fail(NetworkFailure::kMalformed);
  } else if (name == "location") {
    return Fail(NetworkFailure::kRedirect);
  }
  return NetworkFailure::kNone;
}
NetworkFailure HttpResponseParser::Line() {
  if (state_ == State::kStatus) {
    if (line_.size() < 13 || !line_.startsWith("HTTP/1.1 ") || line_[12] != ' ')
      return Fail(NetworkFailure::kMalformed);
    for (int i = 9; i < 12; ++i)
      if (line_[i] < '0' || line_[i] > '9')
        return Fail(NetworkFailure::kMalformed);
    status_ = (line_[9] - '0') * 100 + (line_[10] - '0') * 10 + line_[11] - '0';
    if (status_ >= 300 && status_ < 400) return Fail(NetworkFailure::kRedirect);
    if (status_ < 200 || status_ > 599 || status_ == 204 || status_ == 205)
      return Fail(NetworkFailure::kMalformed);
    state_ = State::kHeaders;
  } else if (state_ == State::kHeaders || state_ == State::kTrailers) {
    const bool trailer = state_ == State::kTrailers;
    if (line_.isEmpty()) {
      if (trailer)
        state_ = State::kDone;
      else {
        if (!json_) return Fail(NetworkFailure::kMalformed);
        state_ = chunked_      ? State::kChunkSize
                 : has_length_ ? (remaining_ ? State::kLength : State::kDone)
                               : State::kClose;
      }
    } else {
      if (++(trailer ? trailer_count_ : header_count_) > (trailer ? 16 : 64))
        return Fail(NetworkFailure::kBounds);
      if (auto f = Header(trailer); f != NetworkFailure::kNone) return f;
    }
  } else if (state_ == State::kChunkSize) {
    if (++chunks_ > 8192) return Fail(NetworkFailure::kBounds);
    const auto semi = line_.indexOf(';');
    const auto size = semi < 0 ? line_ : line_.left(semi);
    if (size.isEmpty() || size.size() > 16)
      return Fail(NetworkFailure::kMalformed);
    if (semi >= 0) {
      // RFC 9112 chunk extensions; strict ASCII, no bare whitespace/escapes.
      static const QRegularExpression ext(
          R"(\A(?:;[!#$%&'*+.^_`|~0-9A-Za-z-]+(?:=(?:[!#$%&'*+.^_`|~0-9A-Za-z-]+|"(?:[\x20-\x21\x23-\x5b\x5d-\x7e]|\\[\x20-\x7e])*"))?)*\z)");
      if (!ext.match(QString::fromLatin1(line_.mid(semi))).hasMatch())
        return Fail(NetworkFailure::kMalformed);
    }
    remaining_ = 0;
    for (char c : size) {
      int n = c >= '0' && c <= '9'   ? c - '0'
              : c >= 'a' && c <= 'f' ? c - 'a' + 10
              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                     : -1;
      if (n < 0) return Fail(NetworkFailure::kMalformed);
      remaining_ = remaining_ * 16 + n;
      if (remaining_ > max_body_ - body_.size())
        return Fail(NetworkFailure::kBounds);
    }
    state_ = remaining_ ? State::kChunkBody : State::kTrailers;
  }
  return NetworkFailure::kNone;
}
NetworkFailure HttpResponseParser::Feed(QByteArrayView bytes) {
  if (failure_ != NetworkFailure::kNone) return failure_;
  for (char c : bytes) {
    if (++wire_bytes_ > qint64(max_body_) * 8 + 32768)
      return Fail(NetworkFailure::kBounds);
    if (state_ == State::kDone) return Fail(NetworkFailure::kMalformed);
    if (state_ == State::kLength || state_ == State::kClose ||
        state_ == State::kChunkBody) {
      if (body_.size() >= max_body_) return Fail(NetworkFailure::kBounds);
      body_.append(c);
      if (state_ != State::kClose && --remaining_ == 0)
        state_ = state_ == State::kLength ? State::kDone : State::kChunkCr;
    } else if (state_ == State::kChunkCr) {
      if (c != '\r') return Fail(NetworkFailure::kMalformed);
      state_ = State::kChunkLf;
    } else if (state_ == State::kChunkLf) {
      if (c != '\n') return Fail(NetworkFailure::kMalformed);
      state_ = State::kChunkSize;
    } else {
      if (state_ == State::kStatus || state_ == State::kHeaders) {
        if (++header_bytes_ > 16384) return Fail(NetworkFailure::kBounds);
      } else if (state_ == State::kTrailers && ++trailer_bytes_ > 4096)
        return Fail(NetworkFailure::kBounds);
      if (c == '\n') {
        if (!line_.endsWith('\r')) return Fail(NetworkFailure::kMalformed);
        line_.chop(1);
        if (auto f = Line(); f != NetworkFailure::kNone) return f;
        line_.clear();
      } else {
        if (line_.endsWith('\r') ||
            (static_cast<unsigned char>(c) < 32 && c != '\r' && c != '\t') ||
            static_cast<unsigned char>(c) > 126)
          return Fail(NetworkFailure::kMalformed);
        if (line_.size() >= (state_ == State::kStatus ? 1024 : 4096))
          return Fail(NetworkFailure::kBounds);
        line_.append(c);
      }
    }
  }
  return NetworkFailure::kNone;
}
NetworkFailure HttpResponseParser::EndOfStream() {
  if (failure_ != NetworkFailure::kNone) return failure_;
  if (state_ == State::kClose) state_ = State::kDone;
  return complete() ? NetworkFailure::kNone : Fail(NetworkFailure::kTruncated);
}
}  // namespace narcissus::qt::accounts::internal
