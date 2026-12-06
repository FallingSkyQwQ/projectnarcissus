// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/transport.h"

#include <QHostAddress>
#include <QRegularExpression>

#include "qt/accounts/protocol_validation.h"
namespace narcissus::qt::accounts {
QUrl ProviderUrl(Endpoint endpoint) {
  switch (endpoint) {
    case Endpoint::kMicrosoftToken:
      return QUrl(
          "https://login.microsoftonline.com/consumers/oauth2/v2.0/token");
    case Endpoint::kXbox:
      return QUrl("https://user.auth.xboxlive.com/user/authenticate");
    case Endpoint::kXsts:
      return QUrl("https://xsts.auth.xboxlive.com/xsts/authorize");
    case Endpoint::kMinecraftToken:
      return QUrl(
          "https://api.minecraftservices.com/authentication/login_with_xbox");
    case Endpoint::kEntitlements:
      return QUrl("https://api.minecraftservices.com/entitlements/mcstore");
    case Endpoint::kProfile:
      return QUrl("https://api.minecraftservices.com/minecraft/profile");
    default:
      return {};
  }
}
Stage EndpointStage(Endpoint e) {
  switch (e) {
    case Endpoint::kMicrosoftToken:
      return Stage::kOAuth;
    case Endpoint::kXbox:
      return Stage::kXbox;
    case Endpoint::kXsts:
      return Stage::kXsts;
    case Endpoint::kMinecraftToken:
      return Stage::kMinecraftToken;
    case Endpoint::kEntitlements:
      return Stage::kEntitlements;
    case Endpoint::kProfile:
      return Stage::kProfile;
    case Endpoint::kAuthlibMetadata:
      return Stage::kAuthlibMetadata;
    case Endpoint::kAuthlibAuthenticate:
      return Stage::kAuthlibAuth;
    case Endpoint::kAuthlibRefresh:
      return Stage::kAuthlibRefresh;
  }
  return Stage::kNone;
}
bool ValidAuthlibBase(const QUrl& base) {
  if (!internal::Https(base)) return false;
  const auto host = base.host();
  QHostAddress address;
  // Numeric hosts and local names are deliberately not supported by the core.
  // DNS/IP resolution filtering remains mandatory in the production adapter.
  static const QRegularExpression domain(
      "\\A[a-z0-9](?:[a-z0-9.-]{0,251}[a-z0-9])?\\z");
  if (address.setAddress(host) || !domain.match(host).hasMatch() ||
      !host.contains('.') || host.endsWith(".localhost") ||
      host.endsWith(".local") || host.endsWith(".internal") ||
      host.contains(".."))
    return false;
  static const QRegularExpression path("\\A/(?:[A-Za-z0-9_-]+/)*\\z");
  return path
      .match(base.path(QUrl::FullyEncoded).isEmpty()
                 ? "/"
                 : base.path(QUrl::FullyEncoded))
      .hasMatch();
}
QUrl AuthlibUrl(const QUrl& base, Endpoint endpoint) {
  if (!ValidAuthlibBase(base)) return {};
  QUrl url = base;
  QString path = url.path();
  if (path.isEmpty()) path = "/";
  if (endpoint == Endpoint::kAuthlibAuthenticate)
    path += "authserver/authenticate";
  else if (endpoint == Endpoint::kAuthlibRefresh)
    path += "authserver/refresh";
  else if (endpoint != Endpoint::kAuthlibMetadata)
    return {};
  url.setPath(path);
  return url;
}
AccountError ValidateRequest(const TransportRequest& r, const Limits& l) {
  const auto stage = EndpointStage(r.endpoint);
  if (!internal::ValidLimits(l) || stage == Stage::kNone ||
      r.max_response_bytes <= 0 || r.max_response_bytes > l.json_bytes ||
      r.timeout_ms <= 0 || r.timeout_ms > l.timeout_ms)
    return {ErrorCode::kBounds, stage};
  const bool authlib = r.endpoint == Endpoint::kAuthlibMetadata ||
                       r.endpoint == Endpoint::kAuthlibAuthenticate ||
                       r.endpoint == Endpoint::kAuthlibRefresh;
  const auto expected = authlib ? AuthlibUrl(r.authlib_base, r.endpoint)
                                : ProviderUrl(r.endpoint);
  if (expected.isEmpty() || !internal::Https(r.url) ||
      r.url.toEncoded() != expected.toEncoded() ||
      (!authlib && !r.authlib_base.isEmpty()))
    return {ErrorCode::kInvalidConfig, stage};
  const bool get = r.endpoint == Endpoint::kEntitlements ||
                   r.endpoint == Endpoint::kProfile ||
                   r.endpoint == Endpoint::kAuthlibMetadata;
  const bool bearer =
      r.endpoint == Endpoint::kEntitlements || r.endpoint == Endpoint::kProfile;
  if (r.method != (get ? HttpMethod::kGet : HttpMethod::kPost) ||
      r.content_type != (get ? MediaType::kNone
                         : r.endpoint == Endpoint::kMicrosoftToken
                             ? MediaType::kForm
                             : MediaType::kJson) ||
      (get ? !r.body.empty() : r.body.empty()) ||
      (!get && r.body.TransportView().size() >
                   (r.content_type == MediaType::kForm ? l.form_bytes
                                                       : l.json_bytes)) ||
      (bearer ? !internal::Token(r.bearer_token, l) : !r.bearer_token.empty()))
    return {ErrorCode::kInvalidInput, stage};
  return {};
}
Result<QJsonObject> internal::Exchange(AccountTransport& transport,
                                       const TransportRequest& r,
                                       const Cancellation& cancellation,
                                       const Limits& l) {
  const auto stage = EndpointStage(r.endpoint);
  if (cancellation.canceled()) return {{}, {ErrorCode::kCanceled, stage}};
  if (auto error = ValidateRequest(r, l)) return {{}, error};
  auto response = transport.Send(r, cancellation);
  if (cancellation.canceled()) return {{}, {ErrorCode::kCanceled, stage}};
  // Do not propagate arbitrary transport errors: adapters cannot leak secrets.
  if (!response) return {{}, {ErrorCode::kTransport, stage}};
  auto& v = response.value;
  if (v.redirect_seen || (v.status >= 300 && v.status < 400) ||
      v.effective_url.toEncoded() != r.url.toEncoded())
    return {{}, {ErrorCode::kRedirect, stage}};
  if (!v.complete || v.status < 200 || v.status > 599)
    return {{}, {ErrorCode::kTransport, stage}};
  if (v.body.TransportView().size() > r.max_response_bytes)
    return {{}, {ErrorCode::kBounds, stage}};
  if (v.content_type != MediaType::kJson)
    return {{}, {ErrorCode::kMalformed, stage}};
  auto json = internal::ReadJson(v.body.TransportView(), stage, l);
  if (!json) return json;
  if (v.status != 200 || json.value.contains("error") ||
      json.value.contains("XErr") || json.value.contains("errorMessage"))
    return {{}, internal::ProviderFailure(json.value, stage, v.status)};
  return json;
}
}  // namespace narcissus::qt::accounts
