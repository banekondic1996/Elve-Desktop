#pragma once
#include <QDBusContext>
#include <QHash>
#include <QStringList>
#include <QWidget>

// Opens a bar button's menu beside the bar rather than over it.
void popupBesideBar(class QMenu* menu, QWidget* button);

class BarButton;
class QBoxLayout;

// StatusNotifierItem host and, when nobody else is, the watcher.
class Tray : public QWidget, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")
    Q_PROPERTY(QStringList RegisteredStatusNotifierItems READ items)
    Q_PROPERTY(bool IsStatusNotifierHostRegistered READ hostRegistered)
    Q_PROPERTY(int ProtocolVersion READ protocolVersion)
public:
    explicit Tray(QWidget* parent = nullptr);
    void setLayoutDirection_(bool vertical, int iconSize);
    BarButton* overflowButton() const { return m_chevron; }    // the bar places it before the network icon
    QStringList items() const { return m_items.keys(); }
    bool hostRegistered() const { return true; }
    int protocolVersion() const { return 0; }

public slots:
    Q_SCRIPTABLE void RegisterStatusNotifierItem(const QString& service);
    Q_SCRIPTABLE void RegisterStatusNotifierHost(const QString&) {}

signals:
    Q_SCRIPTABLE void StatusNotifierItemRegistered(const QString& item);
    Q_SCRIPTABLE void StatusNotifierItemUnregistered(const QString& item);
    Q_SCRIPTABLE void StatusNotifierHostRegistered();

private slots:
    void onItemChanged();
    void onWatcherItem(const QString& item);
    void onWatcherItemGone(const QString& item);
    void onOwnerChanged(const QString& name, const QString& oldOwner, const QString& newOwner);

private:
    struct Item { QString service, path, menu; BarButton* button = nullptr; bool isMenu = false; };
    void add(const QString& id);
    void remove(const QString& id);
    void refresh(const QString& id);
    void showMenu(const QString& id, const QPoint& pos, class QMenu* over = nullptr);
    void arrange();
    void showOverflow();

    QHash<QString, Item> m_items;
    QStringList m_hidden;
    QBoxLayout* m_layout;
    BarButton* m_chevron;
    int m_iconSize = 20;
    bool m_watcher = false;
};
