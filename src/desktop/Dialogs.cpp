#include "Dialogs.h"
#include "core/Apps.h"
#include "core/Theme.h"
#include <QCheckBox>
#include <QColorDialog>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QPointer>
#include <QProcess>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QTabWidget>
#include <QThread>
#include <QVBoxLayout>

namespace Dialogs {

static QDialog* dialog(const QString& title, int width) {
    auto* d = new QDialog;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(title);
    d->resize(width, d->sizeHint().height());
    d->setStyleSheet("QDialog { background: " + Theme::instance().solidColor().name() + "; }");
    return d;
}

static QDialogButtonBox* buttons(QDialog* d, QVBoxLayout* v, const QString& ok) {
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    b->button(QDialogButtonBox::Ok)->setText(ok);
    v->addWidget(b);
    QObject::connect(b, &QDialogButtonBox::rejected, d, &QDialog::reject);
    return b;
}

void wallpaper(Store* store, std::function<void()> changed) {
    QDialog* d = dialog("Change Wallpaper", 540);
    auto* v = new QVBoxLayout(d);
    auto* grid = new QListWidget;
    grid->setViewMode(QListView::IconMode);
    grid->setIconSize({150, 90});
    grid->setResizeMode(QListView::Adjust);
    grid->setMovement(QListView::Static);
    grid->setMinimumHeight(220);
    v->addWidget(grid);

    QStringList found;
    const QStringList filters{"*.png", "*.jpg", "*.jpeg", "*.webp", "*.bmp", "*.svg"};
    for (const QString& dir : {QString("/usr/share/wallpapers"), QString("/usr/share/backgrounds"), QDir::homePath() + "/Pictures",
                               QDir::homePath() + "/.local/share/wallpapers"}) {
        QDirIterator it(dir, filters, QDir::Files, QDirIterator::Subdirectories);
        for (int n = 0; it.hasNext() && n < 30 && found.size() < 24; ++n) found << it.next();
    }
    for (const QString& path : std::as_const(found)) {
        QImageReader reader(path);
        if (reader.size().isValid()) reader.setScaledSize(reader.size().scaled(150, 90, Qt::KeepAspectRatio));
        auto* item = new QListWidgetItem(QPixmap::fromImage(reader.read()), {}, grid);
        item->setData(Qt::UserRole, path);
        item->setToolTip(path);
    }

    auto* row = new QHBoxLayout;
    auto* path = new QLineEdit(store->data["wallpaper"].toString());
    path->setPlaceholderText("Built-in wallpaper");
    auto* browse = new QPushButton("Browse…");
    auto* reset = new QPushButton("Default");
    row->addWidget(path, 1);
    row->addWidget(browse);
    row->addWidget(reset);
    v->addLayout(row);
    QObject::connect(grid, &QListWidget::itemClicked, path, [path](QListWidgetItem* i) { path->setText(i->data(Qt::UserRole).toString()); });
    QObject::connect(browse, &QPushButton::clicked, d, [d, path] {
        const QString p = QFileDialog::getOpenFileName(d, "Wallpaper", QDir::homePath(), "Images (*.png *.jpg *.jpeg *.webp *.bmp *.svg)");
        if (!p.isEmpty()) path->setText(p);
    });
    QObject::connect(reset, &QPushButton::clicked, path, &QLineEdit::clear);

    auto slider = [v, store](const QString& label, const char* key, int max) {
        auto* l = new QLabel;
        auto* s = new QSlider(Qt::Horizontal);
        s->setRange(0, max);
        auto text = [l, label](int x) { l->setText(label + ": " + QString::number(x)); };
        QObject::connect(s, &QSlider::valueChanged, l, text);
        s->setValue(store->data[key].toInt());
        text(s->value());
        v->addWidget(l);
        v->addWidget(s);
        return s;
    };
    auto* dim = slider("Dim wallpaper (%)", "wallpaperDim", 90);
    auto* blur = slider("Blur wallpaper (px)", "wallpaperBlur", 24);
    auto* accent = new QPushButton("Accent colour…");
    auto swatch = [accent] {                     // the colour in use, on the button itself
        QPixmap pm(32, 32);
        pm.fill(Qt::transparent);
        QPainter paint(&pm);
        paint.setRenderHint(QPainter::Antialiasing);
        paint.setPen(QPen(QColor(128, 128, 128, 160), 2));
        paint.setBrush(Theme::instance().accent());
        paint.drawEllipse(QRectF(2, 2, 28, 28));
        paint.end();
        accent->setIcon(QIcon(pm));
    };
    swatch();
    QObject::connect(&Theme::instance(), &Theme::changed, accent, swatch);
    QObject::connect(accent, &QPushButton::clicked, d, [d] {
        const QColor c = QColorDialog::getColor(Theme::instance().accent(), d, "Accent colour");
        if (c.isValid()) Theme::instance().setAccent(c);
    });
    v->addWidget(accent, 0, Qt::AlignLeft);

    auto* b = buttons(d, v, "Apply");
    QObject::connect(b, &QDialogButtonBox::accepted, d, [=] {
        store->data["wallpaper"] = path->text().trimmed();
        store->data["wallpaperDim"] = dim->value();
        store->data["wallpaperBlur"] = blur->value();
        store->save();
        changed();
        d->accept();
    });
    d->show();
}

void openWith(Store* store, const QString& file) {
    QDialog* d = dialog("Open With", 410);
    auto* v = new QVBoxLayout(d);
    auto* list = new QListWidget;
    list->setMinimumHeight(260);
    v->addWidget(list);
    const QMimeType mime = QMimeDatabase().mimeTypeForFile(file);
    QStringList types{mime.name()};
    types << mime.allAncestors();
    types.removeAll("application/octet-stream");
    QList<std::pair<int, AppEntry>> apps;
    for (const AppEntry& a : AppDb::instance().all()) {
        if (a.noDisplay || a.exec.isEmpty()) continue;
        QFile f(a.filePath);
        int rank = 1;
        if (f.open(QIODevice::ReadOnly)) {
            for (const QByteArray& line : f.readAll().split('\n')) {
                if (!line.startsWith("MimeType=")) continue;
                for (const QString& t : QString::fromUtf8(line.mid(9)).split(';', Qt::SkipEmptyParts))
                    if (types.contains(t.trimmed())) rank = 0;       // matching applications first
                break;
            }
        }
        apps.append({rank, a});
    }
    std::stable_sort(apps.begin(), apps.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [rank, a] : std::as_const(apps)) {
        auto* item = new QListWidgetItem(AppDb::icon(a.icon), a.name, list);
        item->setData(Qt::UserRole, a.id);
    }
    v->addWidget(new QLabel("Custom command"));
    auto* custom = new QLineEdit;
    custom->setPlaceholderText("e.g. mpv, subl");
    v->addWidget(custom);
    auto* remember = new QCheckBox("Remember for this file type");
    v->addWidget(remember);
    auto* b = buttons(d, v, "Open");
    auto apply = [=] {
        QString command = custom->text().trimmed();
        const AppEntry app = list->currentItem() ? AppDb::instance().byId(list->currentItem()->data(Qt::UserRole).toString()) : AppEntry();
        if (command.isEmpty() && app.valid()) command = QString(app.exec).remove(QRegularExpression("%[a-zA-Z]")).trimmed();
        if (command.isEmpty()) return;
        if (remember->isChecked()) {
            QJsonObject map = store->data["openWithMap"].toObject();
            map['.' + QFileInfo(file).suffix().toLower()] = command;
            store->data["openWithMap"] = map;
            store->save();
        }
        if (custom->text().trimmed().isEmpty()) AppDb::instance().launch(app, {file});
        else AppDb::launchCommand(command + ' ' + AppDb::shellQuote(file));
        d->accept();
    };
    QObject::connect(b, &QDialogButtonBox::accepted, d, apply);
    QObject::connect(list, &QListWidget::itemDoubleClicked, d, apply);
    d->show();
}

static QString humanSize(qint64 b) { return QLocale().formattedDataSize(b) + " (" + QLocale().toString(b) + " bytes)"; }

void properties(Store* store, const QString& path, std::function<void()> changed) {
    const QFileInfo info(path);
    QDialog* d = dialog(info.fileName() + " — Properties", 440);
    auto* v = new QVBoxLayout(d);
    auto* tabs = new QTabWidget;
    v->addWidget(tabs);

    auto* details = new QWidget;
    auto* form = new QFormLayout(details);
    auto value = [form](const QString& label, const QString& text) {
        auto* l = new QLabel(text);
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(label, l);
        return l;
    };
    auto* name = new QLineEdit(info.fileName());
    form->addRow("Name", name);
    value("Type", info.isSymLink() ? "Link to " + info.symLinkTarget() : QMimeDatabase().mimeTypeForFile(path).comment());
    auto* size = value("Size", info.isDir() ? "Calculating…" : humanSize(info.size()));
    value("Location", info.absolutePath());
    value("Created", QLocale().toString(info.birthTime()));
    value("Modified", QLocale().toString(info.lastModified()));
    value("Accessed", QLocale().toString(info.lastRead()));
    const QSize pixels = QImageReader(path).size();
    if (info.isFile() && pixels.isValid()) value("Dimensions", QString("%1 × %2").arg(pixels.width()).arg(pixels.height()));
    auto* hidden = new QCheckBox("Hide (add \".\" prefix)");
    hidden->setChecked(info.fileName().startsWith('.'));
    form->addRow(hidden);
    tabs->addTab(details, "Details");
    if (info.isDir() && !info.isSymLink()) {                  // folder size off the GUI thread
        auto total = std::make_shared<qint64>(0);
        QThread* t = QThread::create([total, path] {
            QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (it.hasNext() && !QThread::currentThread()->isInterruptionRequested()) { it.next(); *total += it.fileInfo().size(); }
        });
        QObject::connect(t, &QThread::finished, size, [size, total] { size->setText(humanSize(*total)); });
        QObject::connect(t, &QThread::finished, t, &QObject::deleteLater);
        QObject::connect(d, &QObject::destroyed, t, [t] { t->requestInterruption(); });
        t->start();
    }

    auto* perms = new QWidget;
    auto* pf = new QFormLayout(perms);
    auto* owner = new QLineEdit(info.owner());
    auto* group = new QLineEdit(info.group());
    pf->addRow("Owner", owner);
    pf->addRow("Group", group);
    const QFile::Permissions bits[3][3] = {
        {QFile::ReadOwner, QFile::WriteOwner, QFile::ExeOwner},
        {QFile::ReadGroup, QFile::WriteGroup, QFile::ExeGroup},
        {QFile::ReadOther, QFile::WriteOther, QFile::ExeOther}};
    QList<std::pair<QCheckBox*, QFile::Permissions>> boxes;
    for (int who = 0; who < 3; ++who) {
        auto* row = new QHBoxLayout;
        for (int what = 0; what < 3; ++what) {
            auto* c = new QCheckBox(QStringList{"Read", "Write", "Execute"}[what]);
            c->setChecked(info.permissions() & bits[who][what]);
            boxes.append({c, bits[who][what]});
            row->addWidget(c);
        }
        pf->addRow(QStringList{"Owner", "Group", "Others"}[who], row);
    }
    tabs->addTab(perms, "Permissions");

    auto* iconTab = new QWidget;
    auto* iv = new QVBoxLayout(iconTab);
    auto chosen = std::make_shared<QJsonObject>(store->data["iconOverrides"].toObject()[path].toObject());
    auto* preview = new QLabel;
    auto refresh = [preview, path, chosen] {
        preview->setPixmap(DesktopUtil::iconFor(path, {{path, *chosen}}).pixmap(64, 64));
    };
    refresh();
    iv->addWidget(preview, 0, Qt::AlignCenter);
    auto* browse = new QPushButton("Browse image…");
    auto* reset = new QPushButton("Reset to default");
    iv->addWidget(browse);
    iv->addWidget(reset);
    auto* emojis = new QGridLayout;
    int n = 0;
    for (const char* e : {"📁", "📄", "📝", "📕", "📦", "🎬", "🎵", "🖼️", "💻", "⚙️", "🚀", "⭐", "❤️", "🎮", "📷", "🔒", "📚", "💼", "🌐", "🔧"}) {
        auto* b = new QPushButton(e);
        QObject::connect(b, &QPushButton::clicked, d, [chosen, refresh, e] { *chosen = {{"type", "emoji"}, {"value", e}}; refresh(); });
        emojis->addWidget(b, n / 5, n % 5);
        ++n;
    }
    iv->addLayout(emojis);
    iv->addStretch();
    QObject::connect(browse, &QPushButton::clicked, d, [d, chosen, refresh] {
        const QString p = QFileDialog::getOpenFileName(d, "Icon image", QDir::homePath(), "Images (*.png *.jpg *.jpeg *.webp *.svg)");
        if (!p.isEmpty()) { *chosen = {{"type", "image"}, {"value", p}}; refresh(); }
    });
    QObject::connect(reset, &QPushButton::clicked, d, [chosen, refresh] { *chosen = {}; refresh(); });
    tabs->addTab(iconTab, "Icon");

    auto* b = buttons(d, v, "Apply");
    QObject::connect(b, &QDialogButtonBox::accepted, d, [=] {
        QStringList errors;
        QFile::Permissions wanted = info.permissions();
        for (const auto& [box, bit] : boxes) wanted.setFlag(QFile::Permission(int(bit)), box->isChecked());
        if (wanted != info.permissions() && !QFile::setPermissions(path, wanted)) errors << "Could not change the permissions.";
        if (owner->text() != info.owner() || group->text() != info.group()) {
            QProcess p;
            p.start("chown", {"--", owner->text() + ':' + group->text(), path});
            if (!p.waitForFinished(5000) || p.exitCode() != 0) errors << QString::fromUtf8(p.readAllStandardError()).trimmed();
        }
        QString newName = name->text().trimmed();
        if (hidden->isChecked() && !newName.startsWith('.')) newName.prepend('.');
        if (!hidden->isChecked() && info.fileName().startsWith('.') && newName == info.fileName()) newName.remove(0, 1);
        QString target = path;
        if (newName != info.fileName()) {
            target = info.absolutePath() + '/' + newName;
            if (newName.isEmpty() || newName.contains('/') || QFileInfo::exists(target) || !QFile::rename(path, target)) {
                errors << "Could not rename (the name may already be in use).";
                target = path;
            }
        }
        QJsonObject overrides = store->data["iconOverrides"].toObject();
        overrides.remove(path);
        if (!chosen->isEmpty()) overrides[target] = *chosen;
        store->data["iconOverrides"] = overrides;
        store->save();
        if (!errors.isEmpty()) QMessageBox::warning(d, "Properties", errors.join('\n'));
        changed();
        d->accept();
    });
    d->show();
}
}
