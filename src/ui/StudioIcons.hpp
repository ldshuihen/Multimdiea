#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace mm::icons {

inline QPixmap makeCanvas(QPixmap& pm) {
    pm = QPixmap(32, 32);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    return pm;
}

template <typename DrawFn>
inline QIcon buildIcon(const QColor& normalColor, DrawFn&& draw) {
    auto render = [&](const QColor& col) {
        QPixmap pm;
        makeCanvas(pm);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        draw(p, col);
        return pm;
    };
    QIcon icon;
    icon.addPixmap(render(normalColor), QIcon::Normal);
    icon.addPixmap(render(QColor(82, 92, 110)), QIcon::Disabled);
    return icon;
}

inline QIcon play(const QColor& col = QColor(248, 250, 252)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        QPainterPath path;
        path.moveTo(4.5, 3.0);
        path.lineTo(13.0, 8.0);
        path.lineTo(4.5, 13.0);
        path.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(path);
    });
}

inline QIcon pause(const QColor& col = QColor(226, 232, 240)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(QRectF(3.8, 3.2, 3.2, 9.6), 0.9, 0.9);
        p.drawRoundedRect(QRectF(9.0, 3.2, 3.2, 9.6), 0.9, 0.9);
    });
}

inline QIcon stop(const QColor& col = QColor(226, 232, 240)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(QRectF(3.8, 3.8, 8.4, 8.4), 1.4, 1.4);
    });
}

inline QIcon skipBack(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(7.5, 4.0), QPointF(3.5, 8.0));
        p.drawLine(QPointF(3.5, 8.0), QPointF(7.5, 12.0));
        p.drawLine(QPointF(12.5, 4.0), QPointF(8.5, 8.0));
        p.drawLine(QPointF(8.5, 8.0), QPointF(12.5, 12.0));
    });
}

inline QIcon skipFwd(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(3.5, 4.0), QPointF(7.5, 8.0));
        p.drawLine(QPointF(7.5, 8.0), QPointF(3.5, 12.0));
        p.drawLine(QPointF(8.5, 4.0), QPointF(12.5, 8.0));
        p.drawLine(QPointF(12.5, 8.0), QPointF(8.5, 12.0));
    });
}

inline QIcon importFile(const QColor& col = QColor(248, 250, 252)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.5, 3.0, 11.0, 10.0), 1.8, 1.8);
        p.drawLine(QPointF(8.0, 5.2), QPointF(8.0, 10.8));
        p.drawLine(QPointF(5.2, 8.0), QPointF(10.8, 8.0));
    });
}

inline QIcon folder(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        QPainterPath path;
        path.moveTo(2.2, 4.2);
        path.lineTo(6.2, 4.2);
        path.lineTo(7.6, 5.6);
        path.lineTo(13.8, 5.6);
        path.lineTo(13.8, 12.5);
        path.lineTo(2.2, 12.5);
        path.closeSubpath();
        p.setPen(QPen(c, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    });
}

inline QIcon audioWave(const QColor& col = QColor(248, 250, 252)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.7, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(2.8, 6.5), QPointF(2.8, 9.5));
        p.drawLine(QPointF(5.5, 4.2), QPointF(5.5, 11.8));
        p.drawLine(QPointF(8.2, 2.8), QPointF(8.2, 13.2));
        p.drawLine(QPointF(10.9, 5.0), QPointF(10.9, 11.0));
        p.drawLine(QPointF(13.5, 6.8), QPointF(13.5, 9.2));
    });
}

inline QIcon aiSparkle(const QColor& col = QColor(125, 211, 252)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        QPainterPath star;
        star.moveTo(8.0, 2.0);
        star.quadTo(8.3, 7.7, 14.0, 8.0);
        star.quadTo(8.3, 8.3, 8.0, 14.0);
        star.quadTo(7.7, 8.3, 2.0, 8.0);
        star.quadTo(7.7, 7.7, 8.0, 2.0);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(star);
    });
}

inline QIcon settings(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(8.0, 8.0), 3.0, 3.0);
        p.drawEllipse(QPointF(8.0, 8.0), 5.6, 5.6);
    });
}

inline QIcon loopRegion(const QColor& col = QColor(226, 232, 240)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.8, 4.5, 10.4, 7.0), 2.5, 2.5);
        p.drawLine(QPointF(9.5, 2.8), QPointF(11.5, 4.5));
        p.drawLine(QPointF(9.5, 6.2), QPointF(11.5, 4.5));
    });
}

inline QIcon volume(const QColor& col = QColor(226, 232, 240)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        QPainterPath cone;
        cone.moveTo(2.8, 6.2);
        cone.lineTo(5.5, 6.2);
        cone.lineTo(8.8, 3.5);
        cone.lineTo(8.8, 12.5);
        cone.lineTo(5.5, 9.8);
        cone.lineTo(2.8, 9.8);
        cone.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(cone);
        p.setPen(QPen(c, 1.4, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(8.0, 5.2, 4.2, 5.6), -45 * 16, 90 * 16);
        p.drawArc(QRectF(9.2, 3.6, 5.2, 8.8), -45 * 16, 90 * 16);
    });
}

} // namespace mm::icons
