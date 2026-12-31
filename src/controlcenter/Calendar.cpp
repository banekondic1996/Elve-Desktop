#include "Modules.h"
#include "core/Popup.h"
#include "core/Theme.h"
#include <QDate>
#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

class Calendar : public Popup {
public:
    Calendar() {
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(20, 20, 20, 18);
        v->setSpacing(10);
        m_time = new QLabel;
        m_date = new QLabel;
        auto* banner = new QWidget;           // the old red clock banner
        banner->setAttribute(Qt::WA_StyledBackground);
        banner->setObjectName("banner");
        banner->setStyleSheet("#banner { background: #c34545; border-radius: 14px; } QLabel { color: black; font-size: 15px; }");
        banner->setFixedHeight(50);
        auto* lines = new QVBoxLayout(banner);
        lines->setContentsMargins(0, 6, 0, 6);
        lines->setSpacing(0);
        for (QLabel* l : {m_time, m_date}) { l->setAlignment(Qt::AlignCenter); lines->addWidget(l); }
        v->addWidget(banner);

        auto* box = new QWidget;              // month steppers left, year steppers right
        box->setAttribute(Qt::WA_StyledBackground);
        box->setObjectName("head");
        box->setStyleSheet("#head { background: rgba(24,24,28,209); border-radius: 14px; }"
                           "QToolButton, QPushButton { border: none; background: transparent; color: white; font-weight: 700; }"
                           "QPushButton { font-size: 16px; }");
        box->setFixedHeight(80);
        auto* head = new QHBoxLayout(box);
        head->setContentsMargins(14, 8, 14, 8);
        auto steppers = [this, head](int months, const QString& what) {
            auto* column = new QVBoxLayout;
            for (int dir : {-1, 1}) {
                auto* b = new QToolButton;
                b->setText(dir < 0 ? "˄" : "˅");
                b->setToolTip((dir < 0 ? "Previous " : "Next ") + what);
                connect(b, &QToolButton::clicked, this, [this, months, dir] { m_shown = m_shown.addMonths(dir * months); fill(); });
                column->addWidget(b);
            }
            head->addLayout(column);
        };
        steppers(1, "month");
        m_month = new QPushButton;
        m_year = new QPushButton;
        head->addStretch();
        head->addWidget(m_month);
        head->addSpacing(14);
        head->addWidget(m_year);
        head->addStretch();
        steppers(12, "year");
        v->addWidget(box);

        m_pages = new QStackedWidget;
        v->addWidget(m_pages, 1);
        auto* days = new QWidget;
        auto* grid = new QGridLayout(days);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(2);
        const char* names[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        for (int c = 0; c < 7; ++c) {
            auto* l = new QLabel(names[c]);
            l->setAlignment(Qt::AlignCenter);
            grid->addWidget(l, 0, c);
        }
        for (int i = 0; i < 42; ++i) {
            auto* l = new QLabel;
            l->setAlignment(Qt::AlignCenter);
            l->setFixedSize(36, 30);
            l->setAttribute(Qt::WA_Hover);
            grid->addWidget(l, 1 + i / 7, i % 7);
            m_days << l;
        }
        m_pages->addWidget(days);
        auto* months = new QWidget;
        auto* monthGrid = new QGridLayout(months);
        for (int m = 1; m <= 12; ++m) {
            auto* b = new QPushButton(QLocale(QLocale::English).monthName(m));
            connect(b, &QPushButton::clicked, this, [this, m] {
                m_shown = QDate(m_shown.year(), m, 1);
                m_pages->setCurrentIndex(0);
                fill();
            });
            monthGrid->addWidget(b, (m - 1) / 3, (m - 1) % 3);
        }
        m_pages->addWidget(months);
        auto* years = new QWidget;           // twelve years at a time
        auto* yearGrid = new QGridLayout(years);
        auto* earlier = new QPushButton("‹ Earlier");
        auto* later = new QPushButton("Later ›");
        yearGrid->addWidget(earlier, 0, 0);
        yearGrid->addWidget(later, 0, 2);
        for (int i = 0; i < 12; ++i) {
            auto* b = new QPushButton;
            connect(b, &QPushButton::clicked, this, [this, b] {
                m_shown = QDate(b->text().toInt(), m_shown.month(), 1);
                m_pages->setCurrentIndex(0);
                fill();
            });
            yearGrid->addWidget(b, 1 + i / 3, i % 3);
            m_years << b;
        }
        m_pages->addWidget(years);
        connect(earlier, &QPushButton::clicked, this, [this] { listYears(m_firstYear - 12); });
        connect(later, &QPushButton::clicked, this, [this] { listYears(m_firstYear + 12); });
        connect(m_month, &QPushButton::clicked, this, [this] { m_pages->setCurrentIndex(m_pages->currentIndex() == 1 ? 0 : 1); });
        connect(m_year, &QPushButton::clicked, this, [this] {
            listYears(m_shown.year() - 4);
            m_pages->setCurrentIndex(m_pages->currentIndex() == 2 ? 0 : 2);
        });

        auto* today = new QPushButton("Today");
        connect(today, &QPushButton::clicked, this, [this] { reset(); });
        today->setFixedSize(74, 36);
        today->setStyleSheet("QPushButton { border: none; border-radius: 18px; font-size: 15px; background: rgba(128,128,128,90); }"
                             "QPushButton:hover { background: rgba(128,128,128,150); }");
        v->addWidget(today, 0, Qt::AlignRight);
        connect(&m_clock, &QTimer::timeout, this, [this] { tick(); });
    }
    QSize preferredSize() const override { return {340, 451}; }
    void aboutToShow() override {       // the clock only ticks while the panel is open
        reset();
        tick();
        m_clock.start(1000);
    }
    void aboutToHide() override { m_clock.stop(); }

private:
    void reset() {
        m_shown = QDate(QDate::currentDate().year(), QDate::currentDate().month(), 1);
        m_pages->setCurrentIndex(0);
        fill();
    }
    void tick() {
        const QDateTime now = QDateTime::currentDateTime();
        m_time->setText(QLocale().toString(now.time(), "HH:mm:ss"));
        m_date->setText(QLocale(QLocale::English).toString(now.date(), "dddd, MMMM d, yyyy"));
    }
    void listYears(int first) {
        m_firstYear = first;
        for (int i = 0; i < m_years.size(); ++i) m_years[i]->setText(QString::number(first + i));
    }
    void fill() {
        m_month->setText(QLocale(QLocale::English).monthName(m_shown.month()));
        m_year->setText(QString::number(m_shown.year()));
        const int offset = m_shown.dayOfWeek() % 7;      // weeks start on Sunday
        const QDate today = QDate::currentDate();
        for (int i = 0; i < m_days.size(); ++i) {
            const int day = i - offset + 1;
            const bool valid = day >= 1 && day <= m_shown.daysInMonth();
            m_days[i]->setText(valid ? QString::number(day) : QString());
            const bool current = valid && QDate(m_shown.year(), m_shown.month(), day) == today;
            m_days[i]->setStyleSheet(current ? "QLabel { background: #b0b0b0; color: #101010; border-radius: 8px; }"
                                               "QLabel:hover { background: #d0d0d0; }"
                                     : valid ? "QLabel:hover { background: rgba(128,128,128,90); border-radius: 8px; }"
                                             : QString());
        }
    }
    QLabel *m_time, *m_date;
    QPushButton *m_month, *m_year;
    QList<QPushButton*> m_years;
    int m_firstYear = 0;
    QStackedWidget* m_pages;
    QList<QLabel*> m_days;
    QDate m_shown;
    QTimer m_clock;
};
}

namespace Modules { Popup* createCalendar() { return new Calendar; } }
