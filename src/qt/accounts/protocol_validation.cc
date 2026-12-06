// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/protocol_validation.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringConverter>
#include <cmath>

#include "qt/versions/launch_arguments.h"
#include "qt/versions/metadata_validation.h"
namespace narcissus::qt::accounts::internal {
bool ValidLimits(const Limits& l) {
  const Limits cap;
  return l.json_bytes > 0 && l.json_bytes <= cap.json_bytes &&
         l.json_depth > 0 && l.json_depth <= cap.json_depth &&
         l.json_nodes > 0 && l.json_nodes <= cap.json_nodes &&
         l.string_bytes > 0 && l.string_bytes <= cap.string_bytes &&
         l.form_bytes > 0 && l.form_bytes <= cap.form_bytes &&
         l.callback_bytes > 0 && l.callback_bytes <= cap.callback_bytes &&
         l.profiles > 0 && l.profiles <= cap.profiles && l.entries > 0 &&
         l.entries <= cap.entries && l.token_lifetime_seconds > 0 &&
         l.token_lifetime_seconds <= cap.token_lifetime_seconds &&
         l.timeout_ms > 0 && l.timeout_ms <= cap.timeout_ms;
}
bool Text(const QString& text, int maximum, bool allow_empty) {
  if ((!allow_empty && text.isEmpty()) || text.size() > maximum ||
      text.toUtf8().size() > maximum)
    return false;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const auto c = text[i];
    if (c.unicode() < 32 || c.unicode() == 127) return false;
    if (c.isHighSurrogate()) {
      if (i + 1 >= text.size() || !text[i + 1].isLowSurrogate()) return false;
      ++i;  // One legal non-BMP scalar represented by a UTF-16 pair.
    } else if (c.isLowSurrogate()) {
      return false;
    }
  }
  return true;
}
bool Token(const QString& text, const Limits& limits) {
  if (text.isEmpty() || text.size() > limits.string_bytes) return false;
  for (const auto c : text)
    if (c.unicode() < 33 || c.unicode() > 126) return false;
  return true;
}
bool Token(const Secret& secret, const Limits& limits) {
  const auto bytes = secret.TransportView();
  if (bytes.empty() || bytes.size() > limits.string_bytes) return false;
  for (const auto c : bytes)
    if (static_cast<unsigned char>(c) < 33 ||
        static_cast<unsigned char>(c) > 126)
      return false;
  return true;
}
bool SecretText(const Secret& secret, int maximum) {
  const auto bytes = secret.TransportView();
  if (bytes.empty() || bytes.size() > maximum) return false;
  QStringDecoder utf8(QStringDecoder::Utf8);
  const QString text = utf8(bytes);
  return !utf8.hasError() && Text(text, maximum);
}
bool Digits(const QString& text, int maximum) {
  if (text.isEmpty() || text.size() > maximum) return false;
  for (const auto c : text)
    if (c < u'0' || c > u'9') return false;
  return true;
}
bool Https(const QUrl& url) {
  return url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
         url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment() &&
         (url.port() == -1 || url.port() == 443) &&
         url.toEncoded().size() <= 2048;
}
bool ProfileId(const QString& text, QString* canonical) {
  static const QRegularExpression uuid("\\A[0-9a-fA-F]{32}\\z");
  if (!uuid.match(text).hasMatch() || text == QString(32, '0')) return false;
  *canonical = text.toLower();
  return true;
}
Result<Profile> ReadProfile(const QJsonObject& o, Stage stage) {
  Profile p;
  if (!o.value("id").isString() ||
      !ProfileId(o.value("id").toString(), &p.uuid) ||
      !o.value("name").isString())
    return {{}, {ErrorCode::kMalformed, stage}};
  p.name = o.value("name").toString();
  if (!MinecraftOfflineIdentity(p.name))
    return {{}, {ErrorCode::kMalformed, stage}};
  return {p, {}};
}
namespace {
bool StringBounds(const QJsonValue& v, int maximum) {
  if (v.isString()) return v.toString().toUtf8().size() <= maximum;
  if (v.isObject()) {
    const auto o = v.toObject();
    for (auto it = o.begin(); it != o.end(); ++it)
      if (it.key().toUtf8().size() > 128 || !StringBounds(it.value(), maximum))
        return false;
  } else if (v.isArray()) {
    for (const auto& item : v.toArray())
      if (!StringBounds(item, maximum)) return false;
  }
  return true;
}
int Hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
std::optional<QString> Decode(QByteArrayView bytes, int maximum) {
  QByteArray out;
  for (qsizetype i = 0; i < bytes.size(); ++i) {
    char c = bytes[i];
    if (c == '%') {
      if (i + 2 >= bytes.size() || Hex(bytes[i + 1]) < 0 ||
          Hex(bytes[i + 2]) < 0)
        return {};
      c = char((Hex(bytes[i + 1]) << 4) | Hex(bytes[i + 2]));
      i += 2;
    } else if (c == '+')
      c = ' ';
    out.append(c);
  }
  QStringDecoder utf8(QStringDecoder::Utf8);
  const QString text = utf8(out);
  if (utf8.hasError() || !Text(text, maximum, true)) return {};
  return text;
}
}  // namespace
Result<QJsonObject> ReadJson(QByteArrayView bytes, Stage stage,
                             const Limits& l) {
  if (!ValidLimits(l) || bytes.empty() || bytes.size() > l.json_bytes)
    return {{}, {ErrorCode::kBounds, stage}};
  MetadataLimits limits;
  limits.max_json_bytes = l.json_bytes;
  limits.max_json_depth = l.json_depth;
  limits.max_json_nodes = l.json_nodes;
  // Existing core pre-allocation scanner rejects duplicate decoded keys,
  // depth/node overflow and malformed UTF-8 before QJsonDocument allocation.
  auto copy = bytes.toByteArray();
  auto parsed = versions_internal::ReadJson(copy, limits);
  copy.fill(0);
  if (!parsed) return {{}, {ErrorCode::kMalformed, stage}};
  if (!StringBounds(parsed.value, l.string_bytes))
    return {{}, {ErrorCode::kBounds, stage}};
  return {parsed.value, {}};
}
Result<QMap<QString, QString>> ReadForm(QByteArrayView bytes, const Limits& l) {
  if (!ValidLimits(l) || bytes.empty() || bytes.size() > l.form_bytes)
    return {{}, {ErrorCode::kBounds, Stage::kOAuth}};
  QMap<QString, QString> fields;
  const auto pairs = bytes.toByteArray().split('&');
  if (pairs.size() > 16) return {{}, {ErrorCode::kBounds, Stage::kOAuth}};
  for (const auto& pair : pairs) {
    const auto eq = pair.indexOf('=');
    if (eq <= 0) return {{}, {ErrorCode::kMalformed, Stage::kOAuth}};
    const auto key = Decode(QByteArrayView(pair).first(eq), 64);
    const auto value =
        Decode(QByteArrayView(pair).sliced(eq + 1), l.form_bytes);
    if (!key || !value || fields.contains(*key))
      return {{}, {ErrorCode::kMalformed, Stage::kOAuth}};
    fields.insert(*key, *value);
  }
  return {fields, {}};
}
Secret JsonBody(const QJsonObject& object) {
  auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
  Secret body(bytes);
  bytes.fill(0);
  return body;
}
Secret FormBody(const QMap<QString, QString>& fields) {
  QByteArray bytes;
  for (auto it = fields.begin(); it != fields.end(); ++it) {
    if (!bytes.isEmpty()) bytes += '&';
    bytes += QUrl::toPercentEncoding(it.key()) + '=' +
             QUrl::toPercentEncoding(it.value());
  }
  Secret body(bytes);
  bytes.fill(0);
  return body;
}
QString TransportText(const Secret& secret) {
  return QString::fromUtf8(secret.TransportView());
}
Result<Expiry> RelativeExpiry(const QJsonValue& value, const QDateTime& now,
                              Stage stage, const Limits& l) {
  const double seconds = value.toDouble(-1);
  if (!value.isDouble() || !std::isfinite(seconds) || seconds <= 30 ||
      seconds > l.token_lifetime_seconds || std::floor(seconds) != seconds ||
      !now.isValid())
    return {{}, {ErrorCode::kExpired, stage}};
  const auto at = now.addSecs(qint64(seconds));
  if (!at.isValid()) return {{}, {ErrorCode::kExpired, stage}};
  return {{at}, {}};
}
Result<Expiry> AbsoluteExpiry(const QJsonObject& o, const QDateTime& now,
                              Stage stage, const Limits& l) {
  if (!o.value("IssueInstant").isString() || !o.value("NotAfter").isString())
    return {{}, {ErrorCode::kMissingField, stage}};
  const auto issued = QDateTime::fromString(o.value("IssueInstant").toString(),
                                            Qt::ISODateWithMs);
  const auto expires =
      QDateTime::fromString(o.value("NotAfter").toString(), Qt::ISODateWithMs);
  if (!issued.isValid() || !expires.isValid() ||
      issued.timeSpec() == Qt::LocalTime ||
      expires.timeSpec() == Qt::LocalTime || !now.isValid() ||
      issued > now.addSecs(60) || issued >= expires ||
      issued.secsTo(expires) > l.token_lifetime_seconds ||
      expires > now.addSecs(l.token_lifetime_seconds) ||
      !Expiry{expires}.UsableAt(now))
    return {{}, {ErrorCode::kExpired, stage}};
  return {{expires.toUTC()}, {}};
}
ProviderError MapProviderError(const QString& c) {
  if (c == "access_denied") return ProviderError::kAccessDenied;
  if (c == "invalid_grant") return ProviderError::kInvalidGrant;
  if (c == "invalid_client") return ProviderError::kInvalidClient;
  if (c == "invalid_scope") return ProviderError::kInvalidScope;
  if (c == "interaction_required" || c == "login_required")
    return ProviderError::kInteractionRequired;
  if (c == "temporarily_unavailable" || c == "server_error")
    return ProviderError::kTemporarilyUnavailable;
  if (c == "ForbiddenOperationException")
    return ProviderError::kForbiddenOperation;
  if (c == "IllegalArgumentException") return ProviderError::kIllegalArgument;
  return ProviderError::kUnknown;
}
AccountError ProviderFailure(const QJsonObject& o, Stage stage, int status) {
  ProviderError p = ProviderError::kUnknown;
  if (o.contains("error"))
    p = MapProviderError(o.value("error").toString());
  else if (o.contains("XErr")) {
    const auto n = o.value("XErr").toDouble(-1);
    if (n == 2148916233.0) p = ProviderError::kXboxNoAccount;
    if (n == 2148916235.0) p = ProviderError::kXboxRegion;
    if (n == 2148916236.0 || n == 2148916237.0)
      p = ProviderError::kXboxAdultVerification;
    if (n == 2148916238.0) p = ProviderError::kXboxChild;
  } else if (status == 401)
    p = ProviderError::kUnauthorized;
  else if (status == 404)
    p = ProviderError::kNotFound;
  if (p == ProviderError::kUnknown && !o.contains("XErr") && status == 401)
    p = ProviderError::kUnauthorized;
  if (p == ProviderError::kUnknown && !o.contains("XErr") && status == 404)
    p = ProviderError::kNotFound;
  return {ErrorCode::kProvider, stage, p};
}
}  // namespace narcissus::qt::accounts::internal
