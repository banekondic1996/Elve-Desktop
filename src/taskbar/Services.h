#pragma once
#include "core/Popup.h"
#include <QImage>
#include <QHash>
#include <QVector>

class QVBoxLayout;
class QProcess;

// Clipboard history (Meta+V).
class ClipboardPanel : public Popup {
    Q_OBJECT
public:
    ClipboardPanel();
    QSize preferredSize() const override { return {480, 460}; }
    bool wantsKeyboard() const override { return true; }
    void aboutToShow() override;
    void setReturnWindow(const QString& id) { m_return = id; }
protected:
    void keyPressEvent(QKeyEvent*) override;
private:
    // Images are kept as PNG bytes plus a small preview: a decoded screenshot is tens of MB.
    struct Clip { QString text; QByteArray png; QImage thumb; };
    void add(const Clip& c);
    void addImage(const QByteArray& data, bool isPng, QImage picture = {});
    void capture();
    void fill();
    void paste(int index);
    QVector<Clip> m_clips;
    class QListWidget* m_list;
    QString m_return;
};

// org.freedesktop.Notifications, only when no other daemon owns the name (GNOME and KDE have one).
class Notifications : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")
public:
    explicit Notifications(QObject* parent);
    ~Notifications() override;
public slots:
    Q_SCRIPTABLE uint Notify(const QString& app, uint replaces, const QString& icon, const QString& summary,
                             const QString& body, const QStringList& actions, const QVariantMap& hints, int timeout);
    Q_SCRIPTABLE void CloseNotification(uint id);
    Q_SCRIPTABLE QStringList GetCapabilities() { return {"body", "actions", "persistence"}; }
    Q_SCRIPTABLE QString GetServerInformation(QString& vendor, QString& version, QString& spec) {
        vendor = "elve"; version = "2.0"; spec = "1.2"; return "Elve Shell";
    }
signals:
    Q_SCRIPTABLE void NotificationClosed(uint id, uint reason);
    Q_SCRIPTABLE void ActionInvoked(uint id, const QString& key);
private:
    void dismiss(uint id, uint reason);
    void arrange();
    QWidget* m_window = nullptr;
    QVBoxLayout* m_layout = nullptr;
    QHash<uint, QWidget*> m_cards;
    uint m_next = 0;
};
