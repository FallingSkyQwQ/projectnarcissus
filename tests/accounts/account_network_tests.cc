// SPDX-License-Identifier: GPL-3.0-only
#include <QCoreApplication>
#include <QTest>
#include <QThread>
#include <functional>

#include "qt/accounts/network/address_policy_internal.h"
#include "qt/accounts/network/http_response_internal.h"
#include "qt/accounts/network/network_io_internal.h"
#include "qt/accounts/network/secure_transport.h"
namespace narcissus::qt::accounts {
namespace {
using internal::IoBudget;
class FakeTime final : public internal::MonotonicTime {
 public:
  qint64 Milliseconds() const override { return now; }
  qint64 now = 0;
};
class FakeDns final : public internal::AccountDns {
 public:
  internal::DnsResult Resolve(const QString& value, IoBudget&) override {
    ++calls;
    host = value;
    if (action) action();
    return {addresses, failure};
  }
  QList<QHostAddress> addresses{QHostAddress("8.8.8.8")};
  NetworkFailure failure = NetworkFailure::kNone;
  QString host;
  int calls = 0;
  std::function<void()> action;
};
class FakeChannel final : public internal::AccountChannel {
 public:
  NetworkFailure Encrypt(const QHostAddress& address, quint16 value,
                         const QString& name, IoBudget&) override {
    ++connects;
    pinned = address;
    port = value;
    peer = name;
    if (encrypt_action) encrypt_action();
    encrypted = encrypt_failure == NetworkFailure::kNone;
    return encrypt_failure;
  }
  NetworkFailure Write(QByteArrayView bytes, IoBudget&) override {
    ++writes;
    wrote_before_tls = !encrypted;
    wire.append(bytes);
    if (write_action) write_action();
    return write_failure;
  }
  internal::ChannelRead Read(IoBudget&) override {
    ++reads;
    if (read_action) read_action();
    if (read_failure != NetworkFailure::kNone) return {{}, false, read_failure};
    if (stall) return {};
    if (offset == response.size()) return {{}, true, NetworkFailure::kNone};
    const auto bytes = response.mid(offset, fragment);
    offset += bytes.size();
    return {bytes, false, NetworkFailure::kNone};
  }
  void Abort() override { ++aborts; }
  QByteArray response =
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
      "2\r\n\r\n{}";
  QByteArray wire;
  QHostAddress pinned;
  QString peer;
  quint16 port = 0;
  int connects = 0, writes = 0, reads = 0, aborts = 0, fragment = 1;
  qsizetype offset = 0;
  bool encrypted = false, wrote_before_tls = false, stall = false;
  NetworkFailure encrypt_failure = NetworkFailure::kNone,
                 write_failure = NetworkFailure::kNone,
                 read_failure = NetworkFailure::kNone;
  std::function<void()> encrypt_action, write_action, read_action;
};
TransportRequest Request() {
  TransportRequest r;
  r.endpoint = Endpoint::kProfile;
  r.url = ProviderUrl(r.endpoint);
  r.method = HttpMethod::kGet;
  r.content_type = MediaType::kNone;
  r.bearer_token = Secret("fixture-token");
  return r;
}
SecureTransportResult Worker(std::function<SecureTransportResult()> fn) {
  SecureTransportResult result;
  auto* thread = QThread::create([&] { result = fn(); });
  thread->start();
  thread->wait();
  delete thread;
  return result;
}
}  // namespace
class AccountNetworkTests final : public QObject {
  Q_OBJECT
 private slots:
  void addressPolicy_data() {
    QTest::addColumn<QString>("address");
    QTest::addColumn<bool>("allowed");
    const char* rejected[] = {
        "0.1.2.3",         "10.1.2.3",    "100.64.1.2",
        "127.0.0.1",       "169.254.1.2", "172.16.0.1",
        "192.0.0.9",       "192.0.2.1",   "192.31.196.1",
        "192.52.193.1",    "192.88.99.1", "192.168.0.1",
        "192.175.48.1",    "198.18.0.1",  "198.51.100.1",
        "203.0.113.1",     "224.0.0.1",   "240.0.0.1",
        "255.255.255.255", "::",          "::1",
        "::ffff:8.8.8.8",  "::8.8.8.8",   "64:ff9b::808:808",
        "64:ff9b:1::1",    "100::1",      "2001::1",
        "2001:20::1",      "2001:db8::1", "2002:808:808::1",
        "2620:4f:8000::1", "3fff::1",     "5f00::1",
        "fc00::1",         "fe80::1",     "ff02::1",
        "2606:4700::1%3"};
    for (auto* a : rejected)
      QTest::newRow(a) << QString::fromLatin1(a) << false;
    for (auto* a : {"8.8.8.8", "1.1.1.1", "172.32.0.1", "2606:4700:4700::1111",
                    "2001:4860:4860::8888"})
      QTest::newRow(a) << QString::fromLatin1(a) << true;
  }
  void addressPolicy() {
    QFETCH(QString, address);
    QFETCH(bool, allowed);
    QCOMPARE(internal::GlobalAccountAddress(QHostAddress(address)), allowed);
  }
  void validFraming_data() {
    QTest::addColumn<QByteArray>("wire");
    QTest::newRow("length") << QByteArray(
        "HTTP/1.1 200 OK\r\nContent-Type: application/json; "
        "charset=\"utf-8\"\r\nContent-Length: 2\r\n\r\n{}");
    QTest::newRow("chunked") << QByteArray(
        "HTTP/1.1 200 OK\r\nContent-Type: "
        "application/json\r\nTransfer-Encoding: "
        "chunked\r\n\r\n1;foo=\"bar\"\r\n{\r\n1\r\n}\r\n0\r\nX-Checksum: "
        "fixture\r\n\r\n");
    QTest::newRow("close") << QByteArray(
        "HTTP/1.1 200 OK\r\nContent-Type: application/json; "
        "version=1\r\n\r\n{}");
    QTest::newRow("provider-error") << QByteArray(
        "HTTP/1.1 401 Unauthorized\r\nContent-Type: "
        "application/json\r\nContent-Length: 2\r\n\r\n{}");
  }
  void validFraming() {
    QFETCH(QByteArray, wire);
    for (qsizetype split = 0; split <= wire.size(); ++split) {
      internal::HttpResponseParser p(64);
      QCOMPARE(p.Feed(QByteArrayView(wire).first(split)),
               NetworkFailure::kNone);
      QCOMPARE(p.Feed(QByteArrayView(wire).sliced(split)),
               NetworkFailure::kNone);
      QCOMPARE(p.EndOfStream(), NetworkFailure::kNone);
      QVERIFY(p.complete());
      QCOMPARE(p.TakeBody().TransportView().toByteArray(), QByteArray("{}"));
    }
    internal::HttpResponseParser p(64);
    for (qsizetype i = 0; i < wire.size(); ++i)
      QCOMPARE(p.Feed(QByteArrayView(wire).sliced(i, 1)),
               NetworkFailure::kNone);
    QCOMPARE(p.EndOfStream(), NetworkFailure::kNone);
    QCOMPARE(p.TakeBody().TransportView().toByteArray(), QByteArray("{}"));
  }
  void invalidFraming_data() {
    QTest::addColumn<QByteArray>("wire");
    QTest::addColumn<NetworkFailure>("failure");
    const QByteArray h =
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n";
    const auto row = [](const char* name, const QByteArray& b,
                        NetworkFailure f = NetworkFailure::kMalformed) {
      QTest::newRow(name) << b << f;
    };
    row("duplicate-cl", h + "Content-Length: 2\r\nContent-Length: 2\r\n\r\n{}");
    row("conflicting-cl",
        h + "Content-Length: 2\r\nContent-Length: 3\r\n\r\n{}");
    row("cl-list", h + "Content-Length: 2, 2\r\n\r\n{}");
    row("signed-cl", h + "Content-Length: +2\r\n\r\n{}");
    row("te-cl",
        h + "Transfer-Encoding: chunked\r\nContent-Length: 2\r\n\r\n{}");
    row("cl-te",
        h + "Content-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n{}");
    row("double-te",
        h + "Transfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n");
    row("unsupported-te", h + "Transfer-Encoding: gzip, chunked\r\n\r\n");
    row("compression", h + "Content-Encoding: gzip\r\n\r\n{}");
    row("obs-fold", h + " X-Fold: value\r\n\r\n{}");
    row("header-space", h + "Bad : value\r\n\r\n{}");
    row("bare-lf", QByteArray("HTTP/1.1 200 OK\n\n"));
    row("cr-in-value", h + "X-Foo: a\rb\r\n\r\n{}");
    row("header-null", h + QByteArray("X: a\0b\r\n\r\n", 11));
    row("missing-type",
        QByteArray("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}"));
    row("wrong-type",
        QByteArray("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n{}"));
    row("wrong-charset",
        QByteArray(h).replace("application/json",
                              "application/json; charset=gbk") +
            "\r\n{}");
    row("interim", QByteArray("HTTP/1.1 100 Continue\r\n\r\n"));
    row("bad-status", QByteArray("HTTP/1.1 20X OK\r\n\r\n"));
    row("redirect",
        QByteArray(
            "HTTP/1.1 302 Found\r\nLocation: https://evil.invalid/\r\n\r\n"),
        NetworkFailure::kRedirect);
    row("location-on-200", h + "Location: https://evil.invalid/\r\n\r\n",
        NetworkFailure::kRedirect);
    row("truncated-cl", h + "Content-Length: 3\r\n\r\n{}",
        NetworkFailure::kTruncated);
    row("extra-cl", h + "Content-Length: 2\r\n\r\n{}X");
    row("oversize-cl", h + "Content-Length: 65\r\n\r\n",
        NetworkFailure::kBounds);
    row("oversize-close", h + "\r\n" + QByteArray(65, 'a'),
        NetworkFailure::kBounds);
    row("oversize-line", h + "X: " + QByteArray(4097, 'a'),
        NetworkFailure::kBounds);
    row("header-count", h + QByteArray("X: a\r\n").repeated(65),
        NetworkFailure::kMalformed);
    const auto ch = h + "Transfer-Encoding: chunked\r\n\r\n";
    row("bad-hex", ch + "z\r\n");
    row("oversize-chunk", ch + "41\r\n", NetworkFailure::kBounds);
    row("chunk-overflow", ch + "ffffffffffffffff\r\n", NetworkFailure::kBounds);
    row("chunk-short", ch + "3\r\n{}", NetworkFailure::kTruncated);
    row("chunk-missing-crlf", ch + "2\r\n{}X\n");
    row("missing-final", ch + "2\r\n{}\r\n", NetworkFailure::kTruncated);
    row("short-trailer", ch + "0\r\nX-Test: a\r\n", NetworkFailure::kTruncated);
    row("forbidden-trailer", ch + "0\r\nContent-Length: 0\r\n\r\n");
    row("duplicate-trailer", ch + "0\r\nX: a\r\nX: b\r\n\r\n");
    row("bad-extension", ch + "2;bad=\"unclosed\r\n{}");
    row("truncated-header", h, NetworkFailure::kTruncated);
    row("oversize-status", QByteArray("HTTP/1.1 200 ") + QByteArray(1025, 'a'),
        NetworkFailure::kBounds);
  }
  void invalidFraming() {
    QFETCH(QByteArray, wire);
    QFETCH(NetworkFailure, failure);
    internal::HttpResponseParser p(64);
    NetworkFailure found = NetworkFailure::kNone;
    for (qsizetype i = 0; i < wire.size() && found == NetworkFailure::kNone;
         ++i)
      found = p.Feed(QByteArrayView(wire).sliced(i, 1));
    if (found == NetworkFailure::kNone) found = p.EndOfStream();
    QCOMPARE(found, failure);
    QVERIFY(!p.complete());
    QVERIFY(p.TakeBody().empty());
  }
  void structuralBudgets() {
    const QByteArray h =
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n";
    QByteArray headers = h;
    for (int i = 0; i < 65; ++i)
      headers += "X-" + QByteArray::number(i) + ": a\r\n";
    internal::HttpResponseParser p(65536);
    QCOMPARE(p.Feed(headers), NetworkFailure::kBounds);
    QByteArray large = h;
    for (int i = 0; i < 5; ++i)
      large +=
          "X-" + QByteArray::number(i) + ": " + QByteArray(3500, 'a') + "\r\n";
    internal::HttpResponseParser q(65536);
    QCOMPARE(q.Feed(large), NetworkFailure::kBounds);
    internal::HttpResponseParser chunks(65536);
    QCOMPARE(chunks.Feed(h + "Transfer-Encoding: chunked\r\n\r\n"),
             NetworkFailure::kNone);
    NetworkFailure f = NetworkFailure::kNone;
    for (int i = 0; i < 8193 && f == NetworkFailure::kNone; ++i)
      f = chunks.Feed("1\r\na\r\n");
    QCOMPARE(f, NetworkFailure::kBounds);
    internal::HttpResponseParser trailers(64);
    QByteArray t = h + "Transfer-Encoding: chunked\r\n\r\n0\r\n";
    for (int i = 0; i < 17; ++i) t += "X-" + QByteArray::number(i) + ": a\r\n";
    QCOMPARE(trailers.Feed(t), NetworkFailure::kBounds);
  }
  void pinningAndWire() {
    auto r = Request();
    Cancellation cancel;
    FakeDns dns;
    FakeChannel ch;
    FakeTime time;
    dns.addresses = {QHostAddress("2606:4700::1111"), QHostAddress("8.8.8.8")};
    auto result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QVERIFY(result.response);
    QCOMPARE(result.failure, NetworkFailure::kNone);
    QCOMPARE(ch.pinned, dns.addresses[0]);
    QCOMPARE(ch.peer, r.url.host());
    QCOMPARE(ch.port, quint16(443));
    QCOMPARE(dns.calls, 1);
    QCOMPARE(ch.connects, 1);
    QCOMPARE(ch.writes, 1);
    QCOMPARE(ch.aborts, 1);
    QVERIFY(!ch.wrote_before_tls);
    QVERIFY(ch.wire.contains("Host: api.minecraftservices.com\r\n"));
    QVERIFY(ch.wire.contains("Authorization: Bearer fixture-token\r\n"));
    QVERIFY(ch.wire.contains("Accept-Encoding: identity\r\n"));
    QVERIFY(ch.wire.contains("Connection: close\r\n"));
    QVERIFY(!ch.wire.contains("Cookie"));
    QCOMPARE(result.response.value.body.TransportView().toByteArray(),
             QByteArray("{}"));
  }
  void fixedUrlAndMixedDns() {
    auto r = Request();
    Cancellation cancel;
    FakeDns dns;
    FakeChannel ch;
    FakeTime time;
    r.url = QUrl("https://evil.invalid/");
    auto result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kInvalidRequest);
    QCOMPARE(dns.calls, 0);
    QCOMPARE(ch.writes, 0);
    r = Request();
    dns.addresses.append(QHostAddress("127.0.0.1"));
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kUnsafeAddress);
    QCOMPARE(ch.connects, 0);
    r.endpoint = Endpoint::kAuthlibMetadata;
    r.authlib_base = QUrl("https://auth.example.test/api/");
    r.url = AuthlibUrl(r.authlib_base, r.endpoint);
    r.bearer_token.Clear();
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kUnsafeAddress);
    QCOMPARE(ch.connects, 0);
  }
  void dnsFailuresAndCumulativeDeadline() {
    auto r = Request();
    Cancellation cancel;
    FakeDns dns;
    FakeChannel ch;
    FakeTime time;
    dns.addresses.clear();
    auto result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kDns);
    QCOMPARE(ch.connects, 0);
    dns.failure = NetworkFailure::kDns;
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kDns);
    QCOMPARE(ch.connects, 0);
    dns.failure = NetworkFailure::kNone;
    dns.addresses = {QHostAddress("8.8.8.8"), QHostAddress("::ffff:8.8.8.8")};
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kUnsafeAddress);
    QCOMPARE(ch.connects, 0);
    dns.addresses.clear();
    for (int i = 0; i < 65; ++i) dns.addresses.append(QHostAddress("8.8.8.8"));
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kBounds);
    QCOMPARE(ch.connects, 0);
    dns = FakeDns();
    ch = FakeChannel();
    r.timeout_ms = 100;
    const auto advance = [&] { time.now += 30; };
    dns.action = advance;
    ch.encrypt_action = advance;
    ch.write_action = advance;
    ch.read_action = advance;
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kDeadline);
    QCOMPARE(time.now, qint64(120));
    QCOMPARE(ch.writes, 1);
    QCOMPARE(ch.reads, 1);
    QCOMPARE(ch.aborts, 1);
  }
  void postWireAndNoRetryAfterWriteError() {
    TransportRequest r;
    r.url = ProviderUrl(r.endpoint);
    r.content_type = MediaType::kForm;
    r.body = Secret("fixture=yes");
    Cancellation cancel;
    FakeDns dns;
    FakeChannel ch;
    FakeTime time;
    auto result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QVERIFY(result.response);
    QVERIFY(!ch.wrote_before_tls);
    QVERIFY(
        ch.wire.startsWith("POST /consumers/oauth2/v2.0/token HTTP/1.1\r\n"));
    QVERIFY(ch.wire.contains(
        "Content-Type: application/x-www-form-urlencoded\r\n"));
    QVERIFY(ch.wire.contains("Content-Length: 11\r\n"));
    QVERIFY(ch.wire.endsWith("\r\n\r\nfixture=yes"));
    ch = FakeChannel();
    ch.write_failure = NetworkFailure::kIo;
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kIo);
    QCOMPARE(ch.connects, 1);
    QCOMPARE(ch.writes, 1);
    QCOMPARE(ch.reads, 0);
    QCOMPARE(ch.aborts, 1);
  }
  void ioInterrupts_data() {
    QTest::addColumn<int>("stage");
    QTest::addColumn<bool>("canceling");
    for (int i = 0; i < 4; ++i) {
      QTest::newRow(qPrintable(QString("cancel-%1").arg(i))) << i << true;
      QTest::newRow(qPrintable(QString("deadline-%1").arg(i))) << i << false;
    }
  }
  void ioInterrupts() {
    QFETCH(int, stage);
    QFETCH(bool, canceling);
    auto r = Request();
    r.timeout_ms = 100;
    Cancellation cancel;
    FakeDns dns;
    FakeChannel ch;
    FakeTime time;
    const auto action = [&] {
      if (canceling)
        cancel.Cancel();
      else
        time.now = 100;
    };
    if (stage == 0) dns.action = action;
    if (stage == 1) ch.encrypt_action = action;
    if (stage == 2) ch.write_action = action;
    if (stage == 3) ch.read_action = action;
    auto result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure,
             canceling ? NetworkFailure::kCanceled : NetworkFailure::kDeadline);
    QVERIFY(!result.response);
    QVERIFY(!result.response.value.complete);
    QVERIFY(result.response.value.body.empty());
    QCOMPARE(ch.aborts, 1);
    QVERIFY(ch.connects <= 1);
    QVERIFY(ch.writes <= 1);
    if (stage < 2) QCOMPARE(ch.writes, 0);
    if (stage == 3) QCOMPARE(ch.reads, 1);
  }
  void noRetryAndStreamingBounds() {
    auto r = Request();
    Cancellation cancel;
    FakeDns dns;
    FakeChannel ch;
    FakeTime time;
    ch.encrypt_failure = NetworkFailure::kTls;
    auto result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kTls);
    QCOMPARE(ch.writes, 0);
    QCOMPARE(ch.connects, 1);
    ch = FakeChannel();
    ch.response =
        "HTTP/1.1 307 Temporary Redirect\r\nLocation: "
        "https://evil.invalid/\r\n\r\n";
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kRedirect);
    QCOMPARE(ch.connects, 1);
    QCOMPARE(ch.writes, 1);
    QVERIFY(ch.reads < ch.response.size());
    ch = FakeChannel();
    r.max_response_bytes = 2;
    ch.response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n" +
                  QByteArray(1024, 'a');
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kBounds);
    QVERIFY(ch.offset < ch.response.size());
    ch = FakeChannel();
    ch.stall = true;
    ch.read_action = [&] { time.now += 10; };
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kIdle);
    QCOMPARE(time.now, qint64(5000));
    time.now = 0;
    ch = FakeChannel();
    ch.read_action = [&] { time.now += 9; };
    r.timeout_ms = 100;
    result = Worker(
        [&] { return internal::ExchangePinned(r, cancel, dns, ch, time); });
    QCOMPARE(result.failure, NetworkFailure::kDeadline);
    QVERIFY(ch.reads < ch.response.size());
  }
  void nativeEntranceNeverConnectsInTheseTests() {
    auto r = Request();
    Cancellation cancel;
    SecureAccountTransport native;
    QCOMPARE(native.SendDetailed(r, cancel).failure,
             NetworkFailure::kWrongThread);
    cancel.Cancel();
    auto result = Worker([&] { return native.SendDetailed(r, cancel); });
    QCOMPARE(result.failure, NetworkFailure::kCanceled);
    QVERIFY(!result.response);
  }
};
}  // namespace narcissus::qt::accounts
QTEST_GUILESS_MAIN(narcissus::qt::accounts::AccountNetworkTests)
#include "account_network_tests.moc"
