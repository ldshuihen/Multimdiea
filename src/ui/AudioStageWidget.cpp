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
    m_deckCard->setObjectName(QStringLiteral("audioDeckCard"));
    m_deckCard->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    auto* cardLayout = new QHBoxLayout(m_deckCard);
    cardLayout->setContentsMargins(18, 14, 22, 14);
    cardLayout->setSpacing(18);

    m_coverLabel = new QLabel(m_deckCard);
    m_coverLabel->setObjectName(QStringLiteral("audioCoverBox"));
    m_coverLabel->setFixedSize(128, 128);
    m_coverLabel->setAlignment(Qt::AlignCenter);
    m_coverLabel->setText(QStringLiteral("♪"));
    cardLayout->addWidget(m_coverLabel);

    auto* infoCol = new QVBoxLayout();
    infoCol->setSpacing(8);
    infoCol->addStretch(1);

    m_badgeLabel = new QLabel(QStringLiteral("MASTERING AUDIO DECK"), m_deckCard);
    m_badgeLabel->setObjectName(QStringLiteral("audioBadge"));
    m_badgeLabel->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    infoCol->addWidget(m_badgeLabel);

    m_titleLabel = new QLabel(QStringLiteral("未选择音频"), m_deckCard);
    m_titleLabel->setObjectName(QStringLiteral("audioTitle"));
    m_titleLabel->setWordWrap(true);
    m_titleLabel->setMinimumWidth(60);
    m_titleLabel->setMaximumWidth(560);
    infoCol->addWidget(m_titleLabel);

    m_metaLabel = new QLabel(m_deckCard);
    m_metaLabel->setObjectName(QStringLiteral("audioMeta"));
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
