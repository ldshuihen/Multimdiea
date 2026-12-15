#pragma once

#include "MediaTypes.hpp"
#include <QImage>
#include <QObject>
#include <QString>
#include <optional>

namespace mm {

struct ProbeResult {
    bool success = false;
    QString errorMessage;
    MediaAsset asset;
    QImage coverArt;
};

class MediaProbe {
public:
    [[nodiscard]] static ProbeResult probeFile(const QString& filePath);
};

} // namespace mm
