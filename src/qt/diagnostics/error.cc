// SPDX-License-Identifier: GPL-3.0-only
#include "qt/diagnostics/error.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <utility>

namespace narcissus::qt {
QString NormalizeCredentialKey(QString key) {
  if (key.size() > 65536) return "secret";
  for (int i = 0; i < 3 && key.contains('%'); ++i)
    key = QUrl::fromPercentEncoding(key.toUtf8());
  key = key.toLower();
  key.remove(QRegularExpression("[^a-z0-9]"));
  return key;
}
bool CredentialKey(QString key) {
  key = NormalizeCredentialKey(std::move(key));
  return key.contains("token") || key.contains("password") ||
         key.contains("passwd") || key.contains("secret") ||
         key.contains("session") || key == "authorization" ||
         key.contains("cookie") || key.contains("apikey");
}
QString SanitizedUrl(const QUrl& url) {
  QUrl clean(url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery |
                          QUrl::RemoveFragment));
  clean.setPath(RedactText(clean.path()));
  return clean.toString();
}
namespace {
QJsonValue Sanitize(const QJsonValue& value, int depth, int& budget) {
  if (--budget < 0 || depth > 8) return QString("[redacted: depth]");
  if (value.isObject()) {
    QJsonObject output;
    const auto object = value.toObject();
    int count = 0;
    for (auto it = object.begin(); it != object.end(); ++it) {
      if (++count > 32) break;
      const QString key = RedactText(it.key()).left(128);
      output.insert(key, CredentialKey(it.key())
                             ? QJsonValue("[redacted]")
                             : Sanitize(it.value(), depth + 1, budget));
    }
    return output;
  }
  if (value.isArray()) {
    QJsonArray output;
    const auto array = value.toArray();
    for (int i = 0; i < qMin(array.size(), qsizetype(32)); ++i) {
      output.append(Sanitize(array[i], depth + 1, budget));
    }
    return output;
  }
  return value.isString() ? QJsonValue(RedactText(value.toString())) : value;
}
}  // namespace

namespace {
QString RedactTextPolicy(QString text, bool decode_percent) {
  // Reject rather than truncate unbounded input before redaction (truncation
  // could otherwise expose a prefix of a credential).
  if (text.size() > 65536) return "[redacted: oversized]";
  // Decode percent-escaped credential forms, including URL query values.
  for (int i = 0; decode_percent && i < 3 && text.contains('%'); ++i) {
    text = QUrl::fromPercentEncoding(text.toUtf8());
  }
  // Quoted JSON embedded in diagnostic strings may be escaped once or twice.
  for (int i = 0; i < 3; ++i) text.replace("\\\"", "\"");
  static const QRegularExpression headers(
      R"((?im)\b(?:authorization|cookie)\s*[:=]\s*[^\r\n]+)");
  static const QRegularExpression userinfo(R"((?i)(https?://)[^/\s@]+@)");
  static const QRegularExpression bearer(R"((?i)\bBearer\s+[^\s"'<>;,]+)");
  // Tokenize keys once and use exactly the structured-context key policy.
  // This covers --accessToken value, quoted options, generic secret fields and
  // token/password/session/cookie aliases without a divergent regex whitelist.
  static const QRegularExpression fields(
      R"re((?<![a-zA-Z0-9_-])(?:"([^"\r\n]+)"|'([^'\r\n]+)'|(-{0,2}[a-zA-Z_][a-zA-Z0-9_.-]*))(?:\s*[:=]\s*|\s+))re");
  static const QRegularExpression jwt(
      R"((?<![A-Za-z0-9_-])[A-Za-z0-9_-]{2,}(?:\.[A-Za-z0-9_-]*){2,4}(?![A-Za-z0-9_-]))");
  text.replace(headers, "[redacted header]");
  text.replace(userinfo, "\\1[redacted]@");
  text.replace(bearer, "Bearer [redacted]");
  auto matches = fields.globalMatch(text);
  while (matches.hasNext()) {
    const auto match = matches.next();
    const QString key =
        !match.captured(1).isEmpty()
            ? match.captured(1)
            : (!match.captured(2).isEmpty() ? match.captured(2)
                                            : match.captured(3));
    if (!CredentialKey(key)) continue;
    text = text.left(match.capturedEnd()) + "[redacted]";
    break;
  }
  text.replace(jwt, "[redacted]");
  return text.left(4096);
}
}  // namespace
QString RedactText(QString text) {
  return RedactTextPolicy(std::move(text), true);
}
QString RedactCanonicalText(QString text) {
  return RedactTextPolicy(std::move(text), false);
}
QJsonValue RedactJson(const QJsonValue& value) {
  int budget = 128;
  return Sanitize(value, 0, budget);
}
domain::Error MakeError(const char* code, const char* message) {
  return {code, message, {}};
}
domain::Error SafeError(domain::Error error) {
  if (!error) return {};
  static const QRegularExpression code("^[a-z0-9_.-]{1,64}$");
  if (!code.match(QString::fromStdString(error.code)).hasMatch()) {
    error.code = "operation.failed";
  }
  error.message =
      RedactText(QString::fromStdString(error.message)).toStdString();
  std::map<std::string, std::string> context;
  for (const auto& [key, value] : error.context) {
    if (context.size() == 32) break;
    context.emplace(
        RedactText(QString::fromStdString(key)).left(128).toStdString(),
        CredentialKey(QString::fromStdString(key))
            ? "[redacted]"
            : RedactText(QString::fromStdString(value)).toStdString());
  }
  error.context = std::move(context);
  return error;
}
}  // namespace narcissus::qt
