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
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(8.0, 8.0), 2.5, 2.5);
        p.drawEllipse(QPointF(8.0, 8.0), 5.0, 5.0);
        // 8 gear teeth
        p.drawLine(QPointF(8.0, 1.6), QPointF(8.0, 3.0));
        p.drawLine(QPointF(8.0, 13.0), QPointF(8.0, 14.4));
        p.drawLine(QPointF(1.6, 8.0), QPointF(3.0, 8.0));
        p.drawLine(QPointF(13.0, 8.0), QPointF(14.4, 8.0));
        p.drawLine(QPointF(3.5, 3.5), QPointF(4.6, 4.6));
        p.drawLine(QPointF(11.4, 11.4), QPointF(12.5, 12.5));
        p.drawLine(QPointF(12.5, 3.5), QPointF(11.4, 4.6));
        p.drawLine(QPointF(4.6, 11.4), QPointF(3.5, 12.5));
    });
}

inline QIcon projectSave(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.5, 2.5, 11.0, 11.0), 1.6, 1.6);
        p.drawRect(QRectF(4.8, 2.5, 6.4, 3.8));
        p.drawRect(QRectF(4.5, 8.5, 7.0, 5.0));
    });
}

inline QIcon projectOpen(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.5, 3.2, 11.0, 9.6), 1.6, 1.6);
        p.drawLine(QPointF(2.5, 6.4), QPointF(13.5, 6.4));
        p.drawLine(QPointF(8.0, 8.0), QPointF(8.0, 11.2));
        p.drawLine(QPointF(6.4, 9.6), QPointF(9.6, 9.6));
    });
}

inline QIcon rotateCw(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(3.2, 3.2, 9.6, 9.6), 30 * 16, 285 * 16);
        p.drawLine(QPointF(12.2, 3.2), QPointF(12.6, 6.4));
        p.drawLine(QPointF(12.6, 6.4), QPointF(9.4, 6.0));
    });
}

inline QIcon camera(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(2.2, 4.6, 11.6, 8.2), 1.6, 1.6);
        p.drawLine(QPointF(5.5, 4.6), QPointF(6.6, 3.0));
        p.drawLine(QPointF(6.6, 3.0), QPointF(9.4, 3.0));
        p.drawLine(QPointF(9.4, 3.0), QPointF(10.5, 4.6));
        p.drawEllipse(QPointF(8.0, 8.7), 2.2, 2.2);
    });
}

inline QIcon pinWindow(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(5.5, 3.0), QPointF(10.5, 3.0));
        p.drawLine(QPointF(6.2, 3.0), QPointF(5.2, 8.5));
        p.drawLine(QPointF(9.8, 3.0), QPointF(10.8, 8.5));
        p.drawLine(QPointF(4.0, 8.5), QPointF(12.0, 8.5));
        p.drawLine(QPointF(8.0, 8.5), QPointF(8.0, 13.5));
    });
}

inline QIcon minimizeWin(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.8, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(3.5, 11.2), QPointF(12.5, 11.2));
    });
}

inline QIcon maximizeWin(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(3.0, 3.0, 10.0, 10.0), 1.4, 1.4);
    });
}

inline QIcon fullscreenWin(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(2.8, 6.0), QPointF(2.8, 2.8));
        p.drawLine(QPointF(2.8, 2.8), QPointF(6.0, 2.8));
        p.drawLine(QPointF(10.0, 2.8), QPointF(13.2, 2.8));
        p.drawLine(QPointF(13.2, 2.8), QPointF(13.2, 6.0));
        p.drawLine(QPointF(2.8, 10.0), QPointF(2.8, 13.2));
        p.drawLine(QPointF(2.8, 13.2), QPointF(6.0, 13.2));
        p.drawLine(QPointF(10.0, 13.2), QPointF(13.2, 13.2));
        p.drawLine(QPointF(13.2, 13.2), QPointF(13.2, 10.0));
    });
}

inline QIcon themeToggle(const QColor& col = QColor(250, 204, 21)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(8.0, 8.0), 3.2, 3.2);
        p.drawLine(QPointF(8.0, 1.8), QPointF(8.0, 3.2));
        p.drawLine(QPointF(8.0, 12.8), QPointF(8.0, 14.2));
        p.drawLine(QPointF(1.8, 8.0), QPointF(3.2, 8.0));
        p.drawLine(QPointF(12.8, 8.0), QPointF(14.2, 8.0));
        p.drawLine(QPointF(3.6, 3.6), QPointF(4.7, 4.7));
        p.drawLine(QPointF(11.3, 11.3), QPointF(12.4, 12.4));
        p.drawLine(QPointF(12.4, 3.6), QPointF(11.3, 4.7));
        p.drawLine(QPointF(4.7, 11.3), QPointF(3.6, 12.4));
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

inline QIcon mergeVideos(const QColor& col = QColor(248, 250, 252)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        // Two film/clip tiles linked into a single joined timeline
        p.drawRoundedRect(QRectF(2.0, 3.2, 5.2, 9.6), 1.3, 1.3);
        p.drawRoundedRect(QRectF(8.8, 3.2, 5.2, 9.6), 1.3, 1.3);
        p.drawLine(QPointF(6.8, 8.0), QPointF(9.2, 8.0));
    });
}

inline QIcon mergeAudios(const QColor& col = QColor(248, 250, 252)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        // Left wave cluster -> bridge -> right wave cluster
        p.drawLine(QPointF(2.2, 6.2), QPointF(2.2, 9.8));
        p.drawLine(QPointF(4.4, 3.8), QPointF(4.4, 12.2));
        p.drawLine(QPointF(6.2, 8.0), QPointF(9.8, 8.0));
        p.drawLine(QPointF(11.6, 3.8), QPointF(11.6, 12.2));
        p.drawLine(QPointF(13.8, 6.2), QPointF(13.8, 9.8));
    });
}

inline QIcon subtitles(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(1.8, 3.0, 12.4, 10.0), 2.0, 2.0);
        p.drawLine(QPointF(4.2, 8.2), QPointF(10.0, 8.2));
        p.drawLine(QPointF(11.4, 8.2), QPointF(11.8, 8.2));
        p.drawLine(QPointF(4.2, 10.5), QPointF(7.2, 10.5));
        p.drawLine(QPointF(8.8, 10.5), QPointF(11.8, 10.5));
    });
}

inline QIcon tune(const QColor& col = QColor(203, 213, 225)) {
    return buildIcon(col, [](QPainter& p, const QColor& c) {
        p.setPen(QPen(c, 1.45, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(2.2, 4.5), QPointF(13.8, 4.5));
        p.drawLine(QPointF(2.2, 8.0), QPointF(13.8, 8.0));
        p.drawLine(QPointF(2.2, 11.5), QPointF(13.8, 11.5));
        p.setBrush(c);
        p.drawEllipse(QPointF(5.5, 4.5), 1.4, 1.4);
        p.drawEllipse(QPointF(10.5, 8.0), 1.4, 1.4);
        p.drawEllipse(QPointF(6.8, 11.5), 1.4, 1.4);
    });
}

} // namespace mm::icons
