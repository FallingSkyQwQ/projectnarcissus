// SPDX-License-Identifier: GPL-3.0-only
#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTest>
#include <vector>

#include "qt/platform/desktop_test_policy.h"
#include "qt/platform/helper_console.h"

namespace narcissus::qt {
namespace {
class ScopedEnvironment {
 public:
  explicit ScopedEnvironment(const char* name)
      : name_(name),
        present_(qEnvironmentVariableIsSet(name)),
        value_(qgetenv(name)) {}
  ~ScopedEnvironment() {
    if (present_)
      qputenv(name_.constData(), value_);
    else
      qunsetenv(name_.constData());
  }

 private:
  QByteArray name_;
  bool present_;
  QByteArray value_;
};
}  // namespace

class TestPolicyTests : public QObject {
  Q_OBJECT
 private slots:
  void initTestCase() { QTest::failOnWarning(); }
  void BackendPermissionIsExplicit() {
    QVERIFY(GuiTestBackendAllowed({}, false));
    QVERIFY(GuiTestBackendAllowed("offscreen", false));
    // Pure string policy evaluation, NOT a windows-QPA process launch.
    for (const auto& backend : {"windows", "windows:darkmode=2",
                                "offscreen;windows", "xcb", "wayland"}) {
      QVERIFY(!GuiTestBackendAllowed(backend, false));
      QVERIFY(GuiTestBackendAllowed(backend, true));
    }
  }
  void BootstrapDefaultsBeforeGuiApplication() {
    ScopedEnvironment platform("QT_QPA_PLATFORM");
    ScopedEnvironment quick("QT_QUICK_BACKEND");
    ScopedEnvironment rhi("QSG_RHI_BACKEND");
    ScopedEnvironment opengl("QT_OPENGL");
    ScopedEnvironment permission("NARCISSUS_ALLOW_DESKTOP_TESTS");
    qunsetenv("QT_QPA_PLATFORM");
    qunsetenv("NARCISSUS_ALLOW_DESKTOP_TESTS");
    char name[] = "policy-unit";
    char* args[] = {name};
    QVERIFY(PrepareGuiTest(1, args));
    QCOMPARE(qgetenv("QT_QPA_PLATFORM"), QByteArray("offscreen"));
    QCOMPARE(qgetenv("QT_QUICK_BACKEND"), QByteArray("software"));
    QCOMPARE(qgetenv("QSG_RHI_BACKEND"), QByteArray("software"));
    QCOMPARE(qgetenv("QT_OPENGL"), QByteArray("software"));
  }
  void RawPlatformArgumentsAfterTerminator_data() {
    QTest::addColumn<QStringList>("arguments");
    QTest::newRow("platform-after-terminator")
        << QStringList{"--smoke-test", "--", "-platform", "windows"};
    QTest::newRow("raw-smoke-marker-after-terminator")
        << QStringList{"--", "--smoke-test", "-platform", "windows"};
    QTest::newRow("platform-equals-after-terminator")
        << QStringList{"--", "--smoke-test", "-platform=windows"};
    QTest::newRow("long-platform-after-terminator")
        << QStringList{"--smoke-test", "--", "--platform", "windows"};
    QTest::newRow("long-platform-equals-after-terminator")
        << QStringList{"--smoke-test", "--", "--platform=windows"};
    QTest::newRow("offscreen-does-not-mask-later-native-switch") << QStringList{
        "--smoke-test", "-platform", "offscreen", "--", "-platform", "windows"};
    QTest::newRow("missing-platform-value-after-terminator")
        << QStringList{"--smoke-test", "--", "-platform"};
  }
  void RawPlatformArgumentsAfterTerminator() {
    QFETCH(QStringList, arguments);
    ScopedEnvironment platform("QT_QPA_PLATFORM");
    ScopedEnvironment permission("NARCISSUS_ALLOW_DESKTOP_TESTS");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("NARCISSUS_ALLOW_DESKTOP_TESTS", "0");
    QList<QByteArray> storage{QByteArray("pure-argument-helper")};
    for (const auto& argument : arguments) storage.append(argument.toUtf8());
    std::vector<char*> argv;
    for (auto& argument : storage) argv.push_back(argument.data());
    // Pure helper calls only. No QGuiApplication, QPA backend or child process
    // is ever constructed with these native argument strings.
    QVERIFY(HasTestArgument(int(argv.size()), argv.data(), "--smoke-test"));
    QVERIFY(!PrepareGuiTest(int(argv.size()), argv.data()));
    QCOMPARE(qgetenv("QT_QPA_PLATFORM"), QByteArray("offscreen"));
    QCOMPARE(qgetenv("NARCISSUS_ALLOW_DESKTOP_TESTS"), QByteArray("0"));
  }
  void RawLiveMarkerAfterTerminator() {
    char name[] = "pure-argument-helper";
    char terminator[] = "--";
    char live[] = "--live-minecraft-test";
    char* argv[] = {name, terminator, live};
    QVERIFY(HasTestArgument(3, argv, "--live-minecraft-test"));
  }
  void LiveMinecraftNeedsIndependentAuthorization() {
    ScopedEnvironment live("NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP");
    ScopedEnvironment native("NARCISSUS_ALLOW_DESKTOP_TESTS");
    qunsetenv("NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP");
    qputenv("NARCISSUS_ALLOW_DESKTOP_TESTS", "1");
    QVERIFY(!LiveMinecraftTestAllowed(true));
    qputenv("NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP", "0");
    QVERIFY(!LiveMinecraftTestAllowed(true));
    qputenv("NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP", "1");
    QVERIFY(!LiveMinecraftTestAllowed(false));
    QVERIFY(LiveMinecraftTestAllowed(true));
  }
  void DeniedInteractiveCli_data() {
    QTest::addColumn<QString>("program");
    QTest::addColumn<QStringList>("args");
    QTest::newRow("live-minecraft-denied")
        << QString(NARCISSUS_POLICY_MINECRAFT)
        << QStringList{"--live-minecraft-test"};
#ifdef NARCISSUS_POLICY_WINDOW
    // Deliberately invalid QPA avoids EVER launching with windows/native QPA,
    // even if a broken preflight accidentally lets the command through.
    QTest::newRow("window-platform-switch")
        << QString(NARCISSUS_POLICY_WINDOW)
        << QStringList{"-platform", "desktop-policy-invalid"};
    QTest::newRow("window-platform-equals")
        << QString(NARCISSUS_POLICY_WINDOW)
        << QStringList{"-platform=desktop-policy-invalid"};
    QTest::newRow("font-platform-switch")
        << QString(NARCISSUS_POLICY_FONT)
        << QStringList{"-platform", "desktop-policy-invalid"};
    QTest::newRow("smoke-platform-switch")
        << QString(NARCISSUS_POLICY_APP)
        << QStringList{"--smoke-test", "-platform", "desktop-policy-invalid"};
#endif
  }
  void DeniedInteractiveCli() {
    QFETCH(QString, program);
    QFETCH(QStringList, args);
    QProcess child;
    ConfigureConsoleOnlyHelper(child);
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("QT_QPA_PLATFORM", "offscreen");
    environment.insert("QT_QUICK_BACKEND", "software");
    environment.remove("NARCISSUS_ALLOW_DESKTOP_TESTS");
    environment.remove("NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP");
    child.setProcessEnvironment(environment);
    child.start(program, args);
    QVERIFY(child.waitForFinished(10000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 64);
    const auto error = child.readAllStandardError();
    QVERIFY2(error.contains("refused before application creation"),
             error.constData());
    QVERIFY(!error.contains("Could not find the Qt platform plugin"));
  }
  void HelperConsoleFlagsPreservePipesAndGameVisibility() {
#ifdef Q_OS_WIN
    QProcess helper;
    ConfigureConsoleOnlyHelper(helper);
    STARTUPINFOW startup{};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.wShowWindow = SW_SHOWNORMAL;
    QProcess::CreateProcessArguments args{};
    args.flags =
        CREATE_NEW_CONSOLE | DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT;
    args.startupInfo = &startup;
    const auto helper_modifier = helper.createProcessArgumentsModifier();
    QVERIFY(bool(helper_modifier));
    helper_modifier(&args);
    QVERIFY(args.flags & CREATE_NO_WINDOW);
    QVERIFY(!(args.flags & (CREATE_NEW_CONSOLE | DETACHED_PROCESS)));
    QVERIFY(args.flags & CREATE_UNICODE_ENVIRONMENT);
    QVERIFY(startup.dwFlags & STARTF_USESTDHANDLES);
    QVERIFY(startup.dwFlags & STARTF_USESHOWWINDOW);
    QCOMPARE(startup.wShowWindow, WORD(SW_HIDE));

    QProcess game;
    ConfigureGameConsole(game);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNORMAL;
    args.flags = CREATE_NEW_CONSOLE | CREATE_UNICODE_ENVIRONMENT;
    const auto game_modifier = game.createProcessArgumentsModifier();
    QVERIFY(bool(game_modifier));
    game_modifier(&args);
    QVERIFY(args.flags & CREATE_NO_WINDOW);
    QVERIFY(!(args.flags & CREATE_NEW_CONSOLE));
    QCOMPARE(startup.dwFlags,
             DWORD(STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW));
    QCOMPARE(startup.wShowWindow, WORD(SW_SHOWNORMAL));
#else
    QSKIP(
        "Win32 creation flags are tested only on Windows; no native GUI "
        "required.");
#endif
  }
  void ConsoleOnlyChildHasNoConsole() {
#ifdef Q_OS_WIN
    QProcess child;
    ConfigureConsoleOnlyHelper(child);
    child.start(QCoreApplication::applicationFilePath(),
                {"--console-only-probe"});
    QVERIFY(child.waitForFinished(5000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 0);
    QCOMPARE(child.readAllStandardOutput().trimmed(), QByteArray("NO_CONSOLE"));
#else
    QSKIP("Windows console allocation regression; not a GUI fixture.");
#endif
  }
};
}  // namespace narcissus::qt

int main(int argc, char* argv[]) {
#ifdef Q_OS_WIN
  if (narcissus::qt::HasTestArgument(argc, argv, "--console-only-probe")) {
    if (GetConsoleWindow()) return 1;
    std::puts("NO_CONSOLE");
    return 0;
  }
#endif
  QCoreApplication application(argc, argv);
  narcissus::qt::TestPolicyTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "test_policy_tests.moc"
