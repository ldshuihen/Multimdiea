#pragma once

#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace mm {

enum class MediaKind { Video, Audio };

struct AudioTrackInfo {
    int streamIndex = -1;
    int audioIndex = 0;
    QString codecName;
    int sampleRate = 0;
    int channels = 0;
    QString channelLayout;
    int64_t bitrateBps = 0;
    QString language;
    QString title;

    [[nodiscard]] QString displayLabel() const {
        QString parts = QString("#%1 %2").arg(audioIndex + 1).arg(codecName.toUpper());
        if (sampleRate > 0) parts += QString(" %1Hz").arg(sampleRate);
        if (channels > 0) parts += QString(" %1ch").arg(channels);
        if (!language.isEmpty() && language != QStringLiteral("und")) {
            parts += QString(" [%1]").arg(language);
        }
        if (!title.isEmpty()) parts += QString(" - %1").arg(title);
        return parts;
    }
};

struct VideoTrackInfo {
    int streamIndex = -1;
    QString codecName;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    int64_t bitrateBps = 0;
};

struct SubtitleTrackInfo {
    int streamIndex = -1;
    int subtitleIndex = 0;
    QString codecName;
    QString language;
    QString title;

    [[nodiscard]] QString displayLabel() const {
        QString s = QStringLiteral("#%1 %2").arg(subtitleIndex + 1).arg(codecName.toUpper());
        if (!language.isEmpty() && language != QStringLiteral("und")) {
            s += QStringLiteral(" [%1]").arg(language);
        }
        if (!title.isEmpty()) {
            s += QStringLiteral(" - %1").arg(title);
        }
        return s;
    }
};

struct MediaMetadata {
    QString title;
    QString artist;
    QString album;
    QString coverImagePath;
};

struct MediaAsset {
    QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString filePath;
    QString fileName;
    int64_t fileSize = 0;
    int64_t mtimeMs = 0;
    MediaKind kind = MediaKind::Video;
    QString formatName;
    double durationSec = 0.0;
    bool hasAudio = false;
    std::optional<VideoTrackInfo> videoTrack;
    std::vector<AudioTrackInfo> audioTracks;
    std::vector<SubtitleTrackInfo> subtitleTracks;
    MediaMetadata metadata;
};

struct PeakSample {
    float minL = 0.0f;
    float maxL = 0.0f;
    float rmsL = 0.0f;
    float minR = 0.0f;
    float maxR = 0.0f;
    float rmsR = 0.0f;

    [[nodiscard]] float combinedMin() const noexcept { return std::min(minL, minR); }
    [[nodiscard]] float combinedMax() const noexcept { return std::max(maxL, maxR); }
    [[nodiscard]] float combinedRms() const noexcept { return 0.5f * (rmsL + rmsR); }
};

struct WaveformData {
    QString assetId;
    int audioIndex = 0;
    int channels = 2;
    int peaksPerSecond = 100;
    std::vector<PeakSample> samples;
    bool isComplete = false;
};

struct ClipRegion {
    bool enabled = false;
    double startSec = 0.0;
    double endSec = 0.0;
};

struct SegmentMarker {
    QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString label;
    double startSec = 0.0;
    double endSec = 0.0;
    bool muted = false;
};

struct SubtitleSegment {
    int index = 0;
    double startSec = 0.0;
    double endSec = 0.0;
    QString text;
};

enum class AiBackendKind {
    LocalWhisperCpp,
    OpenAiAudioTranscription,
    QwenAudioChat,
    BaiduSpeechAsr,
    ByteDanceSpeechFlash,
    TencentCloudAsr,
    LlmTextOnly
};

struct AiModelProfile {
    QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString name;
    AiBackendKind backend = AiBackendKind::LocalWhisperCpp;
    QString baseUrl;
    QString apiKey;
    QString secretKey;
    QString modelName;
    QString localModelPath;
    QString language = QStringLiteral("auto");

    [[nodiscard]] bool supportsAsr() const noexcept {
        return backend != AiBackendKind::LlmTextOnly;
    }
    [[nodiscard]] bool supportsLlm() const noexcept {
        return backend == AiBackendKind::QwenAudioChat || backend == AiBackendKind::LlmTextOnly;
    }
    [[nodiscard]] bool requiresSecretKey() const noexcept {
        return backend == AiBackendKind::BaiduSpeechAsr ||
               backend == AiBackendKind::ByteDanceSpeechFlash ||
               backend == AiBackendKind::TencentCloudAsr;
    }
    [[nodiscard]] bool operator==(const AiModelProfile&) const = default;
};

enum class AudioOutputFormat { MP3, WAV, AAC, FLAC, OGG, OPUS };
enum class ConflictStrategy { Rename, Overwrite, Skip };
enum class ExportMode {
    AudioOnly,
    VideoTrimCopy,
    VideoMute,
    VideoMuxAudio,
    VideoBurnSubtitles,
    ConcatKeepAudio,
    ConcatKeepVideo,
    SpliceFilesAudio,
    SpliceFilesVideo,
    VideoTranscodeTransform,
    VideoSoftSubtitles,
    VideoToGif
};

struct SpliceSourceItem {
    QString filePath;
    QString displayName;
    int audioIndex = 0;
    double durationSec = 0.0;
    bool hasVideo = false;
    bool hasAudio = true;
    int videoWidth = 1280;
    int videoHeight = 720;
    double videoFps = 0.0;
};
enum class MuxAudioMode { ReplaceOriginal, MixWithOriginal };

enum class LoudnessStandard {
    PodcastOrWebMinus16,
    ShortVideoMinus14,
    BroadcastMinus23
};

enum class VideoQualityPreset {
    FastSmall,
    Balanced,
    HighQuality
};

enum class UiTheme {
    DarkObsidian,
    LightStudio
};

enum class ShortcutPreset {
    DefaultWorkbench,
    CapCutStyle,
    PremiereStyle
};

enum class OutputArchiveMode {
    Flat,
    ByMediaKind,
    ByExportType,
    CustomPerExportType
};

enum class VideoEncoderBackend {
    Auto,
    SoftwareX264,
    NvencH264,
    QsvH264,
    AmfH264,
    SoftwareX265,
    NvencHevc,
    QsvHevc,
    AmfHevc
};

[[nodiscard]] inline bool isHevcVideoEncoder(VideoEncoderBackend enc) {
    return enc == VideoEncoderBackend::SoftwareX265 ||
           enc == VideoEncoderBackend::NvencHevc ||
           enc == VideoEncoderBackend::QsvHevc ||
           enc == VideoEncoderBackend::AmfHevc;
}

[[nodiscard]] inline QString videoEncoderDisplayName(VideoEncoderBackend enc) {
    switch (enc) {
    case VideoEncoderBackend::Auto:         return QStringLiteral("自动选择 (优先 GPU 硬件加速 -> libx264)");
    case VideoEncoderBackend::SoftwareX264: return QStringLiteral("CPU 软编码 H.264 (libx264 最稳兼容)");
    case VideoEncoderBackend::NvencH264:    return QStringLiteral("NVIDIA GPU H.264 (h264_nvenc)");
    case VideoEncoderBackend::QsvH264:      return QStringLiteral("Intel 核显 H.264 (h264_qsv)");
    case VideoEncoderBackend::AmfH264:      return QStringLiteral("AMD GPU H.264 (h264_amf)");
    case VideoEncoderBackend::SoftwareX265: return QStringLiteral("CPU 软编码 H.265/HEVC (libx265 高压缩)");
    case VideoEncoderBackend::NvencHevc:    return QStringLiteral("NVIDIA GPU H.265 (hevc_nvenc)");
    case VideoEncoderBackend::QsvHevc:      return QStringLiteral("Intel 核显 H.265 (hevc_qsv)");
    case VideoEncoderBackend::AmfHevc:      return QStringLiteral("AMD GPU H.265 (hevc_amf)");
    }
    return QStringLiteral("自动选择");
}

[[nodiscard]] inline QString videoEncoderCodecName(VideoEncoderBackend enc) {
    switch (enc) {
    case VideoEncoderBackend::NvencH264:    return QStringLiteral("h264_nvenc");
    case VideoEncoderBackend::QsvH264:      return QStringLiteral("h264_qsv");
    case VideoEncoderBackend::AmfH264:      return QStringLiteral("h264_amf");
    case VideoEncoderBackend::SoftwareX265: return QStringLiteral("libx265");
    case VideoEncoderBackend::NvencHevc:    return QStringLiteral("hevc_nvenc");
    case VideoEncoderBackend::QsvHevc:      return QStringLiteral("hevc_qsv");
    case VideoEncoderBackend::AmfHevc:      return QStringLiteral("hevc_amf");
    case VideoEncoderBackend::Auto:
    case VideoEncoderBackend::SoftwareX264:
    default:
        return QStringLiteral("libx264");
    }
}

enum class NetworkProxyMode {
    System,
    Direct,
    Custom
};

struct SubtitleBurnStyle {
    QString fontName = QStringLiteral("Microsoft YaHei");
    int fontSize = 22;
    QString primaryColorHex = QStringLiteral("#FFFFFF");
    QString secondaryColorHex = QStringLiteral("#FACC15");
    QString outlineColorHex = QStringLiteral("#000000");
    bool backgroundEnabled = false;
    QString backgroundColorHex = QStringLiteral("#0F172A");
    int backgroundOpacityPct = 70;
    double outlineWidth = 2.0;
    double shadowDepth = 1.0;
    int marginV = 28;
    int alignment = 2;
    bool applyBilingualSecondaryColor = true;
    [[nodiscard]] bool operator==(const SubtitleBurnStyle&) const = default;
};

[[nodiscard]] inline int clampSubtitleAlignment(int alignment) {
    return (alignment >= 1 && alignment <= 9) ? alignment : 2;
}

[[nodiscard]] inline QString subtitleAlignmentDisplayName(int alignment) {
    switch (clampSubtitleAlignment(alignment)) {
    case 1: return QStringLiteral("底部居左");
    case 2: return QStringLiteral("底部居中 (标准)");
    case 3: return QStringLiteral("底部居右");
    case 4: return QStringLiteral("中部居左");
    case 5: return QStringLiteral("画面正中 (居中大字)");
    case 6: return QStringLiteral("中部居右");
    case 7: return QStringLiteral("顶部居左");
    case 8: return QStringLiteral("顶部居中");
    case 9: return QStringLiteral("顶部居右");
    }
    return QStringLiteral("底部居中 (标准)");
}

struct TranscodePreset {
    ExportMode exportMode = ExportMode::AudioOnly;
    AudioOutputFormat format = AudioOutputFormat::MP3;
    int audioIndex = 0;
    std::optional<int> bitrateKbps = 320;
    std::optional<int> sampleRate;
    std::optional<int> channels;
    int wavBitDepth = 16;

    // Audio DSP / filters
    bool normalizeLoudness = false;
    bool twoPassLoudnorm = true;
    LoudnessStandard loudnessStandard = LoudnessStandard::PodcastOrWebMinus16;
    bool denoiseAudio = false;
    bool highpassEnabled = false;
    double volumeDb = 0.0;
    double eqLowDb = 0.0;
    double eqMidDb = 0.0;
    double eqHighDb = 0.0;
    double tempo = 1.0;
    double fadeInSec = 0.0;
    double fadeOutSec = 0.0;

    // Video + external audio muxing / subtitle burn-in / multi-segment concat / file splice
    QString externalAudioPath;
    MuxAudioMode muxMode = MuxAudioMode::ReplaceOriginal;
    QString subtitleFilePath;
    SubtitleBurnStyle subtitleStyle;
    VideoQualityPreset videoQuality = VideoQualityPreset::Balanced;
    VideoEncoderBackend videoEncoder = VideoEncoderBackend::Auto;
    int customVideoCrf = 0;   // 0 = follow VideoQualityPreset, else 1..40
    int ffmpegMaxThreads = 0; // 0 = auto, else 1..32
    QString sourceAudioCodec;
    std::vector<SegmentMarker> keepSegments;
    double segmentCrossfadeSec = 0.0;
    std::vector<SpliceSourceItem> spliceSources;

    // Video resolution / FPS / rotation / watermark / GIF / soft-sub options
    int targetVideoWidth = 0;
    int targetVideoHeight = 0;
    int targetVideoFps = 0;
    int videoRotateDegrees = 0; // 0, 90, 180, 270 clockwise
    QString watermarkImagePath;
    int watermarkCorner = 1;    // 0=TopLeft, 1=TopRight, 2=BottomLeft, 3=BottomRight
    double watermarkOpacity = 0.85;
    bool softSubPreferMkv = false;

    // Output metadata & tags
    MediaMetadata metadata;

    // Range & output
    ClipRegion clip;
    QString outputDir;
    ConflictStrategy conflictStrategy = ConflictStrategy::Rename;
};

enum class TaskStatus { Queued, Running, Completed, Failed, Cancelled };

struct ConvertTask {
    QString taskId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString assetId;
    QString sourcePath;
    QString sourceName;
    QString outputPath;
    double expectedDurationSec = 0.0;
    TranscodePreset preset;
    TaskStatus status = TaskStatus::Queued;
    double progressPercent = 0.0;
    QString speedText;
    std::optional<int> etaSeconds;
    QString errorMessage;
};

[[nodiscard]] inline QString formatExtension(AudioOutputFormat fmt) {
    switch (fmt) {
    case AudioOutputFormat::MP3:  return QStringLiteral("mp3");
    case AudioOutputFormat::WAV:  return QStringLiteral("wav");
    case AudioOutputFormat::AAC:  return QStringLiteral("m4a");
    case AudioOutputFormat::FLAC: return QStringLiteral("flac");
    case AudioOutputFormat::OGG:  return QStringLiteral("ogg");
    case AudioOutputFormat::OPUS: return QStringLiteral("opus");
    }
    return QStringLiteral("mp3");
}

[[nodiscard]] inline QString formatDisplayName(AudioOutputFormat fmt) {
    switch (fmt) {
    case AudioOutputFormat::MP3:  return QStringLiteral("MP3 (libmp3lame)");
    case AudioOutputFormat::WAV:  return QStringLiteral("WAV (无损 PCM)");
    case AudioOutputFormat::AAC:  return QStringLiteral("M4A / AAC");
    case AudioOutputFormat::FLAC: return QStringLiteral("FLAC (无损压缩)");
    case AudioOutputFormat::OGG:  return QStringLiteral("OGG (Vorbis)");
    case AudioOutputFormat::OPUS: return QStringLiteral("OPUS");
    }
    return QStringLiteral("MP3");
}

[[nodiscard]] inline QString exportModeDisplayName(ExportMode mode) {
    switch (mode) {
    case ExportMode::AudioOnly:               return QStringLiteral("🎵 视频转音频 / 音频格式转换");
    case ExportMode::VideoTrimCopy:           return QStringLiteral("✂ 视频无损区间快剪 (秒级)");
    case ExportMode::VideoMute:               return QStringLiteral("🔇 视频去原声 (无损静音导出)");
    case ExportMode::VideoMuxAudio:           return QStringLiteral("🎙 音视频配音替换 / 双轨混音");
    case ExportMode::VideoBurnSubtitles:      return QStringLiteral("📝 视频硬字幕烧录 (画面内嵌)");
    case ExportMode::VideoSoftSubtitles:      return QStringLiteral("💬 视频软字幕无损封装 (秒级可开关)");
    case ExportMode::VideoTranscodeTransform: return QStringLiteral("🎬 视频压制 (分辨率 / 帧率 / 旋转 / 水印)");
    case ExportMode::VideoToGif:              return QStringLiteral("🎞 视频选区转高清 GIF 动图");
    case ExportMode::ConcatKeepAudio:         return QStringLiteral("🔗 去静音 / 时间轴拼合 (导出音频)");
    case ExportMode::ConcatKeepVideo:         return QStringLiteral("🔗 去静音 / 时间轴拼合 (导出视频)");
    case ExportMode::SpliceFilesAudio:        return QStringLiteral("📚 多文件顺序拼接 (导出音频)");
    case ExportMode::SpliceFilesVideo:        return QStringLiteral("📚 多文件顺序拼接 (导出视频)");
    }
    return QStringLiteral("视频转音频");
}

struct LoudnessReport {
    bool success = false;
    double integratedLufs = 0.0;
    double truePeakDbtp = 0.0;
    double loudnessRangeLu = 0.0;
    double thresholdLufs = 0.0;
    QString errorMessage;
};

[[nodiscard]] inline QString aiBackendDisplayName(AiBackendKind kind) {
    switch (kind) {
    case AiBackendKind::LocalWhisperCpp:          return QStringLiteral("本地 Whisper.cpp (离线 GGML)");
    case AiBackendKind::OpenAiAudioTranscription: return QStringLiteral("OpenAI 兼容语音转写 (/audio/transcriptions)");
    case AiBackendKind::QwenAudioChat:            return QStringLiteral("阿里云 Qwen 多模态音频 (/chat/completions)");
    case AiBackendKind::BaiduSpeechAsr:           return QStringLiteral("百度智能云语音识别 (vop.baidu.com)");
    case AiBackendKind::ByteDanceSpeechFlash:     return QStringLiteral("字节跳动豆包录音识别极速版 (openspeech)");
    case AiBackendKind::TencentCloudAsr:          return QStringLiteral("腾讯云语音识别 ASR (TC3-HMAC-SHA256)");
    case AiBackendKind::LlmTextOnly:              return QStringLiteral("大语言模型对话 (Ollama/豆包/文心/混元/Qwen)");
    }
    return QStringLiteral("本地 Whisper.cpp");
}

[[nodiscard]] inline QString loudnessStandardDisplayName(LoudnessStandard std) {
    switch (std) {
    case LoudnessStandard::PodcastOrWebMinus16: return QStringLiteral("播客 / 通用流媒体 (-16 LUFS)");
    case LoudnessStandard::ShortVideoMinus14:   return QStringLiteral("抖音 / B站 / 短视频 (-14 LUFS)");
    case LoudnessStandard::BroadcastMinus23:    return QStringLiteral("广电 EBU R128 规范 (-23 LUFS)");
    }
    return QStringLiteral("播客 / 通用流媒体 (-16 LUFS)");
}

[[nodiscard]] inline QString videoQualityDisplayName(VideoQualityPreset q) {
    switch (q) {
    case VideoQualityPreset::FastSmall:   return QStringLiteral("极速压缩 (veryfast · CRF 23)");
    case VideoQualityPreset::Balanced:    return QStringLiteral("标准均衡 (fast · CRF 20 · 推荐)");
    case VideoQualityPreset::HighQuality: return QStringLiteral("高清母版 (slow · CRF 17)");
    }
    return QStringLiteral("标准均衡 (fast · CRF 20 · 推荐)");
}

[[nodiscard]] inline QString networkProxyModeDisplayName(NetworkProxyMode mode) {
    switch (mode) {
    case NetworkProxyMode::System: return QStringLiteral("跟随系统代理");
    case NetworkProxyMode::Direct: return QStringLiteral("直连网络 (不使用代理)");
    case NetworkProxyMode::Custom: return QStringLiteral("自定义 HTTP / SOCKS5 代理");
    }
    return QStringLiteral("跟随系统代理");
}

[[nodiscard]] inline QString loudnormFilterSpec(LoudnessStandard std) {
    switch (std) {
    case LoudnessStandard::PodcastOrWebMinus16: return QStringLiteral("loudnorm=I=-16:TP=-1.5:LRA=11");
    case LoudnessStandard::ShortVideoMinus14:   return QStringLiteral("loudnorm=I=-14:TP=-1.0:LRA=9");
    case LoudnessStandard::BroadcastMinus23:    return QStringLiteral("loudnorm=I=-23:TP=-1.0:LRA=7");
    }
    return QStringLiteral("loudnorm=I=-16:TP=-1.5:LRA=11");
}

[[nodiscard]] inline QString normalizeHexRgb(const QString& hex, const QString& fallback = QStringLiteral("#FFFFFF")) {
    QString h = hex.trimmed();
    if (!h.startsWith(QLatin1Char('#'))) {
        h.prepend(QLatin1Char('#'));
    }
    if (h.length() != 7) {
        return fallback;
    }
    for (int i = 1; i < 7; ++i) {
        const QChar c = h[i].toUpper();
        if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
              (c >= QLatin1Char('A') && c <= QLatin1Char('F')))) {
            return fallback;
        }
    }
    return h.toUpper();
}

[[nodiscard]] inline QString rgbaHexToAssColor(const QString& hex,
                                               int opacityPct,
                                               const QString& fallback = QStringLiteral("#0F172A")) {
    const QString norm = normalizeHexRgb(hex, fallback);
    const QString rr = norm.mid(1, 2);
    const QString gg = norm.mid(3, 2);
    const QString bb = norm.mid(5, 2);
    const int pct = std::clamp(opacityPct, 0, 100);
    const int assAlpha = std::clamp(static_cast<int>(std::round((100 - pct) * 255.0 / 100.0)), 0, 255);
    const QString aa = QStringLiteral("%1").arg(assAlpha, 2, 16, QLatin1Char('0')).toUpper();
    return QStringLiteral("&H%1%2%3%4").arg(aa, bb, gg, rr);
}

[[nodiscard]] inline QString rgbHexToAssColor(const QString& hex, const QString& fallback = QStringLiteral("#FFFFFF")) {
    return rgbaHexToAssColor(hex, 100, fallback);
}

struct SubtitleAssRenderParams {
    QString fontName;
    int fontSize = 22;
    QString primaryColorAss;
    QString secondaryColorAss;
    QString outlineColorAss;
    QString backColorAss;
    int borderStyle = 1;
    double outlineWidth = 2.0;
    double shadowDepth = 1.0;
    int alignment = 2;
    int marginV = 28;
};

[[nodiscard]] inline SubtitleAssRenderParams resolveSubtitleAssRenderParams(const SubtitleBurnStyle& style) {
    SubtitleAssRenderParams p;
    p.fontName = style.fontName.trimmed();
    if (p.fontName.isEmpty()) p.fontName = QStringLiteral("Microsoft YaHei");
    p.fontName.remove(QLatin1Char('\''));
    p.fontName.remove(QLatin1Char(','));
    p.fontName.remove(QLatin1Char(':'));

    p.fontSize = std::clamp(style.fontSize, 10, 72);
    p.primaryColorAss = rgbaHexToAssColor(style.primaryColorHex, 100, QStringLiteral("#FFFFFF"));
    p.secondaryColorAss = rgbaHexToAssColor(style.secondaryColorHex, 100, QStringLiteral("#FACC15"));
    p.alignment = clampSubtitleAlignment(style.alignment);
    p.marginV = std::clamp(style.marginV, 0, 240);

    const int bgOpacity = std::clamp(style.backgroundOpacityPct, 0, 100);
    if (style.backgroundEnabled && bgOpacity > 0) {
        // ASS BorderStyle=3 paints the text background box using OutlineColour and pads with Outline.
        const QString boxAss = rgbaHexToAssColor(style.backgroundColorHex, bgOpacity, QStringLiteral("#0F172A"));
        p.borderStyle = 3;
        p.outlineColorAss = boxAss;
        p.backColorAss = boxAss;
        p.outlineWidth = std::clamp(style.outlineWidth + 4.0, 3.0, 10.0);
        p.shadowDepth = 0.0;
    } else {
        p.borderStyle = 1;
        p.outlineColorAss = rgbaHexToAssColor(style.outlineColorHex, 100, QStringLiteral("#000000"));
        p.backColorAss = QStringLiteral("&H64000000");
        p.outlineWidth = std::clamp(style.outlineWidth, 0.0, 6.0);
        p.shadowDepth = std::clamp(style.shadowDepth, 0.0, 6.0);
    }
    return p;
}

[[nodiscard]] inline QString buildSubtitleForceStyle(const SubtitleBurnStyle& style) {
    const SubtitleAssRenderParams p = resolveSubtitleAssRenderParams(style);
    return QStringLiteral(
        "FontName=%1,FontSize=%2,PrimaryColour=%3,SecondaryColour=%4,OutlineColour=%5,BackColour=%6,"
        "BorderStyle=%7,Outline=%8,Shadow=%9,Alignment=%10,MarginV=%11")
        .arg(p.fontName)
        .arg(p.fontSize)
        .arg(p.primaryColorAss, p.secondaryColorAss, p.outlineColorAss, p.backColorAss)
        .arg(p.borderStyle)
        .arg(p.outlineWidth, 0, 'f', 1)
        .arg(p.shadowDepth, 0, 'f', 1)
        .arg(p.alignment)
        .arg(p.marginV);
}

/**
 * @brief Shared audio DSP filter chain builder used by both live libmpv preview and FFmpeg export.
 */
[[nodiscard]] inline QStringList buildAudioDspFilters(const TranscodePreset& preset,
                                                        double expectedDurationSec,
                                                        bool includeExportOnlyFilters,
                                                        const QString& loudnormOverride = {}) {
    QStringList filters;
    if (preset.highpassEnabled) {
        filters << QStringLiteral("highpass=f=80");
    }
    if (std::abs(preset.eqLowDb) >= 0.2) {
        filters << QStringLiteral("equalizer=f=120:t=q:w=1.0:g=%1").arg(preset.eqLowDb, 0, 'f', 1);
    }
    if (std::abs(preset.eqMidDb) >= 0.2) {
        filters << QStringLiteral("equalizer=f=1000:t=q:w=1.0:g=%1").arg(preset.eqMidDb, 0, 'f', 1);
    }
    if (std::abs(preset.eqHighDb) >= 0.2) {
        filters << QStringLiteral("equalizer=f=8000:t=q:w=1.0:g=%1").arg(preset.eqHighDb, 0, 'f', 1);
    }
    if (std::abs(preset.volumeDb) >= 0.1) {
        filters << QStringLiteral("volume=%1dB").arg(preset.volumeDb, 0, 'f', 1);
    }
    if (preset.denoiseAudio) {
        filters << QStringLiteral("afftdn=nf=-25");
    }

    if (includeExportOnlyFilters) {
        if (std::abs(preset.tempo - 1.0) >= 0.01) {
            double rem = std::clamp(preset.tempo, 0.25, 4.0);
            while (rem < 0.5 - 1e-4) {
                filters << QStringLiteral("atempo=0.5");
                rem /= 0.5;
            }
            while (rem > 2.0 + 1e-4) {
                filters << QStringLiteral("atempo=2.0");
                rem /= 2.0;
            }
            if (std::abs(rem - 1.0) >= 0.01) {
                filters << QStringLiteral("atempo=%1").arg(rem, 0, 'f', 3);
            }
        }
        if (preset.normalizeLoudness && loudnormOverride != QStringLiteral("SKIP")) {
            filters << (loudnormOverride.isEmpty() ? loudnormFilterSpec(preset.loudnessStandard) : loudnormOverride);
        }
        if (preset.fadeInSec >= 0.05) {
            filters << QStringLiteral("afade=t=in:st=0:d=%1").arg(preset.fadeInSec, 0, 'f', 3);
        }
        if (preset.fadeOutSec >= 0.05 && expectedDurationSec > preset.fadeOutSec) {
            const double tempoAdjustedDur = expectedDurationSec / std::max(0.25, preset.tempo);
            const double fadeStart = std::max(0.0, tempoAdjustedDur - preset.fadeOutSec);
            filters << QStringLiteral("afade=t=out:st=%1:d=%2")
                           .arg(fadeStart, 0, 'f', 3)
                           .arg(preset.fadeOutSec, 0, 'f', 3);
        }
    }
    return filters;
}

[[nodiscard]] inline QString formatTimeMs(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    const int64_t totalMs = static_cast<int64_t>(seconds * 1000.0 + 0.5);
    const int64_t ms = totalMs % 1000;
    const int64_t totalSec = totalMs / 1000;
    const int64_t s = totalSec % 60;
    const int64_t m = (totalSec / 60) % 60;
    const int64_t h = totalSec / 3600;
    return QStringLiteral("%1:%2:%3.%4")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(ms, 3, 10, QLatin1Char('0'));
}

[[nodiscard]] inline QString formatSrtTime(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    const int64_t totalMs = static_cast<int64_t>(seconds * 1000.0 + 0.5);
    const int64_t ms = totalMs % 1000;
    const int64_t totalSec = totalMs / 1000;
    const int64_t s = totalSec % 60;
    const int64_t m = (totalSec / 60) % 60;
    const int64_t h = totalSec / 3600;
    return QStringLiteral("%1:%2:%3,%4")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(ms, 3, 10, QLatin1Char('0'));
}

[[nodiscard]] inline QString formatTimeShort(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    const int64_t totalSec = static_cast<int64_t>(seconds + 0.5);
    const int64_t s = totalSec % 60;
    const int64_t m = (totalSec / 60) % 60;
    const int64_t h = totalSec / 3600;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h, 2, 10, QLatin1Char('0'))
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

[[nodiscard]] inline double parseTimeText(const QString& text, bool* ok = nullptr) {
    const QString trimmed = text.trimmed();
    const QStringList parts = trimmed.split(QLatin1Char(':'));
    bool valid = false;
    double result = 0.0;

    if (parts.size() == 3) {
        bool okH = false, okM = false, okS = false;
        const int h = parts[0].toInt(&okH);
        const int m = parts[1].toInt(&okM);
        QString secStr = parts[2];
        secStr.replace(QLatin1Char(','), QLatin1Char('.'));
        const double s = secStr.toDouble(&okS);
        if (okH && okM && okS && h >= 0 && m >= 0 && m < 60 && s >= 0.0 && s < 60.0) {
            result = h * 3600.0 + m * 60.0 + s;
            valid = true;
        }
    } else if (parts.size() == 2) {
        bool okM = false, okS = false;
        const int m = parts[0].toInt(&okM);
        QString secStr = parts[1];
        secStr.replace(QLatin1Char(','), QLatin1Char('.'));
        const double s = secStr.toDouble(&okS);
        if (okM && okS && m >= 0 && s >= 0.0 && s < 60.0) {
            result = m * 60.0 + s;
            valid = true;
        }
    } else if (parts.size() == 1) {
        bool okS = false;
        QString secStr = parts[0];
        secStr.replace(QLatin1Char(','), QLatin1Char('.'));
        const double s = secStr.toDouble(&okS);
        if (okS && s >= 0.0) {
            result = s;
            valid = true;
        }
    }

    if (ok) *ok = valid;
    return result;
}

enum class SubtitleExportFormat {
    Srt,
    Vtt,
    Ass,
    Lrc,
    Sbv,
    Ttml,
    Json,
    Csv,
    Markdown,
    Txt
};

[[nodiscard]] inline QString subtitleFormatExtension(SubtitleExportFormat fmt) {
    switch (fmt) {
    case SubtitleExportFormat::Srt:      return QStringLiteral("srt");
    case SubtitleExportFormat::Vtt:      return QStringLiteral("vtt");
    case SubtitleExportFormat::Ass:      return QStringLiteral("ass");
    case SubtitleExportFormat::Lrc:      return QStringLiteral("lrc");
    case SubtitleExportFormat::Sbv:      return QStringLiteral("sbv");
    case SubtitleExportFormat::Ttml:     return QStringLiteral("ttml");
    case SubtitleExportFormat::Json:     return QStringLiteral("json");
    case SubtitleExportFormat::Csv:      return QStringLiteral("csv");
    case SubtitleExportFormat::Markdown: return QStringLiteral("md");
    case SubtitleExportFormat::Txt:      return QStringLiteral("txt");
    }
    return QStringLiteral("srt");
}

[[nodiscard]] inline QString subtitleFormatDisplayName(SubtitleExportFormat fmt) {
    switch (fmt) {
    case SubtitleExportFormat::Srt:      return QStringLiteral("SubRip 字幕 (.srt)");
    case SubtitleExportFormat::Vtt:      return QStringLiteral("WebVTT 网页字幕 (.vtt)");
    case SubtitleExportFormat::Ass:      return QStringLiteral("ASS 高级特效字幕 (.ass，含外观样式)");
    case SubtitleExportFormat::Lrc:      return QStringLiteral("LRC 同步歌词 (.lrc)");
    case SubtitleExportFormat::Sbv:      return QStringLiteral("YouTube SBV 字幕 (.sbv)");
    case SubtitleExportFormat::Ttml:     return QStringLiteral("TTML / XML 广电字幕 (.ttml)");
    case SubtitleExportFormat::Json:     return QStringLiteral("JSON 时间戳结构 (.json)");
    case SubtitleExportFormat::Csv:      return QStringLiteral("CSV 审校表格 (.csv，Excel 兼容)");
    case SubtitleExportFormat::Markdown: return QStringLiteral("Markdown 带时间戳文稿 (.md)");
    case SubtitleExportFormat::Txt:      return QStringLiteral("纯文本文稿 (.txt)");
    }
    return QStringLiteral("SubRip 字幕 (.srt)");
}

[[nodiscard]] inline bool isSupportedSubtitleExtension(const QString& suffix) {
    const QString s = suffix.trimmed().toLower();
    return s == QStringLiteral("srt") || s == QStringLiteral("vtt") ||
           s == QStringLiteral("ass") || s == QStringLiteral("ssa") ||
           s == QStringLiteral("lrc") || s == QStringLiteral("sbv") ||
           s == QStringLiteral("ttml") || s == QStringLiteral("dfxp") ||
           s == QStringLiteral("xml") || s == QStringLiteral("bcc") ||
           s == QStringLiteral("json") || s == QStringLiteral("csv");
}

[[nodiscard]] inline QString subtitleFileDialogFilter() {
    return QStringLiteral(
        "所有支持字幕 (*.srt *.vtt *.ass *.ssa *.lrc *.sbv *.ttml *.dfxp *.xml *.bcc *.json *.csv);;"
        "SubRip / WebVTT (*.srt *.vtt);;"
        "ASS / SSA 特效字幕 (*.ass *.ssa);;"
        "LRC 歌词 / SBV / TTML (*.lrc *.sbv *.ttml *.xml);;"
        "结构化字幕 (*.json *.bcc *.csv);;"
        "所有文件 (*.*)");
}

} // namespace mm

Q_DECLARE_METATYPE(mm::MediaAsset)
Q_DECLARE_METATYPE(mm::PeakSample)
Q_DECLARE_METATYPE(std::vector<mm::PeakSample>)
Q_DECLARE_METATYPE(mm::ConvertTask)
Q_DECLARE_METATYPE(mm::SegmentMarker)
Q_DECLARE_METATYPE(std::vector<mm::SegmentMarker>)
Q_DECLARE_METATYPE(mm::SubtitleSegment)
Q_DECLARE_METATYPE(std::vector<mm::SubtitleSegment>)
Q_DECLARE_METATYPE(mm::AiModelProfile)
