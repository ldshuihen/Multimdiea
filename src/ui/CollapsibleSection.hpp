#pragma once

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>

namespace mm {

/**
 * @brief Clean studio inspector drawer section with collapsible body and live summary pill.
 */
class CollapsibleSection : public QFrame {
    Q_OBJECT
public:
    explicit CollapsibleSection(const QString& title, bool expanded = true, QWidget* parent = nullptr)
        : QFrame(parent), m_title(title), m_expanded(expanded) {
        setObjectName(QStringLiteral("inspectorSection"));

        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(0);

        auto* header = new QWidget(this);
        header->setObjectName(QStringLiteral("inspectorHeader"));
        header->setFixedHeight(30);
        auto* headerLay = new QHBoxLayout(header);
        headerLay->setContentsMargins(6, 2, 10, 2);
        headerLay->setSpacing(6);

        m_toggleBtn = new QPushButton(header);
        m_toggleBtn->setObjectName(QStringLiteral("inspectorToggleBtn"));
        m_toggleBtn->setFlat(true);
        m_toggleBtn->setCursor(Qt::PointingHandCursor);
        m_toggleBtn->setMinimumHeight(24);
        headerLay->addWidget(m_toggleBtn);

        m_summaryLbl = new QLabel(header);
        m_summaryLbl->setObjectName(QStringLiteral("inspectorSummary"));
        m_summaryLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_summaryLbl->setMinimumWidth(0);
        m_summaryLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        headerLay->addWidget(m_summaryLbl, 1);

        outer->addWidget(header);

        m_body = new QWidget(this);
        m_body->setObjectName(QStringLiteral("inspectorBody"));
        m_bodyLayout = new QVBoxLayout(m_body);
        m_bodyLayout->setContentsMargins(10, 8, 10, 10);
        m_bodyLayout->setSpacing(6);
        outer->addWidget(m_body);

        connect(m_toggleBtn, &QPushButton::clicked, this, [this]() {
            setExpanded(!m_expanded);
        });
        syncHeaderText();
        m_body->setVisible(m_expanded);
    }

    void setExpanded(bool expanded) {
        if (m_expanded == expanded) {
            return;
        }
        m_expanded = expanded;
        m_body->setVisible(m_expanded);
        syncHeaderText();
        emit expandedChanged(m_expanded);
    }

    [[nodiscard]] bool isExpanded() const { return m_expanded; }

    void setTitle(const QString& title) {
        m_title = title;
        syncHeaderText();
    }

    void setSummary(const QString& summary) {
        if (m_summaryLbl) {
            m_summaryLbl->setText(summary);
        }
    }

    [[nodiscard]] QWidget* bodyWidget() const { return m_body; }
    [[nodiscard]] QVBoxLayout* bodyLayout() const { return m_bodyLayout; }

signals:
    void expandedChanged(bool expanded);

private:
    void syncHeaderText() {
        if (m_toggleBtn) {
            m_toggleBtn->setText(QStringLiteral("%1 %2")
                                     .arg(m_expanded ? QStringLiteral("▾") : QStringLiteral("▸"), m_title));
        }
    }

    QString m_title;
    bool m_expanded = true;
    QPushButton* m_toggleBtn = nullptr;
    QLabel* m_summaryLbl = nullptr;
    QWidget* m_body = nullptr;
    QVBoxLayout* m_bodyLayout = nullptr;
};

} // namespace mm
