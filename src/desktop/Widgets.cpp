#include "Widgets.h"
#include "core/Theme.h"
#include <QCheckBox>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPropertyAnimation>
#include <QGraphicsOpacityEffect>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QtMath>

namespace {

// A widget that refreshes itself only while it is on screen.
class Live : public QWidget {
public:
    Live(int ms, std::function<void(Live*)> tick) : m_tick(std::move(tick)) {
        m_timer.setInterval(ms);
        connect(&m_timer, &QTimer::timeout, this, [this] { m_tick(this); });
    }
    std::function<void(QPainter&, const QRect&)> paint;
protected:
    void showEvent(QShowEvent*) override { m_tick(this); m_timer.start(); }
    void hideEvent(QHideEvent*) override { m_timer.stop(); }
    void paintEvent(QPaintEvent*) override {
        if (!paint) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        paint(p, rect());
    }
private:
    QTimer m_timer;
    std::function<void(Live*)> m_tick;
};

void paintClock(QPainter& p, const QRect& r) {
    const QTime now = QTime::currentTime();
    const double radius = qMin(r.width(), r.height()) / 2.0 - 4;
    p.translate(r.center());
    p.setPen(QPen(Theme::instance().dimTextColor(), 2));
    p.drawEllipse(QPointF(), radius, radius);
    for (int i = 0; i < 12; ++i) {
        const double a = i * M_PI / 6;
        p.drawLine(QPointF(qSin(a), -qCos(a)) * radius * 0.86, QPointF(qSin(a), -qCos(a)) * radius * 0.94);
    }
    auto hand = [&](double turns, double length, double width, const QColor& c) {
        const double a = turns * 2 * M_PI;
        p.setPen(QPen(c, width, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(), QPointF(qSin(a), -qCos(a)) * radius * length);
    };
    hand((now.hour() % 12 + now.minute() / 60.0) / 12, 0.5, 4, Theme::instance().textColor());
    hand((now.minute() + now.second() / 60.0) / 60, 0.72, 3, Theme::instance().textColor());
    hand(now.second() / 60.0, 0.8, 1.5, Theme::instance().accent());
}

// To-do entry: rounded box with a tick; finished items are struck out and dimmed.
class TodoCheck : public QCheckBox {
public:
    explicit TodoCheck(const QString& text) : QCheckBox(text) { setCursor(Qt::PointingHandCursor); }
    QSize sizeHint() const override { return {60, 24}; }
    QSize minimumSizeHint() const override { return sizeHint(); }
protected:
    bool hitButton(const QPoint& p) const override { return rect().contains(p); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const Theme& t = Theme::instance();
        const bool on = isChecked();
        const QRectF box(1.5, height() / 2.0 - 8, 16, 16);
        QColor edge = t.textColor();
        edge.setAlpha(underMouse() ? 190 : 110);
        p.setPen(QPen(on ? t.accent() : edge, 1.5));
        p.setBrush(on ? QBrush(t.accent()) : QBrush(Qt::NoBrush));
        p.drawRoundedRect(box, 5, 5);
        if (on) {
            p.setPen(QPen(Qt::white, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(QPolygonF({box.topLeft() + QPointF(4, 8.5), box.topLeft() + QPointF(7, 11.5),
                                      box.topLeft() + QPointF(12.5, 5)}));
        }
        QFont f = font();
        f.setStrikeOut(on);
        p.setFont(f);
        QColor ink = t.textColor();
        if (on) ink.setAlpha(120);
        p.setPen(ink);
        const QRect r = rect().adjusted(26, 0, 0, 0);
        QString label = text();
        label.replace("&&", "&");
        p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(f).elidedText(label, Qt::ElideRight, r.width()));
    }
};

// The half-filled circle, drawn so it sits exactly in the middle of its button.
QIcon transparencyIcon() {
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c(255, 255, 255, 140);
    p.setPen(QPen(c, 2.5));
    p.drawEllipse(QRectF(5, 5, 22, 22));
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawPie(QRectF(5, 5, 22, 22), 90 * 16, 180 * 16);
    return QIcon(pm);
}

// Rounded usage bar with its name and percentage above; turns red when nearly full.
class Meter : public QWidget {
public:
    Meter(const QString& name, const QColor& from, const QColor& to) : m_name(name), m_from(from), m_to(to) {
        setFixedHeight(32);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    void setValue(int v) { m_value = qBound(0, v, 100); update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor ink = Theme::instance().textColor();
        p.setPen(ink);
        p.drawText(QRect(0, 0, width(), 18), Qt::AlignLeft | Qt::AlignVCenter, m_name);
        p.drawText(QRect(0, 0, width(), 18), Qt::AlignRight | Qt::AlignVCenter, QString::number(m_value) + '%');
        const QRectF track(0, 21, width(), 9);
        QColor back = ink;
        back.setAlpha(36);
        p.setPen(Qt::NoPen);
        p.setBrush(back);
        p.drawRoundedRect(track, 4.5, 4.5);
        if (m_value <= 0) return;
        QLinearGradient fill(0, 0, width(), 0);
        fill.setColorAt(0, m_value >= 90 ? QColor(255, 120, 90) : m_from);
        fill.setColorAt(1, m_value >= 90 ? QColor(235, 60, 80) : m_to);
        p.setBrush(fill);
        p.drawRoundedRect(QRectF(0, 21, qMax(9.0, width() * m_value / 100.0), 9), 4.5, 4.5);
    }
private:
    QString m_name;
    QColor m_from, m_to;
    int m_value = 0;
};

QString weatherText(int c) {
    if (c == 0) return "☀️ Clear";
    if (c <= 2) return "⛅ Partly cloudy";
    if (c == 3) return "☁️ Overcast";
    if (c <= 48) return "🌫️ Foggy";
    if (c <= 57) return "🌦️ Drizzle";
    if (c <= 67) return "🌧️ Rain";
    if (c <= 77) return "🌨️ Snow";
    if (c <= 82) return "🌧️ Showers";
    if (c <= 86) return "🌨️ Snow showers";
    return "⛈️ Thunderstorm";
}
}

QStringList DeskWidget::types() {
    return {"clock:Clock", "digitalclock:Digital clock", "note:Note", "todo:To-do list", "calendar:Calendar",
            "weather:Weather", "sysmon:System monitor"};
}

QSize DeskWidget::defaultSize(const QString& type) {
    if (type == "clock") return {160, 180};
    if (type == "digitalclock") return {200, 90};
    if (type == "weather") return {200, 200};
    if (type == "sysmon") return {200, 120};
    if (type == "calendar") return {230, 220};
    return {200, 200};
}

DeskWidget::DeskWidget(Store* store, const QString& id, QWidget* parent) : QWidget(parent), m_store(store), m_id(id) {
    m_type = conf()["type"].toString();
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(10, 6, 10, 10);
    auto* head = new QHBoxLayout;
    QString title;
    for (const QString& t : types())
        if (t.section(':', 0, 0) == m_type) title = t.section(':', 1);
    if (m_type == "group") title = values()["title"].toString("Group");
    auto* label = new QLabel(title);
    label->setTextFormat(Qt::PlainText);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    head->addWidget(label, 1);
    m_title = label;
    m_title->setText(title.toUpper());
    auto button = [this, head](const QString& text, const QString& tip) {
        auto* btn = new QToolButton(this);
        if (text == "◐") { btn->setIcon(transparencyIcon()); btn->setIconSize({13, 13}); }
        else btn->setText(text);
        btn->setFixedSize(20, 20);
        btn->setToolTip(tip);
        btn->setStyleSheet("QToolButton { border: none; border-radius: 4px; padding: 0; color: rgba(255,255,255,110); background: transparent; }"
                           "QToolButton:hover { color: white; background: rgba(255,255,255,30); }");
        head->addWidget(btn);
        m_buttons << btn;
        return btn;
    };
    connect(button("◐", "Transparency"), &QToolButton::clicked, this, [this] {
        setConf("transparent", !conf()["transparent"].toBool());
        updateChrome(underMouse());
        update();
    });
    connect(button("⇅", "Move to other page"), &QToolButton::clicked, this, [this] { setConf("wpage", 1 - page()); emit changed(); });
    connect(button("✕", m_type == "group" ? "Ungroup" : "Remove widget"), &QToolButton::clicked, this,
            [this] { emit removeRequested(m_id); });
    v->addLayout(head);
    build(v);
    m_grip = new QWidget(this);
    m_grip->setCursor(Qt::SizeFDiagCursor);
    m_grip->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_grip->resize(14, 14);
    updateChrome(false);
    if (restingOpacity() < 1) {
        auto* effect = new QGraphicsOpacityEffect(this);
        effect->setOpacity(restingOpacity());
        setGraphicsEffect(effect);
    }
}

qreal DeskWidget::restingOpacity() const { return conf()["autofade"].toBool() ? 0.4 : 1.0; }

void DeskWidget::appear() { fadeTo(underMouse() ? 1.0 : restingOpacity(), 0); }

// The effect only exists while the widget is not fully opaque: it costs an offscreen render.
void DeskWidget::fadeTo(qreal opacity, qreal from) {
    auto* effect = qobject_cast<QGraphicsOpacityEffect*>(graphicsEffect());
    const qreal current = from >= 0 ? from : effect ? effect->opacity() : 1.0;
    if (!effect) {
        if (current >= 1 && opacity >= 1) return;
        effect = new QGraphicsOpacityEffect(this);
        setGraphicsEffect(effect);
    }
    for (auto* running : effect->findChildren<QPropertyAnimation*>()) delete running;
    effect->setOpacity(current);
    auto* a = new QPropertyAnimation(effect, "opacity", effect);
    a->setDuration(220);
    a->setStartValue(current);
    a->setEndValue(opacity);
    if (opacity >= 1) connect(a, &QPropertyAnimation::finished, this, [this] { setGraphicsEffect(nullptr); }, Qt::QueuedConnection);
    a->start();
}

// A transparent widget shows only its content until the pointer is over it.
void DeskWidget::updateChrome(bool hover) {
    const bool bare = conf()["transparent"].toBool() && !hover;
    m_title->setStyleSheet(QString("font-size: 10px; font-weight: 600; letter-spacing: 1px; background: transparent; color: rgba(255,255,255,%1);")
                               .arg(bare ? 0 : 115));
    for (QWidget* b : std::as_const(m_buttons)) b->setVisible(!bare);
    if (m_gear) { m_gear->setVisible(!bare); m_gear->move(width() - 28, 32); m_gear->raise(); }
    // Like the old widgets, the "add" row of a transparent list only shows on hover.
    if (m_type == "todo")
        for (QLineEdit* e : findChildren<QLineEdit*>()) e->setVisible(!bare);
}
void DeskWidget::enterEvent(QEnterEvent*) { updateChrome(true); fadeTo(1); }
void DeskWidget::leaveEvent(QEvent*) { updateChrome(false); fadeTo(restingOpacity()); }

QJsonObject DeskWidget::conf() const { return m_store->data["widgets"].toObject()[m_id].toObject(); }

void DeskWidget::setConf(const char* key, const QJsonValue& value) {
    QJsonObject all = m_store->data["widgets"].toObject(), c = all[m_id].toObject();
    c[key] = value;
    all[m_id] = c;
    m_store->data["widgets"] = all;
    m_store->save();
}

void DeskWidget::setValue(const char* key, const QJsonValue& value) {
    QJsonObject d = values();
    d[key] = value;
    setConf("data", d);
}

void DeskWidget::build(QVBoxLayout* v) {
    if (m_type == "clock" || m_type == "digitalclock") {
        const bool analog = m_type == "clock";
        auto* face = new Live(1000, [](Live* self) { self->update(); });
        face->setAttribute(Qt::WA_TransparentForMouseEvents);
        if (analog) face->paint = paintClock;
        else face->paint = [](QPainter& p, const QRect& r) {
            QFont f = p.font();
            f.setPixelSize(qMax(10, int(qMin(r.width() / 5.2, r.height() * 0.85))));
            p.setFont(f);
            p.setPen(Theme::instance().textColor());
            p.drawText(r, Qt::AlignCenter, QTime::currentTime().toString("HH:mm:ss"));
        };
        v->addWidget(face, 1);
    } else if (m_type == "note") {
        auto* edit = new QPlainTextEdit(values()["text"].toString());
        v->addWidget(edit, 1);
        auto* delay = new QTimer(edit);
        delay->setSingleShot(true);
        connect(delay, &QTimer::timeout, this, [this, edit] { setValue("text", edit->toPlainText()); });
        connect(edit, &QPlainTextEdit::textChanged, delay, [delay] { delay->start(500); });
    } else if (m_type == "todo") {
        auto* area = new QScrollArea;
        area->setWidgetResizable(true);
        auto* input = new QLineEdit;
        input->setPlaceholderText("Add a task…");
        v->addWidget(area, 1);
        v->addWidget(input);
        auto fill = std::make_shared<std::function<void()>>();
        *fill = [this, area, weak = std::weak_ptr<std::function<void()>>(fill)] {
            auto* page = new QWidget;
            page->setStyleSheet("background: transparent;");
            auto* list = new QVBoxLayout(page);
            list->setContentsMargins(0, 0, 0, 0);
            const QJsonArray items = values()["items"].toArray();
            for (int i = 0; i < items.size(); ++i) {
                auto* row = new QHBoxLayout;
                auto* check = new TodoCheck(items[i].toObject()["text"].toString().replace('&', "&&"));
                check->setChecked(items[i].toObject()["done"].toBool());
                auto* del = new QToolButton;
                del->setText("✕");
                del->setAutoRaise(true);
                row->addWidget(check, 1);
                row->addWidget(del);
                list->addLayout(row);
                connect(check, &QCheckBox::toggled, this, [this, i](bool on) {
                    QJsonArray a = values()["items"].toArray();
                    QJsonObject o = a[i].toObject();
                    o["done"] = on;
                    a[i] = o;
                    setValue("items", a);
                });
                connect(del, &QToolButton::clicked, this, [this, i, weak] {
                    QJsonArray a = values()["items"].toArray();
                    a.removeAt(i);
                    setValue("items", a);
                    QTimer::singleShot(0, this, [weak] { if (auto f = weak.lock()) (*f)(); });
                });
            }
            list->addStretch();
            area->setWidget(page);
        };
        (*fill)();
        connect(input, &QLineEdit::returnPressed, this, [this, input, fill] {
            if (input->text().trimmed().isEmpty()) return;
            QJsonArray a = values()["items"].toArray();
            a.append(QJsonObject{{"text", input->text().trimmed()}, {"done", false}});
            setValue("items", a);
            input->clear();
            (*fill)();
        });
    } else if (m_type == "calendar") {
        auto* cal = new Live(60000, [](Live* self) { self->update(); });
        cal->setAttribute(Qt::WA_TransparentForMouseEvents);
        cal->paint = [](QPainter& p, const QRect& r) {
            const QDate today = QDate::currentDate(), first(today.year(), today.month(), 1);
            const double w = r.width() / 7.0, h = r.height() / 8.0;
            p.setPen(Theme::instance().textColor());
            p.drawText(QRectF(0, 0, r.width(), h), Qt::AlignCenter, QLocale(QLocale::English).toString(today, "MMM yyyy"));
            const char* names[] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
            p.setPen(Theme::instance().dimTextColor());
            for (int i = 0; i < 7; ++i) p.drawText(QRectF(i * w, h, w, h), Qt::AlignCenter, names[i]);
            for (int d = 1; d <= today.daysInMonth(); ++d) {
                const int slot = d - 1 + first.dayOfWeek() % 7;
                const QRectF cell(slot % 7 * w, (2 + slot / 7) * h, w, h);
                if (d == today.day()) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(Theme::instance().accent());
                    p.drawEllipse(cell.center(), qMin(w, h) / 2, qMin(w, h) / 2);
                }
                p.setPen(d == today.day() ? QColor(Qt::white) : Theme::instance().textColor());
                p.drawText(cell, Qt::AlignCenter, QString::number(d));
            }
        };
        v->addWidget(cal, 1);
    } else if (m_type == "sysmon") {
        auto* cpu = new Meter("CPU", QColor(64, 196, 255), QColor(84, 130, 255));
        auto* ram = new Meter("RAM", QColor(170, 120, 255), QColor(236, 104, 200));
        auto last = std::make_shared<std::pair<quint64, quint64>>(0, 0);
        auto* poll = new Live(2000, [cpu, ram, last](Live*) {
            QFile stat("/proc/stat"), mem("/proc/meminfo");
            if (stat.open(QIODevice::ReadOnly)) {
                const auto f = stat.readLine().simplified().split(' ');
                quint64 total = 0;
                for (int i = 1; i < f.size() && i <= 8; ++i) total += f[i].toULongLong();
                const quint64 idle = f.value(4).toULongLong() + f.value(5).toULongLong();
                if (total > last->first && last->first) cpu->setValue(100 - int((idle - last->second) * 100 / (total - last->first)));
                *last = {total, idle};
            }
            if (mem.open(QIODevice::ReadOnly)) {
                double total = 0, available = 0;
                for (const QByteArray& line : mem.readAll().split('\n')) {
                    if (line.startsWith("MemTotal:")) total = line.simplified().split(' ').value(1).toDouble();
                    if (line.startsWith("MemAvailable:")) available = line.simplified().split(' ').value(1).toDouble();
                }
                if (total > 0) ram->setValue(qRound(100 * (total - available) / total));
            }
        });
        poll->setFixedHeight(1);
        v->addWidget(cpu);
        v->addWidget(ram);
        v->addWidget(poll);
        v->addStretch();
    } else if (m_type == "weather") {
        auto label = [](const QString& css, const QString& text = {}) {
            auto* l = new QLabel(text);
            l->setTextFormat(Qt::PlainText);
            l->setAlignment(Qt::AlignCenter);
            l->setStyleSheet(css + " background: transparent;");
            return l;
        };
        auto* body = new QHBoxLayout;
        v->addLayout(body, 1);
        auto* now = new QVBoxLayout;
        now->setSpacing(1);
        auto* icon = label("font-family: 'Noto Color Emoji'; font-size: 34px;", "🌤️");
        auto* temp = label("font-size: 28px; font-weight: 200; color: white;", "--°");
        auto* desc = label("font-size: 11px; color: rgba(255,255,255,128);", "Set a city");
        auto* place = label("font-size: 10px; color: rgba(255,255,255,90);");
        now->addStretch();
        for (QLabel* l : {icon, temp, desc, place}) now->addWidget(l);
        now->addStretch();
        body->addLayout(now);
        auto* forecast = new QWidget;
        auto* columns = new QHBoxLayout(forecast);
        columns->setContentsMargins(0, 0, 0, 0);
        columns->setSpacing(6);
        body->addWidget(forecast, 1);
        forecast->hide();

        auto* settings = new QWidget;
        auto* sv = new QVBoxLayout(settings);
        sv->setContentsMargins(0, 0, 0, 0);
        auto* city = new QLineEdit(values()["city"].toString());
        city->setPlaceholderText("City, then Enter");
        sv->addWidget(city);
        auto* daysRow = new QHBoxLayout;
        daysRow->addWidget(label("font-size: 11px; color: rgba(255,255,255,150);", "Days"));
        for (int n : {1, 3, 5, 7}) {
            auto* d = new QToolButton;
            d->setText(QString::number(n));
            d->setStyleSheet(n == qBound(1, values()["days"].toInt(1), 7)
                                 ? "QToolButton { border-radius: 6px; padding: 1px 8px; background: #c34545; color: white; border: none; }"
                                 : "QToolButton { border-radius: 6px; padding: 1px 8px; background: rgba(255,255,255,20); color: white; border: none; }");
            connect(d, &QToolButton::clicked, this, [this, n] { setValue("days", n); emit changed(); });
            daysRow->addWidget(d);
        }
        daysRow->addStretch();
        sv->addLayout(daysRow);
        v->addWidget(settings);
        settings->setVisible(!values().contains("lat"));
        m_gear = new QToolButton(this);
        m_gear->setText("⚙");
        m_gear->setStyleSheet("QToolButton { border: none; border-radius: 6px; background: rgba(255,255,255,20); color: rgba(255,255,255,140); padding: 2px 6px; }");
        m_gear->adjustSize();
        connect(m_gear, &QToolButton::clicked, this, [settings] { settings->setVisible(!settings->isVisible()); });
        auto* net = new QNetworkAccessManager(this);
        auto get = [this, net](const QUrl& url, std::function<void(const QJsonObject&)> done) {
            QNetworkReply* r = net->get(QNetworkRequest(url));
            connect(r, &QNetworkReply::finished, this, [r, done] {
                done(QJsonDocument::fromJson(r->readAll()).object());
                r->deleteLater();
            });
        };
        auto fetch = [this, get, icon, temp, desc, place, forecast, columns, label](Live*) {
            const QJsonObject d = values();
            if (!d.contains("lat")) return;
            const int count = qBound(1, d["days"].toInt(1), 7);
            QUrl url("https://api.open-meteo.com/v1/forecast");
            url.setQuery(QString("latitude=%1&longitude=%2&current_weather=true&daily=weathercode,temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=%3")
                             .arg(d["lat"].toDouble()).arg(d["lon"].toDouble()).arg(count));
            get(url, [=](const QJsonObject& o) {
                const QJsonObject now = o["current_weather"].toObject(), daily = o["daily"].toObject();
                if (now.isEmpty()) { desc->setText("Weather unavailable"); return; }
                const QString words = weatherText(now["weathercode"].toInt());
                icon->setText(words.section(' ', 0, 0));
                desc->setText(words.section(' ', 1));
                temp->setText(QString::number(qRound(now["temperature"].toDouble())) + "°");
                place->setText(d["name"].toString());
                while (QLayoutItem* old = columns->takeAt(0)) { delete old->widget(); delete old; }
                const QJsonArray days = daily["time"].toArray();
                for (int i = 0; count > 1 && i < days.size(); ++i) {
                    auto* day = new QWidget;
                    auto* dv = new QVBoxLayout(day);
                    dv->setContentsMargins(0, 0, 0, 0);
                    dv->setSpacing(2);
                    dv->addStretch();
                    dv->addWidget(label("font-size: 10px; color: rgba(255,255,255,128);",
                                        QDate::fromString(days[i].toString(), Qt::ISODate).toString("ddd")));
                    dv->addWidget(label("font-family: 'Noto Color Emoji'; font-size: 18px;", weatherText(daily["weathercode"].toArray()[i].toInt()).section(' ', 0, 0)));
                    dv->addWidget(label("font-size: 11px; color: white;",
                                        QString::number(qRound(daily["temperature_2m_max"].toArray()[i].toDouble())) + "°"));
                    dv->addWidget(label("font-size: 11px; color: rgba(255,255,255,100);",
                                        QString::number(qRound(daily["temperature_2m_min"].toArray()[i].toDouble())) + "°"));
                    dv->addStretch();
                    columns->addWidget(day);
                }
                forecast->setVisible(count > 1);
            });
        };
        auto* poll = new Live(30 * 60 * 1000, fetch);
        poll->setFixedHeight(1);
        v->addWidget(poll);
        connect(city, &QLineEdit::returnPressed, this, [this, city, desc, settings, get, fetch] {
            QUrl url("https://geocoding-api.open-meteo.com/v1/search");
            QUrlQuery q;
            q.addQueryItem("name", city->text().trimmed());
            q.addQueryItem("count", "1");
            url.setQuery(q);
            get(url, [this, city, desc, settings, fetch](const QJsonObject& o) {
                const QJsonObject hit = o["results"].toArray().first().toObject();
                if (hit.isEmpty()) { desc->setText("City not found"); return; }
                QJsonObject d = values();
                d["city"] = city->text().trimmed();
                d["name"] = hit["name"];
                d["lat"] = hit["latitude"];
                d["lon"] = hit["longitude"];
                setConf("data", d);
                settings->hide();
                fetch(nullptr);
            });
        });
    } else if (m_type == "group") {
        auto* grid = new QGridLayout;
        const QJsonArray paths = values()["paths"].toArray();
        const int columns = qMax(2, int(qCeil(qSqrt(double(paths.size())))));
        const int cell = m_store->cellSize();
        for (int i = 0; i < paths.size(); ++i) {
            const QString path = paths[i].toString();
            auto* b = new QToolButton;
            b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            b->setAutoRaise(true);
            b->setIcon(DesktopUtil::iconFor(path, m_store->data["iconOverrides"].toObject()));
            b->setIconSize(QSize(cell / 2, cell / 2));
            b->setText(b->fontMetrics().elidedText(QFileInfo(path).fileName(), Qt::ElideRight, cell - 8).replace('&', "&&"));
            b->setToolTip(path);
            b->setFixedWidth(cell);
            connect(b, &QToolButton::clicked, this, [this, path] { DesktopUtil::open(path, m_store->data["openWithMap"].toObject()); });
            grid->addWidget(b, i / columns, i % columns);
        }
        v->addLayout(grid);
        v->addStretch();
    }
}

void DeskWidget::paintEvent(QPaintEvent*) {
    if (conf()["transparent"].toBool()) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QColor c(34, 34, 40, 165);                       // smoked glass, readable on any wallpaper
    const QColor tint(values()["color"].toString());
    if (tint.isValid()) c = QColor(tint.red(), tint.green(), tint.blue(), 90);
    p.setPen(QColor(255, 255, 255, 51));
    p.setBrush(c);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 16, 16);
    p.setPen(QColor(255, 255, 255, 25));
    p.drawLine(1, 29, width() - 1, 29);
    p.setPen(QColor(255, 255, 255, 110));
    p.drawLine(width() - 12, height() - 5, width() - 5, height() - 12);
}

void DeskWidget::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    raise();
    m_press = e->position().toPoint();
    m_resizing = m_press.x() > width() - 18 && m_press.y() > height() - 18;
    m_dragging = !m_resizing;
}

void DeskWidget::mouseMoveEvent(QMouseEvent* e) {
    const QPoint p = e->position().toPoint();
    if (m_dragging) {
        const QPoint to = pos() + p - m_press;
        move(qBound(0, to.x(), parentWidget()->width() - 40), qBound(0, to.y(), parentWidget()->height() - 40));
    } else if (m_resizing) {
        resize(qMax(130, p.x()), qMax(70, p.y()));
    }
}

void DeskWidget::mouseReleaseEvent(QMouseEvent*) {
    if (m_dragging) {
        setConf("wx", x());
        setConf("wy", y());
    } else if (m_resizing) {
        setConf("wpx", width());
        setConf("hpx", height());
    }
    m_dragging = m_resizing = false;
}

void DeskWidget::resizeEvent(QResizeEvent*) {
    if (m_grip) m_grip->move(width() - 14, height() - 14);
    if (m_gear) m_gear->move(width() - 28, 32);
}

void DeskWidget::contextMenuEvent(QContextMenuEvent* e) {
    auto* m = new QMenu(this);
    m->setAttribute(Qt::WA_DeleteOnClose);
    m->addAction(conf()["transparent"].toBool() ? "Show background" : "Transparent background", this, [this] {
        setConf("transparent", !conf()["transparent"].toBool());
        updateChrome(false);
        update();
    });
    m->addAction(conf()["autofade"].toBool() ? "Stop auto fade" : "Auto fade until hovered", this, [this] {
        setConf("autofade", !conf()["autofade"].toBool());
        fadeTo(underMouse() ? 1.0 : restingOpacity());
    });
    m->addAction("Move to other page", this, [this] { setConf("wpage", 1 - page()); emit changed(); });
    if (m_type == "group") {
        m->addAction("Rename group…", this, [this] {
            bool ok = false;
            const QString t = QInputDialog::getText(nullptr, "Group", "Name:", QLineEdit::Normal, values()["title"].toString(), &ok);
            if (ok && !t.isEmpty()) { setValue("title", t); emit changed(); }
        });
        m->addAction("Colour…", this, [this] {
            const QColor c = QColorDialog::getColor(Qt::white, nullptr, "Group colour");
            if (c.isValid()) { setValue("color", c.name()); update(); }
        });
    }
    if (m_type == "weather") {
        for (int n : {1, 3, 5, 7})
            m->addAction(QString("Show %1 day(s)").arg(n), this, [this, n] { setValue("days", n); emit changed(); });
    }
    m->popup(e->globalPos());
}
