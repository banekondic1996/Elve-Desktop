#pragma once
#include <QPointer>
#include <QRect>
#include <QWidget>

// A panel (app menu, calendar, control center, clipboard ...). It is a plain widget; PanelManager
// puts it into a transparent full-screen host, so a click anywhere outside closes it.
class Popup : public QWidget {
    Q_OBJECT
public:
    explicit Popup(QWidget* parent = nullptr);
    virtual QSize preferredSize() const { return sizeHint(); }
    virtual bool wantsKeyboard() const { return false; }   // true: exclusive keyboard (menus, search)
    virtual bool centered() const { return false; }        // centre on screen instead of next to the anchor
    virtual bool fillsScreen() const { return false; }     // covers the whole host (search overlay)
    virtual void aboutToShow() {}                          // refresh data, start timers
    virtual void aboutToHide() {}                          // stop timers
    void requestClose() { emit closeRequested(); }
    void requestRelayout() { emit relayoutRequested(); }   // preferredSize() changed
signals:
    void closeRequested();
    void relayoutRequested();
protected:
    void paintEvent(QPaintEvent*) override;                // rounded theme-coloured background
};

class PanelManager : public QObject {
    Q_OBJECT
public:
    explicit PanelManager(QObject* parent = nullptr);
    // anchor: global rect of the button that opened the panel (empty = next to the taskbar).
    void toggle(Popup* popup, const QRect& anchor = {});
    void open(Popup* popup, const QRect& anchor = {});
    void close(Popup* popup);
    void closeAll();
    bool isOpen(const Popup* popup) const { return popup && m_current == popup; }
    bool anyOpen() const { return !m_current.isNull(); }
signals:
    void openChanged();
private:
    void layout();
    class PopupHost* m_host = nullptr;
    QPointer<Popup> m_current;
    QRect m_anchor;
};
