#pragma once
#include "core/WindowManager.h"
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QTimer>
#include <QElapsedTimer>
#include <QWidget>

// Alt+Tab: the whole screen blurred (where the compositor can), one rounded card per window,
// the selected one framed in the accent colour. Letting go of Alt switches to it.
// On GNOME the extension draws its own, as only the shell there can blur and show live windows.
class Switcher : public QWidget {
    Q_OBJECT
public:
    Switcher();
    // order: window ids, most recently used first.
    void step(int direction, const QStringList& order);
    // Meta+Tab: the virtual desktops, with a card to add one.
    void stepDesktops(int direction);

protected:
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void keyReleaseEvent(QKeyEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    bool focusNextPrevChild(bool) override { return false; }   // Tab is ours

private:
    struct Item {
        WinInfo window;
        QIcon icon;
        QImage thumb;
        QVector<QPair<QIcon, QString>> contents;    // desktop mode: what is open there
        bool add = false;                           // the "new desktop" card
    };
    void present();
    void loadDesktops(const QString& select);
    void addDesktop();
    bool m_desktops = false;
    static QIcon iconFor(const WinInfo& w);
    void open(const QStringList& order);
    void move(int direction);
    void finish(bool activate);
    void watchModifiers();
    QVector<QRectF> cards(qreal* scale, QRectF* panel) const;
    int cardAt(const QPointF& pos) const;
    static QRectF closeButton(const QRectF& card, qreal scale);
    void closeWindow(int index);

    QPointF m_pointer;          // where the pointer lay when the switcher appeared
    int m_hover = -1;

    QVector<Item> m_items;
    int m_index = 0;
    int m_generation = 0;
    bool m_focused = false;
    QTimer m_watch;
    QElapsedTimer m_opened, m_since;
};
