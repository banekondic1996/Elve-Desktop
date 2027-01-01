#include <QEvent>
#include "Modules.h"
#include "core/Run.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QHash>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

struct Layout { QString id, name, label; };

QString twoLetters(const QString& code, const QString& name = {}) {
    static const QHash<QString, QString> lang{
        {"us", "EN"}, {"gb", "EN"}, {"ca", "EN"}, {"au", "EN"}, {"ie", "EN"}, {"de", "DE"}, {"at", "DE"}, {"ch", "DE"},
        {"fr", "FR"}, {"be", "FR"}, {"es", "ES"}, {"latam", "ES"}, {"it", "IT"}, {"ru", "RU"}, {"ua", "UK"}, {"by", "BE"},
        {"cz", "CS"}, {"rs", "SR"}, {"si", "SL"}, {"gr", "EL"}, {"il", "HE"}, {"ara", "AR"}, {"ir", "FA"}, {"in", "HI"},
        {"jp", "JA"}, {"cn", "ZH"}, {"tw", "ZH"}, {"kr", "KO"}, {"br", "PT"}, {"se", "SV"}, {"dk", "DA"}, {"ee", "ET"},
        {"ge", "KA"}, {"am", "HY"}, {"kz", "KK"}, {"eng", "EN"}, {"rus", "RU"}, {"deu", "DE"}, {"ger", "DE"},
        {"fra", "FR"}, {"fre", "FR"}, {"spa", "ES"}, {"ita", "IT"}, {"ukr", "UK"}, {"pol", "PL"}, {"jpn", "JA"},
        {"kor", "KO"}, {"zho", "ZH"}, {"chi", "ZH"}, {"por", "PT"}, {"tur", "TR"}};
    if (lang.contains(code.toLower())) return lang[code.toLower()];
    static const std::pair<const char*, const char*> engines[] = {
        {"mozc|anthy|kkc|skk", "JA"}, {"pinyin|cangjie|zhuyin|chewing|wubi|rime", "ZH"}, {"hangul", "KO"},
        {"unikey|bamboo", "VI"}, {"m17n:ar", "AR"}, {"m17n:ru", "RU"}};
    for (const auto& [pattern, label] : engines)
        if (code.contains(QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption))) return label;
    QString letters = name.isEmpty() ? code : name;
    letters.remove(QRegularExpression("[^A-Za-z]"));
    return letters.left(2).toUpper();
}

class Osd : public QWidget {
public:
    Osd() {
        setWindowTitle("elve-layout-osd");
        new QVBoxLayout(this);
        m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this, &QWidget::hide);
    }
    void flash(const QList<Layout>& layouts, int current) {
        qDeleteAll(findChildren<QLabel*>());
        for (int i = 0; i < layouts.size(); ++i) {
            auto* l = new QLabel(layouts[i].label + "    " + layouts[i].name);
            l->setTextFormat(Qt::PlainText);
            l->setStyleSheet(i == current ? "background: rgba(128,128,128,70); border-radius: 9px; padding: 8px 12px; font-weight: 600;"
                                          : "padding: 8px 12px;");
            layout()->addWidget(l);
        }
        Surface::Spec s;
        s.layer = Surface::Layer::Overlay;
        s.size = {260, 20 + int(layouts.size()) * 40};
        s.clickThrough = true;
        s.scope = "elve-osd";
        hide();
        Surface::configure(this, s);
        show();
        m_timer.start(1400);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Theme::instance().borderColor());
        p.setBrush(Theme::instance().solidColor());
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
    }
private:
    QTimer m_timer;
};

// Current layout on the bar: click for the list, right-click for the next one.
// Sources in order: KDE's layout service, IBus, then the configured XKB list (display only).
class KeyboardButton : public QToolButton {
    Q_OBJECT
public:
    explicit KeyboardButton(QWidget* parent) : QToolButton(parent) {
        setObjectName("keyboardLayout");       // the taskbar sizes it
        setFixedSize(32, 24);
        setContextMenuPolicy(Qt::CustomContextMenu);
        connect(&Theme::instance(), &Theme::changed, this, [this] { restyle(); });
        restyle();
        hide();
        connect(this, &QToolButton::clicked, this, [this] { refresh([this] { openMenu(); }); });
        connect(this, &QWidget::customContextMenuRequested, this, [this] { next(); });
        connect(&Shell::instance(), &Shell::shortcut, this, [this](const QString& id) {
            if (id == "layout") next();
            else if (id == "layout-show") refresh([this] {       // the compositor already switched
                if (m_backend == Static && !m_layouts.isEmpty()) m_current = (m_current + 1) % m_layouts.size();
                update_();
                flash();
            });
        });
        QDBusConnection::sessionBus().connect("org.kde.keyboard", "/Layouts", "org.kde.KeyboardLayouts", "layoutChanged",
                                              this, SLOT(externalChange()));
        connect(&m_poll, &QTimer::timeout, this, [this] { refresh(); });
        refresh();
    }
    ~KeyboardButton() override { delete m_osd; }

protected:
    bool event(QEvent* e) override {
        if (e->type() == QEvent::DynamicPropertyChange
            && static_cast<QDynamicPropertyChangeEvent*>(e)->propertyName() == "modern") restyle();
        return QToolButton::event(e);
    }
    void resizeEvent(QResizeEvent* e) override { QToolButton::resizeEvent(e); restyle(); }

private slots:
    void externalChange() { refresh([this] { flash(); }); }

private:
    enum Backend { Static, Kde, Ibus };
    using Done = std::function<void()>;

    void restyle() {                           // a radius over half the height would draw square
        const Theme& t = Theme::instance();
        if (property("modern").toBool()) {     // new style: text only until hovered
            setStyleSheet(QString("QToolButton { border: none; border-radius: %1px; background: transparent; font-size: 12px; }"
                                  "QToolButton:hover { background: rgba(128,128,128,60); }")
                              .arg(height() / 2 * t.roundness() / 100));
            return;
        }
        setStyleSheet(QString("QToolButton { border: none; border-radius: %1px; background: rgba(%3,%3,%3,%2); font-size: 12px; }"
                              "QToolButton:hover { background: rgb(105,105,105); }")
                          .arg(height() / 2 * t.roundness() / 100).arg(t.pillColor().alpha()).arg(t.pillColor().red()));       // the calendar button's colour
    }

    QDBusMessage kde(const QString& method, const QVariantList& args = {}) {
        QDBusMessage m = QDBusMessage::createMethodCall("org.kde.keyboard", "/Layouts", "org.kde.KeyboardLayouts", method);
        m.setArguments(args);
        return QDBusConnection::sessionBus().call(m, QDBus::Block, 300);
    }
    bool loadKde() {
        const QDBusMessage r = kde("getLayoutsList");
        if (r.type() != QDBusMessage::ReplyMessage || r.arguments().isEmpty()) return false;
        QList<Layout> list;
        const QDBusArgument a = r.arguments().first().value<QDBusArgument>();
        a.beginArray();
        while (!a.atEnd()) {
            QString code, display, name;
            a.beginStructure();
            a >> code >> display >> name;
            a.endStructure();
            list.append({QString::number(list.size()), name.isEmpty() ? code.toUpper() : name, twoLetters(code, name)});
        }
        a.endArray();
        if (list.isEmpty()) return false;
        m_layouts = list;
        m_current = kde("getLayout").arguments().value(0).toInt();
        m_backend = Kde;
        return true;
    }
    void loadStatic(Done done) {
        const QSettings kx(QDir::homePath() + "/.config/kxkbrc", QSettings::IniFormat);
        QStringList codes = kx.value("Layout/LayoutList").toStringList();
        QStringList variants = kx.value("Layout/VariantList").toStringList();
        if (codes.isEmpty()) {
            codes = qEnvironmentVariable("XKB_DEFAULT_LAYOUT").split(',', Qt::SkipEmptyParts);
            variants = qEnvironmentVariable("XKB_DEFAULT_VARIANT").split(',');
        }
        auto apply = [this, done](const QStringList& codes, const QStringList& variants) {
            m_backend = Static;
            m_layouts.clear();
            for (int i = 0; i < codes.size(); ++i) {
                const QString v = variants.value(i).trimmed();
                m_layouts.append({codes[i], codes[i].toUpper() + (v.isEmpty() ? QString() : " (" + v + ')'), twoLetters(codes[i])});
            }
            finish(done);
        };
        if (!codes.isEmpty()) { apply(codes, variants); return; }
        runAsync(this, "setxkbmap", {"-query"}, [apply](int, const QString& out, const QString&) {
            auto field = [&out](const char* key) {
                return QRegularExpression(QString(key) + R"(:\s*(\S+))").match(out).captured(1).split(',', Qt::SkipEmptyParts);
            };
            apply(field("layout"), field("variant"));
        });
    }
    void refresh(Done done = {}) {
        if (loadKde()) { finish(done); return; }
        runAsync(this, "ibus", {"engine"}, [this, done](int code, const QString& out, const QString&) {
            const QString active = out.trimmed();
            if (code != 0 || active.isEmpty()) { loadStatic(done); return; }
            runAsync(this, "gsettings", {"get", "org.freedesktop.ibus.general", "preload-engines"},
                     [this, done, active](int, const QString& out, const QString&) {
                QStringList ids;
                static const QRegularExpression quoted("'([^']+)'");
                for (auto it = quoted.globalMatch(out); it.hasNext();) ids << it.next().captured(1);
                if (!ids.contains(active)) ids << active;
                m_layouts.clear();
                for (const QString& id : std::as_const(ids)) {
                    const QStringList parts = id.split(':');
                    const bool xkb = id.startsWith("xkb:");
                    const QString label = xkb ? twoLetters(parts.value(1)) : twoLetters(id);
                    m_layouts.append({id, xkb ? parts.value(1).toUpper() + ' ' + parts.value(2) : id, label});
                }
                m_current = qMax(0, int(ids.indexOf(active)));
                m_backend = Ibus;
                finish(done);
            });
        });
    }
    void finish(const Done& done) {
        update_();
        // IBus has no change signal; only then is a slow poll needed.
        if (m_backend == Ibus && m_layouts.size() > 1) { if (!m_poll.isActive()) m_poll.start(3000); }
        else m_poll.stop();
        if (done) done();
    }
    void update_() {
        setVisible(!m_layouts.isEmpty());
        if (m_layouts.isEmpty()) return;
        m_current = qBound(0, m_current, int(m_layouts.size()) - 1);
        setText(m_layouts[m_current].label);
        setToolTip("Keyboard layout: " + m_layouts[m_current].name);
    }
    void flash() {
        if (m_layouts.isEmpty()) return;
        if (!m_osd) m_osd = new Osd;
        m_osd->flash(m_layouts, m_current);
    }
    void switchTo(int index) {
        if (index < 0 || index >= m_layouts.size()) return;
        auto done = [this] { QTimer::singleShot(120, this, [this] { refresh([this] { flash(); }); }); };
        if (m_backend == Kde) { kde("setLayout", {QVariant::fromValue(uint(index))}); done(); }
        else if (m_backend == Ibus) runAsync(this, "ibus", {"engine", m_layouts[index].id}, [done](int, const QString&, const QString&) { done(); });
        else { m_current = index; update_(); flash(); }     // the compositor does the switching
    }
    void next() {
        refresh([this] { if (!m_layouts.isEmpty()) switchTo((m_current + 1) % m_layouts.size()); });
    }
    void openMenu() {
        auto* menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->setProperty("checks", true);
        for (int i = 0; i < m_layouts.size(); ++i) {
            QAction* a = menu->addAction(m_layouts[i].label + "   " + m_layouts[i].name);
            a->setCheckable(true);
            a->setChecked(i == m_current);
            a->setEnabled(m_backend != Static);
            connect(a, &QAction::triggered, this, [this, i] { switchTo(i); });
        }
        if (m_backend == Static) menu->addAction("Switch with your keyboard shortcut")->setEnabled(false);
        menu->popup(mapToGlobal(QPoint(0, -menu->sizeHint().height() - 8)));
    }

    QList<Layout> m_layouts;
    int m_current = 0;
    Backend m_backend = Static;
    QTimer m_poll;
    Osd* m_osd = nullptr;
};
}

namespace Modules { QWidget* createKeyboardLayoutButton(QWidget* parent) { return new KeyboardButton(parent); } }
#include "Keyboard.moc"
