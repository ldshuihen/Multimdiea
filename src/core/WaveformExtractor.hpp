#pragma once

#include "MediaTypes.hpp"
#include "WaveformCache.hpp"
#include <QObject>
#include <atomic>
#include <memory>
#include <vector>

namespace mm {

class WaveformExtractor : public QObject {
    Q_OBJECT
public:
    explicit WaveformExtractor(QObject* parent = nullptr);
    ~WaveformExtractor() override;

    void setCacheLimitMb(int limitMb);
    [[nodiscard]] const WaveformCache& cache() const { return m_cache; }

    void startExtraction(const MediaAsset& asset, int audioIndex);
    void cancel();

signals:
    void cacheHit(const QString& assetId, int audioIndex, int channels, const std::vector<mm::PeakSample>& fullSamples);
    void chunkReady(const QString& assetId, int audioIndex, int channels, int offset, const std::vector<mm::PeakSample>& chunk);
    void finished(const QString& assetId, int audioIndex, bool success, const QString& errorMessage);

private:
    std::shared_ptr<std::atomic_bool> m_cancelFlag;
    WaveformCache m_cache;
};

} // namespace mm
