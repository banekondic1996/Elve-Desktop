#pragma once
#include <QImage>
#include <QJsonObject>
#include <QString>

// Settings, icon positions and widgets, in ~/.config/elve/desktop.json
// (same layout as the NW.js shell's deskv4.json, which is imported on first run).
struct Store {
    QJsonObject data;
    void load();
    void save() const;
    int cellSize() const { return qBound(60, data["cellSize"].toInt(90), 180); }
    bool flag(const char* key, bool fallback) const { return data[key].toBool(fallback); }
};

namespace DesktopUtil {
QString desktopDir();
void open(const QString& path, const QJsonObject& openWith);
QIcon iconFor(const QString& path, const QJsonObject& overrides);
}
