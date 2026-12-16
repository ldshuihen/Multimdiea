#pragma once

#include "ThemePalette.hpp"
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QWidget>

namespace mm {

enum class ToastLevel {
    Info,
    Success,
    Warning,
    Error
};

/**
 * @brief Non-blocking studio toast notification anchored to the top-right corner of a parent window.
 */
class ToastOverlay : public QFrame {
    Q_OBJECT
public:
    explicit ToastOverlay(QWidget* parent = nullptr)
        : QFrame(parent) {
        setAttribute(Qt::WA_StyledBackground, true);
        setWindowFlags(Qt::SubWindow);
        setMaximumWidth(420);
        setMinimumWidth(220);

        auto* lay = new QHBoxLayout(this);
        lay->setContentsMargins(12, 8, 10, 8);
        lay->setSpacing(10);

        m_accentBar = new QFrame(this);
        m_accentBar->setFixedWidth(4);
        m_accentBar->setMinimumHeight(18);
        lay->addWidget(m_accentBar);

        m_label = new QLabel(this);
        m_label->setWordWrap(true);
        m_label->setStyleSheet(QStringLiteral("background: transparent; border: none; color: #f8fafc; font-size: 12px; font-weight: 500;"));
        lay->addWidget(m_label, 1);

        m_btnClose = new QPushButton(QStringLiteral("×"), this);
        m_btnClose->setFixedSize(20, 20);
        connect(m_btnClose, &QPushButton::clicked, this, &QWidget::hide);
        lay->addWidget(m_btnClose, 0, Qt::AlignTop);

        m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this, &QWidget::hide);
        hide();
    }

    void showToast(const QString& message, ToastLevel level = ToastLevel::Info, int durationMs = 3600) {
        if (message.trimmed().isEmpty()) return;
        const bool light = mm::theme::isLight();
        QString accent = light ? QStringLiteral("#0284c7") : QStringLiteral("#38bdf8");
        QString border = light ? QStringLiteral("#7dd3fc") : QStringLiteral("#0284c7");
        switch (level) {
        case ToastLevel::Success:
            accent = light ? QStringLiteral("#0d9488") : QStringLiteral("#2dd4bf");
            border = light ? QStringLiteral("#5eead4") : QStringLiteral("#0f766e");
            break;
        case ToastLevel::Warning:
            accent = light ? QStringLiteral("#d97706") : QStringLiteral("#fbbf24");
            border = light ? QStringLiteral("#fcd34d") : QStringLiteral("#b45309");
            break;
        case ToastLevel::Error:
            accent = light ? QStringLiteral("#dc2626") : QStringLiteral("#f87171");
            border = light ? QStringLiteral("#fca5a5") : QStringLiteral("#b91c1c");
            break;
        case ToastLevel::Info:
        default:
            break;
        }
        const QString bg = light ? QStringLiteral("rgba(255, 255, 255, 248)")
                                 : QStringLiteral("rgba(15, 23, 42, 242)");
        const QString fg = light ? QStringLiteral("#0f172a") : QStringLiteral("#f8fafc");
        const QString closeCol = light ? QStringLiteral("#64748b") : QStringLiteral("#94a3b8");
        setStyleSheet(QStringLiteral(
            "ToastOverlay { background-color: %1; border: 1px solid %2; border-radius: 8px; }")
                          .arg(bg, border));
        m_label->setStyleSheet(QStringLiteral(
            "background: transparent; border: none; color: %1; font-size: 12px; font-weight: 600;").arg(fg));
        if (m_btnClose) {
            m_btnClose->setStyleSheet(QStringLiteral(
                "QPushButton { background: transparent; border: none; color: %1; font-size: 14px; font-weight: 700; padding: 0; }"
                "QPushButton:hover { color: %2; }").arg(closeCol, fg));
        }
        m_accentBar->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 2px; border: none;").arg(accent));
        m_label->setText(message);
        adjustSize();
        reposition();
        show();
        raise();
        m_timer.start(std::max(1200, durationMs));
    }

    void reposition() {
        if (!parentWidget()) return;
        const int marginRight = 18;
        const int marginTop = 58;
        const QSize sz = sizeHint();
        const int w = std::clamp(sz.width(), 220, std::min(420, std::max(220, parentWidget()->width() - 36)));
        resize(w, heightForWidth(w) > 0 ? std::max(38, heightForWidth(w)) : std::max(38, sz.height()));
        move(std::max(8, parentWidget()->width() - width() - marginRight), marginTop);
    }

    [[nodiscard]] QString currentMessage() const { return m_label ? m_label->text() : QString(); }

private:
    QFrame* m_accentBar = nullptr;
    QLabel* m_label = nullptr;
    QPushButton* m_btnClose = nullptr;
    QTimer m_timer;
};

} // namespace mm
