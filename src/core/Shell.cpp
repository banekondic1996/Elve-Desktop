#include "Shell.h"
#include "Config.h"

Shell& Shell::instance() {
    static Shell* s = new Shell;
    return *s;
}

void Shell::setBarGeometry(const BarGeometry& g) {
    if (g.position == m_bar.position && g.thickness == m_bar.thickness && g.reserved == m_bar.reserved) return;
    m_bar = g;
    Config::write("taskbar-geometry.json", QJsonObject{{"position", g.position}, {"thickness", g.thickness}});
    emit barGeometryChanged();
}
