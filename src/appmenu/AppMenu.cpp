#include "Modules.h"
#include "core/Apps.h"
#include "core/Config.h"
#include "core/Popup.h"
#include "core/Shell.h"
#include "core/Theme.h"
#include <QDir>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QTimer>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <pwd.h>
#include <unistd.h>

namespace {

QString cleanExec(const QString& exec) { return QString(exec).remove(QRegularExpression("%[a-zA-Z]")).trimmed(); }

QList<AppEntry> launchable() {
    QList<AppEntry> out;
    for (const AppEntry& a : AppDb::instance().all())
        if (!a.noDisplay && !a.exec.isEmpty()) out << a;
    return out;
}

// Drag handle in the top-right corner of the menu.
class Grip : public QWidget {
public:
    std::function<void(QPoint)> dragged;
    std::function<void()> released;
    explicit Grip(QWidget* parent) : QWidget(parent) {
        setFixedSize(16, 16);
        setCursor(Qt::SizeBDiagCursor);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(Theme::instance().dimTextColor());
        p.drawLine(4, 4, 12, 12);
        p.drawLine(8, 4, 12, 8);
    }
    void mousePressEvent(QMouseEvent* e) override { m_last = e->globalPosition().toPoint(); }
    void mouseMoveEvent(QMouseEvent* e) override {
        const QPoint now = e->globalPosition().toPoint();
        dragged(now - m_last);
        m_last = now;
    }
    void mouseReleaseEvent(QMouseEvent*) override { released(); }
private:
    QPoint m_last;
};

// Category row: name on the left, app count in a badge on the right.
class CategoryDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        const Theme& t = Theme::instance();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(Qt::NoPen);
        if (o.state & (QStyle::State_Selected | QStyle::State_MouseOver)) {
            p->setBrush(t.dark() ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 24));
            p->drawRoundedRect(o.rect.adjusted(0, 1, 0, -1), 6, 6);
        }
        QFont f = o.font;
        f.setWeight(QFont::Medium);
        p->setFont(f);
        p->setPen(t.textColor());
        p->drawText(o.rect.adjusted(16, 0, -44, 0), Qt::AlignLeft | Qt::AlignVCenter, i.data().toString());
        const QRect badge(o.rect.right() - 34, o.rect.center().y() - 8, 18, 16);
        p->setPen(Qt::NoPen);
        p->setBrush(t.dark() ? QColor(255, 255, 255, 34) : QColor(0, 0, 0, 24));
        p->drawRoundedRect(badge, 8, 8);
        f.setPixelSize(10);
        p->setFont(f);
        p->setPen(t.textColor());
        p->drawText(badge, Qt::AlignCenter, i.data(Qt::UserRole + 1).toString());
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {0, 36}; }
};

class AppMenu : public Popup {
public:
    AppMenu() {
        m_cfg = Config::readObject("appmenu.json");
        for (const auto& v : m_cfg["pinned"].toArray()) m_pinned << v.toString();

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(9, 16, 12, 12);
        row->setSpacing(22);
        auto* side = new QVBoxLayout;
        row->addLayout(side);

        auto* user = new QHBoxLayout;
        auto* avatar = new QLabel;
        avatar->setFixedSize(40, 40);
        auto* name = new QLabel;
        name->setStyleSheet("font-weight: 600;");
        name->setTextFormat(Qt::PlainText);
        user->addWidget(avatar);
        user->addWidget(name, 1);
        side->addLayout(user);
        loadUser(avatar, name);

        m_categories = new QListWidget;
        m_categories->setMouseTracking(true);
        m_categories->setFocusPolicy(Qt::NoFocus);
        m_categories->setItemDelegate(new CategoryDelegate(m_categories));
        m_categories->setFixedWidth(163);
        side->addWidget(m_categories, 1);
        m_search = new QLineEdit;
        m_search->setPlaceholderText("Search apps...");
        m_search->setClearButtonEnabled(true);
        m_search->setFixedWidth(155);
        m_search->setStyleSheet("QLineEdit { background: rgba(128,128,128,45); border: 1px solid rgba(128,128,128,90); border-radius: 8px; padding: 7px 10px; }");
        m_search->installEventFilter(this);
        setFocusProxy(m_search);
        side->addWidget(m_search);

        m_grid = new QListWidget;
        m_grid->setViewMode(QListView::IconMode);
        m_grid->setMovement(QListView::Static);
        m_grid->setResizeMode(QListView::Adjust);
        m_grid->setIconSize({40, 40});
        m_grid->setGridSize({104, 92});
        m_grid->setWordWrap(true);
        m_grid->setTextElideMode(Qt::ElideRight);
        m_grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        m_grid->setContextMenuPolicy(Qt::CustomContextMenu);
        row->addWidget(m_grid, 1);

        m_grip = new Grip(this);
        m_grip->dragged = [this](QPoint d) {
            const QSize s = preferredSize();
            m_cfg["width"] = qMax(520, s.width() + d.x());
            m_cfg["height"] = qMax(360, s.height() - d.y());
            requestRelayout();
        };
        m_grip->released = [this] { save(); };

        // Hovering a category switches to it; while searching the list stays on "All Apps".
        connect(m_categories, &QListWidget::itemEntered, this, [this](QListWidgetItem* it) {
            if (m_search->text().isEmpty()) m_categories->setCurrentItem(it);
        });
        connect(m_categories, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
            if (!it || m_building) return;
            m_category = it->data(Qt::UserRole).toString();
            fill();
        });
        connect(m_categories, &QListWidget::itemClicked, this, [this] { m_search->clear(); });
        connect(m_search, &QLineEdit::textChanged, this, [this](const QString& t) {
            if (!t.isEmpty() && m_category != "all") select("all");
            else fill();
        });
        connect(m_grid, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { launch(it); });
        connect(m_grid, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) { launch(it); });
        connect(m_grid, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) { contextMenu(at); });
        QTimer::singleShot(1500, this, [this] { if (m_stale) rebuild(); });   // ready before the first click
        connect(&AppDb::instance(), &AppDb::changed, this, [this] { m_stale = true; if (isVisible()) rebuild(); });
    }

    QSize preferredSize() const override { return {m_cfg["width"].toInt(720), m_cfg["height"].toInt(520)}; }
    bool wantsKeyboard() const override { return true; }
    void aboutToShow() override {
        if (m_stale) rebuild();
        closeEditor();
        // The grid stays built between openings; refill only when something else was showing.
        if (!m_search->text().isEmpty()) m_search->clear();
        if (m_category != "all" || !m_grid->count()) select("all");
        m_grid->scrollToTop();
        QMetaObject::invokeMethod(m_search, qOverload<>(&QWidget::setFocus), Qt::QueuedConnection);
    }

protected:
    // The darker left column of the old menu.
    void paintEvent(QPaintEvent* e) override {
        Popup::paintEvent(e);
        const int edge = 180;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath round, left;
        round.addRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 15, 15);
        left.addRect(0, 0, edge, height());
        p.fillPath(round.intersected(left), Theme::instance().dark() ? QColor(0, 0, 0, 170) : QColor(0, 0, 0, 18));
        p.fillRect(edge, 1, 1, height() - 2, Theme::instance().borderColor());
    }
    void resizeEvent(QResizeEvent*) override {
        m_grip->move(width() - 18, 2);
        if (m_editor) m_editor->setGeometry(rect());
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == m_search && e->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent*>(e)->key();
            if ((key == Qt::Key_Return || key == Qt::Key_Enter) && m_grid->count()) {
                launch(m_grid->item(0));
                return true;
            }
            if (key == Qt::Key_Down && m_grid->count()) {
                m_grid->setFocus();
                m_grid->setCurrentRow(0);
                return true;
            }
        }
        return Popup::eventFilter(o, e);
    }

private:
    static void loadUser(QLabel* avatar, QLabel* name) {
        const passwd* pw = getpwuid(getuid());
        const QString login = pw ? QString::fromLocal8Bit(pw->pw_name) : qEnvironmentVariable("USER");
        const QString full = pw ? QString::fromLocal8Bit(pw->pw_gecos).section(',', 0, 0).trimmed() : QString();
        name->setText(full.isEmpty() ? login : full);
        const QString home = QDir::homePath();
        for (const QString& path : {home + "/.face", home + "/.face.icon", "/var/lib/AccountsService/icons/" + login,
                                    home + "/.local/share/icons/face.png"}) {
            QPixmap face(path);
            if (face.isNull()) continue;
            face = face.scaled(80, 80, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            QPixmap round(80, 80);
            round.fill(Qt::transparent);
            QPainter p(&round);
            p.setRenderHint(QPainter::Antialiasing);
            QPainterPath circle;
            circle.addEllipse(0, 0, 80, 80);
            p.setClipPath(circle);
            p.drawPixmap(0, 0, face);
            p.end();
            round.setDevicePixelRatio(2);
            avatar->setPixmap(round);
            return;
        }
        avatar->hide();
    }

    void save() {
        m_cfg["pinned"] = QJsonArray::fromStringList(m_pinned);
        Config::write("appmenu.json", m_cfg);
    }

    void rebuild() {
        m_stale = false;
        m_apps = launchable();
        m_building = true;
        m_categories->clear();
        auto add = [this](const QString& label, const QString& key) {
            const int n = appsIn(key).size();
            if (!n && key != "all") return;
            auto* it = new QListWidgetItem(label, m_categories);
            it->setData(Qt::UserRole, key);
            it->setData(Qt::UserRole + 1, n);
        };
        add("Pinned", "pinned");
        add("All Apps", "all");
        static const std::pair<const char*, const char*> categories[] = {
            {"Development", "Development"}, {"Graphics", "Graphics"}, {"Network", "Internet"}, {"Office", "Office"},
            {"AudioVideo", "Audio & Video"}, {"Game", "Games"}, {"Utility", "Utilities"}, {"System", "System"},
            {"Settings", "Settings"}, {"Education", "Education"}, {"Science", "Science"}};
        for (const auto& [key, label] : categories) add(label, key);
        add("Other", "Other");
        m_building = false;
        select(m_category);
    }

    QList<AppEntry> appsIn(const QString& key) const {
        static const QStringList known{"Development", "Graphics", "Network", "Office", "AudioVideo", "Game", "Utility",
                                       "System", "Settings", "Education", "Science"};
        QList<AppEntry> out;
        for (const AppEntry& a : m_apps) {
            bool in = key == "all" || (key == "pinned" && m_pinned.contains(a.id)) || a.categories.contains(key);
            if (key == "Other")
                in = std::none_of(a.categories.begin(), a.categories.end(), [](const QString& c) { return known.contains(c); });
            if (in) out << a;
        }
        return out;
    }

    void select(const QString& key) {
        for (int i = 0; i < m_categories->count(); ++i) {
            if (m_categories->item(i)->data(Qt::UserRole).toString() != key) continue;
            m_category = key;
            m_building = true;
            m_categories->setCurrentRow(i);
            m_building = false;
            fill();
            return;
        }
        if (key != "all") select("all");
    }

    void fill() {
        const QString q = m_search->text().trimmed();
        m_grid->clear();
        for (const AppEntry& a : appsIn(q.isEmpty() ? m_category : QString("all"))) {
            if (!q.isEmpty() && !a.name.contains(q, Qt::CaseInsensitive) && !a.id.contains(q, Qt::CaseInsensitive)
                && !a.exec.contains(q, Qt::CaseInsensitive))
                continue;
            auto* it = new QListWidgetItem(AppDb::icon(a.icon), a.name, m_grid);
            it->setData(Qt::UserRole, a.id);
            it->setToolTip(a.comment.isEmpty() ? a.name : a.name + '\n' + a.comment);
            it->setTextAlignment(Qt::AlignHCenter);
        }
    }

    void launch(QListWidgetItem* it) {
        if (!it) return;
        const AppEntry app = AppDb::instance().byId(it->data(Qt::UserRole).toString());
        requestClose();
        if (app.valid()) AppDb::instance().launch(app);
    }

    void contextMenu(const QPoint& at) {
        auto* it = m_grid->itemAt(at);
        if (!it) return;
        const AppEntry app = AppDb::instance().byId(it->data(Qt::UserRole).toString());
        if (!app.valid()) return;
        auto* m = new QMenu(this);
        m->setAttribute(Qt::WA_DeleteOnClose);
        m->addAction("Launch", this, [this, app] { requestClose(); AppDb::instance().launch(app); });
        m->addAction("Pin to Taskbar", this, [app] { Shell::instance().pinApp(app.id); });
        const bool pinned = m_pinned.contains(app.id);
        m->addAction(pinned ? "Unpin from Menu" : "Pin to Menu", this, [this, app, pinned] {
            if (pinned) m_pinned.removeAll(app.id);
            else m_pinned << app.id;
            save();
            rebuild();
        });
        m->addSeparator();
        m->addAction("Edit Shortcut…", this, [this, app] { openEditor(app); });
        m->popup(m_grid->viewport()->mapToGlobal(at));
    }

    // Drawn inside the menu: a separate dialog window would open underneath the overlay.
    void openEditor(const AppEntry& app) {
        closeEditor();
        m_editor = new QWidget(this);
        m_editor->setAttribute(Qt::WA_StyledBackground);
        m_editor->setObjectName("editor");
        m_editor->setStyleSheet("#editor { border-radius: 16px; background: " + Theme::instance().solidColor().name() + "; }");
        auto* v = new QVBoxLayout(m_editor);
        v->setContentsMargins(60, 40, 60, 40);
        const QString exec = cleanExec(app.exec);
        
        const bool quoted = exec.startsWith('"');
        const QString binary = quoted ? exec.left(exec.indexOf('"', 1) + 1) : exec.section(' ', 0, 0);
        auto field = [v](const QString& label, const QString& value) {
            v->addWidget(new QLabel(label));
            auto* e = new QLineEdit(value);
            v->addWidget(e);
            return e;
        };
        auto* title = new QLabel("Edit Shortcut: " + app.name);
        title->setTextFormat(Qt::PlainText);
        v->addWidget(title);
        auto* command = field("Command (binary or path)", binary);
        auto* args = field("Arguments", exec.mid(binary.size()).trimmed());
        auto* name = field("Display name", app.name);
        v->addStretch();
        auto* buttons = new QHBoxLayout;
        v->addLayout(buttons);
        auto* cancel = new QPushButton("Cancel");
        auto* run = new QPushButton("Launch now");
        auto* pin = new QPushButton("Save && pin");
        for (QPushButton* b : {cancel, run, pin}) buttons->addWidget(b);
        auto line = [command, args] { return (command->text().trimmed() + ' ' + args->text().trimmed()).trimmed(); };
        connect(cancel, &QPushButton::clicked, this, [this] { closeEditor(); });
        connect(run, &QPushButton::clicked, this, [this, line] {
            const QString cmd = line();
            requestClose();
            AppDb::launchCommand(cmd);
        });
        connect(pin, &QPushButton::clicked, this, [this, line, name, app] {
            Shell::instance().pinCommand(name->text().trimmed().isEmpty() ? app.name : name->text().trimmed(), line(), app.icon, app.id);
            closeEditor();
        });
        m_editor->setGeometry(rect());
        m_editor->show();
        command->setFocus();
    }
    void closeEditor() {
        if (!m_editor) return;
        m_editor->hide();
        m_editor->deleteLater();
        m_editor = nullptr;
    }

    QJsonObject m_cfg;
    QStringList m_pinned;
    QList<AppEntry> m_apps;
    QString m_category = "all";
    QListWidget *m_categories, *m_grid;
    QLineEdit* m_search;
    Grip* m_grip;
    QWidget* m_editor = nullptr;
    bool m_stale = true, m_building = false;
};
}

namespace Modules { Popup* createAppMenu() { return new AppMenu; } }
