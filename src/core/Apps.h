#pragma once
#include <QIcon>
#include <QObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QVector>

struct AppEntry {
    QString id;              // desktop file id without ".desktop"
    QString name, genericName, comment, icon;
    QString exec, tryExec, startupWmClass, workDir, filePath;
    QStringList categories, keywords;
    bool terminal = false;
    bool noDisplay = false;
    bool valid() const { return !id.isEmpty(); }
};

// Installed applications (.desktop files, incl. Flatpak/Snap dirs), icons and launching.
class AppDb : public QObject {
    Q_OBJECT
public:
    static AppDb& instance();

    const QVector<AppEntry>& all() const { return m_apps; }     // sorted by name, incl. noDisplay
    AppEntry byId(const QString& id) const;                     // invalid entry if unknown
    static AppEntry parseFile(const QString& path);

    // Which application does a window belong to? appId = Wayland app_id / WM_CLASS.
    // pid (may be 0) is used to recognise AppImages and unregistered binaries.
    AppEntry match(const QString& appId, const QString& title, qint64 pid) const;
    // Stable grouping key for a window: the matched desktop id, else a key that stays unique per app.
    QString groupKey(const QString& appId, const QString& title, qint64 pid) const;

    static QIcon icon(const QString& nameOrPath);               // theme name or file path, with fallback
    QIcon iconForWindow(const QString& appId, const QString& title, qint64 pid) const;

    bool launch(const AppEntry& app, const QStringList& files = {}, const QStringList& extraArgs = {}) const;
    static bool launchCommand(const QString& shellCommand);     // detached /bin/sh -c
    static QProcessEnvironment cleanEnv();                      // environment for launched programs
    static QString shellQuote(const QString& s);

    void reload();

signals:
    void changed();

private:
    AppDb();
    QVector<AppEntry> m_apps;
    class QFileSystemWatcher* m_watcher = nullptr;
    class QTimer* m_debounce = nullptr;
};
