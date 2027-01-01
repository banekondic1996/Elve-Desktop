#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVector>

struct WinInfo {
    QString id;
    QString title;
    QString appId;
    qint64 pid = 0;          // 0 when the compositor does not tell
    bool focused = false;
    bool minimized = false;
    bool maximized = false;
    bool fullscreen = false;
    bool elsewhere = false;  // on a virtual desktop other than the one shown
    QString desktop;         // that desktop's id; empty: on all of them
};

struct VirtualDesktop {
    QString id;
    QString name;
    bool current = false;
};

// Window list and control. One backend per compositor; the shell's own surfaces are never listed.
class WindowManager : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    static WindowManager* create(QObject* parent);    // picks wlroots / KWin / GNOME / X11
    virtual QString name() const = 0;
    virtual void start() = 0;
    bool replaceDesktop = false;       // take over from the desktop's own panel and wallpaper
    virtual void stop() {}
    const QVector<WinInfo>& windows() const { return m_windows; }
    virtual void activate(const QString& id) = 0;
    virtual void minimize(const QString& id) = 0;
    virtual void close(const QString& id) = 0;
    // Raise a window while files are dragged; choosing another one undoes the previous choice.
    void dragActivate(const QString& id) {
        auto find = [this](const QString& wanted) -> const WinInfo* {
            for (const WinInfo& w : std::as_const(m_windows))
                if (w.id == wanted) return &w;
            return nullptr;
        };
        if (!m_dragClock.isValid() || m_dragClock.elapsed() > 30000) {      // a new drag
            m_dragRaised.clear();
            m_dragOrigin.clear();
            for (const WinInfo& w : std::as_const(m_windows))
                if (w.focused) m_dragOrigin = w.id;
        }
        m_dragClock.restart();
        if (id == m_dragRaised) return;
        const bool wasMinimized = find(id) && find(id)->minimized;
        if (!m_dragRaised.isEmpty()) {
            if (m_dragMinimized) minimize(m_dragRaised);
            else if (find(m_dragOrigin) && m_dragOrigin != m_dragRaised && m_dragOrigin != id) activate(m_dragOrigin);
        }
        m_dragRaised = id;
        m_dragMinimized = wasMinimized;
        activate(id);
    }
    virtual void toggleMaximize(const QString& id) { Q_UNUSED(id); }
    // Virtual desktops; none listed where the compositor gives no control over them.
    virtual QVector<VirtualDesktop> desktops() { return {}; }
    virtual void switchDesktop(const QString& id) { Q_UNUSED(id); }
    virtual void addDesktop() {}
    virtual void removeDesktop(const QString& id) { Q_UNUSED(id); }
    virtual void setReservation(const QString& edge, int size) { Q_UNUSED(edge); Q_UNUSED(size); }
signals:
    void changed();                                                        // list or state changed
    void shortcut(const QString& id);                                      // compositor-provided global shortcut
    void osd(const QString& icon, const QString& label, double level);     // GNOME volume/brightness OSD
protected:
    QVector<WinInfo> m_windows;
private:
    QString m_dragOrigin, m_dragRaised;
    bool m_dragMinimized = false;
    QElapsedTimer m_dragClock;
};
