#pragma once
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
    virtual void toggleMaximize(const QString& id) { Q_UNUSED(id); }
    virtual void setReservation(const QString& edge, int size) { Q_UNUSED(edge); Q_UNUSED(size); }
signals:
    void changed();                                                        // list or state changed
    void shortcut(const QString& id);                                      // compositor-provided global shortcut
    void osd(const QString& icon, const QString& label, double level);     // GNOME volume/brightness OSD
protected:
    QVector<WinInfo> m_windows;
};
