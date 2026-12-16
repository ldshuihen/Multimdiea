#pragma once

#include "ThemePalette.hpp"
#include <QEnterEvent>
#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSplitter>
#include <QSplitterHandle>
#include <algorithm>

namespace mm {

class StudioSplitterHandle : public QSplitterHandle {
    Q_OBJECT
public:
    StudioSplitterHandle(Qt::Orientation orientation, QSplitter* parent)
        : QSplitterHandle(orientation, parent) {
        setMouseTracking(true);
        setToolTip(orientation == Qt::Horizontal
                       ? QStringLiteral("左右拖动调整面板宽度（双击恢复默认比例）")
                       : QStringLiteral("上下拖动调整界面高度（双击恢复默认比例）"));
    }

signals:
    void handleDoubleClicked();

protected:
    void enterEvent(QEnterEvent* event) override {
        m_hovered = true;
        update();
        QSplitterHandle::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        m_hovered = false;
        update();
        QSplitterHandle::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            m_pressed = true;
            update();
        }
        QSplitterHandle::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            m_pressed = false;
            update();
        }
        QSplitterHandle::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            emit handleDoubleClicked();
            event->accept();
            return;
        }
        QSplitterHandle::mouseDoubleClickEvent(event);
    }

    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QRect r = rect();
        const bool active = m_hovered || m_pressed;
        const bool light = mm::theme::isLight();
        if (light) {
            p.fillRect(r, active ? QColor(224, 242, 254) : QColor(238, 242, 247));
        } else {
            p.fillRect(r, active ? QColor(14, 24, 38) : QColor(13, 17, 23));
        }

        if (active) {
            const QColor lineCol = light
                                       ? (m_pressed ? QColor(2, 132, 199, 210) : QColor(2, 132, 199, 120))
                                       : (m_pressed ? QColor(56, 189, 248, 220) : QColor(56, 189, 248, 120));
            p.setPen(QPen(lineCol, 1.0));
            if (orientation() == Qt::Horizontal) {
                const int cx = r.width() / 2;
                p.drawLine(cx, 2, cx, r.height() - 2);
            } else {
                const int cy = r.height() / 2;
                p.drawLine(2, cy, r.width() - 2, cy);
            }
        }

        p.setPen(Qt::NoPen);
        const QColor pillCol = light
                                   ? (active ? QColor(2, 132, 199) : QColor(180, 192, 208))
                                   : (active ? QColor(56, 189, 248) : QColor(62, 74, 96));
        p.setBrush(pillCol);
        if (orientation() == Qt::Horizontal) {
            const qreal pillW = active ? 3.5 : 3.0;
            const qreal pillH = std::min<qreal>(38.0, std::max<qreal>(14.0, r.height() * 0.25));
            p.drawRoundedRect(
                QRectF((r.width() - pillW) * 0.5, (r.height() - pillH) * 0.5, pillW, pillH),
                1.5, 1.5);
        } else {
            const qreal pillW = std::min<qreal>(46.0, std::max<qreal>(18.0, r.width() * 0.20));
            const qreal pillH = active ? 3.5 : 3.0;
            p.drawRoundedRect(
                QRectF((r.width() - pillW) * 0.5, (r.height() - pillH) * 0.5, pillW, pillH),
                1.5, 1.5);
        }
    }

private:
    bool m_hovered = false;
    bool m_pressed = false;
};

class StudioSplitter : public QSplitter {
    Q_OBJECT
public:
    explicit StudioSplitter(Qt::Orientation orientation, QWidget* parent = nullptr)
        : QSplitter(orientation, parent) {
        setHandleWidth(7);
        setOpaqueResize(true);
        setChildrenCollapsible(false);
    }

signals:
    void handleDoubleClicked();

protected:
    QSplitterHandle* createHandle() override {
        auto* h = new StudioSplitterHandle(orientation(), this);
        connect(h, &StudioSplitterHandle::handleDoubleClicked,
                this, &StudioSplitter::handleDoubleClicked);
        return h;
    }
};

} // namespace mm
