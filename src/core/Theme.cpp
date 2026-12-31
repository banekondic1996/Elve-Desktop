#include "Theme.h"
#include "Config.h"
#include <QApplication>

static QString css(const QColor& c) {
    return QString("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}

Theme& Theme::instance() {
    static Theme* t = new Theme;
    return *t;
}

Theme::Theme() {
    const QJsonObject o = Config::readObject("theme.json");
    if (QColor c(o.value("surfaceColor").toString()); c.isValid()) m_surface = c;
    m_alpha = qBound(0.0, o.value("surfaceAlpha").toDouble(0.8), 0.99);
    m_dark = o.value("dark").toBool(true);
    m_roundness = qBound(0, o.value("roundness").toInt(100), 100);
    m_iconAlpha = qBound(-1, o.value("iconAlpha").toInt(-1), 100);
    const QJsonObject acc = Config::readObject("accent-color.json");
    if (QColor c(acc.value("accentColor").toString()); c.isValid()) m_accent = c;
    apply();
}

void Theme::save() {
    Config::write("theme.json", QJsonObject{{"surfaceColor", m_surface.name()},
                                            {"surfaceAlpha", m_alpha}, {"dark", m_dark}, {"roundness", m_roundness}, {"iconAlpha", m_iconAlpha}});
}

void Theme::apply() {
    if (qApp) qApp->setStyleSheet(styleSheet());
}

QColor Theme::pillColor() const {
    QColor c = m_dark ? QColor(87, 87, 87) : QColor(138, 138, 138);
    c.setAlphaF(m_iconAlpha >= 0 ? m_iconAlpha / 100.0 : m_dark ? m_alpha : 0.92);
    return c;
}
QColor Theme::panelColor() const {
    QColor c = m_dark ? m_surface : QColor(Qt::white);
    c.setAlphaF(m_alpha);
    return c;
}
QColor Theme::solidColor() const {
    return m_dark ? QColor(28, 28, 32, 247) : QColor(250, 250, 252, 247);
}
QColor Theme::textColor() const { return m_dark ? QColor(Qt::white) : QColor("#202124"); }
QColor Theme::dimTextColor() const { return m_dark ? QColor(255, 255, 255, 140) : QColor("#666a73"); }
QColor Theme::hoverColor() const { return m_dark ? QColor(255, 255, 255, 30) : QColor(0, 0, 0, 20); }
QColor Theme::cardColor() const { return m_dark ? QColor(255, 255, 255, 18) : QColor(0, 0, 0, 14); }
QColor Theme::borderColor() const { return m_dark ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 33); }

void Theme::setSurface(const QColor& c) { if (c.isValid() && c != m_surface) { m_surface = c; save(); apply(); emit changed(); } }
void Theme::setAlpha(double a) { a = qBound(0.0, a, 0.99); if (a != m_alpha) { m_alpha = a; save(); apply(); emit changed(); } }
void Theme::setDark(bool d) { if (d != m_dark) { m_dark = d; save(); apply(); emit changed(); } }
void Theme::setIconAlpha(int a) { a = qBound(0, a, 100); if (a != m_iconAlpha) { m_iconAlpha = a; save(); emit changed(); } }
void Theme::setRoundness(int r) { r = qBound(0, r, 100); if (r != m_roundness) { m_roundness = r; save(); emit changed(); } }
void Theme::setAccent(const QColor& c) {
    if (!c.isValid() || c == m_accent) return;
    m_accent = c;
    Config::write("accent-color.json", QJsonObject{{"accentColor", c.name()}});
    apply();
    emit changed();
}

QString Theme::styleSheet() const {
    const QString text = css(textColor()), dim = css(dimTextColor()), hover = css(hoverColor()),
                  card = css(cardColor()), border = css(borderColor()), solid = css(solidColor()),
                  accent = m_accent.name();
    return QString(
        "QWidget { color: %1; font-size: 13px; }"
        "QDialog { background: %6; }"          // message boxes and prompts: light text needs our background
        // Fusion draws a pale tick on a pale box here, so ticked options looked off.
        "QDialog QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid %2; border-radius: 5px; background: transparent; }"
        "QDialog QCheckBox::indicator:checked { image: url(:/assets/check.svg); background: %7; border-color: %7; }"
        "QToolTip { background: %6; color: %1; border: 1px solid %5; border-radius: 6px; padding: 4px 8px; }"
        "QMenu { background: %6; border: 1px solid %5; border-radius: 8px; padding: 4px 0; }"
        "QMenu::item { padding: 8px 30px 8px 14px; background: transparent; }"
        "QMenu[checks=\"true\"]::item { padding-left: 40px; }"     // only menus with check marks need the gutter
        "QMenu::indicator { width: 16px; height: 16px; left: 14px; }"
        "QMenu::indicator:unchecked { image: none; border: 1px solid %2; border-radius: 5px; width: 14px; height: 14px; }"
        "QMenu::indicator:checked { image: url(:/assets/check.svg); background: %7; border: 1px solid %7; border-radius: 5px; width: 14px; height: 14px; }"
        "QMenu::item:selected { background: %3; }"
        "QMenu::separator { height: 1px; background: %5; margin: 3px 0; }"
        "QLineEdit, QSpinBox, QComboBox, QPlainTextEdit { background: %4; border: 1px solid %5; border-radius: 8px; padding: 6px 9px; selection-background-color: %7; }"
        "QLineEdit:focus { border-color: %7; }"
        "QComboBox QAbstractItemView { background: %6; border: 1px solid %5; selection-background-color: %3; }"
        "QPushButton { background: %4; border: 1px solid %5; border-radius: 8px; padding: 6px 14px; }"
        "QPushButton:hover { background: %3; }"
        "QPushButton:checked { background: %7; color: white; }"
        "QSlider::groove:horizontal { height: 5px; background: %5; border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: %7; border-radius: 2px; }"
        "QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: white; }"
        "QScrollArea, QListView, QTreeView, QTableView { background: transparent; border: none; outline: none; }"
        "QListView::item:hover, QTreeView::item:hover { background: %3; }"
        "QListView::item:selected, QTreeView::item:selected, QTableView::item:selected { background: %3; color: %1; }"
        "QHeaderView { background: transparent; border: none; }"
        "QHeaderView::section { background: transparent; color: %2; border: none; border-bottom: 1px solid %5; padding: 5px; }"
        "QScrollBar:vertical { width: 8px; background: transparent; margin: 0; }"
        "QScrollBar:horizontal { height: 8px; background: transparent; margin: 0; }"
        "QScrollBar::handle { background: %5; border-radius: 4px; min-height: 24px; min-width: 24px; }"
        "QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }"
        "QScrollBar::add-page, QScrollBar::sub-page { background: none; }"
        "QTabBar::tab { background: transparent; padding: 7px 10px; color: %2; border-bottom: 2px solid transparent; }"
        "QTabBar::tab:selected { color: %1; border-bottom-color: %7; }"
        "QTabWidget::pane { border: none; }"
    ).arg(text, dim, hover, card, border, solid, accent);
}
