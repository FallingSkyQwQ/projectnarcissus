// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/oauth.h"

#include <QCryptographicHash>
#include <QSet>
#include <QUrlQuery>
#include <utility>

#include "qt/accounts/protocol_validation.h"
namespace narcissus::qt::accounts {
bool ValidMicrosoftConfig(const MicrosoftConfig& c) {
  // Accept a public application ID supplied at runtime, never a confidential
  // client or URL/query/header-shaped value. No private config is read here.
  if (c.client_id.isEmpty() || c.client_id.size() > 128) return false;
  for (const auto ch : c.client_id)
    if (!((ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z') ||
          (ch >= u'0' && ch <= u'9') || ch == u'-' || ch == u'_'))
      return false;
  const auto& u = c.redirect_uri;
  return u.isValid() && u.scheme() == "http" && u.host() == "localhost" &&
         u.userInfo().isEmpty() && !u.hasQuery() && !u.hasFragment() &&
         (u.path().isEmpty() || u.path() == "/") &&
         (u.port() == -1 || (u.port() > 0 && u.port() <= 65535));
}
QString MicrosoftScopes() { return "XboxLive.signin offline_access"; }
Result<QByteArray> PkceChallenge(const Secret& verifier) {
  const auto v = verifier.TransportView();
  if (v.size() < 43 || v.size() > 128)
    return {{}, {ErrorCode::kInvalidInput, Stage::kOAuth}};
  for (const auto c : v)
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
          c == '~'))
      return {{}, {ErrorCode::kInvalidInput, Stage::kOAuth}};
  return {QCryptographicHash::hash(v, QCryptographicHash::Sha256)
              .toBase64(QByteArray::Base64UrlEncoding |
                        QByteArray::OmitTrailingEquals),
          {}};
}
OAuthSession::OAuthSession(OAuthSession&& o) noexcept { *this = std::move(o); }
OAuthSession& OAuthSession::operator=(OAuthSession&& o) noexcept {
  if (this != &o) {
    config_ = std::move(o.config_);
    verifier_ = std::move(o.verifier_);
    state_ = std::move(o.state_);
    expiry_ = std::move(o.expiry_);
    status_ = std::exchange(o.status_, State::kConsumed);
  }
  return *this;
}
Result<OAuthSession> OAuthSession::Begin(MicrosoftConfig c,
                                         const QDateTime& now) {
  if (!ValidMicrosoftConfig(c) || !now.isValid())
    return {{}, {ErrorCode::kInvalidConfig, Stage::kOAuth}};
  OAuthSession s;
  s.config_ = std::move(c);
  s.verifier_ = RandomUrlSecret();
  s.state_ = RandomUrlSecret();
  s.expiry_.at = now.addSecs(300);
  s.status_ = State::kAwaiting;
  return {std::move(s), {}};
}
Result<QUrl> OAuthSession::AuthorizationUrl(const QDateTime& now) const {
  if (status_ != State::kAwaiting)
    return {{},
            {status_ == State::kCanceled ? ErrorCode::kCanceled
                                         : ErrorCode::kReplay,
             Stage::kOAuth}};
  if (!expiry_.UsableAt(now, 0))
    return {{}, {ErrorCode::kExpired, Stage::kOAuth}};
  auto challenge = PkceChallenge(verifier_);
  if (!challenge) return {{}, challenge.error};
  QUrl url("https://login.microsoftonline.com/consumers/oauth2/v2.0/authorize");
  QUrlQuery query;
  query.addQueryItem("client_id", config_.client_id);
  query.addQueryItem("response_type", "code");
  query.addQueryItem("redirect_uri",
                     config_.redirect_uri.toString(QUrl::FullyEncoded));
  query.addQueryItem("response_mode", "query");
  query.addQueryItem("scope", MicrosoftScopes());
  query.addQueryItem("state", internal::TransportText(state_));
  query.addQueryItem("code_challenge", QString::fromLatin1(challenge.value));
  query.addQueryItem("code_challenge_method", "S256");
  url.setQuery(query);
  return {url, {}};
}
void OAuthSession::Cancel() {
  verifier_.Clear();
  state_.Clear();
  status_ = State::kCanceled;
}
Result<OAuthGrant> OAuthSession::ConsumeCallback(QByteArrayView raw,
                                                 const QHostAddress& peer,
                                                 const QDateTime& now,
                                                 const Limits& l) {
  const auto fail = [](ErrorCode code) -> Result<OAuthGrant> {
    return {{}, {code, Stage::kOAuth}};
  };
  if (status_ != State::kAwaiting)
    return fail(status_ == State::kCanceled ? ErrorCode::kCanceled
                                            : ErrorCode::kReplay);
  if (!expiry_.UsableAt(now, 0)) {
    Cancel();
    return fail(ErrorCode::kExpired);
  }
  if (!internal::ValidLimits(l) || raw.empty() || raw.size() > l.callback_bytes)
    return fail(ErrorCode::kBounds);
  if (!peer.isLoopback()) return fail(ErrorCode::kInvalidInput);
  const auto bytes = raw.toByteArray();
  // Exactly one complete bodyless HTTP/1.1 GET, not an absolute/proxy target.
  if (!bytes.endsWith("\r\n\r\n") ||
      bytes.indexOf("\r\n\r\n") != bytes.size() - 4)
    return fail(ErrorCode::kMalformed);
  const auto lines = bytes.left(bytes.size() - 1).split('\n');
  if (lines.size() > 66 || lines.size() < 3) return fail(ErrorCode::kBounds);
  for (const auto& line : lines) {
    if (!line.endsWith('\r') || line.size() > l.form_bytes + 64)
      return fail(ErrorCode::kMalformed);
    for (qsizetype i = 0; i + 1 < line.size(); ++i)
      if (static_cast<unsigned char>(line[i]) < 32 ||
          static_cast<unsigned char>(line[i]) > 126)
        return fail(ErrorCode::kMalformed);
  }
  const auto request = lines[0].chopped(1).split(' ');
  if (request.size() != 3 || request[0] != "GET" || request[2] != "HTTP/1.1" ||
      !request[1].startsWith("/?") || request[1].contains('#'))
    return fail(ErrorCode::kMalformed);
  QMap<QByteArray, QByteArray> headers;
  for (qsizetype i = 1; i + 1 < lines.size(); ++i) {
    const auto line = lines[i].chopped(1);
    const auto colon = line.indexOf(':');
    if (colon <= 0) return fail(ErrorCode::kMalformed);
    const auto key = line.left(colon).toLower();
    for (const char c : key)
      if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
        return fail(ErrorCode::kMalformed);
    if (headers.contains(key)) return fail(ErrorCode::kMalformed);
    headers.insert(key, line.mid(colon + 1).trimmed());
  }
  // Compare the effective HTTP port without changing the registered redirect.
  // Only localhost's default :80 and an omitted port are interchangeable.
  const int port = config_.redirect_uri.port(80);
  const QByteArray host = headers.value("host").toLower();
  const QByteArray explicit_host = "localhost:" + QByteArray::number(port);
  if ((host != explicit_host && !(port == 80 && host == "localhost")) ||
      headers.contains("transfer-encoding") ||
      (headers.contains("content-length") &&
       headers.value("content-length") != "0"))
    return fail(ErrorCode::kInvalidInput);
  auto form = internal::ReadForm(QByteArrayView(request[1]).sliced(2), l);
  if (!form) return {{}, form.error};
  const auto& fields = form.value;
  static const QSet<QString> allowed{"state",     "code",
                                     "error",     "error_description",
                                     "error_uri", "session_state"};
  for (auto it = fields.begin(); it != fields.end(); ++it)
    if (!allowed.contains(it.key())) return fail(ErrorCode::kMalformed);
  if (!fields.contains("state") ||
      !ConstantTimeEqual(fields.value("state").toUtf8(),
                         state_.TransportView()))
    return fail(ErrorCode::kStateMismatch);
  // Matching state is single-use, including provider error and malformed code.
  status_ = State::kConsumed;
  state_.Clear();
  if (fields.contains("error")) {
    verifier_.Clear();
    if (fields.contains("code") || fields.value("error").isEmpty())
      return fail(ErrorCode::kMalformed);
    return {{},
            {ErrorCode::kProvider, Stage::kOAuth,
             internal::MapProviderError(fields.value("error"))}};
  }
  const auto code = fields.value("code");
  if (!internal::Token(code, l) || code.size() > 4096) {
    verifier_.Clear();
    return fail(ErrorCode::kMalformed);
  }
  return {{config_, Secret(code.toUtf8()), std::move(verifier_), expiry_}, {}};
}
namespace {
Result<OAuthTokens> ReadTokens(const QJsonObject& o, const QDateTime& now,
                               const Limits& l,
                               const Secret* previous_refresh = nullptr) {
  if (o.contains("error"))
    return {{}, internal::ProviderFailure(o, Stage::kOAuth, 400)};
  if (o.value("token_type").toString().compare("Bearer", Qt::CaseInsensitive) !=
          0 ||
      !internal::Token(o.value("access_token").toString(), l) ||
      (o.contains("refresh_token")
           ? !internal::Token(o.value("refresh_token").toString(), l)
           : (!previous_refresh || !internal::Token(*previous_refresh, l))) ||
      !o.value("scope").isString())
    return {{}, {ErrorCode::kMissingField, Stage::kOAuth}};
  const auto scopes =
      o.value("scope").toString().split(' ', Qt::SkipEmptyParts);
  // offline_access authorizes issuance of refresh tokens but need not be
  // echoed.
  if (!scopes.contains("XboxLive.signin", Qt::CaseInsensitive))
    return {
        {},
        {ErrorCode::kProvider, Stage::kOAuth, ProviderError::kInvalidScope}};
  auto expiry =
      internal::RelativeExpiry(o.value("expires_in"), now, Stage::kOAuth, l);
  if (!expiry) return {{}, expiry.error};
  return {{Secret(o.value("access_token").toString().toUtf8()),
           o.contains("refresh_token")
               ? Secret(o.value("refresh_token").toString().toUtf8())
               : Secret(previous_refresh->TransportView()),
           expiry.value,
           {}},
          {}};
}
Result<OAuthTokens> TokenRequest(const MicrosoftConfig& c,
                                 const QMap<QString, QString>& fields,
                                 AccountTransport& t, Clock& clock,
                                 const Cancellation& cancel, const Limits& l,
                                 const Secret* previous_refresh = nullptr) {
  if (!ValidMicrosoftConfig(c))
    return {{}, {ErrorCode::kInvalidConfig, Stage::kOAuth}};
  TransportRequest r;
  r.url = ProviderUrl(r.endpoint);
  r.content_type = MediaType::kForm;
  r.body = internal::FormBody(fields);
  r.max_response_bytes = l.json_bytes;
  r.timeout_ms = l.timeout_ms;
  // Start-time anchors expires_in: a delayed response must not extend lifetime.
  const auto started = clock.NowUtc();
  auto json = internal::Exchange(t, r, cancel, l);
  if (!json) return {{}, json.error};
  auto tokens = ReadTokens(json.value, started, l, previous_refresh);
  if (tokens && !tokens.value.access_expiry.UsableAt(clock.NowUtc()))
    return {{}, {ErrorCode::kExpired, Stage::kOAuth}};
  return tokens;
}
}  // namespace
Result<OAuthTokens> ParseOAuthTokens(QByteArrayView bytes, const QDateTime& now,
                                     const Limits& l) {
  auto json = internal::ReadJson(bytes, Stage::kOAuth, l);
  if (!json) return {{}, json.error};
  return ReadTokens(json.value, now, l);
}
Result<OAuthTokens> RedeemOAuthGrant(OAuthGrant grant, AccountTransport& t,
                                     Clock& clock, const Cancellation& cancel,
                                     const Limits& l) {
  if (!internal::ValidLimits(l))
    return {{}, {ErrorCode::kBounds, Stage::kOAuth}};
  if (!grant.expiry.UsableAt(clock.NowUtc(), 0))
    return {{}, {ErrorCode::kExpired, Stage::kOAuth}};
  if (!PkceChallenge(grant.verifier) || !internal::Token(grant.code, l) ||
      grant.code.TransportView().size() > 4096)
    return {{}, {ErrorCode::kInvalidInput, Stage::kOAuth}};
  return TokenRequest(
      grant.config,
      {{"client_id", grant.config.client_id},
       {"redirect_uri", grant.config.redirect_uri.toString(QUrl::FullyEncoded)},
       {"scope", MicrosoftScopes()},
       {"grant_type", "authorization_code"},
       {"code", internal::TransportText(grant.code)},
       {"code_verifier", internal::TransportText(grant.verifier)}},
      t, clock, cancel, l);
}
Result<OAuthTokens> RefreshOAuthTokens(const MicrosoftConfig& c,
                                       const Secret& refresh,
                                       AccountTransport& t, Clock& clock,
                                       const Cancellation& cancel,
                                       const Limits& l) {
  if (!internal::ValidLimits(l))
    return {{}, {ErrorCode::kBounds, Stage::kOAuth}};
  if (!internal::Token(refresh, l))
    return {{}, {ErrorCode::kInvalidInput, Stage::kOAuth}};
  return TokenRequest(c,
                      {{"client_id", c.client_id},
                       {"scope", MicrosoftScopes()},
                       {"grant_type", "refresh_token"},
                       {"refresh_token", internal::TransportText(refresh)}},
                      t, clock, cancel, l, &refresh);
}
}  // namespace narcissus::qt::accounts
