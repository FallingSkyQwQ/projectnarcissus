// SPDX-License-Identifier: GPL-3.0-only
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <QUrlQuery>
#include <functional>
#include <map>
#include <type_traits>

#include "qt/accounts/authlib.h"
#include "qt/accounts/credential_store.h"
#include "qt/accounts/microsoft.h"
#include "qt/accounts/protocol_validation.h"
#include "qt/diagnostics/error.h"
#include "qt/minecraft/game_process_service.h"
#include "qt/versions/launch_arguments.h"
namespace a = narcissus::qt::accounts;
namespace {
const QString kUuid = "5627dd98e6be3c21b8a8e92344183641";
const QString kOtherUuid = "0123456789abcdef0123456789abcdef";
QDateTime Now() {
  return QDateTime::fromString("2026-12-06T10:00:00Z", Qt::ISODate);
}
a::MicrosoftConfig Config() {
  return {"fixture-public-client", QUrl("http://localhost:49152")};
}
QByteArray Json(const QJsonObject& o) {
  return QJsonDocument(o).toJson(QJsonDocument::Compact);
}
QJsonObject Profile() { return {{"id", kUuid}, {"name", "Steve"}}; }
QJsonObject OAuth() {
  return {{"access_token", "fixture-ms-token"},
          {"refresh_token", "fixture-refresh"},
          {"token_type", "Bearer"},
          {"scope", "XboxLive.signin"},
          {"expires_in", 3600}};
}
QJsonObject Xbox(bool xsts) {
  QJsonObject claim{{"uhs", "1234567"}};
  if (xsts) claim["xid"] = "1234567890";
  return {{"Token", xsts ? "fixture-xsts-token" : "fixture-xbox-token"},
          {"IssueInstant", "2026-12-06T09:59:00Z"},
          {"NotAfter", "2026-12-06T11:00:00Z"},
          {"DisplayClaims", QJsonObject{{"xui", QJsonArray{claim}}}}};
}
QJsonObject Minecraft() {
  return {{"username", kOtherUuid},
          {"access_token", "fixture-mc-token"},
          {"token_type", "Bearer"},
          {"expires_in", 3600},
          {"roles", QJsonArray{}}};
}
QJsonObject Entitled(bool owns = true) {
  return {{"items", owns ? QJsonArray{QJsonObject{
                               {"name", "game_minecraft"},
                               {"signature", "fixture-item-signature"}}}
                         : QJsonArray{}},
          {"signature", "fixture-root-signature"},
          {"keyId", "fixture-key"}};
}
QJsonObject McProfile() {
  auto p = Profile();
  p["skins"] = QJsonArray{};
  p["capes"] = QJsonArray{};
  return p;
}
QJsonObject Auth(bool selected = true) {
  QJsonObject o{{"accessToken", "fixture-auth-token"},
                {"clientToken", "fixture-client-token"},
                {"availableProfiles", QJsonArray{Profile()}}};
  if (selected) o["selectedProfile"] = Profile();
  return o;
}
QJsonObject Metadata() {
  QFile file(QString(NARCISSUS_ACCOUNT_FIXTURE_ROOT) + "/public-key.pem");
  if (!file.open(QIODevice::ReadOnly)) return {};
  return {
      {"meta",
       QJsonObject{
           {"serverName", "Fixture"},
           {"feature.non_email_login", true},
           {"links", QJsonObject{{"homepage", "https://auth.example.org/"}}}}},
      {"skinDomains", QJsonArray{".example.org", "textures.example.org"}},
      {"signaturePublickey", QString::fromLatin1(file.readAll())}};
}
QByteArray Callback(const QString& state,
                    const QByteArray& extra = "code=fixture-code",
                    const QByteArray& host = "localhost:49152") {
  return "GET /?state=" + QUrl::toPercentEncoding(state) + '&' + extra +
         " HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
}
QString State(a::OAuthSession& s) {
  return QUrlQuery(s.AuthorizationUrl(Now()).value).queryItemValue("state");
}
class FixedClock final : public a::Clock {
 public:
  QDateTime now = Now();
  QDateTime NowUtc() const override { return now; }
};
struct Reply {
  a::Endpoint endpoint;
  QJsonObject json;
  int status = 200;
  bool complete = true, redirect = false;
  QUrl alternate_url{};
  a::MediaType type = a::MediaType::kJson;
  bool fail = false;
  int advance_seconds = 0;
};
// In-process fixture transport ONLY: no sockets or production HTTP machinery.
class MockTransport final : public a::AccountTransport {
 public:
  std::vector<Reply> replies;
  std::vector<a::Endpoint> seen;
  FixedClock* clock = nullptr;
  a::Cancellation* cancel_after_send = nullptr;
  std::function<void(const a::TransportRequest&)> inspect;
  bool unexpected = false;
  a::Result<a::TransportResponse> Send(const a::TransportRequest& request,
                                       const a::Cancellation&) override {
    const auto index = seen.size();
    seen.push_back(request.endpoint);
    if (inspect) inspect(request);
    if (index >= replies.size() ||
        replies[index].endpoint != request.endpoint) {
      unexpected = true;
      return {{}, {a::ErrorCode::kTransport}};
    }
    const auto& reply = replies[index];
    if (clock) clock->now = clock->now.addSecs(reply.advance_seconds);
    if (cancel_after_send) cancel_after_send->Cancel();
    if (reply.fail) return {{}, {a::ErrorCode::kInvalidInput}};
    return {{reply.status,
             reply.alternate_url.isEmpty() ? request.url : reply.alternate_url,
             reply.redirect, reply.complete, reply.type,
             a::Secret(Json(reply.json))},
            {}};
  }
};
MockTransport Chain(bool oauth = false) {
  MockTransport m;
  if (oauth) m.replies.push_back({a::Endpoint::kMicrosoftToken, OAuth()});
  m.replies.push_back({a::Endpoint::kXbox, Xbox(false)});
  m.replies.push_back({a::Endpoint::kXsts, Xbox(true)});
  m.replies.push_back({a::Endpoint::kMinecraftToken, Minecraft()});
  m.replies.push_back({a::Endpoint::kEntitlements, Entitled()});
  m.replies.push_back({a::Endpoint::kProfile, McProfile()});
  return m;
}
a::OAuthTokens Tokens() {
  return std::move(a::ParseOAuthTokens(Json(OAuth()), Now()).value);
}
// This is the only store implementation in this block; never OS credentials.
class MemoryStore final : public a::SecureCredentialStore {
 public:
  std::map<QString, a::Credentials> values;
  int writes = 0;
  static QString Key(const a::CredentialKey& key) {
    return QString::number(int(key.kind)) + '/' + key.provider_id + '/' +
           key.profile_uuid;
  }
  a::Result<a::Credentials> Read(const a::CredentialKey& key) override {
    const auto it = values.find(Key(key));
    if (it == values.end())
      return {{},
              {a::ErrorCode::kCredentialMissing, a::Stage::kCredentialStore}};
    a::Credentials v;
    v.access_token = a::Secret(it->second.access_token.TransportView());
    v.access_expiry = it->second.access_expiry;
    return {std::move(v), {}};
  }
  a::AccountError Write(const a::CredentialKey& key,
                        const a::Credentials& v) override {
    if (!a::ValidCredentialKey(key))
      return {a::ErrorCode::kInvalidInput, a::Stage::kCredentialStore};
    ++writes;
    a::Credentials copy;
    copy.access_token = a::Secret(v.access_token.TransportView());
    copy.access_expiry = v.access_expiry;
    values.insert_or_assign(Key(key), std::move(copy));
    return {};
  }
  a::AccountError Erase(const a::CredentialKey& key) override {
    values.erase(Key(key));
    return {};
  }
};
}  // namespace
class AccountsTests : public QObject {
  Q_OBJECT
 private slots:
  void OfflineIdentity();
  void SecretsAndPkce();
  void ConfigPolicy_data();
  void ConfigPolicy();
  void AuthorizationAndCallback();
  void CallbackEffectivePort_data();
  void CallbackEffectivePort();
  void AuthlibUnicodePassword_data();
  void AuthlibUnicodePassword();
  void UnicodeSurrogateValidation();
  void RefreshAvailableProfiles_data();
  void RefreshAvailableProfiles();
  void CallbackRejections_data();
  void CallbackRejections();
  void StateErrorsReplayCancelExpiry();
  void ParserBoundsAndDuplicates();
  void InputBoundsBeforeTransport();
  void TokenValidation_data();
  void TokenValidation();
  void ProviderFailures();
  void FullMockChain();
  void RefreshRotationOptional();
  void ChainFailsClosed_data();
  void ChainFailsClosed();
  void TransportPolicy();
  void ExpiryAndCancellation();
  void EntitlementProfileDistinction();
  void AuthlibMetadataPolicy();
  void AuthlibProfilesAndRefresh();
  void AuthlibMockRequests();
  void CredentialStoreIsOnlyMock();
  void EncodedChunkBoundaryRedaction();
};
void AccountsTests::OfflineIdentity() {
  const auto r = a::DeterministicOfflineIdentity("Steve");
  QVERIFY(r);
  QCOMPARE(r.value.kind, a::AccountKind::kOffline);
  QCOMPARE(r.value.profile.uuid, kUuid);
  QCOMPARE(r.value.profile.uuid,
           QString(narcissus::qt::MinecraftOfflineIdentity("Steve").value.uuid)
               .remove('-'));
  QVERIFY(a::DeterministicOfflineIdentity("steve").value.profile.uuid !=
          r.value.profile.uuid);
  for (const auto& name :
       {"", "with space", "bad/name", "12345678901234567", "中文"})
    QVERIFY(!a::DeterministicOfflineIdentity(QString::fromUtf8(name)));
}
void AccountsTests::SecretsAndPkce() {
  static_assert(!std::is_copy_constructible_v<a::Secret>);
  static_assert(!std::is_convertible_v<a::Secret, QString>);
  static_assert(!std::is_convertible_v<a::Secret, QJsonValue>);
  static_assert(!std::is_copy_constructible_v<a::OAuthSession>);
  a::Secret first("fixture-secret"), second(std::move(first));
  QVERIFY(first.empty());
  QString debug;
  {
    QDebug(&debug) << second;
  }
  QVERIFY(debug.contains("redacted"));
  QVERIFY(!debug.contains("fixture-secret"));
  a::Secret third("old-secret");
  third = std::move(second);
  QVERIFY(second.empty());
  third.Clear();
  QVERIFY(third.empty());
  QVERIFY(a::ConstantTimeEqual("same", "same"));
  QVERIFY(!a::ConstantTimeEqual("prefix", "prefix-extra"));
  QVERIFY(!a::ConstantTimeEqual("xame", "same"));
  QVERIFY(!a::ConstantTimeEqual(QByteArray("a\0", 2), "a"));
  QVERIFY(
      !a::ConstantTimeEqual(QByteArray(16385, 'a'), QByteArray(16385, 'a')));
  const a::Secret verifier("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk");
  auto challenge = a::PkceChallenge(verifier);
  QVERIFY(challenge);
  QCOMPARE(challenge.value, "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
  QVERIFY(!a::PkceChallenge(a::Secret("short")));
  QVERIFY(!a::PkceChallenge(a::Secret(QByteArray(129, 'a'))));
  QVERIFY(!a::PkceChallenge(a::Secret(QByteArray(43, ' '))));
  auto one = a::OAuthSession::Begin(Config(), Now()),
       two = a::OAuthSession::Begin(Config(), Now());
  QVERIFY(one);
  QVERIFY(two);
  const QUrlQuery q1(one.value.AuthorizationUrl(Now()).value),
      q2(two.value.AuthorizationUrl(Now()).value);
  QCOMPARE(q1.queryItemValue("state").size(), 43);
  QVERIFY(q1.queryItemValue("state") != q2.queryItemValue("state"));
  QVERIFY(q1.queryItemValue("code_challenge") !=
          q2.queryItemValue("code_challenge"));
}
void AccountsTests::ConfigPolicy_data() {
  QTest::addColumn<QString>("redirect");
  QTest::addColumn<bool>("valid");
  QTest::newRow("root") << "http://localhost" << true;
  QTest::newRow("slash") << "http://localhost/" << true;
  QTest::newRow("port") << "http://localhost:49152/" << true;
  for (const auto& url :
       {"https://localhost", "http://127.0.0.1", "http://[::1]",
        "http://evil.example/", "http://localhost.evil.example",
        "http://user@localhost", "http://localhost?code=x",
        "http://localhost/#fragment", "http://localhost:0",
        "http://localhost/callback"})
    QTest::newRow(url) << QString(url) << false;
}
void AccountsTests::ConfigPolicy() {
  QFETCH(QString, redirect);
  QFETCH(bool, valid);
  auto c = Config();
  c.redirect_uri = QUrl(redirect);
  QCOMPARE(a::ValidMicrosoftConfig(c), valid);
  c.client_id.clear();
  QVERIFY(!a::ValidMicrosoftConfig(c));
  c.client_id = "client\r\nheader";
  QVERIFY(!a::ValidMicrosoftConfig(c));
}
void AccountsTests::AuthorizationAndCallback() {
  auto s = a::OAuthSession::Begin(Config(), Now());
  QVERIFY(s);
  const auto url = s.value.AuthorizationUrl(Now());
  QVERIFY(url);
  QCOMPARE(url.value.scheme(), "https");
  QCOMPARE(url.value.host(), "login.microsoftonline.com");
  const QUrlQuery q(url.value);
  QCOMPARE(q.queryItemValue("scope"), a::MicrosoftScopes());
  QCOMPARE(q.queryItemValue("redirect_uri"), Config().redirect_uri.toString());
  QCOMPARE(q.queryItemValue("code_challenge_method"), "S256");
  QVERIFY(!q.hasQueryItem("client_secret"));
  QVERIFY(!q.hasQueryItem("code_verifier"));
  auto grant = s.value.ConsumeCallback(
      Callback(State(s.value), "code=fixture%2Bcode%2Fopaque"),
      QHostAddress::LocalHost, Now());
  QVERIFY(grant);
  QVERIFY(a::ConstantTimeEqual(grant.value.code.TransportView(),
                               "fixture+code/opaque"));
  QCOMPARE(a::PkceChallenge(grant.value.verifier).value,
           q.queryItemValue("code_challenge").toLatin1());
  QVERIFY(!s.value.AuthorizationUrl(Now()));
  QCOMPARE(s.value
               .ConsumeCallback(Callback(q.queryItemValue("state")),
                                QHostAddress::LocalHost, Now())
               .error.code,
           a::ErrorCode::kReplay);
}
void AccountsTests::CallbackEffectivePort_data() {
  QTest::addColumn<QString>("redirect");
  QTest::addColumn<QByteArray>("host");
  QTest::addColumn<bool>("accepted");
  for (const auto& redirect :
       {QString("http://localhost"), QString("http://localhost/"),
        QString("http://localhost:80"), QString("http://localhost:80/")}) {
    for (const auto& host :
         {QByteArray("localhost"), QByteArray("localhost:80"),
          QByteArray("LOCALHOST:80")})
      QTest::newRow(qPrintable(redirect + "-" + host))
          << redirect << host << true;
    for (const auto& host :
         {QByteArray("localhost:49152"), QByteArray("localhost:81"),
          QByteArray("evil.example:80"), QByteArray("localhost.evil.example"),
          QByteArray("localhost:080")})
      QTest::newRow(qPrintable(redirect + "-reject-" + host))
          << redirect << host << false;
  }
  QTest::newRow("nondefault-exact")
      << "http://localhost:49152" << QByteArray("localhost:49152") << true;
  QTest::newRow("nondefault-omitted")
      << "http://localhost:49152" << QByteArray("localhost") << false;
  QTest::newRow("nondefault-default")
      << "http://localhost:49152" << QByteArray("localhost:80") << false;
  QTest::newRow("nondefault-wrong")
      << "http://localhost:49152" << QByteArray("localhost:49153") << false;
}
void AccountsTests::CallbackEffectivePort() {
  QFETCH(QString, redirect);
  QFETCH(QByteArray, host);
  QFETCH(bool, accepted);
  auto c = Config();
  c.redirect_uri = QUrl(redirect);
  auto session = a::OAuthSession::Begin(c, Now());
  QVERIFY(session);
  const auto authorization = session.value.AuthorizationUrl(Now());
  QVERIFY(authorization);
  QCOMPARE(QUrlQuery(authorization.value).queryItemValue("redirect_uri"),
           c.redirect_uri.toString());
  auto grant = session.value.ConsumeCallback(
      Callback(State(session.value), "code=fixture-code", host),
      QHostAddress::LocalHost, Now());
  QCOMPARE(bool(grant), accepted);
  if (accepted)
    QCOMPARE(grant.value.config.redirect_uri, c.redirect_uri);
  else
    QCOMPARE(grant.error.code, a::ErrorCode::kInvalidInput);
}
void AccountsTests::AuthlibUnicodePassword_data() {
  QTest::addColumn<QByteArray>("password");
  QTest::addColumn<bool>("accepted");
  QTest::newRow("bmp") << QByteArray::fromHex("706173732de5af86e7a081") << true;
  QTest::newRow("paired-non-bmp")
      << QByteArray::fromHex("706173732df09f949270617373") << true;
  QTest::newRow("paired-byte-limit")
      << (QByteArray(1020, 'x') + QByteArray::fromHex("f09f9492")) << true;
  QTest::newRow("paired-over-byte-limit")
      << (QByteArray(1021, 'x') + QByteArray::fromHex("f09f9492")) << false;
  QTest::newRow("utf8-high-surrogate")
      << QByteArray::fromHex("eda080") << false;
  QTest::newRow("utf8-low-surrogate") << QByteArray::fromHex("edb080") << false;
  QTest::newRow("truncated-utf8") << QByteArray::fromHex("f09f94") << false;
  QTest::newRow("invalid-utf8") << QByteArray::fromHex("ff") << false;
  QTest::newRow("overlong-utf8") << QByteArray::fromHex("c080") << false;
  QTest::newRow("newline") << QByteArray("password\n") << false;
  QTest::newRow("nul") << QByteArray("pass\0word", 9) << false;
}
void AccountsTests::AuthlibUnicodePassword() {
  QFETCH(QByteArray, password);
  QFETCH(bool, accepted);
  MockTransport mock;
  mock.replies.push_back({a::Endpoint::kAuthlibAuthenticate, Auth()});
  mock.inspect = [&](const a::TransportRequest& r) {
    auto json = a::internal::ReadJson(r.body.TransportView(),
                                      a::Stage::kAuthlibAuth, {});
    QVERIFY(json);
    QCOMPARE(json.value.value("password").toString(),
             QString::fromUtf8(password));
    QCOMPARE(json.value.value("password").toString().toUtf8(), password);
  };
  a::Cancellation cancel;
  auto result = a::AuthenticateAuthlib(
      QUrl("https://auth.example.org/"), a::Secret("fixture@example.org"),
      a::Secret(password), a::Secret("fixture-client-token"), mock, cancel);
  QCOMPARE(bool(result), accepted);
  QCOMPARE(mock.seen.size(), accepted ? size_t(1) : size_t(0));
  if (!accepted) QCOMPARE(result.error.code, a::ErrorCode::kInvalidInput);
}
void AccountsTests::UnicodeSurrogateValidation() {
  const auto paired = QString::fromUtf8(QByteArray::fromHex("f09f9492"));
  QCOMPARE(paired.size(), qsizetype(2));
  QVERIFY(a::internal::Text(paired, 4));
  QVERIFY(!a::internal::Text(QString(QChar(0xd83d)), 16));
  QVERIFY(!a::internal::Text(QString(QChar(0xdd12)), 16));
  QVERIFY(!a::internal::Text(QString(QChar(0xd83d)) + 'x', 16));
  QVERIFY(!a::internal::Text(QString(QChar(0xdd12)) + QChar(0xd83d), 16));
  QVERIFY(!a::internal::Text(paired, 3));
  QVERIFY(!a::internal::Token(paired, {}));
  QVERIFY(!a::DeterministicOfflineIdentity(paired));
}
void AccountsTests::RefreshAvailableProfiles_data() {
  QTest::addColumn<QString>("mode");
  for (const char* mode : {"omitted", "added", "replaced", "empty"})
    QTest::newRow(mode) << QString(mode);
}
void AccountsTests::RefreshAvailableProfiles() {
  QFETCH(QString, mode);
  const QUrl base("https://auth.example.org/");
  const a::Profile alex{kOtherUuid, "Alex"};
  const QJsonObject alex_json{{"id", kOtherUuid}, {"name", "Alex"}};
  QJsonArray updated;
  if (mode == "added") updated.append(Profile());
  if (mode == "added" || mode == "replaced") updated.append(alex_json);
  auto refresh = Auth(false);
  refresh.remove("availableProfiles");
  refresh["accessToken"] = "fixture-refreshed-token";
  if (mode != "omitted") refresh["availableProfiles"] = updated;
  MockTransport mock;
  mock.replies = {{a::Endpoint::kAuthlibAuthenticate, Auth(false)},
                  {a::Endpoint::kAuthlibRefresh, refresh}};
  a::Cancellation cancel;
  auto original = a::AuthenticateAuthlib(
      base, a::Secret("fixture@example.org"), a::Secret("fixture-password"),
      a::Secret("fixture-client-token"), mock, cancel);
  QVERIFY(original);
  auto fresh = a::RefreshAuthlib(base, original.value, {}, mock, cancel);
  QVERIFY(fresh);
  QCOMPARE(fresh.value.approved_base, base);
  QVERIFY(!fresh.value.selected_profile);
  std::vector<a::Profile> expected;
  if (mode == "omitted" || mode == "added")
    expected.push_back({kUuid, "Steve"});
  if (mode == "added" || mode == "replaced") expected.push_back(alex);
  QVERIFY(fresh.value.available_profiles == expected);
  QCOMPARE(mock.seen.size(), size_t(2));
  const a::Profile chosen =
      mode == "omitted" ? a::Profile{kUuid, "Steve"} : alex;
  if (mode == "empty") {
    QCOMPARE(
        a::RefreshAuthlib(base, fresh.value, chosen, mock, cancel).error.code,
        a::ErrorCode::kIdentityMismatch);
    QCOMPARE(a::RefreshAuthlib(base, fresh.value, a::Profile{kUuid, "Steve"},
                               mock, cancel)
                 .error.code,
             a::ErrorCode::kIdentityMismatch);
    QCOMPARE(mock.seen.size(), size_t(2));
    return;
  }
  if (mode == "replaced") {
    QCOMPARE(a::RefreshAuthlib(base, fresh.value, a::Profile{kUuid, "Steve"},
                               mock, cancel)
                 .error.code,
             a::ErrorCode::kIdentityMismatch);
    QCOMPARE(mock.seen.size(), size_t(2));
  }
  auto selected = Auth(false);
  selected["selectedProfile"] =
      QJsonObject{{"id", chosen.uuid}, {"name", chosen.name}};
  if (mode == "omitted")
    selected.remove("availableProfiles");
  else
    selected["availableProfiles"] = updated;
  mock.replies.push_back({a::Endpoint::kAuthlibRefresh, selected});
  auto bound = a::RefreshAuthlib(base, fresh.value, chosen, mock, cancel);
  QVERIFY(bound);
  QVERIFY(bound.value.selected_profile &&
          *bound.value.selected_profile == chosen);
  QCOMPARE(mock.seen.size(), size_t(3));
}
void AccountsTests::CallbackRejections_data() {
  QTest::addColumn<QByteArray>("request");
  QTest::addColumn<QString>("peer");
  QTest::newRow("wrong-host")
      << Callback("STATE", "code=x", "evil.example") << "127.0.0.1";
  QTest::newRow("nonloopback-peer") << Callback("STATE") << "192.0.2.10";
  QTest::newRow("truncated") << Callback("STATE").chopped(1) << "127.0.0.1";
  QTest::newRow("body") << (Callback("STATE") + "body") << "127.0.0.1";
  for (const auto& extra :
       {"code=x&%73tate=x", "code=x&code=y", "code=%GG", "code=%ff",
        "code=x%0d%0a", "code=x%00", "code=x#fragment"})
    QTest::newRow(extra) << Callback("STATE", extra) << "127.0.0.1";
  QTest::newRow("absolute")
      << QByteArray(
             "GET http://localhost:49152/?state=STATE&code=x HTTP/1.1\r\nHost: "
             "localhost:49152\r\n\r\n")
      << "127.0.0.1";
  QTest::newRow("path") << QByteArray(
                               "GET /other?state=STATE&code=x "
                               "HTTP/1.1\r\nHost: localhost:49152\r\n\r\n")
                        << "127.0.0.1";
  QTest::newRow("host-dup")
      << QByteArray(
             "GET /?state=STATE&code=x HTTP/1.1\r\nHost: "
             "localhost:49152\r\nHost: evil.example\r\n\r\n")
      << "127.0.0.1";
  QTest::newRow("chunked")
      << QByteArray(
             "GET /?state=STATE&code=x HTTP/1.1\r\nHost: "
             "localhost:49152\r\nTransfer-Encoding: chunked\r\n\r\n")
      << "127.0.0.1";
  QTest::newRow("oversized-code")
      << Callback("STATE", "code=" + QByteArray(4097, 'a')) << "127.0.0.1";
}
void AccountsTests::CallbackRejections() {
  QFETCH(QByteArray, request);
  QFETCH(QString, peer);
  auto s = a::OAuthSession::Begin(Config(), Now());
  request.replace("STATE", State(s.value).toLatin1());
  QVERIFY(!s.value.ConsumeCallback(request, QHostAddress(peer), Now()));
}
void AccountsTests::StateErrorsReplayCancelExpiry() {
  auto s = a::OAuthSession::Begin(Config(), Now());
  const auto state = State(s.value);
  QCOMPARE(s.value
               .ConsumeCallback(Callback("wrong-state"),
                                QHostAddress::LocalHost, Now())
               .error.code,
           a::ErrorCode::kStateMismatch);
  QCOMPARE(
      s.value
          .ConsumeCallback(
              Callback(state,
                       "error=access_denied&error_description=fixture-secret"),
              QHostAddress::LocalHostIPv6, Now())
          .error.provider,
      a::ProviderError::kAccessDenied);
  QCOMPARE(
      s.value.ConsumeCallback(Callback(state), QHostAddress::LocalHost, Now())
          .error.code,
      a::ErrorCode::kReplay);
  auto expired = a::OAuthSession::Begin(Config(), Now());
  QCOMPARE(expired.value
               .ConsumeCallback(Callback(State(expired.value)),
                                QHostAddress::LocalHost, Now().addSecs(300))
               .error.code,
           a::ErrorCode::kExpired);
  auto canceled = a::OAuthSession::Begin(Config(), Now());
  canceled.value.Cancel();
  QCOMPARE(canceled.value.AuthorizationUrl(Now()).error.code,
           a::ErrorCode::kCanceled);
  auto conflict = a::OAuthSession::Begin(Config(), Now());
  QCOMPARE(conflict.value
               .ConsumeCallback(Callback(State(conflict.value),
                                         "code=x&error=access_denied"),
                                QHostAddress::LocalHost, Now())
               .error.code,
           a::ErrorCode::kMalformed);
  auto moved = a::OAuthSession::Begin(Config(), Now());
  a::OAuthSession owned(std::move(moved.value));
  QCOMPARE(moved.value.AuthorizationUrl(Now()).error.code,
           a::ErrorCode::kReplay);
  QVERIFY(owned.AuthorizationUrl(Now()));
}

void AccountsTests::ParserBoundsAndDuplicates() {
  for (const auto& bytes :
       {QByteArray("{\"access_token\":\"x\",\"access_\\u0074oken\":\"y\"}"),
        QByteArray("{\"x\":{\"a\":1,\"a\":2}}"), QByteArray("{\"x\":\"\xff\"}"),
        QByteArray("[]"), QByteArray("{}trailing")})
    QVERIFY(!a::internal::ReadJson(bytes, a::Stage::kOAuth, {}));
  a::Limits l;
  l.json_bytes = 10;
  QCOMPARE(a::ParseOAuthTokens(Json(OAuth()), Now(), l).error.code,
           a::ErrorCode::kBounds);
  l = {};
  l.json_depth = 1;
  QVERIFY(!a::internal::ReadJson("{\"x\":{\"x\":{}}}", a::Stage::kOAuth, l));
  l = {};
  l.json_nodes = 2;
  QVERIFY(!a::internal::ReadJson("{\"x\":[1,2,3]}", a::Stage::kOAuth, l));
  l = {};
  l.string_bytes = 3;
  QVERIFY(!a::ParseOAuthTokens(Json(OAuth()), Now(), l));
  l = {};
  l.profiles = 0;
  QVERIFY(!a::ParseOAuthTokens(Json(OAuth()), Now(), l));
  for (const auto& bytes :
       {QByteArray("a=1&a=2"), QByteArray("a=1&%61=2"), QByteArray("a=%0a"),
        QByteArray("a=%"), QByteArray("a=1&")})
    QVERIFY(!a::internal::ReadForm(bytes, {}));
  auto form = a::internal::ReadForm("code=a%2Bb%2Fc&state=some+state", {});
  QVERIFY(form);
  QCOMPARE(form.value.value("code"), "a+b/c");
  QCOMPARE(form.value.value("state"), "some state");
  for (const auto& bytes : {Json(OAuth()), Json(Xbox(true)), Json(Minecraft()),
                            Json(Entitled()), Json(McProfile()), Json(Auth())})
    for (qsizetype length = 0; length < bytes.size(); ++length)
      QVERIFY(!a::internal::ReadJson(QByteArrayView(bytes).first(length),
                                     a::Stage::kOAuth, {}));
}
void AccountsTests::InputBoundsBeforeTransport() {
  FixedClock clock;
  a::Cancellation cancel;
  auto mock = Chain();
  a::Secret huge(QByteArray(1024 * 1024, 'x'));
  QVERIFY(!a::RefreshOAuthTokens(Config(), huge, mock, clock, cancel));
  auto tokens = Tokens();
  tokens.access_token = a::Secret(huge.TransportView());
  QVERIFY(!a::CompleteMicrosoftAccount(std::move(tokens), Config(), mock, clock,
                                       cancel));
  QVERIFY(!a::AuthenticateAuthlib(QUrl("https://auth.example.org/"), huge,
                                  a::Secret("p"), a::Secret("c"), mock,
                                  cancel));
  QVERIFY(mock.seen.empty());
  a::Limits invalid;
  invalid.string_bytes = 10000000;
  QVERIFY(!a::RefreshOAuthTokens(Config(), huge, mock, clock, cancel, invalid));
  QVERIFY(mock.seen.empty());
}
void AccountsTests::TokenValidation_data() {
  QTest::addColumn<QString>("field");
  QTest::addColumn<QJsonValue>("replacement");
  QTest::newRow("missing-access") << "access_token" << QJsonValue();
  QTest::newRow("empty-refresh") << "refresh_token" << QJsonValue("");
  QTest::newRow("header-injection")
      << "access_token" << QJsonValue("abc\r\nAuthorization:x");
  QTest::newRow("wrong-type") << "token_type" << QJsonValue("Basic");
  QTest::newRow("wrong-scope") << "scope" << QJsonValue("User.Read");
  QTest::newRow("expired") << "expires_in" << QJsonValue(0);
  QTest::newRow("fractional") << "expires_in" << QJsonValue(3600.5);
  QTest::newRow("negative") << "expires_in" << QJsonValue(-1);
  QTest::newRow("unbounded") << "expires_in" << QJsonValue(1e20);
  QTest::newRow("string-expiry") << "expires_in" << QJsonValue("3600");
}
void AccountsTests::TokenValidation() {
  QFETCH(QString, field);
  QFETCH(QJsonValue, replacement);
  auto o = OAuth();
  o[field] = replacement;
  QVERIFY(!a::ParseOAuthTokens(Json(o), Now()));
  auto ok = a::ParseOAuthTokens(Json(OAuth()), Now());
  QVERIFY(ok);
  QCOMPARE(*ok.value.access_expiry.at, Now().addSecs(3600));
  QVERIFY(!ok.value.refresh_expiry.at);
  QVERIFY(!ok.value.refresh_expiry.UsableAt(Now()));
}
void AccountsTests::ProviderFailures() {
  QCOMPARE(a::ParseOAuthTokens(Json({{"error", "invalid_grant"},
                                     {"error_description", "fixture-secret"}}),
                               Now())
               .error.provider,
           a::ProviderError::kInvalidGrant);
  const std::vector<std::pair<double, a::ProviderError>> errors{
      {2148916233., a::ProviderError::kXboxNoAccount},
      {2148916235., a::ProviderError::kXboxRegion},
      {2148916236., a::ProviderError::kXboxAdultVerification},
      {2148916238., a::ProviderError::kXboxChild}};
  for (const auto& [code, expected] : errors)
    QCOMPARE(
        a::ParseXboxToken(Json({{"XErr", code}, {"Message", "fixture-secret"}}),
                          Now(), true)
            .error.provider,
        expected);
  QCOMPARE(a::ParseXboxToken(Json({{"XErr", 123}}), Now(), true).error.provider,
           a::ProviderError::kUnknown);
  auto x = Xbox(true);
  x["NotAfter"] = "2026-12-06T09:00:00Z";
  QVERIFY(!a::ParseXboxToken(Json(x), Now(), true));
  x = Xbox(true);
  x["IssueInstant"] = "2026-12-06T10:02:00Z";
  QVERIFY(!a::ParseXboxToken(Json(x), Now(), true));
  x = Xbox(true);
  x["NotAfter"] = "2026-12-06T11:00:00";
  QVERIFY(!a::ParseXboxToken(Json(x), Now(), true));
  x = Xbox(true);
  x["DisplayClaims"] =
      QJsonObject{{"xui", QJsonArray{QJsonObject{{"uhs", "1234567"}}}}};
  QVERIFY(!a::ParseXboxToken(Json(x), Now(), true));
}
void AccountsTests::FullMockChain() {
  FixedClock clock;
  a::Cancellation cancel;
  auto mock = Chain(true);
  mock.clock = &clock;
  mock.inspect = [&](const a::TransportRequest& r) {
    QVERIFY(!a::ValidateRequest(r));
    QVERIFY(r.url.scheme() == "https");
    QVERIFY(!r.url.hasQuery());
    if (r.endpoint == a::Endpoint::kMicrosoftToken) {
      auto form = a::internal::ReadForm(r.body.TransportView(), {});
      QVERIFY(form);
      QCOMPARE(form.value.value("grant_type"), "authorization_code");
      QCOMPARE(form.value.value("client_id"), Config().client_id);
      QCOMPARE(form.value.value("scope"), a::MicrosoftScopes());
      QVERIFY(form.value.contains("code_verifier"));
      QVERIFY(!form.value.contains("client_secret"));
    } else if (r.endpoint == a::Endpoint::kXbox) {
      auto j =
          a::internal::ReadJson(r.body.TransportView(), a::Stage::kXbox, {});
      QVERIFY(j);
      QCOMPARE(
          j.value.value("Properties").toObject().value("RpsTicket").toString(),
          "d=fixture-ms-token");
      QVERIFY(r.bearer_token.empty());
    } else if (r.endpoint == a::Endpoint::kXsts) {
      auto j =
          a::internal::ReadJson(r.body.TransportView(), a::Stage::kXsts, {});
      QVERIFY(j);
      QCOMPARE(j.value.value("RelyingParty").toString(),
               "rp://api.minecraftservices.com/");
    } else if (r.endpoint == a::Endpoint::kMinecraftToken) {
      auto j = a::internal::ReadJson(r.body.TransportView(),
                                     a::Stage::kMinecraftToken, {});
      QVERIFY(j);
      QCOMPARE(j.value.value("identityToken").toString(),
               "XBL3.0 x=1234567;fixture-xsts-token");
    } else {
      QVERIFY(r.body.empty());
      QVERIFY(a::ConstantTimeEqual(r.bearer_token.TransportView(),
                                   "fixture-mc-token"));
    }
  };
  auto session = a::OAuthSession::Begin(Config(), Now());
  QVERIFY(session);
  auto grant = session.value.ConsumeCallback(Callback(State(session.value)),
                                             QHostAddress::LocalHost, Now());
  QVERIFY(grant);
  auto tokens =
      a::RedeemOAuthGrant(std::move(grant.value), mock, clock, cancel);
  QVERIFY(tokens);
  auto account = a::CompleteMicrosoftAccount(std::move(tokens.value), Config(),
                                             mock, clock, cancel);
  QVERIFY(account);
  QCOMPARE(mock.seen.size(), size_t(6));
  QVERIFY(!mock.unexpected);
  QCOMPARE(account.value.identity.kind, a::AccountKind::kMicrosoft);
  QCOMPARE(account.value.identity.profile.uuid, kUuid);
  QCOMPARE(account.value.identity.xuid, "1234567890");
  QVERIFY(account.value.entitlements.owns_java);
  QVERIFY(account.value.minecraft_profile);
  QVERIFY(a::ConstantTimeEqual(
      account.value.credentials.access_token.TransportView(),
      "fixture-mc-token"));
  QVERIFY(a::ConstantTimeEqual(
      account.value.credentials.refresh_token.TransportView(),
      "fixture-refresh"));
  MockTransport refresh;
  refresh.replies.push_back({a::Endpoint::kMicrosoftToken, OAuth()});
  refresh.inspect = [&](const a::TransportRequest& r) {
    auto form = a::internal::ReadForm(r.body.TransportView(), {});
    QVERIFY(form);
    QCOMPARE(form.value.value("grant_type"), "refresh_token");
    QVERIFY(!form.value.contains("code"));
  };
  QVERIFY(a::RefreshOAuthTokens(Config(),
                                account.value.credentials.refresh_token,
                                refresh, clock, cancel));
}
void AccountsTests::RefreshRotationOptional() {
  FixedClock clock;
  a::Cancellation cancel;
  MockTransport mock;
  auto without_rotation = OAuth();
  without_rotation.remove("refresh_token");
  mock.replies.push_back({a::Endpoint::kMicrosoftToken, without_rotation});
  a::Secret old("fixture-existing-refresh");
  auto result = a::RefreshOAuthTokens(Config(), old, mock, clock, cancel);
  QVERIFY(result);
  QVERIFY(a::ConstantTimeEqual(result.value.refresh_token.TransportView(),
                               old.TransportView()));
  QVERIFY(!a::ParseOAuthTokens(Json(without_rotation), Now()));
  mock = {};
  auto invalid_rotation = OAuth();
  invalid_rotation["refresh_token"] = "";
  mock.replies.push_back({a::Endpoint::kMicrosoftToken, invalid_rotation});
  QVERIFY(!a::RefreshOAuthTokens(Config(), old, mock, clock, cancel));
}
void AccountsTests::ChainFailsClosed_data() {
  QTest::addColumn<int>("index");
  QTest::addColumn<int>("mode");
  for (int index = 0; index < 5; ++index)
    for (int mode = 0; mode < 6; ++mode)
      QTest::newRow(
          qPrintable(QString("stage-%1-mode-%2").arg(index).arg(mode)))
          << index << mode;
}
void AccountsTests::ChainFailsClosed() {
  QFETCH(int, index);
  QFETCH(int, mode);
  auto mock = Chain();
  auto& reply = mock.replies[size_t(index)];
  switch (mode) {
    case 0:
      reply.json = {};
      break;
    case 1:
      reply.status = 401;
      reply.json = {{"error", "access_denied"}};
      break;
    case 2:
      reply.status = 302;
      reply.alternate_url = QUrl("https://evil.example/");
      break;
    case 3:
      reply.complete = false;
      break;
    case 4:
      reply.type = a::MediaType::kNone;
      break;
    case 5:
      reply.fail = true;
      break;
  }
  FixedClock clock;
  a::Cancellation cancel;
  auto r = a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, cancel);
  QVERIFY(!r);
  QVERIFY(r.value.credentials.access_token.empty());
  QVERIFY(r.value.identity.profile.uuid.isEmpty());
  QCOMPARE(mock.seen.size(), size_t(index + 1));
}
void AccountsTests::TransportPolicy() {
  a::TransportRequest r;
  r.endpoint = a::Endpoint::kProfile;
  r.url = a::ProviderUrl(r.endpoint);
  r.method = a::HttpMethod::kGet;
  r.content_type = a::MediaType::kNone;
  r.bearer_token = a::Secret("fixture-token");
  QVERIFY(!a::ValidateRequest(r));
  for (const auto& url :
       {"http://api.minecraftservices.com/minecraft/profile",
        "https://evil.example/minecraft/profile",
        "https://api.minecraftservices.com.evil.example/minecraft/profile",
        "https://api.minecraftservices.com:444/minecraft/profile",
        "https://user@api.minecraftservices.com/minecraft/profile",
        "https://api.minecraftservices.com/minecraft/profile?x=secret"}) {
    r.url = QUrl(url);
    QVERIFY(a::ValidateRequest(r));
  }
  r.url = a::ProviderUrl(r.endpoint);
  r.bearer_token = a::Secret("token\r\nCookie:x");
  QVERIFY(a::ValidateRequest(r));
  r.bearer_token = a::Secret("fixture-token");
  MockTransport mock;
  mock.replies.push_back({a::Endpoint::kProfile, McProfile()});
  mock.replies[0].alternate_url = QUrl("https://evil.example/");
  a::Cancellation cancel;
  QCOMPARE(a::internal::Exchange(mock, r, cancel).error.code,
           a::ErrorCode::kRedirect);
  mock = {};
  mock.replies.push_back({a::Endpoint::kProfile, McProfile()});
  r.max_response_bytes = 5;
  QCOMPARE(a::internal::Exchange(mock, r, cancel).error.code,
           a::ErrorCode::kBounds);
}
void AccountsTests::ExpiryAndCancellation() {
  FixedClock clock;
  a::Cancellation cancel;
  auto mock = Chain();
  cancel.Cancel();
  QCOMPARE(a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, cancel)
               .error.code,
           a::ErrorCode::kCanceled);
  QVERIFY(mock.seen.empty());
  a::Cancellation during;
  mock = Chain();
  mock.cancel_after_send = &during;
  QCOMPARE(a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, during)
               .error.code,
           a::ErrorCode::kCanceled);
  QCOMPARE(mock.seen.size(), size_t(1));
  a::Cancellation normal;
  mock = Chain();
  mock.clock = &clock;
  mock.replies[3].advance_seconds = 3600;
  QCOMPARE(a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, normal)
               .error.code,
           a::ErrorCode::kExpired);
  QCOMPARE(mock.seen.size(), size_t(4));
  clock.now = Now();
  mock = Chain(true);
  mock.clock = &clock;
  mock.replies[0].advance_seconds = 3600;
  auto s = a::OAuthSession::Begin(Config(), Now());
  auto grant = s.value.ConsumeCallback(Callback(State(s.value)),
                                       QHostAddress::LocalHost, Now());
  QCOMPARE(a::RedeemOAuthGrant(std::move(grant.value), mock, clock, normal)
               .error.code,
           a::ErrorCode::kExpired);
  a::Expiry expiry{Now().addSecs(30)};
  QVERIFY(!expiry.UsableAt(Now()));
  QVERIFY(!expiry.UsableAt(QDateTime()));
  QVERIFY(!expiry.UsableAt(Now(), -1));
}
void AccountsTests::EntitlementProfileDistinction() {
  FixedClock clock;
  a::Cancellation cancel;
  auto mock = Chain();
  mock.replies[3].json = Entitled(false);
  QCOMPARE(a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, cancel)
               .error.code,
           a::ErrorCode::kNotEntitled);
  QCOMPARE(mock.seen.size(), size_t(4));
  mock = Chain();
  mock.replies[4].status = 404;
  mock.replies[4].json = {{"error", "NOT_FOUND"},
                          {"errorMessage", "fixture-secret"}};
  QCOMPARE(a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, cancel)
               .error.code,
           a::ErrorCode::kProfileMissing);
  mock = Chain();
  mock.replies[1].json["DisplayClaims"] = QJsonObject{
      {"xui",
       QJsonArray{QJsonObject{{"uhs", "7654321"}, {"xid", "1234567890"}}}}};
  QCOMPARE(a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, cancel)
               .error.code,
           a::ErrorCode::kIdentityMismatch);
  QCOMPARE(mock.seen.size(), size_t(2));
  auto e = Entitled();
  e["items"] = QJsonArray{QJsonObject{{"name", "unrelated_product"},
                                      {"signature", "fixture-signature"}}};
  auto result = a::ParseEntitlements(Json(e));
  QVERIFY(result);
  QVERIFY(!result.value.owns_java);
  auto p = McProfile();
  p["id"] = "00000000000000000000000000000000";
  QVERIFY(!a::ParseMinecraftProfile(Json(p)));
  p = McProfile();
  p["skins"] = QJsonArray{
      QJsonObject{{"id", "01234567-89ab-cdef-0123-456789abcdef"},
                  {"state", "ACTIVE"},
                  {"variant", "SLIM"},
                  {"url", "https://textures.minecraft.net/texture/abc"}}};
  QVERIFY(a::ParseMinecraftProfile(Json(p)));
  auto skin = p["skins"].toArray()[0].toObject();
  skin["url"] = "http://textures.minecraft.net/texture/abc";
  p["skins"] = QJsonArray{skin};
  QVERIFY(!a::ParseMinecraftProfile(Json(p)));
}

void AccountsTests::AuthlibMetadataPolicy() {
  const QUrl base("https://auth.example.org/api/yggdrasil/");
  auto parsed = a::ParseAuthlibMetadata(base, Json(Metadata()));
  QVERIFY(parsed);
  QCOMPARE(parsed.value.server_name, "Fixture");
  QVERIFY(parsed.value.non_email_login);
  QVERIFY(!parsed.value.signature_public_key_der.isEmpty());
  QCOMPARE(a::AuthlibUrl(base, a::Endpoint::kAuthlibAuthenticate).path(),
           "/api/yggdrasil/authserver/authenticate");
  for (const auto& url :
       {"http://auth.example.org/", "https://127.0.0.1/", "https://localhost/",
        "https://service.local/", "https://user@auth.example.org/",
        "https://auth.example.org/?token=x", "https://auth.example.org/api",
        "https://auth.example.org/api/%2e%2e/"})
    QVERIFY(!a::ValidAuthlibBase(QUrl(url)));
  auto m = Metadata();
  m["skinDomains"] = QJsonArray{"*"};
  QVERIFY(!a::ParseAuthlibMetadata(base, Json(m)));
  m = Metadata();
  m["signaturePublickey"] =
      "-----BEGIN PUBLIC KEY-----\ninvalid!\n-----END PUBLIC KEY-----";
  QVERIFY(!a::ParseAuthlibMetadata(base, Json(m)));
  m = Metadata();
  m["signaturePublickey"] =
      "-----BEGIN PUBLIC KEY-----\n" +
      QString::fromLatin1(QByteArray(64, '0').toBase64()) +
      "\n-----END PUBLIC KEY-----";
  QVERIFY(!a::ParseAuthlibMetadata(base, Json(m)));
  m = Metadata();
  m["meta"] =
      QJsonObject{{"links", QJsonObject{{"register", "http://evil.example/"}}}};
  QVERIFY(!a::ParseAuthlibMetadata(base, Json(m)));
}
void AccountsTests::AuthlibProfilesAndRefresh() {
  a::Secret client("fixture-client-token");
  auto parsed = a::ParseAuthlibAuthenticate(Json(Auth()), client);
  QVERIFY(parsed);
  QVERIFY(parsed.value.selected_profile);
  QCOMPARE(parsed.value.available_profiles.size(), size_t(1));
  QVERIFY(!parsed.value.credentials.access_expiry.at);
  auto unbound = a::ParseAuthlibAuthenticate(Json(Auth(false)), client);
  QVERIFY(unbound);
  QVERIFY(!unbound.value.selected_profile);
  auto empty = Auth(false);
  empty["availableProfiles"] = QJsonArray{};
  auto no_profiles = a::ParseAuthlibAuthenticate(Json(empty), client);
  QVERIFY(no_profiles);
  QVERIFY(!no_profiles.value.selected_profile);
  auto wrong = Auth();
  wrong["clientToken"] = "wrong-client";
  QCOMPARE(a::ParseAuthlibAuthenticate(Json(wrong), client).error.code,
           a::ErrorCode::kIdentityMismatch);
  wrong = Auth();
  auto other = Profile();
  other["id"] = kOtherUuid;
  wrong["selectedProfile"] = other;
  QVERIFY(!a::ParseAuthlibAuthenticate(Json(wrong), client));
  wrong = Auth();
  wrong["availableProfiles"] = QJsonArray{Profile(), Profile()};
  QVERIFY(!a::ParseAuthlibAuthenticate(Json(wrong), client));
  auto refresh = Auth();
  refresh.remove("availableProfiles");
  QVERIFY(a::ParseAuthlibRefresh(Json(refresh), client,
                                 parsed.value.selected_profile));
  QVERIFY(!a::ParseAuthlibRefresh(Json(refresh), client, {}));
  auto renamed = Profile();
  renamed["name"] = "Renamed";
  refresh["selectedProfile"] = renamed;
  QVERIFY(a::ParseAuthlibRefresh(Json(refresh), client,
                                 parsed.value.selected_profile));
  refresh.remove("selectedProfile");
  QVERIFY(!a::ParseAuthlibRefresh(Json(refresh), client,
                                  parsed.value.selected_profile));
  const auto error = Json({{"error", "ForbiddenOperationException"},
                           {"errorMessage", "fixture-password"}});
  QCOMPARE(a::ParseAuthlibAuthenticate(error, client).error.provider,
           a::ProviderError::kForbiddenOperation);
}
void AccountsTests::AuthlibMockRequests() {
  const QUrl base("https://auth.example.org/");
  a::Cancellation cancel;
  MockTransport mock;
  mock.replies = {{a::Endpoint::kAuthlibMetadata, Metadata()},
                  {a::Endpoint::kAuthlibAuthenticate, Auth(false)},
                  {a::Endpoint::kAuthlibRefresh, Auth()}};
  mock.inspect = [&](const a::TransportRequest& r) {
    QVERIFY(r.bearer_token.empty());
    QCOMPARE(r.url.host(), base.host());
    if (r.endpoint == a::Endpoint::kAuthlibMetadata) {
      QVERIFY(r.body.empty());
      return;
    }
    auto json = a::internal::ReadJson(r.body.TransportView(),
                                      a::EndpointStage(r.endpoint), {});
    QVERIFY(json);
    if (r.endpoint == a::Endpoint::kAuthlibAuthenticate) {
      QCOMPARE(json.value.value("password").toString(), "fixture-password");
      QCOMPARE(json.value.value("agent").toObject().value("name").toString(),
               "Minecraft");
    } else {
      QVERIFY(!json.value.contains("password"));
      QVERIFY(json.value.contains("selectedProfile"));
    }
  };
  QVERIFY(a::FetchAuthlibMetadata(base, mock, cancel));
  auto s = a::AuthenticateAuthlib(
      base, a::Secret("fixture@example.org"), a::Secret("fixture-password"),
      a::Secret("fixture-client-token"), mock, cancel);
  QVERIFY(s);
  QVERIFY(!a::RefreshAuthlib(QUrl("https://other.example.org/"), s.value, {},
                             mock, cancel));
  QCOMPARE(mock.seen.size(), size_t(2));
  const auto selected = s.value.available_profiles[0];
  QVERIFY(a::RefreshAuthlib(base, s.value, selected, mock, cancel));
  QCOMPARE(mock.seen.size(), size_t(3));
  a::Profile other{kOtherUuid, "Other"};
  QVERIFY(!a::RefreshAuthlib(base, s.value, other, mock, cancel));
  QCOMPARE(mock.seen.size(), size_t(3));
  QVERIFY(!a::AuthenticateAuthlib(QUrl("https://127.0.0.1/"), a::Secret("u"),
                                  a::Secret("p"), a::Secret("c"), mock,
                                  cancel));
  QCOMPARE(mock.seen.size(), size_t(3));
}
void AccountsTests::CredentialStoreIsOnlyMock() {
  MemoryStore store;
  a::CredentialKey key{a::AccountKind::kMicrosoft,
                       "https://login.microsoftonline.com/consumers", kUuid};
  QVERIFY(a::ValidCredentialKey(key));
  QVERIFY(!a::ValidCredentialKey(
      {a::AccountKind::kOffline, key.provider_id, kUuid}));
  QVERIFY(!a::ValidCredentialKey(
      {a::AccountKind::kMicrosoft, key.provider_id, "../../bad"}));
  QVERIFY(!store.Read(key));
  a::Credentials c;
  c.access_token = a::Secret("fixture-store-secret");
  QVERIFY(!store.Write(key, c));
  QVERIFY(store.Read(key));
  QCOMPARE(store.writes, 1);
  QVERIFY(!store.Erase(key));
  QVERIFY(!store.Read(key));
  FixedClock clock;
  a::Cancellation cancel;
  auto mock = Chain();
  QVERIFY(a::CompleteMicrosoftAccount(Tokens(), Config(), mock, clock, cancel));
  QCOMPARE(store.writes, 1);  // Protocol core has no persistence side effects.
}
void AccountsTests::EncodedChunkBoundaryRedaction() {
  using narcissus::qt::GameOutputRedactor;
  const QString secret = "fixture-oauth-secret";
  QByteArray encoded;
  for (const auto c : secret.toLatin1())
    encoded += '%' + QByteArray(1, c).toHex();
  encoded.replace("%", "%25");
  const auto line = "code=" + encoded + "&code_verifier=" + encoded + "\n";
  for (qsizetype split = 0; split < line.size(); ++split) {
    GameOutputRedactor redactor({secret});
    QVERIFY(redactor.Feed(line.left(split)).isEmpty());
    const auto output = redactor.Feed(line.mid(split)).join('\n');
    QVERIFY(!output.contains(secret));
    QVERIFY(!output.contains(encoded));
    QVERIFY(output.contains("redacted"));
  }
  GameOutputRedactor truncated({secret});
  QVERIFY(truncated.Feed("code=" + encoded.left(20)).isEmpty());
  QVERIFY(truncated.Feed({}, true).join('\n').contains("redacted"));
  const auto safe = narcissus::qt::RedactJson(
                        QJsonObject{{"access_token", secret},
                                    {"refreshToken", secret},
                                    {"password", secret},
                                    {"authorization", "Bearer " + secret}})
                        .toObject();
  for (auto it = safe.begin(); it != safe.end(); ++it)
    QVERIFY(!it.value().toString().contains(secret));
}
QTEST_GUILESS_MAIN(AccountsTests)
#include "accounts_tests.moc"
