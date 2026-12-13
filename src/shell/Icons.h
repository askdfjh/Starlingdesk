#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <cmath>

namespace Icons {

inline QIcon render(int size, const QColor &color, auto &&drawFn, bool mask = false)
{
    constexpr qreal dpr = 2.0;
    QPixmap pm(int(size * dpr), int(size * dpr));
    pm.fill(Qt::transparent);
    pm.setDevicePixelRatio(dpr);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    drawFn(p, qreal(size));
    p.end();

    QIcon icon(pm);
    if (mask)
        icon.setIsMask(true);
    return icon;
}

inline QIcon navDevices(const QColor &color)
{
    return render(16, color, [](QPainter &p, qreal) {
        p.drawRoundedRect(QRectF(1.8, 2.5, 12.4, 8.6), 1.8, 1.8);
        p.drawLine(QPointF(5.5, 13.5), QPointF(10.5, 13.5));
        p.drawLine(QPointF(8.0, 11.1), QPointF(8.0, 13.5));
    });
}

inline QIcon navHost(const QColor &color)
{
    return render(16, color, [](QPainter &p, qreal) {
        QPainterPath path;
        path.moveTo(8.0, 1.8);
        path.lineTo(13.2, 4.0);
        path.lineTo(13.2, 8.2);
        path.cubicTo(13.2, 11.4, 10.6, 13.4, 8.0, 14.3);
        path.cubicTo(5.4, 13.4, 2.8, 11.4, 2.8, 8.2);
        path.lineTo(2.8, 4.0);
        path.closeSubpath();
        p.drawPath(path);
    });
}

inline QIcon navSettings(const QColor &color)
{
    return render(16, color, [](QPainter &p, qreal) {
        // 齿轮：外环 + 8 个齿 + 中心孔
        p.drawEllipse(QPointF(8.0, 8.0), 4.5, 4.5);
        for (int i = 0; i < 8; ++i) {
            p.save();
            p.translate(8.0, 8.0);
            p.rotate(i * 45.0);
            p.drawRoundedRect(QRectF(-1.1, -6.8, 2.2, 2.6), 0.9, 0.9);
            p.restore();
        }
        p.drawEllipse(QPointF(8.0, 8.0), 1.4, 1.4);
    });
}

inline QIcon refresh(const QColor &color)
{
    return render(15, color, [](QPainter &p, qreal) {
        p.drawArc(QRectF(2.5, 2.5, 10.0, 10.0), 35 * 16, 290 * 16);
        p.drawLine(QPointF(12.2, 3.0), QPointF(12.4, 6.2));
        p.drawLine(QPointF(9.4, 5.8), QPointF(12.4, 6.2));
    });
}

// macOS 菜单栏单色模板图标（双屏交叠轮廓，随浅/深壁纸自动反色）
inline QIcon trayTemplate()
{
    return render(18, Qt::black, [](QPainter &p, qreal) {
        QPen pen = p.pen();
        pen.setWidthF(1.7);
        p.setPen(pen);
        p.drawRoundedRect(QRectF(2.2, 3.8, 8.6, 6.2), 1.5, 1.5);
        p.drawRoundedRect(QRectF(7.2, 8.0, 8.6, 6.2), 1.5, 1.5);
    }, /*mask=*/true);
}

} // namespace Icons
