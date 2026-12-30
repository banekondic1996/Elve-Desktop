#include "Modules.h"
#include "core/Apps.h"
#include "core/Popup.h"
#include "core/Theme.h"
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QProcess>
#include <QTimer>
#include <QVBoxLayout>

namespace {

class Card : public QWidget {
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Theme::instance().borderColor());
        p.setBrush(Theme::instance().solidColor());
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
    }
    void mousePressEvent(QMouseEvent*) override {}   // clicks on the card never close the overlay
};

// Full-screen search: applications first, then files.
class Search : public Popup {
public:
    Search() {
        m_card = new Card;
        m_card->setParent(this);
        auto* v = new QVBoxLayout(m_card);
        v->setContentsMargins(12, 12, 12, 12);
        m_input = new QLineEdit;
        m_input->setPlaceholderText("Search apps, files…");
        m_input->installEventFilter(this);
        setFocusProxy(m_input);
        v->addWidget(m_input);
        m_list = new QListWidget;
        m_list->setIconSize({28, 28});
        m_list->setTextElideMode(Qt::ElideMiddle);
        m_list->setFocusPolicy(Qt::NoFocus);
        v->addWidget(m_list);
        m_debounce.setSingleShot(true);
        m_debounce.setInterval(150);
        connect(&m_debounce, &QTimer::timeout, this, [this] { search(); });
        connect(m_input, &QLineEdit::textChanged, this, [this] { m_debounce.start(); });
        connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) { activate(it); });
    }
    bool wantsKeyboard() const override { return true; }
    bool fillsScreen() const override { return true; }
    void aboutToShow() override {
        m_input->clear();
        m_list->clear();
        layoutCard();
        QMetaObject::invokeMethod(m_input, qOverload<>(&QWidget::setFocus), Qt::QueuedConnection);
    }
    void aboutToHide() override { stopFileSearch(); m_debounce.stop(); }

protected:
    void paintEvent(QPaintEvent*) override {}        // the popup host already dims the screen
    void mousePressEvent(QMouseEvent*) override { requestClose(); }
    void resizeEvent(QResizeEvent*) override { layoutCard(); }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == m_input && e->type() == QEvent::KeyPress) {
            const int key = static_cast<QKeyEvent*>(e)->key();
            if (key == Qt::Key_Down || key == Qt::Key_Up) {
                move(key == Qt::Key_Down ? 1 : -1);
                return true;
            }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                if (m_debounce.isActive()) { m_debounce.stop(); search(); }
                if (m_list->currentItem()) { activate(m_list->currentItem()); return true; }
                const QString typed = m_input->text().trimmed();
                if (!typed.isEmpty()) { requestClose(); AppDb::launchCommand(typed); }
                return true;
            }
        }
        return Popup::eventFilter(o, e);
    }

private:
    enum { AppRole = Qt::UserRole, FileRole };

    void layoutCard() {
        const int w = qMin(qMax(440, width() / 4), width() - 20);
        int content = 0;
        for (int i = 0; i < m_list->count(); ++i) content += m_list->sizeHintForRow(i);
        m_list->setVisible(m_list->count() > 0);
        m_list->setFixedHeight(qMin(content + 4, int(height() * 0.6)));
        m_card->layout()->activate();
        m_card->setGeometry((width() - w) / 2, 120, w, m_card->layout()->sizeHint().height());
    }
    void header(const QString& title) {
        auto* it = new QListWidgetItem(title, m_list);
        it->setFlags(Qt::NoItemFlags);
    }
    void move(int step) {
        for (int i = m_list->currentRow() + step; i >= 0 && i < m_list->count(); i += step) {
            if (m_list->item(i)->flags() & Qt::ItemIsSelectable) {
                m_list->setCurrentRow(i);
                return;
            }
        }
    }
    void stopFileSearch() {
        if (!m_process) return;
        m_process->disconnect(this);
        m_process->kill();
        m_process->deleteLater();
        m_process = nullptr;
    }
    void search() {
        stopFileSearch();
        m_list->clear();
        const QString term = m_input->text().trimmed();
        if (term.isEmpty()) { layoutCard(); return; }
        header("APPS");
        int found = 0;
        for (const AppEntry& a : AppDb::instance().all()) {
            if (a.noDisplay || a.exec.isEmpty()) continue;
            if (!a.name.contains(term, Qt::CaseInsensitive) && !a.id.contains(term, Qt::CaseInsensitive)) continue;
            auto* it = new QListWidgetItem(AppDb::icon(a.icon), a.name, m_list);
            it->setData(AppRole, a.id);
            if (++found == 1) m_list->setCurrentItem(it);
            if (found == 6) break;
        }
        if (!found) header("   No results");
        layoutCard();
        // locate first, find in the home folder when it is missing; arguments never pass a shell.
        fileSearch("locate", {"-i", "-l", "15", "--", term}, term);
    }
    void fileSearch(const QString& program, const QStringList& args, const QString& term) {
        m_process = new QProcess(this);
        QProcess* p = m_process;
        const bool isLocate = program == "locate";
        auto fallback = [this, term] {
            stopFileSearch();
            QString pattern = term;
            static const QRegularExpression special(R"([\[\]*?\\])");
            pattern.replace(special, "?");
            fileSearch("find", {QDir::homePath(), "-maxdepth", "5", "-iname", '*' + pattern + '*', "-not", "-path", "*/.*"}, term);
        };
        connect(p, &QProcess::errorOccurred, this, [fallback, isLocate](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart && isLocate) fallback();
        });
        connect(p, &QProcess::finished, this, [this, p, fallback, isLocate](int code) {
            const QStringList files = QString::fromUtf8(p->readAllStandardOutput()).split('\n', Qt::SkipEmptyParts).mid(0, 12);
            if (isLocate && code != 0 && files.isEmpty()) { fallback(); return; }
            if (files.isEmpty()) return;
            header("FILES");
            for (const QString& path : files) {
                const QFileInfo f(path);
                auto* it = new QListWidgetItem(QIcon::fromTheme(f.isDir() ? "folder" : "text-x-generic"),
                                               f.fileName() + "  —  " + f.path(), m_list);
                it->setData(FileRole, path);
                it->setToolTip(path);
                if (!m_list->currentItem()) m_list->setCurrentItem(it);
            }
            layoutCard();
        });
        p->start(program, args);
        QTimer::singleShot(4000, p, [p] { p->kill(); });
    }
    void activate(QListWidgetItem* it) {
        const QString id = it->data(AppRole).toString(), file = it->data(FileRole).toString();
        if (id.isEmpty() && file.isEmpty()) return;
        requestClose();
        if (!id.isEmpty()) AppDb::instance().launch(AppDb::instance().byId(id));
        else AppDb::launchCommand("xdg-open " + AppDb::shellQuote(file));
    }

    Card* m_card;
    QLineEdit* m_input;
    QListWidget* m_list;
    QTimer m_debounce;
    QProcess* m_process = nullptr;
};
}

namespace Modules { Popup* createSearchOverlay() { return new Search; } }
