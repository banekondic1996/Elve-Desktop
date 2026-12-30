#include "Config.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

namespace Config {
QString dir() {
    const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/elve";
    QDir().mkpath(d);
    return d;
}
QString path(const QString& name) { return dir() + '/' + name; }
static QJsonDocument read(const QString& name) {
    QFile f(path(name));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll());
}
static bool save(const QString& name, const QJsonDocument& doc) {
    QSaveFile f(path(name));
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(doc.toJson());
    return f.commit();
}
QJsonObject readObject(const QString& name) { return read(name).object(); }
QJsonArray readArray(const QString& name) { return read(name).array(); }
bool write(const QString& name, const QJsonObject& v) { return save(name, QJsonDocument(v)); }
bool write(const QString& name, const QJsonArray& v) { return save(name, QJsonDocument(v)); }
}
