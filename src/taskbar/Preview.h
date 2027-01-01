#pragma once
#include "core/WindowManager.h"
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QTimer>
#include <QWidget>
#include <functional>

// A window's picture, scaled to fit `bounds`; `done` is not called if the compositor gives none.
void captureWindow(const QString& id, const QSize& bounds, QObject* context, std::function<void(const QImage&)> done);

// The thumbnails that appear when the pointer rests on a task button.
class Preview : public QObject {
    Q_OBJECT
public:
    explicit Preview(QObject* parent);
    ~Preview() override;
    // along: the button's centre along the bar, in screen pixels.
    void enter(const QList<WinInfo>& windows, const QIcon& icon, const QString& barPosition, int along, const QSize& screen);
    void leave();
    void hideNow();

private:
    void show();
    QWidget* m_window = nullptr;
    QTimer m_open, m_close;
    QList<WinInfo> m_windows;
    QIcon m_icon;
    QString m_position;
    int m_along = 0;
    QSize m_screen;
};
