#include "Preview.h"
#include "core/Blur.h"
#include "core/Popup.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QDragEnterEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QToolButton>
#include <QVBoxLayout>
#include <fcntl.h>
#include <poll.h>
#include <thread>
#include <unistd.h>

namespace {

const QSize kThumb(208, 124);

class Panel : public QWidget {
public:
    QTimer* closer = nullptr;
    Panel() { setAcceptDrops(true); }
    void dragEnterEvent(QDragEnterEvent* e) override { closer->stop(); e->acceptProposedAction(); }
    void dragLeaveEvent(QDragLeaveEvent*) override { closer->start(); }
    void enterEvent(QEnterEvent*) override { closer->stop(); }
    void leaveEvent(QEvent*) override { closer->start(); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Theme::instance().borderColor());
        p.setBrush(Theme::instance().solidColor());
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 12, 12);
    }
};

class Card : public QWidget {
public:
    std::function<void()> clicked, draggedOver;
    QTimer* closer = nullptr;
    QTimer dwell;
    Card() {
        setAcceptDrops(true);
        dwell.setSingleShot(true);
        dwell.setInterval(450);
        QObject::connect(&dwell, &QTimer::timeout, this, [this] { draggedOver(); });
    }
    // A file held over a thumbnail focuses that window, so it can be dropped into it.
    void dragEnterEvent(QDragEnterEvent* e) override { closer->stop(); dwell.start(); e->acceptProposedAction(); }
    void dragLeaveEvent(QDragLeaveEvent*) override { dwell.stop(); closer->start(); }
    void mouseReleaseEvent(QMouseEvent* e) override { if (e->button() == Qt::LeftButton) clicked(); }
    void paintEvent(QPaintEvent*) override {
        if (!underMouse()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(128, 128, 128, 55));
        p.drawRoundedRect(rect(), 8, 8);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
};
}

Preview::Preview(QObject* parent) : QObject(parent) {
    m_open.setSingleShot(true);
    m_open.setInterval(350);
    m_close.setSingleShot(true);
    m_close.setInterval(300);
    connect(&m_open, &QTimer::timeout, this, [this] { show(); });
    connect(&m_close, &QTimer::timeout, this, [this] { hideNow(); });
}

Preview::~Preview() { delete m_window; }

void Preview::enter(const QList<WinInfo>& windows, const QIcon& icon, const QString& barPosition, int along, const QSize& screen) {
    m_close.stop();
    m_windows = windows;
    m_icon = icon;
    m_position = barPosition;
    m_along = along;
    m_screen = screen;
    if (m_window) show();      // already open: move to this button at once
    else m_open.start();
}

void Preview::leave() {
    m_open.stop();
    if (m_window) m_close.start();
}

void Preview::hideNow() {
    m_open.stop();
    m_close.stop();
    if (!m_window) return;
    m_window->hide();
    m_window->deleteLater();
    m_window = nullptr;
}

void Preview::show() {
    hideNow();
    if (Shell::instance().panels->anyOpen()) return;
    auto* panel = new Panel;
    panel->closer = &m_close;
    m_window = panel;
    auto* row = new QHBoxLayout(panel);
    row->setContentsMargins(8, 8, 8, 8);
    row->setSpacing(6);
    const int count = qMin<int>(m_windows.size(), qMax(1, (m_screen.width() - 40) / (kThumb.width() + 18)));
    for (int i = 0; i < count; ++i) {
        const WinInfo w = m_windows[i];
        auto* card = new Card;
        auto* v = new QVBoxLayout(card);
        v->setContentsMargins(6, 6, 6, 6);
        v->setSpacing(6);
        auto* head = new QHBoxLayout;
        auto* title = new QLabel;
        title->setTextFormat(Qt::PlainText);
        title->setText(title->fontMetrics().elidedText(w.title, Qt::ElideRight, kThumb.width() - 30));
        auto* close = new QToolButton;
        close->setText("✕");
        close->setStyleSheet("QToolButton { border: none; border-radius: 9px; min-width: 18px; min-height: 18px; }"
                             "QToolButton:hover { background: #e05050; color: white; }");
        head->addWidget(title, 1);
        head->addWidget(close);
        v->addLayout(head);
        auto* picture = new QLabel;
        picture->setFixedSize(kThumb);
        picture->setAlignment(Qt::AlignCenter);
        picture->setPixmap(m_icon.pixmap(48, 48));       // stays if the compositor gives no image
        v->addWidget(picture);
        const QString id = w.id;
        card->clicked = [this, id] { hideNow(); Shell::instance().windows->activate(id); };
        card->closer = &m_close;
        card->draggedOver = [this, id] {
            Shell::instance().windows->dragActivate(id);     // stays open to choose another
        };
        connect(close, &QToolButton::clicked, this, [this, id] { hideNow(); Shell::instance().windows->close(id); });
        row->addWidget(card);
        if (Shell::instance().windows->name() == "kwin") {
            QPointer<QLabel> label(picture);
            captureWindow(id, kThumb, this, [label](const QImage& image) { if (label) label->setPixmap(QPixmap::fromImage(image)); });
        }
    }

    const QSize size = panel->sizeHint();
    Surface::Spec s;
    s.layer = Surface::Layer::Overlay;
    s.scope = "elve-preview";
    s.size = size;
    const bool vertical = m_position == "left" || m_position == "right";
    const int room = (vertical ? m_screen.height() - size.height() : m_screen.width() - size.width()) - 8;
    const int start = qBound(8, m_along - (vertical ? size.height() : size.width()) / 2, qMax(8, room));
    if (m_position == "top") { s.anchors = Qt::TopEdge | Qt::LeftEdge; s.margins = {start, 8, 0, 0}; }
    else if (m_position == "left") { s.anchors = Qt::LeftEdge | Qt::TopEdge; s.margins = {8, start, 0, 0}; }
    else if (m_position == "right") { s.anchors = Qt::RightEdge | Qt::TopEdge; s.margins = {0, start, 8, 0}; }
    else { s.anchors = Qt::BottomEdge | Qt::LeftEdge; s.margins = {start, 0, 0, 8}; }
    Surface::configure(panel, s);
    Blur::attach(panel, [panel] { return Blur::rounded(panel->rect(), 12); });
    panel->show();
}

// KWin writes the raw window image into a pipe (needs the permission in org.elve.Shell.desktop).
void captureWindow(const QString& id, const QSize& bounds, QObject* context, std::function<void(const QImage&)> done) {
    int fds[2];
    if (::pipe2(fds, O_CLOEXEC) != 0) return;
    QDBusMessage m = QDBusMessage::createMethodCall("org.kde.KWin.ScreenShot2", "/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2",
                                                    "CaptureWindow");
    m << id << QVariantMap{{"include-decoration", true}} << QVariant::fromValue(QDBusUnixFileDescriptor(fds[1]));
    QDBusPendingCall pending = QDBusConnection::sessionBus().asyncCall(m, 3000);
    ::close(fds[1]);
    // The pending call keeps its own copy of the write end, so end-of-file never comes:
    // take the size from the reply and read exactly that much.
    auto* watcher = new QDBusPendingCallWatcher(pending, context);
    QPointer<QObject> alive(context);
    const int fd = fds[0];
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context, [fd, alive, bounds, done](QDBusPendingCallWatcher* finished) {
        finished->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *finished;
        const QVariantMap r = reply.isError() ? QVariantMap() : reply.value();
        const int w = r["width"].toInt(), h = r["height"].toInt(), stride = r["stride"].toInt();
        const auto format = QImage::Format(r["format"].toUInt());
        const qint64 size = qint64(stride) * h;
        if (reply.isError() || w <= 0 || h <= 0 || stride <= 0 || size > (256 << 20)) {
            if (reply.isError()) qWarning("window thumbnail: %s", qPrintable(reply.error().name() + " " + reply.error().message()));
            ::close(fd);
            return;
        }
        std::thread([fd, alive, bounds, done, w, h, stride, format, size] {
            QByteArray data(size, Qt::Uninitialized);
            qint64 got = 0;
            pollfd ready{fd, POLLIN, 0};
            while (got < size && ::poll(&ready, 1, 3000) > 0) {
                const ssize_t n = ::read(fd, data.data() + got, size - got);
                if (n <= 0) break;
                got += n;
            }
            ::close(fd);
            if (got < size || !qApp) return;
            QMetaObject::invokeMethod(qApp, [data, alive, bounds, done, w, h, stride, format] {
                if (!alive) return;
                const QImage image(reinterpret_cast<const uchar*>(data.constData()), w, h, stride, format);
                done(image.scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            }, Qt::QueuedConnection);
        }).detach();
    });
}
