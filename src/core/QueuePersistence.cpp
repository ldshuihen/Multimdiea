#include "QueuePersistence.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace mm {

namespace {
QJsonObject serializePreset(const TranscodePreset& p) {
    QJsonObject obj;
    obj[QStringLiteral("exportMode")] = static_cast<int>(p.exportMode);
    obj[QStringLiteral("format")] = static_cast<int>(p.format);
    obj[QStringLiteral("audioIndex")] = p.audioIndex;
    if (p.bitrateKbps.has_value()) obj[QStringLiteral("bitrateKbps")] = *p.bitrateKbps;
    if (p.sampleRate.has_value()) obj[QStringLiteral("sampleRate")] = *p.sampleRate;
    if (p.channels.has_value()) obj[QStringLiteral("channels")] = *p.channels;
    obj[QStringLiteral("wavBitDepth")] = p.wavBitDepth;
    obj[QStringLiteral("normalizeLoudness")] = p.normalizeLoudness;
    obj[QStringLiteral("twoPassLoudnorm")] = p.twoPassLoudnorm;
    obj[QStringLiteral("loudnessStandard")] = static_cast<int>(p.loudnessStandard);
    obj[QStringLiteral("denoiseAudio")] = p.denoiseAudio;
    obj[QStringLiteral("highpassEnabled")] = p.highpassEnabled;
    obj[QStringLiteral("volumeDb")] = p.volumeDb;
    obj[QStringLiteral("eqLowDb")] = p.eqLowDb;
    obj[QStringLiteral("eqMidDb")] = p.eqMidDb;
    obj[QStringLiteral("eqHighDb")] = p.eqHighDb;
    obj[QStringLiteral("tempo")] = p.tempo;
    obj[QStringLiteral("fadeInSec")] = p.fadeInSec;
    obj[QStringLiteral("fadeOutSec")] = p.fadeOutSec;
    obj[QStringLiteral("externalAudioPath")] = p.externalAudioPath;
    obj[QStringLiteral("muxMode")] = static_cast<int>(p.muxMode);
    obj[QStringLiteral("subtitleFilePath")] = p.subtitleFilePath;
    QJsonObject subStyle;
    subStyle[QStringLiteral("fontName")] = p.subtitleStyle.fontName;
    subStyle[QStringLiteral("fontSize")] = p.subtitleStyle.fontSize;
    subStyle[QStringLiteral("primaryColorHex")] = p.subtitleStyle.primaryColorHex;
    subStyle[QStringLiteral("secondaryColorHex")] = p.subtitleStyle.secondaryColorHex;
    subStyle[QStringLiteral("outlineColorHex")] = p.subtitleStyle.outlineColorHex;
    subStyle[QStringLiteral("backgroundEnabled")] = p.subtitleStyle.backgroundEnabled;
    subStyle[QStringLiteral("backgroundColorHex")] = p.subtitleStyle.backgroundColorHex;
    subStyle[QStringLiteral("backgroundOpacityPct")] = std::clamp(p.subtitleStyle.backgroundOpacityPct, 0, 100);
    subStyle[QStringLiteral("outlineWidth")] = p.subtitleStyle.outlineWidth;
    subStyle[QStringLiteral("shadowDepth")] = p.subtitleStyle.shadowDepth;
    subStyle[QStringLiteral("marginV")] = p.subtitleStyle.marginV;
    subStyle[QStringLiteral("alignment")] = clampSubtitleAlignment(p.subtitleStyle.alignment);
    subStyle[QStringLiteral("applyBilingualSecondaryColor")] = p.subtitleStyle.applyBilingualSecondaryColor;
    obj[QStringLiteral("subtitleStyle")] = subStyle;
    obj[QStringLiteral("videoQuality")] = static_cast<int>(p.videoQuality);
    obj[QStringLiteral("videoEncoder")] = static_cast<int>(p.videoEncoder);
    obj[QStringLiteral("sourceAudioCodec")] = p.sourceAudioCodec;
    obj[QStringLiteral("targetVideoWidth")] = p.targetVideoWidth;
    obj[QStringLiteral("targetVideoHeight")] = p.targetVideoHeight;
    obj[QStringLiteral("targetVideoFps")] = p.targetVideoFps;
    obj[QStringLiteral("videoRotateDegrees")] = p.videoRotateDegrees;
    obj[QStringLiteral("watermarkImagePath")] = p.watermarkImagePath;
    obj[QStringLiteral("watermarkCorner")] = p.watermarkCorner;
    obj[QStringLiteral("watermarkOpacity")] = p.watermarkOpacity;
    obj[QStringLiteral("softSubPreferMkv")] = p.softSubPreferMkv;
    obj[QStringLiteral("outputDir")] = p.outputDir;
    obj[QStringLiteral("conflictStrategy")] = static_cast<int>(p.conflictStrategy);

    QJsonArray segArr;
    for (const auto& s : p.keepSegments) {
        QJsonObject sObj;
        sObj[QStringLiteral("label")] = s.label;
        sObj[QStringLiteral("startSec")] = s.startSec;
        sObj[QStringLiteral("endSec")] = s.endSec;
        sObj[QStringLiteral("muted")] = s.muted;
        segArr.append(sObj);
    }
    obj[QStringLiteral("keepSegments")] = segArr;
    obj[QStringLiteral("segmentCrossfadeSec")] = p.segmentCrossfadeSec;

    QJsonArray spliceArr;
    for (const auto& sp : p.spliceSources) {
        QJsonObject spObj;
        spObj[QStringLiteral("filePath")] = sp.filePath;
        spObj[QStringLiteral("displayName")] = sp.displayName;
        spObj[QStringLiteral("audioIndex")] = sp.audioIndex;
        spObj[QStringLiteral("durationSec")] = sp.durationSec;
        spObj[QStringLiteral("hasVideo")] = sp.hasVideo;
        spObj[QStringLiteral("hasAudio")] = sp.hasAudio;
        spObj[QStringLiteral("videoWidth")] = sp.videoWidth;
        spObj[QStringLiteral("videoHeight")] = sp.videoHeight;
        spObj[QStringLiteral("videoFps")] = sp.videoFps;
        spliceArr.append(spObj);
    }
    obj[QStringLiteral("spliceSources")] = spliceArr;

    QJsonObject meta;
    meta[QStringLiteral("title")] = p.metadata.title;
    meta[QStringLiteral("artist")] = p.metadata.artist;
    meta[QStringLiteral("album")] = p.metadata.album;
    meta[QStringLiteral("coverImagePath")] = p.metadata.coverImagePath;
    obj[QStringLiteral("metadata")] = meta;

    QJsonObject clip;
    clip[QStringLiteral("enabled")] = p.clip.enabled;
    clip[QStringLiteral("startSec")] = p.clip.startSec;
    clip[QStringLiteral("endSec")] = p.clip.endSec;
    obj[QStringLiteral("clip")] = clip;

    return obj;
}

TranscodePreset deserializePreset(const QJsonObject& obj) {
    TranscodePreset p;
    p.exportMode = static_cast<ExportMode>(
        std::clamp(obj[QStringLiteral("exportMode")].toInt(0), 0, 11));
    p.format = static_cast<AudioOutputFormat>(obj[QStringLiteral("format")].toInt(0));
    p.audioIndex = obj[QStringLiteral("audioIndex")].toInt(0);
    if (obj.contains(QStringLiteral("bitrateKbps"))) p.bitrateKbps = obj[QStringLiteral("bitrateKbps")].toInt();
    else p.bitrateKbps.reset();
    if (obj.contains(QStringLiteral("sampleRate"))) p.sampleRate = obj[QStringLiteral("sampleRate")].toInt();
    if (obj.contains(QStringLiteral("channels"))) p.channels = obj[QStringLiteral("channels")].toInt();
    p.wavBitDepth = obj[QStringLiteral("wavBitDepth")].toInt(16);
    p.normalizeLoudness = obj[QStringLiteral("normalizeLoudness")].toBool(false);
    p.twoPassLoudnorm = obj[QStringLiteral("twoPassLoudnorm")].toBool(true);
    p.loudnessStandard = static_cast<LoudnessStandard>(
        std::clamp(obj[QStringLiteral("loudnessStandard")].toInt(0), 0, 2));
    p.denoiseAudio = obj[QStringLiteral("denoiseAudio")].toBool(false);
    p.highpassEnabled = obj[QStringLiteral("highpassEnabled")].toBool(false);
    p.volumeDb = obj[QStringLiteral("volumeDb")].toDouble(0.0);
    p.eqLowDb = obj[QStringLiteral("eqLowDb")].toDouble(0.0);
    p.eqMidDb = obj[QStringLiteral("eqMidDb")].toDouble(0.0);
    p.eqHighDb = obj[QStringLiteral("eqHighDb")].toDouble(0.0);
    p.tempo = obj[QStringLiteral("tempo")].toDouble(1.0);
    p.fadeInSec = obj[QStringLiteral("fadeInSec")].toDouble(0.0);
    p.fadeOutSec = obj[QStringLiteral("fadeOutSec")].toDouble(0.0);
    p.externalAudioPath = obj[QStringLiteral("externalAudioPath")].toString();
    p.muxMode = static_cast<MuxAudioMode>(obj[QStringLiteral("muxMode")].toInt(0));
    p.subtitleFilePath = obj[QStringLiteral("subtitleFilePath")].toString();
    if (obj.contains(QStringLiteral("subtitleStyle")) && obj[QStringLiteral("subtitleStyle")].isObject()) {
        const QJsonObject bs = obj[QStringLiteral("subtitleStyle")].toObject();
        const QString fn = bs[QStringLiteral("fontName")].toString();
        if (!fn.isEmpty()) p.subtitleStyle.fontName = fn;
        p.subtitleStyle.fontSize = std::clamp(bs[QStringLiteral("fontSize")].toInt(22), 10, 72);
        p.subtitleStyle.primaryColorHex = normalizeHexRgb(bs[QStringLiteral("primaryColorHex")].toString(), QStringLiteral("#FFFFFF"));
        p.subtitleStyle.secondaryColorHex = normalizeHexRgb(bs[QStringLiteral("secondaryColorHex")].toString(), QStringLiteral("#FACC15"));
        p.subtitleStyle.outlineColorHex = normalizeHexRgb(bs[QStringLiteral("outlineColorHex")].toString(), QStringLiteral("#000000"));
        p.subtitleStyle.backgroundEnabled = bs[QStringLiteral("backgroundEnabled")].toBool(false);
        p.subtitleStyle.backgroundColorHex = normalizeHexRgb(bs[QStringLiteral("backgroundColorHex")].toString(), QStringLiteral("#0F172A"));
        p.subtitleStyle.backgroundOpacityPct = std::clamp(bs[QStringLiteral("backgroundOpacityPct")].toInt(70), 0, 100);
        p.subtitleStyle.outlineWidth = std::clamp(bs[QStringLiteral("outlineWidth")].toDouble(2.0), 0.0, 6.0);
        p.subtitleStyle.shadowDepth = std::clamp(bs[QStringLiteral("shadowDepth")].toDouble(1.0), 0.0, 6.0);
        p.subtitleStyle.marginV = std::clamp(bs[QStringLiteral("marginV")].toInt(28), 0, 240);
        p.subtitleStyle.alignment = clampSubtitleAlignment(bs[QStringLiteral("alignment")].toInt(2));
        p.subtitleStyle.applyBilingualSecondaryColor = bs[QStringLiteral("applyBilingualSecondaryColor")].toBool(true);
    }
    p.videoQuality = static_cast<VideoQualityPreset>(
        std::clamp(obj[QStringLiteral("videoQuality")].toInt(1), 0, 2));
    p.videoEncoder = static_cast<VideoEncoderBackend>(
        std::clamp(obj[QStringLiteral("videoEncoder")].toInt(0), 0, 8));
    p.sourceAudioCodec = obj[QStringLiteral("sourceAudioCodec")].toString();
    p.targetVideoWidth = std::clamp(obj[QStringLiteral("targetVideoWidth")].toInt(0), 0, 7680);
    p.targetVideoHeight = std::clamp(obj[QStringLiteral("targetVideoHeight")].toInt(0), 0, 7680);
    p.targetVideoFps = std::clamp(obj[QStringLiteral("targetVideoFps")].toInt(0), 0, 240);
    p.videoRotateDegrees = ((obj[QStringLiteral("videoRotateDegrees")].toInt(0) % 360) + 360) % 360;
    p.watermarkImagePath = obj[QStringLiteral("watermarkImagePath")].toString();
    p.watermarkCorner = std::clamp(obj[QStringLiteral("watermarkCorner")].toInt(1), 0, 3);
    p.watermarkOpacity = std::clamp(obj[QStringLiteral("watermarkOpacity")].toDouble(0.85), 0.1, 1.0);
    p.softSubPreferMkv = obj[QStringLiteral("softSubPreferMkv")].toBool(false);
    p.outputDir = obj[QStringLiteral("outputDir")].toString();
    p.conflictStrategy = static_cast<ConflictStrategy>(obj[QStringLiteral("conflictStrategy")].toInt(0));

    const QJsonArray segArr = obj[QStringLiteral("keepSegments")].toArray();
    for (const QJsonValue& val : segArr) {
        if (!val.isObject()) continue;
        const QJsonObject sObj = val.toObject();
        SegmentMarker seg;
        seg.label = sObj[QStringLiteral("label")].toString();
        seg.startSec = sObj[QStringLiteral("startSec")].toDouble(0.0);
        seg.endSec = sObj[QStringLiteral("endSec")].toDouble(0.0);
        seg.muted = sObj[QStringLiteral("muted")].toBool(false);
        p.keepSegments.push_back(std::move(seg));
    }
    p.segmentCrossfadeSec = std::clamp(obj[QStringLiteral("segmentCrossfadeSec")].toDouble(0.0), 0.0, 2.0);

    const QJsonArray spliceArr = obj[QStringLiteral("spliceSources")].toArray();
    for (const QJsonValue& val : spliceArr) {
        if (!val.isObject()) continue;
        const QJsonObject spObj = val.toObject();
        SpliceSourceItem sp;
        sp.filePath = spObj[QStringLiteral("filePath")].toString();
        sp.displayName = spObj[QStringLiteral("displayName")].toString();
        sp.audioIndex = spObj[QStringLiteral("audioIndex")].toInt(0);
        sp.durationSec = spObj[QStringLiteral("durationSec")].toDouble(0.0);
        sp.hasVideo = spObj[QStringLiteral("hasVideo")].toBool(false);
        sp.hasAudio = spObj[QStringLiteral("hasAudio")].toBool(true);
        sp.videoWidth = spObj[QStringLiteral("videoWidth")].toInt(1280);
        sp.videoHeight = spObj[QStringLiteral("videoHeight")].toInt(720);
        sp.videoFps = spObj[QStringLiteral("videoFps")].toDouble(0.0);
        p.spliceSources.push_back(std::move(sp));
    }

    const QJsonObject meta = obj[QStringLiteral("metadata")].toObject();
    p.metadata.title = meta[QStringLiteral("title")].toString();
    p.metadata.artist = meta[QStringLiteral("artist")].toString();
    p.metadata.album = meta[QStringLiteral("album")].toString();
    p.metadata.coverImagePath = meta[QStringLiteral("coverImagePath")].toString();

    const QJsonObject clip = obj[QStringLiteral("clip")].toObject();
    p.clip.enabled = clip[QStringLiteral("enabled")].toBool(false);
    p.clip.startSec = clip[QStringLiteral("startSec")].toDouble(0.0);
    p.clip.endSec = clip[QStringLiteral("endSec")].toDouble(0.0);

    return p;
}
} // namespace

QString QueuePersistence::defaultQueuePath() {
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(appData);
    return QDir(appData).filePath(QStringLiteral("queue_state.json"));
}

bool QueuePersistence::saveTasks(const std::vector<ConvertTask>& tasks, const QString& path) {
    const QString target = path.isEmpty() ? defaultQueuePath() : path;
    QDir().mkpath(QFileInfo(target).absolutePath());

    QJsonArray arr;
    for (const ConvertTask& t : tasks) {
        QJsonObject obj;
        obj[QStringLiteral("taskId")] = t.taskId;
        obj[QStringLiteral("assetId")] = t.assetId;
        obj[QStringLiteral("sourcePath")] = t.sourcePath;
        obj[QStringLiteral("sourceName")] = t.sourceName;
        obj[QStringLiteral("outputPath")] = t.outputPath;
        obj[QStringLiteral("expectedDurationSec")] = t.expectedDurationSec;
        obj[QStringLiteral("status")] = static_cast<int>(t.status);
        obj[QStringLiteral("progressPercent")] = t.progressPercent;
        obj[QStringLiteral("errorMessage")] = t.errorMessage;
        obj[QStringLiteral("preset")] = serializePreset(t.preset);
        arr.append(obj);
    }

    const QByteArray payload = QJsonDocument(arr).toJson(QJsonDocument::Compact);
    const QString tmpPath = target + QStringLiteral(".tmp");
    QFile file(tmpPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    if (file.write(payload) != payload.size() || !file.flush()) {
        file.close();
        QFile::remove(tmpPath);
        return false;
    }
    file.close();
    QFile::remove(target);
    if (!QFile::rename(tmpPath, target)) {
        QFile::remove(tmpPath);
        return false;
    }
    return true;
}

std::vector<ConvertTask> QueuePersistence::loadTasks(const QString& path) {
    std::vector<ConvertTask> result;
    const QString target = path.isEmpty() ? defaultQueuePath() : path;
    QFile file(target);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return result;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray()) {
        return result;
    }

    const QJsonArray arr = doc.array();
    result.reserve(static_cast<std::size_t>(arr.size()));
    for (const QJsonValue& val : arr) {
        if (!val.isObject()) continue;
        const QJsonObject obj = val.toObject();
        ConvertTask t;
        t.taskId = obj[QStringLiteral("taskId")].toString();
        t.assetId = obj[QStringLiteral("assetId")].toString();
        t.sourcePath = obj[QStringLiteral("sourcePath")].toString();
        t.sourceName = obj[QStringLiteral("sourceName")].toString();
        t.outputPath = obj[QStringLiteral("outputPath")].toString();
        t.expectedDurationSec = obj[QStringLiteral("expectedDurationSec")].toDouble(0.0);
        t.status = static_cast<TaskStatus>(obj[QStringLiteral("status")].toInt(0));
        // Interrupted running tasks recover cleanly to Queued on app restart
        if (t.status == TaskStatus::Running) {
            t.status = TaskStatus::Queued;
            t.progressPercent = 0.0;
        } else {
            t.progressPercent = obj[QStringLiteral("progressPercent")].toDouble(0.0);
        }
        t.errorMessage = obj[QStringLiteral("errorMessage")].toString();
        t.preset = deserializePreset(obj[QStringLiteral("preset")].toObject());
        result.push_back(std::move(t));
    }
    return result;
}

} // namespace mm
