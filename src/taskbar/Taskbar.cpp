#include <functional>
#include <QSpacerItem>
#include <QContextMenuEvent>
#include "Taskbar.h"
#include "Preview.h"
#include "Switcher.h"
#include "Modules.h"
#include "Services.h"
#include "Tray.h"
#include "core/Blur.h"
#include "core/Config.h"
#include "core/Popup.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"

#include <QApplication>
#include <QBoxLayout>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QNetworkInformation>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QTimer>
#include <QUrl>
#include <QWindow>

// ── BarButton ───────────────────────────────────────────────────────────────
BarButton::BarButton(QWidget* parent) : QToolButton(parent) {
    setAcceptDrops(true);
    setFocusPolicy(Qt::NoFocus);
}
void BarButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const Theme& t = Theme::instance();
    p.setOpacity(dimmed && !qApp->property("elveNoFade").toBool() ? 0.5 : 1.0);
    const bool hot = underMouse() || isDown();
    const bool modern = qApp->property("elveModern").toBool();
    const QColor ink = t.dark() ? QColor(255, 255, 255) : QColor(0, 0, 0);
    const QString active = qApp->property("elveActive").toString();   // how the window in front shows
    const bool tinted = focusedApp && active != "glow" && active != "dots";
    const QColor mark = focusedApp && active == "dots" ? t.accent() : t.dimTextColor();
    // A soft ring: strokes following the button's shape, strongest just inside the edge.
    auto glow = [&](qreal radius) {
        if (!focusedApp || active != "glow") return;
        static const int alphas[] = {22, 55, 90, 70, 45, 24, 10};
        p.setBrush(Qt::NoBrush);
        for (int i = 0; i < 7; ++i) {
            QColor c = ink;
            c.setAlpha(alphas[i]);
            p.setPen(QPen(c, 1.15));
            const qreal in = 0.5 + i;
            p.drawRoundedRect(QRectF(rect()).adjusted(in, in, -in, -in), qMax(0.0, radius - i), qMax(0.0, radius - i));
        }
    };
    if (modern) {
        if (property("sliver").toBool()) {                    // Show Desktop: a slim handle
            QColor c = ink;
            c.setAlpha(hot ? 190 : 70);
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawRoundedRect(QRectF(width() / 2.0 - 2, 2, 4, height() - 4), 2, 2);
            return;
        }
        QColor c = ink;                                       // flat until hovered; a ring when in front
        c.setAlpha(hot ? 34 : 0);
        if (tinted) { c = t.accent(); c.setAlpha(hot ? 80 : 55); }
        const qreal r = qMin(width(), height()) * 0.32 * t.roundness() / 100.0;
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(rect(), r, r);
        glow(r);
    } else if (!flat || hot || focusedApp) {
        QColor fill = hot ? QColor(105, 105, 105) : t.pillColor();
        if (tinted) { fill = t.accent(); fill.setAlpha(hot ? 130 : 95); }
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        const qreal r = qMin(width(), height()) / 2.0 * t.roundness() / 100.0;
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), r, r);
        glow(r);
    }
    if (!icon().isNull()) {
        // Centre on the exact middle: whole-pixel rects drift off it at odd sizes and 110% scaling.
        const QPixmap pm = icon().pixmap(iconSize(), devicePixelRatioF());
        const QSizeF size = pm.deviceIndependentSize().scaled(QSizeF(iconSize()), Qt::KeepAspectRatio);
        p.drawPixmap(QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size), pm, pm.rect());
    } else if (modern && property("twoLine").toBool() && text().contains('\n')) {
        QFont f = font();                                     // time over date
        f.setPixelSize(qBound(11, height() / 2, 17));
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(t.textColor());
        p.drawText(QRect(0, 0, width(), height() * 56 / 100), Qt::AlignHCenter | Qt::AlignBottom, text().section('\n', 0, 0));
        f.setPixelSize(qBound(9, height() / 3, 12));
        f.setWeight(QFont::Normal);
        p.setFont(f);
        p.setPen(t.dimTextColor());
        p.drawText(QRect(0, height() * 58 / 100, width(), height() * 42 / 100), Qt::AlignHCenter | Qt::AlignTop, text().section('\n', 1));
    } else {
        p.setPen(t.textColor());
        p.drawText(rect(), Qt::AlignCenter, text());
    }
    p.setOpacity(1.0);
    if (windowCount > 0 && modern) {             // running marker: a bar, long when in front
        const qreal w = focusedApp ? 14 : windowCount > 1 ? 9 : 5;
        p.setPen(Qt::NoPen);
        p.setBrush(mark);
        p.drawRoundedRect(QRectF((width() - w) / 2, height() - 3, w, 3), 1.5, 1.5);
    } else if (windowCount > 0) {                // running marker: up to three dots
        p.setPen(Qt::NoPen);
        p.setBrush(mark);
        const int n = qMin(windowCount, 3);
        for (int i = 0; i < n; ++i)
            p.drawEllipse(QPointF(width() / 2.0 + (i - (n - 1) / 2.0) * 6, height() - 1.5), 1.5, 1.5);
    }
}
void BarButton::contextMenuEvent(QContextMenuEvent* e) { e->accept(); }   // not the bar's menu too
void BarButton::enterEvent(QEnterEvent* e) { QToolButton::enterEvent(e); emit hovered(true); }
void BarButton::leaveEvent(QEvent* e) { QToolButton::leaveEvent(e); emit hovered(false); }
void BarButton::mousePressEvent(QMouseEvent* e) {
    emit hovered(false);
    m_press = e->position().toPoint();
    m_dragging = false;
    if (e->button() == Qt::RightButton) emit rightClicked(e->globalPosition().toPoint());
    else if (e->button() == Qt::MiddleButton) emit middleClicked();
    else QToolButton::mousePressEvent(e);
}
void BarButton::mouseMoveEvent(QMouseEvent* e) {
    if ((e->buttons() & Qt::LeftButton) && !key.isEmpty()
        && (m_dragging || (e->position().toPoint() - m_press).manhattanLength() > 12)) {
        m_dragging = true;
        setDown(false);
        emit dragged(e->globalPosition().toPoint());
        return;
    }
    QToolButton::mouseMoveEvent(e);
}
void BarButton::mouseReleaseEvent(QMouseEvent* e) {
    if (m_dragging) { m_dragging = false; setDown(false); emit dragFinished(); return; }
    QToolButton::mouseReleaseEvent(e);
}
void BarButton::dragEnterEvent(QDragEnterEvent* e) {
    if (!e->mimeData()->hasUrls()) return;
    e->acceptProposedAction();
    emit dragHover(true);
}
void BarButton::dragLeaveEvent(QDragLeaveEvent*) { emit dragHover(false); }
void BarButton::dropEvent(QDropEvent* e) {
    emit dragHover(false);
    QStringList files;
    for (const QUrl& u : e->mimeData()->urls()) files << (u.isLocalFile() ? u.toLocalFile() : u.toString());
    emit filesDropped(files);
    e->acceptProposedAction();
}

static QJsonObject pinRecord(const QString& name, const QString& exec, const QString& icon, const QString& desktopId) {
    return {{"name", name}, {"exec", exec}, {"args", ""}, {"iconPath", icon}, {"icon", icon},
            {"desktopFile", desktopId}, {"appId", desktopId}};
}

// The shell's own glyphs are dark on transparent (except the app-menu one): invert on dark bars.
static QIcon themedAsset(const QString& path) {
    QImage img(path);
    if (Theme::instance().dark() && !path.endsWith("apps.png")) img.invertPixels(QImage::InvertRgb);
    return QIcon(QPixmap::fromImage(img));
}

// ── Windows ─────────────────────────────────────────────────────────────────
class BarWindow : public QWidget {
public:
    Taskbar* bar;
    QTimer hideTimer;
    explicit BarWindow(Taskbar* b) : bar(b) {
        hideTimer.setSingleShot(true);
        hideTimer.setInterval(600);
        QObject::connect(&hideTimer, &QTimer::timeout, this, [this] {
            if (Shell::instance().panels->anyOpen() || QApplication::activePopupWidget()) hideTimer.start();
            else bar->setAutoHidden(true);
        });
        setAcceptDrops(true);
    }
    void enterEvent(QEnterEvent*) override {
        hideTimer.stop();
        if (bar->m_settings["autoHide"].toBool()) bar->setAutoHidden(false);
    }
    void leaveEvent(QEvent*) override {
        if (bar->m_settings["autoHide"].toBool()) hideTimer.start();
    }
    void contextMenuEvent(QContextMenuEvent* e) override { bar->barMenu(e->globalPos()); }
    // A click on empty bar space dismisses whatever panel is open.
    void mousePressEvent(QMouseEvent*) override { Shell::instance().panels->closeAll(); }
    // A file dropped on empty taskbar space is pinned.
    void dragEnterEvent(QDragEnterEvent* e) override { if (e->mimeData()->hasUrls()) e->acceptProposedAction(); }
    void dropEvent(QDropEvent* e) override {
        for (const QUrl& u : e->mimeData()->urls())
            if (u.isLocalFile()) bar->pinFile(u.toLocalFile());
    }
};

class BarSurface : public QWidget {
public:
    int radius = 0;
    std::function<void()> relaid;
    using QWidget::QWidget;
    bool event(QEvent* e) override {
        const bool handled = QWidget::event(e);
        if (e->type() == QEvent::LayoutRequest && relaid) relaid();
        return handled;
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        // Replace what was there: the bar is translucent, so anything left in the buffer shows
        // through as a second, ghost bar.
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(rect(), Qt::transparent);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.setPen(Qt::NoPen);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Theme::instance().panelColor());
        p.drawRoundedRect(rect(), radius, radius);
    }
};

// The rounded group holding the network indicator and tray icons.
class Pill : public QWidget {
public:
    using QWidget::QWidget;
    void paintEvent(QPaintEvent*) override {
        if (qApp->property("elveModern").toBool()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::instance().pillColor());
        const qreal r = qMin(width(), height()) / 2.0 * Theme::instance().roundness() / 100.0;
        p.drawRoundedRect(rect(), r, r);
    }
};

class Tint : public QWidget {
    void paintEvent(QPaintEvent*) override {
        QPainter(this).fillRect(rect(), QColor(68, 46, 0, 33));
    }
};

// ── Taskbar ─────────────────────────────────────────────────────────────────
Taskbar::Taskbar() {
    loadState();
    Shell& shell = Shell::instance();
    m_preview = new Preview(this);
    buildBar();

    m_edgy = Modules::createEdgy(this);
    Modules::createVolumeOsd(this);
    new Notifications(this);
    m_panels["clipboard"] = new ClipboardPanel;      // created now so it records from the start

    connect(shell.windows, &WindowManager::changed, this, [this] {
        for (const WinInfo& w : Shell::instance().windows->windows())
            if (w.focused && w.id != m_lastFocused) {
                m_mru.removeAll(w.id);
                m_mru.prepend(w.id);
                m_lastFocused = w.id;
                Shell::instance().panels->closeAll();    // another window took over
            }
        rebuildTasks();
    });
    connect(shell.windows, &WindowManager::shortcut, this, &Taskbar::onShortcut);
    connect(&shell, &Shell::shortcut, this, &Taskbar::onShortcut);
    connect(&shell, &Shell::pinAppRequested, this, &Taskbar::pinDesktopId);
    connect(&shell, &Shell::pinCommandRequested, this,
            [this](const QString& name, const QString& exec, const QString& icon, const QString& id) {
        for (int i = m_pins.size() - 1; i >= 0; --i)
            if (pinKey(m_pins[i].toObject()) == id) m_pins.removeAt(i);
        m_pins.append(pinRecord(name, exec, icon, id));
        savePins();
    });
    connect(&AppDb::instance(), &AppDb::changed, this, [this] { m_keyCache.clear(); rebuildTasks(); });
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        for (BarButton* b : std::as_const(m_fixed))
            if (const QString a = b->property("asset").toString(); !a.isEmpty()) b->setIcon(themedAsset(a));
        m_window->update();
        m_bar->update();
        for (QWidget* w : m_bar->findChildren<QWidget*>()) w->update();
        updateBattery();
    });
    connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, [this] { applyGeometry(); });
    connect(QGuiApplication::primaryScreen(), &QScreen::geometryChanged, this, [this] { applyGeometry(); });
    connect(&shell, &Shell::nightLightChanged, this, [this](bool on) {
        if (!m_overlay) {
            m_overlay = new Tint;
            Surface::Spec s;
            s.layer = Surface::Layer::Overlay;
            s.anchors = Qt::LeftEdge | Qt::RightEdge | Qt::TopEdge | Qt::BottomEdge;
            s.exclusiveZone = -1;
            s.clickThrough = true;
            s.scope = "elve-nightlight";
            Surface::configure(m_overlay, s);
        }
        m_overlay->setVisible(on);
    });

    rebuildTasks();
    applyGeometry();
    m_window->show();
    if (m_settings["autoHide"].toBool()) QTimer::singleShot(1500, this, [this] { setAutoHidden(true); });
}

Taskbar::~Taskbar() {
    Shell::instance().windows->setReservation("bottom", 0);
    delete m_overlay;
    delete m_window;
    qDeleteAll(m_panels);
}

void Taskbar::buildBar() {
    auto* window = new BarWindow(this);
    m_window = window;
    m_window->setWindowTitle("elve-taskbar");
    m_bar = new BarSurface(m_window);
    m_layout = new QBoxLayout(QBoxLayout::LeftToRight, m_bar);
    m_layout->setSpacing(6);

    auto button = [this](const QString& icon, const QString& tip) {
        auto* b = new BarButton(m_bar);
        if (!icon.isEmpty()) {
            b->setProperty("asset", icon);
            b->setIcon(themedAsset(icon));
        }
        b->setToolTip(tip);
        m_fixed << b;
        return b;
    };

    auto* menu = button(":/assets/apps.png", "Applications");
    connect(menu, &BarButton::clicked, this, [this, menu] { togglePanel("appmenu", menu); });

    auto* pill = new Pill(m_bar);
    m_pill = pill;
    m_trayLayout = new QBoxLayout(QBoxLayout::LeftToRight, pill);
    m_trayLayout->setContentsMargins(8, 0, 8, 0);
    m_trayLayout->setSpacing(2);
    auto* net = button(QString(), "Network");
    net->setParent(pill);
    net->flat = true;
    if (QNetworkInformation::loadDefaultBackend()) {
        auto* info = QNetworkInformation::instance();
        auto show = [net, info] {
            const bool ok = info->reachability() == QNetworkInformation::Reachability::Online
                            || info->reachability() == QNetworkInformation::Reachability::Unknown;
            net->setText(ok ? "🌐" : "⚠");
            net->setToolTip(ok ? "Internet: connected" : "No internet connection");
        };
        connect(info, &QNetworkInformation::reachabilityChanged, net, show);
        show();
    } else {
        net->setText("🌐");
    }
    connect(net, &BarButton::clicked, this, [this, net] { togglePanel("control", net); });
    m_trayLayout->addWidget(net, 0, Qt::AlignCenter);
    m_battery = button(QString(), "Battery");
    m_battery->setParent(pill);
    m_battery->flat = true;
    m_battery->hide();
    connect(m_battery, &BarButton::clicked, this, [this] { togglePanel("control", m_battery); });
    m_trayLayout->addWidget(m_battery, 0, Qt::AlignCenter);
    auto* power = new QTimer(this);
    connect(power, &QTimer::timeout, this, [this] { updateBattery(); });
    power->start(30000);
    updateBattery();
    m_tray = new Tray(pill);
    m_trayLayout->addWidget(m_tray, 0, Qt::AlignCenter);
    m_trayLayout->insertWidget(0, m_tray->overflowButton(), 0, Qt::AlignCenter);   // the arrow leads the pill

    auto* control = button(":/assets/toggle.png", "Control center");
    connect(control, &BarButton::clicked, this, [this, control] { togglePanel("control", control); });
    m_control = control;

    auto* side = button(":/assets/sidebar.png", "Edgy sidebar on/off");
    side->setObjectName("edgy");
    connect(side, &BarButton::clicked, this, [this, side] {
        QMetaObject::invokeMethod(m_edgy, "toggleEnabled");
    });
    m_side = side;

    auto* find = button(":/assets/search.png", "Search");
    connect(find, &BarButton::clicked, this, [this] { showPanel("search"); });
    m_find = find;

    m_taskArea = new QWidget(m_bar);
    m_taskLayout = new QBoxLayout(QBoxLayout::LeftToRight, m_taskArea);
    m_taskLayout->setContentsMargins(0, 0, 0, 0);
    m_taskLayout->setSpacing(5);
    m_taskLayout->addStretch();
    m_taskLayout->addWidget(menu, 0, Qt::AlignCenter);
    m_taskLayout->addStretch();

    m_keyboard = Modules::createKeyboardLayoutButton(m_bar);

    m_clock = new BarButton(m_bar);
    connect(m_clock, &QToolButton::clicked, this, [this] { togglePanel("calendar", m_clock); });
    connect(static_cast<BarButton*>(m_clock), &BarButton::rightClicked, this, &Taskbar::clockMenu);

    m_desk = button(QString(), "Show Desktop");
    connect(m_desk, &BarButton::clicked, this, &Taskbar::showDesktop);
    auto* surface = static_cast<BarSurface*>(m_bar);
    surface->relaid = [this] { settleBar(); };
    arrangeBar();

    Surface::Spec s;
    s.anchors = Qt::LeftEdge | Qt::RightEdge | Qt::BottomEdge;
    s.size = {100, 43};
    s.exclusiveZone = 43;
    s.scope = "elve-taskbar";
    Surface::configure(m_window, s);
    Blur::attach(m_window, [this] {
        if (m_bar->isHidden()) return QRegion();
        return Blur::rounded(m_bar->geometry(), modern() ? 0 : setting("radius", 0));
    });

    auto* tick = new QTimer(this);
    tick->setSingleShot(true);
    connect(tick, &QTimer::timeout, this, [this, tick] {
        updateClock();
        tick->start(60000 - QTime::currentTime().msecsSinceStartOfDay() % 60000 + 50);   // once a minute
    });
    tick->start(0);
}

bool Taskbar::modern() const { return m_settings["style"].toString() == "modern"; }

int Taskbar::cellSize() const {
    const int thick = qBound(32, setting("size", 43), 150);
    return qBound(22, thick * qBound(50, setting("buttons", 66), 92) / 100, thick - 4);
}

void Taskbar::arrangeBar() {
    while (QLayoutItem* item = m_layout->takeAt(0)) delete item;      // the widgets stay
    m_leftGap = m_rightGap = nullptr;
    auto add = [this](QWidget* w) { m_layout->addWidget(w, 0, Qt::AlignCenter); };
    auto gap = [this] {
        auto* s = new QSpacerItem(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
        m_layout->addItem(s);
        return s;
    };
    if (modern()) {
        add(m_side); add(m_find);
        m_leftGap = gap();
        m_layout->addWidget(m_taskArea, 1);
        m_rightGap = gap();
        add(m_pill); add(m_keyboard); add(m_control); add(m_clock); add(m_desk);
    } else {
        add(m_pill); add(m_control); add(m_side); add(m_find);
        m_layout->addWidget(m_taskArea, 1);
        add(m_keyboard); add(m_clock); add(m_desk);
    }
}

void Taskbar::settleBar() {
    if (m_settling) return;
    m_settling = true;
    QTimer::singleShot(0, this, [this] {
        m_settling = false;
        if (modern() && m_leftGap) {
            const bool vertical = m_layout->direction() == QBoxLayout::TopToBottom;
            auto length = [&](const QList<QWidget*>& widgets) {
                int sum = 0;
                for (QWidget* w : widgets)
                    if (w && !w->isHidden()) {
                        const QSize s = w->minimumSize().expandedTo(w->sizeHint()).boundedTo(w->maximumSize());
                        sum += (vertical ? s.height() : s.width()) + m_layout->spacing();
                    }
                return sum;
            };
            const int left = length({m_side, m_find});
            const int right = length({m_pill, m_keyboard, m_control, m_clock, m_desk});
            auto set = [&](QSpacerItem* s, int v) {
                if ((vertical ? s->sizeHint().height() : s->sizeHint().width()) == v) return false;
                s->changeSize(vertical ? 0 : v, vertical ? v : 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
                return true;
            };
            const bool a = set(m_leftGap, qMax(0, right - left)), b = set(m_rightGap, qMax(0, left - right));
            if (a || b) m_layout->invalidate();
            m_layout->activate();
            m_taskLayout->activate();
        }
        m_bar->update();
        Blur::refresh();
    });
}

void Taskbar::updateClock() {
    const QDateTime now = QDateTime::currentDateTime();
    const bool vertical = m_layout->direction() == QBoxLayout::TopToBottom;
    const QString format = m_settings["clockFormat"].toString("d MMMM H:mm");
    const QString full = QLocale().toString(now, format);
    const QString time = now.toString(format.contains("AP", Qt::CaseInsensitive) ? "h:mm AP" : "H:mm");
    const bool twoLine = modern() && format == "d MMMM H:mm";                 // the default format only
    const QString date = QLocale().toString(now.date(), "ddd d MMM");
    m_clock->setProperty("twoLine", twoLine);
    m_clock->setText(vertical ? time + '\n' + now.toString("dd.MM") : twoLine ? time + '\n' + date : full);
    m_clock->setToolTip(QLocale().toString(now.date(), QLocale::LongFormat));
    const QFontMetrics fm = m_clock->fontMetrics();
    const int w = vertical ? qMin(m_bar->width(), thickness()) - 6
                  : twoLine ? qMax(fm.horizontalAdvance(date), fm.horizontalAdvance(time) + 12) + 14
                            : fm.horizontalAdvance(full) + 22;
    m_clock->setFixedSize(qMax(30, w), vertical ? qMax(44, fm.height() * 2 + 10) : twoLine ? cellSize() : cellSize() - 4);  // classic: as Show Desktop
    m_clock->update();
}

void Taskbar::clockMenu(const QPoint& pos) {
    auto* menu = new QMenu;                // no parent: see popupBesideBar
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const QString current = m_settings["clockFormat"].toString("d MMMM H:mm");
    auto apply = [this](const QString& format) {
        setSetting("clockFormat", format);
        updateClock();
    };
    const QDateTime now = QDateTime::currentDateTime();
    for (const QString format : {"d MMMM H:mm", "ddd d MMM H:mm", "dd.MM.yyyy H:mm", "yyyy-MM-dd H:mm", "H:mm", "h:mm AP", "d MMMM h:mm AP"})
        menu->addAction(QLocale().toString(now, format) + (format == current ? "   ✓" : ""), this, [apply, format] { apply(format); });
    menu->addSeparator();
    menu->addAction("Custom format…", this, [apply, current] {
        bool ok = false;
        const QString format = QInputDialog::getText(nullptr, "Clock format",
            "d day, M month, yyyy year, H or h hour, mm minute, AP:", QLineEdit::Normal, current, &ok);
        if (ok && !format.trimmed().isEmpty()) apply(format);
    });
    popupBesideBar(menu, m_clock);
}

// The set size; a bar at the side is also never narrower than its clock and date.
int Taskbar::thickness() const {
    const int set = qBound(32, setting("size", 43), 150);
    const QString pos = m_settings["position"].toString("bottom");
    if ((pos != "left" && pos != "right") || !m_clock) return set;
    QFont bold = m_clock->font();
    bold.setBold(true);
    bold.setPointSizeF(bold.pointSizeF() > 0 ? bold.pointSizeF() + 2 : 12);
    const QString format = m_settings["clockFormat"].toString("d MMMM H:mm");
    const QString time = format.contains("AP", Qt::CaseInsensitive) ? "12:00 PM" : "00:00";
    return qMax(set, QFontMetrics(bold).horizontalAdvance(time) + 22);
}

void Taskbar::applyGeometry() {
    const QString pos = m_settings["position"].toString("bottom");
    qApp->setProperty("elveBar", pos);
    const bool vertical = pos == "left" || pos == "right";
    const int thick = thickness();
    const int widthPct = modern() ? 100 : qBound(30, setting("width", 100), 100);   // new style: edge to edge
    const QRect screen = QGuiApplication::primaryScreen()->geometry();
    const bool hidden = m_hidden && m_settings["autoHide"].toBool();

    Surface::Spec s;
    s.scope = "elve-taskbar";
    s.layer = Surface::Layer::Top;
    const int length = vertical ? screen.height() : screen.width();
    const int margin = length * (100 - widthPct) / 200;
    qApp->setProperty("elveModern", modern());
    qApp->setProperty("elveNoFade", m_settings["noFade"].toBool());
    qApp->setProperty("elveActive", m_settings["activeStyle"].toString("background"));
    const int depth = hidden ? 2 : thick;
    if (pos == "top") s.anchors = Qt::TopEdge | Qt::LeftEdge | Qt::RightEdge;
    else if (pos == "left") s.anchors = Qt::LeftEdge | Qt::TopEdge | Qt::BottomEdge;
    else if (pos == "right") s.anchors = Qt::RightEdge | Qt::TopEdge | Qt::BottomEdge;
    else s.anchors = Qt::BottomEdge | Qt::LeftEdge | Qt::RightEdge;
    s.margins = vertical ? QMargins(0, margin, 0, margin) : QMargins(margin, 0, margin, 0);
    s.size = vertical ? QSize(depth, length - 2 * margin) : QSize(length - 2 * margin, depth);
    s.exclusiveZone = m_settings["autoHide"].toBool() ? -1 : thick;
    Surface::update(m_window, s);

    auto* surface = static_cast<BarSurface*>(m_bar);
    surface->radius = modern() ? 0 : setting("radius", 0);
    m_bar->setVisible(!hidden);
    m_bar->setGeometry(0, 0, vertical ? thick : s.size.width(), vertical ? s.size.height() : thick);

    m_layout->setDirection(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    m_taskLayout->setDirection(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    if (modern()) m_layout->setContentsMargins(vertical ? QMargins(2, 10, 2, 6) : QMargins(10, 2, 6, 2));
    else m_layout->setContentsMargins(vertical ? QMargins(2, 8, 2, 8) : QMargins(10, 2, 10, 2));
    const int cell = cellSize(), icon = qMax(16, int(cell * (modern() ? 0.74 : 0.8)));
    m_trayLayout->setDirection(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    const int side = modern() ? 0 : 8;
    m_trayLayout->setContentsMargins(vertical ? QMargins(0, side, 0, side) : QMargins(side, 0, side, 0));
    for (BarButton* b : std::as_const(m_fixed)) {
        b->setFixedSize(cell, cell);
        b->setIconSize({icon, icon});
    }
    m_desk->setProperty("sliver", modern());
    if (!modern()) m_desk->setFixedSize(cell + 4, cell - 4);
    else m_desk->setFixedSize(vertical ? QSize(cell, 10) : QSize(10, cell));
    m_keyboard->setProperty("modern", modern());
    m_keyboard->setFixedSize(cell + 4, cell - 4);
    for (BarButton* b : std::as_const(m_buttons)) {
        b->setFixedSize(cell, cell);
        b->setIconSize({icon, icon});
    }
    m_tray->setLayoutDirection_(vertical, qBound(14, cell / 2, 48));
    updateClock();

    const bool reserved = !m_settings["autoHide"].toBool();
    Shell::instance().setBarGeometry({pos, thick, reserved ? thick : 0});
    Shell::instance().windows->setReservation(pos, reserved ? thick : 0);
    arrangeBar();
    rebuildTasks();                                                  // the launcher's place depends on the style
    Blur::refresh();
}

void Taskbar::setAutoHidden(bool hidden) {
    if (hidden == m_hidden) return;
    m_hidden = hidden;
    applyGeometry();
}

// ── Tasks ───────────────────────────────────────────────────────────────────
QString Taskbar::pinKey(const QJsonObject& pin) const {
    QString id = pin["desktopFile"].toString();
    if (id.isEmpty()) id = pin["appId"].toString();
    if (id.endsWith(".desktop")) id.chop(8);
    if (!id.isEmpty() && AppDb::instance().byId(id).valid()) return id;
    // No desktop file (dropped binary or AppImage): identified by what it runs.
    return "pin:" + pin["exec"].toString();
}

QVector<Taskbar::Task> Taskbar::tasks() const {
    QVector<Task> list;
    QHash<QString, int> index;
    for (int i = 0; i < m_pins.size(); ++i) {
        const QString key = pinKey(m_pins[i].toObject());
        if (index.contains(key)) continue;
        index.insert(key, list.size());
        list << Task{key, i, {}};
    }
    auto* self = const_cast<Taskbar*>(this);
    for (const WinInfo& w : Shell::instance().windows->windows()) {
        if (w.elsewhere) continue;          // the taskbar shows this desktop's windows
        const QString cacheKey = w.id + '\n' + w.appId;
        QString key = m_keyCache.value(cacheKey);
        if (key.isEmpty()) {
            key = AppDb::instance().groupKey(w.appId, w.title, w.pid);
            // A pinned program without a desktop file: match the AppImage or binary it was started from.
            for (int i = 0; i < m_pins.size(); ++i) {
                const QString pk = pinKey(m_pins[i].toObject());
                if (!pk.startsWith("pin:") || w.pid <= 0) continue;
                const QString program = QProcess::splitCommand(pk.mid(4)).value(0);
                if (program.isEmpty()) continue;
                QFile env(QString("/proc/%1/environ").arg(w.pid));
                const bool image = env.open(QIODevice::ReadOnly) && env.readAll().split('\0').contains("APPIMAGE=" + program.toLocal8Bit());
                if (image || QFileInfo(QString("/proc/%1/exe").arg(w.pid)).symLinkTarget() == program) { key = pk; break; }
            }
            if (!w.appId.isEmpty()) self->m_keyCache.insert(cacheKey, key);
        }
        if (!index.contains(key)) {
            index.insert(key, list.size());
            list << Task{key, -1, {}};
        }
        list[index[key]].windows << w;
    }
    std::stable_sort(list.begin(), list.end(), [this](const Task& a, const Task& b) {
        const int x = m_order.indexOf(a.key), y = m_order.indexOf(b.key);
        return (x < 0 ? m_order.size() : x) < (y < 0 ? m_order.size() : y);
    });
    return list;
}

void Taskbar::rebuildTasks() {
    const QVector<Task> list = tasks();
    QStringList keys;
    bool created = false;
    for (int i = 0; i < list.size(); ++i) {
        const Task& t = list[i];
        keys << t.key;
        BarButton* b = m_buttons.value(t.key);
        if (!b) {
            b = new BarButton(m_taskArea);
            b->key = t.key;
            m_buttons.insert(t.key, b);
            created = true;
            const QString key = t.key;
            connect(b, &BarButton::clicked, this, [this, key] { activateTask(key); });
            connect(b, &BarButton::hovered, this, [this, b, key](bool in) { preview(b, key, in); });
            connect(b, &BarButton::dragHover, this, [this, b, key](bool in) { dragOverTask(b, key, in); });
            connect(b, &BarButton::middleClicked, this, [this, key] {
                for (const Task& t : tasks())
                    if (t.key == key && t.pinned >= 0) launchPin(t.pinned);
            });
            connect(b, &BarButton::rightClicked, this, [this, key](const QPoint& p) { taskMenu(key, p); });
            connect(b, &BarButton::dragged, this, [this, key](const QPoint& p) { reorder(key, p); });
            connect(b, &BarButton::dragFinished, this, [this] {
                Config::write("taskbar_order.json", QJsonArray::fromStringList(m_order));
            });
            connect(b, &BarButton::filesDropped, this, [this, key](const QStringList& files) {
                for (const Task& t : tasks()) {
                    if (t.key != key) continue;
                    const AppEntry app = AppDb::instance().byId(t.key);
                    if (app.valid()) AppDb::instance().launch(app, files);
                    else if (t.pinned >= 0) launchPin(t.pinned, files);
                }
            });
        }
        QIcon icon;
        QString name;
        if (t.pinned >= 0) {
            const QJsonObject pin = m_pins[t.pinned].toObject();
            name = pin["name"].toString();
            QString path = pin["iconPath"].toString(pin["icon"].toString());
            if (path.startsWith("file://")) path = QUrl(path).toLocalFile();
            const AppEntry app = AppDb::instance().byId(t.key);
            icon = AppDb::icon(path.isEmpty() || (path.startsWith('/') && !QFileInfo::exists(path)) ? app.icon : path);
        } else {
            const WinInfo& w = t.windows.first();
            const AppEntry app = AppDb::instance().byId(t.key);
            name = app.valid() ? app.name : w.title;
            icon = app.valid() ? AppDb::icon(app.icon) : AppDb::instance().iconForWindow(w.appId, w.title, w.pid);
        }
        b->setIcon(icon);
        QStringList titles{name};
        b->focusedApp = false;
        for (const WinInfo& w : t.windows) {
            b->focusedApp |= w.focused;
            if (t.windows.size() > 1 || w.title != name) titles << "• " + w.title.left(80);
        }
        b->setToolTip(t.windows.isEmpty() ? name : QString());   // open windows get thumbnails instead
        b->windowCount = t.windows.size();
        b->dimmed = t.windows.isEmpty();
        const int at = i + 1;                                        // 0 is the stretch
        if (m_taskLayout->indexOf(b) != at) m_taskLayout->insertWidget(qMin(at, m_taskLayout->count() - 1), b, 0, Qt::AlignCenter);
        b->show();
        b->update();
    }
    for (const QString& k : m_buttons.keys())
        if (!keys.contains(k)) { BarButton* b = m_buttons.take(k); b->hide(); b->deleteLater(); }
    // The launcher sits in the middle of the icons: after ceil(n/2) of them, as before.
    const int middle = 1 + (keys.size() + 1) / 2;
    BarButton* launcher = m_fixed.value(0);
    if (m_taskLayout->indexOf(launcher) != middle) {
        m_taskLayout->removeWidget(launcher);
        m_taskLayout->insertWidget(middle, launcher, 0, Qt::AlignCenter);
    }
    if (created) {
        const int cell = cellSize(), icon = qMax(16, int(cell * (modern() ? 0.74 : 0.8)));
        for (BarButton* b : std::as_const(m_buttons)) { b->setFixedSize(cell, cell); b->setIconSize({icon, icon}); }
    }
    settleBar();
}

void Taskbar::reorder(const QString& key, const QPoint& globalPos) {
    const QPoint p = m_taskArea->mapFromGlobal(globalPos);
    QStringList order;
    for (const Task& t : tasks()) order << t.key;
    for (const QString& k : std::as_const(order)) {
        const BarButton* b = m_buttons.value(k);
        if (k == key || !b || !b->geometry().contains(p)) continue;
        order.move(order.indexOf(key), order.indexOf(k));
        m_order = order;
        rebuildTasks();
        break;
    }
}

void Taskbar::preview(BarButton* b, const QString& key, bool entered) {
    if (!entered) { m_preview->leave(); return; }
    for (const Task& t : tasks()) {
        if (t.key != key) continue;
        if (t.windows.isEmpty()) { m_preview->leave(); return; }
        const QString pos = m_settings["position"].toString("bottom");
        const QRect screen = QGuiApplication::primaryScreen()->geometry();
        const QPoint at = b->mapTo(m_window, b->rect().center());
        m_preview->enter(t.windows, b->icon(), pos, pos == "left" || pos == "right" ? at.y() : at.x(), screen.size());
        return;
    }
}

// Dragging a file onto a task brings its window forward; with several windows the
// thumbnails open and the one under the file is focused.
void Taskbar::dragOverTask(BarButton* b, const QString& key, bool entered) {
    if (!m_dragFocus) {
        m_dragFocus = new QTimer(this);
        m_dragFocus->setSingleShot(true);
        m_dragFocus->setInterval(450);
        connect(m_dragFocus, &QTimer::timeout, this, [this] {
            for (const Task& t : tasks())
                if (t.key == m_dragKey && t.windows.size() == 1) Shell::instance().windows->dragActivate(t.windows[0].id);
        });
    }
    if (!entered) {
        m_dragFocus->stop();
        m_preview->leave();
        return;
    }
    m_dragKey = key;
    for (const Task& t : tasks()) {
        if (t.key != key) continue;
        if (t.windows.size() == 1) m_dragFocus->start();
        else if (t.windows.size() > 1) preview(b, key, true);
    }
}

// Laptops only: the icon appears when the system has a battery of its own.
void Taskbar::updateBattery() {
    if (!m_battery) return;
    const QDir root(qEnvironmentVariable("ELVE_POWER_DIR", "/sys/class/power_supply"));
    auto read = [&](const QString& file) {
        QFile f(root.filePath(file));
        return f.open(QIODevice::ReadOnly) ? QString::fromLatin1(f.readAll()).trimmed() : QString();
    };
    int level = -1;
    bool charging = false;
    for (const QString& dev : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (read(dev + "/type") != "Battery" || read(dev + "/scope") == "Device") continue;   // not a mouse's
        bool ok = false;
        const int value = read(dev + "/capacity").toInt(&ok);
        if (!ok) continue;
        level = qBound(0, value, 100);
        charging = read(dev + "/status") == "Charging";
        break;
    }
    m_battery->setVisible(level >= 0);
    if (level < 0) return;
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor ink = Theme::instance().textColor();
    p.setPen(QPen(ink, 3));
    p.drawRoundedRect(QRectF(4, 13, 36, 22), 5, 5);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawRoundedRect(QRectF(42, 19, 4, 10), 1.5, 1.5);
    p.setBrush(charging ? QColor(95, 220, 130) : level <= 15 ? QColor(255, 90, 90) : ink);
    p.drawRoundedRect(QRectF(8, 17, 28.0 * level / 100, 14), 2, 2);
    if (charging) {
        p.setBrush(ink);
        p.setPen(QPen(QColor(0, 0, 0, 180), 1.5));
        p.drawPolygon(QPolygonF({{25, 8}, {14, 26}, {21, 26}, {19, 40}, {31, 21}, {23, 21}}));
    }
    p.end();
    m_battery->setIcon(QIcon(pm));
    m_battery->setToolTip(QString("Battery %1%%2").arg(level).arg(charging ? ", charging" : ""));
}

void Taskbar::activateTask(const QString& key) {
    m_preview->hideNow();
    WindowManager* wm = Shell::instance().windows;
    for (const Task& t : tasks()) {
        if (t.key != key) continue;
        Shell::instance().panels->closeAll();
        m_restore.clear();
        if (t.windows.isEmpty()) { if (t.pinned >= 0) launchPin(t.pinned); return; }
        int focused = -1;
        for (int i = 0; i < t.windows.size(); ++i)
            if (t.windows[i].focused) focused = i;
        if (focused < 0) {
            int pick = 0;
            for (int i = 0; i < t.windows.size(); ++i)
                if (t.windows[i].id == m_lastFocused) pick = i;
            wm->activate(t.windows[pick].id);
        } else if (t.windows.size() == 1) {
            wm->minimize(t.windows[0].id);
        } else {
            wm->activate(t.windows[(focused + 1) % t.windows.size()].id);
        }
        return;
    }
}

void Taskbar::launchPin(int index, const QStringList& files) {
    if (index < 0 || index >= m_pins.size()) return;
    const QJsonObject pin = m_pins[index].toObject();
    const QString args = pin["args"].toString();
    const AppEntry app = AppDb::instance().byId(pinKey(pin));
    const AppEntry parsed = app.valid() ? app : AppEntry{};
    // An edited exec line wins over the desktop file.
    if (parsed.valid() && (pin["exec"].toString().isEmpty() || parsed.exec.startsWith(pin["exec"].toString()))) {
        AppDb::instance().launch(parsed, files, QProcess::splitCommand(args));
        return;
    }
    QString cmd = pin["exec"].toString() + (args.isEmpty() ? QString() : ' ' + args);
    for (const QString& f : files) cmd += ' ' + AppDb::shellQuote(f);
    AppDb::launchCommand(cmd);
}

void Taskbar::taskMenu(const QString& key, const QPoint& pos) {
    m_preview->hideNow();
    WindowManager* wm = Shell::instance().windows;
    for (const Task& t : tasks()) {
        if (t.key != key) continue;
        auto* menu = new QMenu(m_window);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        const Task copy = t;
        const AppEntry app = AppDb::instance().byId(t.key);
        if (t.pinned >= 0 || app.valid())
            menu->addAction("New window", this, [this, copy, app] {
                if (copy.pinned >= 0) launchPin(copy.pinned);
                else AppDb::instance().launch(app);
            });
        if (t.pinned >= 0) {
            menu->addAction("Edit pinned app…", this, [this, copy] { editPin(copy.pinned); });
            menu->addAction("Unpin from taskbar", this, [this, copy] {
                m_pins.removeAt(copy.pinned);
                savePins();
            });
        } else {
            menu->addAction("Pin to taskbar", this, [this, copy] { pinTask(copy); });
        }
        if (!t.windows.isEmpty()) {
            menu->addSeparator();
            menu->addAction(t.windows.size() > 1 ? "Close all windows" : "Close", wm,
                            [wm, copy] { for (const auto& w : copy.windows) wm->close(w.id); });
        }
        menu->popup(pos);
        return;
    }
}

// ── Pins ────────────────────────────────────────────────────────────────────
void Taskbar::loadState() {
    // First start: take over pins and order from the NW.js shell.
    const QString old = QDir::homePath() + "/.config/Elve Taskbar/Default/";
    for (const char* name : {"pinned_apps.json", "taskbar_order.json", "tray_visibility.json"})
        if (!QFile::exists(Config::path(name)) && QFile::exists(old + name)) QFile::copy(old + name, Config::path(name));
    m_pins = Config::readArray("pinned_apps.json");
    for (const auto& v : Config::readArray("taskbar_order.json")) m_order << v.toString();
    m_settings = Config::readObject("taskbar.json");
}

void Taskbar::savePins() {
    Config::write("pinned_apps.json", m_pins);
    m_keyCache.clear();
    rebuildTasks();
}


void Taskbar::pinDesktopId(const QString& id) {
    const AppEntry app = AppDb::instance().byId(id);
    if (!app.valid()) return;
    for (const auto& p : std::as_const(m_pins))
        if (pinKey(p.toObject()) == id) return;
    m_pins.append(pinRecord(app.name, QString(app.exec).remove(QRegularExpression("%[a-zA-Z]")).trimmed(), app.icon, app.id));
    savePins();
}

void Taskbar::pinTask(const Task& t) {
    const AppEntry app = AppDb::instance().byId(t.key);
    if (app.valid()) { pinDesktopId(app.id); return; }
    if (t.windows.isEmpty()) return;
    const WinInfo& w = t.windows.first();
    // Prefer the AppImage file over the temporary binary inside its mount.
    QString program, appDir;
    QFile env(QString("/proc/%1/environ").arg(w.pid));
    if (w.pid > 0 && env.open(QIODevice::ReadOnly))
        for (const QByteArray& e : env.readAll().split('\0')) {
            if (e.startsWith("APPIMAGE=")) program = QString::fromLocal8Bit(e.mid(9));
            else if (e.startsWith("APPDIR=")) appDir = QString::fromLocal8Bit(e.mid(7));
        }
    QString name = w.title.left(40), icon;
    if (!program.isEmpty()) {
        name = QFileInfo(program).completeBaseName();      // keeps the version, unlike the window title
        QPixmap own;                                       // the mount is gone later: keep a copy of its icon
        if (!appDir.isEmpty() && own.load(appDir + "/.DirIcon")) {
            QDir().mkpath(Config::dir() + "/icons");
            const QString file = Config::dir() + "/icons/" + name + ".png";
            if (own.save(file, "PNG")) icon = file;
        }
    }
    if (program.isEmpty() && w.pid > 0) program = QFileInfo(QString("/proc/%1/exe").arg(w.pid)).symLinkTarget();
    if (program.isEmpty()) program = w.appId;
    const QString exec = program.contains(' ') ? '"' + program + '"' : program;
    m_pins.append(pinRecord(name, exec, icon, {}));
    savePins();
    editPin(m_pins.size() - 1);
}

void Taskbar::pinFile(const QString& path) {
    const QFileInfo info(path);
    if (path.endsWith(".desktop")) {
        const AppEntry app = AppDb::parseFile(path);
        if (!app.valid()) return;
        m_pins.append(pinRecord(app.name, QString(app.exec).remove(QRegularExpression("%[a-zA-Z]")).trimmed(), app.icon, app.id));
    } else {
        const bool program = info.isFile() && info.isExecutable();
        const QString quoted = '"' + path + '"';
        m_pins.append(pinRecord(info.completeBaseName(), program ? quoted : "xdg-open " + AppDb::shellQuote(path), {}, {}));
    }
    savePins();
}

void Taskbar::editPin(int index) {
    if (index < 0 || index >= m_pins.size()) return;
    Shell::instance().panels->closeAll();
    QJsonObject pin = m_pins[index].toObject();
    QDialog dlg;
    dlg.setWindowTitle("Edit Pinned App");
    dlg.setMinimumWidth(420);
    auto* form = new QFormLayout(&dlg);
    auto row = [&](const QString& label, const char* key, const QString& pickTitle) {
        auto* edit = new QLineEdit(pin[key].toString());
        if (pickTitle.isEmpty()) { form->addRow(label, edit); return edit; }
        auto* box = new QHBoxLayout;
        auto* browse = new QPushButton("Browse…");
        connect(browse, &QPushButton::clicked, &dlg, [&dlg, edit, pickTitle] {
            const QString f = QFileDialog::getOpenFileName(&dlg, pickTitle);
            if (!f.isEmpty()) edit->setText(f);
        });
        box->addWidget(edit);
        box->addWidget(browse);
        form->addRow(label, box);
        return edit;
    };
    auto* name = row("Name", "name", {});
    auto* exec = row("Command", "exec", "Choose startup binary");
    auto* args = row("Arguments", "args", {});
    auto* icon = row("Icon", "iconPath", "Choose icon");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);
    if (dlg.exec() != QDialog::Accepted) return;
    pin["name"] = name->text();
    pin["exec"] = exec->text();
    pin["args"] = args->text();
    pin["iconPath"] = icon->text();
    pin["icon"] = icon->text();
    m_pins[index] = pin;
    savePins();
}

// ── Menus, settings, shortcuts ──────────────────────────────────────────────
void Taskbar::setSetting(const QString& name, const QJsonValue& v) {
    m_settings[name] = v;
    Config::write("taskbar.json", m_settings);
    applyGeometry();
    m_bar->update();
}

void Taskbar::barMenu(const QPoint& pos) {
    auto* menu = new QMenu(m_window);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction("Taskbar Settings…", this, &Taskbar::openSettings);
    menu->addAction("Search or run…", this, [this] { showPanel("search"); });
    menu->addAction("Clipboard history", this, [this] { showPanel("clipboard"); });
    menu->addAction("Show desktop", this, &Taskbar::showDesktop);
    menu->addSeparator();
    menu->addAction("Quit shell", qApp, &QCoreApplication::quit);
    menu->popup(pos);
}

void Taskbar::openSettings() {
    static QPointer<QDialog> open;
    if (open) { open->raise(); return; }
    auto* dlg = new QDialog;
    open = dlg;
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle("Taskbar Settings");
    dlg->setMinimumWidth(380);
    auto* form = new QFormLayout(dlg);
    auto slider = [&](const QString& label, int min, int max, int value, auto apply) {
        auto* s = new QSlider(Qt::Horizontal);
        s->setRange(min, max);
        s->setValue(value);
        connect(s, &QSlider::valueChanged, dlg, apply);
        form->addRow(label, s);
    };
    auto* color = new QPushButton("Choose…");
    connect(color, &QPushButton::clicked, dlg, [dlg] {
        const QColor c = QColorDialog::getColor(Theme::instance().surface(), dlg, "Panels color");
        if (c.isValid()) Theme::instance().setSurface(c);
    });
    form->addRow("Panels color", color);
    slider("Transparency (opacity)", 0, 99, int(Theme::instance().alpha() * 100),
           [](int v) { Theme::instance().setAlpha(v / 100.0); });
    auto* position = new QComboBox;
    position->addItems({"bottom", "top", "left", "right"});
    position->setCurrentText(m_settings["position"].toString("bottom"));
    connect(position, &QComboBox::currentTextChanged, dlg, [this](const QString& p) { setSetting("position", p); });
    form->addRow("Taskbar position", position);
    slider("Taskbar size", 40, 150, setting("size", 43), [this](int v) { setSetting("size", v); });
    slider("Button size", 50, 92, setting("buttons", 66), [this](int v) { setSetting("buttons", v); });
    slider("Bar width", 30, 100, setting("width", 100), [this](int v) { setSetting("width", v); });
    slider("Border radius", 0, 30, setting("radius", 0), [this](int v) { setSetting("radius", v); });
    slider("Icon background opacity", 0, 100, Theme::instance().iconAlpha(), [](int v) { Theme::instance().setIconAlpha(v); });
    slider("Icon roundness", 0, 100, Theme::instance().roundness(), [](int v) { Theme::instance().setRoundness(v); });
    auto check = [&](const QString& label, bool on, auto apply) {
        auto* c = new QCheckBox;
        c->setChecked(on);
        connect(c, &QCheckBox::toggled, dlg, apply);
        form->addRow(label, c);
    };
    check("New style", modern(), [this](bool on) { setSetting("style", on ? "modern" : "classic"); });
    check("Don't fade taskbar icons", m_settings["noFade"].toBool(), [this](bool on) { setSetting("noFade", on); });
    auto* active = new QComboBox;
    active->addItem("Accent background", "background");
    active->addItem("Glowing ring", "glow");
    active->addItem("Accent dots", "dots");
    active->setCurrentIndex(qMax(0, active->findData(m_settings["activeStyle"].toString("background"))));
    connect(active, &QComboBox::currentIndexChanged, dlg, [this, active] { setSetting("activeStyle", active->currentData().toString()); });
    form->addRow("Active window icon", active);
    check("Auto-hide taskbar", m_settings["autoHide"].toBool(), [this](bool on) {
        m_hidden = false;
        setSetting("autoHide", on);
    });
    check("Media controls popup", m_settings["mediaOsd"].toBool(true), [this](bool on) { setSetting("mediaOsd", on); });
    check("Blur behind panels", Blur::enabled(), [](bool on) { Blur::setEnabled(on); });
    check("Dark mode", Theme::instance().dark(), [](bool on) { Theme::instance().setDark(on); });
    dlg->show();
}

void Taskbar::showDesktop() {
    WindowManager* wm = Shell::instance().windows;
    Shell::instance().panels->closeAll();
    QStringList visible;
    for (const WinInfo& w : wm->windows())
        if (!w.minimized && !w.elsewhere) visible << w.id;
    if (visible.isEmpty()) {
        for (const QString& id : std::as_const(m_restore)) wm->activate(id);
        m_restore.clear();
    } else {
        m_restore = visible;
        for (const QString& id : std::as_const(visible)) wm->minimize(id);
    }
}

void Taskbar::cycleWindows(bool reverse) {
    if (!m_switcher) m_switcher = new Switcher;
    Shell::instance().panels->closeAll();
    m_preview->hideNow();
    m_switcher->step(reverse ? -1 : 1, m_mru);
}

void Taskbar::cycleDesktops(bool reverse) {
    if (!m_switcher) m_switcher = new Switcher;
    Shell::instance().panels->closeAll();
    m_preview->hideNow();
    m_switcher->stepDesktops(reverse ? -1 : 1);
}

void Taskbar::onShortcut(const QString& id) {
    if (id == "launcher") showPanel("appmenu");
    else if (id == "search" || id == "clipboard" || id == "control" || id == "calendar") showPanel(id);
    else if (id == "window-next") cycleWindows(false);
    else if (id == "window-prev") cycleWindows(true);
    else if (id == "desktop-next") cycleDesktops(false);
    else if (id == "desktop-prev") cycleDesktops(true);
    else if (id == "show-desktop") showDesktop();
    else if (id.startsWith("volume-") || id == "mute" || id.startsWith("layout")) {
        // Compositor-provided shortcuts reach the OSD and layout button through Shell.
        if (sender() == Shell::instance().windows) Shell::instance().trigger(id);
    }
}

Popup* Taskbar::panel(const QString& name) {
    Popup*& p = m_panels[name];
    if (!p) {
        if (name == "appmenu") p = Modules::createAppMenu();
        else if (name == "search") p = Modules::createSearchOverlay();
        else if (name == "control") p = Modules::createControlCenter();
        else if (name == "calendar") p = Modules::createCalendar();
    }
    return p;
}

void Taskbar::togglePanel(const QString& name, QWidget* anchor) {
    setAutoHidden(false);
    Popup* p = panel(name);
    if (!p) return;
    if (name == "clipboard") static_cast<ClipboardPanel*>(p)->setReturnWindow(m_lastFocused);
    QRect r;
    if (anchor) {
        // Layer surfaces do not know their screen position, so derive it from the bar's anchoring.
        const QRect screen = QGuiApplication::primaryScreen()->geometry();
        const QString pos = m_settings["position"].toString("bottom");
        QPoint origin = screen.topLeft();
        const int margin = modern() ? 0 : (100 - qBound(30, setting("width", 100), 100));
        if (pos == "bottom" || pos == "top") origin.rx() += screen.width() * margin / 200;
        else origin.ry() += screen.height() * margin / 200;
        if (pos == "bottom") origin.ry() += screen.height() - m_window->height();
        if (pos == "right") origin.rx() += screen.width() - m_window->width();
        r = QRect(origin + anchor->mapTo(m_window, QPoint()), anchor->size());
    }
    Shell::instance().panels->toggle(p, r);
}

void Taskbar::showPanel(const QString& name) {
    QWidget* anchor = nullptr;
    if (name == "appmenu") anchor = m_fixed.value(0);
    else if (name == "calendar") anchor = m_clock;
    else if (name == "control") anchor = m_clock;
    togglePanel(name, anchor);
}
