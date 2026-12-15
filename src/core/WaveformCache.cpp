#include "WaveformCache.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
#include <cstring>

namespace mm {

namespace {
constexpr uint32_t kPeakMagic = 0x4B504D4Du; // "MMPK"
constexpr uint32_t kPeakVersion = 2;        // v2: Stereo PeakSample (L/R min/max/rms)

#pragma pack(push, 1)
struct PeakFileHeader {
    uint32_t magic = kPeakMagic;
    uint32_t version = kPeakVersion;
    int64_t sourceSize = 0;
    int64_t sourceMtimeMs = 0;
    int32_t peaksPerSecond = 100;
    int32_t audioIndex = 0;
    int32_t channels = 2;
    uint64_t sampleCount = 0;
};
#pragma pack(pop)
} // namespace

WaveformCache::WaveformCache(QString cacheDir, int64_t maxCacheBytes)
    : m_cacheDir(std::move(cacheDir)), m_maxCacheBytes(maxCacheBytes) {
    if (m_cacheDir.isEmpty()) {
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        m_cacheDir = QDir(appData).filePath(QStringLiteral("waveform_cache"));
    }
    QDir().mkpath(m_cacheDir);
}

void WaveformCache::setMaxCacheBytes(int64_t maxBytes) {
    m_maxCacheBytes = std::max<int64_t>(50LL * 1024 * 1024, maxBytes);
}

QString WaveformCache::cacheFilePath(const QString& filePath, int audioIndex) const {
    const QString key = QStringLiteral("%1|track=%2").arg(QDir::cleanPath(filePath)).arg(audioIndex);
    const QByteArray hash = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(m_cacheDir).filePath(QString::fromLatin1(hash) + QStringLiteral(".peaks"));
}

std::optional<WaveformData> WaveformCache::load(const MediaAsset& asset, int audioIndex) const {
    const QString path = cacheFilePath(asset.filePath, audioIndex);
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }

    PeakFileHeader header{};
    if (file.read(reinterpret_cast<char*>(&header), sizeof(header)) != sizeof(header)) {
        return std::nullopt;
    }

    if (header.magic != kPeakMagic || header.version != kPeakVersion ||
        header.sourceSize != asset.fileSize || header.sourceMtimeMs != asset.mtimeMs ||
        header.audioIndex != audioIndex || header.peaksPerSecond <= 0 ||
        (header.channels != 1 && header.channels != 2)) {
        return std::nullopt;
    }

    constexpr uint64_t kMaxSamples = 24ULL * 3600ULL * 200ULL;
    if (header.sampleCount > kMaxSamples) {
        return std::nullopt;
    }

    WaveformData data;
    data.assetId = asset.id;
    data.audioIndex = audioIndex;
    data.channels = header.channels;
    data.peaksPerSecond = header.peaksPerSecond;
    data.samples.resize(static_cast<std::size_t>(header.sampleCount));

    if (header.sampleCount > 0) {
        const qint64 expectedBytes = static_cast<qint64>(header.sampleCount * sizeof(PeakSample));
        if (file.read(reinterpret_cast<char*>(data.samples.data()), expectedBytes) != expectedBytes) {
            return std::nullopt;
        }
    }

    data.isComplete = true;
    file.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
    return data;
}

bool WaveformCache::save(const MediaAsset& asset, const WaveformData& data) const {
    if (!data.isComplete) {
        return false;
    }
    QDir().mkpath(m_cacheDir);

    const QString finalPath = cacheFilePath(asset.filePath, data.audioIndex);
    const QString tempPath = finalPath + QStringLiteral(".tmp");

    QFile file(tempPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }

    PeakFileHeader header{};
    header.sourceSize = asset.fileSize;
    header.sourceMtimeMs = asset.mtimeMs;
    header.peaksPerSecond = data.peaksPerSecond;
    header.audioIndex = data.audioIndex;
    header.channels = data.channels;
    header.sampleCount = static_cast<uint64_t>(data.samples.size());

    if (file.write(reinterpret_cast<const char*>(&header), sizeof(header)) != sizeof(header)) {
        file.close();
        QFile::remove(tempPath);
        return false;
    }

    if (!data.samples.empty()) {
        const qint64 payloadBytes = static_cast<qint64>(data.samples.size() * sizeof(PeakSample));
        if (file.write(reinterpret_cast<const char*>(data.samples.data()), payloadBytes) != payloadBytes) {
            file.close();
            QFile::remove(tempPath);
            return false;
        }
    }

    file.flush();
    file.close();

    QFile::remove(finalPath);
    if (!QFile::rename(tempPath, finalPath)) {
        QFile::remove(tempPath);
        return false;
    }

    enforceLruLimit();
    return true;
}

void WaveformCache::enforceLruLimit() const {
    QDir dir(m_cacheDir);
    QFileInfoList files = dir.entryInfoList(
        {QStringLiteral("*.peaks")}, QDir::Files, QDir::Time | QDir::Reversed);

    int64_t totalBytes = 0;
    for (const QFileInfo& info : files) {
        totalBytes += info.size();
    }

    for (const QFileInfo& info : files) {
        if (totalBytes <= m_maxCacheBytes) {
            break;
        }
        const int64_t sz = info.size();
        if (QFile::remove(info.absoluteFilePath())) {
            totalBytes -= sz;
        }
    }
}

int64_t WaveformCache::totalCacheBytes() const {
    QDir dir(m_cacheDir);
    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.peaks")}, QDir::Files);
    int64_t total = 0;
    for (const QFileInfo& info : files) {
        total += info.size();
    }
    return total;
}

void WaveformCache::clearCache() const {
    QDir dir(m_cacheDir);
    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.peaks")}, QDir::Files);
    for (const QFileInfo& info : files) {
        QFile::remove(info.absoluteFilePath());
    }
}

} // namespace mm
