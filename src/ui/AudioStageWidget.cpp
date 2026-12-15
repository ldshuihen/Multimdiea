#include "AudioStageWidget.hpp"

#include <QHBoxLayout>
#include <QPixmap>
#include <QStringList>
#include <QVBoxLayout>
#include <algorithm>

namespace mm {

AudioStageWidget::AudioStageWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumSize(180, 80);

    auto* outerLayout = new QHBoxLayout(this);
    outerLayout->setContentsMargins(12, 8, 12, 8);
    outerLayout->addStretch(1);

    m_deckCard = new QFrame(this);
    m_deckCard->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    m_deckCard->setStyleSheet(QStringLiteral(
        "QFrame { background-color: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #141923, stop:1 #10151e); "
        "border: 1px solid #242e40; border-radius: 14px; }"));
    auto* cardLayout = new QHBoxLayout(m_deckCard);
    cardLayout->setContentsMargins(18, 14, 22, 14);
    cardLayout->setSpacing(18);

    m_coverLabel = new QLabel(m_deckCard);
    m_coverLabel->setFixedSize(128, 128);
    m_coverLabel->setAlignment(Qt::AlignCenter);
    m_coverLabel->setStyleSheet(QStringLiteral(
        "background-color: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #17253b, stop:1 #0d1522); "
        "border: 1px solid #2d4263; border-radius: 12px; color: #38bdf8; font-size: 36px; font-weight: 700;"));
    m_coverLabel->setText(QStringLiteral("♪"));
    cardLayout->addWidget(m_coverLabel);

    auto* infoCol = new QVBoxLayout();
    infoCol->setSpacing(8);
    infoCol->addStretch(1);

    m_badgeLabel = new QLabel(QStringLiteral("MASTERING AUDIO DECK"), m_deckCard);
    m_badgeLabel->setStyleSheet(QStringLiteral(
        "background-color: #0b1626; border: 1px solid #1e3a5f; border-radius: 4px; "
        "color: #38bdf8; font-size: 10px; font-weight: 700; letter-spacing: 1px; padding: 2px 8px;"));
    m_badgeLabel->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    infoCol->addWidget(m_badgeLabel);

    m_titleLabel = new QLabel(QStringLiteral("未选择音频"), m_deckCard);
    m_titleLabel->setStyleSheet(QStringLiteral("font-size: 19px; font-weight: 700; color: #f8fafc; border: none; background: transparent;"));
    m_titleLabel->setWordWrap(true);
    m_titleLabel->setMinimumWidth(60);
    m_titleLabel->setMaximumWidth(560);
    infoCol->addWidget(m_titleLabel);

    m_metaLabel = new QLabel(m_deckCard);
    m_metaLabel->setStyleSheet(QStringLiteral(
        "font-family: Consolas, monospace; font-size: 12px; color: #94a3b8; "
        "background-color: #0b0e14; border: 1px solid #1e2636; border-radius: 6px; padding: 6px 12px;"));
    m_metaLabel->setWordWrap(true);
    m_metaLabel->setMinimumWidth(40);
    m_metaLabel->setMaximumWidth(580);
    m_metaLabel->setVisible(false);
    infoCol->addWidget(m_metaLabel);

    infoCol->addStretch(1);
    cardLayout->addLayout(infoCol, 1);

    outerLayout->addWidget(m_deckCard, 8);
    outerLayout->addStretch(1);
}

void AudioStageWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateResponsiveLayout();
}

void AudioStageWidget::updateResponsiveLayout() {
    const int w = width();
    const int h = height();

    const int coverSz = std::clamp(h - 52, 48, 136);
    m_coverLabel->setFixedSize(coverSz, coverSz);
    m_coverLabel->setVisible(h >= 85 && w >= 220);

    if (m_badgeLabel) {
        m_badgeLabel->setVisible(h >= 140 && w >= 280);
    }

    m_metaLabel->setWordWrap(true);
    m_metaLabel->setMinimumWidth(40);

    if (!m_coverImage.isNull()) {
        const QPixmap scaled = QPixmap::fromImage(m_coverImage).scaled(
            m_coverLabel->size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        m_coverLabel->setPixmap(scaled);
    }
}

void AudioStageWidget::setAsset(const MediaAsset& asset, const QImage& coverArt) {
    m_titleLabel->setText(asset.fileName);
    m_coverImage = coverArt;

    QStringList metaParts;
    metaParts << QStringLiteral("时长 %1").arg(formatTimeShort(asset.durationSec));
    if (!asset.audioTracks.empty()) {
        const auto& tr = asset.audioTracks.front();
        metaParts << tr.codecName.toUpper();
        if (tr.sampleRate > 0) metaParts << QStringLiteral("%1 Hz").arg(tr.sampleRate);
        if (tr.channels > 0) metaParts << QStringLiteral("%1 ch").arg(tr.channels);
        if (tr.bitrateBps > 0) metaParts << QStringLiteral("%1 kbps").arg(tr.bitrateBps / 1000);
    }
    m_metaLabel->setText(metaParts.join(QStringLiteral(" · ")));
    m_metaLabel->setVisible(true);

    if (coverArt.isNull()) {
        m_coverLabel->setPixmap(QPixmap());
        m_coverLabel->setText(QStringLiteral("♪"));
    }
    updateResponsiveLayout();
}

void AudioStageWidget::clear() {
    m_titleLabel->setText(QStringLiteral("未选择音频"));
    m_coverImage = QImage();
    m_metaLabel->clear();
    m_metaLabel->setVisible(false);
    m_coverLabel->setPixmap(QPixmap());
    m_coverLabel->setText(QStringLiteral("♪"));
    updateResponsiveLayout();
}

} // namespace mm
