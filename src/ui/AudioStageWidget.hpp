#pragma once

#include "core/MediaTypes.hpp"
#include <QFrame>
#include <QImage>
#include <QLabel>
#include <QResizeEvent>
#include <QWidget>

namespace mm {

class AudioStageWidget : public QWidget {
    Q_OBJECT
public:
    explicit AudioStageWidget(QWidget* parent = nullptr);

    void setAsset(const MediaAsset& asset, const QImage& coverArt = {});
    void clear();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateResponsiveLayout();

    QFrame* m_deckCard = nullptr;
    QLabel* m_badgeLabel = nullptr;
    QLabel* m_coverLabel = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_metaLabel = nullptr;
    QImage m_coverImage;
};

} // namespace mm
