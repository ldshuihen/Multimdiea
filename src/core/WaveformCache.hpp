#pragma once

#include "MediaTypes.hpp"
#include <QString>
#include <cstdint>
#include <optional>

namespace mm {

class WaveformCache {
public:
    explicit WaveformCache(QString cacheDir = {}, int64_t maxCacheBytes = 300LL * 1024 * 1024);

    [[nodiscard]] QString cacheDir() const { return m_cacheDir; }
    void setMaxCacheBytes(int64_t maxBytes);

    [[nodiscard]] std::optional<WaveformData> load(const MediaAsset& asset, int audioIndex) const;
    bool save(const MediaAsset& asset, const WaveformData& data) const;

    void enforceLruLimit() const;
    [[nodiscard]] int64_t totalCacheBytes() const;
    void clearCache() const;

private:
    [[nodiscard]] QString cacheFilePath(const QString& filePath, int audioIndex) const;

    QString m_cacheDir;
    int64_t m_maxCacheBytes;
};

} // namespace mm
