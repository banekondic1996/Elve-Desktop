#pragma once
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <functional>

// Runs a program without a shell and reports its result later. Nothing is reported if ctx dies.
inline void runAsync(QObject* ctx, const QString& program, const QStringList& args,
                     std::function<void(int code, const QString& out, const QString& err)> done = {}) {
    auto* p = new QProcess(ctx);
    QObject::connect(p, &QProcess::finished, ctx, [p, done](int code, QProcess::ExitStatus status) {
        if (done) done(status == QProcess::NormalExit ? code : -1, QString::fromUtf8(p->readAllStandardOutput()),
                       QString::fromUtf8(p->readAllStandardError()).trimmed());
        p->deleteLater();
    });
    QObject::connect(p, &QProcess::errorOccurred, ctx, [p, done, program](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        if (done) done(127, {}, "Cannot run " + program);
        p->deleteLater();
    });
    p->start(program, args);
    QTimer::singleShot(60000, p, [p] { p->kill(); });
}
