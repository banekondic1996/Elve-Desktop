#include "Modules.h"
#include "SysInfo.h"
#include "core/Blur.h"
#include "core/Config.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"
#include <QApplication>
#include <QEnterEvent>
#include <QFile>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <functional>
#include <signal.h>

namespace {

QString fmtBytes(double b) {
    if (b >= 1073741824) return QString::number(b / 1073741824, 'f', 2) + " GB";
    if (b >= 1048576) return QString::number(b / 1048576, 'f', 1) + " MB";
    return QString::number(b / 1024, 'f', 0) + " KB";
}
QString fmtRate(double b) { return fmtBytes(b) + "/s"; }

// Runs a command without a shell; calls done(exitCode, stdout, stderr). Dropped if ctx dies.
void run(QObject* ctx, const QString& program, const QStringList& args,
         std::function<void(int, const QString&, const QString&)> done) {
    auto* p = new QProcess(ctx);
    QObject::connect(p, &QProcess::finished, ctx, [p, done](int code, QProcess::ExitStatus status) {
        done(status == QProcess::NormalExit ? code : -1, QString::fromUtf8(p->readAllStandardOutput()),
             QString::fromUtf8(p->readAllStandardError()).trimmed());
        p->deleteLater();
    });
    QObject::connect(p, &QProcess::errorOccurred, ctx, [p, done, program](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        done(127, {}, "Cannot run " + program);
        p->deleteLater();
    });
    p->start(program, args);
}

// ── A sortable table whose rows are updated in place, so selection and scroll survive refreshes ──
class Item : public QTreeWidgetItem {
public:
    bool operator<(const QTreeWidgetItem& o) const override {
        const int c = treeWidget()->sortColumn();
        const QVariant a = data(c, Qt::UserRole), b = o.data(c, Qt::UserRole);
        if (a.typeId() == QMetaType::Double) return a.toDouble() < b.toDouble();
        return text(c).localeAwareCompare(o.text(c)) < 0;
    }
};

struct Row { QString key; QStringList text; QList<double> numbers; QString tip; };   // numbers: NaN = sort as text

class Table : public QTreeWidget {
public:
    Table(const QString& id, const QStringList& headers, const QList<int>& widths, QJsonObject* cfg,
          std::function<void()> save, int sortColumn = 0, Qt::SortOrder order = Qt::AscendingOrder) {
        setHeaderLabels(headers);
        setRootIsDecorated(false);
        setUniformRowHeights(true);
        setContextMenuPolicy(Qt::CustomContextMenu);
        // Columns always fill exactly the width of the sidebar: never a horizontal scrollbar.
        header()->setStretchLastSection(false);
        header()->setMinimumSectionSize(28);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setTextElideMode(Qt::ElideRight);
        const QJsonArray saved = cfg->value("cols").toObject().value(id).toArray();
        for (int i = 0; i < headers.size(); ++i) m_base << qMax(28, saved.at(i).toInt(i < widths.size() ? widths[i] : 80));
        setSortingEnabled(true);
        sortByColumn(sortColumn, order);
        connect(header(), &QHeaderView::sectionResized, this, [this, id, cfg, save](int column, int before, int after) {
            if (m_fitting || !isVisible()) return;
            // Dragging a divider trades width with the next column.
            m_fitting = true;
            if (column + 1 < columnCount()) {
                const int next = qMax(28, columnWidth(column + 1) - (after - before));
                setColumnWidth(column + 1, next);
            }
            m_fitting = false;
            m_base.clear();
            for (int i = 0; i < columnCount(); ++i) m_base << columnWidth(i);
            QTimer::singleShot(0, this, [this] { fit(); });
            QJsonArray a;
            for (int i = 0; i < columnCount(); ++i) a.append(columnWidth(i));
            QJsonObject cols = cfg->value("cols").toObject();
            cols[id] = a;
            (*cfg)["cols"] = cols;
            save();
        });
    }
    void sync(const QList<Row>& rows) {
        setSortingEnabled(false);
        QSet<QString> keep;
        for (const Row& r : rows) {
            keep.insert(r.key);
            Item*& it = m_items[r.key];
            if (!it) {
                it = new Item;
                it->setData(0, Qt::UserRole + 1, r.key);
                addTopLevelItem(it);
            }
            for (int c = 0; c < r.text.size(); ++c) {
                it->setText(c, r.text[c]);
                const double n = r.numbers.value(c, qQNaN());
                it->setData(c, Qt::UserRole, qIsNaN(n) ? QVariant() : QVariant(n));
                it->setToolTip(c, r.tip);
            }
        }
        for (auto i = m_items.begin(); i != m_items.end();) {
            if (keep.contains(i.key())) { ++i; continue; }
            delete i.value();
            i = m_items.erase(i);
        }
        setSortingEnabled(true);
    }
    static QString key(const QTreeWidgetItem* it) { return it ? it->data(0, Qt::UserRole + 1).toString() : QString(); }
    Item* item(const QString& key) const { return m_items.value(key); }
protected:
    bool viewportEvent(QEvent* e) override {
        const bool done = QTreeWidget::viewportEvent(e);
        if (e->type() == QEvent::Resize) fit();
        return done;
    }
private:
    void fit() {
        const int room = viewport()->width(), n = columnCount();
        double sum = 0;
        for (int w : std::as_const(m_base)) sum += w;
        if (room <= 0 || n == 0 || sum <= 0 || m_base.size() != n) return;
        QList<int> widths;
        int total = 0, widest = 0;
        for (int i = 0; i < n; ++i) {
            widths << qMax(28, int(m_base[i] * room / sum));
            total += widths[i];
            if (widths[i] > widths[widest]) widest = i;
        }
        widths[widest] += room - total;
        m_fitting = true;
        for (int i = 0; i < n; ++i) setColumnWidth(i, widths[i]);
        m_fitting = false;
    }
    QList<int> m_base;
    bool m_fitting = false;
    QHash<QString, Item*> m_items;
};

enum Tab { Processes, Network, Services, Users, Startup, Settings };
const char* tabNames[] = {"Task manager", "Network", "Services", "Logged in users", "Startup applications", "Edgy settings"};

QIcon glyph(int kind, const QColor& color) {     // 0..5 = tabs, 6 = pin
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2);
    p.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    auto line = [&](std::initializer_list<QPointF> pts) { p.drawPolyline(QPolygonF(QList<QPointF>(pts))); };
    switch (kind) {
    case Processes: p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2); line({{6, 14}, {9, 14}, {11, 9}, {14, 16}, {16, 12}, {18, 12}}); break;
    case Network: p.drawEllipse(QPointF(12, 12), 9, 9); p.drawEllipse(QPointF(12, 12), 4, 9); line({{3, 12}, {21, 12}}); break;
    case Services:
        p.drawEllipse(QPointF(12, 12), 3, 3); p.drawEllipse(QPointF(12, 12), 7, 7);
        for (int i = 0; i < 8; ++i) { p.save(); p.translate(12, 12); p.rotate(i * 45); p.drawLine(QPointF(0, -7), QPointF(0, -10)); p.restore(); }
        break;
    case Users: p.drawEllipse(QPointF(12, 8), 4, 4); p.drawArc(QRectF(4, 15, 16, 12), 0, 180 * 16); break;
    case Startup: line({{12, 3}, {12, 11}}); p.drawArc(QRectF(4, 5, 16, 16), 135 * 16, 270 * 16); break;
    case Settings:
        line({{4, 7}, {13, 7}}); line({{19, 7}, {20, 7}}); line({{4, 17}, {5, 17}}); line({{11, 17}, {20, 17}});
        p.drawEllipse(QPointF(16, 7), 2.5, 2.5); p.drawEllipse(QPointF(8, 17), 2.5, 2.5); break;
    default: line({{9, 3}, {15, 3}, {14, 9}, {17, 12}, {17, 14}, {7, 14}, {7, 12}, {10, 9}, {9, 3}}); line({{12, 14}, {12, 21}});
    }
    p.end();
    return QIcon(pm);
}

QLabel* heading(const QString& text) {
    auto* l = new QLabel(text);
    l->setStyleSheet("font-size: 16px; font-weight: 600;");
    return l;
}

// ── The sidebar window. All sampling stops when it is hidden. ──
class Sidebar : public QWidget {
public:
    std::function<void()> save;

    Sidebar(QJsonObject* cfg, std::function<void()> saveFn, std::function<void()> hoverChanged)
        : save(std::move(saveFn)), m_cfg(cfg), m_hoverChanged(std::move(hoverChanged)) {
        setWindowTitle("elve-edgy");
        m_refresh = new QTimer(this);
        connect(m_refresh, &QTimer::timeout, this, [this] { refresh(); });
        m_leave.setSingleShot(true);
        connect(&m_leave, &QTimer::timeout, this, [this] {
            if (m_pinned || underMouse() || QApplication::activePopupWidget()) return;
            hide();
        });

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(14, 12, 6, 12);
        m_stack = new QStackedWidget;
        row->addWidget(m_stack, 1);
        buildProcesses();
        buildNetwork();
        buildServices();
        buildUsers();
        buildStartup();
        buildSettings();

        auto* bar = new QVBoxLayout;
        row->addLayout(bar);
        for (int i = Processes; i <= Settings; ++i) {
            auto* b = new QToolButton;
            b->setToolTip(tabNames[i]);
            b->setCheckable(true);
            b->setIconSize({22, 22});
            b->setFixedSize(38, 38);
            connect(b, &QToolButton::clicked, this, [this, i] { select(i); });
            m_tabs << b;
        }
        m_pin = new QToolButton;
        m_pin->setCheckable(true);
        m_pin->setIconSize({22, 22});
        m_pin->setFixedSize(38, 38);
        m_pin->setToolTip("Pin: keep open and resizable");
        connect(m_pin, &QToolButton::toggled, this, [this](bool on) { m_pinned = on; update(); });
        for (int i = Processes; i < Settings; ++i) bar->addWidget(m_tabs[i]);
        bar->addStretch();
        bar->addWidget(m_pin);
        bar->addWidget(m_tabs[Settings]);
        setMouseTracking(true);
        connect(&Theme::instance(), &Theme::changed, this, [this] { paintIcons(); update(); });
        paintIcons();
    }

    Surface::Spec spec() const {
        Surface::Spec s;
        s.layer = Surface::Layer::Top;
        s.anchors = Qt::TopEdge | Qt::BottomEdge | Qt::RightEdge;
        s.size = {width_(), 600};
        s.keyboard = Surface::Keyboard::OnDemand;
        s.scope = "elve-edgy";
        return s;
    }

    void open(bool fromHover) {
        if (!isVisible()) {
            Surface::update(this, spec());
            show();
            raise();
            if (!fromHover) activateWindow();
            select(m_current);
        }
        // Opened by the mouse but never entered: close again.
        if (fromHover) m_leave.start(1500);
        else m_leave.stop();
    }

    void select(int tab) {
        m_current = tab;
        m_stack->setCurrentIndex(tab);
        for (int i = 0; i < m_tabs.size(); ++i) m_tabs[i]->setChecked(i == tab);
        m_refresh->stop();
        if (!isVisible()) return;
        refresh();
        if (tab == Processes) { QTimer::singleShot(400, this, [this] { if (isVisible() && m_current == Processes) refresh(); }); m_refresh->start(1500); }
        else if (tab == Network) m_refresh->start(2000);
        else if (tab == Users) m_refresh->start(20000);
    }

protected:
    void hideEvent(QHideEvent*) override {
        m_refresh->stop();
        m_leave.stop();
        m_pin->setChecked(false);
    }
    void enterEvent(QEnterEvent*) override { m_leave.stop(); }
    void leaveEvent(QEvent*) override { if (!m_pinned) m_leave.start(450); }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Escape) hide();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(rect(), Theme::instance().panelColor());     // same as the taskbar
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.fillRect(0, 0, 1, height(), Theme::instance().borderColor());
        if (m_pinned) p.fillRect(3, height() / 2 - 24, 4, 48, Theme::instance().borderColor());
    }
    // While pinned, dragging the left edge changes the width.
    void mousePressEvent(QMouseEvent* e) override {
        if (m_pinned && e->position().x() < 12) m_grab = e->position().x();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        setCursor(m_pinned && e->position().x() < 12 ? Qt::SizeHorCursor : Qt::ArrowCursor);
        if (m_grab < 0 || !(e->buttons() & Qt::LeftButton)) return;
        const int limit = QGuiApplication::primaryScreen()->geometry().width() - 20;
        const int w = qBound(340, int(width() - (e->position().x() - m_grab)), limit);
        if (w == width_()) return;
        (*m_cfg)["width"] = w;
        Surface::update(this, spec());
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        if (m_grab >= 0) save();
        m_grab = -1;
    }

private:
    int width_() const { return qBound(340, m_cfg->value("width").toInt(470), 4000); }

    void paintIcons() {
        const QColor c = Theme::instance().textColor();
        for (int i = 0; i < m_tabs.size(); ++i) m_tabs[i]->setIcon(glyph(i, c));
        m_pin->setIcon(glyph(6, c));
        const QString checked = QString("QToolButton { border: none; border-radius: 8px; background: transparent; }"
                                        "QToolButton:hover { background: rgba(128,128,128,60); }"
                                        "QToolButton:checked { background: rgba(%1,%2,%3,150); }")
                                    .arg(Theme::instance().accent().red()).arg(Theme::instance().accent().green())
                                    .arg(Theme::instance().accent().blue());
        for (QToolButton* b : std::as_const(m_tabs)) b->setStyleSheet(checked);
        m_pin->setStyleSheet(checked);
    }

    QVBoxLayout* page(const QString& title, QLabel** note = nullptr) {
        auto* w = new QWidget;
        auto* v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        auto* top = new QHBoxLayout;
        top->addWidget(heading(title));
        top->addStretch();
        if (note) {
            *note = new QLabel;
            top->addWidget(*note);
        }
        v->addLayout(top);
        m_stack->addWidget(w);
        return v;
    }

    Table* table(const QString& id, const QStringList& headers, const QList<int>& widths, int sort = 0,
                 Qt::SortOrder order = Qt::AscendingOrder) {
        return new Table(id, headers, widths, m_cfg, [this] { m_saveLater(); }, sort, order);
    }

    void m_saveLater() {
        if (m_savePending) return;
        m_savePending = true;
        QTimer::singleShot(600, this, [this] { m_savePending = false; save(); });
    }

    void refresh() {
        if (!isVisible()) return;
        switch (m_current) {
        case Processes: refreshProcesses(); break;
        case Network: refreshNetwork(); break;
        case Services: refreshServices(); break;
        case Users: refreshUsers(); break;
        case Startup: refreshStartup(); break;
        }
    }

    // ── Task manager ──
    void buildProcesses() {
        auto* v = page("Task manager", &m_procCount);
        // Two cards with big numbers above the title, as in the old panel.
        auto* stats = new QHBoxLayout;
        stats->setSpacing(8);
        auto card = [stats](const QString& label, QLabel*& value, QLabel** detail) {
            auto* box = new QWidget;
            box->setAttribute(Qt::WA_StyledBackground);
            box->setObjectName("stat");
            box->setStyleSheet("#stat { border: 1px solid rgba(128,128,128,70); border-radius: 10px; background: rgba(128,128,128,18); }");
            auto* in = new QVBoxLayout(box);
            in->setContentsMargins(10, 8, 10, 8);
            in->setSpacing(1);
            auto* name = new QLabel(label);
            name->setStyleSheet("font-size: 11px; color: rgb(154,160,166);");
            in->addWidget(name);
            value = new QLabel("0%");
            value->setStyleSheet("font-size: 22px; font-weight: 600;");
            in->addWidget(value);
            if (detail) {
                *detail = new QLabel;
                (*detail)->setStyleSheet("font-size: 11px; color: rgb(154,160,166);");
                in->addWidget(*detail);
            }
            in->addStretch();
            stats->addWidget(box, 1);
        };
        card("CPU", m_cpu, nullptr);
        card("Memory", m_mem, &m_gb);
        v->insertLayout(0, stats);
        m_procs = table("proc-table", {"Name", "CPU", "Memory"}, {210, 70, 90}, 1, Qt::DescendingOrder);
        v->addWidget(m_procs, 1);
        auto* bottom = new QHBoxLayout;
        m_procStatus = new QLabel("Select a process");
        m_kill = new QPushButton("Kill process");
        m_kill->setEnabled(false);
        m_procStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        bottom->addWidget(m_procStatus, 1);
        bottom->addWidget(m_kill);
        v->addLayout(bottom);
        connect(m_procs, &QTreeWidget::itemSelectionChanged, this, [this] {
            const auto sel = m_procs->selectedItems();
            m_kill->setEnabled(!sel.isEmpty());
            m_procStatus->setText(sel.isEmpty() ? "Select a process"
                                                : sel[0]->text(0) + " (PID " + Table::key(sel[0]).section(':', 0, 0) + ")");
        });
        auto killSelected = [this] {
            const auto sel = m_procs->selectedItems();
            if (!sel.isEmpty()) killProcess(Table::key(sel[0]));
        };
        connect(m_kill, &QPushButton::clicked, this, killSelected);
        connect(m_procs, &QWidget::customContextMenuRequested, this, [this, killSelected](const QPoint& at) {
            auto* it = m_procs->itemAt(at);
            if (!it) return;
            m_procs->setCurrentItem(it);
            menu(m_procs, at, "Kill process", killSelected);
        });
    }
    void menu(Table* t, const QPoint& at, const QString& label, std::function<void()> action) {
        auto* m = new QMenu(this);
        m->setAttribute(Qt::WA_DeleteOnClose);
        connect(m->addAction(label), &QAction::triggered, this, action);
        connect(m, &QMenu::aboutToHide, this, [this] { if (!m_pinned) m_leave.start(1200); });
        m->popup(t->viewport()->mapToGlobal(at));
    }
    // SIGTERM, then SIGKILL if the same process is still there after 1.5 s.
    void killProcess(const QString& key) {
        const int pid = key.section(':', 0, 0).toInt();
        const QString start = key.section(':', 1);
        if (pid <= 1 || SysInfo::startTime(pid) != start) { m_procStatus->setText("Already gone"); return; }
        if (::kill(pid, SIGTERM) != 0) { m_procStatus->setText("Could not kill: " + qt_error_string()); return; }
        QTimer::singleShot(1500, this, [this, pid, start] {
            if (SysInfo::startTime(pid) != start) m_procStatus->setText("Process ended");
            else m_procStatus->setText(::kill(pid, SIGKILL) == 0 ? "Killed (SIGKILL)" : "Could not kill: " + qt_error_string());
            refresh();
        });
    }
    void refreshProcesses() {
        const auto procs = m_sampler.processes();
        QList<Row> rows;
        rows.reserve(procs.size());
        for (const auto& p : procs)
            rows.append({QString::number(p.pid) + ':' + p.start,
                         {p.name, QString::number(p.cpu, 'f', 1) + '%', fmtBytes(p.mem)},
                         {qQNaN(), p.cpu, double(p.mem)},
                         p.user + "  PID " + QString::number(p.pid)});
        m_procs->sync(rows);
        m_procCount->setText(QString::number(procs.size()) + " processes");
        const auto t = m_sampler.totals();
        m_cpu->setText(QString::number(qRound(t.cpu)) + '%');
        m_mem->setText(QString::number(t.memTotal ? qRound(100.0 * t.memUsed / t.memTotal) : 0) + '%');
        m_gb->setText(fmtBytes(t.memUsed) + " / " + fmtBytes(t.memTotal));
    }

    // ── Network ──
    void buildNetwork() {
        auto* v = page("Network", &m_netTotal);
        m_ifaces = new QLabel;
        m_ifaces->setTextFormat(Qt::PlainText);
        m_ifaces->setWordWrap(true);
        m_ifaces->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        v->addWidget(m_ifaces);
        m_conns = table("net-table", {"Remote IP", "Port", "App", "↓", "↑"}, {125, 45, 75, 75}, 3, Qt::DescendingOrder);
        v->addWidget(m_conns, 1);
    }
    void refreshNetwork() {
        QStringList lines;
        double down = 0, up = 0;
        for (const auto& i : m_sampler.network()) {
            down += i.down;
            up += i.up;
            if (!i.addresses.isEmpty())
                lines << QString("%1  %2\n    ↓ %3   ↑ %4").arg(i.name, i.addresses.first(), fmtRate(i.down), fmtRate(i.up));
        }
        m_ifaces->setText(lines.join('\n'));
        m_netTotal->setText("↓ " + fmtRate(down) + "  ↑ " + fmtRate(up));
        if (m_ssBusy) return;
        m_ssBusy = true;
        run(this, "ss", {"-H", "-t", "-i", "-n", "-p", "state", "established"}, [this](int code, const QString& out, const QString&) {
            m_ssBusy = false;
            if (!isVisible()) return;
            if (code == 127) { m_netTotal->setText("Needs the \"ss\" tool (iproute2)"); return; }
            QList<Row> rows;
            for (const auto& c : m_sampler.connections(out))
                rows.append({c.key, {c.ip, QString::number(c.port), c.proc, fmtRate(c.rxRate), fmtRate(c.txRate)},
                             {qQNaN(), double(c.port), qQNaN(), c.rxRate, c.txRate},
                             QString("%1 → %2:%3   total ↓ %4 ↑ %5").arg(c.local, c.ip).arg(c.port).arg(fmtBytes(c.rx), fmtBytes(c.tx))});
            m_conns->sync(rows);
        });
    }

    // ── Services ──
    void buildServices() {
        auto* v = page("Services");
        auto* top = new QHBoxLayout;
        m_system = new QPushButton("System");
        auto* user = new QPushButton("User");
        for (QPushButton* b : {m_system, user}) { b->setCheckable(true); b->setAutoExclusive(true); top->addWidget(b); }
        m_system->setChecked(true);
        m_filter = new QLineEdit;
        m_filter->setPlaceholderText("Filter services…");
        m_filter->setClearButtonEnabled(true);
        top->addWidget(m_filter, 1);
        v->addLayout(top);
        m_services = table("svc-table", {"Name", "Status", ""}, {205, 95, 70});
        v->addWidget(m_services, 1);
        m_svcStatus = new QLabel;
        m_svcStatus->setWordWrap(true);
        m_svcStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        v->addWidget(m_svcStatus);
        connect(m_system, &QPushButton::toggled, this, [this] { m_services->sync({}); refreshServices(); });
        connect(m_filter, &QLineEdit::textChanged, this, [this] { filterServices(); });
        connect(m_services, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
            const QString name = Table::key(m_services->itemAt(at));
            if (name.isEmpty()) return;
            const bool on = m_enabled.value(name).startsWith("enabled");
            menu(m_services, at, on ? "Disable " + name : "Enable " + name, [this, name, on] { serviceAction(name, !on); });
        });
    }
    void filterServices() {
        const QString q = m_filter->text().trimmed();
        for (int i = 0; i < m_services->topLevelItemCount(); ++i) {
            auto* it = m_services->topLevelItem(i);
            it->setHidden(!q.isEmpty() && !it->text(0).contains(q, Qt::CaseInsensitive) && !it->toolTip(0).contains(q, Qt::CaseInsensitive));
        }
    }
    void refreshServices() {
        const bool system = m_system->isChecked();
        const QStringList base = system ? QStringList() : QStringList{"--user"};
        const QStringList tail{"--type=service", "--no-legend", "--no-pager", "--plain"};
        m_svcStatus->setText("Loading…");
        run(this, "systemctl", base + QStringList{"list-unit-files"} + tail,
            [this, base, tail, system](int code, const QString& files, const QString& err) {
            if (code != 0 && files.isEmpty()) { m_svcStatus->setText(err.isEmpty() ? "systemctl failed" : err); return; }
            run(this, "systemctl", base + QStringList{"list-units", "--all"} + tail,
                [this, files, system](int, const QString& units, const QString&) {
                if (system != m_system->isChecked()) return;
                QHash<QString, QStringList> active;            // name -> {active, sub, description}
                for (const QString& line : units.split('\n', Qt::SkipEmptyParts)) {
                    const QString l = line.simplified();
                    active.insert(l.section(' ', 0, 0), {l.section(' ', 2, 2), l.section(' ', 3, 3), l.section(' ', 4)});
                }
                QList<Row> rows;
                m_enabled.clear();
                for (const QString& line : files.split('\n', Qt::SkipEmptyParts)) {
                    const QString name = line.simplified().section(' ', 0, 0), state = line.simplified().section(' ', 1, 1);
                    if (!name.endsWith(".service") || name.contains("@.")) continue;      // templates
                    const QStringList a = active.value(name);
                    const bool running = a.value(0) == "active";
                    const bool on = state.startsWith("enabled");
                    m_enabled.insert(name, state);
                    // Sorting by status: running first, then enabled.
                    rows.append({name, {name, (running ? "● " : "") + state, ""},
                                 {qQNaN(), double((running ? 0 : 2) + (on ? 0 : 1))},
                                 a.value(2) + "\n" + (a.isEmpty() ? "inactive/dead" : a.value(0) + "/" + a.value(1))});
                }
                m_services->sync(rows);
                for (const Row& r : std::as_const(rows)) {
                    const QString name = r.key, state = m_enabled.value(name);
                    const bool on = state.startsWith("enabled");
                    auto* b = new QPushButton(on ? "Disable" : "Enable");
                    b->setStyleSheet("padding: 1px 6px;");
                    b->setEnabled(state == "enabled" || state == "disabled" || state == "enabled-runtime");
                    connect(b, &QPushButton::clicked, this, [this, name, on] { serviceAction(name, !on); });
                    m_services->setItemWidget(m_services->item(name), 2, b);
                }
                filterServices();
                m_svcStatus->setText(m_svcMessage.isEmpty() ? QString::number(rows.size()) + " services" : m_svcMessage);
                m_svcMessage.clear();
            });
        });
    }
    void serviceAction(const QString& name, bool enable) {
        const QStringList args{enable ? "enable" : "disable", "--now", name};
        m_svcStatus->setText((enable ? "Enabling " : "Disabling ") + name + "…");
        auto done = [this, name, enable](int code, const QString&, const QString& err) {
            m_svcMessage = code == 0 ? (enable ? "Enabled " : "Disabled ") + name : "Failed: " + err;
            refreshServices();
        };
        // System services are authorised through polkit.
        if (m_system->isChecked()) run(this, "pkexec", QStringList{"systemctl"} + args, done);
        else run(this, "systemctl", QStringList{"--user"} + args, done);
    }

    // ── Logged in users ──
    void buildUsers() {
        auto* v = page("Logged in users", &m_userCount);
        m_users = table("usr-table", {"User", "TTY", "From", "Login", "Idle", "What"}, {75, 60, 80, 65, 55});
        v->addWidget(m_users, 1);
        connect(m_users, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
            auto* it = m_users->itemAt(at);
            if (!it) return;
            const QString tty = it->text(1);
            static const QRegularExpression valid("^(pts/\\d+|tty\\d+)$");
            if (!valid.match(tty).hasMatch()) return;
            menu(m_users, at, "Kill session (" + tty + ")", [this, tty] {
                m_userCount->setText("Killing " + tty + "…");
                run(this, "pkexec", {"pkill", "-HUP", "-t", tty}, [this](int code, const QString&, const QString& err) {
                    if (code > 1) m_userCount->setText("Kill failed: " + err);       // 1 = nothing left to kill
                    else QTimer::singleShot(600, this, [this] { refreshUsers(); });
                });
            });
        });
    }
    void refreshUsers() {
        if (!isVisible()) return;
        run(this, "w", {"-h"}, [this](int code, const QString& out, const QString& err) {
            QList<Row> rows;
            for (const QString& line : out.split('\n', Qt::SkipEmptyParts)) {
                const QStringList f = line.simplified().split(' ');
                if (f.size() < 7) continue;                       // USER TTY FROM LOGIN@ IDLE JCPU PCPU WHAT
                const QString what = f.mid(7).join(' ');
                rows.append({f[0] + ' ' + f[1], {f[0], f[1], f[2] == "-" ? "local" : f[2], f[3], f[4], what}, {}, what});
            }
            m_users->sync(rows);
            m_userCount->setText(code != 0 && rows.isEmpty() ? err : QString::number(rows.size()) + " sessions");
        });
    }

    // ── Startup applications ──
    void buildStartup() {
        auto* v = page("Startup applications");
        m_startup = table("start-table", {"Name", "Command"}, {200});
        v->addWidget(m_startup, 1);
        m_startStatus = new QLabel("Untick to disable, right-click to remove");
        m_startStatus->setWordWrap(true);
        m_startStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        v->addWidget(m_startStatus);
        connect(m_startup, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* it, int column) {
            if (m_filling || column != 0) return;
            const auto e = m_entries.value(Table::key(it));
            const bool on = it->checkState(0) == Qt::Checked;
            if (e.file.isEmpty() || e.enabled == on) return;
            const QString error = SysInfo::setAutostart(e, on);
            m_startStatus->setText(error.isEmpty() ? e.name + (on ? " enabled" : " disabled") : "Failed: " + error);
            QTimer::singleShot(0, this, [this] { refreshStartup(); });
        });
        connect(m_startup, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
            const auto e = m_entries.value(Table::key(m_startup->itemAt(at)));
            if (e.file.isEmpty()) return;
            const bool system = !(e.isUser && !e.isOverride);
            menu(m_startup, at, system ? "Remove (system entry, asks for password)" : "Remove", [this, e] { removeStartup(e); });
        });
    }
    void refreshStartup() {
        m_filling = true;
        const auto entries = SysInfo::autostart();
        QList<Row> rows;
        m_entries.clear();
        for (const auto& e : entries) {
            m_entries.insert(e.file, e);
            rows.append({e.file, {e.name, e.exec.isEmpty() ? e.file : e.exec}, {}, e.exec});
        }
        m_startup->sync(rows);
        for (const auto& e : entries) m_startup->item(e.file)->setCheckState(0, e.enabled ? Qt::Checked : Qt::Unchecked);
        m_filling = false;
    }
    // Own entries are deleted; system ones are deleted with pkexec after dropping any user override.
    void removeStartup(const SysInfo::Autostart& e) {
        const QString own = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart/" + e.file;
        const bool system = !(e.isUser && !e.isOverride);
        if (QFile::exists(own) && !QFile::remove(own)) { m_startStatus->setText("Failed: could not remove " + own); return; }
        if (!system || e.isUser) {                  // an override hides the system file; drop only the override
            m_startStatus->setText("Removed " + e.name);
            refreshStartup();
            return;
        }
        run(this, "pkexec", {"rm", "-f", "--", e.dir + '/' + e.file}, [this, e](int code, const QString&, const QString& err) {
            m_startStatus->setText(code == 0 ? "Removed " + e.name : "Failed: " + err);
            refreshStartup();
        });
    }

    // ── Settings ──
    void buildSettings() {
        auto* v = page("Edgy settings");
        v->addSpacing(8);
        v->addWidget(new QLabel("Edge hover bar colour"));
        auto* swatches = new QHBoxLayout;
        auto* hex = new QLineEdit(m_cfg->value("hoverColor").toString("#9696a0"));
        auto apply = [this, hex](const QString& colour) {
            static const QRegularExpression valid("^#[0-9a-fA-F]{6}$");
            if (!valid.match(colour).hasMatch()) return;
            (*m_cfg)["hoverColor"] = colour;
            if (hex->text() != colour) hex->setText(colour);
            m_hoverChanged();
            save();
        };
        for (const char* c : {"#9696a0", "#e53935", "#fb8c00", "#43a047", "#1e88e5", "#8e24aa", "#ffffff"}) {
            auto* b = new QPushButton;
            b->setFixedSize(26, 26);
            b->setStyleSheet(QString("background: %1; border-radius: 13px;").arg(c));
            connect(b, &QPushButton::clicked, this, [apply, c] { apply(c); });
            swatches->addWidget(b);
        }
        hex->setFixedWidth(90);
        connect(hex, &QLineEdit::textEdited, this, apply);
        swatches->addWidget(hex);
        swatches->addStretch();
        v->addLayout(swatches);
        v->addSpacing(12);
        auto* hint = new QLabel("Colour and transparency follow the taskbar settings.");
        hint->setWordWrap(true);
        v->addWidget(hint);
        v->addStretch();
    }

    QJsonObject* m_cfg;
    std::function<void()> m_hoverChanged;
    SysInfo::Sampler m_sampler;
    QTimer* m_refresh;
    QTimer m_leave;
    QStackedWidget* m_stack;
    QList<QToolButton*> m_tabs;
    QToolButton* m_pin;
    int m_current = Processes;
    bool m_pinned = false, m_ssBusy = false, m_filling = false, m_savePending = false;
    double m_grab = -1;
    Table *m_procs, *m_conns, *m_services, *m_users, *m_startup;
    QLabel *m_procCount, *m_cpu = nullptr, *m_mem = nullptr, *m_gb = nullptr, *m_procStatus, *m_netTotal, *m_ifaces, *m_svcStatus, *m_userCount, *m_startStatus;
    QPushButton *m_kill, *m_system;
    QLineEdit* m_filter;
    QHash<QString, QString> m_enabled;
    QString m_svcMessage;
    QHash<QString, SysInfo::Autostart> m_entries;
};

// ── The thin strip on the right screen edge ──
class HoverStrip : public QWidget {
public:
    std::function<void()> activated;
    QColor color{"#9696a0"};
    HoverStrip() {
        setWindowTitle("elve-edgy-hover");
        setToolTip("Edgy");
        m_dwell.setSingleShot(true);
        m_dwell.setInterval(90);
        connect(&m_dwell, &QTimer::timeout, this, [this] { activated(); });
    }
protected:
    void enterEvent(QEnterEvent*) override { m_dwell.start(); update(); }
    void leaveEvent(QEvent*) override { m_dwell.stop(); update(); }
    void mousePressEvent(QMouseEvent*) override { activated(); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor c = color;
        c.setAlpha(underMouse() ? 190 : 70);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(QRectF(0, 0, width() + 8, height()), 8, 8);     // square on the screen edge
    }
private:
    QTimer m_dwell;
};

class Edgy : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled)
public:
    explicit Edgy(QObject* parent) : QObject(parent), m_cfg(Config::readObject("edgy.json")) {
        connect(&Shell::instance(), &Shell::shortcut, this, [this](const QString& id) {
            if (id != "edgy" && !id.startsWith("edgy:")) return;
            if (!enabled()) return;
            sidebar();
            const int tab = QStringList{"proc", "net", "svc", "usr", "start", "set"}.indexOf(id.section(':', 1));
            m_sidebar->open(false);
            if (tab >= 0) m_sidebar->select(tab);
        });
        connect(qApp, &QApplication::aboutToQuit, this, [this] { delete m_sidebar; delete m_strip; m_sidebar = nullptr; m_strip = nullptr; });
        if (enabled()) showStrip();
    }
    bool enabled() const { return m_cfg.value("enabled").toBool(true); }

    Q_INVOKABLE void toggleEnabled() {
        m_cfg["enabled"] = !enabled();
        Config::write("edgy.json", m_cfg);
        if (enabled()) showStrip();
        else {
            delete m_sidebar;
            delete m_strip;
            m_sidebar = nullptr;
            m_strip = nullptr;
        }
    }

private:
    void showStrip() {
        m_strip = new HoverStrip;
        m_strip->color = QColor(m_cfg.value("hoverColor").toString("#9696a0"));
        m_strip->activated = [this] { sidebar(); m_sidebar->open(true); };
        Surface::Spec s;
        s.anchors = Qt::RightEdge | Qt::BottomEdge;
        s.size = {16, 70};
        s.margins = QMargins(0, 0, 0, QGuiApplication::primaryScreen()->geometry().height() / 5);
        s.scope = "elve-edgy-hover";
        Surface::configure(m_strip, s);
        m_strip->show();
    }
    void sidebar() {                      // built on first use
        if (m_sidebar) return;
        m_sidebar = new Sidebar(&m_cfg, [this] { Config::write("edgy.json", m_cfg); }, [this] {
            m_strip->color = QColor(m_cfg.value("hoverColor").toString());
            m_strip->update();
        });
        Surface::configure(m_sidebar, m_sidebar->spec());
        Blur::attach(m_sidebar, [w = m_sidebar] { return QRegion(w->rect()); });
    }

    QJsonObject m_cfg;
    Sidebar* m_sidebar = nullptr;
    HoverStrip* m_strip = nullptr;
};
}

namespace Modules { QObject* createEdgy(QObject* parent) { return new Edgy(parent); } }
#include "Edgy.moc"
