#include "Store.h"
#include "core/Apps.h"
#include "core/Config.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QMimeDatabase>
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>

void Store::load() {
    const QString old = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/Elve Desktop/Default/deskv4.json";
    if (!QFile::exists(Config::path("desktop.json")) && QFile::exists(old)) QFile::copy(old, Config::path("desktop.json"));
    data = Config::readObject("desktop.json");
}

void Store::save() const { Config::write("desktop.json", data); }

namespace DesktopUtil {

QString desktopDir() {
    QString d = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (d.isEmpty() || d == QDir::homePath()) d = QDir::homePath() + "/Desktop";
    QDir().mkpath(d);
    return d;
}

static void start(const QString& program, const QStringList& args, const QString& cwd) {
    QProcess p;
    p.setProgram(program);
    p.setArguments(args);
    p.setWorkingDirectory(cwd);
    p.setProcessEnvironment(AppDb::cleanEnv());
    p.startDetached();
}

void open(const QString& path, const QJsonObject& openWith) {
    const QFileInfo info(path);
    const QString ext = '.' + info.suffix().toLower();
    const QString custom = openWith[ext].toString();
    if (!custom.isEmpty() && custom != "xdg-open") {
        AppDb::launchCommand(custom + ' ' + AppDb::shellQuote(path));
    } else if (ext == ".desktop") {
        const AppEntry app = AppDb::parseFile(path);
        if (app.valid()) AppDb::instance().launch(app);
    } else if (ext == ".appimage" && info.isFile()) {
        if (!info.isExecutable()) QFile::setPermissions(path, info.permissions() | QFile::ExeOwner | QFile::ExeUser);
        start(path, {}, info.absolutePath());
    } else {
        start("xdg-open", {path}, QDir::homePath());
    }
}

QIcon iconFor(const QString& path, const QJsonObject& overrides) {
    const QJsonObject o = overrides[path].toObject();
    if (o["type"] == "image") {
        const QIcon i(o["value"].toString());
        if (!i.isNull()) return i;
    }
    if (o["type"] == "emoji") {
        QPixmap pm(128, 128);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        QFont f;
        f.setPixelSize(100);
        p.setFont(f);
        p.drawText(pm.rect(), Qt::AlignCenter, o["value"].toString());
        p.end();
        return QIcon(pm);
    }
    const QFileInfo info(path);
    if (info.isDir()) return QIcon::fromTheme("folder");
    if (path.endsWith(".desktop", Qt::CaseInsensitive)) {
        const AppEntry app = AppDb::parseFile(path);
        if (app.valid()) return AppDb::icon(app.icon);
    }
    if (path.endsWith(".appimage", Qt::CaseInsensitive))
        return QIcon::fromTheme("application-vnd.appimage", QIcon::fromTheme("application-x-executable"));
    const QMimeType mime = QMimeDatabase().mimeTypeForFile(info);
    return QIcon::fromTheme(mime.iconName(), QIcon::fromTheme(mime.genericIconName(), QIcon::fromTheme("text-x-generic")));
}
}
