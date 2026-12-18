#include "AppSettings.hpp"
#include "AppLogger.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

namespace mm {

namespace {
QString defaultMusicOutDir() {
    QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (music.isEmpty()) {
        music = QDir::homePath();
    }
    return QDir(music).filePath(QStringLiteral("MultimediaWorkbench_Out"));
}

qint64 dirFileBytes(const QString& dirPath) {
    QDir d(dirPath);
    if (!d.exists()) {
        return 0;
    }
    qint64 total = 0;
    QDirIterator it(dirPath, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

QJsonObject serializeConfigToJson(const AppConfig& cfg, bool includeSecrets, bool protectWithDpapi) {
    QJsonObject obj;
    obj[QStringLiteral("schemaVersion")] = 2;
    obj[QStringLiteral("uiTheme")] = static_cast<int>(cfg.uiTheme);
    obj[QStringLiteral("realtimeSpectrumEnabled")] = cfg.realtimeSpectrumEnabled;
    obj[QStringLiteral("maxConcurrency")] = cfg.maxConcurrency;
    obj[QStringLiteral("hwdecEnabled")] = cfg.hwdecEnabled;
    obj[QStringLiteral("waveformCacheLimitMb")] = cfg.waveformCacheLimitMb;
    obj[QStringLiteral("stereoWaveformEnabled")] = cfg.stereoWaveformEnabled;
    obj[QStringLiteral("zeroCrossingSnap")] = cfg.zeroCrossingSnap;
    obj[QStringLiteral("autoAddExportedToLibrary")] = cfg.autoAddExportedToLibrary;
    obj[QStringLiteral("autoSelectSingleExportedInLibrary")] = cfg.autoSelectSingleExportedInLibrary;
    obj[QStringLiteral("defaultOutputDir")] = cfg.defaultOutputDir;
    obj[QStringLiteral("whisperModelPath")] = cfg.whisperModelPath;
    obj[QStringLiteral("whisperLanguage")] = cfg.whisperLanguage;
    obj[QStringLiteral("activeAsrProfileId")] = cfg.activeAsrProfileId;
    obj[QStringLiteral("activeLlmProfileId")] = cfg.activeLlmProfileId;

    obj[QStringLiteral("defaultAudioFormat")] = static_cast<int>(cfg.defaultAudioFormat);
    obj[QStringLiteral("defaultAudioBitrateKbps")] = cfg.defaultAudioBitrateKbps;
    obj[QStringLiteral("defaultConflictStrategy")] = static_cast<int>(cfg.defaultConflictStrategy);
    obj[QStringLiteral("exportToSourceDir")] = cfg.exportToSourceDir;
    obj[QStringLiteral("defaultLoudnessStandard")] = static_cast<int>(cfg.defaultLoudnessStandard);
    obj[QStringLiteral("defaultVideoQuality")] = static_cast<int>(cfg.defaultVideoQuality);
    obj[QStringLiteral("defaultVideoEncoder")] = static_cast<int>(cfg.defaultVideoEncoder);
    obj[QStringLiteral("defaultTwoPassLoudnorm")] = cfg.defaultTwoPassLoudnorm;
    obj[QStringLiteral("customVideoCrf")] = cfg.customVideoCrf;
    obj[QStringLiteral("ffmpegMaxThreads")] = cfg.ffmpegMaxThreads;
    obj[QStringLiteral("exportCompanionSrt")] = cfg.exportCompanionSrt;

    obj[QStringLiteral("playbackPitchCorrection")] = cfg.playbackPitchCorrection;
    obj[QStringLiteral("autoPlayOnLoad")] = cfg.autoPlayOnLoad;
    obj[QStringLiteral("autoLoadCompanionSubtitle")] = cfg.autoLoadCompanionSubtitle;
    obj[QStringLiteral("snapshotFormat")] = cfg.snapshotFormat;
    obj[QStringLiteral("snapshotSilentSave")] = cfg.snapshotSilentSave;
    obj[QStringLiteral("snapshotDir")] = cfg.snapshotDir;
    obj[QStringLiteral("seekStepSec")] = cfg.seekStepSec;
    obj[QStringLiteral("silenceThresholdDb")] = cfg.silenceThresholdDb;
    obj[QStringLiteral("silenceMinDurationSec")] = cfg.silenceMinDurationSec;
    obj[QStringLiteral("autoApplySubtitlesToVideo")] = cfg.autoApplySubtitlesToVideo;

    obj[QStringLiteral("aiRequestTimeoutSec")] = cfg.aiRequestTimeoutSec;
    obj[QStringLiteral("networkProxyMode")] = static_cast<int>(cfg.networkProxyMode);
    obj[QStringLiteral("customProxyUrl")] = cfg.customProxyUrl;
    obj[QStringLiteral("aiTranslateTargetLang")] = cfg.aiTranslateTargetLang;
    obj[QStringLiteral("asrChunkDurationSec")] = cfg.asrChunkDurationSec;
    obj[QStringLiteral("subtitleMaxLineChars")] = cfg.subtitleMaxLineChars;
    obj[QStringLiteral("subtitleMaxSegDurationSec")] = cfg.subtitleMaxSegDurationSec;
    obj[QStringLiteral("aiGlossaryPrompt")] = cfg.aiGlossaryPrompt;

    obj[QStringLiteral("shortcutPreset")] = static_cast<int>(cfg.shortcutPreset);
    obj[QStringLiteral("autosaveIntervalMin")] = cfg.autosaveIntervalMin;
    obj[QStringLiteral("autoRestoreLastProject")] = cfg.autoRestoreLastProject;
    obj[QStringLiteral("beepOnQueueFinished")] = cfg.beepOnQueueFinished;
    obj[QStringLiteral("openFolderOnQueueFinished")] = cfg.openFolderOnQueueFinished;
    obj[QStringLiteral("confirmDeleteSegment")] = cfg.confirmDeleteSegment;
    obj[QStringLiteral("keepSelectionAfterExport")] = cfg.keepSelectionAfterExport;
    obj[QStringLiteral("recentFilesLimit")] = cfg.recentFilesLimit;
    obj[QStringLiteral("outputNameTemplate")] = cfg.outputNameTemplate;
    obj[QStringLiteral("organizeOutputByMediaKind")] = (cfg.outputArchiveMode == OutputArchiveMode::ByMediaKind);
    obj[QStringLiteral("outputArchiveMode")] = static_cast<int>(cfg.outputArchiveMode);
    obj[QStringLiteral("outputDirAudio")] = cfg.outputDirAudio;
    obj[QStringLiteral("outputDirVideoEdit")] = cfg.outputDirVideoEdit;
    obj[QStringLiteral("outputDirSubtitleBurn")] = cfg.outputDirSubtitleBurn;
    obj[QStringLiteral("outputDirConcat")] = cfg.outputDirConcat;
    obj[QStringLiteral("outputDirSplice")] = cfg.outputDirSplice;
    obj[QStringLiteral("customFfmpegPath")] = cfg.customFfmpegPath;
    obj[QStringLiteral("logRetentionDays")] = cfg.logRetentionDays;

    QJsonObject bs;
    bs[QStringLiteral("fontName")] = cfg.defaultBurnStyle.fontName;
    bs[QStringLiteral("fontSize")] = cfg.defaultBurnStyle.fontSize;
    bs[QStringLiteral("primaryColorHex")] = cfg.defaultBurnStyle.primaryColorHex;
    bs[QStringLiteral("secondaryColorHex")] = cfg.defaultBurnStyle.secondaryColorHex;
    bs[QStringLiteral("outlineColorHex")] = cfg.defaultBurnStyle.outlineColorHex;
    bs[QStringLiteral("backgroundEnabled")] = cfg.defaultBurnStyle.backgroundEnabled;
    bs[QStringLiteral("backgroundColorHex")] = cfg.defaultBurnStyle.backgroundColorHex;
    bs[QStringLiteral("backgroundOpacityPct")] = std::clamp(cfg.defaultBurnStyle.backgroundOpacityPct, 0, 100);
    bs[QStringLiteral("outlineWidth")] = cfg.defaultBurnStyle.outlineWidth;
    bs[QStringLiteral("shadowDepth")] = cfg.defaultBurnStyle.shadowDepth;
    bs[QStringLiteral("marginV")] = cfg.defaultBurnStyle.marginV;
    bs[QStringLiteral("alignment")] = clampSubtitleAlignment(cfg.defaultBurnStyle.alignment);
    bs[QStringLiteral("applyBilingualSecondaryColor")] = cfg.defaultBurnStyle.applyBilingualSecondaryColor;
    obj[QStringLiteral("defaultBurnStyle")] = bs;

    obj[QStringLiteral("windowGeometryBase64")] = cfg.windowGeometryBase64;
    obj[QStringLiteral("mainSplitStateBase64")] = cfg.mainSplitStateBase64;
    obj[QStringLiteral("upperSplitStateBase64")] = cfg.upperSplitStateBase64;
    obj[QStringLiteral("centerSplitStateBase64")] = cfg.centerSplitStateBase64;

    QJsonArray profArr;
    for (const auto& p : cfg.aiProfiles) {
        QJsonObject pObj;
        pObj[QStringLiteral("id")] = p.id;
        pObj[QStringLiteral("name")] = p.name;
        pObj[QStringLiteral("backend")] = static_cast<int>(p.backend);
        pObj[QStringLiteral("baseUrl")] = p.baseUrl;
        const QString apiOut = !includeSecrets
                                   ? QString()
                                   : (protectWithDpapi ? AppSettings::protectSecretForLocalStorage(p.apiKey) : p.apiKey);
        const QString secOut = !includeSecrets
                                   ? QString()
                                   : (protectWithDpapi ? AppSettings::protectSecretForLocalStorage(p.secretKey) : p.secretKey);
        pObj[QStringLiteral("apiKey")] = apiOut;
        pObj[QStringLiteral("secretKey")] = secOut;
        pObj[QStringLiteral("modelName")] = p.modelName;
        pObj[QStringLiteral("localModelPath")] = p.localModelPath;
        pObj[QStringLiteral("language")] = p.language;
        profArr.append(pObj);
    }
    obj[QStringLiteral("aiProfiles")] = profArr;

    QJsonArray recArr;
    for (const QString& f : cfg.recentFiles) {
        recArr.append(f);
    }
    obj[QStringLiteral("recentFiles")] = recArr;
    return obj;
}

void deserializeConfigFromJson(const QJsonObject& obj,
                               AppConfig& cfg,
                               bool* outFoundLegacyPlaintextSecrets = nullptr) {
    if (outFoundLegacyPlaintextSecrets) {
        *outFoundLegacyPlaintextSecrets = false;
    }
    if (obj.contains(QStringLiteral("uiTheme"))) {
        cfg.uiTheme = static_cast<UiTheme>(std::clamp(obj[QStringLiteral("uiTheme")].toInt(0), 0, 1));
    }
    if (obj.contains(QStringLiteral("realtimeSpectrumEnabled"))) {
        cfg.realtimeSpectrumEnabled = obj[QStringLiteral("realtimeSpectrumEnabled")].toBool(true);
    }
    if (obj.contains(QStringLiteral("shortcutPreset"))) {
        cfg.shortcutPreset = static_cast<ShortcutPreset>(std::clamp(obj[QStringLiteral("shortcutPreset")].toInt(0), 0, 2));
    }
    if (obj.contains(QStringLiteral("autosaveIntervalMin"))) {
        cfg.autosaveIntervalMin = std::clamp(obj[QStringLiteral("autosaveIntervalMin")].toInt(3), 0, 30);
    }
    if (obj.contains(QStringLiteral("autoRestoreLastProject"))) {
        cfg.autoRestoreLastProject = obj[QStringLiteral("autoRestoreLastProject")].toBool(false);
    }
    if (obj.contains(QStringLiteral("beepOnQueueFinished"))) {
        cfg.beepOnQueueFinished = obj[QStringLiteral("beepOnQueueFinished")].toBool(true);
    }
    if (obj.contains(QStringLiteral("openFolderOnQueueFinished"))) {
        cfg.openFolderOnQueueFinished = obj[QStringLiteral("openFolderOnQueueFinished")].toBool(false);
    }
    if (obj.contains(QStringLiteral("confirmDeleteSegment"))) {
        cfg.confirmDeleteSegment = obj[QStringLiteral("confirmDeleteSegment")].toBool(false);
    }
    if (obj.contains(QStringLiteral("keepSelectionAfterExport"))) {
        cfg.keepSelectionAfterExport = obj[QStringLiteral("keepSelectionAfterExport")].toBool(true);
    }
    if (obj.contains(QStringLiteral("recentFilesLimit"))) {
        cfg.recentFilesLimit = std::clamp(obj[QStringLiteral("recentFilesLimit")].toInt(15), 5, 50);
    }
    if (obj.contains(QStringLiteral("outputNameTemplate"))) {
        const QString tpl = obj[QStringLiteral("outputNameTemplate")].toString().trimmed();
        cfg.outputNameTemplate = tpl.isEmpty() ? QStringLiteral("{name}") : tpl;
    }
    if (obj.contains(QStringLiteral("organizeOutputByMediaKind"))) {
        cfg.organizeOutputByMediaKind = obj[QStringLiteral("organizeOutputByMediaKind")].toBool(false);
        if (cfg.organizeOutputByMediaKind && !obj.contains(QStringLiteral("outputArchiveMode"))) {
            cfg.outputArchiveMode = OutputArchiveMode::ByMediaKind;
        }
    }
    if (obj.contains(QStringLiteral("outputArchiveMode"))) {
        cfg.outputArchiveMode = static_cast<OutputArchiveMode>(
            std::clamp(obj[QStringLiteral("outputArchiveMode")].toInt(0), 0, 3));
        cfg.organizeOutputByMediaKind = (cfg.outputArchiveMode == OutputArchiveMode::ByMediaKind);
    }
    if (obj.contains(QStringLiteral("outputDirAudio"))) {
        cfg.outputDirAudio = obj[QStringLiteral("outputDirAudio")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("outputDirVideoEdit"))) {
        cfg.outputDirVideoEdit = obj[QStringLiteral("outputDirVideoEdit")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("outputDirSubtitleBurn"))) {
        cfg.outputDirSubtitleBurn = obj[QStringLiteral("outputDirSubtitleBurn")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("outputDirConcat"))) {
        cfg.outputDirConcat = obj[QStringLiteral("outputDirConcat")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("outputDirSplice"))) {
        cfg.outputDirSplice = obj[QStringLiteral("outputDirSplice")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("customFfmpegPath"))) {
        cfg.customFfmpegPath = obj[QStringLiteral("customFfmpegPath")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("logRetentionDays"))) {
        cfg.logRetentionDays = std::clamp(obj[QStringLiteral("logRetentionDays")].toInt(14), 1, 90);
    }
    if (obj.contains(QStringLiteral("maxConcurrency"))) {
        cfg.maxConcurrency = std::clamp(obj[QStringLiteral("maxConcurrency")].toInt(2), 1, 4);
    }
    if (obj.contains(QStringLiteral("hwdecEnabled"))) {
        cfg.hwdecEnabled = obj[QStringLiteral("hwdecEnabled")].toBool(true);
    }
    if (obj.contains(QStringLiteral("waveformCacheLimitMb"))) {
        cfg.waveformCacheLimitMb = std::clamp(obj[QStringLiteral("waveformCacheLimitMb")].toInt(300), 50, 4096);
    }
    if (obj.contains(QStringLiteral("stereoWaveformEnabled"))) {
        cfg.stereoWaveformEnabled = obj[QStringLiteral("stereoWaveformEnabled")].toBool(true);
    }
    if (obj.contains(QStringLiteral("zeroCrossingSnap"))) {
        cfg.zeroCrossingSnap = obj[QStringLiteral("zeroCrossingSnap")].toBool(false);
    }
    if (obj.contains(QStringLiteral("autoAddExportedToLibrary"))) {
        cfg.autoAddExportedToLibrary = obj[QStringLiteral("autoAddExportedToLibrary")].toBool(false);
    }
    if (obj.contains(QStringLiteral("autoSelectSingleExportedInLibrary"))) {
        cfg.autoSelectSingleExportedInLibrary = obj[QStringLiteral("autoSelectSingleExportedInLibrary")].toBool(true);
    }
    if (obj.contains(QStringLiteral("defaultOutputDir"))) {
        const QString dir = obj[QStringLiteral("defaultOutputDir")].toString();
        if (!dir.isEmpty()) cfg.defaultOutputDir = dir;
    }
    if (obj.contains(QStringLiteral("whisperModelPath"))) {
        cfg.whisperModelPath = obj[QStringLiteral("whisperModelPath")].toString();
    }
    if (obj.contains(QStringLiteral("whisperLanguage"))) {
        cfg.whisperLanguage = obj[QStringLiteral("whisperLanguage")].toString(QStringLiteral("auto"));
    }
    if (obj.contains(QStringLiteral("activeAsrProfileId"))) {
        cfg.activeAsrProfileId = obj[QStringLiteral("activeAsrProfileId")].toString();
    }
    if (obj.contains(QStringLiteral("activeLlmProfileId"))) {
        cfg.activeLlmProfileId = obj[QStringLiteral("activeLlmProfileId")].toString();
    }
    if (obj.contains(QStringLiteral("defaultAudioFormat"))) {
        cfg.defaultAudioFormat = static_cast<AudioOutputFormat>(
            std::clamp(obj[QStringLiteral("defaultAudioFormat")].toInt(0), 0, 5));
    }
    if (obj.contains(QStringLiteral("defaultAudioBitrateKbps"))) {
        const int br = obj[QStringLiteral("defaultAudioBitrateKbps")].toInt(320);
        if (br == 128 || br == 192 || br == 256 || br == 320) {
            cfg.defaultAudioBitrateKbps = br;
        }
    }
    if (obj.contains(QStringLiteral("defaultConflictStrategy"))) {
        cfg.defaultConflictStrategy = static_cast<ConflictStrategy>(
            std::clamp(obj[QStringLiteral("defaultConflictStrategy")].toInt(0), 0, 2));
    }
    if (obj.contains(QStringLiteral("exportToSourceDir"))) {
        cfg.exportToSourceDir = obj[QStringLiteral("exportToSourceDir")].toBool(false);
    }
    if (obj.contains(QStringLiteral("defaultLoudnessStandard"))) {
        const int v = std::clamp(obj[QStringLiteral("defaultLoudnessStandard")].toInt(0), 0, 2);
        cfg.defaultLoudnessStandard = static_cast<LoudnessStandard>(v);
    }
    if (obj.contains(QStringLiteral("defaultVideoQuality"))) {
        const int v = std::clamp(obj[QStringLiteral("defaultVideoQuality")].toInt(1), 0, 2);
        cfg.defaultVideoQuality = static_cast<VideoQualityPreset>(v);
    }
    if (obj.contains(QStringLiteral("defaultVideoEncoder"))) {
        const int v = std::clamp(obj[QStringLiteral("defaultVideoEncoder")].toInt(0), 0, 8);
        cfg.defaultVideoEncoder = static_cast<VideoEncoderBackend>(v);
    }
    if (obj.contains(QStringLiteral("defaultTwoPassLoudnorm"))) {
        cfg.defaultTwoPassLoudnorm = obj[QStringLiteral("defaultTwoPassLoudnorm")].toBool(true);
    }
    if (obj.contains(QStringLiteral("customVideoCrf"))) {
        cfg.customVideoCrf = std::clamp(obj[QStringLiteral("customVideoCrf")].toInt(0), 0, 40);
    }
    if (obj.contains(QStringLiteral("ffmpegMaxThreads"))) {
        cfg.ffmpegMaxThreads = std::clamp(obj[QStringLiteral("ffmpegMaxThreads")].toInt(0), 0, 32);
    }
    if (obj.contains(QStringLiteral("exportCompanionSrt"))) {
        cfg.exportCompanionSrt = obj[QStringLiteral("exportCompanionSrt")].toBool(false);
    }
    if (obj.contains(QStringLiteral("playbackPitchCorrection"))) {
        cfg.playbackPitchCorrection = obj[QStringLiteral("playbackPitchCorrection")].toBool(true);
    }
    if (obj.contains(QStringLiteral("autoPlayOnLoad"))) {
        cfg.autoPlayOnLoad = obj[QStringLiteral("autoPlayOnLoad")].toBool(true);
    }
    if (obj.contains(QStringLiteral("autoLoadCompanionSubtitle"))) {
        cfg.autoLoadCompanionSubtitle = obj[QStringLiteral("autoLoadCompanionSubtitle")].toBool(true);
    }
    if (obj.contains(QStringLiteral("snapshotFormat"))) {
        const QString fmt = obj[QStringLiteral("snapshotFormat")].toString().trimmed().toLower();
        cfg.snapshotFormat = (fmt == QStringLiteral("jpg") || fmt == QStringLiteral("jpeg"))
            ? QStringLiteral("jpg") : QStringLiteral("png");
    }
    if (obj.contains(QStringLiteral("snapshotSilentSave"))) {
        cfg.snapshotSilentSave = obj[QStringLiteral("snapshotSilentSave")].toBool(false);
    }
    if (obj.contains(QStringLiteral("snapshotDir"))) {
        cfg.snapshotDir = obj[QStringLiteral("snapshotDir")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("seekStepSec"))) {
        cfg.seekStepSec = std::clamp(obj[QStringLiteral("seekStepSec")].toInt(5), 1, 30);
    }
    if (obj.contains(QStringLiteral("silenceThresholdDb"))) {
        cfg.silenceThresholdDb = std::clamp(obj[QStringLiteral("silenceThresholdDb")].toDouble(-35.0), -70.0, -10.0);
    }
    if (obj.contains(QStringLiteral("silenceMinDurationSec"))) {
        cfg.silenceMinDurationSec = std::clamp(obj[QStringLiteral("silenceMinDurationSec")].toDouble(0.6), 0.2, 5.0);
    }
    if (obj.contains(QStringLiteral("autoApplySubtitlesToVideo"))) {
        cfg.autoApplySubtitlesToVideo = obj[QStringLiteral("autoApplySubtitlesToVideo")].toBool(true);
    }
    if (obj.contains(QStringLiteral("aiRequestTimeoutSec"))) {
        cfg.aiRequestTimeoutSec = std::clamp(obj[QStringLiteral("aiRequestTimeoutSec")].toInt(120), 30, 600);
    }
    if (obj.contains(QStringLiteral("networkProxyMode"))) {
        cfg.networkProxyMode = static_cast<NetworkProxyMode>(
            std::clamp(obj[QStringLiteral("networkProxyMode")].toInt(0), 0, 2));
    }
    if (obj.contains(QStringLiteral("customProxyUrl"))) {
        cfg.customProxyUrl = obj[QStringLiteral("customProxyUrl")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("aiTranslateTargetLang"))) {
        const QString lang = obj[QStringLiteral("aiTranslateTargetLang")].toString().trimmed();
        if (!lang.isEmpty()) cfg.aiTranslateTargetLang = lang;
    }
    if (obj.contains(QStringLiteral("asrChunkDurationSec"))) {
        cfg.asrChunkDurationSec = std::clamp(obj[QStringLiteral("asrChunkDurationSec")].toInt(18), 10, 45);
    }
    if (obj.contains(QStringLiteral("subtitleMaxLineChars"))) {
        cfg.subtitleMaxLineChars = std::clamp(obj[QStringLiteral("subtitleMaxLineChars")].toInt(0), 0, 80);
    }
    if (obj.contains(QStringLiteral("subtitleMaxSegDurationSec"))) {
        cfg.subtitleMaxSegDurationSec = std::clamp(obj[QStringLiteral("subtitleMaxSegDurationSec")].toDouble(0.0), 0.0, 30.0);
    }
    if (obj.contains(QStringLiteral("aiGlossaryPrompt"))) {
        cfg.aiGlossaryPrompt = obj[QStringLiteral("aiGlossaryPrompt")].toString().trimmed();
    }
    if (obj.contains(QStringLiteral("defaultBurnStyle")) && obj[QStringLiteral("defaultBurnStyle")].isObject()) {
        const QJsonObject bs = obj[QStringLiteral("defaultBurnStyle")].toObject();
        const QString fn = bs[QStringLiteral("fontName")].toString();
        if (!fn.isEmpty()) cfg.defaultBurnStyle.fontName = fn;
        cfg.defaultBurnStyle.fontSize = std::clamp(bs[QStringLiteral("fontSize")].toInt(22), 10, 72);
        cfg.defaultBurnStyle.primaryColorHex = normalizeHexRgb(bs[QStringLiteral("primaryColorHex")].toString(), QStringLiteral("#FFFFFF"));
        cfg.defaultBurnStyle.secondaryColorHex = normalizeHexRgb(bs[QStringLiteral("secondaryColorHex")].toString(), QStringLiteral("#FACC15"));
        cfg.defaultBurnStyle.outlineColorHex = normalizeHexRgb(bs[QStringLiteral("outlineColorHex")].toString(), QStringLiteral("#000000"));
        cfg.defaultBurnStyle.backgroundEnabled = bs[QStringLiteral("backgroundEnabled")].toBool(false);
        cfg.defaultBurnStyle.backgroundColorHex = normalizeHexRgb(bs[QStringLiteral("backgroundColorHex")].toString(), QStringLiteral("#0F172A"));
        cfg.defaultBurnStyle.backgroundOpacityPct = std::clamp(bs[QStringLiteral("backgroundOpacityPct")].toInt(70), 0, 100);
        cfg.defaultBurnStyle.outlineWidth = std::clamp(bs[QStringLiteral("outlineWidth")].toDouble(2.0), 0.0, 6.0);
        cfg.defaultBurnStyle.shadowDepth = std::clamp(bs[QStringLiteral("shadowDepth")].toDouble(1.0), 0.0, 6.0);
        cfg.defaultBurnStyle.marginV = std::clamp(bs[QStringLiteral("marginV")].toInt(28), 0, 240);
        cfg.defaultBurnStyle.alignment = clampSubtitleAlignment(bs[QStringLiteral("alignment")].toInt(2));
        cfg.defaultBurnStyle.applyBilingualSecondaryColor = bs[QStringLiteral("applyBilingualSecondaryColor")].toBool(true);
    }
    if (obj.contains(QStringLiteral("windowGeometryBase64"))) {
        cfg.windowGeometryBase64 = obj[QStringLiteral("windowGeometryBase64")].toString();
    }
    if (obj.contains(QStringLiteral("mainSplitStateBase64"))) {
        cfg.mainSplitStateBase64 = obj[QStringLiteral("mainSplitStateBase64")].toString();
    }
    if (obj.contains(QStringLiteral("upperSplitStateBase64"))) {
        cfg.upperSplitStateBase64 = obj[QStringLiteral("upperSplitStateBase64")].toString();
    }
    if (obj.contains(QStringLiteral("centerSplitStateBase64"))) {
        cfg.centerSplitStateBase64 = obj[QStringLiteral("centerSplitStateBase64")].toString();
    }
    if (obj.contains(QStringLiteral("aiProfiles")) && obj[QStringLiteral("aiProfiles")].isArray()) {
        const QJsonArray arr = obj[QStringLiteral("aiProfiles")].toArray();
        for (const QJsonValue& val : arr) {
            if (!val.isObject()) continue;
            const QJsonObject pObj = val.toObject();
            AiModelProfile p;
            p.id = pObj[QStringLiteral("id")].toString();
            p.name = pObj[QStringLiteral("name")].toString();
            p.backend = static_cast<AiBackendKind>(pObj[QStringLiteral("backend")].toInt(0));
            p.baseUrl = pObj[QStringLiteral("baseUrl")].toString();
            const QString rawApi = pObj[QStringLiteral("apiKey")].toString();
            const QString rawSec = pObj[QStringLiteral("secretKey")].toString();
            if (outFoundLegacyPlaintextSecrets) {
                if ((!rawApi.trimmed().isEmpty() && !rawApi.startsWith(QStringLiteral("dpapi:v1:"))) ||
                    (!rawSec.trimmed().isEmpty() && !rawSec.startsWith(QStringLiteral("dpapi:v1:")))) {
                    *outFoundLegacyPlaintextSecrets = true;
                }
            }
            p.apiKey = AppSettings::unprotectSecretFromLocalStorage(rawApi);
            p.secretKey = AppSettings::unprotectSecretFromLocalStorage(rawSec);
            p.modelName = pObj[QStringLiteral("modelName")].toString();
            p.localModelPath = pObj[QStringLiteral("localModelPath")].toString();
            p.language = pObj[QStringLiteral("language")].toString(QStringLiteral("auto"));
            if (!p.id.isEmpty() && !p.name.isEmpty()) {
                cfg.aiProfiles.push_back(std::move(p));
            }
        }
    }
    if (obj.contains(QStringLiteral("recentFiles"))) {
        cfg.recentFiles.clear();
        const QJsonArray arr = obj[QStringLiteral("recentFiles")].toArray();
        for (const QJsonValue& val : arr) {
            const QString p = val.toString();
            if (!p.isEmpty() && QFileInfo::exists(p)) {
                cfg.recentFiles.append(p);
            }
        }
    }
}
} // namespace

std::vector<AiModelProfile> AppSettings::createDefaultAiProfiles() {
    std::vector<AiModelProfile> list;

    AiModelProfile whisper;
    whisper.id = QStringLiteral("builtin-whisper-cpp");
    whisper.name = QStringLiteral("本地 Whisper.cpp (离线 GGML)");
    whisper.backend = AiBackendKind::LocalWhisperCpp;
    whisper.modelName = QStringLiteral("ggml-base.bin");
    whisper.language = QStringLiteral("auto");
    list.push_back(std::move(whisper));

    AiModelProfile qwenOmni;
    qwenOmni.id = QStringLiteral("dashscope-qwen-omni");
    qwenOmni.name = QStringLiteral("通义千问 Qwen3.5-Omni-Flash (阿里云百炼 ASR+校对)");
    qwenOmni.backend = AiBackendKind::QwenAudioChat;
    qwenOmni.baseUrl = QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1");
    qwenOmni.modelName = QStringLiteral("qwen3.5-omni-flash");
    qwenOmni.language = QStringLiteral("auto");
    list.push_back(std::move(qwenOmni));

    AiModelProfile qwenAudio;
    qwenAudio.id = QStringLiteral("dashscope-qwen3-asr");
    qwenAudio.name = QStringLiteral("通义千问 Qwen3-Omni-Flash (高效音频转录)");
    qwenAudio.backend = AiBackendKind::QwenAudioChat;
    qwenAudio.baseUrl = QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1");
    qwenAudio.modelName = QStringLiteral("qwen3-omni-flash");
    qwenAudio.language = QStringLiteral("auto");
    list.push_back(std::move(qwenAudio));

    AiModelProfile ollamaQwen;
    ollamaQwen.id = QStringLiteral("ollama-qwen25");
    ollamaQwen.name = QStringLiteral("本地 Ollama Qwen2.5 (离线字幕润色/翻译/纪要)");
    ollamaQwen.backend = AiBackendKind::LlmTextOnly;
    ollamaQwen.baseUrl = QStringLiteral("http://127.0.0.1:11434/v1");
    ollamaQwen.modelName = QStringLiteral("qwen2.5:7b");
    ollamaQwen.language = QStringLiteral("zh");
    list.push_back(std::move(ollamaQwen));

    AiModelProfile qwenPlus;
    qwenPlus.id = QStringLiteral("dashscope-qwen-plus");
    qwenPlus.name = QStringLiteral("通义千问 Qwen-Plus (云端字幕翻译/总结)");
    qwenPlus.backend = AiBackendKind::LlmTextOnly;
    qwenPlus.baseUrl = QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1");
    qwenPlus.modelName = QStringLiteral("qwen-plus");
    qwenPlus.language = QStringLiteral("zh");
    list.push_back(std::move(qwenPlus));

    AiModelProfile siliconflow;
    siliconflow.id = QStringLiteral("siliconflow-sensevoice");
    siliconflow.name = QStringLiteral("硅基流动 SenseVoiceSmall (/audio/transcriptions)");
    siliconflow.backend = AiBackendKind::OpenAiAudioTranscription;
    siliconflow.baseUrl = QStringLiteral("https://api.siliconflow.cn/v1");
    siliconflow.modelName = QStringLiteral("FunAudioLLM/SenseVoiceSmall");
    siliconflow.language = QStringLiteral("auto");
    list.push_back(std::move(siliconflow));

    AiModelProfile openai;
    openai.id = QStringLiteral("openai-whisper-compatible");
    openai.name = QStringLiteral("OpenAI / 本地 vLLM Whisper 兼容接口");
    openai.backend = AiBackendKind::OpenAiAudioTranscription;
    openai.baseUrl = QStringLiteral("https://api.openai.com/v1");
    openai.modelName = QStringLiteral("whisper-1");
    openai.language = QStringLiteral("auto");
    list.push_back(std::move(openai));

    AiModelProfile bytedanceAsr;
    bytedanceAsr.id = QStringLiteral("bytedance-doubao-asr");
    bytedanceAsr.name = QStringLiteral("字节跳动 豆包语音识别极速版 (ASR)");
    bytedanceAsr.backend = AiBackendKind::ByteDanceSpeechFlash;
    bytedanceAsr.baseUrl = QStringLiteral("https://openspeech.bytedance.com/api/v3/auc/bigmodel/recognize/flash");
    bytedanceAsr.modelName = QStringLiteral("volc.bigasr.auc_turbo");
    bytedanceAsr.language = QStringLiteral("auto");
    list.push_back(std::move(bytedanceAsr));

    AiModelProfile bytedanceLlm;
    bytedanceLlm.id = QStringLiteral("bytedance-doubao-ark");
    bytedanceLlm.name = QStringLiteral("字节跳动 豆包大模型 (火山方舟 LLM)");
    bytedanceLlm.backend = AiBackendKind::LlmTextOnly;
    bytedanceLlm.baseUrl = QStringLiteral("https://ark.cn-beijing.volces.com/api/v3");
    bytedanceLlm.modelName = QStringLiteral("doubao-1-5-pro-32k-250115");
    bytedanceLlm.language = QStringLiteral("zh");
    list.push_back(std::move(bytedanceLlm));

    AiModelProfile tencentAsr;
    tencentAsr.id = QStringLiteral("tencent-cloud-asr");
    tencentAsr.name = QStringLiteral("腾讯云 语音识别 (录音文件 ASR)");
    tencentAsr.backend = AiBackendKind::TencentCloudAsr;
    tencentAsr.baseUrl = QStringLiteral("https://asr.tencentcloudapi.com");
    tencentAsr.modelName = QStringLiteral("16k_zh");
    tencentAsr.language = QStringLiteral("zh");
    list.push_back(std::move(tencentAsr));

    AiModelProfile tencentLlm;
    tencentLlm.id = QStringLiteral("tencent-hunyuan");
    tencentLlm.name = QStringLiteral("腾讯云 混元大模型 (LLM)");
    tencentLlm.backend = AiBackendKind::LlmTextOnly;
    tencentLlm.baseUrl = QStringLiteral("https://api.hunyuan.cloud.tencent.com/v1");
    tencentLlm.modelName = QStringLiteral("hunyuan-turbo");
    tencentLlm.language = QStringLiteral("zh");
    list.push_back(std::move(tencentLlm));

    AiModelProfile baiduAsr;
    baiduAsr.id = QStringLiteral("baidu-speech-asr");
    baiduAsr.name = QStringLiteral("百度智能云 语音识别 (ASR)");
    baiduAsr.backend = AiBackendKind::BaiduSpeechAsr;
    baiduAsr.baseUrl = QStringLiteral("https://vop.baidu.com/server_api");
    baiduAsr.modelName = QStringLiteral("1537");
    baiduAsr.language = QStringLiteral("zh");
    list.push_back(std::move(baiduAsr));

    AiModelProfile baiduLlm;
    baiduLlm.id = QStringLiteral("baidu-qianfan-ernie");
    baiduLlm.name = QStringLiteral("百度千帆 文心大模型 (LLM V2)");
    baiduLlm.backend = AiBackendKind::LlmTextOnly;
    baiduLlm.baseUrl = QStringLiteral("https://qianfan.baidubce.com/v2");
    baiduLlm.modelName = QStringLiteral("ernie-4.0-turbo-8k");
    baiduLlm.language = QStringLiteral("zh");
    list.push_back(std::move(baiduLlm));

    return list;
}

void AppSettings::applyLocalEnvironmentSecrets(AppConfig& cfg, const QProcessEnvironment& env) {
    auto firstNonEmptyEnv = [&env](std::initializer_list<const char*> names) -> QString {
        for (const char* name : names) {
            if (!name) continue;
            const QString val = env.value(QLatin1String(name)).trimmed();
            if (!val.isEmpty()) return val;
        }
        return {};
    };
    struct ProfileEnvMapping {
        const char* profileId;
        const char* keyEnv1;
        const char* keyEnv2;
        const char* secEnv1;
        const char* secEnv2;
    };
    static constexpr ProfileEnvMapping kMappings[] = {
        {"dashscope-qwen-omni", "DASHSCOPE_API_KEY", "QWEN_API_KEY", nullptr, nullptr},
        {"dashscope-qwen3-asr", "DASHSCOPE_API_KEY", "QWEN_API_KEY", nullptr, nullptr},
        {"dashscope-qwen-plus", "DASHSCOPE_API_KEY", "QWEN_API_KEY", nullptr, nullptr},
        {"siliconflow-sensevoice", "SILICONFLOW_API_KEY", nullptr, nullptr, nullptr},
        {"openai-whisper-compatible", "OPENAI_API_KEY", nullptr, nullptr, nullptr},
        {"bytedance-doubao-asr", "BYTEDANCE_ASR_API_KEY", "VOLC_ASR_API_KEY", nullptr, nullptr},
        {"bytedance-doubao-ark", "ARK_API_KEY", "BYTEDANCE_ARK_API_KEY", nullptr, nullptr},
        {"tencent-cloud-asr", "TENCENTCLOUD_SECRET_ID", "TENCENT_SECRET_ID",
         "TENCENTCLOUD_SECRET_KEY", "TENCENT_SECRET_KEY"},
        {"tencent-hunyuan", "HUNYUAN_API_KEY", "TENCENT_HUNYUAN_API_KEY", nullptr, nullptr},
        {"baidu-speech-asr", "BAIDU_ASR_API_KEY", nullptr, "BAIDU_ASR_SECRET_KEY", nullptr},
        {"baidu-qianfan-ernie", "QIANFAN_API_KEY", "BAIDU_QIANFAN_API_KEY", nullptr, nullptr},
    };
    for (auto& prof : cfg.aiProfiles) {
        for (const auto& m : kMappings) {
            if (prof.id != QLatin1String(m.profileId)) {
                continue;
            }
            if (prof.apiKey.trimmed().isEmpty()) {
                const QString envKey = firstNonEmptyEnv({m.keyEnv1, m.keyEnv2});
                if (!envKey.isEmpty()) {
                    prof.apiKey = envKey;
                }
            }
            if (prof.secretKey.trimmed().isEmpty()) {
                const QString envSec = firstNonEmptyEnv({m.secEnv1, m.secEnv2});
                if (!envSec.isEmpty()) {
                    prof.secretKey = envSec;
                }
            }
        }
    }
}

AppSettings& AppSettings::instance() {
    static AppSettings inst;
    return inst;
}

AppSettings::AppSettings() {
    const int cores = QThread::idealThreadCount();
    m_config.maxConcurrency = std::clamp(cores > 0 ? cores / 2 : 2, 1, 4);
    m_config.defaultOutputDir = defaultMusicOutDir();
    if (m_config.organizeOutputByMediaKind && m_config.outputArchiveMode == OutputArchiveMode::Flat) {
        m_config.outputArchiveMode = OutputArchiveMode::ByMediaKind;
    } else {
        m_config.organizeOutputByMediaKind = (m_config.outputArchiveMode == OutputArchiveMode::ByMediaKind);
    }
    ensureDefaultProfiles();
}

QString AppSettings::dataDirectory() {
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(appData);
    return appData;
}

qint64 AppSettings::tempWorkbenchBytes() {
    const QString appData = dataDirectory();
    return dirFileBytes(QDir(appData).filePath(QStringLiteral("subtitles"))) +
           dirFileBytes(QDir(appData).filePath(QStringLiteral("covers")));
}

void AppSettings::clearTempWorkbenchFiles() {
    const QString appData = dataDirectory();
    for (const QString& sub : {QStringLiteral("subtitles"), QStringLiteral("covers")}) {
        QDir dir(QDir(appData).filePath(sub));
        if (dir.exists()) {
            dir.removeRecursively();
        }
    }
}

void AppSettings::ensureDefaultProfiles() {
    const auto defaults = createDefaultAiProfiles();
    if (m_config.aiProfiles.empty()) {
        m_config.aiProfiles = defaults;
    } else {
        for (const auto& def : defaults) {
            bool exists = false;
            for (auto& cur : m_config.aiProfiles) {
                if (cur.id == def.id) {
                    exists = true;
                    // Migrate legacy enum indices and retired Qwen model identifiers
                    cur.backend = def.backend;
                    if (def.id == QStringLiteral("dashscope-qwen-omni") &&
                        cur.modelName == QStringLiteral("qwen-omni-turbo")) {
                        cur.modelName = def.modelName;
                        cur.name = def.name;
                    } else if (def.id == QStringLiteral("dashscope-qwen3-asr") &&
                               cur.modelName == QStringLiteral("qwen3-asr-flash")) {
                        cur.modelName = def.modelName;
                        cur.name = def.name;
                    }
                    break;
                }
            }
            if (!exists) {
                m_config.aiProfiles.push_back(def);
            }
        }
    }
    if (m_config.activeAsrProfileId.isEmpty()) {
        m_config.activeAsrProfileId = QStringLiteral("builtin-whisper-cpp");
    }
    if (m_config.activeLlmProfileId.isEmpty()) {
        m_config.activeLlmProfileId = QStringLiteral("ollama-qwen25");
    }
    // Sync legacy whisperModelPath field into local whisper profile
    for (auto& p : m_config.aiProfiles) {
        if (p.backend == AiBackendKind::LocalWhisperCpp && p.localModelPath.isEmpty() &&
            !m_config.whisperModelPath.isEmpty()) {
            p.localModelPath = m_config.whisperModelPath;
        }
    }
}

void AppSettings::initialize(const QString& configPath) {
    AppConfig fresh;
    const int cores = QThread::idealThreadCount();
    fresh.maxConcurrency = std::clamp(cores > 0 ? cores / 2 : 2, 1, 4);
    fresh.defaultOutputDir = defaultMusicOutDir();
    m_config = std::move(fresh);

    if (!configPath.isEmpty()) {
        m_configPath = configPath;
    } else {
        m_configPath = QDir(dataDirectory()).filePath(QStringLiteral("settings.json"));
    }
    bool hadPlaintextSecrets = false;
    (void)load(&hadPlaintextSecrets);
    if (m_config.organizeOutputByMediaKind && m_config.outputArchiveMode == OutputArchiveMode::Flat) {
        m_config.outputArchiveMode = OutputArchiveMode::ByMediaKind;
    } else {
        m_config.organizeOutputByMediaKind = (m_config.outputArchiveMode == OutputArchiveMode::ByMediaKind);
    }
    ensureDefaultProfiles();
    if (configPath.isEmpty() && !QStandardPaths::isTestModeEnabled()) {
        if (hadPlaintextSecrets) {
            save();
        }
        applyLocalEnvironmentSecrets(m_config);
    }
    applyNetworkProxy();
}

void AppSettings::updateConfig(const AppConfig& cfg) {
    m_config = cfg;
    m_config.maxConcurrency = std::clamp(m_config.maxConcurrency, 1, 4);
    m_config.waveformCacheLimitMb = std::clamp(m_config.waveformCacheLimitMb, 50, 4096);
    m_config.seekStepSec = std::clamp(m_config.seekStepSec, 1, 30);
    m_config.silenceThresholdDb = std::clamp(m_config.silenceThresholdDb, -70.0, -10.0);
    m_config.silenceMinDurationSec = std::clamp(m_config.silenceMinDurationSec, 0.2, 5.0);
    m_config.aiRequestTimeoutSec = std::clamp(m_config.aiRequestTimeoutSec, 30, 600);
    m_config.asrChunkDurationSec = std::clamp(m_config.asrChunkDurationSec, 10, 45);
    m_config.subtitleMaxLineChars = std::clamp(m_config.subtitleMaxLineChars, 0, 80);
    m_config.subtitleMaxSegDurationSec = std::clamp(m_config.subtitleMaxSegDurationSec, 0.0, 30.0);
    m_config.customVideoCrf = std::clamp(m_config.customVideoCrf, 0, 40);
    m_config.ffmpegMaxThreads = std::clamp(m_config.ffmpegMaxThreads, 0, 32);
    m_config.recentFilesLimit = std::clamp(m_config.recentFilesLimit, 5, 50);
    m_config.snapshotFormat = (m_config.snapshotFormat.trimmed().toLower() == QStringLiteral("jpg"))
        ? QStringLiteral("jpg") : QStringLiteral("png");
    if (m_config.aiTranslateTargetLang.trimmed().isEmpty()) {
        m_config.aiTranslateTargetLang = QStringLiteral("英文");
    }
    m_config.autosaveIntervalMin = std::clamp(m_config.autosaveIntervalMin, 0, 30);
    m_config.logRetentionDays = std::clamp(m_config.logRetentionDays, 1, 90);
    while (m_config.recentFiles.size() > m_config.recentFilesLimit) {
        m_config.recentFiles.removeLast();
    }
    if (m_config.outputNameTemplate.trimmed().isEmpty()) {
        m_config.outputNameTemplate = QStringLiteral("{name}");
    }
    if (m_config.organizeOutputByMediaKind && m_config.outputArchiveMode == OutputArchiveMode::Flat) {
        m_config.outputArchiveMode = OutputArchiveMode::ByMediaKind;
    } else {
        m_config.organizeOutputByMediaKind = (m_config.outputArchiveMode == OutputArchiveMode::ByMediaKind);
    }
    ensureDefaultProfiles();
    for (const auto& p : m_config.aiProfiles) {
        if (p.backend == AiBackendKind::LocalWhisperCpp && !p.localModelPath.isEmpty()) {
            m_config.whisperModelPath = p.localModelPath;
            break;
        }
    }
    applyNetworkProxy();
    save();
}

void AppSettings::resetToDefaults() {
    AppConfig fresh;
    const int cores = QThread::idealThreadCount();
    fresh.maxConcurrency = std::clamp(cores > 0 ? cores / 2 : 2, 1, 4);
    fresh.defaultOutputDir = defaultMusicOutDir();
    m_config = std::move(fresh);
    if (m_config.organizeOutputByMediaKind && m_config.outputArchiveMode == OutputArchiveMode::Flat) {
        m_config.outputArchiveMode = OutputArchiveMode::ByMediaKind;
    } else {
        m_config.organizeOutputByMediaKind = (m_config.outputArchiveMode == OutputArchiveMode::ByMediaKind);
    }
    ensureDefaultProfiles();
    applyNetworkProxy();
    save();
}

bool AppSettings::exportConfigJson(const QString& filePath, bool includeSecrets) const {
    if (filePath.isEmpty()) {
        return false;
    }
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    QFile f(filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(QJsonDocument(serializeConfigToJson(m_config, includeSecrets, false)).toJson(QJsonDocument::Indented));
    return true;
}

bool AppSettings::importConfigJson(const QString& filePath, QString* errorOut) {
    QFile f(filePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("无法打开配置文件：%1").arg(filePath);
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        if (errorOut) *errorOut = QStringLiteral("配置文件格式无效（非 JSON 对象）。");
        return false;
    }
    AppConfig imported;
    const int cores = QThread::idealThreadCount();
    imported.maxConcurrency = std::clamp(cores > 0 ? cores / 2 : 2, 1, 4);
    imported.defaultOutputDir = defaultMusicOutDir();
    deserializeConfigFromJson(doc.object(), imported);
    updateConfig(imported);
    return true;
}

void AppSettings::applyNetworkProxy() const {
    if (m_config.networkProxyMode == NetworkProxyMode::Direct) {
        QNetworkProxyFactory::setUseSystemConfiguration(false);
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        return;
    }
    if (m_config.networkProxyMode == NetworkProxyMode::Custom) {
        QString raw = m_config.customProxyUrl.trimmed();
        if (!raw.isEmpty()) {
            if (!raw.contains(QStringLiteral("://"))) {
                raw.prepend(QStringLiteral("http://"));
            }
            const QUrl u(raw);
            if (u.isValid() && !u.host().isEmpty() && u.port() > 0) {
                QNetworkProxyFactory::setUseSystemConfiguration(false);
                const QString sch = u.scheme().toLower();
                const QNetworkProxy::ProxyType ptype =
                    (sch.startsWith(QStringLiteral("socks")))
                        ? QNetworkProxy::Socks5Proxy
                        : QNetworkProxy::HttpProxy;
                QNetworkProxy proxy(ptype, u.host(), static_cast<quint16>(u.port()), u.userName(), u.password());
                QNetworkProxy::setApplicationProxy(proxy);
                return;
            }
        }
    }
    QNetworkProxy::setApplicationProxy(QNetworkProxy::DefaultProxy);
    QNetworkProxyFactory::setUseSystemConfiguration(true);
}

void AppSettings::updateLayoutStates(const QString& windowGeometryBase64,
                                     const QString& mainSplitStateBase64,
                                     const QString& upperSplitStateBase64,
                                     const QString& centerSplitStateBase64) {
    m_config.windowGeometryBase64 = windowGeometryBase64;
    m_config.mainSplitStateBase64 = mainSplitStateBase64;
    m_config.upperSplitStateBase64 = upperSplitStateBase64;
    m_config.centerSplitStateBase64 = centerSplitStateBase64;
    save();
}

std::optional<AiModelProfile> AppSettings::findProfileById(const QString& id) const {
    for (const auto& p : m_config.aiProfiles) {
        if (p.id == id) return p;
    }
    return std::nullopt;
}

void AppSettings::addRecentFile(const QString& filePath) {
    const QString cleaned = QDir::cleanPath(filePath);
    m_config.recentFiles.removeAll(cleaned);
    m_config.recentFiles.prepend(cleaned);
    const int maxItems = std::clamp(m_config.recentFilesLimit, 5, 50);
    while (m_config.recentFiles.size() > maxItems) {
        m_config.recentFiles.removeLast();
    }
    save();
}

void AppSettings::clearRecentFiles() {
    m_config.recentFiles.clear();
    save();
}

bool AppSettings::load(bool* outFoundLegacyPlaintextSecrets) {
    QFile file(m_configPath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return false;
    }
    deserializeConfigFromJson(doc.object(), m_config, outFoundLegacyPlaintextSecrets);
    return true;
}

void AppSettings::save() const {
    if (m_configPath.isEmpty()) {
        return;
    }
    QDir().mkpath(QFileInfo(m_configPath).absolutePath());
    const QByteArray payload = QJsonDocument(serializeConfigToJson(m_config, true, true)).toJson(QJsonDocument::Indented);
    const QString tmpPath = m_configPath + QStringLiteral(".tmp");
    QFile file(tmpPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    if (file.write(payload) != payload.size() || !file.flush()) {
        file.close();
        QFile::remove(tmpPath);
        return;
    }
    file.close();
    QFile::remove(m_configPath);
    if (!QFile::rename(tmpPath, m_configPath)) {
        QFile::remove(tmpPath);
    }
}

QString AppSettings::protectSecretForLocalStorage(const QString& plainText) {
    const QString trimmed = plainText.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (trimmed.startsWith(QStringLiteral("dpapi:v1:"))) {
        return trimmed;
    }
#ifdef Q_OS_WIN
    const QByteArray utf8 = trimmed.toUtf8();
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(utf8.constData()));
    inBlob.cbData = static_cast<DWORD>(utf8.size());
    DATA_BLOB outBlob{};
    if (CryptProtectData(&inBlob, L"MultimediaWorkbenchAiKey", nullptr, nullptr, nullptr,
                         CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        const QByteArray encBytes(reinterpret_cast<const char*>(outBlob.pbData),
                                  static_cast<int>(outBlob.cbData));
        LocalFree(outBlob.pbData);
        return QStringLiteral("dpapi:v1:") + QString::fromLatin1(encBytes.toBase64());
    }
    MM_LOG_WARN("Security", QStringLiteral("CryptProtectData failed (err=%1), storing fallback").arg(GetLastError()));
#endif
    return trimmed;
}

QString AppSettings::unprotectSecretFromLocalStorage(const QString& storedText) {
    const QString trimmed = storedText.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (!trimmed.startsWith(QStringLiteral("dpapi:v1:"))) {
        return trimmed;
    }
#ifdef Q_OS_WIN
    const QByteArray raw = QByteArray::fromBase64(trimmed.mid(9).toLatin1());
    DATA_BLOB inBlob{};
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(raw.constData()));
    inBlob.cbData = static_cast<DWORD>(raw.size());
    DATA_BLOB outBlob{};
    if (CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr,
                           CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        const QString plain = QString::fromUtf8(reinterpret_cast<const char*>(outBlob.pbData),
                                                static_cast<int>(outBlob.cbData));
        SecureZeroMemory(outBlob.pbData, outBlob.cbData);
        LocalFree(outBlob.pbData);
        return plain;
    }
    MM_LOG_WARN("Security", QStringLiteral("CryptUnprotectData failed (err=%1)").arg(GetLastError()));
    return {};
#else
    return {};
#endif
}

bool AppSettings::areSettingFieldsEqual(const AppConfig& a, const AppConfig& b) {
    auto sameDouble = [](double x, double y) { return std::abs(x - y) < 1e-5; };
    auto sameStyle = [&sameDouble](const SubtitleBurnStyle& s1, const SubtitleBurnStyle& s2) {
        return s1.fontName == s2.fontName &&
               s1.fontSize == s2.fontSize &&
               s1.primaryColorHex == s2.primaryColorHex &&
               s1.secondaryColorHex == s2.secondaryColorHex &&
               s1.outlineColorHex == s2.outlineColorHex &&
               s1.backgroundEnabled == s2.backgroundEnabled &&
               s1.backgroundColorHex == s2.backgroundColorHex &&
               s1.backgroundOpacityPct == s2.backgroundOpacityPct &&
               sameDouble(s1.outlineWidth, s2.outlineWidth) &&
               sameDouble(s1.shadowDepth, s2.shadowDepth) &&
               s1.marginV == s2.marginV &&
               s1.alignment == s2.alignment &&
               s1.applyBilingualSecondaryColor == s2.applyBilingualSecondaryColor;
    };

    return a.maxConcurrency == b.maxConcurrency &&
           a.hwdecEnabled == b.hwdecEnabled &&
           a.waveformCacheLimitMb == b.waveformCacheLimitMb &&
           a.stereoWaveformEnabled == b.stereoWaveformEnabled &&
           a.zeroCrossingSnap == b.zeroCrossingSnap &&
           a.autoAddExportedToLibrary == b.autoAddExportedToLibrary &&
           a.autoSelectSingleExportedInLibrary == b.autoSelectSingleExportedInLibrary &&
           a.defaultOutputDir == b.defaultOutputDir &&
           a.whisperModelPath == b.whisperModelPath &&
           a.whisperLanguage == b.whisperLanguage &&
           a.aiProfiles == b.aiProfiles &&
           a.activeAsrProfileId == b.activeAsrProfileId &&
           a.activeLlmProfileId == b.activeLlmProfileId &&
           a.defaultAudioFormat == b.defaultAudioFormat &&
           a.defaultAudioBitrateKbps == b.defaultAudioBitrateKbps &&
           a.defaultConflictStrategy == b.defaultConflictStrategy &&
           a.exportToSourceDir == b.exportToSourceDir &&
           a.defaultLoudnessStandard == b.defaultLoudnessStandard &&
           a.defaultVideoQuality == b.defaultVideoQuality &&
           a.defaultVideoEncoder == b.defaultVideoEncoder &&
           a.defaultTwoPassLoudnorm == b.defaultTwoPassLoudnorm &&
           a.customVideoCrf == b.customVideoCrf &&
           a.ffmpegMaxThreads == b.ffmpegMaxThreads &&
           a.exportCompanionSrt == b.exportCompanionSrt &&
           a.uiTheme == b.uiTheme &&
           a.realtimeSpectrumEnabled == b.realtimeSpectrumEnabled &&
           a.playbackPitchCorrection == b.playbackPitchCorrection &&
           a.autoPlayOnLoad == b.autoPlayOnLoad &&
           a.autoLoadCompanionSubtitle == b.autoLoadCompanionSubtitle &&
           a.snapshotFormat == b.snapshotFormat &&
           a.snapshotSilentSave == b.snapshotSilentSave &&
           a.snapshotDir == b.snapshotDir &&
           sameStyle(a.defaultBurnStyle, b.defaultBurnStyle) &&
           a.seekStepSec == b.seekStepSec &&
           sameDouble(a.silenceThresholdDb, b.silenceThresholdDb) &&
           sameDouble(a.silenceMinDurationSec, b.silenceMinDurationSec) &&
           a.autoApplySubtitlesToVideo == b.autoApplySubtitlesToVideo &&
           a.aiRequestTimeoutSec == b.aiRequestTimeoutSec &&
           a.networkProxyMode == b.networkProxyMode &&
           a.customProxyUrl == b.customProxyUrl &&
           a.aiTranslateTargetLang == b.aiTranslateTargetLang &&
           a.asrChunkDurationSec == b.asrChunkDurationSec &&
           a.subtitleMaxLineChars == b.subtitleMaxLineChars &&
           sameDouble(a.subtitleMaxSegDurationSec, b.subtitleMaxSegDurationSec) &&
           a.aiGlossaryPrompt == b.aiGlossaryPrompt &&
           a.shortcutPreset == b.shortcutPreset &&
           a.autosaveIntervalMin == b.autosaveIntervalMin &&
           a.autoRestoreLastProject == b.autoRestoreLastProject &&
           a.beepOnQueueFinished == b.beepOnQueueFinished &&
           a.openFolderOnQueueFinished == b.openFolderOnQueueFinished &&
           a.confirmDeleteSegment == b.confirmDeleteSegment &&
           a.keepSelectionAfterExport == b.keepSelectionAfterExport &&
           a.recentFilesLimit == b.recentFilesLimit &&
           a.outputNameTemplate == b.outputNameTemplate &&
           a.outputArchiveMode == b.outputArchiveMode &&
           a.outputDirAudio == b.outputDirAudio &&
           a.outputDirVideoEdit == b.outputDirVideoEdit &&
           a.outputDirSubtitleBurn == b.outputDirSubtitleBurn &&
           a.outputDirConcat == b.outputDirConcat &&
           a.outputDirSplice == b.outputDirSplice &&
           a.customFfmpegPath == b.customFfmpegPath &&
           a.logRetentionDays == b.logRetentionDays;
}

} // namespace mm
