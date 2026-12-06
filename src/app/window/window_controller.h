// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_APP_WINDOW_WINDOW_CONTROLLER_H_
#define NARCISSUS_APP_WINDOW_WINDOW_CONTROLLER_H_

#include <QAbstractNativeEventFilter>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QSize>
#include <QWindow>
#include <vector>

namespace narcissus::app {

// Owns no window or item. Native messages are accepted only for the currently
// attached surface; destroying/recreating that surface revokes the old handle.
class WindowController : public QObject, public QAbstractNativeEventFilter {
  Q_OBJECT
  Q_PROPERTY(QWindow* window READ window WRITE setWindow NOTIFY windowChanged)
  Q_PROPERTY(
      QQuickItem* titleBar READ titleBar WRITE setTitleBar NOTIFY itemsChanged)
  Q_PROPERTY(QQuickItem* minimizeControl READ minimizeControl WRITE
                 setMinimizeControl NOTIFY itemsChanged)
  Q_PROPERTY(QQuickItem* maximizeControl READ maximizeControl WRITE
                 setMaximizeControl NOTIFY itemsChanged)
  Q_PROPERTY(QQuickItem* closeControl READ closeControl WRITE setCloseControl
                 NOTIFY itemsChanged)
  Q_PROPERTY(
      QQuickItem* overlay READ overlay WRITE setOverlay NOTIFY itemsChanged)
  Q_PROPERTY(bool modalBlocked READ modalBlocked NOTIFY stateChanged)
  Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)
  Q_PROPERTY(bool maximized READ maximized NOTIFY stateChanged)
  Q_PROPERTY(bool active READ active NOTIFY stateChanged)
  Q_PROPERTY(bool canMaximize READ canMaximize NOTIFY stateChanged)
  Q_PROPERTY(bool resizable READ resizable NOTIFY stateChanged)
  Q_PROPERTY(
      bool maximizeHovered READ maximizeHovered NOTIFY nativeButtonChanged)
  Q_PROPERTY(
      bool maximizePressed READ maximizePressed NOTIFY nativeButtonChanged)
  Q_PROPERTY(QSize minimumSize READ minimumSize NOTIFY metricsChanged)

 public:
  explicit WindowController(QObject* parent = nullptr);
  ~WindowController() override;

  QWindow* window() const { return window_; }
  void setWindow(QWindow* window);
  QQuickItem* titleBar() const { return title_bar_; }
  void setTitleBar(QQuickItem* item);
  QQuickItem* minimizeControl() const { return minimize_control_; }
  void setMinimizeControl(QQuickItem* item);
  QQuickItem* maximizeControl() const { return maximize_control_; }
  void setMaximizeControl(QQuickItem* item);
  QQuickItem* closeControl() const { return close_control_; }
  void setCloseControl(QQuickItem* item);
  QQuickItem* overlay() const { return overlay_; }
  void setOverlay(QQuickItem* item);
  bool modalBlocked() const;
  bool dark() const { return dark_; }
  void setDark(bool dark);
  bool maximized() const;
  bool active() const;
  bool canMaximize() const;
  bool resizable() const;
  bool maximizeHovered() const { return maximize_hovered_; }
  bool maximizePressed() const { return maximize_pressed_; }
  QSize minimumSize() const;

  // Logical-coordinate fallback for platforms without the Windows NC frame.
  Q_INVOKABLE int resizeEdges(qreal x, qreal y) const;
  Q_INVOKABLE bool startMove();
  Q_INVOKABLE bool startResize(int edges);
  Q_INVOKABLE void toggleMaximize();
  Q_INVOKABLE void minimize();
  Q_INVOKABLE void close();
  Q_INVOKABLE void showSystemMenu();
  Q_INVOKABLE void showSystemMenuAt(qreal x, qreal y);
  Q_INVOKABLE void fitInitialGeometry();

  static QSize MinimumSizeForArea(const QSize& available);
  static QSize InitialSizeForArea(const QSize& available);

  bool nativeEventFilter(const QByteArray& event_type, void* message,
                         qintptr* result) override;

 signals:
  void windowChanged();
  void itemsChanged();
  void darkChanged();
  void stateChanged();
  void metricsChanged();
  void nativeButtonChanged();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private slots:
  void UpdateOverlayState();

 private:
  void DisconnectWindow();
  void WatchOverlayChildren();
  bool OverlayOccludes(const QPointF& point) const;
  void OpenSystemMenu(const QPointF& point);
  void WatchScreen();
  void AttachSurface();
  void ApplyNativeFrame();
  void ApplyNativeAppearance();
  void SetNativeButton(bool hovered, bool pressed);
  bool Contains(QQuickItem* item, const QPointF& point) const;
  bool IsControl(const QPointF& point) const;
  int NativeHitTest(const QPointF& point) const;
  void CancelNativePress();

  QPointer<QWindow> window_;
  QPointer<QQuickItem> title_bar_;
  QPointer<QQuickItem> minimize_control_;
  QPointer<QQuickItem> maximize_control_;
  QPointer<QQuickItem> close_control_;
  QPointer<QQuickItem> overlay_;
  std::vector<QMetaObject::Connection> window_connections_;
  std::vector<QMetaObject::Connection> screen_connections_;
  std::vector<QMetaObject::Connection> overlay_connections_;
  std::vector<QMetaObject::Connection> overlay_child_connections_;
  quintptr native_id_ = 0;
  bool dark_ = false;
  bool maximize_hovered_ = false;
  bool maximize_pressed_ = false;
  bool applying_frame_ = false;
};

}  // namespace narcissus::app

#endif  // NARCISSUS_APP_WINDOW_WINDOW_CONTROLLER_H_
