#include "SysInfo.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
#include <pwd.h>
#include <unistd.h>

namespace SysInfo {

static QByteArray slurp(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Fields after the command name: [0] state, [11] utime, [12] stime, [19] starttime
static QList<QByteArray> statFields(const QByteArray& stat) {
    return stat.mid(stat.lastIndexOf(')') + 2).split(' ');
}

QString startTime(int pid) {
    const auto f = statFields(slurp(QString("/proc/%1/stat").arg(pid)));
    return f.size() > 19 ? QString::fromLatin1(f[19]) : QString();
}

QList<Proc> Sampler::processes() {
    static const double tick = sysconf(_SC_CLK_TCK);
    static const qint64 page = sysconf(_SC_PAGESIZE);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const double dt = (now - m_procAt) / 1000.0;
    QList<Proc> out;
    QHash<QString, quint64> ticks;
    QSet<QString> seen;
    const QStringList dirs = QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& n : dirs) {
        bool isPid = false;
        const int pid = n.toInt(&isPid);
        if (!isPid) continue;
        const QString base = "/proc/" + n;
        const QByteArray stat = slurp(base + "/stat");
        const auto f = statFields(stat);
        if (f.size() < 20) continue;                       // ended while reading
        const QString start = QString::fromLatin1(f[19]);
        const QString key = n + ':' + start;
        seen.insert(key);
        auto info = m_static.find(key);
        if (info == m_static.end()) {
            const int open = stat.indexOf('(') + 1;
            QString name = QString::fromUtf8(stat.mid(open, stat.lastIndexOf(')') - open));
            const QByteArray cmd = slurp(base + "/cmdline");
            const QString first = QString::fromUtf8(cmd.left(cmd.indexOf('\0'))).section(' ', 0, 0);
            if (!first.section('/', -1).isEmpty()) name = first.section('/', -1);
            QString user;
            const QByteArray status = slurp(base + "/status");
            const int at = status.indexOf("\nUid:");
            if (at >= 0) {
                const uint uid = status.mid(at + 5).simplified().split(' ').value(0).toUInt();
                const passwd* pw = getpwuid(uid);
                user = pw ? QString::fromLocal8Bit(pw->pw_name) : QString::number(uid);
            }
            info = m_static.insert(key, {name, user});
        }
        const quint64 t = f[11].toULongLong() + f[12].toULongLong();
        ticks.insert(key, t);
        const double cpu = m_ticks.contains(key) && dt > 0 && t >= m_ticks[key] ? (t - m_ticks[key]) / tick / dt * 100 : 0;
        const qint64 rss = slurp(base + "/statm").split(' ').value(1).toLongLong() * page;
        out.append({pid, start, info->name, info->user, cpu, rss});
    }
    m_static.removeIf([&](auto it) { return !seen.contains(it.key()); });
    m_ticks = ticks;
    m_procAt = now;
    return out;
}

Totals Sampler::totals() {
    Totals r{0, 0, 0};
    const auto f = slurp("/proc/stat").split('\n').value(0).simplified().split(' ');
    if (f.size() > 5) {
        quint64 total = 0;
        for (int i = 1; i < f.size() && i <= 8; ++i) total += f[i].toULongLong();   // guest time is already in user
        const quint64 idle = f[4].toULongLong() + f[5].toULongLong();
        if (m_cpuTotal && total > m_cpuTotal)
            r.cpu = qBound(0.0, 100.0 * (1.0 - double(idle - m_cpuIdle) / double(total - m_cpuTotal)), 100.0);
        m_cpuTotal = total;
        m_cpuIdle = idle;
    }
    qint64 available = 0;
    for (const QByteArray& line : slurp("/proc/meminfo").split('\n')) {
        const auto p = line.simplified().split(' ');
        if (p.value(0) == "MemTotal:") r.memTotal = p.value(1).toLongLong() * 1024;
        if (p.value(0) == "MemAvailable:") available = p.value(1).toLongLong() * 1024;
    }
    r.memUsed = r.memTotal - available;
    return r;
}

QList<Iface> Sampler::network() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const double dt = (now - m_netAt) / 1000.0;
    QList<Iface> out;
    QHash<QString, QPair<quint64, quint64>> counters;
    const auto lines = slurp("/proc/net/dev").split('\n');
    for (int i = 2; i < lines.size(); ++i) {
        const int colon = lines[i].indexOf(':');
        if (colon < 0) continue;
        const QString name = QString::fromUtf8(lines[i].left(colon).trimmed());
        const auto f = lines[i].mid(colon + 1).simplified().split(' ');
        if (f.size() < 9 || name == "lo") continue;
        const quint64 rx = f[0].toULongLong(), tx = f[8].toULongLong();
        counters.insert(name, {rx, tx});
        Iface iface{name, {}, 0, 0};
        if (m_net.contains(name) && dt > 0) {
            iface.down = rx >= m_net[name].first ? (rx - m_net[name].first) / dt : 0;
            iface.up = tx >= m_net[name].second ? (tx - m_net[name].second) / dt : 0;
        }
        const auto entries = QNetworkInterface::interfaceFromName(name).addressEntries();
        for (const auto& e : entries) {
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol) iface.addresses.prepend(e.ip().toString());
            else iface.addresses.append(e.ip().toString());
        }
        out.append(iface);
    }
    m_net = counters;
    m_netAt = now;
    return out;
}

// Parses `ss -H -t -i -n -p state established`: one line per socket, an indented line with counters.
QList<Conn> Sampler::connections(const QString& text) {
    static const QRegularExpression procRe(R"rx(\("([^"]*)",pid=\d+)rx");
    static const QRegularExpression rxRe(R"(bytes_received:(\d+))"), txRe(R"(bytes_(?:acked|sent):(\d+))");
    static const QRegularExpression space(R"(\s+)");
    auto split = [](const QString& a, QString& ip, int& port) {
        const int i = a.lastIndexOf(':');
        ip = a.left(i);
        ip.remove('[').remove(']');
        port = a.mid(i + 1).toInt();
    };
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const double dt = (now - m_connAt) / 1000.0;
    QList<Conn> all;
    bool have = false;
    const auto lines = text.split('\n', Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        if (!line[0].isSpace()) {
            const QStringList f = line.split(space, Qt::SkipEmptyParts);
            have = f.size() >= 4;
            if (!have) continue;
            Conn c{};
            QString lip;
            int lport;
            split(f[2], lip, lport);
            split(f[3], c.ip, c.port);
            c.local = lip + ':' + QString::number(lport);
            c.key = c.local + '>' + f[3];
            c.proc = procRe.match(line).captured(1);
            all.append(c);
        } else if (have) {
            all.last().rx = rxRe.match(line).captured(1).toLongLong();
            all.last().tx = txRe.match(line).captured(1).toLongLong();
        }
    }
    QList<Conn> out;
    QHash<QString, QPair<qint64, qint64>> next;
    for (Conn c : std::as_const(all)) {
        if (c.ip.startsWith("127.") || c.ip == "::1") continue;
        next.insert(c.key, {c.rx, c.tx});
        if (m_conn.contains(c.key) && dt > 0) {
            c.rxRate = qMax(0.0, (c.rx - m_conn[c.key].first) / dt);
            c.txRate = qMax(0.0, (c.tx - m_conn[c.key].second) / dt);
        }
        out.append(c);
    }
    m_conn = next;
    m_connAt = now;
    return out;
}

// ── Autostart ──
static QString userDir() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart"; }

static QString field(const QString& text, const QString& key) {
    return QRegularExpression('^' + key + "=(.*)$", QRegularExpression::MultilineOption).match(text).captured(1).trimmed();
}

static void setField(QString& text, const QString& key, const QString& value) {
    const QRegularExpression re('^' + key + "=.*$", QRegularExpression::MultilineOption);
    if (text.contains(re)) { text.replace(re, key + '=' + value); return; }
    const int header = text.indexOf("[Desktop Entry]");
    const int eol = header < 0 ? -1 : text.indexOf('\n', header);
    if (eol >= 0) text.insert(eol + 1, key + '=' + value + '\n');
}

QList<Autostart> autostart() {
    QStringList dirs{"/etc/xdg/autostart"};
    const auto extra = qEnvironmentVariable("XDG_CONFIG_DIRS").split(':', Qt::SkipEmptyParts);
    for (const QString& d : extra) dirs << d + "/autostart";
    dirs << userDir();                                     // last: user entries override system ones
    QHash<QString, Autostart> map;
    for (const QString& dir : std::as_const(dirs)) {
        const auto files = QDir(dir).entryList({"*.desktop"}, QDir::Files);
        for (const QString& file : files) {
            const QString text = QString::fromUtf8(slurp(dir + '/' + file));
            const bool off = field(text, "Hidden").compare("true", Qt::CaseInsensitive) == 0
                             || field(text, "X-GNOME-Autostart-enabled").compare("false", Qt::CaseInsensitive) == 0;
            QString name = field(text, "Name");
            if (name.isEmpty()) name = file.chopped(8);
            map.insert(file, {file, dir, name, field(text, "Exec"), dir == userDir(),
                              field(text, "X-Elve-Override") == "true", !off});
        }
    }
    QList<Autostart> out = map.values();
    std::sort(out.begin(), out.end(), [](const Autostart& a, const Autostart& b) { return a.name.localeAwareCompare(b.name) < 0; });
    return out;
}

// System files are never touched: a per-user copy with Hidden=true overrides them.
QString setAutostart(const Autostart& e, bool enabled) {
    QDir().mkpath(userDir());
    const QString target = userDir() + '/' + e.file;
    if (enabled && (!e.isUser || e.isOverride)) {
        return !QFile::exists(target) || QFile::remove(target) ? QString() : "Could not remove " + target;
    }
    QString text = QString::fromUtf8(slurp(enabled ? target : e.dir + '/' + e.file));
    if (text.isEmpty()) return "Could not read the entry";
    if (!e.isUser) setField(text, "X-Elve-Override", "true");
    setField(text, "Hidden", enabled ? "false" : "true");
    setField(text, "X-GNOME-Autostart-enabled", enabled ? "true" : "false");
    QFile f(target);
    if (!f.open(QIODevice::WriteOnly) || f.write(text.toUtf8()) < 0) return f.errorString();
    return {};
}
}
