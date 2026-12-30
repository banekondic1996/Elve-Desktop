#pragma once
#include <QObject>
#include <functional>

// Volume through wpctl (PipeWire), with pactl as fallback.
namespace Audio {
enum class Device { Sink, Source };
void get(QObject* ctx, Device d, std::function<void(int percent, bool muted)> done);
void set(QObject* ctx, Device d, int percent);
void toggleMute(QObject* ctx, Device d, std::function<void()> done = {});
}
