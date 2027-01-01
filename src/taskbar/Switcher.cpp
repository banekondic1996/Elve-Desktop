#include "Switcher.h"
#include "Preview.h"
#include "core/Apps.h"
#include "core/Blur.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScreen>
#include <cmath>

namespace {
const qreal kCardW = 300, kCardH = 232, kGap = 22, kPad = 36, kHead = 46;
}

Switcher::Switcher() {
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowFlag(Qt::FramelessWindowHint);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    m_watch.setInterval(30);
    connect(&m_watch, &QTimer::timeout, this, &Switcher::watchModifiers);
    Blur::attach(this, [this] { return QRegion(rect()); });
}

QIcon Switcher::iconFor(const WinInfo& w) {
    const AppEntry app = AppDb::instance().byId(w.appId);
    return app.valid() ? AppDb::icon(app.icon) : AppDb::instance().iconForWindow(w.appId, w.title, w.pid);
}

void Switcher::stepDesktops(int direction) {
    if (isVisible()) { if (m_desktops) move(direction); return; }
    m_desktops = true;
    loadDesktops({});
    if (m_items.isEmpty()) return;
    move(direction);
    present();
}

// The cards: one per desktop, then "new". Selects `select`, or the desktop now shown.
void Switcher::loadDesktops(const QString& select) {
    WindowManager* wm = Shell::instance().windows;
    const QVector<VirtualDesktop> desktops = wm->desktops();
    m_items.clear();
    ++m_generation;
    if (desktops.isEmpty()) return;
    m_index = 0;
    for (const VirtualDesktop& d : desktops) {
        Item item;
        item.window.id = d.id;
        item.window.title = d.name;
        for (const WinInfo& w : wm->windows())
            if (w.desktop == d.id) item.contents << qMakePair(iconFor(w), w.title);
        if (select.isEmpty() ? d.current : d.id == select) m_index = m_items.size();
        m_items << item;
    }
    Item add;
    add.window.title = "New desktop";
    add.add = true;
    m_items << add;
    update();
}

void Switcher::addDesktop() {
    Shell::instance().windows->addDesktop();
    loadDesktops({});
    if (m_items.size() > 1) m_index = m_items.size() - 2;     // the new one: letting go switches to it
    m_hover = -1;
    update();
}

void Switcher::step(int direction, const QStringList& order) {
    if (isVisible()) { if (!m_desktops) move(direction); return; }
    m_desktops = false;
    open(order);
    if (m_items.isEmpty()) return;
    // The first press already moves on from the window in front (which open() put first).
    // Only when the latest one is minimised is picking it already the switch.
    m_index = 0;
    if (!m_items.first().window.minimized) move(direction);
    else update();
    present();
}

void Switcher::open(const QStringList& order) {
    const QVector<WinInfo> windows = Shell::instance().windows->windows();
    m_items.clear();
    ++m_generation;
    auto add = [this](const WinInfo& w) {
        if (!w.elsewhere) m_items << Item{w, iconFor(w), {}, {}, false};
    };
    for (const WinInfo& w : windows)
        if (w.focused) add(w);
    for (const QString& id : order)
        for (const WinInfo& w : windows)
            if (w.id == id && !w.focused) add(w);
    for (const WinInfo& w : windows)
        if (!w.focused && !order.contains(w.id)) add(w);
}

void Switcher::present() {
    m_hover = -1;
    m_pointer = QPointF(-1, -1);
    Surface::Spec s;
    s.layer = Surface::Layer::Overlay;
    s.anchors = Qt::TopEdge | Qt::BottomEdge | Qt::LeftEdge | Qt::RightEdge;
    s.exclusiveZone = -1;
    s.keyboard = Surface::Keyboard::Exclusive;
    s.size = QGuiApplication::primaryScreen()->size();
    s.scope = "elve-switcher";
    Surface::configure(this, s);
    show();
    activateWindow();
    setFocus();
    m_focused = false;
    m_opened.start();
    m_watch.start();

    if (m_desktops || Shell::instance().windows->name() != "kwin") return;    // only KWin hands out window images
    const int generation = m_generation;
    for (const Item& item : std::as_const(m_items)) {
        const QString id = item.window.id;
        captureWindow(id, QSize(640, 400), this, [this, id, generation](const QImage& image) {
            if (generation != m_generation) return;
            for (Item& i : m_items)
                if (i.window.id == id) i.thumb = image;
            update();
        });
    }
}

void Switcher::move(int direction) {
    const int n = m_items.size() - (m_desktops ? 1 : 0);     // Tab goes round the desktops, not "new"
    if (!n) return;
    m_index = ((m_index + direction) % n + n) % n;
    update();
}

void Switcher::finish(bool activate) {
    if (!isVisible()) return;
    m_watch.stop();
    const QString id = activate && m_index >= 0 && m_index < m_items.size() ? m_items[m_index].window.id : QString();
    const bool desktops = m_desktops, add = !id.isNull() && desktops && id.isEmpty();
    hide();
    m_items.clear();       // the images are large: keep none of them around
    ++m_generation;
    // After the compositor has taken the keyboard back from the overlay.
    if (add) {                       // let go over "new desktop": make it and go there
        WindowManager* wm = Shell::instance().windows;
        wm->addDesktop();
        const QVector<VirtualDesktop> all = wm->desktops();
        if (!all.isEmpty()) wm->switchDesktop(all.last().id);
    } else if (!id.isEmpty()) {
        QTimer::singleShot(30, qApp, [id, desktops] {
            WindowManager* wm = Shell::instance().windows;
            if (desktops) wm->switchDesktop(id);
            else wm->activate(id);
        });
    }
}

// The release of Alt can happen before the overlay has the keyboard, so also look at the state.
void Switcher::watchModifiers() {
    if (!m_focused) {
        if (isActiveWindow()) { m_focused = true; m_since.start(); }
        else if (m_opened.elapsed() > 1500) finish(false);
        return;
    }
    if (m_since.elapsed() < 90) return;
    if (!(QGuiApplication::queryKeyboardModifiers() & (Qt::AltModifier | Qt::MetaModifier))) finish(true);
}

void Switcher::keyPressEvent(QKeyEvent* e) {
    switch (e->key()) {
    case Qt::Key_Tab: move(e->modifiers() & Qt::ShiftModifier ? -1 : 1); break;
    case Qt::Key_Backtab: move(-1); break;
    case Qt::Key_Left: case Qt::Key_Right: {       // the arrows also reach "new desktop"
        const int n = m_items.size();
        m_index = (m_index + (e->key() == Qt::Key_Left ? n - 1 : 1)) % n;
        update();
        break;
    }
    case Qt::Key_Plus: case Qt::Key_Insert: if (m_desktops) addDesktop(); break;
    case Qt::Key_Up: case Qt::Key_Down: {
        qreal scale;
        QRectF panel;
        const QVector<QRectF> r = cards(&scale, &panel);
        int columns = 0;
        while (columns < r.size() && qFuzzyCompare(r[columns].top(), r[0].top())) ++columns;
        const int to = m_index + (e->key() == Qt::Key_Up ? -columns : columns);
        if (to >= 0 && to < r.size()) { m_index = to; update(); }
        break;
    }
    case Qt::Key_Return: case Qt::Key_Enter: finish(true); break;
    case Qt::Key_Escape: finish(false); break;
    default: break;
    }
}

void Switcher::keyReleaseEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Alt || e->key() == Qt::Key_Meta) finish(true);
}

QVector<QRectF> Switcher::cards(qreal* scale, QRectF* panel) const {
    const int n = m_items.size();
    qreal s = 1.0;
    int columns = 1, rows = 1;
    for (;; s -= 0.05) {
        columns = qBound(1, int((width() * 0.9 - 2 * kPad * s + kGap * s) / ((kCardW + kGap) * s)), qMax(1, n));
        rows = (n + columns - 1) / columns;
        if (rows * (kCardH + kGap) * s - kGap * s + 2 * kPad * s <= height() * 0.9 || s <= 0.3) break;
    }
    const qreal w = kCardW * s, h = kCardH * s, gap = kGap * s, pad = kPad * s;
    *scale = s;
    *panel = QRectF(0, 0, columns * (w + gap) - gap + 2 * pad, rows * (h + gap) - gap + 2 * pad);
    panel->moveCenter(QRectF(rect()).center());
    QVector<QRectF> out;
    for (int i = 0; i < n; ++i) {
        const int row = i / columns, inRow = qMin(columns, n - row * columns);
        const qreal left = panel->center().x() - (inRow * (w + gap) - gap) / 2;     // short last row: centred
        out << QRectF(left + (i % columns) * (w + gap), panel->top() + pad + row * (h + gap), w, h);
    }
    return out;
}

int Switcher::cardAt(const QPointF& pos) const {
    qreal scale;
    QRectF panel;
    const QVector<QRectF> r = cards(&scale, &panel);
    for (int i = 0; i < r.size(); ++i)
        if (r[i].contains(pos)) return i;
    return -1;
}

void Switcher::mouseMoveEvent(QMouseEvent* e) {
    // A pointer that merely lies under a card as it appears must not steal the selection.
    if (m_pointer.x() < 0) { m_pointer = e->position(); return; }
    if (m_hover < 0 && (e->position() - m_pointer).manhattanLength() < 6) return;
    const int at = cardAt(e->position());
    m_hover = at;
    if (at >= 0) m_index = at;
    update();
}

QRectF Switcher::closeButton(const QRectF& card, qreal s) {
    return QRectF(card.right() - 30 * s, card.top() + (kHead - 20) / 2 * s, 20 * s, 20 * s);
}

void Switcher::closeWindow(int index) {
    if (m_desktops) {
        if (m_items[index].add || m_items.size() <= 2) return;    // the last desktop stays
        const QString selected = m_items[m_index].window.id;
        Shell::instance().windows->removeDesktop(m_items[index].window.id);
        loadDesktops(selected);
        m_hover = -1;
        return;
    }
    Shell::instance().windows->close(m_items[index].window.id);
    m_items.removeAt(index);
    m_hover = -1;
    if (m_items.isEmpty()) { finish(false); return; }
    if (index < m_index) --m_index;
    m_index = qMin(m_index, int(m_items.size()) - 1);
    update();
}

void Switcher::mouseReleaseEvent(QMouseEvent* e) {
    const int at = cardAt(e->position());
    if (at >= 0) {
        qreal scale;
        QRectF panel;
        const QRectF card = cards(&scale, &panel)[at];
        if (e->button() == Qt::MiddleButton || (e->button() == Qt::LeftButton && closeButton(card, scale).contains(e->position()))) {
            closeWindow(at);
            return;
        }
        if (e->button() == Qt::LeftButton && m_items[at].add) { addDesktop(); return; }
    }
    if (e->button() != Qt::LeftButton) return;
    if (at >= 0) m_index = at;
    finish(at >= 0);
}

void Switcher::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const Theme& t = Theme::instance();
    const bool blurred = Blur::active();
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), QColor(0, 0, 0, blurred ? 60 : 140));
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);

    qreal s;
    QRectF panel;
    const QVector<QRectF> r = cards(&s, &panel);
    QColor glass = t.solidColor();
    glass.setAlpha(blurred ? 140 : 215);
    p.setPen(t.borderColor());
    p.setBrush(glass);
    p.drawRoundedRect(panel, 18 * s, 18 * s);

    QFont f = font();
    f.setPixelSize(qMax(10, int(15 * s)));
    p.setFont(f);
    for (int i = 0; i < r.size(); ++i) {
        const Item& item = m_items[i];
        const QRectF card = r[i];
        QColor face = t.dark() ? QColor(24, 26, 32, 225) : QColor(250, 250, 252, 230);
        p.setPen(Qt::NoPen);
        p.setBrush(face);
        p.drawRoundedRect(card, 14 * s, 14 * s);
        if (i == m_index) {
            p.setPen(QPen(t.accent(), 3.5));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(card.adjusted(-5, -5, 5, 5), 18 * s, 18 * s);
        }
        QRectF iconRect(card.left() + 14 * s, card.top() + (kHead - 24) / 2 * s, 24 * s, 24 * s);
        if (item.add) {
            p.setPen(QPen(t.dimTextColor(), 3 * s, Qt::SolidLine, Qt::RoundCap));
            const QPointF c = card.center() - QPointF(0, 14 * s);
            p.drawLine(c - QPointF(22 * s, 0), c + QPointF(22 * s, 0));
            p.drawLine(c - QPointF(0, 22 * s), c + QPointF(0, 22 * s));
            p.setPen(t.textColor());
            p.drawText(card.adjusted(0, 0, 0, -34 * s), Qt::AlignHCenter | Qt::AlignBottom, item.window.title);
            continue;
        }
        if (!m_desktops) item.icon.paint(&p, iconRect.toRect());
        else iconRect.setRight(iconRect.left() - 10 * s);       // no header icon: the name starts there
        const QRectF title(iconRect.right() + 10 * s, card.top(), card.right() - iconRect.right() - 44 * s, kHead * s);
        p.setPen(t.textColor());
        p.drawText(title, Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(item.window.title, Qt::ElideRight, int(title.width())));

        if (i == m_hover && !item.add && !(m_desktops && m_items.size() <= 2)) {
            const QRectF button = closeButton(card, s);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(229, 57, 53));
            p.drawEllipse(button);
            const QRectF cross = button.adjusted(6 * s, 6 * s, -6 * s, -6 * s);
            p.setPen(QPen(Qt::white, 1.6 * s, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(cross.topLeft(), cross.bottomRight());
            p.drawLine(cross.topRight(), cross.bottomLeft());
        }

        const QRectF area = card.adjusted(8 * s, kHead * s, -8 * s, -8 * s);
        if (m_desktops) {
            const int room = 5, total = item.contents.size();
            for (int row = 0; row < qMin(total, room); ++row) {
                const QRectF line(area.left() + 8 * s, area.top() + row * 33 * s, area.width() - 16 * s, 30 * s);
                const bool more = row == room - 1 && total > room;
                if (!more) item.contents[row].first.paint(&p, QRectF(line.left(), line.top() + 5 * s, 20 * s, 20 * s).toRect());
                p.setPen(t.textColor());
                const QString text = more ? QString("+ %1 more").arg(total - room + 1) : item.contents[row].second;
                p.drawText(line.adjusted(30 * s, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft,
                           p.fontMetrics().elidedText(text, Qt::ElideRight, int(line.width() - 30 * s)));
            }
            if (!total) { p.setPen(t.dimTextColor()); p.drawText(area, Qt::AlignCenter, "Empty"); }
            continue;
        }
        if (item.thumb.isNull()) {                       // no image from the compositor: the app's icon
            QRectF big(0, 0, 88 * s, 88 * s);
            big.moveCenter(area.center());
            item.icon.paint(&p, big.toRect());
            continue;
        }
        QRectF picture(QPointF(), QSizeF(item.thumb.size()).scaled(area.size(), Qt::KeepAspectRatio));
        picture.moveCenter(area.center());
        QPainterPath round;
        round.addRoundedRect(picture, 9 * s, 9 * s);
        p.save();
        p.setClipPath(round);
        p.drawImage(picture, item.thumb);
        p.restore();
    }
}
