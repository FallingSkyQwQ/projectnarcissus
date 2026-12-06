// SPDX-License-Identifier: GPL-3.0-only
#include <QAccessible>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRawFont>
#include <QScopeGuard>
#include <QScreen>
#include <QSignalSpy>
#include <QSizeF>
#include <QSqlDatabase>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

#include "../minecraft/minecraft_fixture.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#include <windowsx.h>
#endif

#include "app/translation_manager.h"
#include "app/typography/brand_typography.h"
#include "app/window/window_controller.h"
#include "qt/application/application_facade.h"
#include "qt/platform/desktop_test_policy.h"

namespace narcissus::app {
namespace {
QByteArray Read(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void DrainDatabase(const QString& owner_lock = {}) {
  QElapsedTimer timer;
  timer.start();
  while ((!QSqlDatabase::connectionNames().isEmpty() ||
          (!owner_lock.isEmpty() && QFileInfo::exists(owner_lock))) &&
         timer.elapsed() < 5000) {
    QCoreApplication::processEvents();
    QThread::msleep(1);
  }
}

struct MainFixture {
  QTemporaryDir directory;
  std::unique_ptr<qt::ApplicationFacade> facade;
  std::unique_ptr<QQmlApplicationEngine> engine;
  std::unique_ptr<TranslationManager> translations;
  QQuickWindow* window = nullptr;
  WindowController* controller = nullptr;
  QString owner_lock;
  ~MainFixture() {
    // The owned console-only fixture host exits shortly after its final IPC
    // event. Wait for its log handle, not a native window or desktop action.
    [[maybe_unused]] const QString game_log =
        facade ? facade->minecraft()->game()->logFile() : QString();
    engine.reset();
    translations.reset();
    if (facade) facade->BeginShutdown();
    facade.reset();
    DrainDatabase(owner_lock);
#ifdef Q_OS_WIN
    QElapsedTimer timer;
    timer.start();
    while (!game_log.isEmpty() && QFileInfo::exists(game_log) &&
           timer.elapsed() < 5000) {
      const HANDLE file = CreateFileW(
          reinterpret_cast<LPCWSTR>(game_log.utf16()), GENERIC_READ, 0, nullptr,
          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
        break;
      }
      QCoreApplication::processEvents();
      QThread::msleep(1);
    }
#endif
  }
  bool Load(qt::MinecraftIo io = {}) {
    const auto profile = qt::ResolveProfilePaths(directory.path(), false);
    if (profile.error) return false;
    owner_lock = profile.paths.database + ".lock";
    facade = std::make_unique<qt::ApplicationFacade>(profile.paths);
    facade->minecraft()->SetFixtureIo(std::move(io));
    engine = std::make_unique<QQmlApplicationEngine>();
    translations =
        std::make_unique<TranslationManager>(engine.get(), facade->settings());
    engine->setInitialProperties({{"app", QVariant::fromValue(facade.get())}});
    engine->loadFromModule("Narcissus", "Main");
    if (engine->rootObjects().isEmpty()) return false;
    window = qobject_cast<QQuickWindow*>(engine->rootObjects().front());
    if (!window) return false;
    controller = window->findChild<WindowController*>("windowController");
    return controller && QTest::qWaitForWindowExposed(window);
  }
  QQuickItem* Item(const char* name) const {
    return window->findChild<QQuickItem*>(QString::fromLatin1(name));
  }
  std::unique_ptr<QObject> Popup(bool modal, const QRectF& rect) const {
    QQmlComponent component(engine.get());
    component.setData(R"qml(
import QtQuick
import QtQuick.Controls
Popup {
    id: popup
    required property Item popupParent
    parent: popupParent
    popupType: Popup.Item
    closePolicy: Popup.NoAutoClose
    dim: false
    padding: 0
    property int clicks: 0
    contentItem: Button {
        text: "Popup action"
        onClicked: popup.clicks++
    }
}
)qml",
                      QUrl("qrc:/window-tests/Popup.qml"));
    auto popup = std::unique_ptr<QObject>(component.createWithInitialProperties(
        {{"popupParent", QVariant::fromValue(controller->overlay())},
         {"modal", modal},
         {"x", rect.x()},
         {"y", rect.y()},
         {"width", rect.width()},
         {"height", rect.height()}}));
    if (!popup) {
      QTest::qFail(qPrintable(component.errorString()), __FILE__, __LINE__);
      return nullptr;
    }
    popup->setParent(window);
    return popup;
  }
  QPoint Center(const char* name) const {
    auto* item = Item(name);
    return item->mapToScene({item->width() / 2, item->height() / 2}).toPoint();
  }
};

#ifdef Q_OS_WIN
// Observes only this test-owned window's menu loop. No hooks, input synthesis,
// system settings, or actions against any other application.
class MenuObserver final : public QAbstractNativeEventFilter {
 public:
  explicit MenuObserver(QWindow* window) : window_(window) {
    QCoreApplication::instance()->installNativeEventFilter(this);
  }
  ~MenuObserver() override {
    QCoreApplication::instance()->removeNativeEventFilter(this);
  }
  bool nativeEventFilter(const QByteArray& type, void* message,
                         qintptr*) override {
    if ((type != "windows_generic_MSG" && type != "windows_dispatcher_MSG") ||
        !message || !window_ || !window_->handle())
      return false;
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->hwnd != reinterpret_cast<HWND>(window_->winId())) return false;
    if (msg->message == WM_ENTERMENULOOP) ++entered;
    if (msg->message == WM_EXITMENULOOP) ++exited;
    return false;
  }
  int entered = 0;
  int exited = 0;

 private:
  QPointer<QWindow> window_;
};

HWND Handle(QWindow* window) { return reinterpret_cast<HWND>(window->winId()); }
POINT ScreenPoint(QWindow* window, const QPointF& logical) {
  POINT point{
      static_cast<LONG>(std::lround(logical.x() * window->devicePixelRatio())),
      static_cast<LONG>(std::lround(logical.y() * window->devicePixelRatio()))};
  ClientToScreen(Handle(window), &point);
  return point;
}
LPARAM Packed(const POINT& point) { return MAKELPARAM(point.x, point.y); }
int Hit(QWindow* window, const QPointF& logical) {
  return SendMessageW(Handle(window), WM_NCHITTEST, 0,
                      Packed(ScreenPoint(window, logical)));
}
bool Message(WindowController* controller, QWindow* window, UINT type,
             WPARAM wparam, LPARAM lparam, qintptr* result) {
  MSG message{};
  message.hwnd = Handle(window);
  message.message = type;
  message.wParam = wparam;
  message.lParam = lparam;
  return controller->nativeEventFilter("windows_generic_MSG", &message, result);
}
#endif
}  // namespace

class WindowControllerTests : public QObject {
  Q_OBJECT
 private slots:
  void initTestCase();
  void init();
  void cleanup();
  void ActualMainHasCompactChrome();
  void SmallScreenSizes_data();
  void SmallScreenSizes();
  void FunctionalControlsUseActualMcpAssets();
  void NoLogoAndEmbeddedNotoSerifWordmarks();
  void SoleCaptionAcrossPages_data();
  void SoleCaptionAcrossPages();
  void ResponsiveNavigation_data();
  void ResponsiveNavigation();
  void ButtonActionsAndKeyboardFocus();
  void TitleDoubleClickAndCloseShortcut();
  void ThemeLanguageAndScreenshots();
  void LogicalResizeEdges_data();
  void LogicalResizeEdges();
  void MaximizedAndFixedWindowsDoNotResize();
  void DetachedAndDestroyedObjectsAreSafe();
  void AccessiblePressHonorsEnabledAndVisible();
  void MinecraftCatalogueInstallLaunchInteractions();
#ifdef Q_OS_WIN
  void NativeStylesWithoutCustomIcon();
  void NativeAltF4AndSystemMenu();
  void NativeQueuedAltF4();
  void NativeFixedSizeCommandsAreDisabled();
  void NativeHitTestsUseCurrentDpr_data();
  void NativeHitTestsUseCurrentDpr();
  void NativeControlExclusions();
  void PopupCaptionAndResizeOcclusion();
  void ModalResetDialogBlocksNativeChrome();
  void PopupOpeningAndMovingCancelsNativePress();
  void PopupModalToggleAndLifetimes();
  void NativeCaptionRightClickMenu();
  void NativeRightClickBlockedAndHandleScoped();
  void QmlCaptionRightClickFallback();
  void NativeMessagesAreHandleScoped();
  void NativeMaximizeClickIsExactlyOnce();
  void NativeMaximizeCancelledRelease();
  void NativeWorkAreaAndMinMax();
  void NativeCaptionDoubleClick();
  void NativeAppearanceTracksTheme();
  void NativeHandleRecreation();
  void NativeFilterDestructionAndReattachment();
#endif
 private:
  std::unique_ptr<MainFixture> main_;
};

void WindowControllerTests::initTestCase() { QTest::failOnWarning(); }
void WindowControllerTests::init() {
  QTest::failOnWarning();
#ifdef Q_OS_WIN
  const QByteArray function(QTest::currentTestFunction());
  const bool native_case =
      function.startsWith("Native") ||
      function == "PopupCaptionAndResizeOcclusion" ||
      function == "ModalResetDialogBlocksNativeChrome" ||
      function == "PopupOpeningAndMovingCancelsNativePress" ||
      function == "PopupModalToggleAndLifetimes" ||
      function == "QmlCaptionRightClickFallback";
  if (native_case && (QGuiApplication::platformName() != "windows" ||
                      qgetenv("NARCISSUS_ALLOW_DESKTOP_TESTS") != "1"))
    QSKIP(
        "Native/interactive HWND fixture requires explicit desktop permission; "
        "not covered by offscreen synthetic tests.");
#endif
  main_ = std::make_unique<MainFixture>();
  QVERIFY(main_->Load());
  QTRY_VERIFY(main_->facade->ready());
  QTest::qWait(30);
}
void WindowControllerTests::cleanup() {
  main_.reset();
  QVERIFY(QSqlDatabase::connectionNames().isEmpty());
}

void WindowControllerTests::MinecraftCatalogueInstallLaunchInteractions() {
  const QString java = QStandardPaths::findExecutable("java.exe");
  QVERIFY(!java.isEmpty());
  QTRY_VERIFY(!main_->facade->minecraft()->busy());
  qt::JavaProbeResult probe;
  bool probed = false;
  auto connection =
      connect(main_->facade->coordinator(), &qt::TaskCoordinator::taskFinished,
              this, [&](const domain::TaskSummary& task) {
                if (task.history_persisted) probed = true;
              });
  main_->facade->coordinator()->Submit(
      "GUI fixture Java probe", [java, &probe](qt::TaskContext& context) {
        probe = qt::JavaRuntimeManager::Probe(java, context);
        return probe.error;
      });
  QTRY_VERIFY(probed);
  disconnect(connection);
  QVERIFY(!probe.error);
  qt::minecraft_test::Fixture fixture(probe.runtime.major);
  main_.reset();
  main_ = std::make_unique<MainFixture>();
  QVERIFY(main_->Load(fixture.http.io()));
  QTRY_VERIFY(main_->facade->ready());
  QTRY_VERIFY(!main_->facade->minecraft()->busy());
  if (QGuiApplication::platformName() == "offscreen") {
    // This interaction fixture needs a scroll-free logical viewport; small
    // screen clipping/scroll layout is covered separately above.
    main_->window->resize(1120, 760);
    QTest::qWait(30);
  }
  const auto inside = [this](const char* name) {
    auto* item = main_->Item(name);
    return item &&
           QRect(QPoint(), main_->window->size()).contains(main_->Center(name));
  };
  auto* settings = main_->facade->settings();
  settings->setSoundEnabled(false);
  QVERIFY(settings->completeFirstRun());
  QTRY_VERIFY(inside("libraryNavigation"));
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("libraryNavigation"));
  QTest::qWait(50);
  QTRY_VERIFY(inside("createMinecraftVersion"));
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("createMinecraftVersion"));
  QTRY_VERIFY(main_->controller->modalBlocked());
  auto* search = main_->Item("catalogueSearch");
  QVERIFY(search);
  QTRY_VERIFY(search->hasActiveFocus());
  QTRY_VERIFY(inside("refreshCatalogue"));
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("refreshCatalogue"));
  QTRY_COMPARE(main_->facade->minecraft()->catalogue()->count(), 1);
  auto* list = main_->Item("versionCatalogueList");
  QVERIFY(list);
  QTest::qWait(100);
  const auto point = list->mapToScene({list->width() / 2, 22}).toPoint();
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier, point);
  auto* selection = main_->window->findChild<QObject*>("createVersionDialog");
  QVERIFY(selection);
  QCOMPARE(selection->property("selectedVersion").toString(),
           QString("fixture"));
  auto* name = main_->Item("newInstanceName");
  QVERIFY(name);
  name->setProperty("text", "GUI fixture");
  auto* player = main_->Item("offlinePlayerName");
  QVERIFY(player);
  player->setProperty("text", "TestPlayer");
  main_->facade->java()->scan(QUrl::fromLocalFile(java));
  QTRY_VERIFY(!main_->facade->java()->busy());
  main_->facade->java()->select(java);
  QTRY_VERIFY(!main_->facade->java()->busy());
  QVERIFY(main_->Item("installMinecraftVersion")->isEnabled());
  QTRY_VERIFY(inside("installMinecraftVersion"));
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("installMinecraftVersion"));
  QTRY_VERIFY(main_->facade->minecraft()->busy());
  QTRY_VERIFY_WITH_TIMEOUT(!main_->facade->minecraft()->busy(), 15000);
  QVERIFY2(main_->facade->minecraft()->error().isEmpty(),
           qPrintable(main_->facade->minecraft()->error()));
  QCOMPARE(main_->facade->instances()->count(), 1);
  QVERIFY(main_->facade->minecraft()->canLaunch());
  auto* dialog = main_->window->findChild<QObject*>("createVersionDialog");
  QVERIFY(dialog);
  QMetaObject::invokeMethod(dialog, "close");
  QTRY_VERIFY(!main_->controller->modalBlocked());
  QTRY_VERIFY(inside("homeNavigation"));
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("homeNavigation"));
  QTest::qWait(50);
  const auto visibility = main_->window->visibility();
  QTRY_VERIFY(inside("launchMinecraft"));
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("launchMinecraft"));
  QTRY_VERIFY_WITH_TIMEOUT(main_->facade->minecraft()->game()->processId() > 0,
                           10000);
  QTRY_VERIFY(main_->window->property("effectsPaused").toBool());
  QTRY_COMPARE_WITH_TIMEOUT(main_->facade->minecraft()->game()->state(),
                            QString("exited"), 10000);
  QTRY_COMPARE(main_->window->visibility(), visibility);
  QVERIFY(!main_->window->property("effectsPaused").toBool());
  QTRY_VERIFY(inside("openGameLog"));
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("openGameLog"));
  QTRY_VERIFY(main_->controller->modalBlocked());
  auto* text = main_->Item("gameLogText");
  QVERIFY(text);
  QVERIFY(
      text->property("text").toString().contains("OWNED_CLIENT_INITIALIZED"));
  QVERIFY(
      !text->property("text").toString().contains("fixture-sensitive-value"));
  const auto image = main_->window->grabWindow();
  QVERIFY(!image.isNull());
  QVERIFY(image.save(
      QString(NARCISSUS_WINDOW_REPORT_ROOT) + "/minecraft-gui-dpi" +
      QString::number(qRound(main_->window->devicePixelRatio())) + ".png"));
}
void WindowControllerTests::ActualMainHasCompactChrome() {
  auto* window = main_->window;
  auto* bar = main_->Item("titleBar");
  QVERIFY(bar);
  QCOMPARE(bar->height(), 44);
  QCOMPARE(bar->mapToScene({0, 0}).y(), 0);
  QCOMPARE(main_->controller->window(), window);
  QVERIFY(window->flags().testFlag(Qt::FramelessWindowHint));
  QVERIFY(window->flags().testFlag(Qt::WindowSystemMenuHint));
  QVERIFY(window->flags().testFlag(Qt::WindowMinimizeButtonHint));
  QVERIFY(window->flags().testFlag(Qt::WindowMaximizeButtonHint));
  const QSize area = window->screen()->availableGeometry().size();
  const qreal requested_scale =
      qEnvironmentVariable("QT_SCALE_FACTOR").toDouble();
  if (requested_scale > 0)
    QVERIFY(window->devicePixelRatio() >= requested_scale);
  QVERIFY(window->width() <= area.width());
  QVERIFY(window->height() <= area.height());
  QVERIFY(window->minimumWidth() <= area.width());
  QVERIFY(window->minimumHeight() <= area.height());
  for (const char* name : {"minimizeWindow", "maximizeWindow", "closeWindow"}) {
    auto* button = main_->Item(name);
    QVERIFY(button);
    QCOMPARE(button->height(), 32);
    QCOMPARE(button->property("focusPolicy").toInt(), int(Qt::StrongFocus));
    QVERIFY(!button->property("accessibleName").toString().isEmpty());
    const QPointF right =
        button->mapToScene({button->width(), button->height()});
    QVERIFY(right.x() <= window->width());
    QVERIFY(right.y() <= 44);
  }
}
void WindowControllerTests::SmallScreenSizes_data() {
  QTest::addColumn<QSize>("area");
  QTest::newRow("1080p-200-percent") << QSize(960, 520);
  QTest::newRow("small-portrait") << QSize(600, 800);
  QTest::newRow("tiny-remote-desktop") << QSize(400, 300);
  QTest::newRow("normal") << QSize(1920, 1040);
}
void WindowControllerTests::SmallScreenSizes() {
  QFETCH(QSize, area);
  const auto initial = WindowController::InitialSizeForArea(area);
  const auto minimum = WindowController::MinimumSizeForArea(area);
  QVERIFY(initial.width() <= area.width());
  QVERIFY(initial.height() <= area.height());
  QVERIFY(minimum.width() <= area.width());
  QVERIFY(minimum.height() <= area.height());
  const bool headless = QGuiApplication::platformName() == "offscreen";
  if (headless) {
    // Offscreen has no window manager to propagate size hints to. Set the
    // fixture's constraints before recreating its synthetic surface instead.
    main_->window->hide();
    main_->window->destroy();
  }
  main_->window->setMinimumSize(minimum);
  main_->window->resize(initial.expandedTo(minimum));
  if (headless) main_->window->show();
  QTest::qWait(30);
  auto* scroll = main_->Item("contentScroll");
  QVERIFY(scroll);
  QVERIFY(scroll->property("contentHeight").toReal() >= scroll->height());
  QVERIFY(main_->Item("closeWindow")->mapToScene({44, 0}).x() <=
          main_->window->width());
  // On the 200% and smaller fixtures the setup remains scrollable, not clipped.
  if (area.height() <= 520)
    QVERIFY(scroll->property("contentHeight").toReal() > scroll->height());
}
void WindowControllerTests::FunctionalControlsUseActualMcpAssets() {
  const QStringList icons = {
      "arrow-left",     "check",       "close",  "download",        "folder",
      "home",           "library",     "moon",   "pause",           "play",
      "plus",           "refresh",     "search", "settings",        "sun",
      "trash",          "user",        "volume", "window-minimize", "maximize",
      "window-restore", "window-close"};
  for (const auto& icon : icons) {
    const auto bundled = Read(":/icons/" + icon + ".svg");
    QVERIFY(!bundled.isEmpty());
#ifdef NARCISSUS_MCP_ASSET_ROOT
    const auto original =
        Read(QStringLiteral(NARCISSUS_MCP_ASSET_ROOT) + "/" + icon + ".svg");
    // CI doesn't have the local acquisition cache; embedded assets remain
    // tested.
    if (!original.isEmpty()) QCOMPARE(bundled, original);
#endif
  }
  QVERIFY(QGuiApplication::windowIcon().isNull());
  QVERIFY(main_->window->icon().isNull());
}
void WindowControllerTests::NoLogoAndEmbeddedNotoSerifWordmarks() {
  QVERIFY(!QFile::exists(":/icons/flower.svg"));
  QVERIFY(!QFile::exists(":/icons/flower-app.svg"));
  QVERIFY(QGuiApplication::windowIcon().isNull());
  QVERIFY(main_->window->icon().isNull());
  QVERIFY(!main_->window->findChild<QObject*>("brandImage"));
  QVERIFY(!Read(":/qt/qml/Narcissus/qml/TitleBar.qml").contains("Image {"));
  for (QObject* object : main_->window->findChildren<QObject*>())
    QVERIFY(!object->property("source").toString().contains("flower"));

  const QByteArray data = Read(":/fonts/NotoSerif.ttf");
  QVERIFY(!data.isEmpty());
  QCOMPARE(
      QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex(),
      QByteArray(
          "4d8e6761424656867019081a1a01336f3cb086982682698714054fc33f782713"));
  const QByteArray license = Read(":/fonts/OFL.txt");
  QVERIFY(license.contains("SIL OPEN FONT LICENSE Version 1.1"));
  QCOMPARE(license,
           Read(QStringLiteral(NARCISSUS_FONT_ASSET_ROOT) + "/OFL.txt"));
  QCOMPARE(data,
           Read(QStringLiteral(NARCISSUS_FONT_ASSET_ROOT) + "/NotoSerif.ttf"));
  const int id = BrandTypography::LoadFont();
  QVERIFY(id >= 0);
  // Variable fonts can publish additional named-instance families on Windows.
  QVERIFY(QFontDatabase::applicationFontFamilies(id).contains("Noto Serif"));
  QCOMPARE(BrandTypography::LoadFont(),
           id);  // No per-engine registration leak.

  int wordmarks = 0;
  for (QQuickItem* item : main_->window->findChildren<QQuickItem*>()) {
    if (!item->isVisible() || item->property("text").toString() != "narcissus")
      continue;
    ++wordmarks;
    const QFont font = item->property("font").value<QFont>();
    const QFontInfo info(font);
    QCOMPARE(info.family(), QString("Noto Serif"));
    QCOMPARE(info.weight(), QFont::Normal);
    QCOMPARE(info.style(), QFont::StyleNormal);
    QCOMPARE(font.stretch(), int(QFont::Unstretched));
    QCOMPARE(font.variableAxisValue("wght"), 400.0f);
    QCOMPARE(font.variableAxisValue("wdth"), 100.0f);
    const QRawFont resolved = QRawFont::fromFont(font);
    const QRawFont embedded(data, font.pixelSize());
    QVERIFY(resolved.isValid());
    QVERIFY(embedded.isValid());
    // Verify the face actually resolved to our embedded file, not just a
    // requested family string or a platform fallback with a different face.
    for (const char* table : {"head", "name", "cmap", "OS/2"}) {
      QVERIFY(!embedded.fontTable(table).isEmpty());
      QCOMPARE(resolved.fontTable(table), embedded.fontTable(table));
    }
    for (quint32 glyph : resolved.glyphIndexesForString("narcissus"))
      QVERIFY(glyph != 0);
  }
  QCOMPARE(wordmarks, 1);
  auto* caption = main_->Item("captionWordmark");
  QVERIFY(caption && caption->isVisible());
  QVERIFY(!main_->Item("firstRunWordmark"));
  QCOMPARE(caption->property("font").value<QFont>().pixelSize(), 20);
  QCOMPARE(main_->window->property("font").value<QFont>().families(),
           QGuiApplication::font().families());
}

void WindowControllerTests::SoleCaptionAcrossPages_data() {
  QTest::addColumn<int>("page");
  QTest::newRow("first-run") << -1;
  QTest::newRow("home") << 0;
  QTest::newRow("library") << 1;
  QTest::newRow("tasks") << 2;
  QTest::newRow("settings") << 3;
}

void WindowControllerTests::SoleCaptionAcrossPages() {
  QFETCH(int, page);
  auto* settings = main_->facade->settings();
  QVERIFY(settings->firstRun());
  if (page >= 0) {
    settings->setSoundEnabled(false);
    settings->completeFirstRun();
    QTRY_VERIFY(!settings->firstRun());
    const char* names[] = {"homeNavigation", "libraryNavigation",
                           "tasksNavigation", "settingsNavigation"};
    QQuickItem* navigation = main_->Item(names[page]);
    QVERIFY(navigation);
    QTRY_VERIFY(navigation->isVisible() && navigation->width() > 0);
    QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                      main_->Center(names[page]));
    QTRY_COMPARE(main_->window->property("currentPage").toInt(), page);
    QTRY_VERIFY(navigation->property("checked").toBool());
  }
  int visible_wordmarks = 0;
  QQuickItem* caption = main_->Item("captionWordmark");
  QVERIFY(caption && caption->isVisible());
  // Only rendered QQuickItem text counts: window title metadata and strings
  // embedded in paths/settings do not constitute visible brand headings.
  for (QQuickItem* item : main_->window->findChildren<QQuickItem*>()) {
    if (!item->isVisible() || item->property("text").toString() != "narcissus")
      continue;
    ++visible_wordmarks;
    QCOMPARE(item, caption);
  }
  QCOMPARE(visible_wordmarks, 1);
  QCOMPARE(caption->property("font").value<QFont>().pixelSize(), 20);
  QCOMPARE(QFontInfo(caption->property("font").value<QFont>()).family(),
           QString("Noto Serif"));
}

void WindowControllerTests::ResponsiveNavigation_data() {
  QTest::addColumn<QSize>("size");
  QTest::addColumn<QString>("language");
  const QSize sizes[] = {{240, 320}, {280, 320}, {320, 300}, {360, 320},
                         {384, 384}, {400, 300}, {480, 360}, {600, 400},
                         {720, 480}, {1120, 760}};
  for (const auto& size : sizes)
    for (const auto& language : {QString("en"), QString("zh_CN")})
      QTest::newRow(qPrintable(QString("%1x%2-%3")
                                   .arg(size.width())
                                   .arg(size.height())
                                   .arg(language)))
          << size << language;
}
void WindowControllerTests::ResponsiveNavigation() {
  QFETCH(QSize, size);
  QFETCH(QString, language);
  // These are independent exact-size layout fixtures. Do not resize/enlarge
  // the original SoleCaptionAcrossPages fixture to hide its CI failure.
  const bool headless = QGuiApplication::platformName() == "offscreen";
  if (headless) {
    main_->window->hide();
    main_->window->destroy();
  }
  main_->window->setMinimumSize({1, 1});
  main_->window->resize(size);
  if (headless) main_->window->show();
  QVERIFY(QTest::qWaitForWindowExposed(main_->window));
  QCOMPARE(main_->window->size(), size);
  auto* settings = main_->facade->settings();
  settings->setSoundEnabled(false);
  QVERIFY(settings->completeFirstRun());
  QTRY_VERIFY(!settings->firstRun());
  const char* names[] = {"homeNavigation", "libraryNavigation",
                         "tasksNavigation", "settingsNavigation"};
  auto* scroll = main_->Item("contentScroll");
  QVERIFY(scroll);
  const auto inside = [&](const char* name) {
    auto* item = main_->Item(name);
    if (!item || !item->isVisible() || !item->isEnabled() ||
        item->width() <= 0 || item->height() <= 0)
      return false;
    const auto rect = item->mapRectToScene(item->boundingRect());
    const auto viewport = scroll->mapRectToScene(scroll->boundingRect());
    return viewport.adjusted(-0.5, -0.5, 0.5, 0.5).contains(rect) &&
           QRect(QPoint(), main_->window->size()).contains(main_->Center(name));
  };
  auto* navigation = main_->Item("pageNavigation");
  QVERIFY(navigation);
  QStringList expected;
  int frames = 0, immediate_incoherent = 0, immediate_overlap = 0;
  int settled_checks = 0;
  const auto frame_connection =
      connect(main_->window, &QQuickWindow::frameSwapped, main_->window,
              [&] { ++frames; });
  const auto disconnect_frames =
      qScopeGuard([&] { disconnect(frame_connection); });
  const auto rectangles = [&] {
    std::array<QRectF, 4> out;
    for (int i = 0; i < 4; ++i) {
      auto* item = main_->Item(names[i]);
      if (item) out[i] = item->mapRectToScene(item->boundingRect());
    }
    return out;
  };
  const auto overlaps = [&](const std::array<QRectF, 4>& rects) {
    for (int first = 0; first < 4; ++first)
      for (int second = first + 1; second < 4; ++second)
        if (rects[first].intersects(rects[second])) return true;
    return false;
  };
  const auto coherent = [&] {
    if (expected.size() != 4) return false;
    const int page = main_->window->property("currentPage").toInt();
    for (int i = 0; i < 4; ++i) {
      auto* item = main_->Item(names[i]);
      if (!inside(names[i]) ||
          item->property("text").toString() != expected[i] ||
          item->property("checked").toBool() != (page == i) ||
          item->width() + 0.5 < item->implicitWidth())
        return false;
    }
    const auto rects = rectangles();
    if (overlaps(rects)) return false;
    // Whole-grid mode and geometry, not four individually inside buttons
    // sampled across different pending layout/polish generations.
    const auto viewport = navigation->property("viewportWidth").toReal();
    const int columns =
        viewport >= navigation->property("singleRowMinimumWidth").toReal() ? 5
        : viewport >= navigation->property("twoColumnMinimumWidth").toReal()
            ? 2
            : 1;
    if (navigation->property("columns").toInt() != columns) return false;
    for (int i = 1; i < 4; ++i) {
      const int row = columns == 5 ? 0 : i / columns;
      const int column = columns == 5 ? i : i % columns;
      if (row == 0 && std::abs(rects[i].top() - rects[0].top()) >= 0.5)
        return false;
      if (columns == 1 && std::abs(rects[i].left() - rects[0].left()) >= 0.5)
        return false;
      if (columns == 2 &&
          std::abs(rects[i].left() - rects[column].left()) >= 0.5)
        return false;
      if (row > 0 && rects[i].top() < rects[i - columns].bottom() + 7.5)
        return false;
      if (column > 0 && rects[i].left() < rects[i - 1].right() + 7.5)
        return false;
    }
    return true;
  };
  const auto settle_navigation = [&](const char* phase) {
    if (!coherent()) ++immediate_incoherent;
    if (overlaps(rectangles())) {
      ++immediate_overlap;
      const auto rects = rectangles();
      qInfo() << "navigation-preframe-overlap" << phase << size
              << settings->language() << main_->window->property("currentPage")
              << navigation->property("columns") << rects[0] << rects[1]
              << rects[2] << rects[3];
    }
    // Two actual rendered frames with the SAME coherent group geometry. No
    // blind sleep, manual ensurePolished, enlarged fixtures or skipped clicks.
    // Persistent bad layout fails within the existing 1000ms predicate bound.
    int last_frame = frames;
    bool have_previous = false;
    std::array<QRectF, 4> previous;
    main_->window->update();
    const bool settled = QTest::qWaitFor(
        [&] {
          if (frames == last_frame) return false;
          last_frame = frames;
          const auto rects = rectangles();
          if (coherent()) {
            if (have_previous && rects == previous) return true;
            previous = rects;
            have_previous = true;
          } else
            have_previous = false;
          main_->window->update();
          return false;
        },
        1000);
    if (settled)
      ++settled_checks;
    else {
      const auto rects = rectangles();
      qInfo() << "Navigation did not settle" << size << language
              << navigation->property("columns") << frames << rects[0]
              << rects[1] << rects[2] << rects[3];
    }
    return settled;
  };
  // Explicitly exercise both translation catalogs in this same-sized window,
  // in both switching directions across the data rows, independent of locale.
  for (const auto& current_language :
       {language, language == "en" ? QString("zh_CN") : QString("en")}) {
    settings->setLanguage(current_language);
    expected = current_language == "en"
                   ? QStringList{"Home", "Library", "Tasks", "Settings"}
                   : QStringList{
                         QString::fromUtf8("首页"), QString::fromUtf8("实例库"),
                         QString::fromUtf8("任务"), QString::fromUtf8("设置")};
    for (int page = 0; page < 4; ++page) {
      QVERIFY(main_->Item(names[page]));
      QTRY_COMPARE(main_->Item(names[page])->property("text").toString(),
                   expected[page]);
      QTRY_VERIFY_WITH_TIMEOUT(inside(names[page]), 1000);
    }
    QVERIFY(settle_navigation("after-language"));
    // Settings first, then a full cycle: every click must change the page, not
    // accidentally pass by checking the initial Home page's unchanged index.
    for (int page : {3, 0, 1, 2, 3, 0}) {
      QVERIFY(main_->window->property("currentPage").toInt() != page);
      QVERIFY(settle_navigation("before-click"));
      QVERIFY(coherent());
      QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                        main_->Center(names[page]));
      QTRY_COMPARE(main_->window->property("currentPage").toInt(), page);
      QTRY_VERIFY(main_->Item(names[page])->property("checked").toBool());
      QVERIFY(settle_navigation("after-click"));
      QVERIFY(coherent());
      for (const char* name : names)
        QTRY_VERIFY_WITH_TIMEOUT(inside(name), 1000);
    }
    QVERIFY(settle_navigation("final-assert"));
    for (int first = 0; first < 4; ++first)
      for (int second = first + 1; second < 4; ++second) {
        const auto one =
            main_->Item(names[first])
                ->mapRectToScene(main_->Item(names[first])->boundingRect());
        const auto two =
            main_->Item(names[second])
                ->mapRectToScene(main_->Item(names[second])->boundingRect());
        QVERIFY(!one.intersects(two));
      }
    if (size.width() == 1120) {
      // Normal width retains the original single row and right-aligned
      // Settings, with an expanding gap after Tasks, not equal-width cards.
      auto* home = main_->Item(names[0]);
      auto* tasks = main_->Item(names[2]);
      auto* last = main_->Item(names[3]);
      for (const char* name : names) {
        auto* item = main_->Item(name);
        QVERIFY(std::abs(item->mapToScene({0, 0}).y() -
                         home->mapToScene({0, 0}).y()) < 0.5);
        QVERIFY(std::abs(item->width() - item->implicitWidth()) < 1.0);
      }
      QVERIFY(last->mapToScene({0, 0}).x() -
                  tasks->mapToScene({tasks->width(), 0}).x() >
              100);
      const auto margin = scroll->property("pageMargin").toReal();
      QVERIFY(std::abs(last->mapToScene({last->width(), 0}).x() -
                       (scroll->property("availableWidth").toReal() - margin)) <
              1.0);
    }
    if (size.width() == 240 || size.width() == 600 || size.width() == 1120) {
      const QString path =
          QString("%1/navigation-%2x%3-%4-dpi%5.png")
              .arg(QString::fromUtf8(NARCISSUS_WINDOW_REPORT_ROOT))
              .arg(size.width())
              .arg(size.height())
              .arg(current_language)
              .arg(main_->window->devicePixelRatio());
      QVERIFY(main_->window->grabWindow().save(path));
    }
  }
  qInfo(
      "navigation-frame-settle: %dx%d %s immediateIncoherent=%d "
      "immediateOverlap=%d settledChecks=%d renderedFrames=%d",
      size.width(), size.height(), qPrintable(language), immediate_incoherent,
      immediate_overlap, settled_checks, frames);
}
void WindowControllerTests::ButtonActionsAndKeyboardFocus() {
  QSignalSpy states(main_->window, &QWindow::windowStateChanged);
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("maximizeWindow"));
  QTRY_VERIFY(main_->controller->maximized());
  QCOMPARE(states.size(), 1);
  auto* max_button = main_->Item("maximizeWindow");
  max_button->forceActiveFocus(Qt::TabFocusReason);
  QTRY_VERIFY(max_button->hasActiveFocus());
  QTest::keyClick(main_->window, Qt::Key_Space);
  QTRY_VERIFY(!main_->controller->maximized());
  QCOMPARE(states.size(), 2);
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier,
                    main_->Center("minimizeWindow"));
  QTRY_COMPARE(main_->window->windowState(), Qt::WindowMinimized);
  main_->window->showNormal();
  QTRY_VERIFY(main_->window->isVisible());
  main_->Item("minimizeWindow")->forceActiveFocus(Qt::TabFocusReason);
  QTest::keyClick(main_->window, Qt::Key_Tab);
  QTRY_VERIFY(main_->Item("maximizeWindow")->hasActiveFocus());
  QTest::keyClick(main_->window, Qt::Key_Tab);
  QTRY_VERIFY(main_->Item("closeWindow")->hasActiveFocus());
  QTest::keyClick(main_->window, Qt::Key_Space);
  QTRY_VERIFY(!main_->window->isVisible());
}
void WindowControllerTests::TitleDoubleClickAndCloseShortcut() {
  // Direct QWindow input exercises the non-Windows system-move fallback path.
  QTest::mouseDClick(main_->window, Qt::LeftButton, Qt::NoModifier, {220, 22});
  QTRY_VERIFY(main_->controller->maximized());
  main_->controller->toggleMaximize();
  QTRY_VERIFY(!main_->controller->maximized());
#ifdef Q_OS_WIN
  if (QGuiApplication::platformName() == "windows") {
    // Send only to this application's HWND; no desktop keyboard automation.
    PostMessageW(Handle(main_->window), WM_SYSCOMMAND, SC_CLOSE, 0);
  } else
#endif
  {
    // Headless close action, not evidence of native Alt+F4 handling.
    main_->controller->close();
  }
  QTRY_VERIFY(!main_->window->isVisible());
}
void WindowControllerTests::AccessiblePressHonorsEnabledAndVisible() {
  QQuickItem* button = main_->Item("maximizeWindow");
  QAccessibleInterface* accessible =
      QAccessible::queryAccessibleInterface(button);
  QVERIFY(accessible);
  QAccessibleActionInterface* actions = accessible->actionInterface();
  QVERIFY(actions);
  QSignalSpy clicks(button, SIGNAL(clicked()));
  QSignalSpy states(main_->window, &QWindow::windowStateChanged);
  actions->doAction(QAccessibleActionInterface::pressAction());
  QTRY_VERIFY(main_->controller->maximized());
  QCOMPARE(clicks.size(), 1);
  QCOMPARE(states.size(), 1);
  button->setEnabled(false);
  actions->doAction(QAccessibleActionInterface::pressAction());
  QTest::qWait(20);
  QCOMPARE(clicks.size(), 1);
  QCOMPARE(states.size(), 1);
  QVERIFY(main_->controller->maximized());
  button->setEnabled(true);
  button->setVisible(false);
  actions->doAction(QAccessibleActionInterface::pressAction());
  QTest::qWait(20);
  QCOMPARE(clicks.size(), 1);
  QCOMPARE(states.size(), 1);
  button->setVisible(true);
  actions->doAction(QAccessibleActionInterface::pressAction());
  QTRY_VERIFY(!main_->controller->maximized());
  QCOMPARE(clicks.size(), 2);
  QCOMPARE(states.size(), 2);
}

void WindowControllerTests::ThemeLanguageAndScreenshots() {
  auto* settings = main_->facade->settings();
  settings->setLanguage("en");
  settings->setTheme("light");
  QTRY_VERIFY(!main_->controller->dark());
  QTRY_COMPARE(
      main_->Item("minimizeWindow")->property("accessibleName").toString(),
      "Minimize");
  QVERIFY(QDir().mkpath(QStringLiteral(NARCISSUS_WINDOW_REPORT_ROOT)));
  QTest::qWait(100);
  QImage image = main_->window->grabWindow();
  QVERIFY(!image.isNull());
  QVERIFY(image.save(QStringLiteral(NARCISSUS_WINDOW_REPORT_ROOT) +
                     "/window-light.png"));
  settings->setLanguage("zh_CN");
  settings->setTheme("dark");
  QTRY_VERIFY(main_->controller->dark());
  QTRY_COMPARE(
      main_->Item("minimizeWindow")->property("accessibleName").toString(),
      QString::fromUtf8("最小化"));
  QTRY_COMPARE(
      main_->Item("closeWindow")->property("accessibleName").toString(),
      QString::fromUtf8("关闭"));
  main_->controller->toggleMaximize();
  QTRY_COMPARE(
      main_->Item("maximizeWindow")->property("accessibleName").toString(),
      QString::fromUtf8("还原"));
  main_->controller->toggleMaximize();
  QTRY_COMPARE(
      main_->Item("maximizeWindow")->property("accessibleName").toString(),
      QString::fromUtf8("最大化"));
  QTest::qWait(100);
  image = main_->window->grabWindow();
  QVERIFY(!image.isNull());
  QVERIFY(image.save(QStringLiteral(NARCISSUS_WINDOW_REPORT_ROOT) +
                     "/window-dark-zh.png"));
}
void WindowControllerTests::LogicalResizeEdges_data() {
  QTest::addColumn<QPointF>("point");
  QTest::addColumn<int>("expected");
  QTest::newRow("top-left") << QPointF(2, 2) << int(Qt::TopEdge | Qt::LeftEdge);
  QTest::newRow("top") << QPointF(400, 2) << int(Qt::TopEdge);
  QTest::newRow("top-right")
      << QPointF(-2, 2) << int(Qt::TopEdge | Qt::RightEdge);
  QTest::newRow("left") << QPointF(2, 250) << int(Qt::LeftEdge);
  QTest::newRow("right") << QPointF(-2, 250) << int(Qt::RightEdge);
  QTest::newRow("bottom-left")
      << QPointF(2, -2) << int(Qt::BottomEdge | Qt::LeftEdge);
  QTest::newRow("bottom") << QPointF(400, -2) << int(Qt::BottomEdge);
  QTest::newRow("bottom-right")
      << QPointF(-2, -2) << int(Qt::BottomEdge | Qt::RightEdge);
  QTest::newRow("client") << QPointF(400, 200) << 0;
}
void WindowControllerTests::LogicalResizeEdges() {
  QFETCH(QPointF, point);
  QFETCH(int, expected);
  // The offscreen virtual screen can be smaller than a physical desktop,
  // especially at 200% DPI; use the window's actual logical midpoint.
  if (point.x() == 400) point.setX(main_->window->width() / 2.0);
  if (point.x() < 0) point.setX(main_->window->width() + point.x());
  if (point.y() < 0) point.setY(main_->window->height() + point.y());
  QCOMPARE(main_->controller->resizeEdges(point.x(), point.y()), expected);
}
void WindowControllerTests::MaximizedAndFixedWindowsDoNotResize() {
  main_->controller->toggleMaximize();
  QTRY_VERIFY(main_->controller->maximized());
  QVERIFY(!main_->controller->resizable());
  QCOMPARE(main_->controller->resizeEdges(2, 2), 0);
  QVERIFY(!main_->controller->startResize(Qt::LeftEdge));
  main_->window->showFullScreen();
  QTRY_COMPARE(main_->window->windowState(), Qt::WindowFullScreen);
  QVERIFY(!main_->controller->canMaximize());
  QVERIFY(!main_->controller->startMove());
  QVERIFY(!main_->controller->startResize(Qt::TopEdge));
  QQuickWindow fixed;
  fixed.setMinimumSize({500, 400});
  fixed.setMaximumSize({500, 400});
  WindowController controller;
  controller.setWindow(&fixed);
  QVERIFY(!controller.canMaximize());
  QCOMPARE(controller.resizeEdges(2, 2), 0);
  QVERIFY(!controller.startResize(Qt::LeftEdge));
  controller.toggleMaximize();
  QCOMPARE(fixed.windowState(), Qt::WindowNoState);
  QVERIFY(!main_->controller->startResize(Qt::LeftEdge | Qt::RightEdge));
}
void WindowControllerTests::DetachedAndDestroyedObjectsAreSafe() {
  WindowController controller;
  QVERIFY(!controller.window());
  QVERIFY(!controller.startMove());
  QVERIFY(!controller.startResize(Qt::TopEdge));
  controller.minimize();
  controller.close();
  controller.toggleMaximize();
  controller.fitInitialGeometry();
  controller.showSystemMenu();
  auto window = std::make_unique<QQuickWindow>();
  auto item = std::make_unique<QQuickItem>(window->contentItem());
  controller.setWindow(window.get());
  controller.setTitleBar(item.get());
  controller.setMaximizeControl(item.get());
  item.reset();
  QVERIFY(!controller.titleBar());
  QVERIFY(!controller.maximizeControl());
  window.reset();
  QVERIFY(!controller.window());
  QVERIFY(!controller.resizable());
  controller.setWindow(nullptr);
  controller.setDark(true);
  controller.close();
}

#ifdef Q_OS_WIN
void WindowControllerTests::NativeStylesWithoutCustomIcon() {
  const HWND hwnd = Handle(main_->window);
  const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
  for (LONG_PTR bit : {LONG_PTR(WS_THICKFRAME), LONG_PTR(WS_SYSMENU),
                       LONG_PTR(WS_MINIMIZEBOX), LONG_PTR(WS_MAXIMIZEBOX)})
    QVERIFY(style & bit);
  QVERIFY(QGuiApplication::windowIcon().isNull());
  QVERIFY(main_->window->icon().isNull());
  QCOMPARE(SendMessageW(hwnd, WM_GETICON, ICON_SMALL, 0), LRESULT(0));
  QCOMPARE(SendMessageW(hwnd, WM_GETICON, ICON_BIG, 0), LRESULT(0));
}
void WindowControllerTests::NativeAltF4AndSystemMenu() {
  HWND hwnd = Handle(main_->window);
  HMENU menu = GetSystemMenu(hwnd, FALSE);
  QVERIFY(menu);
  for (UINT command :
       {SC_RESTORE, SC_MOVE, SC_SIZE, SC_MINIMIZE, SC_MAXIMIZE, SC_CLOSE})
    QVERIFY(GetMenuState(menu, command, MF_BYCOMMAND) != UINT(-1));
  // Cancel only this HWND's menu from a bounded helper, not a global input
  // hook. This also checks that TrackPopupMenu's nested loop returns cleanly.
  QElapsedTimer timer;
  timer.start();
  {
    std::jthread cancel([hwnd] {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
    });
    main_->controller->showSystemMenu();
  }
  QVERIFY(timer.elapsed() < 2000);
  QVERIFY(main_->window->isVisible());
  QVERIFY(!main_->controller->maximized());
  // Qt's key delivery includes modifiers without changing global key state.
  // A bare PostMessage(WM_SYSKEYDOWN) does not reproduce the OS Alt state.
  main_->window->requestActivate();
  QTRY_VERIFY(main_->window->isActive());
  QTest::keyClick(main_->window, Qt::Key_F4, Qt::AltModifier);
  QTRY_VERIFY(!main_->window->isVisible());
}
void WindowControllerTests::NativeQueuedAltF4() {
  // This is Qt's real queued native-input route with a null result pointer.
  PostMessageW(Handle(main_->window), WM_SYSKEYDOWN, VK_F4,
               LPARAM(1u | (1u << 29)));
  QTRY_VERIFY(!main_->window->isVisible());
}
void WindowControllerTests::NativeFixedSizeCommandsAreDisabled() {
  QQuickWindow fixed;
  fixed.setFlags(Qt::Window | Qt::FramelessWindowHint);
  fixed.setMinimumSize({500, 400});
  fixed.setMaximumSize({500, 400});
  fixed.resize(500, 400);
  fixed.create();
  WindowController controller;
  controller.setWindow(&fixed);
  qintptr result = -1;
  QVERIFY(Message(&controller, &fixed, WM_SYSCOMMAND, SC_MAXIMIZE, 0, &result));
  QCOMPARE(result, 0);
  QVERIFY(Message(&controller, &fixed, WM_SYSCOMMAND, SC_SIZE, 0, &result));
  QVERIFY(
      Message(&controller, &fixed, WM_NCLBUTTONDBLCLK, HTCAPTION, 0, &result));
  QVERIFY(!controller.canMaximize());
  QCOMPARE(fixed.windowState(), Qt::WindowNoState);
}
void WindowControllerTests::NativeHitTestsUseCurrentDpr_data() {
  QTest::addColumn<QPointF>("point");
  QTest::addColumn<int>("expected");
  QTest::newRow("top-left") << QPointF(2, 2) << HTTOPLEFT;
  QTest::newRow("top") << QPointF(200, 2) << HTTOP;
  QTest::newRow("top-right") << QPointF(-2, 2) << HTTOPRIGHT;
  QTest::newRow("left") << QPointF(2, 150) << HTLEFT;
  QTest::newRow("right") << QPointF(-2, 150) << HTRIGHT;
  QTest::newRow("bottom-left") << QPointF(2, -2) << HTBOTTOMLEFT;
  QTest::newRow("bottom") << QPointF(200, -2) << HTBOTTOM;
  QTest::newRow("bottom-right") << QPointF(-2, -2) << HTBOTTOMRIGHT;
  QTest::newRow("caption") << QPointF(200, 22) << HTCAPTION;
  QTest::newRow("client") << QPointF(200, 100) << HTCLIENT;
}
void WindowControllerTests::NativeHitTestsUseCurrentDpr() {
  QFETCH(QPointF, point);
  QFETCH(int, expected);
  if (point.x() < 0) point.setX(main_->window->width() + point.x());
  if (point.y() < 0) point.setY(main_->window->height() + point.y());
  QCOMPARE(Hit(main_->window, point), expected);
}
void WindowControllerTests::NativeControlExclusions() {
  QCOMPARE(Hit(main_->window, main_->Center("minimizeWindow")), HTCLIENT);
  QCOMPARE(Hit(main_->window, main_->Center("maximizeWindow")), HTMAXBUTTON);
  QCOMPARE(Hit(main_->window, main_->Center("closeWindow")), HTCLIENT);
  main_->Item("maximizeWindow")->setEnabled(false);
  QCOMPARE(Hit(main_->window, main_->Center("maximizeWindow")), HTCLIENT);
  main_->controller->toggleMaximize();
  QTRY_VERIFY(main_->controller->maximized());
  QCOMPARE(Hit(main_->window, {2, 2}), HTCAPTION);
  QCOMPARE(Hit(main_->window, {2, 150}), HTCLIENT);
}
void WindowControllerTests::PopupCaptionAndResizeOcclusion() {
  QVERIFY(main_->controller->overlay());
  auto popup = main_->Popup(false, {200, 0, 120, 44});
  QVERIFY(popup);
  QVERIFY(QMetaObject::invokeMethod(popup.get(), "open"));
  QTRY_VERIFY(popup->property("visible").toBool());
  QTRY_COMPARE(Hit(main_->window, {260, 22}), HTCLIENT);
  QVERIFY(!main_->controller->modalBlocked());
  QCOMPARE(Hit(main_->window, {150, 22}), HTCAPTION);
  QTest::mouseClick(main_->window, Qt::LeftButton, Qt::NoModifier, {260, 22});
  QTRY_COMPARE(popup->property("clicks").toInt(), 1);
  QVERIFY(!main_->controller->maximized());
  popup->setProperty("x", 0);
  QTRY_COMPARE(Hit(main_->window, {2, 2}), HTCLIENT);
  QCOMPARE(main_->controller->resizeEdges(2, 2), 0);
  QCOMPARE(Hit(main_->window,
               {main_->window->width() - 2.0, main_->window->height() - 2.0}),
           HTBOTTOMRIGHT);
  QVERIFY(QMetaObject::invokeMethod(popup.get(), "close"));
  QTRY_VERIFY(!popup->property("visible").toBool());
  QTRY_COMPARE(Hit(main_->window, {2, 2}), HTTOPLEFT);
}

void WindowControllerTests::ModalResetDialogBlocksNativeChrome() {
  QObject* dialog = main_->window->findChild<QObject*>("resetDialog");
  QVERIFY(dialog);
  QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
  QTRY_VERIFY(main_->controller->modalBlocked());
  QVERIFY(!main_->controller->canMaximize());
  QVERIFY(!main_->controller->resizable());
  QVERIFY(!main_->Item("maximizeWindow")->isEnabled());
  QCOMPARE(Hit(main_->window, {260, 22}), HTCLIENT);
  QCOMPARE(Hit(main_->window, {2, 2}), HTCLIENT);
  QCOMPARE(Hit(main_->window, main_->Center("minimizeWindow")), HTCLIENT);
  QCOMPARE(Hit(main_->window, main_->Center("maximizeWindow")), HTCLIENT);
  QCOMPARE(main_->controller->resizeEdges(2, 2), 0);
  QVERIFY(!main_->controller->startMove());
  QVERIFY(!main_->controller->startResize(Qt::LeftEdge));
  qintptr result = -1;
  const LPARAM point =
      Packed(ScreenPoint(main_->window, main_->Center("maximizeWindow")));
  QVERIFY(Message(main_->controller, main_->window, WM_NCLBUTTONDOWN,
                  HTMAXBUTTON, point, &result));
  QVERIFY(!main_->controller->maximizePressed());
  QVERIFY(Message(main_->controller, main_->window, WM_NCLBUTTONUP, HTMAXBUTTON,
                  point, &result));
  PostMessageW(Handle(main_->window), WM_NCLBUTTONDBLCLK, HTCAPTION,
               Packed(ScreenPoint(main_->window, {260, 22})));
  QTest::qWait(30);
  QVERIFY(!main_->controller->maximized());
  QVERIFY(Message(main_->controller, main_->window, WM_SYSCOMMAND, SC_MAXIMIZE,
                  0, &result));
  QVERIFY(Message(main_->controller, main_->window, WM_SYSCOMMAND, SC_MOVE, 0,
                  &result));
  QVERIFY(QMetaObject::invokeMethod(dialog, "close"));
  QTRY_VERIFY(!main_->controller->modalBlocked());
  QTRY_VERIFY(main_->Item("maximizeWindow")->isEnabled());
  QCOMPARE(Hit(main_->window, main_->Center("maximizeWindow")), HTMAXBUTTON);
}

void WindowControllerTests::PopupOpeningAndMovingCancelsNativePress() {
  const QPoint center = main_->Center("maximizeWindow");
  const LPARAM point = Packed(ScreenPoint(main_->window, center));
  qintptr result;
  QSignalSpy states(main_->window, &QWindow::windowStateChanged);
  auto popup =
      main_->Popup(false, {center.x() - 30.0, center.y() - 16.0, 60, 32});
  QVERIFY(popup);
  QVERIFY(Message(main_->controller, main_->window, WM_NCLBUTTONDOWN,
                  HTMAXBUTTON, point, &result));
  QVERIFY(main_->controller->maximizePressed());
  QVERIFY(QMetaObject::invokeMethod(popup.get(), "open"));
  QTRY_COMPARE(Hit(main_->window, center), HTCLIENT);
  QTRY_VERIFY(!main_->controller->maximizePressed());
  QCOMPARE(GetCapture(), HWND(nullptr));
  QVERIFY(Message(main_->controller, main_->window, WM_NCLBUTTONUP, HTMAXBUTTON,
                  point, &result));
  QCOMPARE(states.size(), 0);
  QVERIFY(!main_->controller->maximized());
  popup->setProperty("x", 200);
  QTRY_COMPARE(Hit(main_->window, center), HTMAXBUTTON);
  QVERIFY(Message(main_->controller, main_->window, WM_NCLBUTTONDOWN,
                  HTMAXBUTTON, point, &result));
  QVERIFY(main_->controller->maximizePressed());
  popup->setProperty("x", center.x() - 30.0);
  QTRY_VERIFY(!main_->controller->maximizePressed());
  const qreal dpr = main_->window->devicePixelRatio();
  PostMessageW(Handle(main_->window), WM_LBUTTONUP, 0,
               MAKELPARAM(LONG(center.x() * dpr), LONG(center.y() * dpr)));
  QTest::qWait(20);
  QCOMPARE(states.size(), 0);
  QVERIFY(!main_->controller->maximized());
}

void WindowControllerTests::PopupModalToggleAndLifetimes() {
  QQuickItem* overlay = main_->controller->overlay();
  QVERIFY(overlay);
  auto popup = main_->Popup(false, {200, 100, 120, 44});
  QVERIFY(popup);
  QVERIFY(QMetaObject::invokeMethod(popup.get(), "open"));
  QTRY_VERIFY(popup->property("visible").toBool());
  main_->controller->setOverlay(nullptr);
  main_->controller->setOverlay(overlay);  // Finds already-open popup owners.
  const QPoint center = main_->Center("maximizeWindow");
  qintptr result;
  QVERIFY(Message(main_->controller, main_->window, WM_NCLBUTTONDOWN,
                  HTMAXBUTTON, Packed(ScreenPoint(main_->window, center)),
                  &result));
  QVERIFY(main_->controller->maximizePressed());
  popup->setProperty("modal", true);
  QTRY_VERIFY(main_->controller->modalBlocked());
  QTRY_VERIFY(!main_->controller->maximizePressed());
  popup->setProperty("modal", false);
  QTRY_VERIFY(!main_->controller->modalBlocked());
  popup.reset();
  QTRY_COMPARE(Hit(main_->window, {260, 22}), HTCAPTION);
  auto late_popup = main_->Popup(true, {200, 100, 120, 44});
  QVERIFY(late_popup);
  QVERIFY(QMetaObject::invokeMethod(late_popup.get(), "open"));
  QTRY_VERIFY(main_->controller->modalBlocked());
  late_popup.reset();
  QTRY_VERIFY(!main_->controller->modalBlocked());

  // Foreign-window overlay items cannot occlude this controller's HWND.
  QQuickWindow other;
  other.create();
  auto foreign_overlay = std::make_unique<QQuickItem>(other.contentItem());
  auto item = std::make_unique<QQuickItem>(foreign_overlay.get());
  item->setSize(QSizeF(main_->window->size()));
  main_->controller->setOverlay(foreign_overlay.get());
  QCOMPARE(Hit(main_->window, {260, 22}), HTCAPTION);
  item.reset();
  foreign_overlay.reset();
  QVERIFY(!main_->controller->overlay());
  main_->controller->setOverlay(overlay);
  QCOMPARE(Hit(main_->window, {260, 22}), HTCAPTION);
}

void WindowControllerTests::NativeCaptionRightClickMenu() {
  const HWND hwnd = Handle(main_->window);
  const LPARAM caption = Packed(ScreenPoint(main_->window, {260, 22}));
  MenuObserver observer(main_->window);
  qintptr result = -1;
  QVERIFY(Message(main_->controller, main_->window, WM_NCRBUTTONDOWN, HTCAPTION,
                  caption, &result));
  QCOMPARE(result, 0);
  QCOMPARE(observer.entered, 0);  // No menu until release.
  {
    std::jthread cancel([hwnd] {
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
    });
    // The actual queued native down/up path, with no desktop input changes.
    PostMessageW(hwnd, WM_NCRBUTTONDOWN, HTCAPTION, caption);
    PostMessageW(hwnd, WM_NCRBUTTONUP, HTCAPTION, caption);
    QTRY_COMPARE(observer.entered, 1);
  }
  QTRY_COMPARE(observer.exited, 1);
  QVERIFY(!main_->controller->maximized());
}

void WindowControllerTests::NativeRightClickBlockedAndHandleScoped() {
  MenuObserver observer(main_->window);
  qintptr result = -1;
  const LPARAM caption = Packed(ScreenPoint(main_->window, {260, 22}));
  auto popup = main_->Popup(false, {200, 0, 120, 44});
  QVERIFY(popup);
  QVERIFY(Message(main_->controller, main_->window, WM_NCRBUTTONDOWN, HTCAPTION,
                  caption, &result));
  QVERIFY(QMetaObject::invokeMethod(popup.get(), "open"));
  QTRY_COMPARE(Hit(main_->window, {260, 22}), HTCLIENT);
  QVERIFY(Message(main_->controller, main_->window, WM_NCRBUTTONUP, HTCAPTION,
                  caption, &result));
  main_->controller->showSystemMenuAt(260, 22);
  QCOMPARE(observer.entered, 0);
  popup->setProperty("modal", true);
  QTRY_VERIFY(main_->controller->modalBlocked());
  main_->controller->showSystemMenu();
  QVERIFY(Message(main_->controller, main_->window, WM_NCRBUTTONUP, HTCAPTION,
                  Packed(ScreenPoint(main_->window, {150, 22})), &result));
  QCOMPARE(observer.entered, 0);
  QQuickWindow other;
  other.create();
  result = 771;
  QVERIFY(!Message(main_->controller, &other, WM_NCRBUTTONDOWN, HTCAPTION,
                   caption, &result));
  QVERIFY(!Message(main_->controller, &other, WM_NCRBUTTONUP, HTCAPTION,
                   caption, &result));
  QCOMPARE(result, 771);
  QCOMPARE(observer.entered, 0);
}

void WindowControllerTests::QmlCaptionRightClickFallback() {
  const HWND hwnd = Handle(main_->window);
  MenuObserver observer(main_->window);
  QTest::mousePress(main_->window, Qt::RightButton, Qt::NoModifier, {260, 22});
  QCOMPARE(observer.entered, 0);
  {
    std::jthread cancel([hwnd] {
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
    });
    QTest::mouseRelease(main_->window, Qt::RightButton, Qt::NoModifier,
                        {260, 22});
  }
  QTRY_COMPARE(observer.entered, 1);
  QCOMPARE(observer.exited, 1);
  QVERIFY(!main_->controller->maximized());
}

void WindowControllerTests::NativeMessagesAreHandleScoped() {
  QQuickWindow other;
  other.create();
  qintptr result = 771;
  QVERIFY(!Message(main_->controller, &other, WM_NCHITTEST, 0, 0, &result));
  QCOMPARE(result, 771);
  QVERIFY(!Message(main_->controller, &other, WM_NCCALCSIZE, 1, 0, &result));
  QVERIFY(!Message(main_->controller, &other, WM_NCLBUTTONDOWN, HTMAXBUTTON, 0,
                   &result));
  QVERIFY(
      !Message(main_->controller, main_->window, WM_USER + 42, 0, 0, &result));
  QCOMPARE(result, 771);
  MSG message{};
  message.hwnd = Handle(main_->window);
  message.message = WM_NCHITTEST;
  QVERIFY(!main_->controller->nativeEventFilter("other-platform", &message,
                                                &result));
  QVERIFY(!main_->controller->nativeEventFilter("windows_generic_MSG", nullptr,
                                                &result));
  QVERIFY(main_->controller->nativeEventFilter("windows_generic_MSG", &message,
                                               nullptr));
  QVERIFY(
      !Message(main_->controller, main_->window, WM_DPICHANGED, 0, 0, &result));
  QCOMPARE(result, 771);
  QVERIFY(!main_->controller->maximized());
}
void WindowControllerTests::NativeMaximizeClickIsExactlyOnce() {
  auto* window = main_->window;
  const HWND hwnd = Handle(window);
  QPoint center = main_->Center("maximizeWindow");
  qintptr ignored;
  Message(main_->controller, window, WM_NCMOUSEMOVE, HTMAXBUTTON,
          Packed(ScreenPoint(window, center)), &ignored);
  QVERIFY(main_->controller->maximizeHovered());
  PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON,
               Packed(ScreenPoint(window, center)));
  QTRY_VERIFY(main_->controller->maximizePressed());
  QSignalSpy states(window, &QWindow::windowStateChanged);
  QSignalSpy qml_clicks(main_->Item("maximizeWindow"), SIGNAL(clicked()));
  const qreal dpr = window->devicePixelRatio();
  POINT client{LONG(center.x() * dpr), LONG(center.y() * dpr)};
  PostMessageW(hwnd, WM_LBUTTONUP, 0, Packed(client));
  QTRY_VERIFY(main_->controller->maximized());
  QCOMPARE(states.size(), 1);
  QCOMPARE(qml_clicks.size(), 0);
  QVERIFY(!main_->controller->maximizePressed());
  QCOMPARE(GetCapture(), HWND(nullptr));
  center = main_->Center("maximizeWindow");
  PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON,
               Packed(ScreenPoint(window, center)));
  QTRY_VERIFY(main_->controller->maximizePressed());
  PostMessageW(hwnd, WM_NCLBUTTONUP, HTMAXBUTTON,
               Packed(ScreenPoint(window, center)));
  QTRY_VERIFY(!main_->controller->maximized());
  QCOMPARE(states.size(), 2);
  QCOMPARE(qml_clicks.size(), 0);
}
void WindowControllerTests::NativeMaximizeCancelledRelease() {
  qintptr result;
  QVERIFY(Message(
      main_->controller, main_->window, WM_NCLBUTTONDOWN, HTMAXBUTTON,
      Packed(ScreenPoint(main_->window, main_->Center("maximizeWindow"))),
      &result));
  QVERIFY(Message(main_->controller, main_->window, WM_LBUTTONUP, 0,
                  MAKELPARAM(200, 150), &result));
  QVERIFY(!main_->controller->maximized());
  QVERIFY(!main_->controller->maximizePressed());
  QVERIFY(Message(
      main_->controller, main_->window, WM_NCLBUTTONDOWN, HTMAXBUTTON,
      Packed(ScreenPoint(main_->window, main_->Center("maximizeWindow"))),
      &result));
  QVERIFY(
      !Message(main_->controller, main_->window, WM_CANCELMODE, 0, 0, &result));
  QVERIFY(!main_->controller->maximizePressed());
}
void WindowControllerTests::NativeWorkAreaAndMinMax() {
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  QVERIFY(GetMonitorInfoW(
      MonitorFromWindow(Handle(main_->window), MONITOR_DEFAULTTONEAREST),
      &monitor));
  MINMAXINFO limits{};
  SendMessageW(Handle(main_->window), WM_GETMINMAXINFO, 0,
               reinterpret_cast<LPARAM>(&limits));
  QCOMPARE(limits.ptMaxSize.x, monitor.rcWork.right - monitor.rcWork.left);
  QCOMPARE(limits.ptMaxSize.y, monitor.rcWork.bottom - monitor.rcWork.top);
  QCOMPARE(limits.ptMaxPosition.x,
           monitor.rcWork.left - monitor.rcMonitor.left);
  QCOMPARE(limits.ptMaxPosition.y, monitor.rcWork.top - monitor.rcMonitor.top);
  QCOMPARE(limits.ptMinTrackSize.x,
           LONG(std::ceil(main_->window->minimumWidth() *
                          main_->window->devicePixelRatio())));
  main_->controller->toggleMaximize();
  QTRY_VERIFY(main_->controller->maximized());
  RECT rect{};
  QVERIFY(GetWindowRect(Handle(main_->window), &rect));
  QCOMPARE(rect.left, monitor.rcWork.left);
  QCOMPARE(rect.top, monitor.rcWork.top);
  QCOMPARE(rect.right, monitor.rcWork.right);
  QCOMPARE(rect.bottom, monitor.rcWork.bottom);
  NCCALCSIZE_PARAMS calculation{};
  calculation.rgrc[0] = monitor.rcMonitor;
  SendMessageW(Handle(main_->window), WM_NCCALCSIZE, TRUE,
               reinterpret_cast<LPARAM>(&calculation));
  QCOMPARE(calculation.rgrc[0].bottom, monitor.rcWork.bottom);
}
void WindowControllerTests::NativeCaptionDoubleClick() {
  const LPARAM caption = Packed(ScreenPoint(main_->window, {220, 22}));
  PostMessageW(Handle(main_->window), WM_NCLBUTTONDBLCLK, HTCAPTION, caption);
  QTRY_VERIFY(main_->controller->maximized());
  // Maximization moves the client origin; use a fresh native screen point.
  PostMessageW(Handle(main_->window), WM_NCLBUTTONDBLCLK, HTCAPTION,
               Packed(ScreenPoint(main_->window, {220, 22})));
  QTRY_VERIFY(!main_->controller->maximized());
}
void WindowControllerTests::NativeAppearanceTracksTheme() {
  BOOL dark = FALSE;
  main_->facade->settings()->setTheme("dark");
  QTRY_VERIFY(main_->controller->dark());
  const HRESULT support =
      DwmGetWindowAttribute(Handle(main_->window),
                            DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  if (SUCCEEDED(support)) {
    QVERIFY(dark);
    main_->facade->settings()->setTheme("light");
    QTRY_VERIFY(!main_->controller->dark());
    QVERIFY(SUCCEEDED(DwmGetWindowAttribute(Handle(main_->window),
                                            DWMWA_USE_IMMERSIVE_DARK_MODE,
                                            &dark, sizeof(dark))));
    QVERIFY(!dark);
  }
}
void WindowControllerTests::NativeHandleRecreation() {
  MSG old_message{};
  old_message.hwnd = Handle(main_->window);
  old_message.message = WM_NCHITTEST;
  old_message.lParam = Packed(ScreenPoint(main_->window, {200, 22}));
  main_->window->destroy();
  qintptr result = 771;
  QVERIFY(!main_->controller->nativeEventFilter("windows_generic_MSG",
                                                &old_message, &result));
  QCOMPARE(result, 771);
  main_->window->create();
  main_->window->show();
  QVERIFY(QTest::qWaitForWindowExposed(main_->window));
  QCOMPARE(Hit(main_->window, {200, 22}), HTCAPTION);
  QVERIFY(GetWindowLongPtrW(Handle(main_->window), GWL_STYLE) & WS_THICKFRAME);
}
void WindowControllerTests::NativeFilterDestructionAndReattachment() {
  QQuickWindow first;
  first.setFlags(Qt::Window | Qt::FramelessWindowHint);
  first.resize(500, 400);
  first.create();
  auto bar = std::make_unique<QQuickItem>(first.contentItem());
  bar->setSize({500, 44});
  auto controller = std::make_unique<WindowController>();
  controller->setWindow(&first);
  controller->setTitleBar(bar.get());
  QCOMPARE(Hit(&first, {200, 22}), HTCAPTION);
  QQuickWindow second;
  second.setFlags(Qt::Window | Qt::FramelessWindowHint);
  second.resize(500, 400);
  second.create();
  controller->setWindow(&second);
  QVERIFY(Hit(&first, {200, 22}) != HTCAPTION);
  controller->setWindow(&first);
  QCOMPARE(Hit(&first, {200, 22}), HTCAPTION);
  controller.reset();
  QVERIFY(Hit(&first, {200, 22}) != HTCAPTION);
  bar.reset();
}
#endif
}  // namespace narcissus::app

int main(int argc, char* argv[]) {
  if (!narcissus::qt::PrepareGuiTest(argc, argv)) return 64;
  if (qgetenv("QT_QPA_PLATFORM") == "offscreen" &&
      qgetenv("QT_QPA_FONTDIR").isEmpty())
    qputenv("QT_QPA_FONTDIR", NARCISSUS_FONT_ASSET_ROOT);
  QGuiApplication application(argc, argv);
  QGuiApplication::setQuitOnLastWindowClosed(false);
  QCoreApplication::setOrganizationName("narcissus-window-tests");
  QCoreApplication::setApplicationName("narcissus-window-tests");
  QQuickStyle::setStyle("Basic");
  QGuiApplication::setWindowIcon(QIcon{});
  const QFont ui_font = QGuiApplication::font();
  if (narcissus::app::BrandTypography::LoadFont() < 0) return 1;
  if (QGuiApplication::font() != ui_font) return 1;
  narcissus::app::WindowControllerTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "window_controller_tests.moc"
