#include "core/Blur.h"
#include "Audio.h"
#include "Modules.h"
#include "core/Config.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"
#include "core/WindowManager.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QHBoxLayout>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <sys/prctl.h>
#include <signal.h>

namespace {

const QString kPrefix = "org.mpris.MediaPlayer2.";
const QString kPath = "/org/mpris/MediaPlayer2";
const QString kPlayer = "org.mpris.MediaPlayer2.Player";

QVariantMap playerProperties(const QString& service) {
    QDBusMessage m = QDBusMessage::createMethodCall(service, kPath, "org.freedesktop.DBus.Properties", "GetAll");
    m << kPlayer;
    const QDBusReply<QVariantMap> r = QDBusConnection::sessionBus().call(m, QDBus::Block, 300);
    return r.isValid() ? r.value() : QVariantMap();
}

// Media button: a circle fades in on hover, the icon dips when pressed.
class MediaButton : public QToolButton {
public:
    MediaButton() {
        setFixedSize(28, 28);
        setCursor(Qt::PointingHandCursor);
        m_anim.setDuration(140);
        QObject::connect(&m_anim, &QVariantAnimation::valueChanged, this, [this] { update(); });
        QObject::connect(this, &QToolButton::pressed, this, [this] { update(); });
        QObject::connect(this, &QToolButton::released, this, [this] { update(); });
    }
protected:
    void enterEvent(QEnterEvent*) override { fade(1); }
    void leaveEvent(QEvent*) override { fade(0); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const double hover = m_anim.currentValue().toDouble();
        QColor c = Theme::instance().textColor();
        c.setAlphaF(isDown() ? 0.28 : 0.15 * hover);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(QRectF(rect()).adjusted(1, 1, -1, -1));
        const int side = isDown() ? 14 : 17 + qRound(hover);
        QRect r(0, 0, side, side);
        r.moveCenter(rect().center());
        icon().paint(&p, r);
    }
private:
    void fade(double to) {
        const double from = m_anim.currentValue().toDouble();
        m_anim.stop();
        m_anim.setStartValue(from);
        m_anim.setEndValue(to);
        m_anim.start();
    }
    QVariantAnimation m_anim;
};

// Volume card at the bottom of the screen, with media controls when a player is running.
class OsdWindow : public QWidget {
    Q_OBJECT
public:
    explicit OsdWindow(QObject* audioContext) {
        setWindowTitle("elve-osd");
        Blur::attach(this, [this] { return Blur::rounded(rect(), 14); });
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(14, 13, 14, 13);
        row->setSpacing(12);
        m_art = new QLabel;
        m_art->setFixedSize(66, 66);
        m_art->setAlignment(Qt::AlignCenter);
        row->addWidget(m_art);
        auto* body = new QVBoxLayout;
        row->addLayout(body, 1);
        m_title = new QLabel;
        m_artist = new QLabel;
        for (QLabel* l : {m_title, m_artist}) {
            l->setTextFormat(Qt::PlainText);
            body->addWidget(l);
        }
        m_title->setStyleSheet("font-weight: 700; font-size: 14px;");
        auto* controls = new QHBoxLayout;
        body->addLayout(controls);
        auto button = [this, controls](const char* icon, const char* method) {
            auto* b = new MediaButton;
            b->setIcon(QIcon::fromTheme(icon));
            connect(b, &QToolButton::clicked, this, [this, method] {
                if (m_player.isEmpty()) return;
                QDBusConnection::sessionBus().asyncCall(QDBusMessage::createMethodCall(m_player, kPath, kPlayer, method));
                m_hide.start();
            });
            controls->addWidget(b);
            m_buttons << b;
            return b;
        };
        button("media-skip-backward", "Previous");
        m_play = button("media-playback-start", "PlayPause");
        button("media-skip-forward", "Next");
        m_slider = new QSlider(Qt::Horizontal);
        m_slider->setRange(0, 150);
        controls->addWidget(m_slider, 1);
        m_value = new QLabel;
        m_value->setFixedWidth(40);
        controls->addWidget(m_value);
        connect(m_slider, &QSlider::valueChanged, this, [this, audioContext](int v) {
            m_value->setText(QString::number(v) + '%');
            if (m_updating) return;
            Audio::set(audioContext, Audio::Device::Sink, v);
            m_hide.start();
        });
        m_hide.setSingleShot(true);
        m_hide.setInterval(3500);
        connect(&m_hide, &QTimer::timeout, this, [this] { if (!underMouse()) hide(); });
        QDBusConnection::sessionBus().connect(QString(), kPath, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                              this, SLOT(mediaChanged()));
    }

    void showVolume(int percent, const QString& label = {}) {
        m_updating = true;
        m_slider->setValue(percent);
        m_value->setText(QString::number(percent) + '%');
        m_updating = false;
        m_label = label;
        m_media = label.isEmpty() && Config::readObject("taskbar.json")["mediaOsd"].toBool(true);
        loadMedia();
        const QSize size(340, m_player.isEmpty() ? 64 : 100);
        Surface::Spec s;
        s.layer = Surface::Layer::Overlay;
        s.anchors = Qt::BottomEdge;
        s.margins = QMargins(0, 0, 0, 90);
        s.size = size;
        s.scope = "elve-osd";
        if (!m_configured) { Surface::configure(this, s); m_configured = true; }
        else Surface::update(this, s);
        if (Surface::mode() == Surface::Mode::LayerShell) resize(size);
        show();
        m_hide.start();
    }

private slots:
    void mediaChanged() { if (isVisible() && m_media) loadMedia(); }

private:
    void loadMedia() {
        QVariantMap best;
        m_player.clear();
        if (m_media) {
            const QStringList names = QDBusConnection::sessionBus().interface()->registeredServiceNames();
            for (const QString& n : names) {
                if (!n.startsWith(kPrefix)) continue;
                const QVariantMap props = playerProperties(n);
                if (props.isEmpty()) continue;
                const bool playing = props["PlaybackStatus"].toString() == "Playing";
                if (!m_player.isEmpty() && !playing) continue;
                m_player = n;
                best = props;
                if (playing) break;
            }
        }
        const bool media = !m_player.isEmpty();
        m_artUrl = media ? m_artUrl : QString();
        m_art->setFixedSize(media ? QSize(66, 66) : QSize(24, 24));
        if (!media) m_art->setPixmap(QIcon::fromTheme("audio-volume-high").pixmap(22, 22));
        m_artist->setVisible(media);
        m_title->setVisible(media || !m_label.isEmpty());
        for (QToolButton* b : std::as_const(m_buttons)) b->setVisible(media);
        m_title->setText(m_label);
        if (!media) return;
        const QVariantMap meta = qdbus_cast<QVariantMap>(best["Metadata"].value<QDBusArgument>());
        const QString title = meta["xesam:title"].toString();
        m_title->setText(m_title->fontMetrics().elidedText(title.isEmpty() ? "Nothing playing" : title, Qt::ElideRight, 220));
        QString artist = meta["xesam:artist"].toStringList().join(", ");
        if (artist.isEmpty()) artist = m_player.mid(kPrefix.size()).section('.', 0, 0);
        m_artist->setText(m_artist->fontMetrics().elidedText(artist, Qt::ElideRight, 220));
        m_play->setIcon(QIcon::fromTheme(best["PlaybackStatus"].toString() == "Playing" ? "media-playback-pause" : "media-playback-start"));
        setArt(meta["mpris:artUrl"].toString());
    }
    void setArt(const QString& address) {
        if (address == m_artUrl && !m_art->pixmap().isNull()) return;
        m_artUrl = address;
        auto apply = [this](const QPixmap& pm) {
            if (pm.isNull()) m_art->setPixmap(QIcon::fromTheme("audio-x-generic").pixmap(40, 40));
            else m_art->setPixmap(pm.scaled(66, 66, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        };
        const QUrl url(address);
        apply(url.isLocalFile() ? QPixmap(url.toLocalFile()) : QPixmap());
        if (url.scheme() != "https" && url.scheme() != "http") return;
        QNetworkReply* reply = m_net.get(QNetworkRequest(url));
        connect(reply, &QNetworkReply::finished, this, [this, reply, apply, address] {
            QPixmap pm;
            if (reply->error() == QNetworkReply::NoError && address == m_artUrl && pm.loadFromData(reply->readAll())) apply(pm);
            reply->deleteLater();
        });
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Theme::instance().borderColor());
        p.setBrush(Theme::instance().solidColor());
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 18, 18);
    }
    void enterEvent(QEnterEvent*) override { m_hide.stop(); }
    void leaveEvent(QEvent*) override { m_hide.start(); }

private:
    QLabel *m_art, *m_title, *m_artist, *m_value;
    QSlider* m_slider;
    QToolButton* m_play;
    QList<QToolButton*> m_buttons;
    QNetworkAccessManager m_net;
    QTimer m_hide;
    QString m_player, m_artUrl, m_label;
    bool m_updating = false, m_configured = false, m_media = true;
};

class VolumeOsd : public QObject {
    Q_OBJECT
public:
    explicit VolumeOsd(QObject* parent) : QObject(parent) {
        connect(&Shell::instance(), &Shell::shortcut, this, [this](const QString& id) {
            if (id == "volume-up" || id == "volume-down") {
                const int step = id == "volume-up" ? 5 : -5;
                Audio::get(this, Audio::Device::Sink, [this, step](int v, bool muted) {
                    const int next = qBound(0, (muted ? 0 : v) + step, 150);
                    Audio::set(this, Audio::Device::Sink, next);
                    if (muted && step > 0) Audio::toggleMute(this, Audio::Device::Sink);
                    m_last = next;
                    window()->showVolume(next);
                });
            } else if (id == "mute") {
                Audio::toggleMute(this, Audio::Device::Sink, [this] { check(true); });
            }
        });
        if (auto* wm = Shell::instance().windows)      // GNOME reports its own volume/brightness keys
            connect(wm, &WindowManager::osd, this, [this](const QString& icon, const QString& label, double level) {
                m_last = qRound(level * 100);
                if (level >= 0) window()->showVolume(m_last, icon.contains("audio") ? QString() : label.isEmpty() ? "Brightness" : label);
            });

        // Changes made elsewhere (hardware keys, other mixers). No polling: pactl reports events.
        Audio::get(this, Audio::Device::Sink, [this](int v, bool muted) { m_last = muted ? 0 : v; });
        m_debounce.setSingleShot(true);
        m_debounce.setInterval(120);
        connect(&m_debounce, &QTimer::timeout, this, [this] { check(false); });
        m_monitor = new QProcess(this);
        m_monitor->setChildProcessModifier([] { prctl(PR_SET_PDEATHSIG, SIGTERM); });
        connect(m_monitor, &QProcess::readyReadStandardOutput, this, [this] {
            if (m_monitor->readAllStandardOutput().contains("on sink ")) m_debounce.start();
        });
        m_monitor->start("pactl", {"subscribe"});
    }
    ~VolumeOsd() override {
        m_monitor->kill();
        m_monitor->waitForFinished(200);
        delete m_window;
    }

private:
    OsdWindow* window() {
        if (!m_window) m_window = new OsdWindow(this);
        return m_window;
    }
    void check(bool always) {
        Audio::get(this, Audio::Device::Sink, [this, always](int v, bool muted) {
            const int now = muted ? 0 : v;
            if (!always && now == m_last) return;
            m_last = now;
            window()->showVolume(now);
        });
    }
    OsdWindow* m_window = nullptr;
    QProcess* m_monitor;
    QTimer m_debounce;
    int m_last = -1;
};
}

namespace Modules { QObject* createVolumeOsd(QObject* parent) { return new VolumeOsd(parent); } }
#include "Osd.moc"
