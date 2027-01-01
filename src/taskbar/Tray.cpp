#include <QApplication>
#include <QWindow>
#include <QPointer>
#include "core/Shell.h"
#include "core/Popup.h"
#include "Tray.h"
#include "Taskbar.h"
#include "core/Apps.h"
#include "core/Config.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>

#include <QBoxLayout>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDBusVariant>
#include <QGridLayout>
#include <QTimer>
#include <QWidgetAction>
#include <QMenu>
#include <QPainter>
#include <QtEndian>

static const QString kWatcher = "org.kde.StatusNotifierWatcher", kWatcherPath = "/StatusNotifierWatcher",
                     kItem = "org.kde.StatusNotifierItem", kMenu = "com.canonical.dbusmenu",
                     kProps = "org.freedesktop.DBus.Properties";

static QDBusConnection bus() { return QDBusConnection::sessionBus(); }

template <class F> static void call(QObject* ctx, const QDBusMessage& m, F done) {
    auto* w = new QDBusPendingCallWatcher(bus().asyncCall(m, 3000), ctx);
    QObject::connect(w, &QDBusPendingCallWatcher::finished, ctx, [done](QDBusPendingCallWatcher* c) {
        c->deleteLater();
        if (!c->isError()) done(c->reply());
    });
}

void popupBesideBar(QMenu* menu, QWidget* button) {
    // A layer surface does not know where it is on screen, so say it in xdg_positioner terms:
    // Qt's Wayland plugin reads these window properties.
    const QString pos = qApp->property("elveBar").toString();
    const Qt::Edge edge = pos == "top" ? Qt::BottomEdge : pos == "left" ? Qt::RightEdge
                        : pos == "right" ? Qt::LeftEdge : Qt::TopEdge;
    QWidget* bar = button->window();
    const QPoint at = button->mapTo(bar, QPoint());
    const QRect anchor = pos == "left" || pos == "right" ? QRect(0, at.y(), bar->width(), button->height())
                                                         : QRect(at.x(), 0, button->width(), bar->height());
    // The menu must have no parent widget here. Creating the window of a child of the Tray also turns
    // the Tray and its parents into native subsurfaces, which wrecks the bar at fractional scaling.
    Q_ASSERT(!menu->parentWidget());
    menu->ensurePolished();   // alpha channel must be chosen before the window exists
    menu->winId();
    QWindow* w = menu->windowHandle();
    w->setTransientParent(bar->windowHandle());
    w->setProperty("_q_waylandPopupAnchorRect", anchor);
    w->setProperty("_q_waylandPopupAnchor", QVariant::fromValue(Qt::Edges(edge)));
    w->setProperty("_q_waylandPopupGravity", QVariant::fromValue(Qt::Edges(edge)));
    w->setProperty("_q_waylandPopupConstraintAdjustment", 3u);       // slide along both axes
    menu->popup(button->mapToGlobal(QPoint()));
}

Tray::Tray(QWidget* parent) : QWidget(parent) {
    m_layout = new QBoxLayout(QBoxLayout::LeftToRight, this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(2);
    m_chevron = new BarButton(this);
    m_chevron->flat = true;
    m_chevron->setText("‹");
    m_chevron->setToolTip("Hidden tray icons");
    m_chevron->hide();
    connect(m_chevron, &BarButton::clicked, this, [this] { showOverflow(); });
    for (const auto& v : Config::readObject("tray_visibility.json")["hidden"].toArray()) m_hidden << v.toString();

    bus().connect("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged",
                  this, SLOT(onOwnerChanged(QString,QString,QString)));
    bus().registerService("org.kde.StatusNotifierHost-" + QString::number(QCoreApplication::applicationPid()));
    bus().registerObject(kWatcherPath, this, QDBusConnection::ExportScriptableSlots
                         | QDBusConnection::ExportScriptableSignals | QDBusConnection::ExportAllProperties);
    m_watcher = bus().registerService(kWatcher);
    if (!m_watcher) {          // someone else watches (KDE kded, a GNOME extension): be only a host
        bus().connect(kWatcher, kWatcherPath, kWatcher, "StatusNotifierItemRegistered", this, SLOT(onWatcherItem(QString)));
        bus().connect(kWatcher, kWatcherPath, kWatcher, "StatusNotifierItemUnregistered", this, SLOT(onWatcherItemGone(QString)));
        QDBusMessage reg = QDBusMessage::createMethodCall(kWatcher, kWatcherPath, kWatcher, "RegisterStatusNotifierHost");
        reg << "org.kde.StatusNotifierHost-" + QString::number(QCoreApplication::applicationPid());
        bus().asyncCall(reg);
        QDBusMessage get = QDBusMessage::createMethodCall(kWatcher, kWatcherPath, kProps, "Get");
        get << kWatcher << "RegisteredStatusNotifierItems";
        call(this, get, [this](const QDBusMessage& r) {
            for (const QString& s : r.arguments().value(0).value<QDBusVariant>().variant().toStringList()) add(s);
        });
    }
}

void Tray::RegisterStatusNotifierItem(const QString& service) {
    const QString sender = calledFromDBus() ? message().service() : service;
    add(service.startsWith('/') ? sender + service : service + "/StatusNotifierItem");
}

void Tray::onWatcherItem(const QString& item) { add(item); }
void Tray::onWatcherItemGone(const QString& item) { remove(item.contains('/') ? item : item + "/StatusNotifierItem"); }

void Tray::onOwnerChanged(const QString& name, const QString&, const QString& newOwner) {
    if (!newOwner.isEmpty()) return;
    for (const QString& id : m_items.keys())
        if (m_items[id].service == name) remove(id);
}

void Tray::add(const QString& raw) {
    const QString id = raw.contains('/') ? raw : raw + "/StatusNotifierItem";
    if (m_items.contains(id)) return;
    Item item;
    item.service = id.section('/', 0, 0);
    item.path = id.mid(item.service.size());
    item.button = new BarButton(this);
    item.button->flat = true;                 // no circle, only a hover highlight
    item.button->setIcon(AppDb::icon(QString()));
    m_items.insert(id, item);
    m_layout->addWidget(item.button);

    auto send = [this, id](const QString& method) {
        if (!m_items.contains(id)) return;
        const Item& it = m_items[id];
        const QPoint p = it.button->mapToGlobal(it.button->rect().center());
        QDBusMessage m = QDBusMessage::createMethodCall(it.service, it.path, kItem, method);
        m << p.x() << p.y();
        bus().asyncCall(m);
    };
    connect(item.button, &BarButton::clicked, this, [this, id, send] {
        Shell::instance().panels->closeAll();
        if (!m_items.contains(id)) return;
        if (m_items[id].isMenu) showMenu(id, m_items[id].button->mapToGlobal(QPoint()));
        else send("Activate");
    });
    connect(item.button, &BarButton::middleClicked, this, [send] { send("SecondaryActivate"); });
    connect(item.button, &BarButton::rightClicked, this, [this, id](const QPoint& p) { showMenu(id, p); });

    for (const char* sig : {"NewIcon", "NewStatus", "NewTitle", "NewToolTip", "NewAttentionIcon"})
        bus().connect(item.service, item.path, kItem, sig, this, SLOT(onItemChanged()));
    refresh(id);
    if (m_watcher) emit StatusNotifierItemRegistered(id);
    arrange();
}

void Tray::remove(const QString& id) {
    if (!m_items.contains(id)) return;
    const Item item = m_items.take(id);
    item.button->hide();
    item.button->deleteLater();
    if (m_watcher) emit StatusNotifierItemUnregistered(id);
    arrange();
}

void Tray::onItemChanged() {
    // message().service() is the unique name, so match on the object path too.
    for (const QString& id : m_items.keys())
        if (!calledFromDBus() || m_items[id].path == message().path()) refresh(id);
}

static QIcon pixmapIcon(const QVariant& value) {
    QIcon icon;
    const QDBusArgument a = value.value<QDBusArgument>();
    if (a.currentType() != QDBusArgument::ArrayType) return icon;
    a.beginArray();
    while (!a.atEnd()) {
        int w = 0, h = 0;
        QByteArray data;
        a.beginStructure();
        a >> w >> h >> data;
        a.endStructure();
        if (w <= 0 || h <= 0 || w > 512 || h > 512 || data.size() < qsizetype(w) * h * 4) continue;
        QImage img(w, h, QImage::Format_ARGB32);
        for (int y = 0; y < h; ++y)
            qFromBigEndian<quint32>(data.constData() + qsizetype(y) * w * 4, w, img.scanLine(y));
        icon.addPixmap(QPixmap::fromImage(img));
    }
    a.endArray();
    return icon;
}

void Tray::refresh(const QString& id) {
    if (!m_items.contains(id)) return;
    QDBusMessage m = QDBusMessage::createMethodCall(m_items[id].service, m_items[id].path, kProps, "GetAll");
    m << kItem;
    call(this, m, [this, id](const QDBusMessage& r) {
        if (!m_items.contains(id)) return;
        const QVariantMap p = qdbus_cast<QVariantMap>(r.arguments().value(0).value<QDBusArgument>());
        Item& item = m_items[id];
        item.menu = p.value("Menu").value<QDBusObjectPath>().path();
        item.isMenu = p.value("ItemIsMenu").toBool();
        const bool attention = p.value("Status").toString() == "NeedsAttention";
        QString name = p.value(attention ? "AttentionIconName" : "IconName").toString();
        const QString themePath = p.value("IconThemePath").toString();
        QIcon icon;
        if (!name.isEmpty() && !themePath.isEmpty())
            for (const char* ext : {".png", ".svg"})
                if (QFile::exists(themePath + '/' + name + ext)) icon = QIcon(themePath + '/' + name + ext);
        if (icon.isNull() && !name.isEmpty() && (name.startsWith('/') || QIcon::hasThemeIcon(name))) icon = AppDb::icon(name);
        if (icon.isNull()) icon = pixmapIcon(p.value(attention ? "AttentionIconPixmap" : "IconPixmap"));
        if (icon.isNull()) icon = AppDb::icon(name);
        QString title = p.value("Title").toString();
        if (title.isEmpty()) title = p.value("Id").toString();
        item.button->setIcon(icon);
        item.button->setToolTip(title);
        item.button->key = p.value("Id").toString();
        arrange();
    });
}

// The hidden icons as a small grid; the name shows as a tooltip.
void Tray::showOverflow() {
    Shell::instance().panels->closeAll();
    auto* menu = new QMenu;                // no parent: see popupBesideBar
    menu->setAttribute(Qt::WA_DeleteOnClose);
    auto* holder = new QWidget;
    auto* grid = new QGridLayout(holder);
    const int pad = qMax(8, m_iconSize / 2);
    grid->setContentsMargins(pad, pad - 4, pad, pad - 4);
    grid->setSpacing(qMax(6, m_iconSize / 3));
    int n = 0;
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        if (!m_hidden.contains(it->button->key)) continue;
        const QString id = it.key();
        auto* b = new BarButton(holder);
        b->flat = true;
        b->setIcon(it->button->icon());
        b->setToolTip(it->button->toolTip());
        b->setFixedSize(m_iconSize + 12, m_iconSize + 12);
        b->setIconSize({m_iconSize, m_iconSize});
        connect(b, &BarButton::clicked, this, [this, menu, id] {
            menu->close();
            if (m_items.contains(id)) m_items[id].button->click();
        });
        connect(b, &BarButton::rightClicked, this, [this, menu, id](const QPoint& p) {
            showMenu(id, p, menu);               // opens on top; the overflow stays
        });
        grid->addWidget(b, n / 4, n % 4);
        ++n;
    }
    auto* action = new QWidgetAction(menu);
    action->setDefaultWidget(holder);
    menu->addAction(action);
    popupBesideBar(menu, m_chevron);
}

void Tray::arrange() {
    bool anyHidden = false;
    for (const Item& it : m_items) {
        const bool hidden = !it.button->key.isEmpty() && m_hidden.contains(it.button->key);
        anyHidden |= hidden;
        it.button->setVisible(!hidden);
        it.button->setFixedSize(m_iconSize + 8, m_iconSize + 8);
        it.button->setIconSize({m_iconSize, m_iconSize});
    }
    m_chevron->setFixedSize(m_iconSize, m_iconSize + 8);
    m_chevron->setVisible(anyHidden);
}

void Tray::setLayoutDirection_(bool vertical, int iconSize) {
    m_layout->setDirection(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    m_iconSize = iconSize;
    arrange();
}

// One (id, properties, children) node of com.canonical.dbusmenu.
static void fillMenu(QMenu* menu, const QDBusArgument& node, const QString& service, const QString& path) {
    node.beginStructure();
    int id = 0;
    QVariantMap props;
    node >> id >> props;
    node.beginArray();
    while (!node.atEnd()) {
        QDBusVariant child;
        node >> child;
        const QDBusArgument c = child.variant().value<QDBusArgument>();
        // Read the header from a copy, then recurse on the whole node.
        const QDBusArgument copy = c;
        int cid = 0;
        QVariantMap cp;
        c.beginStructure();
        c >> cid >> cp;
        c.beginArray();
        QList<QDBusVariant> kids;
        while (!c.atEnd()) { QDBusVariant k; c >> k; kids << k; }
        c.endArray();
        c.endStructure();
        if (!cp.value("visible", true).toBool()) continue;
        if (cp.value("type").toString() == "separator") { menu->addSeparator(); continue; }
        QString label = cp.value("label").toString();
        label.replace("__", "\x01").replace('_', '&').replace('\x01', '_');
        if (cp.value("children-display").toString() == "submenu") {
            QMenu* sub = menu->addMenu(label);
            const QList<QDBusVariant> list = kids;
            for (const QDBusVariant& k : list) {
                const QDBusArgument ka = k.variant().value<QDBusArgument>();
                int kid = 0;
                QVariantMap kp;
                ka.beginStructure();
                ka >> kid >> kp;
                ka.beginArray();
                while (!ka.atEnd()) { QDBusVariant skip; ka >> skip; }
                ka.endArray();
                ka.endStructure();
                if (!kp.value("visible", true).toBool()) continue;
                if (kp.value("type").toString() == "separator") { sub->addSeparator(); continue; }
                QString kl = kp.value("label").toString();
                QAction* act = sub->addAction(kl.remove('_'));
                act->setEnabled(kp.value("enabled", true).toBool());
                if (kp.contains("toggle-type")) { sub->setProperty("checks", true); act->setCheckable(true); act->setChecked(kp.value("toggle-state").toInt() == 1); }
                act->setData(kid);
            }
            continue;
        }
        QAction* act = menu->addAction(label);
        act->setEnabled(cp.value("enabled", true).toBool());
        if (cp.contains("toggle-type")) { menu->setProperty("checks", true); act->setCheckable(true); act->setChecked(cp.value("toggle-state").toInt() == 1); }
        if (const QByteArray png = cp.value("icon-data").toByteArray(); !png.isEmpty()) {
            QPixmap pm;
            if (pm.loadFromData(png)) act->setIcon(pm);
        }
        act->setData(cid);
    }
    node.endArray();
    node.endStructure();
    Q_UNUSED(service) Q_UNUSED(path)
}

// A menu opened from the overflow is its child popup, so both stay up.
static void popupOver(QMenu* menu, QMenu* over, const QPoint& pos) {
    if (over) {
        menu->ensurePolished();   // alpha channel must be chosen before the window exists
        menu->winId();                                   // safe: none of these have a parent widget
        menu->windowHandle()->setTransientParent(over->windowHandle());
        QObject::connect(over, &QMenu::aboutToHide, menu, &QMenu::close);
        QObject::connect(menu, &QMenu::triggered, over, &QMenu::close);
    }
    menu->popup(over ? over->mapToGlobal(QPoint(over->width() + 4, 0)) : pos);    // beside it, not over it
}

void Tray::showMenu(const QString& id, const QPoint& pos, QMenu* over) {
    if (!m_items.contains(id)) return;
    const Item item = m_items[id];
    auto hideEntry = [this, id](QMenu* menu) {
        menu->addSeparator();
        if (!m_items.contains(id)) return;
        const bool hidden = m_hidden.contains(m_items[id].button->key);
        menu->addAction(hidden ? "Show on taskbar" : "Hide from taskbar", this, [this, id, hidden] {
            if (!m_items.contains(id)) return;
            if (hidden) m_hidden.removeAll(m_items[id].button->key);
            else m_hidden << m_items[id].button->key;
            Config::write("tray_visibility.json", QJsonObject{{"hidden", QJsonArray::fromStringList(m_hidden)}});
            arrange();
        });
    };
    if (item.menu.isEmpty() || item.menu == "/") {
        auto* menu = new QMenu;
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->addAction("Open menu", this, [item, pos] {
            QDBusMessage m = QDBusMessage::createMethodCall(item.service, item.path, kItem, "ContextMenu");
            m << pos.x() << pos.y();
            bus().asyncCall(m);
        });
        hideEntry(menu);
        popupOver(menu, over, pos);
        return;
    }
    QDBusMessage about = QDBusMessage::createMethodCall(item.service, item.menu, kMenu, "AboutToShow");
    about << 0;
    bus().asyncCall(about);
    QDBusMessage m = QDBusMessage::createMethodCall(item.service, item.menu, kMenu, "GetLayout");
    m << 0 << -1 << QStringList();
    call(this, m, [this, item, pos, hideEntry, guard = QPointer<QMenu>(over)](const QDBusMessage& r) {
        auto* menu = new QMenu;
        menu->setAttribute(Qt::WA_DeleteOnClose);
        fillMenu(menu, r.arguments().value(1).value<QDBusArgument>(), item.service, item.menu);
        connect(menu, &QMenu::triggered, this, [item](QAction* a) {
            if (!a->data().isValid()) return;
            QDBusMessage ev = QDBusMessage::createMethodCall(item.service, item.menu, kMenu, "Event");
            ev << a->data().toInt() << "clicked" << QVariant::fromValue(QDBusVariant(QString())) << uint(0);
            bus().asyncCall(ev);
        });
        hideEntry(menu);
        popupOver(menu, guard, pos);
    });
}
