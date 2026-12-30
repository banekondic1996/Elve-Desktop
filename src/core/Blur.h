#pragma once
#include <QRegion>
#include <functional>

class QWidget;

// Asks the compositor to blur what is behind a translucent surface:
// ext-background-effect-v1 where offered, else KDE's org_kde_kwin_blur (Plasma up to 6.3 and later).
namespace Blur {
void attach(QWidget* window, std::function<QRegion()> region);   // region in window coordinates
void refresh();                                                   // after the setting or a shape changed
bool enabled();
void setEnabled(bool on);
QRegion rounded(const QRect& r, int radius);
}
