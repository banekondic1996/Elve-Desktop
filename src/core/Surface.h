#pragma once
#include <QMargins>
#include <QRect>
#include <QSize>
#include <QString>

class QScreen;
class QWidget;

// Places a top-level widget on screen. Uses wlr-layer-shell where the compositor has it
// (labwc, KWin, sway ...) and X11 window hints otherwise (GNOME runs the shell through XWayland).
namespace Surface {
enum class Mode { LayerShell, X11, Plain };
enum class Layer { Background, Bottom, Top, Overlay };
enum class Keyboard { None, OnDemand, Exclusive };

struct Spec {
    Layer layer = Layer::Top;
    Qt::Edges anchors = {};            // anchoring two opposite edges stretches the surface
    QMargins margins;
    int exclusiveZone = 0;             // >0 reserve space, 0 respect others, -1 ignore reservations
    Keyboard keyboard = Keyboard::None;
    QSize size;                        // used along axes that are not stretched
    bool clickThrough = false;         // empty input region
    QString scope = "elve";
    QScreen* screen = nullptr;         // nullptr = primary
};

Mode mode();
void configure(QWidget* window, const Spec& spec);   // call before show()
void update(QWidget* window, const Spec& spec);      // re-apply while visible
}
