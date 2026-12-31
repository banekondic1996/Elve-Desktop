#pragma once
#include <QColor>
#include <QObject>
#include <QString>

// Colours shared by bar, popups, menus. Persisted in ~/.config/elve/theme.json.
class Theme : public QObject {
    Q_OBJECT
public:
    static Theme& instance();

    QColor surface() const { return m_surface; }          // opaque base colour chosen by the user
    double alpha() const { return m_alpha; }              // 0..0.99
    bool dark() const { return m_dark; }
    int roundness() const { return m_roundness; }         // bar buttons and pills, 0 square .. 100 round
    void setRoundness(int percent);
    int iconAlpha() const { return qRound(pillColor().alphaF() * 100); }   // background behind bar icons
    void setIconAlpha(int percent);
    QColor accent() const { return m_accent; }            // desktop accent colour (default red)

    QColor pillColor() const;      // round buttons and pills on the bar
    QColor panelColor() const;     // background of bar and panels (surface+alpha, white in light mode)
    QColor solidColor() const;     // nearly opaque variant for context menus / dialogs
    QColor textColor() const;
    QColor dimTextColor() const;
    QColor hoverColor() const;     // translucent hover fill
    QColor cardColor() const;      // translucent card/button fill
    QColor borderColor() const;

    void setSurface(const QColor& c);
    void setAlpha(double a);
    void setDark(bool dark);
    void setAccent(const QColor& c);

    // Application wide style sheet (menus, inputs, sliders, scrollbars, buttons, lists).
    QString styleSheet() const;

signals:
    void changed();

private:
    Theme();
    void save();
    void apply();
    QColor m_surface{"#050505"};
    QColor m_accent{"#e53935"};
    double m_alpha = 0.8;
    bool m_dark = true;
    int m_roundness = 100;
    int m_iconAlpha = -1;          // -1: follow the panel transparency
};
