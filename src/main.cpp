#include <QEvent>
#include <QMenu>
#include "Modules.h"
#include "core/Config.h"
#include "core/Popup.h"
#include "core/Shell.h"
#include "core/Theme.h"
#include "core/WindowManager.h"
#include "taskbar/Taskbar.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QIcon>
#include <QLockFile>
#include <QSocketNotifier>
#include <QStyleFactory>
#include <QTimer>
#include <csignal>
#include <cstdio>
#include <malloc.h>
#include <sys/socket.h>
#include <unistd.h>

// org.elve.Taskbar (and org.elve.Shell when the GNOME extension does not own it).
class TriggerService : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.elve.Shell")
public slots:
    Q_SCRIPTABLE void Trigger(const QString& id) { Shell::instance().trigger(id); }
};

static int sigFd[2];
static void onSignal(int) { char c = 1; if (::write(sigFd[0], &c, 1) < 0) _exit(1); }

static int sendCtl(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (argc < 3) { std::fprintf(stderr, "usage: elve-shell ctl <id>\n"); return 2; }
    for (const char* service : {"org.elve.Taskbar", "org.elve.Shell"}) {
        QDBusMessage m = QDBusMessage::createMethodCall(service, "/org/elve/Shell", "org.elve.Shell", "Trigger");
        m << QString::fromLocal8Bit(argv[2]);
        if (QDBusConnection::sessionBus().call(m).type() != QDBusMessage::ErrorMessage) return 0;
    }
    std::fprintf(stderr, "elve-shell is not running\n");
    return 1;
}

// Menus have rounded corners; without an alpha channel the square behind them shows.
class RoundMenus : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() == QEvent::Polish)
            if (auto* menu = qobject_cast<QMenu*>(o)) menu->setAttribute(Qt::WA_TranslucentBackground);
        return false;
    }
};

int main(int argc, char** argv) {
    if (argc > 1 && qstrcmp(argv[1], "ctl") == 0) return sendCtl(argc, argv);

    // GNOME has no layer-shell: run our own windows through XWayland, where Mutter honours
    // dock/desktop window types and positions. Window control still goes through the extension.
    const QByteArray desktopEnv = qgetenv("XDG_CURRENT_DESKTOP").toLower();
    const bool gnome = qgetenv("ELVE_COMPOSITOR") == "mutter" || (qEnvironmentVariableIsEmpty("ELVE_COMPOSITOR") && desktopEnv.contains("gnome"));
    qputenv("ELVE_SAVED_QPA", qgetenv("QT_QPA_PLATFORM"));
    if (gnome && !qEnvironmentVariableIsEmpty("DISPLAY")) qputenv("QT_QPA_PLATFORM", "xcb");

#ifdef __GLIBC__
    // Pixmaps and process output are big, short-lived buffers. Left alone glibc raises its mmap
    // threshold to their size and keeps the freed memory; pin it so they go back to the system.
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    mallopt(M_ARENA_MAX, 2);
#endif

    QApplication app(argc, argv);
    app.installEventFilter(new RoundMenus(&app));
    app.setApplicationName("elve-shell");
    app.setApplicationVersion("2.0.0");
    app.setDesktopFileName("elve-shell");
    app.setQuitOnLastWindowClosed(false);
    app.setStyle(QStyleFactory::create("Fusion"));
    if (QIcon::themeName().isEmpty() || QIcon::themeName() == "hicolor") {
        for (const char* t : {"breeze-dark", "Papirus-Dark", "Yaru", "Adwaita", "breeze", "Papirus"})
            if (QDir(QString("/usr/share/icons/") + t).exists()) { QIcon::setThemeName(t); break; }
    }
    QIcon::setFallbackThemeName("hicolor");

    QCommandLineParser cli;
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption noDesktop("no-desktop", "Do not draw the desktop (wallpaper and icons).");
    QCommandLineOption desktopOnly("desktop-only", "Only the desktop.");
    QCommandLineOption show("show", "Open a panel at startup (appmenu|search|control|calendar|clipboard).", "panel");
    cli.addOptions({noDesktop, desktopOnly, show});
    cli.process(app);

    QLockFile lock(Config::path(cli.isSet(desktopOnly) ? "desktop.lock" : "shell.lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(100)) { std::fprintf(stderr, "elve-shell is already running\n"); return 1; }

    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, sigFd) == 0) {       // clean exit restores the desktop's panels
        auto* n = new QSocketNotifier(sigFd[1], QSocketNotifier::Read, &app);
        QObject::connect(n, &QSocketNotifier::activated, &app, &QApplication::quit);
        std::signal(SIGINT, onSignal);
        std::signal(SIGTERM, onSignal);
    }

    Theme::instance();
    Shell& shell = Shell::instance();
    shell.panels = new PanelManager(&app);

    if (!cli.isSet(desktopOnly)) {
        shell.windows = WindowManager::create(&app);
        shell.windows->replaceDesktop = !cli.isSet(noDesktop);
        auto* taskbar = new Taskbar;
        QObject::connect(&app, &QApplication::aboutToQuit, taskbar, [taskbar, &shell] { shell.windows->stop(); delete taskbar; });

        auto* trigger = new TriggerService;
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.registerObject("/org/elve/Shell", trigger, QDBusConnection::ExportScriptableSlots);
        bus.registerService("org.elve.Taskbar");
        // On GNOME that name belongs to the extension; taking it here would lock the extension out.
        if (!qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains("GNOME", Qt::CaseInsensitive))
            bus.registerService("org.elve.Shell");
        shell.windows->start();
        if (cli.isSet(show)) QTimer::singleShot(900, taskbar, [taskbar, p = cli.value(show)] { taskbar->showPanel(p); });
    }
    if (!cli.isSet(noDesktop)) Modules::createDesktop()->show();

#ifdef __GLIBC__
    QTimer trim;                                       // hand freed heap pages back now and then
    QObject::connect(&trim, &QTimer::timeout, &app, [] { malloc_trim(0); });
    trim.start(120000);
#endif

    return app.exec();
}

#include "main.moc"
