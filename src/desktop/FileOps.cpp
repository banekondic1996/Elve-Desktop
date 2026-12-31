#include "FileOps.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <atomic>
#include <filesystem>
#include <memory>

namespace fs = std::filesystem;

namespace FileOps {

static bool taken(const QString& p) { const QFileInfo f(p); return f.exists() || f.isSymLink(); }

QString uniquePath(const QString& dir, const QString& name, bool isDir, const QStringList& reserved) {
    QString candidate = dir + '/' + name;
    if (!taken(candidate) && !reserved.contains(candidate)) return candidate;
    int dot = isDir ? -1 : name.lastIndexOf('.');
    if (dot <= 0) dot = name.size();
    for (int n = 1;; ++n) {
        candidate = dir + '/' + name.left(dot) + " (" + QString::number(n) + ')' + name.mid(dot);
        if (!taken(candidate) && !reserved.contains(candidate)) return candidate;
    }
}

namespace {
struct State {
    std::atomic_bool cancel{false};
    std::atomic<qint64> total{0}, copied{0};
    QStringList created, errors;          // worker only, read after it finished
};

fs::path native(const QString& s) { return fs::path(QFile::encodeName(s).toStdString()); }

qint64 treeSize(const fs::path& p) {
    std::error_code ec;
    if (fs::is_symlink(p, ec)) return 0;
    if (fs::is_regular_file(p, ec)) return qint64(fs::file_size(p, ec));
    qint64 sum = 0;
    for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (!it->is_symlink(e) && it->is_regular_file(e)) sum += qint64(it->file_size(e));
    }
    return sum;
}

bool copyFile(const fs::path& from, const fs::path& to, State& s, std::error_code& ec) {
    QFile in(QFile::decodeName(from.c_str())), out(QFile::decodeName(to.c_str()));
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        ec = std::make_error_code(std::errc::io_error);
        return false;
    }
    QByteArray buffer(1 << 20, Qt::Uninitialized);
    while (true) {
        const qint64 n = in.read(buffer.data(), buffer.size());
        if (n == 0) break;
        if (n < 0 || s.cancel || out.write(buffer.constData(), n) != n) {
            ec = std::make_error_code(s.cancel ? std::errc::operation_canceled : std::errc::io_error);
            out.remove();                 // never leave a half-written file
            return false;
        }
        s.copied += n;
    }
    out.setPermissions(in.permissions());
    out.flush();
    out.setFileTime(in.fileTime(QFileDevice::FileModificationTime), QFileDevice::FileModificationTime);
    return true;
}

bool copyTree(const fs::path& from, const fs::path& to, State& s, std::error_code& ec) {
    const auto status = fs::symlink_status(from, ec);
    if (ec) return false;
    if (status.type() == fs::file_type::symlink) { fs::copy_symlink(from, to, ec); return !ec; }
    if (status.type() == fs::file_type::regular) return copyFile(from, to, s, ec);
    if (status.type() != fs::file_type::directory) { ec = std::make_error_code(std::errc::not_supported); return false; }
    if (!fs::create_directory(to, ec)) { if (!ec) ec = std::make_error_code(std::errc::file_exists); return false; }
    for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        if (s.cancel) { ec = std::make_error_code(std::errc::operation_canceled); return false; }
        if (!copyTree(it->path(), to / it->path().filename(), s, ec)) return false;
    }
    if (!ec) { std::error_code ignored; fs::permissions(to, status.permissions(), ignored); }
    return !ec;
}

void runJob(QObject* ctx, const QString& title, std::shared_ptr<State> state, std::function<void()> work, std::function<void()> finished) {
    QThread* thread = QThread::create(std::move(work));
    auto* window = new QWidget(nullptr, Qt::Window | Qt::WindowStaysOnTopHint);
    window->setWindowTitle(title);
    window->resize(360, 110);
    auto* v = new QVBoxLayout(window);
    v->addWidget(new QLabel(title));
    auto* bar = new QProgressBar;
    v->addWidget(bar);
    auto* cancel = new QPushButton("Cancel");
    v->addWidget(cancel, 0, Qt::AlignRight);
    QObject::connect(cancel, &QPushButton::clicked, window, [state] { state->cancel = true; });
    auto* tick = new QTimer(window);
    QObject::connect(tick, &QTimer::timeout, window, [window, bar, state] {
        if (!window->isVisible()) window->show();
        bar->setRange(0, state->total ? 1000 : 0);
        if (state->total) bar->setValue(int(state->copied * 1000 / state->total));
    });
    tick->setInterval(150);
    QTimer::singleShot(600, window, [tick] { tick->start(); });     // short jobs show nothing
    QPointer<QObject> guard(ctx);
    QObject::connect(thread, &QThread::finished, window, [thread, window, guard, finished] {
        window->deleteLater();
        thread->deleteLater();
        if (guard) finished();
    });
    thread->start();
}
}

void transfer(QObject* ctx, const QStringList& sources, const QString& destDir, Mode mode,
              std::function<void(const QStringList&, const QStringList&)> done) {
    auto state = std::make_shared<State>();
    QList<std::pair<QString, QString>> jobs;
    QStringList reserved;
    for (const QString& src : sources) {
        const QFileInfo info(src);
        if (!taken(src)) { state->errors << src + ": not found"; continue; }
        if (mode == Mode::Move && info.absolutePath() == destDir) continue;      // already there
        if (info.isDir() && !info.isSymLink() && (destDir + '/').startsWith(info.absoluteFilePath() + '/')) {
            state->errors << info.fileName() + ": cannot put a folder inside itself";
            continue;
        }
        const QString dest = uniquePath(destDir, info.fileName(), info.isDir(), reserved);
        reserved << dest;
        jobs.append({src, dest});
    }
    auto work = [state, jobs, mode] {
        if (mode != Mode::Link)
            for (const auto& j : jobs) state->total += treeSize(native(j.first));
        for (const auto& [src, dest] : jobs) {
            if (state->cancel) break;
            const fs::path from = native(src), to = native(dest);
            std::error_code ec;
            if (mode == Mode::Link) {
                fs::create_symlink(from, to, ec);
            } else if (mode == Mode::Move) {
                const qint64 size = treeSize(from);
                fs::rename(from, to, ec);
                if (!ec) state->copied += size;
                else if (ec == std::errc::cross_device_link) {
                    ec.clear();
                    // The source is removed only after the whole copy succeeded.
                    if (copyTree(from, to, *state, ec)) fs::remove_all(from, ec);
                    else if (ec != std::errc::file_exists) { std::error_code e; fs::remove_all(to, e); }
                }
            } else if (!copyTree(from, to, *state, ec) && ec != std::errc::file_exists) {
                std::error_code e;
                fs::remove_all(to, e);
            }
            if (ec) state->errors << QFileInfo(src).fileName() + ": " + QString::fromStdString(ec.message());
            else state->created << dest;
        }
    };
    const QString title = mode == Mode::Copy ? "Copying files…" : mode == Mode::Move ? "Moving files…" : "Creating links…";
    runJob(ctx, title, state, work, [state, done] { done(state->created, state->errors); });
}

static void unlock(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(dir, ec))) return;          // never through a symlink
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ec);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) unlock(it->path());
}

void removePermanently(QObject* ctx, const QStringList& paths, std::function<void(const QStringList&)> done) {
    auto state = std::make_shared<State>();
    auto work = [state, paths] {
        for (const QString& p : paths) {
            if (state->cancel) break;
            std::error_code ec;
            fs::remove_all(native(p), ec);                  // does not follow symlinks
            if (ec == std::errc::permission_denied) {       // read-only folders of our own: unlock and retry
                unlock(native(p));
                ec.clear();
                fs::remove_all(native(p), ec);
            }
            if (ec) state->errors << QFileInfo(p).fileName() + ": " + QString::fromStdString(ec.message());
        }
    };
    runJob(ctx, "Deleting…", state, work, [state, done] { done(state->errors); });
}
}
