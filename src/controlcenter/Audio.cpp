#include "Audio.h"
#include "core/Run.h"
#include <QRegularExpression>

namespace Audio {
static QString wp(Device d) { return d == Device::Sink ? "@DEFAULT_AUDIO_SINK@" : "@DEFAULT_AUDIO_SOURCE@"; }
static QString pa(Device d) { return d == Device::Sink ? "@DEFAULT_SINK@" : "@DEFAULT_SOURCE@"; }
static QString kind(Device d) { return d == Device::Sink ? "sink" : "source"; }

void get(QObject* ctx, Device d, std::function<void(int, bool)> done) {
    runAsync(ctx, "wpctl", {"get-volume", wp(d)}, [ctx, d, done](int code, const QString& out, const QString&) {
        static const QRegularExpression decimal(R"(Volume:\s*(\d+(?:\.\d+)?))");
        const auto m = decimal.match(out);
        if (code == 0 && m.hasMatch()) { done(qRound(m.captured(1).toDouble() * 100), out.contains("[MUTED]")); return; }
        runAsync(ctx, "pactl", {"get-" + kind(d) + "-volume", pa(d)}, [ctx, d, done](int code, const QString& out, const QString&) {
            static const QRegularExpression percent(R"((\d+)%)");
            const auto m = percent.match(out);
            if (code != 0 || !m.hasMatch()) return;
            const int value = m.captured(1).toInt();
            runAsync(ctx, "pactl", {"get-" + kind(d) + "-mute", pa(d)}, [done, value](int, const QString& out, const QString&) {
                done(value, out.contains("yes"));
            });
        });
    });
}

void set(QObject* ctx, Device d, int percent) {
    const QString v = QString::number(percent) + '%';
    runAsync(ctx, "wpctl", {"set-volume", wp(d), v}, [ctx, d, v](int code, const QString&, const QString&) {
        if (code != 0) runAsync(ctx, "pactl", {"set-" + kind(d) + "-volume", pa(d), v});
    });
}

void toggleMute(QObject* ctx, Device d, std::function<void()> done) {
    runAsync(ctx, "wpctl", {"set-mute", wp(d), "toggle"}, [ctx, d, done](int code, const QString&, const QString&) {
        if (code == 0) { if (done) done(); return; }
        runAsync(ctx, "pactl", {"set-" + kind(d) + "-mute", pa(d), "toggle"},
                 [done](int, const QString&, const QString&) { if (done) done(); });
    });
}
}
