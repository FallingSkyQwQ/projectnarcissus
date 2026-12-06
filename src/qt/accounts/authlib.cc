// SPDX-License-Identifier: GPL-3.0-only
#include "qt/accounts/authlib.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QSslKey>

#include "qt/accounts/protocol_validation.h"
namespace narcissus::qt::accounts {
namespace {
Result<AuthlibSession> Session(const QJsonObject& o, const Secret& expected,
                               const std::optional<Profile>& profile,
                               bool refresh, const Limits& l) {
  const auto stage = refresh ? Stage::kAuthlibRefresh : Stage::kAuthlibAuth;
  if (o.contains("error") || o.contains("errorMessage"))
    return {{}, internal::ProviderFailure(o, stage, 400)};
  const auto token = o.value("accessToken").toString();
  const auto client = o.value("clientToken").toString();
  if (!internal::Token(token, l) || !internal::Token(client, l) ||
      expected.empty())
    return {{}, {ErrorCode::kMissingField, stage}};
  if (!ConstantTimeEqual(expected.TransportView(), client.toUtf8()))
    return {{}, {ErrorCode::kIdentityMismatch, stage}};
  AuthlibSession s;
  QSet<QString> ids;
  if (!refresh || o.contains("availableProfiles")) {
    const auto profiles = o.value("availableProfiles");
    if (!profiles.isArray() || profiles.toArray().size() > l.profiles)
      return {{}, {ErrorCode::kMalformed, stage}};
    for (const auto& v : profiles.toArray()) {
      if (!v.isObject()) return {{}, {ErrorCode::kMalformed, stage}};
      auto p = internal::ReadProfile(v.toObject(), stage);
      if (!p) return {{}, p.error};
      if (ids.contains(p.value.uuid))
        return {{}, {ErrorCode::kMalformed, stage}};
      ids.insert(p.value.uuid);
      s.available_profiles.push_back(p.value);
    }
  }
  if (o.contains("selectedProfile") && !o.value("selectedProfile").isNull()) {
    if (!o.value("selectedProfile").isObject())
      return {{}, {ErrorCode::kMalformed, stage}};
    auto p =
        internal::ReadProfile(o.value("selectedProfile").toObject(), stage);
    if (!p) return {{}, p.error};
    if (!refresh || o.contains("availableProfiles")) {
      bool found = false;
      for (const auto& available : s.available_profiles)
        if (available == p.value) found = true;
      if (!found) return {{}, {ErrorCode::kIdentityMismatch, stage}};
    }
    s.selected_profile = p.value;
  }
  // A refresh cannot silently choose an identity for an unbound token or
  // switch/drop the selected UUID. A legitimate server-side rename is allowed.
  if (refresh && (bool(profile) != bool(s.selected_profile) ||
                  (profile && profile->uuid != s.selected_profile->uuid)))
    return {{}, {ErrorCode::kIdentityMismatch, stage}};
  s.credentials.access_token = Secret(token.toUtf8());
  s.credentials.client_token = Secret(client.toUtf8());
  // Yggdrasil supplies no expires_in; expiry stays explicitly unknown.
  return {std::move(s), {}};
}
Result<AuthlibMetadata> Metadata(const QUrl& base, const QJsonObject& o,
                                 const Limits& l) {
  if (o.contains("error"))
    return {{}, internal::ProviderFailure(o, Stage::kAuthlibMetadata, 400)};
  if (!o.value("meta").isObject() || !o.value("skinDomains").isArray() ||
      o.value("skinDomains").toArray().size() > l.entries ||
      !o.value("signaturePublickey").isString())
    return {{}, {ErrorCode::kMissingField, Stage::kAuthlibMetadata}};
  AuthlibMetadata m;
  m.base = base;
  const auto meta = o.value("meta").toObject();
  const auto optional = [&](const char* key, QString* out) {
    if (!meta.contains(key)) return true;
    if (!meta.value(key).isString() ||
        !internal::Text(meta.value(key).toString(), 256, true))
      return false;
    *out = meta.value(key).toString();
    return true;
  };
  if (!optional("serverName", &m.server_name) ||
      !optional("implementationName", &m.implementation_name) ||
      !optional("implementationVersion", &m.implementation_version))
    return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
  if (meta.contains("feature.non_email_login")) {
    if (!meta.value("feature.non_email_login").isBool())
      return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
    m.non_email_login = meta.value("feature.non_email_login").toBool();
  }
  if (meta.contains("links")) {
    if (!meta.value("links").isObject())
      return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
    const auto links = meta.value("links").toObject();
    for (const auto& key : {QString("homepage"), QString("register")}) {
      if (!links.contains(key)) continue;
      if (!links.value(key).isString())
        return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
      const QUrl url(links.value(key).toString(), QUrl::StrictMode);
      if (!internal::Https(url))
        return {{}, {ErrorCode::kInvalidConfig, Stage::kAuthlibMetadata}};
      if (key == "homepage")
        m.homepage = url;
      else
        m.registration = url;
    }
  }
  static const QRegularExpression domain(
      "\\A\\.?[a-z0-9](?:[a-z0-9.-]{0,251}[a-z0-9])?\\z");
  for (const auto& v : o.value("skinDomains").toArray()) {
    const auto d = v.toString();
    // Do not silently accept the spec's wildcard-all mode. No textures are
    // fetched here; broad wildcard support needs a separate security decision.
    if (!v.isString() || !domain.match(d).hasMatch() || d.contains("..") ||
        !d.mid(d.startsWith('.') ? 1 : 0).contains('.'))
      return {{}, {ErrorCode::kUnsupported, Stage::kAuthlibMetadata}};
    if (m.skin_domains.contains(d))
      return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
    m.skin_domains.append(d);
  }
  const auto pem = o.value("signaturePublickey").toString();
  static const QRegularExpression public_key(
      "\\A-----BEGIN PUBLIC KEY-----[\\r\\n]*([A-Za-z0-9+/=\\r\\n]+)-----END "
      "PUBLIC KEY-----[\\r\\n]*\\z");
  const auto match = public_key.match(pem);
  if (!match.hasMatch())
    return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
  auto encoded = match.captured(1).toLatin1();
  encoded.replace("\r", "");
  encoded.replace("\n", "");
  const auto decoded = QByteArray::fromBase64Encoding(
      encoded, QByteArray::AbortOnBase64DecodingErrors);
  if (!decoded || decoded.decoded.size() < 32 ||
      decoded.decoded.size() > 4096 ||
      static_cast<unsigned char>(decoded.decoded[0]) != 0x30 ||
      decoded.decoded.toBase64() != encoded)
    return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
  const QSslKey key(decoded.decoded, QSsl::Rsa, QSsl::Der, QSsl::PublicKey);
  if (key.isNull() || key.length() < 2048 || key.length() > 8192)
    return {{}, {ErrorCode::kMalformed, Stage::kAuthlibMetadata}};
  m.signature_public_key_der = decoded.decoded;
  return {std::move(m), {}};
}
TransportRequest Request(const QUrl& base, Endpoint e, const Limits& l) {
  TransportRequest r;
  r.endpoint = e;
  r.authlib_base = base;
  r.url = AuthlibUrl(base, e);
  r.max_response_bytes = l.json_bytes;
  r.timeout_ms = l.timeout_ms;
  return r;
}
}  // namespace
Result<AuthlibMetadata> ParseAuthlibMetadata(const QUrl& base,
                                             QByteArrayView bytes,
                                             const Limits& l) {
  if (!ValidAuthlibBase(base))
    return {{}, {ErrorCode::kInvalidConfig, Stage::kAuthlibMetadata}};
  auto json = internal::ReadJson(bytes, Stage::kAuthlibMetadata, l);
  if (!json) return {{}, json.error};
  return Metadata(base, json.value, l);
}
Result<AuthlibSession> ParseAuthlibAuthenticate(QByteArrayView bytes,
                                                const Secret& expected,
                                                const Limits& l) {
  auto json = internal::ReadJson(bytes, Stage::kAuthlibAuth, l);
  if (!json) return {{}, json.error};
  return Session(json.value, expected, {}, false, l);
}
Result<AuthlibSession> ParseAuthlibRefresh(
    QByteArrayView bytes, const Secret& expected,
    const std::optional<Profile>& profile, const Limits& l) {
  auto json = internal::ReadJson(bytes, Stage::kAuthlibRefresh, l);
  if (!json) return {{}, json.error};
  return Session(json.value, expected, profile, true, l);
}
Result<AuthlibMetadata> FetchAuthlibMetadata(const QUrl& base,
                                             AccountTransport& t,
                                             const Cancellation& cancel,
                                             const Limits& l) {
  auto r = Request(base, Endpoint::kAuthlibMetadata, l);
  r.method = HttpMethod::kGet;
  r.content_type = MediaType::kNone;
  auto json = internal::Exchange(t, r, cancel, l);
  if (!json) return {{}, json.error};
  return Metadata(base, json.value, l);
}
Result<AuthlibSession> AuthenticateAuthlib(
    const QUrl& base, const Secret& username, const Secret& password,
    const Secret& client, AccountTransport& t, const Cancellation& cancel,
    const Limits& l) {
  if (!internal::ValidLimits(l))
    return {{}, {ErrorCode::kBounds, Stage::kAuthlibAuth}};
  if (!internal::SecretText(username, 256) ||
      !internal::SecretText(password, 1024) || !internal::Token(client, l))
    return {{}, {ErrorCode::kInvalidInput, Stage::kAuthlibAuth}};
  auto r = Request(base, Endpoint::kAuthlibAuthenticate, l);
  r.body = internal::JsonBody(
      {{"username", internal::TransportText(username)},
       {"password", internal::TransportText(password)},
       {"clientToken", internal::TransportText(client)},
       {"requestUser", false},
       {"agent", QJsonObject{{"name", "Minecraft"}, {"version", 1}}}});
  auto json = internal::Exchange(t, r, cancel, l);
  if (!json) return {{}, json.error};
  auto session = Session(json.value, client, {}, false, l);
  if (session) session.value.approved_base = base;
  return session;
}
Result<AuthlibSession> RefreshAuthlib(const QUrl& base, const AuthlibSession& s,
                                      const std::optional<Profile>& selection,
                                      AccountTransport& t,
                                      const Cancellation& cancel,
                                      const Limits& l) {
  if (!internal::ValidLimits(l) ||
      s.available_profiles.size() > size_t(l.profiles))
    return {{}, {ErrorCode::kBounds, Stage::kAuthlibRefresh}};
  if (!ValidAuthlibBase(base) ||
      s.approved_base.toEncoded() != base.toEncoded())
    return {{}, {ErrorCode::kIdentityMismatch, Stage::kAuthlibRefresh}};
  if (!internal::Token(s.credentials.access_token, l) ||
      !internal::Token(s.credentials.client_token, l))
    return {{}, {ErrorCode::kInvalidInput, Stage::kAuthlibRefresh}};
  if (selection) {
    if (s.selected_profile)
      return {{}, {ErrorCode::kInvalidInput, Stage::kAuthlibRefresh}};
    bool found = false;
    for (const auto& p : s.available_profiles)
      if (p == *selection) found = true;
    if (!found)
      return {{}, {ErrorCode::kIdentityMismatch, Stage::kAuthlibRefresh}};
  }
  QJsonObject body{
      {"accessToken", internal::TransportText(s.credentials.access_token)},
      {"clientToken", internal::TransportText(s.credentials.client_token)},
      {"requestUser", false}};
  if (selection)
    body["selectedProfile"] =
        QJsonObject{{"id", selection->uuid}, {"name", selection->name}};
  auto r = Request(base, Endpoint::kAuthlibRefresh, l);
  r.body = internal::JsonBody(body);
  auto json = internal::Exchange(t, r, cancel, l);
  if (!json) return {{}, json.error};
  auto refreshed = Session(json.value, s.credentials.client_token,
                           selection ? selection : s.selected_profile, true, l);
  if (refreshed) {
    refreshed.value.approved_base = base;
    // A present list (even empty) is authoritative; omission means reuse.
    if (!json.value.contains("availableProfiles"))
      refreshed.value.available_profiles = s.available_profiles;
    if (refreshed.value.selected_profile)
      for (auto& profile : refreshed.value.available_profiles)
        if (profile.uuid == refreshed.value.selected_profile->uuid)
          profile = *refreshed.value.selected_profile;
  }
  return refreshed;
}
}  // namespace narcissus::qt::accounts
