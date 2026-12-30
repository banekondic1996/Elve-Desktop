#pragma once
#include "core/WindowManager.h"

class WlrBackend : public WindowManager {
    Q_OBJECT
public:
    explicit WlrBackend(QObject* parent);
    ~WlrBackend() override;
    QString name() const override { return "wlroots"; }
    void start() override;
    void activate(const QString& id) override;
    void minimize(const QString& id) override;
    void close(const QString& id) override;
    void toggleMaximize(const QString& id) override;
    struct Private;
    Private* d;
    using WindowManager::m_windows;
};

class GnomeBackend : public WindowManager {
    Q_OBJECT
public:
    using WindowManager::WindowManager;
    QString name() const override { return "gnome"; }
    void start() override;
    void activate(const QString& id) override;
    void minimize(const QString& id) override;
    void close(const QString& id) override;
    void toggleMaximize(const QString& id) override;
    void setReservation(const QString& edge, int size) override;
private slots:
    void refresh();
};

class KWinBackend : public WindowManager {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.elve.KWin")
public:
    using WindowManager::WindowManager;
    QString name() const override { return "kwin"; }
    void start() override;
    void stop() override;
    void activate(const QString& id) override;
    void minimize(const QString& id) override;
    void close(const QString& id) override;
    void toggleMaximize(const QString& id) override;
public slots:
    Q_SCRIPTABLE void Reset();
    Q_SCRIPTABLE void Update(const QString& json);
    Q_SCRIPTABLE void Remove(const QString& id);
    Q_SCRIPTABLE void Hotkey(const QString& id);
private:
    void runScript(const QString& code, const QString& name);
    void action(const QString& id, const QString& code);
    void takeClipboardKey();
    int m_seq = 0;
    bool m_stoppedPlasma = false;
    QStringList m_borrowed;      // the action Meta+V was taken from
};
