#pragma once
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

// Data for the sidebar tabs. Nothing here runs by itself: the sidebar calls it while visible.
namespace SysInfo {
struct Proc { int pid; QString start, name, user; double cpu; qint64 mem; };
struct Totals { double cpu; qint64 memTotal, memUsed; };
struct Iface { QString name; QStringList addresses; double down, up; };
struct Conn { QString key, local, ip, proc; int port; qint64 rx, tx; double rxRate, txRate; };
struct Autostart { QString file, dir, name, exec; bool isUser, isOverride, enabled; };

class Sampler {                     // keeps the previous counters needed for rates
public:
    QList<Proc> processes();
    Totals totals();
    QList<Iface> network();
    QList<Conn> connections(const QString& ssOutput);
private:
    struct Static { QString name, user; };
    QHash<QString, Static> m_static;
    QHash<QString, quint64> m_ticks;
    QHash<QString, QPair<quint64, quint64>> m_net;
    QHash<QString, QPair<qint64, qint64>> m_conn;
    qint64 m_procAt = 0, m_netAt = 0, m_connAt = 0;
    quint64 m_cpuTotal = 0, m_cpuIdle = 0;
};

QString startTime(int pid);         // empty when the process is gone
QList<Autostart> autostart();
QString setAutostart(const Autostart& entry, bool enabled);   // returns an error text or ""
}
