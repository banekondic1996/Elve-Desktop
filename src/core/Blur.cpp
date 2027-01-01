#include "Blur.h"
#include "Config.h"
#include "ext-background-effect-v1.h"
#include "kde-blur.h"
#include <QApplication>
#include <QEvent>
#include <QHash>
#include <QPlatformSurfaceEvent>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <cmath>
#include <cstring>
#include <qpa/qplatformnativeinterface.h>
#include <wayland-client.h>

namespace {

struct Globals {
    wl_compositor* compositor = nullptr;
    ext_background_effect_manager_v1* ext = nullptr;
    bool extBlur = false;
    org_kde_kwin_blur_manager* kde = nullptr;
};

void capabilities(void* data, ext_background_effect_manager_v1*, uint32_t flags) {
    static_cast<Globals*>(data)->extBlur = flags & EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR;
    QTimer::singleShot(0, qApp, [] { Blur::refresh(); });
}
const ext_background_effect_manager_v1_listener kExtListener{capabilities};

void global(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
    auto* g = static_cast<Globals*>(data);
    if (!std::strcmp(interface, wl_compositor_interface.name))
        g->compositor = static_cast<wl_compositor*>(wl_registry_bind(registry, name, &wl_compositor_interface, 1));
    else if (!std::strcmp(interface, ext_background_effect_manager_v1_interface.name)) {
        g->ext = static_cast<ext_background_effect_manager_v1*>(
            wl_registry_bind(registry, name, &ext_background_effect_manager_v1_interface, 1));
        ext_background_effect_manager_v1_add_listener(g->ext, &kExtListener, g);
    } else if (!std::strcmp(interface, org_kde_kwin_blur_manager_interface.name))
        g->kde = static_cast<org_kde_kwin_blur_manager*>(wl_registry_bind(registry, name, &org_kde_kwin_blur_manager_interface, 1));
}
void globalRemove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener kRegistry{global, globalRemove};

Globals* globals() {
    static Globals* g = nullptr;
    static bool tried = false;
    if (tried) return g;
    tried = true;
    auto* wayland = qApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (!wayland) return nullptr;
    g = new Globals;
    // Events arrive with Qt's own dispatching of the default queue.
    wl_registry* registry = wl_display_get_registry(wayland->display());
    wl_registry_add_listener(registry, &kRegistry, g);
    wl_display_roundtrip(wayland->display());
    return g;
}

class Effect : public QObject {
public:
    Effect(QWidget* w, std::function<QRegion()> region) : QObject(w), m_window(w), m_region(std::move(region)) {
        w->installEventFilter(this);
    }
    ~Effect() override { drop(); }
    void schedule() {
        if (m_pending) return;
        m_pending = true;
        QTimer::singleShot(0, this, [this] { m_pending = false; apply(); });
    }
    bool eventFilter(QObject*, QEvent* e) override {
        if (e->type() == QEvent::Show || e->type() == QEvent::Resize || e->type() == QEvent::Paint) schedule();
        else if (e->type() == QEvent::Hide) drop();        // the wl_surface goes away with the window
        else if (e->type() == QEvent::PlatformSurface
                 && static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
            drop();
        return false;
    }

private:
    void drop() {
        Globals* g = globals();
        if (m_ext) ext_background_effect_surface_v1_destroy(m_ext);
        if (m_kde) {
            if (g && g->kde && m_surface && m_window->isVisible()) org_kde_kwin_blur_manager_unset(g->kde, m_surface);
            org_kde_kwin_blur_release(m_kde);
        }
        m_ext = nullptr;
        m_kde = nullptr;
        m_surface = nullptr;
        m_applied = {};
    }
    void apply() {
        Globals* g = globals();
        QWindow* handle = m_window->windowHandle();
        if (!g || !g->compositor || !handle || !m_window->isVisible()) return;
        auto* surface = static_cast<wl_surface*>(QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", handle));
        if (!surface) return;
        const bool useExt = g->ext && g->extBlur;
        if (!useExt && !g->kde) return;
        if (surface != m_surface) {
            m_surface = nullptr;             // the old one is already gone: nothing to unset on it
            drop();
        }
        const QRegion want = Blur::enabled() ? m_region() : QRegion();
        if (want == m_applied && surface == m_surface) return;
        if (want.isEmpty()) {
            if (m_surface) { drop(); m_window->update(); }
            return;
        }
        m_surface = surface;
        m_applied = want;
        wl_region* region = wl_compositor_create_region(g->compositor);
        for (const QRect& r : want) wl_region_add(region, r.x(), r.y(), r.width(), r.height());
        if (useExt) {
            if (!m_ext) m_ext = ext_background_effect_manager_v1_get_background_effect(g->ext, surface);
            ext_background_effect_surface_v1_set_blur_region(m_ext, region);
        } else {
            if (m_kde) org_kde_kwin_blur_release(m_kde);
            m_kde = org_kde_kwin_blur_manager_create(g->kde, surface);
            org_kde_kwin_blur_set_region(m_kde, region);
            org_kde_kwin_blur_commit(m_kde);
        }
        wl_region_destroy(region);
        m_window->update();                  // the state takes effect with the next surface commit
    }

    QWidget* m_window;
    std::function<QRegion()> m_region;
    wl_surface* m_surface = nullptr;
    ext_background_effect_surface_v1* m_ext = nullptr;
    org_kde_kwin_blur* m_kde = nullptr;
    QRegion m_applied;
    bool m_pending = false;
};

QList<QPointer<Effect>>& effects() {
    static QList<QPointer<Effect>> list;
    return list;
}
int g_enabled = -1;
}

namespace Blur {
void attach(QWidget* window, std::function<QRegion()> region) {
    effects().removeAll(nullptr);
    effects() << new Effect(window, std::move(region));
}
void refresh() {
    for (const auto& e : std::as_const(effects()))
        if (e) e->schedule();
}
bool enabled() {
    if (g_enabled < 0) g_enabled = Config::readObject("blur.json").value("enabled").toBool(true);
    return g_enabled;
}
bool active() {
    const Globals* g = globals();
    return enabled() && g && ((g->ext && g->extBlur) || g->kde);
}
void setEnabled(bool on) {
    g_enabled = on;
    Config::write("blur.json", QJsonObject{{"enabled", on}});
    refresh();
}
QRegion rounded(const QRect& r, int radius) {
    radius = qBound(0, radius, qMin(r.width(), r.height()) / 2);
    if (!radius) return r;
    QRegion out(r.adjusted(0, radius, 0, -radius));
    for (int y = 0; y < radius; ++y) {                 // one strip per row of the corners
        const double dy = radius - y - 0.5;
        const int inset = radius - int(std::sqrt(radius * radius - dy * dy));
        out += QRect(r.x() + inset, r.y() + y, r.width() - 2 * inset, 1);
        out += QRect(r.x() + inset, r.bottom() - y, r.width() - 2 * inset, 1);
    }
    return out;
}
}
