#include "Audio.h"
#include "Modules.h"
#include "core/Popup.h"
#include "core/Run.h"
#include "core/Shell.h"
#include "core/Theme.h"
#include <QDir>
#include <QFile>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <sys/prctl.h>
#include <signal.h>

namespace {

// One line of `nmcli -t` output, split on unescaped ':'.
QStringList splitTerse(const QString& line) {
    QStringList fields{QString()};
    for (int i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size()) fields.last() += line[++i];
        else if (line[i] == ':') fields << QString();
        else fields.last() += line[i];
    }
    return fields;
}

// One of the old panel's line icons, tinted to `color`.
static QPixmap glyph(const QString& name, const QColor& color, int size = 18) {
    QFile f(":/assets/cc-" + name + ".svg");
    if (!f.open(QIODevice::ReadOnly)) return {};
    QPixmap pm = QPixmap::fromImage(QImage::fromData(f.readAll(), "SVG")
                                        .scaled(size * 2, size * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    QPainter p(&pm);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(pm.rect(), color);
    p.end();
    pm.setDevicePixelRatio(2);
    return pm;
}

static QColor ink(int alpha);
static QPixmap struck(QPixmap pm) {        // a diagonal line through the icon: muted
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QSizeF s = pm.deviceIndependentSize();
    const QLineF line(2, 2, s.width() - 2, s.height() - 2);
    p.setCompositionMode(QPainter::CompositionMode_Clear);
    p.setPen(QPen(Qt::black, 4.5, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(line);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setPen(QPen(QColor(255, 112, 112), 1.8, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(line);
    return pm;
}

static QColor ink(int alpha) {      // white on dark panels, near black on light ones
    QColor c = Theme::instance().textColor();
    c.setAlpha(alpha);
    return c;
}

// Toggle card (icon box, label bottom left, status dot) or power button (icon over label).
class Tile : public QToolButton {
public:
    QString name;
    bool dot = false, power = false, danger = false;
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool on = isChecked(), hot = underMouse() || isDown();
        p.setOpacity(isEnabled() ? 1.0 : 0.45);
        p.setPen(on ? QPen(ink(23)) : QPen(Qt::NoPen));
        p.setBrush(on ? QColor(176, 176, 176, 61) : ink(hot ? 31 : 18));
        const qreal radius = power ? 10 : 12;
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        QFont f = font();
        f.setPixelSize(10);
        f.setWeight(QFont::Medium);
        p.setFont(f);
        const QColor red(255, 112, 112);
        if (power) {
            p.drawPixmap((width() - 18) / 2, 10, glyph(name, danger ? red : ink(204)));
            p.setPen(danger ? red : ink(115));
            p.drawText(rect().adjusted(0, 32, 0, -6), Qt::AlignCenter, text());
            return;
        }
        p.setPen(Qt::NoPen);
        p.setBrush(ink(on ? 31 : 20));
        p.drawRoundedRect(QRect(11, 13, 28, 28), 8, 8);
        p.drawPixmap(16, 18, glyph(name, ink(on ? 255 : 204)));
        p.setPen(ink(on ? 204 : 115));
        p.drawText(rect().adjusted(11, 46, -6, -8), Qt::AlignLeft | Qt::AlignVCenter, text());
        if (dot) {
            p.setPen(Qt::NoPen);
            p.setBrush(on ? QColor(95, 255, 138) : ink(115));
            p.drawEllipse(QPointF(width() - 12, 12), 3, 3);
        }
    }
};

class Card : public QWidget {
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(ink(18));
        p.drawRoundedRect(rect(), 12, 12);
    }
};

struct SliderRow {
    QWidget* widget;
    QToolButton* icon;
    QSlider* slider;
    QLabel* value;
    void show(int v) const {          // reflect the system without sending it back
        if (slider->isSliderDown()) return;
        const QSignalBlocker block(slider);
        slider->setValue(v);
        value->setText(QString::number(v));
    }
};

class ControlCenter : public Popup {
public:
    ControlCenter() {
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(12, 9, 12, 14);
        v->setSpacing(8);
        auto* head = new QHBoxLayout;
        head->setContentsMargins(2, 0, 0, 2);
        auto* title = new QLabel("CONTROL CENTER");
        title->setStyleSheet("font-size: 12px; font-weight: 600; letter-spacing: 1px; color: rgba(150,150,150,220);");
        auto* close = new QToolButton;
        close->setFixedSize(20, 20);
        close->setStyleSheet("QToolButton { border: none; border-radius: 10px; background: rgba(255,80,80,90); }"
                             "QToolButton:hover { background: #ff5050; }");
        connect(close, &QToolButton::clicked, this, [this] { requestClose(); });
        head->addWidget(title, 1);
        head->addWidget(close);
        v->addLayout(head);

        auto* grid = new QGridLayout;
        grid->setSpacing(8);
        m_wifi = toggle(grid, 0, "Wi-Fi", "wifi");
        m_bt = toggle(grid, 1, "Bluetooth", "bluetooth");
        m_air = toggle(grid, 2, "Airplane", "airplane");
        m_dark = toggle(grid, 3, "Dark Mode", "dark");
        m_night = toggle(grid, 4, "Night Light", "night");
        m_dnd = toggle(grid, 5, "DND", "dnd");
        v->addLayout(grid);
        connect(m_wifi, &QToolButton::clicked, this, [this](bool on) {
            runAsync(this, "nmcli", {"radio", "wifi", on ? "on" : "off"}, [this, on](int, const QString&, const QString&) {
                m_wifiPanel->setVisible(on);
                requestRelayout();
                if (on) QTimer::singleShot(800, this, [this] { scan(); });
                wifiStatus();
            });
        });
        connect(m_bt, &QToolButton::clicked, this, [this](bool on) {
            runAsync(this, "bluetoothctl", {"power", on ? "on" : "off"},
                     [this](int, const QString&, const QString&) { bluetoothStatus(); });
        });
        connect(m_air, &QToolButton::clicked, this, [this](bool on) {
            runAsync(this, "nmcli", {"radio", "all", on ? "off" : "on"}, [this](int, const QString&, const QString&) { wifiStatus(); });
        });
        connect(m_dark, &QToolButton::clicked, this, [this](bool on) {
            Theme::instance().setDark(on);
            // color-scheme is what GNOME 42+ and Chromium follow.
            runAsync(this, "gsettings", {"set", "org.gnome.desktop.interface", "color-scheme", on ? "prefer-dark" : "default"});
            if (!qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains("GNOME", Qt::CaseInsensitive))
                runAsync(this, "gsettings", {"set", "org.gnome.desktop.interface", "gtk-theme", on ? "Adwaita-dark" : "Adwaita"});
        });
        connect(m_night, &QToolButton::clicked, this, [](bool on) { Shell::instance().setNightLight(on); });
        connect(m_dnd, &QToolButton::clicked, this, [](bool on) { Shell::instance().setDnd(on); });

        buildWifi(v);

        m_brightness = slider(v, "brightness", "Brightness", 1, 100);
        m_volume = slider(v, "volume", "Mute", 0, 150);
        m_mic = slider(v, "mic", "Mute microphone", 0, 100);
        connect(m_volume.slider, &QSlider::valueChanged, this, [this](int x) {
            m_volume.value->setText(QString::number(x));
            Audio::set(this, Audio::Device::Sink, x);
        });
        connect(m_mic.slider, &QSlider::valueChanged, this, [this](int x) {
            m_mic.value->setText(QString::number(x));
            Audio::set(this, Audio::Device::Source, x);
        });
        connect(m_volume.icon, &QToolButton::clicked, this, [this] { Audio::toggleMute(this, Audio::Device::Sink, [this] { audioStatus(); }); });
        connect(m_mic.icon, &QToolButton::clicked, this, [this] { Audio::toggleMute(this, Audio::Device::Source, [this] { audioStatus(); }); });
        m_brightnessDelay.setSingleShot(true);
        connect(&m_brightnessDelay, &QTimer::timeout, this, [this] { setBrightness(); });
        connect(m_brightness.slider, &QSlider::valueChanged, this, [this](int x) {
            m_brightness.value->setText(QString::number(x));
            m_brightnessDelay.start(80);          // coalesce while dragging
        });

        auto* power = new QHBoxLayout;
        power->setSpacing(6);
        power->setContentsMargins(0, 8, 0, 0);
        auto action = [this, power](const QString& label, const char* icon, const QString& program, const QStringList& args) {
            auto* b = new Tile;
            b->name = icon;
            b->power = true;
            b->danger = qstrcmp(icon, "shutdown") == 0;
            b->setText(label);
            b->setFixedHeight(52);
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            connect(b, &QToolButton::clicked, this, [this, program, args] {
                requestClose();
                runAsync(this, program, args);
            });
            power->addWidget(b);
        };
        action("Lock", "lock", "loginctl", {"lock-session"});
        action("Logout", "logout", "loginctl", {"terminate-user", qEnvironmentVariable("USER")});
        action("Sleep", "sleep", "systemctl", {"suspend"});
        action("Restart", "restart", "systemctl", {"reboot"});
        action("Shut Down", "shutdown", "systemctl", {"poweroff"});
        v->addLayout(power);
        v->addStretch();

        m_wifiEvent.setSingleShot(true);
        connect(&m_wifiEvent, &QTimer::timeout, this, [this] { wifiStatus(); });
    }

    ~ControlCenter() override { aboutToHide(); }

    QSize preferredSize() const override { return {380, layout()->sizeHint().height()}; }

    void aboutToShow() override {
        const QSignalBlocker a(m_dark), b(m_night), c(m_dnd);
        m_dark->setChecked(Theme::instance().dark());
        m_night->setChecked(Shell::instance().nightLight());
        m_dnd->setChecked(Shell::instance().dnd());
        m_password->parentWidget()->hide();
        m_wifiStatus->clear();
        wifiStatus(true);
        bluetoothStatus();
        audioStatus();
        brightnessStatus();
        // Watch NetworkManager only while the panel is open.
        m_monitor = new QProcess(this);
        m_monitor->setChildProcessModifier([] { prctl(PR_SET_PDEATHSIG, SIGTERM); });
        connect(m_monitor, &QProcess::readyReadStandardOutput, this, [this] {
            m_monitor->readAllStandardOutput();
            m_wifiEvent.start(400);
        });
        m_monitor->start("nmcli", {"monitor"});
    }
    void aboutToHide() override {
        m_wifiEvent.stop();
        if (!m_monitor) return;
        m_monitor->disconnect(this);
        m_monitor->kill();
        m_monitor->deleteLater();
        m_monitor = nullptr;
    }

private:
    QToolButton* toggle(QGridLayout* grid, int i, const QString& label, const char* icon) {
        auto* b = new Tile;
        b->name = icon;
        b->dot = i < 3;
        b->setText(label);
        b->setCheckable(true);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setFixedHeight(70);
        grid->addWidget(b, i / 3, i % 3);
        return b;
    }
    SliderRow slider(QVBoxLayout* v, const char* icon, const QString& tip, int min, int max) {
        SliderRow r{new Card, new QToolButton, new QSlider(Qt::Horizontal), new QLabel};
        auto* row = new QHBoxLayout(r.widget);
        row->setContentsMargins(10, 9, 12, 9);
        row->setSpacing(8);
        r.icon->setIcon(glyph(icon, ink(166), 16));
        r.icon->setStyleSheet("QToolButton { border: none; background: transparent; }");
        r.slider->setStyleSheet("QSlider::groove:horizontal { height: 4px; background: rgba(128,128,128,90); border-radius: 2px; }"
                                "QSlider::sub-page:horizontal { background: #b0b0b0; border-radius: 2px; }"
                                "QSlider::handle:horizontal { width: 16px; height: 16px; margin: -6px 0; border-radius: 8px; background: white; }");
        r.value->setStyleSheet("font-size: 11px; color: rgba(150,150,150,220);");
        r.icon->setToolTip(tip);
        r.slider->setRange(min, max);
        r.value->setFixedWidth(30);
        r.value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(r.icon);
        row->addWidget(r.slider, 1);
        row->addWidget(r.value);
        v->addWidget(r.widget);
        return r;
    }

    void audioStatus() {
        Audio::get(this, Audio::Device::Sink, [this](int v, bool muted) {
            m_volume.show(v);
            m_volume.icon->setIcon(muted ? struck(glyph("volume", ink(166), 16)) : glyph("volume", ink(v == 0 ? 60 : 166), 16));
        });
        Audio::get(this, Audio::Device::Source, [this](int v, bool muted) {
            m_mic.show(qMin(v, 100));
            m_mic.icon->setIcon(muted ? struck(glyph("mic", ink(166), 16)) : glyph("mic", ink(166), 16));
        });
    }
    void bluetoothStatus() {
        runAsync(this, "bluetoothctl", {"show"}, [this](int code, const QString& out, const QString&) {
            const QSignalBlocker block(m_bt);
            m_bt->setEnabled(code != 127);
            m_bt->setChecked(out.contains("Powered: yes"));
        });
    }
    // Only a controllable backlight gets a live slider (not external monitors).
    void brightnessStatus() {
        runAsync(this, "brightnessctl", {"-m", "--class=backlight"}, [this](int code, const QString& out, const QString&) {
            static const QRegularExpression percent(R"(,(\d+)%,)");
            const auto m = percent.match(out);
            int value = -1;
            if (code == 0 && m.hasMatch()) value = m.captured(1).toInt();
            else {
                const QDir sys("/sys/class/backlight");
                const QString dev = sys.entryList(QDir::Dirs | QDir::NoDotAndDotDot).value(0);
                auto read = [&](const char* name) {
                    QFile f(sys.filePath(dev + '/' + name));
                    return f.open(QIODevice::ReadOnly) ? f.readAll().trimmed().toDouble() : 0.0;
                };
                if (!dev.isEmpty() && read("max_brightness") > 0) value = qRound(read("brightness") / read("max_brightness") * 100);
            }
            m_brightness.widget->setEnabled(value >= 0);
            m_brightness.widget->setToolTip(value >= 0 ? QString() : "No controllable backlight found");
            if (value >= 0) m_brightness.show(value);
        });
    }
    void setBrightness() {
        const QString v = QString::number(m_brightness.slider->value()) + '%';
        runAsync(this, "brightnessctl", {"--class=backlight", "set", v}, [this, v](int code, const QString&, const QString&) {
            if (code != 0) runAsync(this, "light", {"-S", QString(v).chopped(1)});
        });
    }

    // ── Wi-Fi ──
    void buildWifi(QVBoxLayout* v) {
        m_wifiPanel = new QWidget;
        auto* w = new QVBoxLayout(m_wifiPanel);
        w->setContentsMargins(0, 0, 0, 0);
        auto* head = new QHBoxLayout;
        head->addWidget(new QLabel("Networks"), 1);
        m_scan = new QPushButton("Scan");
        head->addWidget(m_scan);
        w->addLayout(head);
        m_networks = new QListWidget;
        m_networks->setFixedHeight(160);
        m_networks->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_networks->setTextElideMode(Qt::ElideRight);
        m_networks->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        m_networks->setStyleSheet("QListWidget { background: transparent; border: none; outline: none; }"
                                  "QListWidget::item { background: rgba(128,128,128,38); border-radius: 10px; padding: 7px 10px; margin: 2px 0; }"
                                  "QListWidget::item:hover { background: rgba(128,128,128,70); }"
                                  "QListWidget::item:selected { background: rgba(176,176,176,95); color: palette(window-text); }");
        w->addWidget(m_networks);
        auto* actions = new QHBoxLayout;
        m_connect = new QPushButton("Connect");
        m_forget = new QPushButton("Forget");
        actions->addWidget(m_connect);
        actions->addWidget(m_forget);
        w->addLayout(actions);
        auto* pw = new QWidget;
        auto* row = new QHBoxLayout(pw);
        row->setContentsMargins(0, 0, 0, 0);
        m_password = new QLineEdit;
        m_password->setEchoMode(QLineEdit::Password);
        m_password->setPlaceholderText("Password (8+ characters)…");
        auto* join = new QPushButton("Join");
        row->addWidget(m_password, 1);
        row->addWidget(join);
        pw->hide();
        w->addWidget(pw);
        m_wifiStatus = new QLabel;
        m_wifiStatus->setTextFormat(Qt::PlainText);
        m_wifiStatus->setWordWrap(true);
        w->addWidget(m_wifiStatus);
        m_wifiPanel->hide();
        v->addWidget(m_wifiPanel);
        connect(m_scan, &QPushButton::clicked, this, [this] { scan(); });
        connect(m_networks, &QListWidget::itemSelectionChanged, this, [this] { updateActions(); });
        connect(m_connect, &QPushButton::clicked, this, [this] {
            if (selected().isEmpty()) return;
            if (selected() == m_active) disconnectNetwork();
            else join_(selected());
        });
        connect(m_forget, &QPushButton::clicked, this, [this] {
            const QString ssid = selected();
            if (ssid.isEmpty()) return;
            runAsync(this, "nmcli", {"connection", "delete", "id", ssid}, [this, ssid](int code, const QString&, const QString&) {
                m_wifiStatus->setText(code == 0 ? "Forgot " + ssid : "No saved profile for " + ssid);
                wifiStatus();
            });
        });
        auto submit = [this] {
            if (m_password->text().size() < 8) { m_wifiStatus->setText("Password must be at least 8 characters."); return; }
            connectWithPassword(m_pending, m_password->text());
        };
        connect(join, &QPushButton::clicked, this, submit);
        connect(m_password, &QLineEdit::returnPressed, this, submit);
        updateActions();
    }
    QString selected() const {
        const auto s = m_networks->selectedItems();
        return s.isEmpty() ? QString() : s.first()->data(Qt::UserRole).toString();
    }
    void updateActions() {
        const QString ssid = selected();
        m_connect->setEnabled(!ssid.isEmpty());
        m_forget->setEnabled(!ssid.isEmpty());
        m_connect->setText(!ssid.isEmpty() && ssid == m_active ? "Disconnect" : "Connect");
    }
    void wifiStatus(bool openList = false) {
        runAsync(this, "nmcli", {"radio", "wifi"}, [this, openList](int code, const QString& out, const QString&) {
            const bool on = code == 0 && out.trimmed() == "enabled";
            const QSignalBlocker a(m_wifi), b(m_air);
            m_wifi->setEnabled(code == 0);
            m_wifi->setChecked(on);
            if (!on) { m_wifiPanel->hide(); requestRelayout(); return; }
            m_air->setChecked(false);
            if (openList && m_wifiPanel->isHidden()) { m_wifiPanel->show(); requestRelayout(); scan(); }
            else readList();
        });
    }
    void scan() {
        m_scan->setText("Scanning…");
        runAsync(this, "nmcli", {"device", "wifi", "rescan"}, [this](int, const QString&, const QString&) {
            QTimer::singleShot(1500, this, [this] { readList(); });
        });
    }
    void readList() {
        runAsync(this, "nmcli", {"-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi", "list", "--rescan", "no"},
                 [this](int code, const QString& out, const QString&) {
            m_scan->setText("Scan");
            if (code != 0) { m_wifiStatus->setText("Could not scan."); return; }
            struct Net { int signal; bool secured, inUse; };
            QMap<QString, Net> best;
            m_active.clear();
            for (const QString& line : out.split('\n', Qt::SkipEmptyParts)) {
                const QStringList f = splitTerse(line);
                if (f.value(1).isEmpty()) continue;
                const Net n{f.value(2).toInt(), !f.value(3).isEmpty() && f.value(3) != "--", f.value(0) == "*"};
                if (n.inUse) m_active = f[1];
                if (!best.contains(f[1]) || n.inUse || (!best[f[1]].inUse && n.signal > best[f[1]].signal)) best[f[1]] = n;
            }
            QStringList names = best.keys();
            std::sort(names.begin(), names.end(), [&](const QString& a, const QString& b) { return best[a].signal > best[b].signal; });
            const QString keep = selected();
            m_networks->clear();
            for (const QString& name : std::as_const(names)) {
                const Net n = best[name];
                auto* it = new QListWidgetItem(QString("%1%2    %3%%4").arg(n.inUse ? "● " : "", name).arg(n.signal)
                                                   .arg(n.secured ? "  🔒" : ""), m_networks);
                it->setData(Qt::UserRole, name);
                it->setData(Qt::UserRole + 1, n.secured);
                if (name == keep) it->setSelected(true);
            }
            updateActions();
        });
    }
    // Known networks join with their saved profile; a password is asked only if that fails.
    void join_(const QString& ssid) {
        m_pending = ssid;
        const bool secured = m_networks->selectedItems().value(0)->data(Qt::UserRole + 1).toBool();
        if (!secured) { connectWithPassword(ssid, {}); return; }
        m_wifiStatus->setText("Connecting to " + ssid + "…");
        runAsync(this, "nmcli", {"--wait", "15", "connection", "up", "id", ssid}, [this, ssid](int code, const QString&, const QString&) {
            if (code == 0) { connected(ssid); return; }
            m_password->clear();
            m_password->parentWidget()->show();
            m_wifiStatus->setText("Enter password for " + ssid);
            requestRelayout();
            m_password->setFocus();
        });
    }
    void connectWithPassword(const QString& ssid, const QString& password) {
        m_wifiStatus->setText("Connecting to " + ssid + "…");
        QStringList args{"--wait", "30", "device", "wifi", "connect", ssid};
        if (!password.isEmpty()) args << "password" << password;
        auto connectNow = [this, ssid, args, password] {
            runAsync(this, "nmcli", args, [this, ssid, password](int code, const QString&, const QString& err) {
                if (code == 0) connected(ssid);
                else m_wifiStatus->setText(!password.isEmpty() ? "Wrong password or the network refused the connection" : err.section('\n', -1));
            });
        };
        // A saved profile with an old password would win over the new one.
        if (password.isEmpty()) connectNow();
        else runAsync(this, "nmcli", {"connection", "delete", "id", ssid}, [connectNow](int, const QString&, const QString&) { connectNow(); });
    }
    void connected(const QString& ssid) {
        m_wifiStatus->setText("Connected to " + ssid);
        m_password->parentWidget()->hide();
        requestRelayout();
        runAsync(this, "nmcli", {"connection", "modify", "id", ssid, "connection.autoconnect", "yes"});
        wifiStatus();
    }
    // Also switches autoconnect off, or NetworkManager would rejoin immediately.
    void disconnectNetwork() {
        runAsync(this, "nmcli", {"-t", "-f", "UUID,TYPE", "connection", "show", "--active"}, [this](int, const QString& out, const QString&) {
            for (const QString& line : out.split('\n', Qt::SkipEmptyParts)) {
                const QStringList f = splitTerse(line);
                if (!f.value(1).contains("wireless")) continue;
                const QString uuid = f[0];
                runAsync(this, "nmcli", {"connection", "modify", "uuid", uuid, "connection.autoconnect", "no"},
                         [this, uuid](int, const QString&, const QString&) {
                    runAsync(this, "nmcli", {"connection", "down", "uuid", uuid}, [this](int code, const QString&, const QString& err) {
                        m_wifiStatus->setText(code == 0 ? "Disconnected" : err.section('\n', -1));
                        wifiStatus();
                    });
                });
                return;
            }
            m_wifiStatus->setText("Not connected");
        });
    }

    QToolButton *m_wifi, *m_bt, *m_air, *m_dark, *m_night, *m_dnd;
    SliderRow m_brightness, m_volume, m_mic;
    QWidget* m_wifiPanel;
    QListWidget* m_networks;
    QPushButton *m_scan, *m_connect, *m_forget;
    QLineEdit* m_password;
    QLabel* m_wifiStatus;
    QString m_active, m_pending;
    QTimer m_brightnessDelay, m_wifiEvent;
    QProcess* m_monitor = nullptr;
};
}

namespace Modules { Popup* createControlCenter() { return new ControlCenter; } }
