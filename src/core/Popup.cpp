#include "Popup.h"
#include "Blur.h"
#include "Shell.h"
#include "Surface.h"
#include "Theme.h"
#include <QApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <QWindow>
#include <functional>

Popup::Popup(QWidget* parent) : QWidget(parent) {
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
}

void Popup::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Theme::instance().borderColor());
    p.setBrush(Theme::instance().panelColor());
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 16, 16);
}

class PopupHost : public QWidget {
public:
    std::function<void()> dismiss, resized;
    QPointer<Popup> content;
protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (content && !content->geometry().contains(e->position().toPoint())) dismiss();
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Escape) dismiss();
    }
    void resizeEvent(QResizeEvent*) override { resized(); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);    // replace, so old panel pixels can't show through
        p.fillRect(rect(), QColor(0, 0, 0, content && content->fillsScreen() ? 143 : 1));
    }
    bool event(QEvent* e) override {
        // Focus moved to another application: dismiss, like the old shell did.
        if (e->type() == QEvent::WindowDeactivate && isVisible() && !QApplication::activePopupWidget()
            && !QApplication::activeModalWidget() && wasActive) {
            QMetaObject::invokeMethod(this, [this] { if (!isActiveWindow() && !QApplication::activeModalWidget()) dismiss(); },
                                      Qt::QueuedConnection);
        }
        if (e->type() == QEvent::WindowActivate) wasActive = true;
        return QWidget::event(e);
    }
public:
    bool wasActive = false;
};

PanelManager::PanelManager(QObject* parent) : QObject(parent) {}

void PanelManager::toggle(Popup* popup, const QRect& anchor) {
    if (isOpen(popup)) close(popup);
    else open(popup, anchor);
}

void PanelManager::open(Popup* popup, const QRect& anchor) {
    if (!popup || isOpen(popup)) return;
    closeAll();
    m_current = popup;
    m_anchor = anchor;

    // A fresh host each time: keyboard mode and layer are fixed when a layer surface is mapped.
    m_host = new PopupHost;
    m_host->content = popup;
    m_host->dismiss = [this] { closeAll(); };
    m_host->resized = [this] { layout(); };
    Surface::Spec s;
    s.layer = Surface::Layer::Overlay;
    s.anchors = Qt::LeftEdge | Qt::RightEdge | Qt::TopEdge | Qt::BottomEdge;
    s.keyboard = popup->wantsKeyboard() ? Surface::Keyboard::Exclusive : Surface::Keyboard::OnDemand;
    s.exclusiveZone = popup->fillsScreen() ? -1 : 0;
    s.scope = "elve-popup";
    Surface::configure(m_host, s);
    m_host->setWindowTitle("elve-popup");
    Blur::attach(m_host, [host = m_host] {
        Popup* c = host->content;
        if (!c) return QRegion();
        return c->fillsScreen() ? QRegion(host->rect()) : Blur::rounded(c->geometry(), 16);
    });

    popup->setParent(m_host);
    connect(popup, &Popup::closeRequested, this, &PanelManager::closeAll, Qt::UniqueConnection);
    connect(popup, &Popup::relayoutRequested, this, &PanelManager::layout, Qt::UniqueConnection);
    popup->aboutToShow();
    layout();
    popup->show();
    m_host->show();
    m_host->raise();
    m_host->activateWindow();
    popup->setFocus();
    emit openChanged();
}

void PanelManager::layout() {
    if (!m_current || !m_host) return;
    if (m_current->fillsScreen()) { m_current->setGeometry(m_host->rect()); return; }

    const BarGeometry bar = Shell::instance().barGeometry();
    const QRect screen = QGuiApplication::primaryScreen()->geometry();
    // Screen position of the host's top-left corner (it stays clear of the reserved strip).
    QPoint origin = screen.topLeft();
    if (Surface::mode() == Surface::Mode::LayerShell) {
        if (bar.position == "left") origin.rx() += bar.reserved;
        if (bar.position == "top") origin.ry() += bar.reserved;
    } else {
        origin = m_host->geometry().topLeft();
    }
    const int vw = m_host->width(), vh = m_host->height();
    QSize size = m_current->preferredSize().boundedTo(QSize(vw - 16, vh - 16));
    int x = (vw - size.width()) / 2, y = (vh - size.height()) / 2;
    if (!m_current->centered()) {
        const bool have = !m_anchor.isEmpty();
        const QPoint c = have ? m_anchor.center() - origin : QPoint(vw / 2, vh / 2);
        const int gap = 10;
        // Distance the panel must keep from the bar edge (matters when the bar is not reserved).
        const int clear = qMax(0, bar.thickness - bar.reserved) + gap;
        if (bar.position == "top") { x = c.x() - size.width() / 2; y = clear; }
        else if (bar.position == "left") { x = clear; y = c.y() - size.height() / 2; }
        else if (bar.position == "right") { x = vw - size.width() - clear; y = c.y() - size.height() / 2; }
        else { x = c.x() - size.width() / 2; y = vh - size.height() - clear; }
    }
    x = qBound(8, x, qMax(8, vw - size.width() - 8));
    y = qBound(8, y, qMax(8, vh - size.height() - 8));
    m_current->setGeometry(x, y, size.width(), size.height());
}

void PanelManager::close(Popup* popup) {
    if (isOpen(popup)) closeAll();
}

void PanelManager::closeAll() {
    if (!m_current) return;
    Popup* p = m_current;
    PopupHost* host = m_host;
    m_current = nullptr;
    m_host = nullptr;
    p->aboutToHide();
    p->hide();
    p->setParent(nullptr);
    host->content = nullptr;
    host->hide();
    host->deleteLater();
    emit openChanged();
}
