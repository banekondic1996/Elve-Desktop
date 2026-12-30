#pragma once
// Entry points of the feature modules. Each is implemented in its own directory
// (src/stubs/ has a placeholder for each, used when a module is not selected).
#include <QRect>
#include <QString>

class Popup;
class QWidget;
class QObject;

namespace Modules {
// src/appmenu
Popup* createAppMenu();                       // launcher; shortcut "launcher"
Popup* createSearchOverlay();                 // "Search or run program"
// src/controlcenter
Popup* createControlCenter();
Popup* createCalendar();
QObject* createVolumeOsd(QObject* parent);    // handles volume-up/down/mute and external volume changes itself
QWidget* createKeyboardLayoutButton(QWidget* parent);   // bar button; handles layout/layout-show itself
// src/edgy
QObject* createEdgy(QObject* parent);         // edge hover strip + sidebar; has slot toggleEnabled()
// src/desktop
QWidget* createDesktop();                     // wallpaper + icons window, shows itself
}
