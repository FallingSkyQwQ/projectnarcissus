// SPDX-License-Identifier: GPL-3.0-only
#include "app/window/window_controller.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QPlatformSurfaceEvent>
#include <QQuickWindow>
#include <QScreen>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#include <windowsx.h>
#endif

namespace narcissus::app {
namespace {
constexpr qreal kResizeBorder = 6;

// Popup is a public QML API, not a public C++ type. Inspect its documented
// properties on the visual item's QObject owner, never private types/names.
QObject* PopupOwner(QQuickItem* item) {
  QObject* owner = item ? item->parent() : nullptr;
  if (!owner || !owner->property("modal").isValid() ||
      !owner->property("visible").isValid() ||
      !owner->property("contentItem").isValid() ||
      !owner->property("popupType").isValid())
    return nullptr;
  return owner;
}

bool Covers(QQuickItem* item, QWindow* window, const QPointF& point) {
  // Disabled popup content still occludes the native frame underneath it.
  return item && item->window() == window && item->isVisible() &&
         item->contains(item->mapFromScene(point));
}

QSize FitSize(const QSize& preferred, const QSize& available, int margin) {
  return {
      std::min(preferred.width(), std::max(1, available.width() - margin)),
      std::min(preferred.height(), std::max(1, available.height() - margin))};
}

#ifdef Q_OS_WIN
QPointF ClientPoint(HWND hwnd, const POINT& physical_point, qreal dpr) {
  POINT client = physical_point;
  if (!ScreenToClient(hwnd, &client)) return {-1, -1};
  return {client.x / dpr, client.y / dpr};
}

int PhysicalSize(int logical, qreal dpr) {
  return static_cast<int>(std::min(std::ceil(logical * dpr),
                                   double(std::numeric_limits<int>::max())));
}

bool MonitorInfo(HWND hwnd, MONITORINFO* info) {
  info->cbSize = sizeof(*info);
  return GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST),
                         info);
}
#endif
}  // namespace

WindowController::WindowController(QObject* parent) : QObject(parent) {
  if (QCoreApplication::instance())
    QCoreApplication::instance()->installNativeEventFilter(this);
}

WindowController::~WindowController() {
  DisconnectWindow();
  for (const auto& connection : overlay_connections_) disconnect(connection);
  for (const auto& connection : overlay_child_connections_)
    disconnect(connection);
  if (QCoreApplication::instance())
    QCoreApplication::instance()->removeNativeEventFilter(this);
}

void WindowController::DisconnectWindow() {
  CancelNativePress();
  for (const auto& connection : window_connections_) disconnect(connection);
  for (const auto& connection : screen_connections_) disconnect(connection);
  window_connections_.clear();
  screen_connections_.clear();
  if (window_) window_->removeEventFilter(this);
  native_id_ = 0;
}

void WindowController::setWindow(QWindow* window) {
  if (window_ == window) return;
  DisconnectWindow();
  window_ = window;
  if (window_) {
    window_->installEventFilter(this);
    window_connections_.push_back(connect(window_, &QWindow::screenChanged,
                                          this,
                                          &WindowController::WatchScreen));
    const auto changed = [this] {
      if (!canMaximize()) CancelNativePress();
      emit stateChanged();
    };
    window_connections_.push_back(
        connect(window_, &QWindow::windowStateChanged, this, changed));
    window_connections_.push_back(
        connect(window_, &QWindow::activeChanged, this, changed));
    window_connections_.push_back(
        connect(window_, &QWindow::minimumWidthChanged, this, changed));
    window_connections_.push_back(
        connect(window_, &QWindow::minimumHeightChanged, this, changed));
    window_connections_.push_back(
        connect(window_, &QWindow::maximumWidthChanged, this, changed));
    window_connections_.push_back(
        connect(window_, &QWindow::maximumHeightChanged, this, changed));
    window_connections_.push_back(connect(window_, &QWindow::flagsChanged, this,
                                          &WindowController::ApplyNativeFrame));
    window_connections_.push_back(
        connect(window_, &QObject::destroyed, this, [this] {
          native_id_ = 0;
          SetNativeButton(false, false);
          emit windowChanged();
          emit stateChanged();
        }));
    WatchScreen();
    if (window_->handle()) AttachSurface();
  }
  emit windowChanged();
  emit stateChanged();
  emit metricsChanged();
}

void WindowController::WatchScreen() {
  for (const auto& connection : screen_connections_) disconnect(connection);
  screen_connections_.clear();
  if (window_ && window_->screen()) {
    auto* screen = window_->screen();
    screen_connections_.push_back(
        connect(screen, &QScreen::availableGeometryChanged, this,
                &WindowController::metricsChanged));
    screen_connections_.push_back(
        connect(screen, &QScreen::logicalDotsPerInchChanged, this,
                &WindowController::metricsChanged));
  }
  emit metricsChanged();
}

void WindowController::setTitleBar(QQuickItem* item) {
  if (title_bar_ == item) return;
  title_bar_ = item;
  emit itemsChanged();
}
void WindowController::setMinimizeControl(QQuickItem* item) {
  if (minimize_control_ == item) return;
  minimize_control_ = item;
  emit itemsChanged();
}
void WindowController::setMaximizeControl(QQuickItem* item) {
  if (maximize_control_ == item) return;
  CancelNativePress();
  maximize_control_ = item;
  emit itemsChanged();
}
void WindowController::setCloseControl(QQuickItem* item) {
  if (close_control_ == item) return;
  close_control_ = item;
  emit itemsChanged();
}
void WindowController::setOverlay(QQuickItem* item) {
  if (overlay_ == item) return;
  CancelNativePress();
  for (const auto& connection : overlay_connections_) disconnect(connection);
  for (const auto& connection : overlay_child_connections_)
    disconnect(connection);
  overlay_connections_.clear();
  overlay_child_connections_.clear();
  overlay_ = item;
  if (overlay_) {
    overlay_connections_.push_back(
        connect(overlay_, &QQuickItem::childrenChanged, this,
                &WindowController::WatchOverlayChildren));
    overlay_connections_.push_back(
        connect(overlay_, &QQuickItem::visibleChanged, this,
                &WindowController::UpdateOverlayState));
    overlay_connections_.push_back(
        connect(overlay_, &QQuickItem::windowChanged, this,
                &WindowController::UpdateOverlayState));
    overlay_connections_.push_back(
        connect(overlay_, &QObject::destroyed, this, [this] {
          for (const auto& connection : overlay_child_connections_)
            disconnect(connection);
          overlay_child_connections_.clear();
          UpdateOverlayState();
          emit itemsChanged();
        }));
  }
  WatchOverlayChildren();
  emit itemsChanged();
}

void WindowController::WatchOverlayChildren() {
  for (const auto& connection : overlay_child_connections_)
    disconnect(connection);
  overlay_child_connections_.clear();
  QSet<QObject*> owners;
  if (overlay_) {
    for (QQuickItem* item : overlay_->childItems()) {
      const auto watch = [this, item](auto signal) {
        overlay_child_connections_.push_back(
            connect(item, signal, this, &WindowController::UpdateOverlayState));
      };
      watch(&QQuickItem::visibleChanged);
      watch(&QQuickItem::xChanged);
      watch(&QQuickItem::yChanged);
      watch(&QQuickItem::widthChanged);
      watch(&QQuickItem::heightChanged);
      watch(&QQuickItem::rotationChanged);
      watch(&QQuickItem::scaleChanged);
      watch(&QQuickItem::windowChanged);
      // The childrenChanged signal refreshes the set after visual removal.
      // Queued destruction also covers owners deleted during close transitions.
      overlay_child_connections_.push_back(connect(
          item, &QObject::destroyed, this,
          &WindowController::WatchOverlayChildren, Qt::QueuedConnection));
      QObject* owner = PopupOwner(item);
      if (!owner || owners.contains(owner)) continue;
      owners.insert(owner);
      const QMetaMethod update = metaObject()->method(
          metaObject()->indexOfSlot("UpdateOverlayState()"));
      for (const char* name : {"modal", "visible"}) {
        const int index = owner->metaObject()->indexOfProperty(name);
        if (index < 0) continue;
        const QMetaProperty property = owner->metaObject()->property(index);
        if (property.hasNotifySignal())
          overlay_child_connections_.push_back(
              connect(owner, property.notifySignal(), this, update));
      }
    }
  }
  UpdateOverlayState();
}

bool WindowController::modalBlocked() const {
  if (!window_ || !overlay_ || overlay_->window() != window_) return false;
  for (QQuickItem* item : overlay_->childItems()) {
    QObject* owner = PopupOwner(item);
    if (owner && item->isVisible() && owner->property("visible").toBool() &&
        owner->property("modal").toBool())
      return true;
  }
  return false;
}

bool WindowController::OverlayOccludes(const QPointF& point) const {
  if (modalBlocked()) return true;
  if (!window_ || !overlay_ || overlay_->window() != window_) return false;
  for (QQuickItem* item : overlay_->childItems())
    if (Covers(item, window_, point)) return true;
  return false;
}

void WindowController::UpdateOverlayState() {
  if ((maximize_pressed_ || maximize_hovered_) &&
      (modalBlocked() ||
       (maximize_control_ && OverlayOccludes(maximize_control_->mapToScene(
                                 {maximize_control_->width() / 2,
                                  maximize_control_->height() / 2})))))
    CancelNativePress();
  emit stateChanged();
}

void WindowController::setDark(bool dark) {
  if (dark_ == dark) return;
  dark_ = dark;
  ApplyNativeAppearance();
  emit darkChanged();
}

bool WindowController::maximized() const {
  return window_ && window_->windowStates().testFlag(Qt::WindowMaximized);
}
bool WindowController::active() const { return window_ && window_->isActive(); }
bool WindowController::canMaximize() const {
  return window_ && !modalBlocked() &&
         !window_->windowStates().testFlag(Qt::WindowFullScreen) &&
         (window_->maximumWidth() > window_->minimumWidth() ||
          window_->maximumHeight() > window_->minimumHeight());
}
bool WindowController::resizable() const {
  return canMaximize() && !maximized();
}

QSize WindowController::MinimumSizeForArea(const QSize& available) {
  return FitSize({720, 480}, available, 16);
}
QSize WindowController::InitialSizeForArea(const QSize& available) {
  return FitSize({1120, 760}, available, 32);
}
QSize WindowController::minimumSize() const {
  QScreen* screen =
      window_ ? window_->screen() : QGuiApplication::primaryScreen();
  return MinimumSizeForArea(screen ? screen->availableGeometry().size()
                                   : QSize(1120, 760));
}

void WindowController::fitInitialGeometry() {
  if (!window_ || !window_->screen()) return;
  const QRect area = window_->screen()->availableGeometry();
  const QSize initial =
      InitialSizeForArea(area.size()).expandedTo(minimumSize());
  window_->resize(initial);
  window_->setPosition(area.x() + (area.width() - initial.width()) / 2,
                       area.y() + (area.height() - initial.height()) / 2);
}

bool WindowController::Contains(QQuickItem* item, const QPointF& point) const {
  return item && item->window() == window_ && item->isVisible() &&
         item->isEnabled() && item->contains(item->mapFromScene(point));
}
bool WindowController::IsControl(const QPointF& point) const {
  // A disabled control still isn't a draggable piece of titlebar.
  for (QQuickItem* item : {minimize_control_.data(), maximize_control_.data(),
                           close_control_.data()}) {
    if (item && item->window() == window_ && item->isVisible() &&
        item->contains(item->mapFromScene(point)))
      return true;
  }
  return false;
}

int WindowController::resizeEdges(qreal x, qreal y) const {
  if (!resizable() || x < 0 || y < 0 || x >= window_->width() ||
      y >= window_->height() || IsControl({x, y}) || OverlayOccludes({x, y}))
    return 0;
  Qt::Edges edges;
  if (window_->maximumWidth() > window_->minimumWidth()) {
    if (x < kResizeBorder)
      edges |= Qt::LeftEdge;
    else if (x >= window_->width() - kResizeBorder)
      edges |= Qt::RightEdge;
  }
  if (window_->maximumHeight() > window_->minimumHeight()) {
    if (y < kResizeBorder)
      edges |= Qt::TopEdge;
    else if (y >= window_->height() - kResizeBorder)
      edges |= Qt::BottomEdge;
  }
  return edges.toInt();
}

bool WindowController::startMove() {
  return window_ && !modalBlocked() &&
         !window_->windowStates().testFlag(Qt::WindowFullScreen) &&
         window_->startSystemMove();
}
bool WindowController::startResize(int edges) {
  const Qt::Edges requested = Qt::Edges::fromInt(edges);
  const auto horizontal = (requested & (Qt::LeftEdge | Qt::RightEdge)).toInt();
  const auto vertical = (requested & (Qt::TopEdge | Qt::BottomEdge)).toInt();
  if (!resizable() || edges == 0 ||
      (edges &
       ~(Qt::LeftEdge | Qt::RightEdge | Qt::TopEdge | Qt::BottomEdge)) ||
      horizontal == (Qt::LeftEdge | Qt::RightEdge) ||
      vertical == (Qt::TopEdge | Qt::BottomEdge) ||
      (horizontal && window_->maximumWidth() == window_->minimumWidth()) ||
      (vertical && window_->maximumHeight() == window_->minimumHeight()))
    return false;
  return window_->startSystemResize(requested);
}
void WindowController::toggleMaximize() {
  if (!canMaximize()) return;
  if (maximized())
    window_->showNormal();
  else
    window_->showMaximized();
}
void WindowController::minimize() {
  if (window_) window_->showMinimized();
}
void WindowController::close() {
  if (window_) window_->close();
}

void WindowController::SetNativeButton(bool hovered, bool pressed) {
  if (maximize_hovered_ == hovered && maximize_pressed_ == pressed) return;
  maximize_hovered_ = hovered;
  maximize_pressed_ = pressed;
  emit nativeButtonChanged();
}
void WindowController::CancelNativePress() {
#ifdef Q_OS_WIN
  if (native_id_ && maximize_pressed_ &&
      GetCapture() == reinterpret_cast<HWND>(native_id_))
    ReleaseCapture();
#endif
  SetNativeButton(false, false);
}

void WindowController::AttachSurface() {
  if (!window_ || !window_->handle()) return;
#ifdef Q_OS_WIN
  // Offscreen QPA IDs are not HWNDs. Never pass a synthetic ID to Win32.
  // The normally launched Windows application retains its native frame.
  if (QGuiApplication::platformName() != "windows") return;
  native_id_ = static_cast<quintptr>(window_->winId());
#endif
  ApplyNativeFrame();
}
void WindowController::ApplyNativeAppearance() {
#ifdef Q_OS_WIN
  if (!native_id_ || !window_) return;
  const auto hwnd = reinterpret_cast<HWND>(native_id_);
  const BOOL dark = dark_;
  // Unsupported attributes are deliberately non-fatal on older Windows.
  DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                        sizeof(dark));
  const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
  DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner,
                        sizeof(corner));
  const DWMNCRENDERINGPOLICY policy = DWMNCRP_ENABLED;
  DwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &policy,
                        sizeof(policy));
  const MARGINS margins = {1, 1, 1, 1};
  DwmExtendFrameIntoClientArea(hwnd, &margins);
#endif
}
void WindowController::ApplyNativeFrame() {
#ifdef Q_OS_WIN
  if (!native_id_ || !window_ || applying_frame_) return;
  applying_frame_ = true;
  const auto hwnd = reinterpret_cast<HWND>(native_id_);
  const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
  SetWindowLongPtrW(
      hwnd, GWL_STYLE,
      style | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
  ApplyNativeAppearance();
  SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                   SWP_FRAMECHANGED);
  applying_frame_ = false;
#endif
}

bool WindowController::eventFilter(QObject* watched, QEvent* event) {
  if (watched != window_) return false;
  if (event->type() == QEvent::PlatformSurface) {
    const auto* surface = static_cast<QPlatformSurfaceEvent*>(event);
    if (surface->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
      AttachSurface();
    } else {
      CancelNativePress();
      native_id_ = 0;
    }
  } else if (event->type() == QEvent::DevicePixelRatioChange) {
    emit metricsChanged();
  } else if (event->type() == QEvent::WindowDeactivate) {
    CancelNativePress();
    emit stateChanged();
  }
  return false;
}

int WindowController::NativeHitTest(const QPointF& point) const {
#ifdef Q_OS_WIN
  if (!window_ || point.x() < 0 || point.y() < 0 ||
      point.x() >= window_->width() || point.y() >= window_->height())
    return HTNOWHERE;
  if (OverlayOccludes(point)) return HTCLIENT;
  if (IsControl(point)) {
    return canMaximize() && Contains(maximize_control_, point) ? HTMAXBUTTON
                                                               : HTCLIENT;
  }
  switch (resizeEdges(point.x(), point.y())) {
    case Qt::LeftEdge | Qt::TopEdge:
      return HTTOPLEFT;
    case Qt::RightEdge | Qt::TopEdge:
      return HTTOPRIGHT;
    case Qt::LeftEdge | Qt::BottomEdge:
      return HTBOTTOMLEFT;
    case Qt::RightEdge | Qt::BottomEdge:
      return HTBOTTOMRIGHT;
    case Qt::LeftEdge:
      return HTLEFT;
    case Qt::RightEdge:
      return HTRIGHT;
    case Qt::TopEdge:
      return HTTOP;
    case Qt::BottomEdge:
      return HTBOTTOM;
    default:
      break;
  }
  if (Contains(title_bar_, point) &&
      !window_->windowStates().testFlag(Qt::WindowFullScreen))
    return HTCAPTION;
#else
  Q_UNUSED(point);
#endif
  return 1;  // HTCLIENT, also harmless on non-Windows fallbacks.
}

void WindowController::showSystemMenu() {
  OpenSystemMenu({0, title_bar_ ? title_bar_->height() : 44});
}

void WindowController::showSystemMenuAt(qreal x, qreal y) {
  const QPointF point(x, y);
  if (!Contains(title_bar_, point) || IsControl(point) ||
      OverlayOccludes(point))
    return;
  OpenSystemMenu(point);
}

void WindowController::OpenSystemMenu(const QPointF& logical_point) {
#ifdef Q_OS_WIN
  if (!native_id_ || !window_ || OverlayOccludes(logical_point)) return;
  const auto hwnd = reinterpret_cast<HWND>(native_id_);
  HMENU menu = GetSystemMenu(hwnd, FALSE);
  if (!menu) return;
  const auto enable = [menu](UINT id, bool enabled) {
    EnableMenuItem(menu, id, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
  };
  enable(SC_RESTORE,
         maximized() || window_->windowState() == Qt::WindowMinimized);
  enable(SC_MOVE, !maximized());
  enable(SC_SIZE, resizable());
  enable(SC_MAXIMIZE, canMaximize() && !maximized());
  POINT point = {static_cast<LONG>(std::lround(logical_point.x() *
                                               window_->devicePixelRatio())),
                 static_cast<LONG>(std::lround(logical_point.y() *
                                               window_->devicePixelRatio()))};
  if (!ClientToScreen(hwnd, &point)) return;
  const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                      point.x, point.y, 0, hwnd, nullptr);
  // The modal menu can process close/destruction/recreation messages.
  if (command && native_id_ == reinterpret_cast<quintptr>(hwnd) && window_ &&
      !OverlayOccludes(logical_point))
    PostMessageW(hwnd, WM_SYSCOMMAND, command, 0);
#else
  Q_UNUSED(logical_point);
#endif
}

bool WindowController::nativeEventFilter(const QByteArray& event_type,
                                         void* message, qintptr* result) {
#ifdef Q_OS_WIN
  if ((event_type != "windows_generic_MSG" &&
       event_type != "windows_dispatcher_MSG") ||
      !message || !native_id_ || !window_)
    return false;
  const auto* msg = static_cast<const MSG*>(message);
  const auto hwnd = reinterpret_cast<HWND>(native_id_);
  if (msg->hwnd != hwnd) return false;
  // Qt's queued input dispatcher passes nullptr, unlike synchronous NC queries.
  // Still consume owned input; a local sink preserves the Win32 return
  // contract.
  qintptr ignored_result = 0;
  if (!result) result = &ignored_result;
  const qreal dpr = window_->devicePixelRatio();
  switch (msg->message) {
    case WM_NCHITTEST: {
      const POINT point = {GET_X_LPARAM(msg->lParam),
                           GET_Y_LPARAM(msg->lParam)};
      *result = NativeHitTest(ClientPoint(hwnd, point, dpr));
      return true;
    }
    case WM_NCCALCSIZE: {
      if (!msg->lParam) return false;
      auto* rect =
          msg->wParam
              ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam)->rgrc[0]
              : reinterpret_cast<RECT*>(msg->lParam);
      if (!rect) return false;
      if (IsZoomed(hwnd)) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(MonitorFromRect(rect, MONITOR_DEFAULTTONEAREST),
                            &info))
          *rect = info.rcWork;
      }
      *result = 0;
      return true;
    }
    case WM_GETMINMAXINFO: {
      auto* limits = reinterpret_cast<MINMAXINFO*>(msg->lParam);
      MONITORINFO info{};
      if (!limits || !MonitorInfo(hwnd, &info)) return false;
      limits->ptMaxPosition = {info.rcWork.left - info.rcMonitor.left,
                               info.rcWork.top - info.rcMonitor.top};
      limits->ptMaxSize = {info.rcWork.right - info.rcWork.left,
                           info.rcWork.bottom - info.rcWork.top};
      limits->ptMinTrackSize = {PhysicalSize(window_->minimumWidth(), dpr),
                                PhysicalSize(window_->minimumHeight(), dpr)};
      limits->ptMaxTrackSize = {PhysicalSize(window_->maximumWidth(), dpr),
                                PhysicalSize(window_->maximumHeight(), dpr)};
      *result = 0;
      return true;
    }
    case WM_NCACTIVATE:
      *result = DefWindowProcW(hwnd, msg->message, msg->wParam, -1);
      return true;
    case WM_NCPAINT:
      *result = 0;
      return true;
    case WM_DWMCOMPOSITIONCHANGED:
      ApplyNativeAppearance();
      return false;
    case WM_NCMOUSEMOVE: {
      const POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
      const QPointF client = ClientPoint(hwnd, point, dpr);
      const bool hovered =
          msg->wParam == HTMAXBUTTON && NativeHitTest(client) == HTMAXBUTTON;
      SetNativeButton(hovered, maximize_pressed_);
      if (hovered) {
        TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT),
                                 TME_LEAVE | TME_NONCLIENT, hwnd, 0};
        TrackMouseEvent(&tracking);
      }
      // Block stale NC input when a popup appeared after the hit test.
      if (OverlayOccludes(client)) {
        *result = 0;
        return true;
      }
      // Windows must see this message for its optional Win11 Snap flyout.
      return false;
    }
    case WM_NCMOUSELEAVE:
      SetNativeButton(false, maximize_pressed_);
      return false;
    case WM_SYSKEYDOWN:
      if (msg->wParam == VK_F4 && (msg->lParam & (LPARAM(1) << 29))) {
        // QQuickWindow has no QtWidgets shortcut machinery. Preserve Alt+F4
        // explicitly, including QWindow/QML's normal close-veto handling.
        close();
        *result = 0;
        return true;
      }
      return false;
    case WM_SYSCOMMAND: {
      const WPARAM command = msg->wParam & 0xfff0;
      if ((command == SC_SIZE && !resizable()) ||
          (command == SC_MOVE && modalBlocked()) ||
          (command == SC_MAXIMIZE && !canMaximize())) {
        *result = 0;
        return true;
      }
      return false;
    }
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP: {
      if (msg->wParam != HTCAPTION) return false;
      const POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
      const QPointF client = ClientPoint(hwnd, point, dpr);
      // Open on release only, and never forward an obsolete caption hit through
      // a newly opened popup to DefWindowProc's system menu implementation.
      if (msg->message == WM_NCRBUTTONUP && NativeHitTest(client) == HTCAPTION)
        showSystemMenuAt(client.x(), client.y());
      *result = 0;
      return true;
    }
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK: {
      const POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
      const int hit = NativeHitTest(ClientPoint(hwnd, point, dpr));
      if (msg->wParam == HTCAPTION &&
          (hit != HTCAPTION ||
           (msg->message == WM_NCLBUTTONDBLCLK && !canMaximize()))) {
        *result = 0;
        return true;
      }
      if (msg->wParam != HTMAXBUTTON) return false;
      if (hit == HTMAXBUTTON) {
        SetNativeButton(true, true);
        SetCapture(hwnd);
      } else {
        CancelNativePress();
      }
      *result = 0;
      return true;
    }
    case WM_MOUSEMOVE:
      if (maximize_pressed_) {
        const QPointF point(GET_X_LPARAM(msg->lParam) / dpr,
                            GET_Y_LPARAM(msg->lParam) / dpr);
        if (OverlayOccludes(point) || modalBlocked())
          CancelNativePress();
        else
          SetNativeButton(Contains(maximize_control_, point), true);
        *result = 0;
        return true;
      }
      return false;
    case WM_NCLBUTTONUP:
    case WM_LBUTTONUP:
      if (msg->message == WM_NCLBUTTONUP && msg->wParam == HTMAXBUTTON) {
        const POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        if (NativeHitTest(ClientPoint(hwnd, point, dpr)) != HTMAXBUTTON) {
          CancelNativePress();
          *result = 0;
          return true;
        }
      }
      if (maximize_pressed_) {
        POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        const QPointF client = msg->message == WM_NCLBUTTONUP
                                   ? ClientPoint(hwnd, point, dpr)
                                   : QPointF(point.x / dpr, point.y / dpr);
        const bool activate = Contains(maximize_control_, client) &&
                              canMaximize() && !OverlayOccludes(client);
        // Consume the native release, so QML never sees a second click.
        CancelNativePress();
        if (activate) toggleMaximize();
        *result = 0;
        return true;
      }
      return false;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
      CancelNativePress();
      return false;
    default:
      return false;  // Includes WM_DPICHANGED: Qt owns its suggested geometry.
  }
#else
  Q_UNUSED(event_type);
  Q_UNUSED(message);
  Q_UNUSED(result);
  return false;
#endif
}

}  // namespace narcissus::app
