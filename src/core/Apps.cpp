#include <QHash>
#include "Apps.h"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>

static QStringList appDirs() {
    QStringList dirs = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    const QString home = QDir::homePath();
    for (const QString& d : {home + "/.local/share/flatpak/exports/share/applications",
                             QString("/var/lib/flatpak/exports/share/applications"),
                             QString("/var/lib/snapd/desktop/applications"),
                             QString("/usr/local/share/applications"), QString("/usr/share/applications")})
        if (!dirs.contains(d)) dirs << d;
    return dirs;
}

AppDb& AppDb::instance() {
    static AppDb* db = new AppDb;
    return *db;
}

AppDb::AppDb() {
    m_watcher = new QFileSystemWatcher(this);
    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(800);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, m_debounce, qOverload<>(&QTimer::start));
    connect(m_debounce, &QTimer::timeout, this, [this] { reload(); emit changed(); });
    reload();
}

AppEntry AppDb::parseFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    AppEntry a;
    a.filePath = path;
    a.id = QFileInfo(path).fileName();
    if (a.id.endsWith(".desktop")) a.id.chop(8);
    bool in = false;
    QString type = "Application";
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.startsWith('[')) {
            if (in) break;
            in = line == "[Desktop Entry]";
            continue;
        }
        if (!in) continue;
        const int eq = line.indexOf('=');
        if (eq < 0) continue;
        const QString k = line.left(eq).trimmed(), v = line.mid(eq + 1).trimmed();
        if (k == "Name") a.name = v;
        else if (k == "GenericName") a.genericName = v;
        else if (k == "Comment") a.comment = v;
        else if (k == "Icon") a.icon = v;
        else if (k == "Exec") a.exec = v;
        else if (k == "TryExec") a.tryExec = v;
        else if (k == "Path") a.workDir = v;
        else if (k == "StartupWMClass" || k == "X-GNOME-WMClass") a.startupWmClass = v;
        else if (k == "Categories") a.categories = v.split(';', Qt::SkipEmptyParts);
        else if (k == "Keywords") a.keywords = v.split(';', Qt::SkipEmptyParts);
        else if (k == "Terminal") a.terminal = v.compare("true", Qt::CaseInsensitive) == 0;
        else if (k == "NoDisplay" || k == "Hidden") a.noDisplay |= v.compare("true", Qt::CaseInsensitive) == 0;
        else if (k == "Type") type = v;
    }
    if (type != "Application" || a.name.isEmpty()) return {};
    return a;
}

void AppDb::reload() {
    QVector<AppEntry> apps;
    QSet<QString> seen;
    for (const QString& dir : appDirs()) {
        if (!QDir(dir).exists()) continue;
        if (!m_watcher->directories().contains(dir)) m_watcher->addPath(dir);
        QDirIterator it(dir, {"*.desktop"}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const AppEntry a = parseFile(it.next());
            if (!a.valid() || seen.contains(a.id)) continue;      // earlier dirs override later ones
            seen.insert(a.id);
            apps << a;
        }
    }
    std::sort(apps.begin(), apps.end(), [](const AppEntry& x, const AppEntry& y) {
        return x.name.localeAwareCompare(y.name) < 0;
    });
    m_apps = apps;
}

AppEntry AppDb::byId(const QString& id) const {
    for (const auto& a : m_apps)
        if (a.id == id) return a;
    return {};
}

static QString compact(const QString& s) {
    QString out;
    for (QChar c : s.toLower())
        if (c.isLetterOrNumber()) out += c;
    return out;
}

// "Foo-Bar-1.2.3-x86_64.AppImage" -> "foobar". The old shell cut names at the last dot and
// turned every AppImage into the key "appimage", merging unrelated programs into one icon.
static QString appImageName(const QString& pathOrName) {
    QString n = QFileInfo(pathOrName).fileName();
    n.remove(QRegularExpression("\\.appimage$", QRegularExpression::CaseInsensitiveOption));
    n.remove(QRegularExpression("([-_.](x86[-_]64|amd64|aarch64|arm64|i386|linux|glibc[0-9.]*))+",
                                QRegularExpression::CaseInsensitiveOption));
    n.remove(QRegularExpression("[-_ ]v?\\d+(\\.\\d+)*([-_.+~][A-Za-z0-9.]+)?$"));
    return compact(n);
}

// Last component of a reverse-DNS id ("org.kde.dolphin" -> "dolphin"); other strings unchanged.
static QString shortName(QString id) {
    id = id.toLower();
    if (id.endsWith(".desktop") && id.count('.') > 2) id.chop(8);
    else if (id.endsWith(".desktop") && id.count('.') == 1) id.chop(8);
    if (id.endsWith(".appimage")) return appImageName(id);
    static const QRegularExpression rdns("^[a-z]{2,6}\\.[a-z0-9_-]+\\.[a-z0-9_.-]+$");
    if (rdns.match(id).hasMatch()) return compact(id.section('.', -1));
    return compact(id);
}

static QStringList splitExec(const QString& exec) { return QProcess::splitCommand(exec); }

// The program an Exec line really runs (skips env assignments and common wrappers).
static QString execProgram(const QString& exec) {
    const QStringList parts = splitExec(exec);
    for (int i = 0; i < parts.size(); ++i) {
        const QString& p = parts[i];
        const QString base = QFileInfo(p).fileName();
        if (base == "env" || p.contains('=') || p.startsWith('-')) continue;
        if (base == "flatpak" || base == "snap") {
            return parts.size() > i + 1 ? parts.last().startsWith('%') ? parts.value(parts.size() - 2) : parts.last() : p;
        }
        return p;
    }
    return {};
}

static QString appImageOfPid(qint64 pid) {
    if (pid <= 0) return {};
    QFile f(QString("/proc/%1/environ").arg(pid));
    if (!f.open(QIODevice::ReadOnly)) return {};
    for (const QByteArray& e : f.readAll().split('\0'))
        if (e.startsWith("APPIMAGE=")) return QString::fromLocal8Bit(e.mid(9));
    return {};
}

static QString exeOfPid(qint64 pid) {
    return pid > 0 ? QFileInfo(QString("/proc/%1/exe").arg(pid)).symLinkTarget() : QString();
}

AppEntry AppDb::match(const QString& appId, const QString& title, qint64 pid) const {
    const QString id = appId.toLower();
    auto find = [this](auto pred) -> AppEntry {
        for (const auto& a : m_apps)
            if (!a.noDisplay && pred(a)) return a;
        for (const auto& a : m_apps)
            if (a.noDisplay && pred(a)) return a;
        return {};
    };
    AppEntry r;
    // An AppImage belongs to a desktop entry only if that entry starts this very file. An installed
    // program with the same name (often another version) is a different application.
    const QString image = appImageOfPid(pid);
    if (!image.isEmpty()) {
        const QString real = QFileInfo(image).canonicalFilePath();
        return find([&](const AppEntry& a) {
            if (a.exec.contains(image)) return true;
            const QString program = execProgram(a.exec);
            return !real.isEmpty() && program.startsWith('/') && QFileInfo(program).canonicalFilePath() == real;
        });
    }
    if (!id.isEmpty()) {
        r = find([&](const AppEntry& a) { return a.id.toLower() == id; });
        if (r.valid()) return r;
        r = find([&](const AppEntry& a) { return !a.startupWmClass.isEmpty() && a.startupWmClass.toLower() == id; });
        if (r.valid()) return r;
    }
    const QString key = shortName(appId);
    if (key.size() >= 2) {
        r = find([&](const AppEntry& a) {
            return shortName(a.id) == key || shortName(a.startupWmClass) == key || compact(a.name) == key
                   || shortName(QFileInfo(execProgram(a.exec)).fileName()) == key;
        });
        if (r.valid()) return r;
    }
    const QString exe = exeOfPid(pid);
    if (!exe.isEmpty() && !exe.startsWith("/tmp/.mount_")) {
        const QString base = QFileInfo(exe).fileName();
        static const QSet<QString> interpreters{"python3", "python", "java", "bash", "sh", "node", "electron",
                                                "wine64-preloader", "mono", "gjs", "perl", "ruby"};
        if (!interpreters.contains(base)) {
            r = find([&](const AppEntry& a) { return QFileInfo(execProgram(a.exec)).fileName() == base; });
            if (r.valid()) return r;
        }
    }
    const QString t = compact(title);
    if (t.size() >= 3) r = find([&](const AppEntry& a) { return compact(a.name) == t; });
    return r;
}

QString AppDb::groupKey(const QString& appId, const QString& title, qint64 pid) const {
    const AppEntry a = match(appId, title, pid);
    if (a.valid()) return a.id;
    const QString image = appImageOfPid(pid);
    if (!image.isEmpty()) return "appimage:" + appImageName(image);
    if (!appId.isEmpty()) return appId;
    if (pid > 0) return QString("pid:%1").arg(pid);
    return "title:" + title;
}

static QIcon findIcon(const QString& nameOrPath);

QIcon AppDb::icon(const QString& nameOrPath) {
    static QHash<QString, QIcon> cache;
    auto it = cache.constFind(nameOrPath);
    if (it == cache.constEnd()) it = cache.insert(nameOrPath, findIcon(nameOrPath));
    return *it;
}

static QIcon findIcon(const QString& nameOrPath) {
    QIcon fallback = QIcon::fromTheme("application-x-executable", QIcon(":/assets/testWindow.png"));
    if (nameOrPath.isEmpty()) return fallback;
    if (nameOrPath.startsWith(":/")) return QIcon(nameOrPath);
    if (nameOrPath.startsWith('/')) {
        if (QFileInfo::exists(nameOrPath)) return QIcon(nameOrPath);
        for (const char* ext : {".png", ".svg", ".xpm"})
            if (QFileInfo::exists(nameOrPath + ext)) return QIcon(nameOrPath + ext);
        return fallback;
    }
    QString name = nameOrPath;
    name.remove(QRegularExpression("\\.(png|svg|xpm)$"));
    QIcon themed = QIcon::fromTheme(name);
    if (!themed.isNull()) return themed;
    const QString home = QDir::homePath();
    for (const QString& base : {QString("/usr/share/pixmaps/"), home + "/.local/share/icons/", home + "/.icons/",
                                home + "/.local/share/icons/hicolor/256x256/apps/",
                                QString("/usr/share/icons/hicolor/256x256/apps/"),
                                QString("/usr/share/icons/hicolor/scalable/apps/"),
                                QString("/usr/share/icons/hicolor/48x48/apps/")})
        for (const char* ext : {".png", ".svg", ".xpm"})
            if (QFileInfo::exists(base + name + ext)) return QIcon(base + name + ext);
    return fallback;
}

QIcon AppDb::iconForWindow(const QString& appId, const QString& title, qint64 pid) const {
    const AppEntry a = match(appId, title, pid);
    if (a.valid() && !a.icon.isEmpty()) return icon(a.icon);
    // AppImages that were never integrated still ship an icon inside their mount.
    if (pid > 0) {
        QFile f(QString("/proc/%1/environ").arg(pid));
        if (f.open(QIODevice::ReadOnly))
            for (const QByteArray& e : f.readAll().split('\0'))
                if (e.startsWith("APPDIR=")) {
                    const QString dirIcon = QString::fromLocal8Bit(e.mid(7)) + "/.DirIcon";
                    QPixmap pm;
                    if (pm.load(dirIcon)) return QIcon(pm);
                }
    }
    return icon(appId.toLower());
}

QProcessEnvironment AppDb::cleanEnv() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Children of the shell must not inherit our platform choice or AppImage identity.
    if (env.contains("ELVE_SAVED_QPA")) {
        const QString saved = env.value("ELVE_SAVED_QPA");
        if (saved.isEmpty()) env.remove("QT_QPA_PLATFORM");
        else env.insert("QT_QPA_PLATFORM", saved);
        env.remove("ELVE_SAVED_QPA");
    }
    env.remove("QT_WAYLAND_SHELL_INTEGRATION");
    const QString appDir = env.value("APPDIR");
    for (const QString& k : env.keys()) {
        if (k.startsWith("ELECTRON_") || k.startsWith("VSCODE_") || k == "APPIMAGE" || k == "APPDIR"
            || k == "OWD" || k == "ARGV0")
            env.remove(k);
        else if (!appDir.isEmpty() && (k == "PATH" || k == "LD_LIBRARY_PATH" || k == "XDG_DATA_DIRS" || k == "QT_PLUGIN_PATH")) {
            QStringList keep;
            for (const QString& p : env.value(k).split(':', Qt::SkipEmptyParts))
                if (!p.startsWith(appDir)) keep << p;
            if (keep.isEmpty()) env.remove(k);
            else env.insert(k, keep.join(':'));
        }
    }
    return env;
}

QString AppDb::shellQuote(const QString& s) {
    return '\'' + QString(s).replace('\'', "'\\''") + '\'';
}

static bool startDetached(const QString& program, const QStringList& args, const QString& workDir = {}) {
    QProcess p;
    p.setProgram(program);
    p.setArguments(args);
    p.setProcessEnvironment(AppDb::cleanEnv());
    p.setWorkingDirectory(!workDir.isEmpty() && QDir(workDir).exists() ? workDir : QDir::homePath());
    p.setStandardInputFile(QProcess::nullDevice());
    p.setStandardOutputFile(QProcess::nullDevice());
    p.setStandardErrorFile(QProcess::nullDevice());
    return p.startDetached();
}

bool AppDb::launchCommand(const QString& cmd) {
    return !cmd.trimmed().isEmpty() && startDetached("/bin/sh", {"-c", cmd});
}

bool AppDb::launch(const AppEntry& app, const QStringList& files, const QStringList& extraArgs) const {
    QStringList argv;
    bool filesUsed = false;
    for (const QString& part : splitExec(app.exec.isEmpty() ? app.tryExec : app.exec)) {
        if (part == "%f" || part == "%F" || part == "%u" || part == "%U") { argv << files; filesUsed = true; }
        else if (part == "%i") { if (!app.icon.isEmpty()) argv << "--icon" << app.icon; }
        else if (part == "%c") argv << app.name;
        else if (part == "%k") argv << app.filePath;
        else argv << QString(part).replace("%%", "%").remove(QRegularExpression("%[fFuUick]"));
    }
    if (argv.isEmpty()) return false;
    argv << extraArgs;
    if (!filesUsed) argv << files;
    if (app.terminal) {
        for (const char* t : {"x-terminal-emulator", "konsole", "kgx", "gnome-terminal", "ptyxis", "foot", "alacritty", "xterm"}) {
            const QString path = QStandardPaths::findExecutable(t);
            if (path.isEmpty()) continue;
            const bool dashdash = QString(t) == "gnome-terminal" || QString(t) == "ptyxis";
            argv = QStringList{path, dashdash ? "--" : "-e"} + argv;
            break;
        }
    }
    const QString program = argv.takeFirst();
    return startDetached(program, argv, app.workDir);
}
