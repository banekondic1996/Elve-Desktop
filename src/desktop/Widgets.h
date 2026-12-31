#pragma once
#include "Store.h"
#include <QWidget>
#include <functional>

// Desktop widgets (clock, note, todo, calendar, system monitor, weather, icon group).
class DeskWidget : public QWidget {
    Q_OBJECT
public:
    DeskWidget(Store* store, const QString& id, QWidget* parent);
    QString id() const { return m_id; }
    int page() const { return conf()["wpage"].toInt(); }
    static QStringList types();                       // "type:Label"
    static QSize defaultSize(const QString& type);
    void appear();                                    // fade in from nothing (page switch)
signals:
    void removeRequested(const QString& id);
    void changed();                                   // moved to another page / ungrouped
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
private:
    QJsonObject conf() const;
    void setConf(const char* key, const QJsonValue& value);
    QJsonObject values() const { return conf()["data"].toObject(); }
    void setValue(const char* key, const QJsonValue& value);
    void build(class QVBoxLayout* layout);

    Store* m_store;
    QString m_id, m_type;
    QWidget* m_grip = nullptr;
    void updateChrome(bool hover);
    qreal restingOpacity() const;                     // 0.4 for an auto-fading widget left alone
    void fadeTo(qreal opacity, qreal from = -1);
    class QLabel* m_title = nullptr;
    QList<QWidget*> m_buttons;
    class QToolButton* m_gear = nullptr;
    QPoint m_press;
    bool m_dragging = false, m_resizing = false;
};
