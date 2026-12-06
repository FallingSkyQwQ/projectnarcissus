// SPDX-License-Identifier: GPL-3.0-only
#include <QCoreApplication>
#include <QNetworkProxy>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>
#include <memory>
#include <type_traits>

#include "qt/accounts/callback/exclusive_loopback_internal.h"
#include "qt/accounts/callback/oauth_loopback_listener.h"
#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#endif
namespace narcissus::qt::accounts {
namespace {
MicrosoftConfig Config() {
  return {QString("test-runtime-fixture"), QUrl("http://localhost/")};
}
QByteArray Callback(const OAuthLoopbackStart& start, QByteArray state = {},
                    QByteArray tail = "code=fixture-code") {
  if (state.isEmpty())
    state =
        QUrlQuery(start.authorization_url).queryItemValue("state").toLatin1();
  return "GET /?state=" + state + '&' + tail + " HTTP/1.1\r\nHost: localhost:" +
         QByteArray::number(start.config.redirect_uri.port()) + "\r\n\r\n";
}
void Connect(QTcpSocket& socket, quint16 port,
             const QHostAddress& address = QHostAddress("127.0.0.1")) {
  socket.setProxy(QNetworkProxy::NoProxy);
  socket.connectToHost(address, port);
}
bool Rebind(quint16 port) {
  QTcpServer v4, v6;
  v4.setProxy(QNetworkProxy::NoProxy);
  v6.setProxy(QNetworkProxy::NoProxy);
  return v4.listen(QHostAddress("127.0.0.1"), port) &&
         v6.listen(QHostAddress("::1"), port);
}
}  // namespace
class OAuthLoopbackTests final : public QObject {
  Q_OBJECT
 private slots:
  void nativeExclusiveBindPolicy() {
    QTcpServer v4, v6;
    v4.setProxy(QNetworkProxy::NoProxy);
    v6.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(internal::ListenExclusiveLoopback(v4, false, 0));
    QVERIFY(internal::ListenExclusiveLoopback(v6, true, v4.serverPort()));
    QCOMPARE(v4.serverAddress(), QHostAddress("127.0.0.1"));
    QCOMPARE(v6.serverAddress(), QHostAddress("::1"));
    QCOMPARE(v4.serverPort(), v6.serverPort());
    int value = 0;
#ifdef Q_OS_WIN
    int length = sizeof(value);
    QCOMPARE(getsockopt(static_cast<SOCKET>(v4.socketDescriptor()), SOL_SOCKET,
                        SO_EXCLUSIVEADDRUSE, reinterpret_cast<char*>(&value),
                        &length),
             0);
    QCOMPARE(value, 1);
    length = sizeof(value);
    value = 0;
    QCOMPARE(
        getsockopt(static_cast<SOCKET>(v6.socketDescriptor()), IPPROTO_IPV6,
                   IPV6_V6ONLY, reinterpret_cast<char*>(&value), &length),
        0);
    QCOMPARE(value, 1);
#else
    socklen_t length = sizeof(value);
    QCOMPARE(getsockopt(static_cast<int>(v4.socketDescriptor()), SOL_SOCKET,
                        SO_REUSEADDR, &value, &length),
             0);
    QCOMPARE(value, 0);
#endif
    QTcpSocket competitor;
    competitor.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(!competitor.bind(
        QHostAddress("127.0.0.1"), v4.serverPort(),
        QAbstractSocket::ShareAddress | QAbstractSocket::ReuseAddressHint));
    const auto port = v4.serverPort();
    v4.close();
    v6.close();
    QVERIFY(Rebind(port));
  }
  void explicitDualStackStartAndOneShot() {
    static_assert(!std::is_copy_constructible_v<OAuthGrant>);
    static_assert(!std::is_copy_constructible_v<Secret>);
    OAuthLoopbackListener listener;
    QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
    QVERIFY(!listener.listening());
    QCOMPARE(listener.port(), quint16(0));
    QVERIFY(!listener.TakeGrant());
    auto start = listener.Start(Config());
    QVERIFY(start);
    QVERIFY(listener.listening());
    QVERIFY(listener.port() > 0);
    QCOMPARE(start.value.config.redirect_uri.port(), int(listener.port()));
    QVERIFY(!Rebind(listener.port()));
    QVERIFY(!listener.Start(Config()));
    QTcpSocket socket;
    Connect(socket, listener.port(), QHostAddress("::1"));
    QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
    QCOMPARE(socket.peerAddress(), QHostAddress("::1"));
    auto request = Callback(start.value);
    socket.write(request.first(13));
    socket.flush();
    QTest::qWait(20);
    QVERIFY(!listener.finished());
    socket.write(request.mid(13));
    socket.flush();
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(listener.finished());
    QVERIFY(!listener.listening());
    QVERIFY(!listener.error());
    QVERIFY(Rebind(listener.port()));
    auto grant = listener.TakeGrant();
    QVERIFY(grant);
    QCOMPARE(grant->code.TransportView().toByteArray(),
             QByteArray("fixture-code"));
    QCOMPARE(grant->config.redirect_uri, start.value.config.redirect_uri);
    QVERIFY(!grant->verifier.empty());
    QVERIFY(!listener.TakeGrant());
    listener.Cancel();
    QCOMPARE(done.count(), 1);
    QTcpSocket replay;
    Connect(replay, listener.port());
    QTRY_COMPARE(replay.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(done.count(), 1);
  }
  void invalidThenValid_data() {
    QTest::addColumn<int>("kind");
    QTest::newRow("state") << 0;
    QTest::newRow("host") << 1;
    QTest::newRow("path") << 2;
    QTest::newRow("absolute") << 3;
    QTest::newRow("forwarded") << 4;
    QTest::newRow("body") << 5;
  }
  void invalidThenValid() {
    QFETCH(int, kind);
    OAuthLoopbackListener listener;
    QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
    auto start = listener.Start(Config());
    QVERIFY(start);
    auto bad = Callback(start.value, "wrong-state");
    if (kind != 0) bad = Callback(start.value);
    if (kind == 1) bad.replace("Host: localhost:", "Host: evil.invalid:");
    if (kind == 2) bad.replace("GET /?", "GET /other?");
    if (kind == 3) bad.replace("GET /?", "GET http://localhost/?");
    if (kind == 4) {
      bad.replace("Host: localhost:", "Host: evil.invalid:");
      bad.replace("\r\n\r\n",
                  "\r\nX-Forwarded-Host: localhost\r\nX-Forwarded-For: "
                  "127.0.0.1\r\n\r\n");
    }
    if (kind == 5) bad.replace("\r\n\r\n", "\r\nContent-Length: 1\r\n\r\nx");
    QTcpSocket invalid;
    Connect(invalid, listener.port());
    QTRY_COMPARE(invalid.state(), QAbstractSocket::ConnectedState);
    invalid.write(bad);
    invalid.flush();
    QTRY_COMPARE(invalid.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(done.count(), 0);
    QVERIFY(listener.listening());
    QVERIFY(!listener.TakeGrant());
    const auto response = invalid.readAll();
    QVERIFY(response.startsWith("HTTP/1.1 400 Bad Request\r\n"));
    QVERIFY(response.contains("Cache-Control: no-store\r\n"));
    QVERIFY(!response.contains("wrong-state"));
    QVERIFY(!response.contains("fixture-code"));
    QTcpSocket valid;
    Connect(valid, listener.port());
    QTRY_COMPARE(valid.state(), QAbstractSocket::ConnectedState);
    valid.write(Callback(start.value));
    valid.flush();
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(listener.TakeGrant());
    QVERIFY(Rebind(listener.port()));
  }
  void matchingStateErrorConsumes_data() {
    QTest::addColumn<QByteArray>("tail");
    QTest::addColumn<ErrorCode>("code");
    QTest::newRow("denied")
        << QByteArray(
               "error=access_denied&error_description=never-reflect-this")
        << ErrorCode::kProvider;
    QTest::newRow("missing-code")
        << QByteArray("session_state=fixture") << ErrorCode::kMalformed;
    QTest::newRow("empty-code") << QByteArray("code=") << ErrorCode::kMalformed;
    QTest::newRow("code-and-error")
        << QByteArray("code=fixture&error=access_denied")
        << ErrorCode::kMalformed;
  }
  void matchingStateErrorConsumes() {
    QFETCH(QByteArray, tail);
    QFETCH(ErrorCode, code);
    OAuthLoopbackListener listener;
    QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
    auto start = listener.Start(Config());
    QVERIFY(start);
    QTcpSocket socket;
    Connect(socket, listener.port());
    QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
    socket.write(Callback(start.value, {}, tail));
    socket.flush();
    QTRY_COMPARE(done.count(), 1);
    QCOMPARE(listener.error().code, code);
    QVERIFY(!listener.listening());
    QVERIFY(!listener.TakeGrant());
    QVERIFY(Rebind(listener.port()));
    QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
    const auto response = socket.readAll();
    QVERIFY(!response.contains("never-reflect-this"));
    QVERIFY(!response.contains(QUrlQuery(start.value.authorization_url)
                                   .queryItemValue("state")
                                   .toLatin1()));
    listener.Cancel();
    QCOMPARE(done.count(), 1);
  }
  void cancellationExpiryAndDestruction() {
    quint16 port = 0;
    {
      OAuthLoopbackListener listener;
      QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
      auto start = listener.Start(Config());
      QVERIFY(start);
      port = listener.port();
      QTcpSocket partial;
      Connect(partial, port);
      QTRY_COMPARE(partial.state(), QAbstractSocket::ConnectedState);
      partial.write("GET /?state=");
      partial.flush();
      QTest::qWait(20);
      listener.Cancel();
      QCOMPARE(done.count(), 1);
      QCOMPARE(listener.error().code, ErrorCode::kCanceled);
      QVERIFY(Rebind(port));
      QVERIFY(!listener.TakeGrant());
      listener.Cancel();
      QCOMPARE(done.count(), 1);
    }
    {
      OAuthLoopbackListener listener;
      QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
      LoopbackLimits limits;
      limits.lifetime_ms = 80;
      QVERIFY(listener.Start(Config(), limits));
      port = listener.port();
      QTRY_COMPARE(done.count(), 1);
      QCOMPARE(listener.error().code, ErrorCode::kExpired);
      QVERIFY(Rebind(port));
      QVERIFY(!listener.TakeGrant());
    }
    int terminal = 0;
    {
      auto listener = std::make_unique<OAuthLoopbackListener>();
      QObject::connect(listener.get(), &OAuthLoopbackListener::Finished, this,
                       [&] { ++terminal; });
      QVERIFY(listener->Start(Config()));
      port = listener->port();
      listener.reset();
      QCOMPARE(terminal, 1);
      QVERIFY(Rebind(port));
    }
  }
  void boundsAndSlowConnections() {
    OAuthLoopbackListener listener;
    QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
    LoopbackLimits limits;
    limits.idle_ms = 200;
    limits.connection_ms = 600;
    limits.connections = 1;
    limits.request_bytes = 256;
    auto start = listener.Start(Config(), limits);
    QVERIFY(start);
    QTcpSocket slow;
    Connect(slow, listener.port());
    QTRY_COMPARE(slow.state(), QAbstractSocket::ConnectedState);
    slow.write("GET /");
    slow.flush();
    QTest::qWait(10);
    QTcpSocket excess;
    Connect(excess, listener.port());
    QTRY_COMPARE(excess.state(), QAbstractSocket::UnconnectedState);
    QTRY_COMPARE(slow.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(done.count(), 0);
    QVERIFY(listener.listening());
    QTcpSocket huge;
    Connect(huge, listener.port());
    QTRY_COMPARE(huge.state(), QAbstractSocket::ConnectedState);
    huge.write(QByteArray(257, 'x'));
    huge.flush();
    QTRY_COMPARE(huge.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(done.count(), 0);
    QTcpSocket valid;
    Connect(valid, listener.port());
    QTRY_COMPARE(valid.state(), QAbstractSocket::ConnectedState);
    valid.write(Callback(start.value));
    valid.flush();
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(listener.TakeGrant());
  }
  void drippingConnectionAndLateExpiry() {
    OAuthLoopbackListener listener;
    LoopbackLimits limits;
    limits.idle_ms = 300;
    limits.connection_ms = 180;
    auto start = listener.Start(Config(), limits);
    QVERIFY(start);
    QTcpSocket drip;
    Connect(drip, listener.port());
    QTRY_COMPARE(drip.state(), QAbstractSocket::ConnectedState);
    for (int i = 0; i < 12 && drip.state() == QAbstractSocket::ConnectedState;
         ++i) {
      drip.write("x");
      drip.flush();
      QTest::qWait(25);
    }
    QTRY_COMPARE(drip.state(), QAbstractSocket::UnconnectedState);
    QVERIFY(listener.listening());
    QVERIFY(!listener.finished());
    listener.Cancel();
    QVERIFY(Rebind(listener.port()));
    OAuthLoopbackListener late;
    QSignalSpy done(&late, &OAuthLoopbackListener::Finished);
    limits.lifetime_ms = 80;
    auto late_start = late.Start(Config(), limits);
    QVERIFY(late_start);
    QTcpSocket callback;
    Connect(callback, late.port());
    QTRY_COMPARE(callback.state(), QAbstractSocket::ConnectedState);
    QThread::msleep(
        100);  // No event dispatch: checks must happen in Read/Accept too.
    callback.write(Callback(late_start.value));
    callback.flush();
    QTRY_COMPARE(done.count(), 1);
    QCOMPARE(late.error().code, ErrorCode::kExpired);
    QVERIFY(!late.TakeGrant());
    QVERIFY(Rebind(late.port()));
  }
  void simultaneousCallbacksExactlyOnce() {
    OAuthLoopbackListener listener;
    QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
    auto start = listener.Start(Config());
    QVERIFY(start);
    QTcpSocket first, second;
    Connect(first, listener.port());
    Connect(second, listener.port());
    QTRY_COMPARE(first.state(), QAbstractSocket::ConnectedState);
    QTRY_COMPARE(second.state(), QAbstractSocket::ConnectedState);
    auto request = Callback(start.value);
    // Forwarded headers must not replace the actual loopback socket peer.
    request.replace("\r\n\r\n", "\r\nX-Forwarded-For: 203.0.113.1\r\n\r\n");
    first.write(request);
    second.write(request);
    first.flush();
    second.flush();
    QTRY_COMPARE(done.count(), 1);
    QVERIFY(listener.TakeGrant());
    QVERIFY(!listener.TakeGrant());
    QTest::qWait(30);
    QCOMPARE(done.count(), 1);
    QVERIFY(Rebind(listener.port()));
  }
  void activeOverflowConsumesTotalBudget() {
    OAuthLoopbackListener listener;
    QSignalSpy done(&listener, &OAuthLoopbackListener::Finished);
    LoopbackLimits limits;
    limits.connections = 1;
    limits.accepted_connections = 2;
    auto start = listener.Start(Config(), limits);
    QVERIFY(start);
    QTcpSocket held;
    QSignalSpy held_connected(&held, &QTcpSocket::connected);
    Connect(held, listener.port());
    QVERIFY(QTest::qWaitFor([&] { return held_connected.count() == 1; }));
    int tcp_connected = 1;
    for (int i = 0; i < 3; ++i) {
      QTcpSocket overflow;
      QSignalSpy connected(&overflow, &QTcpSocket::connected);
      Connect(overflow, listener.port());
      QVERIFY(QTest::qWaitFor([&] { return connected.count() == 1; }));
      ++tcp_connected;
      QVERIFY(QTest::qWaitFor([&] {
        return overflow.state() == QAbstractSocket::UnconnectedState;
      }));
      QCOMPARE(held.state(), QAbstractSocket::ConnectedState);
      QCOMPARE(done.count(), 0);
    }
    held.abort();
    // A queued turn confirms the accepted held socket has left the active set,
    // rather than letting an active-limit rejection mask the total-limit bug.
    QVERIFY(QTest::qWaitFor([&] {
      for (auto* socket : listener.findChildren<QTcpSocket*>())
        if (socket->state() == QAbstractSocket::ConnectedState) return false;
      return true;
    }));
    QTcpSocket fifth;
    QSignalSpy fifth_connected(&fifth, &QTcpSocket::connected);
    QObject::connect(&fifth, &QTcpSocket::connected, this, [&] {
      fifth.write(Callback(start.value));
      fifth.flush();
    });
    Connect(fifth, listener.port());
    QVERIFY(QTest::qWaitFor([&] { return fifth_connected.count() == 1; }));
    ++tcp_connected;
    QVERIFY(QTest::qWaitFor(
        [&] { return fifth.state() == QAbstractSocket::UnconnectedState; }));
    QCOMPARE(tcp_connected, 5);
    qInfo(
        "accepted-budget regression: configuredTotal=2 TCPconnected=%d "
        "terminal=%d",
        tcp_connected, static_cast<int>(done.count()));
    QCOMPARE(done.count(), 0);
    QVERIFY(!listener.TakeGrant());
    listener.Cancel();
    QCOMPARE(done.count(), 1);
    QCOMPARE(listener.error().code, ErrorCode::kCanceled);
    QVERIFY(Rebind(listener.port()));
  }
  void totalConnectionBudget() {
    OAuthLoopbackListener listener;
    LoopbackLimits limits;
    limits.accepted_connections = 1;
    limits.lifetime_ms = 400;
    QVERIFY(listener.Start(Config(), limits));
    QTcpSocket first;
    Connect(first, listener.port());
    QTRY_COMPARE(first.state(), QAbstractSocket::ConnectedState);
    first.write("GET / HTTP/1.1\r\nHost: invalid\r\n\r\n");
    first.flush();
    QTRY_COMPARE(first.state(), QAbstractSocket::UnconnectedState);
    QTcpSocket second;
    Connect(second, listener.port());
    QTRY_COMPARE(second.state(), QAbstractSocket::UnconnectedState);
    QTRY_VERIFY(listener.finished());
    QCOMPARE(listener.error().code, ErrorCode::kExpired);
  }
  void failClosedBindingAndInvalidConfig() {
    OAuthLoopbackListener listener;
    QVERIFY(!listener.Start({}));
    QVERIFY(!listener.listening());
    LoopbackLimits invalid;
    invalid.connections = 5;
    QVERIFY(!listener.Start(Config(), invalid));
    QVERIFY(!listener.listening());
    QTcpServer blocker;
    blocker.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(blocker.listen(QHostAddress("::1"), 0));
    auto config = Config();
    config.redirect_uri.setPort(blocker.serverPort());
    auto start = listener.Start(config);
    QVERIFY(!start);
    QVERIFY(!listener.listening());
    QCOMPARE(start.error.code, ErrorCode::kTransport);
    QTcpServer v4;
    v4.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(v4.listen(QHostAddress("127.0.0.1"), blocker.serverPort()));
    v4.close();
    blocker.close();
    start = listener.Start(config);
    QVERIFY(start);
    QCOMPARE(start.value.config.redirect_uri, config.redirect_uri);
    listener.Cancel();
    QVERIFY(Rebind(listener.port()));
  }
};
}  // namespace narcissus::qt::accounts
QTEST_GUILESS_MAIN(narcissus::qt::accounts::OAuthLoopbackTests)
#include "oauth_loopback_tests.moc"
