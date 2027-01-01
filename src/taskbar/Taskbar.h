#pragma once
#include "core/Apps.h"
#include "core/WindowManager.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QToolButton>
#include <QWidget>

class Popup;
class Tray;
class QBoxLayout;
class QLabel;
class Taskbar;

// Flat round bar button. Draws its own hover background and running marker.
class BarButton : public QToolButton {
    Q_OBJECT
public:
    explicit BarButton(QWidget* parent = nullptr);
    bool dimmed = false;     // pinned but not running
    int windowCount = 0;
    bool focusedApp = false;
    bool flat = false;       // no pill behind it (inside the tray pill)
    QString key;             // task buttons: group key
signals:
    void rightClicked(const QPoint& globalPos);
    void middleClicked();
    void dragged(const QPoint& globalPos);
    void dragFinished();
    void hovered(bool entered);
    void dragHover(bool entered);      // files are being dragged over the button
    void filesDropped(const QStringList& files);
protected:
    void paintEvent(QPaintEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent*) override;
private:
    QPoint m_press;
    bool m_dragging = false;
};

class Taskbar : public QObject {
    Q_OBJECT
public:
    Taskbar();
    ~Taskbar() override;
    void showPanel(const QString& name);

private:
    friend class BarWindow;
    void preview(BarButton* button, const QString& key, bool entered);
    class Preview* m_preview = nullptr;
    void dragOverTask(BarButton* button, const QString& key, bool entered);
    void updateBattery();
    void clockMenu(const QPoint& pos);
    // "New style": a full-width bar with a centred dock and flat buttons.
    bool modern() const;
    int cellSize() const;
    int thickness() const;
    void arrangeBar();                       // widget order for the chosen style
    void settleBar();                        // keep the dock centred, repaint, move the blur
    QWidget *m_pill = nullptr, *m_control = nullptr, *m_side = nullptr, *m_find = nullptr, *m_keyboard = nullptr;
    class QSpacerItem *m_leftGap = nullptr, *m_rightGap = nullptr;
    bool m_settling = false;
    BarButton* m_battery = nullptr;
    class QTimer* m_dragFocus = nullptr;
    QString m_dragKey;
    struct Task {
        QString key;
        int pinned = -1;                 // index in m_pins
        QVector<WinInfo> windows;
    };

    void buildBar();
    void applyGeometry();
    void rebuildTasks();
    void onShortcut(const QString& id);
    void togglePanel(const QString& name, QWidget* anchor);
    Popup* panel(const QString& name);

    QVector<Task> tasks() const;
    void activateTask(const QString& key);
    void taskMenu(const QString& key, const QPoint& pos);
    void launchPin(int index, const QStringList& files = {});
    void reorder(const QString& key, const QPoint& globalPos);

    void loadState();
    void savePins();
    void pinDesktopId(const QString& desktopId);
    void pinTask(const Task& t);
    void pinFile(const QString& path);
    void editPin(int index);
    QString pinKey(const QJsonObject& pin) const;

    void barMenu(const QPoint& pos);
    void openSettings();
    void setAutoHidden(bool hidden);
    void showDesktop();
    void cycleWindows(bool reverse);      // Alt+Tab
    void cycleDesktops(bool reverse);     // Meta+Tab
    void updateClock();
    int setting(const char* name, int fallback) const { return m_settings.value(name).toInt(fallback); }
    void setSetting(const QString& name, const QJsonValue& v);

    QWidget* m_window = nullptr;         // the layer surface
    QWidget* m_bar = nullptr;            // painted bar inside it
    QBoxLayout* m_layout = nullptr;
    QWidget* m_taskArea = nullptr;
    QBoxLayout* m_taskLayout = nullptr;
    QToolButton* m_clock = nullptr;
    QWidget* m_overlay = nullptr;        // night light tint
    Tray* m_tray = nullptr;
    QBoxLayout* m_trayLayout = nullptr;
    BarButton* m_desk = nullptr;
    QObject* m_edgy = nullptr;
    QHash<QString, BarButton*> m_buttons;
    QHash<QString, Popup*> m_panels;
    QHash<QString, QString> m_keyCache;  // window id+appId -> group key (avoids /proc reads per event)
    QVector<BarButton*> m_fixed;
    QJsonArray m_pins;
    QStringList m_order;
    QJsonObject m_settings;
    QStringList m_restore;               // windows minimised by "show desktop"
    QString m_lastFocused;
    QStringList m_mru;                   // window ids, most recently used first
    class Switcher* m_switcher = nullptr;
    bool m_hidden = false;
};
