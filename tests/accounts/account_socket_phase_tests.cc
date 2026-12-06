// SPDX-License-Identifier: GPL-3.0-only
#include <QEventLoop>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <functional>

#include "qt/accounts/network/network_io_internal.h"
namespace narcissus::qt::accounts {
namespace {
// Narrow Qt-state/signal seam, not a FakeChannel::Encrypt delay. Uses the SAME
// production phase wait and real monotonic timer/event dispatcher. No TLS or
// native SYN latency claim; the owned TCP case below uses a real socket too.
class DelayedTcpSocket final : public QTcpSocket {
 public:
  void Begin(int ms) {
    setSocketState(ConnectingState);
    emit stateChanged(ConnectingState);
    QTimer::singleShot(ms, this, [this] {
      if (state() != ConnectingState) return;
      ++connected_events;
      setSocketState(ConnectedState);
      emit stateChanged(ConnectedState);
      emit connected();
    });
  }
  int connected_events = 0;
};
struct Outcome {
  NetworkFailure failure = NetworkFailure::kNone;
  QAbstractSocket::SocketState state = QAbstractSocket::UnconnectedState;
  qint64 elapsed = 0;
  int ticks = 0, connected_events = 0;
  bool owned_listening = false;
  bool socket_error = false;
};
Outcome Worker(std::function<Outcome()> fn) {
  Outcome out;
  auto* thread = QThread::create([&] { out = fn(); });
  thread->start();
  thread->wait();
  delete thread;
  return out;
}
}  // namespace
class AccountSocketPhaseTests final : public QObject {
  Q_OBJECT
 private slots:
  void initTestCase() { QTest::failOnWarning(); }
  void delayedConnectedSurvivesSeveralTicks() {
    auto out = Worker([] {
      Outcome o;
      DelayedTcpSocket socket;
      Cancellation cancel;
      internal::RealMonotonicTime time;
      internal::IoBudget budget(time, cancel, 1000);
      QTimer observer;
      QObject::connect(&observer, &QTimer::timeout, &socket,
                       [&] { ++o.ticks; });
      observer.start(10);
      socket.Begin(85);
      o.failure = internal::AwaitSocketPhase(
          socket, internal::SocketPhase::kConnected, budget);
      o.elapsed = time.Milliseconds();
      o.state = socket.state();
      o.connected_events = socket.connected_events;
      return o;
    });
    QCOMPARE(out.failure, NetworkFailure::kNone);
    QCOMPARE(out.state, QAbstractSocket::ConnectedState);
    QCOMPARE(out.connected_events, 1);
    QVERIFY(out.ticks >= 3);
    QVERIFY(out.elapsed >= 70);
    qInfo("production phase seam: delayedConnected=%lldms survivedTicks=%d",
          out.elapsed, out.ticks);
  }
  void deadlineAndCancelAbortPendingTcp_data() {
    QTest::addColumn<bool>("canceling");
    QTest::newRow("deadline") << false;
    QTest::newRow("cancel") << true;
  }
  void deadlineAndCancelAbortPendingTcp() {
    QFETCH(bool, canceling);
    auto out = Worker([&] {
      Outcome o;
      DelayedTcpSocket socket;
      Cancellation cancel;
      internal::RealMonotonicTime time;
      internal::IoBudget budget(time, cancel, canceling ? 1000 : 70);
      socket.Begin(180);
      if (canceling) QTimer::singleShot(35, &socket, [&] { cancel.Cancel(); });
      o.failure = internal::AwaitSocketPhase(
          socket, internal::SocketPhase::kConnected, budget);
      o.elapsed = time.Milliseconds();
      o.state = socket.state();
      // Dispatch beyond the original delayed signal. Aborted state must prevent
      // late completion; no one-shot success can resurrect after cancel/expiry.
      QEventLoop drain;
      QTimer::singleShot(210, &drain, &QEventLoop::quit);
      drain.exec();
      o.connected_events = socket.connected_events;
      return o;
    });
    QCOMPARE(out.failure,
             canceling ? NetworkFailure::kCanceled : NetworkFailure::kDeadline);
    QCOMPARE(out.state, QAbstractSocket::UnconnectedState);
    QCOMPARE(out.connected_events, 0);
    QVERIFY(out.elapsed >= (canceling ? 30 : 70));
    QVERIFY(out.elapsed < 180);
  }
  void realOwnedTcpConnectsWithoutTlsOrProvider() {
    auto out = Worker([] {
      Outcome o;
      QTcpServer server;
      server.setProxy(QNetworkProxy::NoProxy);
      o.owned_listening = server.listen(QHostAddress("127.0.0.1"), 0);
      if (!o.owned_listening) return o;
      QTcpSocket socket;
      socket.setProxy(QNetworkProxy::NoProxy);
      Cancellation cancel;
      internal::RealMonotonicTime time;
      internal::IoBudget budget(time, cancel, 1000);
      socket.connectToHost(QHostAddress("127.0.0.1"), server.serverPort());
      o.failure = internal::AwaitSocketPhase(
          socket, internal::SocketPhase::kConnected, budget);
      o.state = socket.state();
      o.elapsed = time.Milliseconds();
      return o;
    });
    QVERIFY(out.owned_listening);
    QCOMPARE(out.failure, NetworkFailure::kNone);
    QCOMPARE(out.state, QAbstractSocket::ConnectedState);
  }
  void realOwnedUnavailableTcpEndsWithObservedErrorOrDeadline() {
    auto out = Worker([] {
      Outcome o;
      QTcpServer server;
      server.setProxy(QNetworkProxy::NoProxy);
      o.owned_listening = server.listen(QHostAddress("127.0.0.1"), 0);
      if (!o.owned_listening) return o;
      const auto port = server.serverPort();
      server.close();
      QTcpSocket socket;
      socket.setProxy(QNetworkProxy::NoProxy);
      Cancellation cancel;
      internal::RealMonotonicTime time;
      internal::IoBudget budget(time, cancel, 80);
      QObject::connect(&socket, &QTcpSocket::errorOccurred, &socket,
                       [&](QAbstractSocket::SocketError) {
                         o.socket_error =
                             budget.Check() == NetworkFailure::kNone;
                       });
      socket.connectToHost(QHostAddress("127.0.0.1"), port);
      o.failure = internal::AwaitSocketPhase(
          socket, internal::SocketPhase::kConnected, budget);
      o.state = socket.state();
      o.elapsed = time.Milliseconds();
      return o;
    });
    QVERIFY(out.owned_listening);
    // On Windows the local unavailable-port SYN can stay pending past this
    // request budget. Error wins only if actually observed before expiry.
    QCOMPARE(out.failure, out.socket_error ? NetworkFailure::kIo
                                           : NetworkFailure::kDeadline);
    if (!out.socket_error) QVERIFY(out.elapsed >= 80);
    QCOMPARE(out.state, QAbstractSocket::UnconnectedState);
  }
};
}  // namespace narcissus::qt::accounts
QTEST_GUILESS_MAIN(narcissus::qt::accounts::AccountSocketPhaseTests)
#include "account_socket_phase_tests.moc"
