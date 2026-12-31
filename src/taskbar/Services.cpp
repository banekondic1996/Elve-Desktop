#include <QDBusServiceWatcher>
#include "Services.h"
#include "core/Apps.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"
#include "core/WindowManager.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDBusConnection>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

static bool have(const char* program) { return !QStandardPaths::findExecutable(program).isEmpty(); }

ClipboardPanel::ClipboardPanel() {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(12, 12, 12, 12);
    auto* title = new QLabel("<b>Clipboard History</b>");
    m_list = new QListWidget;
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setSpacing(3);
    m_list->setStyleSheet("QListWidget { background: transparent; border: none; outline: none; }"
                          "QListWidget::item { background: rgba(128,128,128,38); border-radius: 14px; }"
                          "QListWidget::item:hover { background: rgba(128,128,128,70); }"
                          "QListWidget::item:selected { background: rgba(176,176,176,85); }");
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* hint = new QLabel("Enter or 1–9 pastes, Delete removes");
    auto* clear = new QPushButton("Clear all");
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(hint, 1);
    bottom->addWidget(clear);
    v->addWidget(title);
    v->addWidget(m_list, 1);
    v->addLayout(bottom);
    connect(clear, &QPushButton::clicked, this, [this] { m_clips.clear(); fill(); });
    connect(m_list, &QListWidget::itemClicked, this, [this] { paste(m_list->currentRow()); });
    m_list->installEventFilter(this);
    setFocusProxy(m_list);

    // Wayland hides the clipboard from unfocused clients, so let wl-paste announce changes
    // (data-control). It is event driven; X11/XWayland uses Qt's signal.
    if (Surface::mode() == Surface::Mode::LayerShell && have("wl-paste")) {
        auto* watch = new QProcess(this);
        connect(watch, &QProcess::readyReadStandardOutput, this, [this, watch] { watch->readAll(); capture(); });
        watch->start("wl-paste", {"--watch", "echo"});
        connect(qApp, &QCoreApplication::aboutToQuit, watch, [watch] { watch->kill(); watch->waitForFinished(500); });
    } else {
        connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &ClipboardPanel::capture);
    }
}

void ClipboardPanel::add(const Clip& c) {
    for (int i = 0; i < m_clips.size(); ++i)
        if (m_clips[i].text == c.text && m_clips[i].png == c.png) { m_clips.removeAt(i); break; }
    m_clips.prepend(c);
    while (m_clips.size() > 30) m_clips.removeLast();
    qsizetype bytes = 0;                                   // and at most 24 MB of pictures
    for (int i = 0; i < m_clips.size(); ++i) {
        bytes += m_clips[i].png.size();
        if (i > 0 && bytes > 24 * 1024 * 1024) { m_clips.resize(i); break; }
    }
    if (isVisible()) fill();
}

void ClipboardPanel::addImage(const QByteArray& data, bool isPng, QImage picture) {
    if (picture.isNull()) picture = QImage::fromData(data);
    if (picture.isNull()) return;
    QByteArray png = isPng ? data : QByteArray();
    if (png.isEmpty()) {
        QBuffer b(&png);
        b.open(QIODevice::WriteOnly);
        picture.save(&b, "PNG");
    }
    add({{}, png, picture.scaled(320, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation)});
}

void ClipboardPanel::capture() {
    if (Surface::mode() == Surface::Mode::LayerShell && have("wl-paste")) {
        auto* p = new QProcess(this);
        connect(p, &QProcess::finished, this, [this, p] {
            const bool image = p->arguments().value(1).startsWith("image/");
            const QByteArray data = p->readAllStandardOutput();
            p->deleteLater();
            if (data.isEmpty() || data.size() > 16 * 1024 * 1024) return;
            if (image) addImage(data, p->arguments().value(1) == "image/png");
            else add({QString::fromUtf8(data), {}, {}});
        });
        auto* types = new QProcess(this);
        connect(types, &QProcess::finished, this, [types, p] {
            const QByteArray t = types->readAllStandardOutput();
            types->deleteLater();
            QString picture;                  // PNG if offered, else whatever image format there is
            for (const QByteArray& type : t.split('\n'))
                if (type.startsWith("image/") && (picture.isEmpty() || type == "image/png")) picture = QString::fromLatin1(type);
            if (!picture.isEmpty()) p->start("wl-paste", {"--type", picture});
            else if (t.contains("text/")) p->start("wl-paste", {"--no-newline", "--type", "text"});
            else p->deleteLater();
        });
        types->start("wl-paste", {"--list-types"});
        return;
    }
    const QMimeData* m = QApplication::clipboard()->mimeData();
    if (!m) return;
    if (m->hasImage()) addImage({}, false, QApplication::clipboard()->image());
    else if (m->hasText() && !m->text().isEmpty()) add({m->text(), {}, {}});
}

void ClipboardPanel::aboutToShow() {
    fill();
    m_list->setFocus();
}

void ClipboardPanel::fill() {
    m_list->clear();
    for (int i = 0; i < m_clips.size(); ++i) {
        const Clip& c = m_clips[i];
        auto* item = new QListWidgetItem(m_list);
        auto* row = new QWidget;
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(14, 8, 8, 8);
        auto* body = new QLabel;
        body->setTextFormat(Qt::PlainText);
        body->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        if (!c.png.isEmpty()) {
            QPixmap pm = QPixmap::fromImage(c.thumb);
            body->setPixmap(pm);
            body->setFixedHeight(pm.height());
        } else {
            QStringList lines = c.text.left(400).trimmed().split('\n').mid(0, 3);
            for (QString& line : lines) line = body->fontMetrics().elidedText(line.simplified(), Qt::ElideRight, 370);
            body->setText(lines.join('\n'));
        }
        auto* remove = new QToolButton;
        remove->setText("✕");
        remove->setToolTip("Delete");
        remove->setFixedSize(26, 26);
        remove->setStyleSheet("QToolButton { border: none; border-radius: 13px; background: transparent; }"
                              "QToolButton:hover { background: #e05050; color: white; }");
        connect(remove, &QToolButton::clicked, this, [this, i] {
            // Deferred: rebuilding the list deletes the button that is being clicked.
            QTimer::singleShot(0, this, [this, i] {
                if (i < m_clips.size()) { m_clips.removeAt(i); fill(); }
            });
        });
        h->addWidget(body, 1);
        h->addWidget(remove);
        item->setSizeHint({100, qMax(44, c.png.isEmpty() ? row->sizeHint().height() : body->height() + 16)});
        m_list->setItemWidget(item, row);
    }
    if (m_clips.isEmpty()) (new QListWidgetItem("Nothing copied yet", m_list))->setFlags(Qt::NoItemFlags);
    else m_list->setCurrentRow(0);
}

void ClipboardPanel::keyPressEvent(QKeyEvent* e) {
    if (e->key() >= Qt::Key_1 && e->key() <= Qt::Key_9) paste(e->key() - Qt::Key_1);
    else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) paste(m_list->currentRow());
    else if (e->key() == Qt::Key_Delete && m_list->currentRow() >= 0 && m_list->currentRow() < m_clips.size()) {
        m_clips.removeAt(m_list->currentRow());
        fill();
    } else Popup::keyPressEvent(e);
}

void ClipboardPanel::paste(int index) {
    if (index < 0 || index >= m_clips.size()) return;
    const Clip c = m_clips[index];
    if (Surface::mode() == Surface::Mode::LayerShell && have("wl-copy")) {
        auto* p = new QProcess(this);
        connect(p, &QProcess::finished, p, &QObject::deleteLater);
        p->start("wl-copy", c.png.isEmpty() ? QStringList{} : QStringList{"--type", "image/png"});
        p->write(c.png.isEmpty() ? c.text.toUtf8() : c.png);
        p->closeWriteChannel();
    } else if (!c.png.isEmpty()) {
        QApplication::clipboard()->setImage(QImage::fromData(c.png, "PNG"));
    } else {
        QApplication::clipboard()->setText(c.text);
    }
    requestClose();
    if (!m_return.isEmpty() && Shell::instance().windows) Shell::instance().windows->activate(m_return);
    QTimer::singleShot(260, this, [] {
        AppDb::launchCommand("wtype -M ctrl v -m ctrl 2>/dev/null || ydotool key 29:1 47:1 47:0 29:0 2>/dev/null"
                             " || xdotool key --clearmodifiers ctrl+v 2>/dev/null");
    });
}

// ── Notifications ───────────────────────────────────────────────────────────
Notifications::Notifications(QObject* parent) : QObject(parent) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.registerObject("/org/freedesktop/Notifications", this,
                       QDBusConnection::ExportScriptableSlots | QDBusConnection::ExportScriptableSignals);
    const QString name = "org.freedesktop.Notifications";
    QProcess::execute("pkill", {"-x", "mako"});       // the old notification host
    auto claim = [name] { QDBusConnection::sessionBus().registerService(name); };
    auto* freed = new QDBusServiceWatcher(name, bus, QDBusServiceWatcher::WatchForUnregistration, this);
    connect(freed, &QDBusServiceWatcher::serviceUnregistered, this, claim);
    claim();
}
Notifications::~Notifications() { delete m_window; }

uint Notifications::Notify(const QString& app, uint replaces, const QString& icon, const QString& summary,
                           const QString& body, const QStringList& actions, const QVariantMap& hints, int timeout) {
    const uint id = replaces ? replaces : ++m_next;
    const int urgency = hints.value("urgency", 1).toInt();
    if (Shell::instance().dnd() && urgency < 2) return id;
    dismiss(id, 0);

    Surface::Spec s;
    s.layer = Surface::Layer::Overlay;
    s.anchors = Qt::TopEdge | Qt::LeftEdge;
    s.margins = {16, 16, 0, 0};
    s.scope = "elve-notifications";
    if (!m_window) {
        m_window = new QWidget;
        m_layout = new QVBoxLayout(m_window);
        m_layout->setContentsMargins(0, 0, 0, 0);
        s.size = {360, 90};
        Surface::configure(m_window, s);
    }

    class Card : public QFrame {
    public:
        std::function<void()> clicked;
        void mouseReleaseEvent(QMouseEvent*) override { clicked(); }
        void paintEvent(QPaintEvent*) override {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Theme::instance().borderColor());
            p.setPen(QColor(255, 255, 255, 46));
            p.setBrush(QColor(30, 30, 34, 247));
            p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 12, 12);
        }
    };
    auto* card = new Card;
    card->setStyleSheet("QLabel { color: white; font-size: 13px; }");
    card->setFixedWidth(360);
    card->clicked = [this, id, actions] {
        if (actions.contains("default")) emit ActionInvoked(id, "default");
        dismiss(id, 2);
    };
    auto* h = new QHBoxLayout(card);
    h->setContentsMargins(12, 10, 12, 10);
    auto* pic = new QLabel;
    pic->setFixedSize(36, 36);
    pic->setPixmap(AppDb::icon(icon.startsWith("file://") ? icon.mid(7) : (icon.isEmpty() ? app.toLower() : icon)).pixmap(36, 36));
    h->addWidget(pic, 0, Qt::AlignTop);
    auto* v = new QVBoxLayout;
    auto* title = new QLabel(summary);
    title->setTextFormat(Qt::PlainText);
    title->setStyleSheet("font-weight: bold");
    title->setWordWrap(true);
    v->addWidget(title);
    if (!body.isEmpty()) {
        auto* text = new QLabel(body.left(400));
        text->setTextFormat(Qt::PlainText);
        text->setWordWrap(true);
        v->addWidget(text);
    }
    auto* row = new QHBoxLayout;
    for (int i = 0; i + 1 < actions.size(); i += 2) {
        if (actions[i] == "default") continue;
        auto* b = new QPushButton(actions[i + 1]);
        connect(b, &QPushButton::clicked, this, [this, id, key = actions[i]] { emit ActionInvoked(id, key); dismiss(id, 2); });
        row->addWidget(b);
    }
    row->addStretch();
    v->addLayout(row);
    h->setSpacing(12);
    title->setMinimumWidth(280);
    h->addLayout(v, 1);
    m_cards.insert(id, card);
    m_layout->addWidget(card);
    arrange();
    if (urgency < 2 && timeout != 0)
        QTimer::singleShot(timeout > 0 ? timeout : 5000, card, [this, id] { dismiss(id, 1); });
    return id;
}

void Notifications::CloseNotification(uint id) { dismiss(id, 3); }

void Notifications::dismiss(uint id, uint reason) {
    QWidget* card = m_cards.take(id);
    if (!card) return;
    m_layout->removeWidget(card);
    card->hide();
    card->deleteLater();
    if (reason) emit NotificationClosed(id, reason);
    arrange();
}

void Notifications::arrange() {
    if (m_cards.isEmpty()) { m_window->hide(); return; }
    m_layout->activate();
    Surface::Spec s;
    s.layer = Surface::Layer::Overlay;
    s.anchors = Qt::TopEdge | Qt::LeftEdge;
    s.margins = {16, 16, 0, 0};
    s.scope = "elve-notifications";
    int height = 0;
    for (QWidget* c : std::as_const(m_cards)) height += c->layout()->totalHeightForWidth(360) + m_layout->spacing();
    s.size = {360, height};
    Surface::update(m_window, s);
    m_window->show();
}
