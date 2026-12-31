// Window management backends: wlroots protocol, GNOME extension (D-Bus), KWin script (D-Bus).
#include <QDBusMetaType>
#include <QDBusConnectionInterface>
#include <QTimer>
#include <QProcess>
#include "Backends.h"
#include "core/Config.h"
#include <QDBusArgument>
#include <QDBusServiceWatcher>
#include "wlr-foreign-toplevel-management-unstable-v1.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryFile>
#include <wayland-client.h>

// ── wlroots (labwc, sway, wayfire, Hyprland ...) ────────────────────────────
namespace {
using Handle = zwlr_foreign_toplevel_handle_v1;

struct Toplevel {
    WlrBackend* owner;
    Handle* handle;
    WinInfo info;
    WinInfo pending;
};
}

struct WlrBackend::Private {
    wl_registry* registry = nullptr;
    zwlr_foreign_toplevel_manager_v1* manager = nullptr;
    wl_seat* seat = nullptr;
    QVector<Toplevel*> items;
    int serial = 0;

    void publish(WlrBackend* q) {
        q->m_windows.clear();
        for (const Toplevel* t : items)
            if (!t->info.id.isEmpty()) q->m_windows << t->info;
        emit q->changed();
    }
    Toplevel* find(const QString& id) const {
        for (Toplevel* t : items)
            if (t->info.id == id) return t;
        return nullptr;
    }
};

static void tlTitle(void* d, Handle*, const char* s) { static_cast<Toplevel*>(d)->pending.title = QString::fromUtf8(s); }
static void tlAppId(void* d, Handle*, const char* s) { static_cast<Toplevel*>(d)->pending.appId = QString::fromUtf8(s); }
static void tlOutput(void*, Handle*, wl_output*) {}
static void tlParent(void*, Handle*, Handle*) {}
static void tlState(void* d, Handle*, wl_array* states) {
    auto* t = static_cast<Toplevel*>(d);
    t->pending.focused = t->pending.minimized = t->pending.maximized = t->pending.fullscreen = false;
    const uint32_t* s = static_cast<const uint32_t*>(states->data);
    for (size_t i = 0; i < states->size / sizeof(uint32_t); ++i) {
        if (s[i] == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) t->pending.focused = true;
        if (s[i] == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) t->pending.minimized = true;
        if (s[i] == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED) t->pending.maximized = true;
        if (s[i] == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN) t->pending.fullscreen = true;
    }
}
static void tlDone(void* d, Handle*) {
    auto* t = static_cast<Toplevel*>(d);
    t->info = t->pending;
    t->owner->d->publish(t->owner);
}
static void tlClosed(void* d, Handle* h) {
    auto* t = static_cast<Toplevel*>(d);
    WlrBackend* q = t->owner;
    q->d->items.removeOne(t);
    zwlr_foreign_toplevel_handle_v1_destroy(h);
    delete t;
    q->d->publish(q);
}
static const zwlr_foreign_toplevel_handle_v1_listener handleListener = {
    tlTitle, tlAppId, tlOutput, tlOutput, tlState, tlDone, tlClosed, tlParent};

static void mgrToplevel(void* d, zwlr_foreign_toplevel_manager_v1*, Handle* h) {
    auto* q = static_cast<WlrBackend*>(d);
    auto* t = new Toplevel{q, h, {}, {}};
    t->pending.id = QString::number(++q->d->serial);
    q->d->items << t;
    zwlr_foreign_toplevel_handle_v1_add_listener(h, &handleListener, t);
}
static void mgrFinished(void*, zwlr_foreign_toplevel_manager_v1*) {}
static const zwlr_foreign_toplevel_manager_v1_listener managerListener = {mgrToplevel, mgrFinished};

static void regGlobal(void* d, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
    auto* q = static_cast<WlrBackend*>(d);
    if (qstrcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0 && !q->d->manager) {
        q->d->manager = static_cast<zwlr_foreign_toplevel_manager_v1*>(
            wl_registry_bind(r, name, &zwlr_foreign_toplevel_manager_v1_interface, qMin(version, 3u)));
        zwlr_foreign_toplevel_manager_v1_add_listener(q->d->manager, &managerListener, q);
    }
}
static void regRemove(void*, wl_registry*, uint32_t) {}
static const wl_registry_listener registryListener = {regGlobal, regRemove};

WlrBackend::WlrBackend(QObject* parent) : WindowManager(parent), d(new Private) {}
WlrBackend::~WlrBackend() { qDeleteAll(d->items); delete d; }

void WlrBackend::start() {
    auto* app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (!app) return;
    d->seat = app->seat();
    d->registry = wl_display_get_registry(app->display());
    wl_registry_add_listener(d->registry, &registryListener, this);
    wl_display_roundtrip(app->display());
    if (!d->manager) qWarning("compositor has no wlr-foreign-toplevel-management: no window list");
    wl_display_roundtrip(app->display());
}

static void flush() {
    if (auto* app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>()) wl_display_flush(app->display());
}
void WlrBackend::activate(const QString& id) {
    if (Toplevel* t = d->find(id)) {
        zwlr_foreign_toplevel_handle_v1_unset_minimized(t->handle);
        if (d->seat) zwlr_foreign_toplevel_handle_v1_activate(t->handle, d->seat);
        flush();
    }
}
void WlrBackend::minimize(const QString& id) {
    if (Toplevel* t = d->find(id)) { zwlr_foreign_toplevel_handle_v1_set_minimized(t->handle); flush(); }
}
void WlrBackend::close(const QString& id) {
    if (Toplevel* t = d->find(id)) { zwlr_foreign_toplevel_handle_v1_close(t->handle); flush(); }
}
void WlrBackend::toggleMaximize(const QString& id) {
    if (Toplevel* t = d->find(id)) {
        if (t->info.maximized) zwlr_foreign_toplevel_handle_v1_unset_maximized(t->handle);
        else zwlr_foreign_toplevel_handle_v1_set_maximized(t->handle);
        flush();
    }
}

// ── GNOME: the elve-shell@elve extension ────────────────────────────────────
static const QString kGnome = "org.elve.Shell", kGnomePath = "/org/elve/Shell";

static QDBusPendingCall gnomeCall(const QString& method, const QVariantList& args = {}) {
    QDBusMessage m = QDBusMessage::createMethodCall(kGnome, kGnomePath, kGnome, method);
    m.setArguments(args);
    return QDBusConnection::sessionBus().asyncCall(m);
}

void GnomeBackend::start() {
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(kGnome, kGnomePath, kGnome, "WindowsChanged", this, SLOT(refresh()));
    bus.connect(kGnome, kGnomePath, kGnome, "Shortcut", this, SIGNAL(shortcut(QString)));
    bus.connect(kGnome, kGnomePath, kGnome, "Osd", this, SIGNAL(osd(QString,QString,double)));
    auto* w = new QDBusPendingCallWatcher(gnomeCall("Attach"), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* c) {
        if (c->isError())
            qWarning("GNOME extension not reachable (gnome-extensions enable elve-shell@elve, then log in again): %s",
                     qPrintable(c->error().message()));
        else refresh();
        c->deleteLater();
    });
}

void GnomeBackend::refresh() {
    auto* w = new QDBusPendingCallWatcher(gnomeCall("GetWindows"), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* c) {
        QDBusPendingReply<QString> reply = *c;
        c->deleteLater();
        if (reply.isError()) return;
        m_windows.clear();
        const auto list = QJsonDocument::fromJson(reply.value().toUtf8()).object().value("windows").toArray();
        for (const auto& v : list) {
            const QJsonObject o = v.toObject();
            WinInfo i;
            i.id = o["id"].toString();
            i.title = o["title"].toString();
            i.appId = o["app_id"].toString();
            i.pid = o["pid"].toInteger();
            if (i.pid == QCoreApplication::applicationPid()) continue;
            i.focused = o["focused"].toBool();
            i.minimized = o["minimized"].toBool();
            i.maximized = o["maximized"].toBool();
            i.fullscreen = o["fullscreen"].toBool();
            m_windows << i;
        }
        emit changed();
    });
}
void GnomeBackend::activate(const QString& id) { gnomeCall("Activate", {id}); }
void GnomeBackend::minimize(const QString& id) { gnomeCall("Minimize", {id}); }
void GnomeBackend::close(const QString& id) { gnomeCall("Close", {id}); }
void GnomeBackend::toggleMaximize(const QString& id) { gnomeCall("ToggleMaximize", {id}); }
void GnomeBackend::setReservation(const QString& edge, int size) { gnomeCall("SetReservation", {edge, size}); }

// ── KWin ────────────────────────────────────────────────────────────────────
// KWin only lets scripts see and change windows, so a resident script reports them over D-Bus
// and each action is a one-shot script.
static const char* kKWinScript = R"JS(
var S='org.elve.KWin', P='/KWin';
function data(w){return JSON.stringify({id:String(w.internalId),title:w.caption,
  appId:w.desktopFileName||w.resourceClass||w.resourceName,pid:w.pid,focused:w.active,
  minimized:w.minimized,fullscreen:w.fullScreen});}
function ok(w){return w&&w.managed&&(w.normalWindow||w.dialog)&&!w.skipTaskbar&&w.pid!==SELF;}
function update(w){if(ok(w))callDBus(S,P,S,'Update',data(w));}
function hook(w){
  if(w.pid===SELF)return;
  ['captionChanged','minimizedChanged','fullScreenChanged','activeChanged','skipTaskbarChanged',
   'desktopFileNameChanged','windowClassChanged'].forEach(function(s){if(w[s])w[s].connect(function(){update(w);});});
  update(w);
}
callDBus(S,P,S,'Reset');
workspace.windowList().forEach(hook);
workspace.windowAdded.connect(hook);
workspace.windowRemoved.connect(function(w){callDBus(S,P,S,'Remove',String(w.internalId));});
[['launcher',''],['search',''],['clipboard','Meta+V'],['window-next','Alt+Tab'],['window-prev','Alt+Shift+Tab']].forEach(function(k){
  registerShortcut('Elve '+k[0],'Elve shell: '+k[0],k[1],function(){callDBus(S,P,S,'Hotkey',k[0]);});});
)JS";

static QDBusPendingCall scripting(const QString& method, const QVariantList& args = {}) {
    QDBusMessage m = QDBusMessage::createMethodCall("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", method);
    m.setArguments(args);
    return QDBusConnection::sessionBus().asyncCall(m);
}

void KWinBackend::runScript(const QString& code, const QString& name) {
    auto* file = new QTemporaryFile(QDir::tempPath() + "/elve-kwin-XXXXXX.js", this);
    if (!file->open()) { delete file; return; }
    file->write(code.toUtf8());
    file->flush();
    scripting("unloadScript", {name});
    scripting("loadScript", {file->fileName(), name});
    scripting("start");
    // KWin reads and runs the script after start() has returned: keep the file for a while.
    QTimer::singleShot(3000, file, &QObject::deleteLater);
}

static QDBusMessage accel(const QString& method, const QVariantList& args) {
    QDBusMessage m = QDBusMessage::createMethodCall("org.kde.kglobalaccel", "/kglobalaccel", "org.kde.KGlobalAccel", method);
    m.setArguments(args);
    return QDBusConnection::sessionBus().call(m, QDBus::Block, 2000);
}

static void setKeys(const QStringList& action, const QList<int>& keys) {
    accel("setForeignShortcut", {action, QVariant::fromValue(keys)});
}

static QStringList ourAction(const QString& id) { return {"kwin", "Elve " + id, "KWin", "Elve shell: " + id}; }

// Meta and Meta+V normally belong to Plasma's launcher and clipboard. Borrow them while we run;
// kglobalaccel remembers this on disk, so the previous owners are written down too.
void KWinBackend::borrowKey(int key, const QString& id) {
    const QStringList owner = accel("action", {key}).arguments().value(0).toStringList();
    if (owner.size() == 4 && !owner[1].isEmpty() && owner[1] != ourAction(id)[1]) {
        const QDBusMessage reply = accel("shortcut", {owner});
        const QList<int> keys = qdbus_cast<QList<int>>(reply.arguments().value(0));
        QJsonArray list, rest;
        QList<int> others;
        for (int k : keys) { list.append(k); if (k != key) others.append(k); }
        for (const QJsonValue& v : std::as_const(m_borrowed))
            if (v["key"].toInt() != key) rest.append(v);
        rest.append(QJsonObject{{"key", key}, {"owner", QJsonArray::fromStringList(owner)}, {"keys", list}});
        m_borrowed = rest;
        Config::write("borrowed_keys.json", m_borrowed);
        setKeys(owner, others);
    }
    setKeys(ourAction(id), {key});
}

void KWinBackend::borrowKeys() {
    m_borrowed = Config::readArray("borrowed_keys.json");
    borrowKey(int(Qt::Key_Meta), "launcher");
    borrowKey(QKeyCombination(Qt::MetaModifier, Qt::Key_V).toCombined(), "clipboard");
    borrowKey(QKeyCombination(Qt::MetaModifier, Qt::Key_F).toCombined(), "search");
}

void KWinBackend::returnKeys() {
    if (m_borrowed.isEmpty()) return;
    setKeys(ourAction("launcher"), {});
    setKeys(ourAction("clipboard"), {});
    setKeys(ourAction("search"), {});
    for (const QJsonValue& v : std::as_const(m_borrowed)) {
        QStringList owner;
        for (const QJsonValue& part : v["owner"].toArray()) owner << part.toString();
        QList<int> keys;
        for (const QJsonValue& k : v["keys"].toArray()) keys << k.toInt();
        setKeys(owner, keys);
    }
    m_borrowed = {};
    QFile::remove(Config::path("borrowed_keys.json"));
}

static void startPlasmaShell() {
    if (QProcess::execute("systemctl", {"--user", "start", "plasma-plasmashell.service"}) != 0)
        QProcess::startDetached("plasmashell", {});
}

void KWinBackend::quitPlasma() {
    if (!m_plasmaWatch || !QDBusConnection::sessionBus().interface()->isServiceRegistered("org.kde.plasmashell")) return;
    m_stoppedPlasma = true;
    // What kquitapp6 does; systemd does not restart a clean exit.
    QDBusConnection::sessionBus().call(QDBusMessage::createMethodCall(
                                           "org.kde.plasmashell", "/MainApplication", "org.qtproject.Qt.QCoreApplication", "quit"),
                                       QDBus::NoBlock);
}

void KWinBackend::start() {
    // The old shell replaced Plasma's panel, desktop, notifications and clipboard applet.
    // Plasma may also turn up after us (we started early at login, or it was still restarting),
    // which would leave its panel behind ours. So watch for it, not only look once.
    if (replaceDesktop) {
        m_plasmaWatch = new QDBusServiceWatcher("org.kde.plasmashell", QDBusConnection::sessionBus(),
                                                QDBusServiceWatcher::WatchForRegistration, this);
        connect(m_plasmaWatch, &QDBusServiceWatcher::serviceRegistered, this, [this] {
            // It takes the name before it can answer: ask once it is up, and again if it stayed.
            for (int delay : {1000, 4000, 12000}) QTimer::singleShot(delay, this, [this] { quitPlasma(); });
        });
        quitPlasma();
        for (int delay : {4000, 12000}) QTimer::singleShot(delay, this, [this] { quitPlasma(); });
    }
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.registerObject("/KWin", this, QDBusConnection::ExportScriptableSlots);
    bus.registerService("org.elve.KWin");
    runScript(QString(kKWinScript).replace("SELF", QString::number(QCoreApplication::applicationPid())), "elveShell");
    // After the script has registered its action, and after plasmashell let go of its keys.
    QTimer::singleShot(2500, this, [this] { borrowKeys(); });
}

void KWinBackend::stop() {
    delete m_plasmaWatch;                 // we are about to bring Plasma back ourselves
    m_plasmaWatch = nullptr;
    scripting("unloadScript", {"elveShell"});
    returnKeys();
    if (m_stoppedPlasma) startPlasmaShell();
}

void KWinBackend::action(const QString& id, const QString& code) {
    if (id.contains('"') || id.contains('\\')) return;
    const QString name = QString("elveAction%1").arg(++m_seq);
    runScript(QString("workspace.windowList().forEach(function(w){if(String(w.internalId)===\"%1\"){%2}});").arg(id, code), name);
    QTimer::singleShot(2000, this, [name] { scripting("unloadScript", {name}); });
}
void KWinBackend::activate(const QString& id) { action(id, "w.minimized=false;workspace.activeWindow=w;workspace.raiseWindow(w);"); }
void KWinBackend::minimize(const QString& id) { action(id, "w.minimized=true;"); }
void KWinBackend::close(const QString& id) { action(id, "w.closeWindow();"); }
void KWinBackend::toggleMaximize(const QString& id) {
    action(id, "var a=workspace.clientArea(KWin.MaximizeArea,w);var m=w.frameGeometry.width>=a.width&&w.frameGeometry.height>=a.height;w.setMaximize(!m,!m);");
}

void KWinBackend::Reset() { m_windows.clear(); emit changed(); }
void KWinBackend::Update(const QString& json) {
    const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
    WinInfo i;
    i.id = o["id"].toString();
    if (i.id.isEmpty()) return;
    i.title = o["title"].toString();
    i.appId = o["appId"].toString();
    i.pid = o["pid"].toInteger();
    i.focused = o["focused"].toBool();
    i.minimized = o["minimized"].toBool();
    i.fullscreen = o["fullscreen"].toBool();
    bool found = false;
    for (auto& w : m_windows) {
        if (i.focused) w.focused = false;
        if (w.id == i.id) { w = i; found = true; }
    }
    if (!found) m_windows << i;
    emit changed();
}
void KWinBackend::Remove(const QString& id) {
    m_windows.removeIf([&](const WinInfo& w) { return w.id == id; });
    emit changed();
}
void KWinBackend::Hotkey(const QString& id) { emit shortcut(id); }

WindowManager* WindowManager::create(QObject* parent) {
    const QByteArray forced = qgetenv("ELVE_COMPOSITOR");
    const QByteArray desktop = qgetenv("XDG_CURRENT_DESKTOP").toLower();
    if (forced == "mutter" || (forced.isEmpty() && desktop.contains("gnome"))) return new GnomeBackend(parent);
    if (forced == "kwin" || (forced.isEmpty() && desktop.contains("kde"))) return new KWinBackend(parent);
    return new WlrBackend(parent);
}
