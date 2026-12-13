#pragma once

#include "ThemeManager.h"

#include <QAbstractButton>
#include <QPainter>
#include <QPaintEvent>

class ToggleSwitch : public QAbstractButton {
    Q_OBJECT

public:
    explicit ToggleSwitch(QWidget *parent = nullptr)
        : QAbstractButton(parent)
    {
        setCheckable(true);
        setFixedSize(36, 20);
        setCursor(Qt::PointingHandCursor);
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
                this, QOverload<>::of(&QWidget::update));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        const bool dark = ThemeManager::instance().isDark();
        QColor track;
        if (isChecked()) {
            track = dark ? QColor(QStringLiteral("#2f6bff"))
                         : QColor(QStringLiteral("#2563eb"));
        } else {
            track = dark ? QColor(QStringLiteral("#2a2f38"))
                         : QColor(QStringLiteral("#d5dae3"));
        }
        if (!isEnabled())
            track.setAlpha(110);

        p.setPen(Qt::NoPen);
        p.setBrush(track);
        p.drawRoundedRect(rect(), 10, 10);

        const int x = isChecked() ? width() - 17 : 3;
        p.setBrush(Qt::white);
        p.drawEllipse(x, 3, 14, 14);
    }
};
