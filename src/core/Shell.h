#pragma once
#include <QObject>
#include <QRect>
#include <QString>

class PanelManager;
class WindowManager;

struct BarGeometry {
    QString position = "bottom";   // bottom | top | left | right
    int thickness = 56;            // visible bar thickness in px
    int reserved = 56;             // exclusive zone (0 while auto-hidden)
};

// Shared state and the signals modules use to talk to each other.
class Shell : public QObject {
    Q_OBJECT
public:
    static Shell& instance();

    WindowManager* windows = nullptr;      // null in --desktop only mode
    PanelManager* panels = nullptr;

    BarGeometry barGeometry() const { return m_bar; }
    void setBarGeometry(const BarGeometry& g);

    bool dnd() const { return m_dnd; }
    void setDnd(bool on) { if (on != m_dnd) { m_dnd = on; emit dndChanged(on); } }
    bool nightLight() const { return m_night; }
    void setNightLight(bool on) { if (on != m_night) { m_night = on; emit nightLightChanged(on); } }

    // Shortcut ids: launcher clipboard layout layout-show volume-up volume-down mute
    //               window-next window-prev show-desktop search
    void trigger(const QString& id) { emit shortcut(id); }
    void pinApp(const QString& desktopId) { emit pinAppRequested(desktopId); }
    // Pin with an edited command line; replaces an existing pin of the same application.
    void pinCommand(const QString& name, const QString& exec, const QString& icon, const QString& desktopId) {
        emit pinCommandRequested(name, exec, icon, desktopId);
    }

signals:
    void shortcut(const QString& id);
    void pinAppRequested(const QString& desktopId);
    void pinCommandRequested(const QString& name, const QString& exec, const QString& icon, const QString& desktopId);
    void dndChanged(bool on);
    void nightLightChanged(bool on);
    void barGeometryChanged();

private:
    Shell() = default;
    BarGeometry m_bar;
    bool m_dnd = false, m_night = false;
};
