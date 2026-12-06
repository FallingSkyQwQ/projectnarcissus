// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/microsoft.h"

#include <QJsonArray>
#include <QSet>
#include <QUuid>

#include "qt/accounts/protocol_validation.h"
namespace narcissus::qt::accounts {
namespace {
Result<XboxToken> Xbox(const QJsonObject& o, const QDateTime& now, bool xsts,
                       const Limits& l) {
  const auto stage = xsts ? Stage::kXsts : Stage::kXbox;
  if (o.contains("XErr") || o.contains("error"))
    return {{}, internal::ProviderFailure(o, stage, 401)};
  if (!internal::Token(o.value("Token").toString(), l) ||
      !o.value("DisplayClaims").isObject())
    return {{}, {ErrorCode::kMissingField, stage}};
  const auto xui = o.value("DisplayClaims").toObject().value("xui");
  if (!xui.isArray() || xui.toArray().size() != 1 ||
      !xui.toArray()[0].isObject())
    return {{}, {ErrorCode::kMalformed, stage}};
  const auto claims = xui.toArray()[0].toObject();
  const auto hash = claims.value("uhs").toString();
  const auto xid = claims.value("xid").toString();
  if (!internal::Digits(hash) || (xsts && !internal::Digits(xid)) ||
      (claims.contains("xid") && !internal::Digits(xid)))
    return {{}, {ErrorCode::kMissingField, stage}};
  auto expiry = internal::AbsoluteExpiry(o, now, stage, l);
  if (!expiry) return {{}, expiry.error};
  return {{Secret(o.value("Token").toString().toUtf8()), Secret(hash.toUtf8()),
           xid, expiry.value},
          {}};
}
Result<MinecraftToken> Minecraft(const QJsonObject& o, const QDateTime& now,
                                 const Limits& l) {
  if (o.contains("error"))
    return {{}, internal::ProviderFailure(o, Stage::kMinecraftToken, 401)};
  QString username;
  if (!internal::Token(o.value("access_token").toString(), l) ||
      o.value("token_type").toString().compare("Bearer", Qt::CaseInsensitive) !=
          0 ||
      !internal::ProfileId(o.value("username").toString(), &username) ||
      !o.value("roles").isArray() ||
      o.value("roles").toArray().size() > l.entries)
    return {{}, {ErrorCode::kMissingField, Stage::kMinecraftToken}};
  for (const auto& role : o.value("roles").toArray())
    if (!role.isString() || !internal::Text(role.toString(), 128))
      return {{}, {ErrorCode::kMalformed, Stage::kMinecraftToken}};
  auto expiry = internal::RelativeExpiry(o.value("expires_in"), now,
                                         Stage::kMinecraftToken, l);
  if (!expiry) return {{}, expiry.error};
  return {{Secret(o.value("access_token").toString().toUtf8()), expiry.value},
          {}};
}
Result<Entitlements> Entitled(const QJsonObject& o, const Limits& l) {
  if (o.contains("error"))
    return {{}, internal::ProviderFailure(o, Stage::kEntitlements, 401)};
  if (!o.value("items").isArray() ||
      o.value("items").toArray().size() > l.entries ||
      !internal::Token(o.value("signature").toString(), l) ||
      !internal::Text(o.value("keyId").toString(), 128))
    return {{}, {ErrorCode::kMissingField, Stage::kEntitlements}};
  Entitlements result;
  QSet<QString> seen;
  for (const auto& item : o.value("items").toArray()) {
    if (!item.isObject())
      return {{}, {ErrorCode::kMalformed, Stage::kEntitlements}};
    const auto object = item.toObject();
    const auto name = object.value("name").toString();
    if (!internal::Text(name, 128) ||
        !internal::Token(object.value("signature").toString(), l) ||
        seen.contains(name))
      return {{}, {ErrorCode::kMalformed, Stage::kEntitlements}};
    seen.insert(name);
    result.items.push_back(name);
    if (name == "game_minecraft" || name == "product_minecraft")
      result.owns_java = true;
  }
  // Signatures are structurally parsed, not cryptographically verified here.
  // The production adapter's verified official HTTPS response is mandatory.
  return {std::move(result), {}};
}
Result<std::vector<Appearance>> Appearances(const QJsonValue& array, bool skin,
                                            const Limits& l) {
  if (!array.isArray() || array.toArray().size() > l.entries)
    return {{}, {ErrorCode::kMalformed, Stage::kProfile}};
  std::vector<Appearance> out;
  QSet<QString> ids;
  for (const auto& v : array.toArray()) {
    if (!v.isObject()) return {{}, {ErrorCode::kMalformed, Stage::kProfile}};
    const auto o = v.toObject();
    Appearance a;
    a.id = o.value("id").toString();
    a.url = QUrl(o.value("url").toString(), QUrl::StrictMode);
    const auto state = o.value("state").toString();
    const auto variant = o.value("variant").toString();
    if (QUuid(a.id).isNull() || ids.contains(a.id.toLower()) ||
        !internal::Https(a.url) || a.url.host() != "textures.minecraft.net" ||
        !a.url.path().startsWith("/texture/") ||
        (state != "ACTIVE" && state != "INACTIVE") ||
        (skin && variant != "CLASSIC" && variant != "SLIM"))
      return {{}, {ErrorCode::kMalformed, Stage::kProfile}};
    a.active = state == "ACTIVE";
    a.variant = skin ? variant : QString();
    ids.insert(a.id.toLower());
    out.push_back(std::move(a));
  }
  return {std::move(out), {}};
}
Result<MinecraftProfile> McProfile(const QJsonObject& o, const Limits& l) {
  if (o.contains("error"))
    return {{}, internal::ProviderFailure(o, Stage::kProfile, 404)};
  auto identity = internal::ReadProfile(o, Stage::kProfile);
  if (!identity) return {{}, identity.error};
  auto skins = Appearances(o.value("skins"), true, l);
  if (!skins) return {{}, skins.error};
  auto capes = Appearances(o.value("capes"), false, l);
  if (!capes) return {{}, capes.error};
  return {{identity.value, std::move(skins.value), std::move(capes.value)}, {}};
}
TransportRequest Request(Endpoint e, QJsonObject body, const Limits& l) {
  TransportRequest r;
  r.endpoint = e;
  r.url = ProviderUrl(e);
  r.body = internal::JsonBody(body);
  r.max_response_bytes = l.json_bytes;
  r.timeout_ms = l.timeout_ms;
  return r;
}
TransportRequest BearerRequest(Endpoint e, const Secret& token,
                               const Limits& l) {
  TransportRequest r;
  r.endpoint = e;
  r.url = ProviderUrl(e);
  r.method = HttpMethod::kGet;
  r.content_type = MediaType::kNone;
  r.bearer_token = Secret(token.TransportView());
  r.max_response_bytes = l.json_bytes;
  r.timeout_ms = l.timeout_ms;
  return r;
}
}  // namespace
Result<XboxToken> ParseXboxToken(QByteArrayView bytes, const QDateTime& now,
                                 bool xsts, const Limits& l) {
  auto json = internal::ReadJson(bytes, xsts ? Stage::kXsts : Stage::kXbox, l);
  if (!json) return {{}, json.error};
  return Xbox(json.value, now, xsts, l);
}
Result<MinecraftToken> ParseMinecraftToken(QByteArrayView bytes,
                                           const QDateTime& now,
                                           const Limits& l) {
  auto json = internal::ReadJson(bytes, Stage::kMinecraftToken, l);
  if (!json) return {{}, json.error};
  return Minecraft(json.value, now, l);
}
Result<Entitlements> ParseEntitlements(QByteArrayView bytes, const Limits& l) {
  auto json = internal::ReadJson(bytes, Stage::kEntitlements, l);
  if (!json) return {{}, json.error};
  return Entitled(json.value, l);
}
Result<MinecraftProfile> ParseMinecraftProfile(QByteArrayView bytes,
                                               const Limits& l) {
  auto json = internal::ReadJson(bytes, Stage::kProfile, l);
  if (!json) return {{}, json.error};
  return McProfile(json.value, l);
}
Result<Account> CompleteMicrosoftAccount(OAuthTokens tokens,
                                         const MicrosoftConfig& config,
                                         AccountTransport& t, Clock& clock,
                                         const Cancellation& cancel,
                                         const Limits& l) {
  if (!ValidMicrosoftConfig(config) || !internal::ValidLimits(l))
    return {{}, {ErrorCode::kInvalidConfig, Stage::kOAuth}};
  if (cancel.canceled()) return {{}, {ErrorCode::kCanceled, Stage::kOAuth}};
  if (!internal::Token(tokens.access_token, l) ||
      !internal::Token(tokens.refresh_token, l))
    return {{}, {ErrorCode::kInvalidInput, Stage::kOAuth}};
  if (!tokens.access_expiry.UsableAt(clock.NowUtc()))
    return {{}, {ErrorCode::kExpired, Stage::kOAuth}};
  auto request = Request(
      Endpoint::kXbox,
      {{"Properties",
        QJsonObject{{"AuthMethod", "RPS"},
                    {"SiteName", "user.auth.xboxlive.com"},
                    {"RpsTicket",
                     "d=" + internal::TransportText(tokens.access_token)}}},
       {"RelyingParty", "http://auth.xboxlive.com"},
       {"TokenType", "JWT"}},
      l);
  // RelyingParty is a protocol audience, never an HTTP destination.
  auto json = internal::Exchange(t, request, cancel, l);
  if (!json) return {{}, json.error};
  auto xbox = Xbox(json.value, clock.NowUtc(), false, l);
  if (!xbox) return {{}, xbox.error};
  if (!tokens.access_expiry.UsableAt(clock.NowUtc()))
    return {{}, {ErrorCode::kExpired, Stage::kOAuth}};
  request = Request(
      Endpoint::kXsts,
      {{"Properties",
        QJsonObject{{"SandboxId", "RETAIL"},
                    {"UserTokens",
                     QJsonArray{internal::TransportText(xbox.value.token)}}}},
       {"RelyingParty", "rp://api.minecraftservices.com/"},
       {"TokenType", "JWT"}},
      l);
  json = internal::Exchange(t, request, cancel, l);
  if (!json) return {{}, json.error};
  auto xsts = Xbox(json.value, clock.NowUtc(), true, l);
  if (!xsts) return {{}, xsts.error};
  if (!ConstantTimeEqual(xbox.value.user_hash.TransportView(),
                         xsts.value.user_hash.TransportView()) ||
      (!xbox.value.xuid.isEmpty() &&
       !ConstantTimeEqual(xbox.value.xuid.toUtf8(), xsts.value.xuid.toUtf8())))
    return {{}, {ErrorCode::kIdentityMismatch, Stage::kXsts}};
  if (!xbox.value.expiry.UsableAt(clock.NowUtc()) ||
      !xsts.value.expiry.UsableAt(clock.NowUtc()))
    return {{}, {ErrorCode::kExpired, Stage::kXsts}};
  const auto started = clock.NowUtc();
  request =
      Request(Endpoint::kMinecraftToken,
              {{"identityToken",
                "XBL3.0 x=" + internal::TransportText(xsts.value.user_hash) +
                    ";" + internal::TransportText(xsts.value.token)}},
              l);
  json = internal::Exchange(t, request, cancel, l);
  if (!json) return {{}, json.error};
  auto minecraft = Minecraft(json.value, started, l);
  if (!minecraft) return {{}, minecraft.error};
  if (!minecraft.value.expiry.UsableAt(clock.NowUtc()))
    return {{}, {ErrorCode::kExpired, Stage::kMinecraftToken}};
  request = BearerRequest(Endpoint::kEntitlements, minecraft.value.token, l);
  json = internal::Exchange(t, request, cancel, l);
  if (!json) return {{}, json.error};
  auto entitlements = Entitled(json.value, l);
  if (!entitlements) return {{}, entitlements.error};
  if (!entitlements.value.owns_java)
    return {{}, {ErrorCode::kNotEntitled, Stage::kEntitlements}};
  if (!minecraft.value.expiry.UsableAt(clock.NowUtc()))
    return {{}, {ErrorCode::kExpired, Stage::kMinecraftToken}};
  request = BearerRequest(Endpoint::kProfile, minecraft.value.token, l);
  json = internal::Exchange(t, request, cancel, l);
  if (!json) {
    if (json.error.provider == ProviderError::kNotFound)
      return {{},
              {ErrorCode::kProfileMissing, Stage::kProfile,
               ProviderError::kNotFound}};
    return {{}, json.error};
  }
  auto profile = McProfile(json.value, l);
  if (!profile) return {{}, profile.error};
  if (!minecraft.value.expiry.UsableAt(clock.NowUtc()))
    return {{}, {ErrorCode::kExpired, Stage::kMinecraftToken}};
  if (cancel.canceled()) return {{}, {ErrorCode::kCanceled, Stage::kProfile}};
  Account account;
  account.identity = {AccountKind::kMicrosoft, profile.value.identity,
                      "https://login.microsoftonline.com/consumers",
                      xsts.value.xuid};
  account.credentials.access_token = std::move(minecraft.value.token);
  account.credentials.access_expiry = minecraft.value.expiry;
  account.credentials.refresh_token = std::move(tokens.refresh_token);
  account.credentials.refresh_expiry = tokens.refresh_expiry;
  account.entitlements = std::move(entitlements.value);
  account.minecraft_profile = std::move(profile.value);
  return {std::move(account), {}};
}
}  // namespace narcissus::qt::accounts
