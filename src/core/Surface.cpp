#include "Surface.h"
#include <LayerShellQt/window.h>
#include <QGuiApplication>
#include <QScreen>
#include <QWidget>
#include <QWindow>

namespace {
// LayerShellQt 6.3 (Ubuntu 25.04) takes the surface size from the window; newer versions have
// explicit setters. Templates, so that the missing members are simply skipped on old versions.
template <class LS> void setDesiredSizeIfSupported(LS* ls, const QSize& size) {
    if constexpr (requires { ls->setDesiredSize(size); }) ls->setDesiredSize(size);
}
template <class LS> void setActivateOnShowIfSupported(LS* ls, bool on) {
    if constexpr (requires { ls->setActivateOnShow(on); }) ls->setActivateOnShow(on);
}
}

namespace Surface {

Mode mode() {
    if (QGuiApplication::platformName().startsWith("wayland")) return Mode::LayerShell;
    if (QGuiApplication::platformName() == "xcb") return Mode::X11;
    return Mode::Plain;
}

static QRect targetRect(const Spec& s, QScreen* screen) {
    const QRect full = screen->geometry();
    // exclusiveZone 0 = stay clear of panels/struts
    const QRect area = s.exclusiveZone == 0 ? screen->availableGeometry() : full;
    int w = s.size.width(), h = s.size.height();
    const bool l = s.anchors & Qt::LeftEdge, r = s.anchors & Qt::RightEdge;
    const bool t = s.anchors & Qt::TopEdge, b = s.anchors & Qt::BottomEdge;
    if (l && r) w = area.width() - s.margins.left() - s.margins.right();
    if (t && b) h = area.height() - s.margins.top() - s.margins.bottom();
    int x = area.x() + (area.width() - w) / 2, y = area.y() + (area.height() - h) / 2;
    if (l) x = area.x() + s.margins.left();
    else if (r) x = area.x() + area.width() - w - s.margins.right();
    if (t) y = area.y() + s.margins.top();
    else if (b) y = area.y() + area.height() - h - s.margins.bottom();
    return {x, y, qMax(1, w), qMax(1, h)};
}

static void apply(QWidget* w, const Spec& s, bool initial) {
    QScreen* screen = s.screen ? s.screen : QGuiApplication::primaryScreen();
    w->winId();
    QWindow* win = w->windowHandle();
    if (screen) win->setScreen(screen);

    if (mode() == Mode::LayerShell) {
        auto* ls = LayerShellQt::Window::get(win);
        using LW = LayerShellQt::Window;
        ls->setScope(s.scope);
        ls->setLayer(s.layer == Layer::Background ? LW::LayerBackground
                     : s.layer == Layer::Bottom   ? LW::LayerBottom
                     : s.layer == Layer::Top      ? LW::LayerTop : LW::LayerOverlay);
        LW::Anchors a;
        if (s.anchors & Qt::LeftEdge) a |= LW::AnchorLeft;
        if (s.anchors & Qt::RightEdge) a |= LW::AnchorRight;
        if (s.anchors & Qt::TopEdge) a |= LW::AnchorTop;
        if (s.anchors & Qt::BottomEdge) a |= LW::AnchorBottom;
        ls->setAnchors(a);
        ls->setMargins(s.margins);
        ls->setExclusiveZone(s.exclusiveZone);
        ls->setKeyboardInteractivity(s.keyboard == Keyboard::None       ? LW::KeyboardInteractivityNone
                                     : s.keyboard == Keyboard::OnDemand ? LW::KeyboardInteractivityOnDemand
                                                                        : LW::KeyboardInteractivityExclusive);
        setActivateOnShowIfSupported(ls, s.keyboard != Keyboard::None);
        // A stretched axis takes its size from the compositor (0), the other from the spec.
        const bool hs = (s.anchors & Qt::LeftEdge) && (s.anchors & Qt::RightEdge);
        const bool vs = (s.anchors & Qt::TopEdge) && (s.anchors & Qt::BottomEdge);
        const QSize full = screen ? screen->size() : QSize(1920, 1080);
        const QSize want(hs ? full.width() - s.margins.left() - s.margins.right() : s.size.width(),
                         vs ? full.height() - s.margins.top() - s.margins.bottom() : s.size.height());
        setDesiredSizeIfSupported(ls, QSize(hs ? 0 : want.width(), vs ? 0 : want.height()));
        // Later updates keep the compositor's size on stretched axes but apply the other one.
        const QSize next(!initial && hs ? w->width() : want.width(), !initial && vs ? w->height() : want.height());
        w->resize(next.expandedTo(QSize(1, 1)));
    } else {
        const QRect r = targetRect(s, screen);
        w->setFixedSize(r.size());
        w->move(r.topLeft());
    }
}

void configure(QWidget* w, const Spec& s) {
    Qt::WindowFlags flags = Qt::Window | Qt::FramelessWindowHint;
    if (s.clickThrough) flags |= Qt::WindowTransparentForInput;
    if (s.keyboard == Keyboard::None) flags |= Qt::WindowDoesNotAcceptFocus;
    if (mode() != Mode::LayerShell) {
        flags |= s.layer == Layer::Background || s.layer == Layer::Bottom ? Qt::WindowStaysOnBottomHint
                                                                          : Qt::WindowStaysOnTopHint;
        flags |= Qt::Tool;
        if (s.layer == Layer::Background || s.layer == Layer::Bottom) w->setAttribute(Qt::WA_X11NetWmWindowTypeDesktop);
        else if (s.exclusiveZone > 0) w->setAttribute(Qt::WA_X11NetWmWindowTypeDock);
    }
    w->setAttribute(Qt::WA_TranslucentBackground);
    w->setAttribute(Qt::WA_ShowWithoutActivating, s.keyboard == Keyboard::None);
    w->setWindowFlags(flags);
    apply(w, s, true);
}

void update(QWidget* w, const Spec& s) {
    apply(w, s, false);
    w->update();
}
}
