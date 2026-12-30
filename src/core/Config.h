#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

// JSON files under ~/.config/elve (same directory the NW.js shell used).
namespace Config {
QString dir();                                   // ~/.config/elve (created)
QString path(const QString& name);               // dir()/name
QJsonObject readObject(const QString& name);     // {} when missing/broken
QJsonArray readArray(const QString& name);
bool write(const QString& name, const QJsonObject& value);
bool write(const QString& name, const QJsonArray& value);
}
