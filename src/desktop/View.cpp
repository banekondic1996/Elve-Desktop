#include "Dialogs.h"
#include "FileOps.h"
#include "Modules.h"
#include "Store.h"
#include "Widgets.h"
#include "core/Apps.h"
#include "core/Run.h"
#include "core/Shell.h"
#include "core/Surface.h"
#include "core/Theme.h"
#include <QApplication>
#include <QClipboard>
#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonArray>
#include <QLineEdit>
#include <QFocusEvent>
#include <QToolButton>
#include <QGraphicsOpacityEffect>
#include <QMenu>
#include <QPropertyAnimation>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QHBoxLayout>
#include <QSlider>
#include <QStandardPaths>
#include <QTextLayout>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <QWidgetAction>

namespace {

constexpr int kPages = 2;
constexpr int kPad = 8;

struct Cell {
    int col = 0, row = 0, page = 0;
    bool operator==(const Cell&) const = default;
};
struct Item {
    QString path, name, label;
    bool isDir = false, isTrash = false, isLink = false;
    qint64 size = 0;
    QDateTime modified;
    QIcon icon;
    Cell cell;
};

QString trashDir() { return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/Trash"; }
int trashCount() { return QDir(trashDir() + "/files").entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot).size(); }

// The wallpaper, dimmed and blurred as configured, scaled to cover `size`.
QPixmap renderWallpaper(const Store& store, const QSize& size) {
    QString path = store.data["wallpaper"].toString();
    if (path.startsWith("file://")) path = QUrl(path).toLocalFile();
    QImageReader reader(path);
    if (path.isEmpty() || !reader.canRead()) reader.setFileName(":/assets/default-wallpaper.jpg");
    reader.setAutoTransform(true);
    if (reader.size().isValid()) reader.setScaledSize(reader.size().scaled(size, Qt::KeepAspectRatioByExpanding));
    QImage img = reader.read();
    if (img.isNull()) return {};
    img = img.copy((img.width() - size.width()) / 2, (img.height() - size.height()) / 2, size.width(), size.height());
    const int blur = qBound(0, store.data["wallpaperBlur"].toInt(), 24);
    if (blur > 0) {
        const QSize small = size / (1 + blur / 2.0);
        img = img.scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    QPainter p(&img);
    p.fillRect(img.rect(), QColor(0, 0, 0, qBound(0, store.data["wallpaperDim"].toInt(), 90) * 255 / 100));
    p.end();
    return QPixmap::fromImage(img);
}

// Secondary screens only show the wallpaper.
class Backdrop : public QWidget {
public:
    Backdrop(const Store* store) : m_store(store) {}
    void refresh() { m_cache = {}; update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        if (m_cache.size() != size()) m_cache = renderWallpaper(*m_store, size());
        QPainter(this).drawPixmap(0, 0, m_cache);
    }
private:
    const Store* m_store;
    QPixmap m_cache;
};

class DesktopView : public QWidget {
public:
    DesktopView() {
        m_store.load();
        setWindowTitle("elve-desktop");
        setFocusPolicy(Qt::StrongFocus);
        setAcceptDrops(true);
        setMouseTracking(true);
        m_dir = DesktopUtil::desktopDir();

        m_reload.setSingleShot(true);
        m_reload.setInterval(200);
        connect(&m_reload, &QTimer::timeout, this, [this] { reload(); });
        QDir().mkpath(trashDir() + "/files");
        m_watcher.addPaths({m_dir, trashDir() + "/files"});
        connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_reload.start(); });
        connect(&Shell::instance(), &Shell::barGeometryChanged, this, [this] { reload(); });
        connect(&Theme::instance(), &Theme::changed, this, [this] { update(); });
        m_slide.setDuration(350);
        m_slide.setEasingCurve(QEasingCurve::OutCubic);
        connect(&m_slide, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { m_offset = v.toDouble(); update(); });
        m_typeReset.setSingleShot(true);
        m_typeReset.setInterval(1000);
        connect(&m_typeReset, &QTimer::timeout, this, [this] { m_typed.clear(); update(); });

        Surface::Spec s;
        s.layer = Surface::Layer::Background;
        s.anchors = Qt::LeftEdge | Qt::RightEdge | Qt::TopEdge | Qt::BottomEdge;
        s.exclusiveZone = -1;
        s.keyboard = Surface::Keyboard::OnDemand;
        s.scope = "elve-desktop";
        Surface::configure(this, s);

        const auto screens = QGuiApplication::screens();
        for (QScreen* screen : screens) {
            if (screen == QGuiApplication::primaryScreen()) continue;
            auto* b = new Backdrop(&m_store);
            Surface::Spec other = s;
            other.screen = screen;
            other.keyboard = Surface::Keyboard::None;
            Surface::configure(b, other);
            b->show();
            m_backdrops << b;
        }
    }
    ~DesktopView() override { qDeleteAll(m_backdrops); }

protected:
    void resizeEvent(QResizeEvent*) override { m_wall = {}; reload(); }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        if (m_wall.size() != size()) m_wall = renderWallpaper(m_store, size());
        p.drawPixmap(0, 0, m_wall);
        if (!m_store.flag("showIcons", true)) return;
        if (m_ghost.col >= 0) {
            p.setPen(QPen(Theme::instance().accent(), 1, Qt::SolidLine));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(cellRect(m_ghost), 8, 8);
        }
        for (const Item& it : std::as_const(m_items)) {
            p.setOpacity(matchesSearch(it) ? 1.0 : 0.3);
            paintItem(p, it);
        }
        p.setOpacity(1.0);
        if (!m_band.isNull()) {
            QColor c = Theme::instance().accent();
            p.setPen(c);
            c.setAlpha(50);
            p.setBrush(c);
            p.drawRect(m_band);
        }
        for (int i = 0; i < kPages; ++i) {          // page dots
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, i == m_page ? 220 : 80));
            p.drawEllipse(QPointF(width() - 8, height() / 2.0 + (i - 0.5) * 14), 3, 3);
        }
        if (!m_typed.isEmpty()) {
            const QRect box(width() / 2 - 120, height() - 160, 240, 34);
            p.setBrush(Theme::instance().solidColor());
            p.drawRoundedRect(box, 10, 10);
            p.setPen(Theme::instance().textColor());
            p.drawText(box, Qt::AlignCenter, m_typed);
        }
    }

    // ── Mouse ──
    void mousePressEvent(QMouseEvent* e) override {
        setFocus();
        finishRename(true);
        for (int n = 0; n < kPages; ++n)
            if (e->button() == Qt::LeftButton
                && QRectF(width() - 16, height() / 2.0 + (n - 0.5) * 14 - 7, 16, 14).contains(e->position())) {
                goToPage(n);
                return;
            }
        const int i = itemAt(e->position().toPoint());
        const bool ctrl = e->modifiers() & Qt::ControlModifier;
        if (e->button() == Qt::RightButton) {
            if (i >= 0 && !m_selected.contains(m_items[i].path)) m_selected = {m_items[i].path};
            if (i < 0) m_selected.clear();
            update();
            showMenu(i, e->position().toPoint());
            return;
        }
        if (e->button() != Qt::LeftButton) return;
        m_press = e->position().toPoint();
        m_pressed = i >= 0 ? m_items[i].path : QString();
        if (i >= 0) {
            if (ctrl) { if (!m_selected.remove(m_pressed)) m_selected.insert(m_pressed); }
            else if (!m_selected.contains(m_pressed)) m_selected = {m_pressed};
            m_current = m_pressed;
        } else if (!ctrl) {
            m_selected.clear();
        }
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const QPoint pos = e->position().toPoint();
        if (!(e->buttons() & Qt::LeftButton)) {
            const int i = itemAt(pos);
            const QString hover = i >= 0 ? m_items[i].path : QString();
            if (hover != m_hover) { m_hover = hover; update(); }
            return;
        }
        if (m_pressed.isEmpty()) {
            m_band = QRect(m_press, pos).normalized();
            m_selected.clear();
            for (const Item& it : std::as_const(m_items))
                if (cellRect(it.cell).intersects(m_band)) m_selected.insert(it.path);
            update();
        } else if ((pos - m_press).manhattanLength() >= QApplication::startDragDistance()) {
            startDrag();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int i = itemAt(e->position().toPoint());
        if (e->button() == Qt::LeftButton && i >= 0 && m_items[i].path == m_pressed && !(e->modifiers() & Qt::ControlModifier))
            m_selected = {m_pressed};
        m_band = {};
        m_pressed.clear();
        update();
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override {
        const int i = itemAt(e->position().toPoint());
        if (i >= 0 && e->button() == Qt::LeftButton) openItem(m_items[i]);
    }
    void leaveEvent(QEvent*) override { m_hover.clear(); update(); }
    void wheelEvent(QWheelEvent* e) override {
        m_wheel += e->angleDelta().y() ? e->angleDelta().y() : e->pixelDelta().y() * 4;
        if (qAbs(m_wheel) < 100) return;
        const int step = m_wheel < 0 ? 1 : -1;
        m_wheel = 0;
        goToPage(m_page + step);
    }

    // ── Drag and drop ──
    void startDrag() {
        QList<QUrl> urls;
        for (const Item& it : std::as_const(m_items))
            if (m_selected.contains(it.path) && !it.isTrash) urls << QUrl::fromLocalFile(it.path);
        m_dragLeader = m_pressed;
        m_pressed.clear();
        const Item* leader = find(m_dragLeader);
        if (!leader) return;
        auto* mime = new QMimeData;
        mime->setUrls(urls);
        mime->setData("application/x-elve-desktop", "1");
        auto* drag = new QDrag(this);
        drag->setMimeData(mime);
        const int side = m_store.cellSize() / 2;
        drag->setPixmap(leader->icon.pixmap(side, side));
        drag->setHotSpot({side / 2, side / 2});
        drag->exec(Qt::CopyAction | Qt::MoveAction | Qt::LinkAction, Qt::MoveAction);
        m_ghost.col = -1;
        update();
    }
    void dragEnterEvent(QDragEnterEvent* e) override {
        if (e->mimeData()->hasUrls() || e->source() == this) e->acceptProposedAction();
    }
    void dragMoveEvent(QDragMoveEvent* e) override {
        const QPoint pos = e->position().toPoint();
        const int i = itemAt(pos);
        const bool onto = i >= 0 && (m_items[i].isDir || m_items[i].isTrash) && !m_selected.contains(m_items[i].path);
        m_dropTarget = onto ? m_items[i].path : QString();
        m_ghost = onto ? Cell{-1, 0, 0} : cellAt(pos);
        e->acceptProposedAction();
        update();
    }
    void dragLeaveEvent(QDragLeaveEvent*) override { m_ghost.col = -1; m_dropTarget.clear(); update(); }
    void dropEvent(QDropEvent* e) override {
        const QPoint pos = e->position().toPoint();
        const bool own = e->source() == this;
        const QString targetPath = m_dropTarget;
        const Item* target = find(targetPath);
        m_ghost.col = -1;
        m_dropTarget.clear();
        QStringList paths;
        for (const QUrl& u : e->mimeData()->urls())
            if (u.isLocalFile()) paths << u.toLocalFile();
        // We perform the operation ourselves: never tell the source to delete anything.
        e->setDropAction(Qt::CopyAction);
        e->accept();

        const Qt::KeyboardModifiers mods = e->modifiers();
        FileOps::Mode mode = (mods & Qt::ShiftModifier) ? FileOps::Mode::Link
                             : (mods & Qt::ControlModifier) || !(e->possibleActions() & Qt::MoveAction) ? FileOps::Mode::Copy
                                                                                                        : FileOps::Mode::Move;
        if (target && target->isTrash) {
            QTimer::singleShot(0, this, [this, paths] { trash(paths, true); });
            return;
        }
        const QString dest = target ? target->path : m_dir;
        if (own && !target && mode == FileOps::Mode::Move) {        // only rearranging
            rearrange(cellAt(pos));
            return;
        }
        if (paths.isEmpty()) return;
        const Cell drop = cellAt(pos);
        QTimer::singleShot(0, this, [this, paths, dest, mode, drop] { transfer(paths, dest, mode, drop); });
    }

    // ── Keyboard ──
    // Ctrl+F: icons that do not match fade back until the box is closed or anything else is clicked.
    void openSearch() {
        if (!m_searchBox) {
            m_searchBox = new QWidget(this);
            m_searchBox->setObjectName("desktopSearch");
            m_searchBox->setAttribute(Qt::WA_StyledBackground);
            m_searchBox->setStyleSheet("#desktopSearch { background: rgba(30,30,36,235); border-radius: 12px; }");
            auto* row = new QHBoxLayout(m_searchBox);
            row->setContentsMargins(8, 8, 8, 8);
            m_query = new QLineEdit;
            m_query->setPlaceholderText("Search desktop…");
            auto* close = new QToolButton;
            close->setText("✕");
            close->setStyleSheet("QToolButton { border: none; padding: 4px 6px; background: transparent; }");
            row->addWidget(m_query);
            row->addWidget(close);
            connect(close, &QToolButton::clicked, this, [this] { closeSearch(); });
            connect(m_query, &QLineEdit::textChanged, this, qOverload<>(&QWidget::update));
            m_query->installEventFilter(this);
        }
        m_query->clear();
        m_searchBox->setGeometry((width() - 340) / 2, 24, 340, 50);
        m_searchBox->show();
        m_searchBox->raise();
        m_query->setFocus();
        qApp->installEventFilter(this);
    }
    void closeSearch() {
        if (!m_searchBox || m_searchBox->isHidden()) return;
        qApp->removeEventFilter(this);
        m_searchBox->hide();
        setFocus();
        update();
    }
    bool matchesSearch(const Item& it) const {
        if (!m_searchBox || m_searchBox->isHidden()) return true;
        return it.label.contains(m_query->text().trimmed(), Qt::CaseInsensitive);
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (m_searchBox && !m_searchBox->isHidden()) {
            if (e->type() == QEvent::MouseButtonPress) {
                auto* w = qobject_cast<QWidget*>(o);
                if (w && w != m_searchBox && !m_searchBox->isAncestorOf(w)) closeSearch();
            } else if (o == m_query && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
                closeSearch();
                return true;
            } else if (o == m_query && e->type() == QEvent::FocusOut
                       && static_cast<QFocusEvent*>(e)->reason() != Qt::PopupFocusReason) {
                closeSearch();                           // another window was clicked
            }
        }
        if (m_editor && o == m_editor && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
            finishRename(false);
            setFocus();
            return true;
        }
        return QWidget::eventFilter(o, e);
    }

    void keyPressEvent(QKeyEvent* e) override {
        const bool ctrl = e->modifiers() & Qt::ControlModifier, shift = e->modifiers() & Qt::ShiftModifier;
        if (ctrl && e->key() == Qt::Key_F) openSearch();
        else if (e->matches(QKeySequence::Copy)) copy(false);
        else if (e->matches(QKeySequence::Cut)) copy(true);
        else if (e->matches(QKeySequence::Paste)) paste();
        else if (e->matches(QKeySequence::SelectAll)) {
            for (const Item& it : std::as_const(m_items))
                if (it.cell.page == m_page) m_selected.insert(it.path);
        } else if (e->key() == Qt::Key_Delete) {
            if (shift) deletePermanently(selectedPaths()); else trash(selectedPaths(), true);
        } else if (e->key() == Qt::Key_F2) startRename(m_current);
        else if (e->key() == Qt::Key_F5) reload();
        else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
            for (const Item& it : std::as_const(m_items))
                if (m_selected.contains(it.path)) openItem(it);
        } else if (e->key() == Qt::Key_Escape) { m_selected.clear(); m_typed.clear(); }
        else if (e->key() == Qt::Key_Left) arrow(-1, 0);
        else if (e->key() == Qt::Key_Right) arrow(1, 0);
        else if (e->key() == Qt::Key_Up) arrow(0, -1);
        else if (e->key() == Qt::Key_Down) arrow(0, 1);
        else if (e->key() == Qt::Key_PageDown) goToPage(m_page + 1);
        else if (e->key() == Qt::Key_PageUp) goToPage(m_page - 1);
        else if (e->key() == Qt::Key_Backspace && !m_typed.isEmpty()) { m_typed.chop(1); typeSelect(); }
        else if (!ctrl && !e->text().isEmpty() && e->text()[0].isPrint()) { m_typed += e->text(); typeSelect(); }
        update();
    }

private:
    // ── Grid ──
    QRect area() const {
        const BarGeometry bar = Shell::instance().barGeometry();
        const QJsonObject off = m_store.data["offsets"].toObject();
        QMargins m(kPad + off["left"].toInt(), kPad + off["top"].toInt(), kPad + off["right"].toInt(), kPad + off["bottom"].toInt());
        if (Shell::instance().windows) {                  // keep icons clear of the taskbar
            const int t = bar.thickness + 4;
            if (bar.position == "left") m.setLeft(m.left() + t);
            else if (bar.position == "right") m.setRight(m.right() + t);
            else if (bar.position == "top") m.setTop(m.top() + t);
            else m.setBottom(m.bottom() + t);
        }
        return rect().marginsRemoved(m);
    }
    void layoutGrid() {
        const QRect a = area();
        const int cell = m_store.cellSize(), gap = qMax(10, cell * 15 / 100);
        m_cols = qMax(1, (a.width() + gap) / (cell + gap));
        m_rows = qMax(1, (a.height() + gap) / (cell + gap));
        m_stepX = cell + (m_cols > 1 ? qMin((a.width() - m_cols * cell) / double(m_cols - 1), cell * 0.5) : 0);
        m_stepY = cell + (m_rows > 1 ? qMin((a.height() - m_rows * cell) / double(m_rows - 1), cell * 0.5) : 0);
    }
    QRect cellRect(const Cell& c) const {
        const QRect a = area();
        const int s = m_store.cellSize();
        return QRect(a.x() + qRound(c.col * m_stepX), a.y() + qRound(c.row * m_stepY + c.page * height() + m_offset), s, s);
    }
    Cell cellAt(const QPoint& p) const {
        const QRect a = area();
        return {qBound(0, int((p.x() - a.x()) / m_stepX), m_cols - 1), qBound(0, int((p.y() - a.y()) / m_stepY), m_rows - 1), m_page};
    }
    int itemAt(const QPoint& p) const {
        if (!m_store.flag("showIcons", true)) return -1;
        for (int i = m_items.size() - 1; i >= 0; --i)
            if (cellRect(m_items[i].cell).contains(p)) return i;
        return -1;
    }
    const Item* find(const QString& path) const {
        for (const Item& it : m_items)
            if (it.path == path) return &it;
        return nullptr;
    }
    static QString key(const Cell& c) { return QString("%1:%2,%3").arg(c.page).arg(c.col).arg(c.row); }
    Cell freeCell(const QSet<QString>& used, const Cell& want) const {
        if (want.col < m_cols && want.row < m_rows && !used.contains(key(want))) return want;
        for (int n = 0; n < kPages; ++n) {
            const int page = (want.page + n) % kPages;
            for (int c = 0; c < m_cols; ++c)
                for (int r = 0; r < m_rows; ++r)
                    if (!used.contains(key({c, r, page}))) return {c, r, page};
        }
        return {0, 0, want.page};
    }

    void goToPage(int page) {
        page = qBound(0, page, kPages - 1);
        if (page == m_page) return;
        finishRename(true);
        m_page = page;
        m_slide.stop();
        m_slide.setStartValue(m_offset);
        m_slide.setEndValue(double(-page * height()));
        m_slide.start();
        placeWidgets();
        for (DeskWidget* w : std::as_const(m_widgets))
            if (!w->isHidden()) w->appear();
    }

    // ── Contents ──
    void reload() {
        if (width() < 100) return;
        finishRename(false);
        layoutGrid();
        QSet<QString> grouped;
        const QJsonObject widgets = m_store.data["widgets"].toObject();
        if (m_store.flag("showWidgets", true))
            for (const auto& w : widgets)
                for (const auto& p : w.toObject()["data"].toObject()["paths"].toArray()) grouped.insert(p.toString());

        QHash<QString, Cell> saved;
        for (const auto& v : m_store.data["icons"].toArray()) {
            const QJsonObject o = v.toObject();
            saved.insert(o["path"].toString(), {o["col"].toInt(), o["row"].toInt(), qBound(0, o["page"].toInt(), kPages - 1)});
        }
        QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System;
        if (m_store.flag("showHidden", false)) filters |= QDir::Hidden;
        QFileInfoList entries = QDir(m_dir).entryInfoList(filters, QDir::Name);
        const QString sort = m_store.data["sort"].toString("none");
        const bool foldersFirst = m_store.flag("foldersFirst", false);
        QCollator names;
        names.setCaseSensitivity(Qt::CaseInsensitive);
        names.setNumericMode(true);
        std::stable_sort(entries.begin(), entries.end(), [&](const QFileInfo& a, const QFileInfo& b) {
            if (foldersFirst && a.isDir() != b.isDir()) return a.isDir();
            if (sort == "size") return a.size() < b.size();
            if (sort == "date") return a.lastModified() > b.lastModified();
            return sort == "name" && names.compare(a.fileName(), b.fileName()) < 0;
        });

        const QJsonObject overrides = m_store.data["iconOverrides"].toObject();
        QList<Item> items;
        for (const QFileInfo& f : std::as_const(entries)) {
            if (grouped.contains(f.absoluteFilePath())) continue;
            Item it;
            it.path = f.absoluteFilePath();
            it.name = f.fileName();
            it.label = it.name;
            if (it.name.endsWith(".desktop")) {
                const AppEntry app = AppDb::parseFile(it.path);
                if (app.valid() && !app.name.isEmpty()) it.label = app.name;
            }
            it.isDir = f.isDir();
            it.isLink = f.isSymLink() || it.name.endsWith(".desktop");
            it.size = f.size();
            it.modified = f.lastModified();
            it.icon = thumbnailOr(it, overrides);
            items << it;
        }
        Item bin;
        const int count = trashCount();
        bin.path = trashDir();
        bin.name = "Trash";
        bin.label = count ? QString("Trash (%1)").arg(count) : "Trash";
        bin.isTrash = true;
        bin.icon = QIcon::fromTheme(count ? "user-trash-full" : "user-trash", QIcon::fromTheme("user-trash"));
        items << bin;

        // A chosen sort order rearranges everything; otherwise saved positions are kept.
        const bool sorted = sort != "none";
        QSet<QString> used;
        for (Item& it : items) {
            if ((sorted && !it.isTrash) || !saved.contains(it.path)) continue;
            it.cell = freeCell(used, saved[it.path]);
            used.insert(key(it.cell));
        }
        for (Item& it : items) {
            if (!(sorted && !it.isTrash) && saved.contains(it.path)) continue;
            Cell want{0, 0, 0};
            if (it.isTrash) want = {m_cols - 1, m_rows - 1, 0};
            else if (m_hint.col >= 0 && !sorted) { want = m_hint; m_hint.col = -1; }
            it.cell = freeCell(used, want);
            used.insert(key(it.cell));
        }
        m_items = items;
        savePositions();
        rebuildWidgets();
        update();
        for (Backdrop* b : std::as_const(m_backdrops)) b->update();
    }
    void savePositions() {
        QJsonArray a;
        for (const Item& it : std::as_const(m_items))
            a.append(QJsonObject{{"path", it.path}, {"col", it.cell.col}, {"row", it.cell.row}, {"page", it.cell.page}});
        if (m_store.data["icons"].toArray() == a) return;
        m_store.data["icons"] = a;
        m_store.save();
    }
    // Image thumbnails are decoded on a worker thread and cached by path and time.
    QIcon thumbnailOr(const Item& it, const QJsonObject& overrides) {
        static const QStringList images{"png", "jpg", "jpeg", "gif", "webp", "bmp", "svg"};
        if (it.isDir || overrides.contains(it.path) || !images.contains(QFileInfo(it.path).suffix().toLower()))
            return DesktopUtil::iconFor(it.path, overrides);
        const QString cacheKey = it.path + QString::number(it.modified.toMSecsSinceEpoch());
        if (m_thumbs.contains(cacheKey)) return m_thumbs[cacheKey];
        m_thumbs.insert(cacheKey, DesktopUtil::iconFor(it.path, overrides));
        QPointer<DesktopView> self(this);
        const QString path = it.path;
        QThreadPool::globalInstance()->start([self, path, cacheKey] {
            QImageReader r(path);
            r.setAutoTransform(true);
            const QSize s = r.size();
            if (s.isValid()) r.setScaledSize(s.scaled(192, 192, Qt::KeepAspectRatio));
            const QImage img = r.read();
            if (img.isNull()) return;
            QMetaObject::invokeMethod(qApp, [self, path, cacheKey, img] {
                if (!self) return;
                self->m_thumbs[cacheKey] = QIcon(QPixmap::fromImage(img));
                for (Item& i : self->m_items)
                    if (i.path == path) i.icon = self->m_thumbs[cacheKey];
                self->update();
            });
        });
        return m_thumbs[cacheKey];
    }
    void paintItem(QPainter& p, const Item& it) {
        const QRect r = cellRect(it.cell);
        if (r.bottom() < 0 || r.top() > height()) return;
        const bool selected = m_selected.contains(it.path), target = it.path == m_dropTarget;
        if (selected || target || it.path == m_hover) {
            QColor fill = selected || target ? Theme::instance().accent() : QColor(Qt::white);
            fill.setAlpha(selected || target ? 80 : 30);
            p.setPen(target ? QPen(Theme::instance().accent(), 2) : QPen(Qt::NoPen));
            p.setBrush(fill);
            p.drawRoundedRect(r, 10, 10);
        }
        const int cell = m_store.cellSize(), side = cell / 2;
        const QRect icon(r.x() + (cell - side) / 2, r.y() + 6, side, side);
        it.icon.paint(&p, icon);
        if (it.isLink) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 170));
            const QRect badge(icon.left() - 4, icon.bottom() - 10, 14, 14);
            p.drawEllipse(badge);
            p.setPen(Qt::white);
            p.drawText(badge, Qt::AlignCenter, "↗");
        }
        if (it.path == m_renaming) return;
        QFont f = font();
        f.setPixelSize(qMax(9, cell * 122 / 1000));
        p.setFont(f);
        const QFontMetrics fm(f);
        // Two lines, wrapped anywhere, with a shadow for readability.
        QStringList lines;
        QTextLayout layout(it.label, f);
        QTextOption wrap;
        wrap.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(wrap);
        layout.beginLayout();
        while (lines.size() < 2) {
            QTextLine line = layout.createLine();
            if (!line.isValid()) break;
            line.setLineWidth(cell - 8);
            if (lines.size() == 1) lines << fm.elidedText(it.label.mid(line.textStart()), Qt::ElideRight, cell - 8);
            else lines << it.label.mid(line.textStart(), line.textLength()).trimmed();
        }
        layout.endLayout();
        for (int i = 0; i < lines.size(); ++i) {
            const QRect line(r.x() + 2, icon.bottom() + 4 + i * fm.height(), cell - 4, fm.height());
            p.setPen(QColor(0, 0, 0, 200));
            p.drawText(line.translated(1, 1), Qt::AlignCenter, lines[i]);
            p.setPen(Qt::white);
            p.drawText(line, Qt::AlignCenter, lines[i]);
        }
    }

    // ── Actions ──
    QStringList selectedPaths() const {
        QStringList out;
        for (const Item& it : m_items)
            if (m_selected.contains(it.path) && !it.isTrash) out << it.path;
        return out;
    }
    void openItem(const Item& it) {
        if (!it.isTrash) { DesktopUtil::open(it.path, m_store.data["openWithMap"].toObject()); return; }
        runAsync(this, "gio", {"open", "trash:///"}, [this](int code, const QString&, const QString&) {
            if (code != 0) DesktopUtil::open(trashDir() + "/files", {});
        });
    }
    void report(const QString& title, const QStringList& errors) {
        if (errors.isEmpty()) return;
        auto* box = new QMessageBox(QMessageBox::Warning, title, errors.mid(0, 10).join('\n'));
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->show();
    }
    void transfer(const QStringList& paths, const QString& dest, FileOps::Mode mode, const Cell& at) {
        if (dest == m_dir) m_hint = at;
        FileOps::transfer(this, paths, dest, mode, [this](const QStringList&, const QStringList& errors) {
            report("Some files were not transferred", errors);
            reload();
        });
    }
    void rearrange(const Cell& to) {
        const Item* leader = find(m_dragLeader);
        if (!leader) return;
        const int dc = to.col - leader->cell.col, dr = to.row - leader->cell.row;
        QSet<QString> used;
        for (const Item& it : std::as_const(m_items))
            if (!m_selected.contains(it.path)) used.insert(key(it.cell));
        for (Item& it : m_items) {
            if (!m_selected.contains(it.path)) continue;
            it.cell = freeCell(used, {qBound(0, it.cell.col + dc, m_cols - 1), qBound(0, it.cell.row + dr, m_rows - 1), to.page});
            used.insert(key(it.cell));
        }
        // Dragging by hand switches back to the manual order.
        if (m_store.data["sort"].toString("none") != "none") m_store.data["sort"] = "none";
        savePositions();
        m_store.save();
        update();
    }
    bool confirm(const QString& title, const QString& text) {
        return QMessageBox::question(nullptr, title, text) == QMessageBox::Yes;
    }
    void trash(const QStringList& paths, bool ask) {
        if (paths.isEmpty()) return;
        if (ask && !confirm("Move to trash", QString("Move %1 item(s) to the trash?").arg(paths.size()))) return;
        QStringList failed;
        for (const QString& p : paths)
            if (!QFile::moveToTrash(p)) failed << p;
        reload();
        if (failed.isEmpty()) return;
        if (confirm("Cannot use the trash", QString("%1 item(s) could not be moved to the trash. Delete them permanently?").arg(failed.size())))
            FileOps::removePermanently(this, failed, [this](const QStringList& errors) { report("Delete failed", errors); reload(); });
    }
    void deletePermanently(const QStringList& paths) {
        if (paths.isEmpty()) return;
        if (!confirm("Delete permanently", QString("Delete %1 item(s) permanently? This cannot be undone.").arg(paths.size()))) return;
        FileOps::removePermanently(this, paths, [this](const QStringList& errors) { report("Delete failed", errors); reload(); });
    }
    static QStringList trashEntries(const char* sub) {
        const QDir d(trashDir() + sub);
        QStringList out;
        for (const QString& n : d.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
            out << d.filePath(n);
        return out;
    }
    // Info records go only when their file is gone, so nothing is ever left counted but invisible.
    static void dropTrashInfo() {
        for (const QString& info : trashEntries("/info")) {
            const QFileInfo file(trashDir() + "/files/" + QFileInfo(info).completeBaseName());
            if (!file.exists() && !file.isSymLink()) QFile::remove(info);
        }
    }
    void emptyTrash() {
        if (!confirm("Empty Trash", "Empty the trash? This cannot be undone.")) return;
        FileOps::removePermanently(this, trashEntries("/files") + trashEntries("/expunged"), [this](const QStringList& errors) {
            dropTrashInfo();
            reload();
            const QStringList left = trashEntries("/files") + trashEntries("/expunged");
            if (errors.isEmpty() || left.isEmpty()) { report("Empty Trash", errors); return; }
            // Typically files created by root (a sudo command, a container).
            if (!confirm("Empty Trash", QString("%1 item(s) belong to another user. Delete them as administrator?").arg(left.size())))
                return;
            runAsync(this, "pkexec", QStringList{"rm", "-rf", "--"} + left, [this](int code, const QString&, const QString& err) {
                dropTrashInfo();
                reload();
                if (code != 0) report("Empty Trash", {err.isEmpty() ? QString("Not authorised") : err});
            });
        });
    }
    void copy(bool cut) {
        const QStringList paths = selectedPaths();
        if (paths.isEmpty()) return;
        QList<QUrl> urls;
        QByteArray gnome = cut ? "cut" : "copy";
        for (const QString& p : paths) {
            urls << QUrl::fromLocalFile(p);
            gnome += '\n' + urls.last().toEncoded();
        }
        auto* mime = new QMimeData;
        mime->setUrls(urls);
        mime->setData("x-special/gnome-copied-files", gnome);
        if (cut) mime->setData("application/x-kde-cutselection", "1");
        QApplication::clipboard()->setMimeData(mime);
    }
    void paste() {
        const QMimeData* mime = QApplication::clipboard()->mimeData();
        if (!mime || !mime->hasUrls()) return;
        QStringList paths;
        for (const QUrl& u : mime->urls())
            if (u.isLocalFile()) paths << u.toLocalFile();
        const bool cut = mime->data("x-special/gnome-copied-files").startsWith("cut") || mime->data("application/x-kde-cutselection") == "1";
        if (paths.isEmpty()) return;
        transfer(paths, m_dir, cut ? FileOps::Mode::Move : FileOps::Mode::Copy, m_menuCell);
        if (cut) QApplication::clipboard()->clear();
    }
    void createNew(const QString& type) {
        const bool folder = type == "folder";
        bool ok = false;
        const QString name = QInputDialog::getText(nullptr, folder ? "New folder" : "New file", "Name:", QLineEdit::Normal,
                                                   folder ? "New Folder" : type == "text" ? "NewFile.txt" : "NewFile", &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        if (name.contains('/')) { report("Create", {"A name cannot contain \"/\"."}); return; }
        const QString path = FileOps::uniquePath(m_dir, name, folder);
        QFile file(path);
        if (folder ? !QDir().mkdir(path) : !file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            report("Create", {"Could not create " + name});
            return;
        }
        m_hint = m_menuCell;
        file.close();
        reload();
    }
    void compress() {
        QStringList args{"-czf", FileOps::uniquePath(m_dir, "archive.tar.gz", false), "-C", m_dir, "--"};
        for (const QString& p : selectedPaths()) args << QFileInfo(p).fileName();
        if (args.size() == 5) return;
        runAsync(this, "tar", args, [this](int code, const QString&, const QString& err) {
            if (code != 0) report("Compress failed", {err});
            reload();
        });
    }
    static bool isArchive(const QString& path) {
        static const QRegularExpression re(R"(\.(zip|tar|tgz|gz|bz2|xz|7z|rar)$)", QRegularExpression::CaseInsensitiveOption);
        return path.contains(re);
    }
    // Extracts into a new folder next to the archive, so nothing existing is overwritten.
    void extract(const QString& path) {
        const QFileInfo f(path);
        const QString lower = path.toLower();
        const QString out = FileOps::uniquePath(f.absolutePath(), f.completeBaseName().remove(QRegularExpression("\\.tar$")), true);
        if (!QDir().mkdir(out)) return;
        QString program = "tar";
        QStringList args{"-xf", path, "-C", out};
        if (lower.endsWith(".zip")) { program = "unzip"; args = {"-q", "-n", path, "-d", out}; }
        else if (lower.endsWith(".7z")) { program = "7z"; args = {"x", path, "-o" + out}; }
        else if (lower.endsWith(".rar")) { program = "unrar"; args = {"x", "-o-", path, out + '/'}; }
        else if (!lower.contains(".tar") && !lower.endsWith(".tgz")) {     // single compressed file
            program = "sh";
            args = {"-c", QString(lower.endsWith(".gz") ? "gzip" : lower.endsWith(".bz2") ? "bzip2" : "xz") + " -dc -- \"$1\" > \"$2\"",
                    "sh", path, out + '/' + f.completeBaseName()};
        }
        runAsync(this, program, args, [this, out](int code, const QString&, const QString& err) {
            if (code != 0) { QDir().rmdir(out); report("Extract failed", {err}); }
            reload();
        });
    }
    void startRename(const QString& path) {
        const Item* it = find(path);
        if (!it || it->isTrash) return;
        finishRename(false);
        m_renaming = path;
        m_editor = new QLineEdit(it->name, this);
        const QRect r = cellRect(it->cell);
        m_editor->setGeometry(r.x() - 10, r.y() + m_store.cellSize() / 2 + 10, r.width() + 20, 30);
        m_editor->setStyleSheet("padding: 2px 4px;");
        m_editor->show();
        m_editor->setFocus();
        const int dot = it->name.lastIndexOf('.');
        if (dot > 0 && !it->isDir) m_editor->setSelection(0, dot);
        else m_editor->selectAll();
        connect(m_editor, &QLineEdit::returnPressed, this, [this] { finishRename(true); setFocus(); });
        m_editor->installEventFilter(this);
        update();
    }
    void finishRename(bool apply) {
        if (!m_editor) return;
        const QString path = m_renaming, name = m_editor->text().trimmed();
        m_editor->hide();
        m_editor->deleteLater();
        m_editor = nullptr;
        m_renaming.clear();
        const QFileInfo f(path);
        if (!apply || name.isEmpty() || name == f.fileName()) { update(); return; }
        const QString target = f.absolutePath() + '/' + name;
        if (name.contains('/') || QFileInfo::exists(target) || !QFile::rename(path, target)) {
            report("Rename", {"Could not rename to " + name + " (the name may already be in use)."});
            return;
        }
        QJsonArray icons = m_store.data["icons"].toArray();           // keep its position
        for (int i = 0; i < icons.size(); ++i) {
            QJsonObject o = icons[i].toObject();
            if (o["path"] == path) { o["path"] = target; icons[i] = o; }
        }
        m_store.data["icons"] = icons;
        QJsonObject overrides = m_store.data["iconOverrides"].toObject();
        if (overrides.contains(path)) { overrides[target] = overrides.take(path); m_store.data["iconOverrides"] = overrides; }
        m_store.save();
        QTimer::singleShot(0, this, [this] { reload(); });
    }
    void arrow(int dx, int dy) {
        const Item* from = find(m_current);
        const Item* best = nullptr;
        int score = INT_MAX;
        for (const Item& it : std::as_const(m_items)) {
            if (it.cell.page != m_page) continue;
            if (!from) { best = &it; break; }
            const int x = it.cell.col - from->cell.col, y = it.cell.row - from->cell.row;
            const int along = x * dx + y * dy, across = qAbs(x * dy) + qAbs(y * dx);
            if (along > 0 && along + across * 3 < score) { score = along + across * 3; best = &it; }
        }
        if (!best) return;
        m_current = best->path;
        m_selected = {best->path};
    }
    void typeSelect() {
        m_typeReset.start();
        if (m_typed.isEmpty()) return;
        const Item* hit = nullptr;
        for (const Item& it : std::as_const(m_items))
            if (it.label.startsWith(m_typed, Qt::CaseInsensitive)) { hit = &it; break; }
        if (!hit)
            for (const Item& it : std::as_const(m_items))
                if (it.label.contains(m_typed, Qt::CaseInsensitive)) { hit = &it; break; }
        if (!hit) return;
        m_current = hit->path;
        m_selected = {hit->path};
        goToPage(hit->cell.page);
    }

    // ── Widgets ──
    void rebuildWidgets() {
        qDeleteAll(m_widgets);
        m_widgets.clear();
        if (!m_store.flag("showWidgets", true)) return;
        const QJsonObject all = m_store.data["widgets"].toObject();
        for (auto i = all.begin(); i != all.end(); ++i) {
            const QString type = i.value().toObject()["type"].toString();
            if (type == "custom") continue;        // HTML widgets need a web view
            auto* w = new DeskWidget(&m_store, i.key(), this);
            connect(w, &DeskWidget::removeRequested, this, [this](const QString& id) {
                QTimer::singleShot(0, this, [this, id] {
                    QJsonObject all = m_store.data["widgets"].toObject();
                    all.remove(id);
                    m_store.data["widgets"] = all;
                    m_store.save();
                    reload();
                });
            });
            connect(w, &DeskWidget::changed, this, [this] { QTimer::singleShot(0, this, [this] { reload(); }); });
            m_widgets << w;
        }
        placeWidgets();
    }
    void placeWidgets() {
        const QJsonObject all = m_store.data["widgets"].toObject();
        for (DeskWidget* w : std::as_const(m_widgets)) {
            const QJsonObject c = all[w->id()].toObject();
            const QSize def = DeskWidget::defaultSize(c["type"].toString());
            const QSize s = QSize(c["wpx"].toInt(def.width()), c["hpx"].toInt(def.height())).boundedTo(size());
            const int y = int(c["wy"].toDouble(50));
            w->setGeometry(qBound(0, int(c["wx"].toDouble(50)), qMax(0, width() - s.width())), qBound(0, y, qMax(0, height() - s.height())),
                           s.width(), s.height());
            w->setVisible(w->page() == m_page);
        }
    }
    void addWidget(const QString& type, const QJsonObject& data = {}, QSize size = {}) {
        if (!size.isValid()) size = DeskWidget::defaultSize(type);
        const QString id = "w_" + QString::number(QDateTime::currentMSecsSinceEpoch());
        const QPoint at = m_menuPos;
        QJsonObject all = m_store.data["widgets"].toObject();
        all[id] = QJsonObject{{"id", id}, {"type", type}, {"wx", at.x()}, {"wy", at.y()},
                              {"wpx", size.width()}, {"hpx", size.height()}, {"wpage", m_page}, {"data", data}};
        m_store.data["widgets"] = all;
        m_store.data["showWidgets"] = true;
        m_store.save();
        reload();
    }
    void createGroup() {
        const QStringList paths = selectedPaths();
        if (paths.size() < 2) return;
        bool ok = false;
        const QString title = QInputDialog::getText(nullptr, "Group widget", "Group name:", QLineEdit::Normal, "My Group", &ok);
        if (!ok) return;
        const int cell = m_store.cellSize();
        const int columns = qMax(2, int(std::ceil(std::sqrt(double(paths.size())))));
        const int rows = (paths.size() + columns - 1) / columns;
        addWidget("group", {{"title", title}, {"paths", QJsonArray::fromStringList(paths)}},
                  {columns * (cell + 8) + 28, rows * (cell + 6) + 56});
    }

    // ── Menus ──
    void setOption(const char* name, const QJsonValue& value) {
        m_store.data[name] = value;
        m_store.save();
        reload();
    }
    void showMenu(int index, const QPoint& pos) {
        m_menuPos = pos;
        m_menuCell = cellAt(pos);
        auto* m = new QMenu(this);
        m->setAttribute(Qt::WA_DeleteOnClose);
        // Copy what the actions need: the item list may be rebuilt while the menu is open.
        const Item item = index >= 0 ? m_items[index] : Item();
        auto add = [this, m](const QString& text, std::function<void()> fn) {
            // Run after the menu closed, so dialogs never fight with its grab.
            connect(m->addAction(text), &QAction::triggered, this, [this, fn] { QTimer::singleShot(0, this, fn); });
        };
        if (item.isTrash) {
            add("Open Trash", [this, item] { openItem(item); });
            add("Empty Trash", [this] { emptyTrash(); });
        } else if (index >= 0) {
            add("Open", [this] {
                for (const Item& it : std::as_const(m_items))
                    if (m_selected.contains(it.path)) openItem(it);
            });
            if (!item.isDir) add("Open With…", [this, item] { Dialogs::openWith(&m_store, item.path); });
            m->addSeparator();
            add("Copy", [this] { copy(false); });
            add("Cut", [this] { copy(true); });
            add("Move to Trash", [this] { trash(selectedPaths(), true); });
            add("Rename", [this, item] { startRename(item.path); });
            add("Copy Path", [item] { QApplication::clipboard()->setText(item.path); });
            m->addSeparator();
            if (!item.isDir && isArchive(item.path)) add("Extract Here", [this, item] { extract(item.path); });
            add("Compress to .tar.gz", [this] { compress(); });
            m->addSeparator();
            add("Properties", [this, item] { Dialogs::properties(&m_store, item.path, [this] { reload(); }); });
            add("Move to Other Page", [this] {
                QSet<QString> used;
                for (const Item& it : std::as_const(m_items)) used.insert(key(it.cell));
                for (Item& it : m_items) {
                    if (!m_selected.contains(it.path)) continue;
                    it.cell = freeCell(used, {it.cell.col, it.cell.row, 1 - it.cell.page});
                    used.insert(key(it.cell));
                }
                savePositions();
                update();
            });
            if (selectedPaths().size() > 1) add("Create Group Widget", [this] { createGroup(); });
        } else {
            QMenu* create = m->addMenu("Create New");
            for (const auto& [label, type] : {std::pair{"Folder", "folder"}, {"Empty File", "empty"}, {"Text File (.txt)", "text"}}) {
                const QString t = type;
                connect(create->addAction(label), &QAction::triggered, this, [this, t] { QTimer::singleShot(0, this, [this, t] { createNew(t); }); });
            }
            add("Paste", [this] { paste(); });
            m->addSeparator();
            QMenu* sort = m->addMenu("Sort Icons");
            for (const auto& [label, mode] : {std::pair{"By Name", "name"}, {"By Size", "size"}, {"By Date Modified", "date"}, {"Unsorted", "none"}}) {
                QAction* a = sort->addAction(label);
                if (m_store.data["sort"].toString("none") == mode) a->setText(QString(label) + "   ✓");
                const QString value = mode;
                connect(a, &QAction::triggered, this, [this, value] { setOption("sort", value); });
            }
            sort->addSeparator();
            auto toggle = [this](QMenu* menu, const QString& turnOn, const QString& turnOff, const char* name, bool fallback) {
                const bool on = m_store.flag(name, fallback);
                connect(menu->addAction(on ? turnOff : turnOn), &QAction::triggered, this, [this, name, on] { setOption(name, !on); });
            };
            toggle(sort, "Folders First", "Mix Folders and Files", "foldersFirst", false);
            auto* slider = new QSlider(Qt::Horizontal);
            slider->setRange(60, 180);
            slider->setValue(m_store.cellSize());
            slider->setToolTip("Cell size");
            slider->setMinimumWidth(180);
            auto* padded = new QWidget;
            auto* inset = new QHBoxLayout(padded);
            inset->setContentsMargins(18, 6, 18, 8);
            inset->addWidget(slider);
            auto* holder = new QWidgetAction(m);
            holder->setDefaultWidget(padded);
            m->addSection("Cell size");
            m->addAction(holder);
            connect(slider, &QSlider::valueChanged, this, [this](int v) { setOption("cellSize", v); });
            m->addSeparator();
            toggle(m, "Show Desktop Icons", "Hide Desktop Icons", "showIcons", true);
            toggle(m, "Show Hidden Files", "Hide Hidden Files", "showHidden", false);
            toggle(m, "Show Widgets", "Hide Widgets", "showWidgets", true);
            m->addSeparator();
            add("Change Wallpaper…", [this] {
                Dialogs::wallpaper(&m_store, [this] {
                    m_wall = {};
                    for (Backdrop* b : std::as_const(m_backdrops)) b->refresh();
                    update();
                });
            });
            QMenu* widgets = m->addMenu("Add Widget");
            for (const QString& t : DeskWidget::types()) {
                const QString type = t.section(':', 0, 0);
                connect(widgets->addAction(t.section(':', 1)), &QAction::triggered, this,
                        [this, type] { QTimer::singleShot(0, this, [this, type] { addWidget(type); }); });
            }
            add("Refresh", [this] { reload(); });
        }
        m->popup(mapToGlobal(pos));
    }

    Store m_store;
    QString m_dir;
    QList<Item> m_items;
    QSet<QString> m_selected;
    QString m_current, m_pressed, m_hover, m_dragLeader, m_dropTarget, m_renaming, m_typed;
    QPoint m_press, m_menuPos;
    QRect m_band;
    Cell m_ghost{-1, 0, 0}, m_hint{-1, 0, 0}, m_menuCell{-1, 0, 0};
    int m_cols = 1, m_rows = 1, m_page = 0;
    double m_stepX = 100, m_stepY = 100, m_offset = 0;
    int m_wheel = 0;
    QPixmap m_wall;
    QHash<QString, QIcon> m_thumbs;
    QList<DeskWidget*> m_widgets;
    QList<Backdrop*> m_backdrops;
    QLineEdit* m_editor = nullptr;
    QWidget* m_searchBox = nullptr;
    QLineEdit* m_query = nullptr;
    QFileSystemWatcher m_watcher;
    QTimer m_reload, m_typeReset;
    QVariantAnimation m_slide;
};
}

namespace Modules { QWidget* createDesktop() { return new DesktopView; } }
