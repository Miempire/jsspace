#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QtGlobal>

/// 自绘标题栏按钮图标（置顶 / 最小化 / 最大化 / 还原 / 关闭）。
/// 按 2 倍像素密度矢量绘制，深浅主题切换时按传入颜色重新着色。
enum class TitleIconKind
{
    Pin,
    PinOn,
    Minimize,
    Maximize,
    Restore,
    Close
};

inline QIcon makeTitleBarIcon(TitleIconKind kind, const QColor &color)
{
    QIcon icon;
    const int sizes[] = {16, 20, 24, 32};
    for (int size : sizes) {
        QPixmap pm(size * 2, size * 2);
        pm.setDevicePixelRatio(2.0);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal s = static_cast<qreal>(size);
        QPen pen(color, qMax(1.4, s * 0.085));
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        switch (kind) {
        case TitleIconKind::Minimize:
            p.drawLine(QPointF(s * 0.24, s * 0.5), QPointF(s * 0.76, s * 0.5));
            break;
        case TitleIconKind::Maximize:
            p.drawRoundedRect(QRectF(s * 0.25, s * 0.25, s * 0.5, s * 0.5), s * 0.07, s * 0.07);
            break;
        case TitleIconKind::Restore: {
            p.drawRoundedRect(QRectF(s * 0.22, s * 0.34, s * 0.44, s * 0.44), s * 0.06, s * 0.06);
            p.drawLine(QPointF(s * 0.36, s * 0.34), QPointF(s * 0.36, s * 0.22));
            p.drawLine(QPointF(s * 0.36, s * 0.22), QPointF(s * 0.78, s * 0.22));
            p.drawLine(QPointF(s * 0.78, s * 0.22), QPointF(s * 0.78, s * 0.64));
            p.drawLine(QPointF(s * 0.78, s * 0.64), QPointF(s * 0.66, s * 0.64));
            break;
        }
        case TitleIconKind::Close:
            p.drawLine(QPointF(s * 0.27, s * 0.27), QPointF(s * 0.73, s * 0.73));
            p.drawLine(QPointF(s * 0.73, s * 0.27), QPointF(s * 0.27, s * 0.73));
            break;
        case TitleIconKind::Pin:
        case TitleIconKind::PinOn: {
            // 图钉：帽檐 + 收腰 + 底座 + 针尖；开启置顶时填充强调色。
            QPainterPath path;
            path.moveTo(s * 0.36, s * 0.16);
            path.lineTo(s * 0.64, s * 0.16);
            path.lineTo(s * 0.64, s * 0.26);
            path.lineTo(s * 0.55, s * 0.34);
            path.lineTo(s * 0.55, s * 0.50);
            path.lineTo(s * 0.70, s * 0.62);
            path.lineTo(s * 0.70, s * 0.68);
            path.lineTo(s * 0.30, s * 0.68);
            path.lineTo(s * 0.30, s * 0.62);
            path.lineTo(s * 0.45, s * 0.50);
            path.lineTo(s * 0.45, s * 0.34);
            path.lineTo(s * 0.36, s * 0.26);
            path.closeSubpath();
            if (kind == TitleIconKind::PinOn) {
                p.setBrush(color);
            }
            p.drawPath(path);
            p.drawLine(QPointF(s * 0.5, s * 0.68), QPointF(s * 0.5, s * 0.88));
            break;
        }
        }
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}
