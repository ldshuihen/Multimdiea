#include "TranscodeQueue.hpp"
#include "AppLogger.hpp"
#include "AppSettings.hpp"
#include "MediaProbe.hpp"
#include "QueuePersistence.hpp"
#include "SpeechTranscriber.hpp"

#include <QCoreApplication>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QPointer>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace mm {

namespace {
void appendVideoCodecArgs(QStringList& args,
                          VideoQualityPreset quality,
                          VideoEncoderBackend encoder,
                          const QString& outputPath,
                          int presetCustomCrf = 0,
                          int presetMaxThreads = 0) {
    const VideoEncoderBackend effective =
        (encoder == VideoEncoderBackend::Auto) ? VideoEncoderBackend::SoftwareX264 : encoder;
    const bool hevc = isHevcVideoEncoder(effective);
    const auto& appCfg = AppSettings::instance().config();
    const int customCrf = (presetCustomCrf > 0) ? presetCustomCrf : appCfg.customVideoCrf;
    const QString customCrfStr = (customCrf > 0) ? QString::number(std::clamp(customCrf, 1, 40)) : QString();
    const int maxThreads = (presetMaxThreads > 0) ? presetMaxThreads : appCfg.ffmpegMaxThreads;

    if (effective == VideoEncoderBackend::NvencH264 || effective == VideoEncoderBackend::NvencHevc) {
        args << QStringLiteral("-c:v") << videoEncoderCodecName(effective)
             << QStringLiteral("-preset");
        switch (quality) {
        case VideoQualityPreset::FastSmall:
            args << QStringLiteral("p2") << QStringLiteral("-cq")
                 << (customCrfStr.isEmpty() ? (hevc ? QStringLiteral("28") : QStringLiteral("25")) : customCrfStr);
            break;
        case VideoQualityPreset::HighQuality:
            args << QStringLiteral("p6") << QStringLiteral("-cq")
                 << (customCrfStr.isEmpty() ? (hevc ? QStringLiteral("21") : QStringLiteral("18")) : customCrfStr);
            break;
        case VideoQualityPreset::Balanced:
        default:
            args << QStringLiteral("p4") << QStringLiteral("-cq")
                 << (customCrfStr.isEmpty() ? (hevc ? QStringLiteral("24") : QStringLiteral("21")) : customCrfStr);
            break;
        }
        args << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
    } else if (effective == VideoEncoderBackend::QsvH264 || effective == VideoEncoderBackend::QsvHevc) {
        args << QStringLiteral("-c:v") << videoEncoderCodecName(effective)
             << QStringLiteral("-preset");
        switch (quality) {
        case VideoQualityPreset::FastSmall:
            args << QStringLiteral("veryfast") << QStringLiteral("-global_quality")
                 << (customCrfStr.isEmpty() ? (hevc ? QStringLiteral("28") : QStringLiteral("25")) : customCrfStr);
            break;
        case VideoQualityPreset::HighQuality:
            args << QStringLiteral("slow") << QStringLiteral("-global_quality")
                 << (customCrfStr.isEmpty() ? (hevc ? QStringLiteral("21") : QStringLiteral("18")) : customCrfStr);
            break;
        case VideoQualityPreset::Balanced:
        default:
            args << QStringLiteral("medium") << QStringLiteral("-global_quality")
                 << (customCrfStr.isEmpty() ? (hevc ? QStringLiteral("24") : QStringLiteral("21")) : customCrfStr);
            break;
        }
        args << QStringLiteral("-pix_fmt") << QStringLiteral("nv12");
    } else if (effective == VideoEncoderBackend::AmfH264 || effective == VideoEncoderBackend::AmfHevc) {
        args << QStringLiteral("-c:v") << videoEncoderCodecName(effective)
             << QStringLiteral("-quality");
        const QString qp = !customCrfStr.isEmpty()
                               ? customCrfStr
                               : ((quality == VideoQualityPreset::FastSmall)
                                      ? (hevc ? QStringLiteral("28") : QStringLiteral("25"))
                                      : ((quality == VideoQualityPreset::HighQuality)
                                             ? (hevc ? QStringLiteral("21") : QStringLiteral("18"))
                                             : (hevc ? QStringLiteral("24") : QStringLiteral("21"))));
        args << (quality == VideoQualityPreset::FastSmall
                     ? QStringLiteral("speed")
                     : (quality == VideoQualityPreset::HighQuality ? QStringLiteral("quality") : QStringLiteral("balanced")))
             << QStringLiteral("-rc") << QStringLiteral("cqp")
             << QStringLiteral("-qp_i") << qp << QStringLiteral("-qp_p") << qp
             << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
    } else if (effective == VideoEncoderBackend::SoftwareX265) {
        args << QStringLiteral("-c:v") << QStringLiteral("libx265")
             << QStringLiteral("-preset");
        switch (quality) {
        case VideoQualityPreset::FastSmall:
            args << QStringLiteral("veryfast") << QStringLiteral("-crf")
                 << (customCrfStr.isEmpty() ? QStringLiteral("28") : customCrfStr);
            break;
        case VideoQualityPreset::HighQuality:
            args << QStringLiteral("slow") << QStringLiteral("-crf")
                 << (customCrfStr.isEmpty() ? QStringLiteral("20") : customCrfStr);
            break;
        case VideoQualityPreset::Balanced:
        default:
            args << QStringLiteral("medium") << QStringLiteral("-crf")
                 << (customCrfStr.isEmpty() ? QStringLiteral("24") : customCrfStr);
            break;
        }
        args << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
    } else {
        args << QStringLiteral("-c:v") << QStringLiteral("libx264")
             << QStringLiteral("-preset");
        switch (quality) {
        case VideoQualityPreset::FastSmall:
            args << QStringLiteral("veryfast") << QStringLiteral("-crf")
                 << (customCrfStr.isEmpty() ? QStringLiteral("23") : customCrfStr);
            break;
        case VideoQualityPreset::HighQuality:
            args << QStringLiteral("slow") << QStringLiteral("-crf")
                 << (customCrfStr.isEmpty() ? QStringLiteral("17") : customCrfStr);
            break;
        case VideoQualityPreset::Balanced:
        default:
            args << QStringLiteral("fast") << QStringLiteral("-crf")
                 << (customCrfStr.isEmpty() ? QStringLiteral("20") : customCrfStr);
            break;
        }
        args << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p");
    }

    if (maxThreads > 0) {
        args << QStringLiteral("-threads") << QString::number(std::clamp(maxThreads, 1, 32));
    }

    const QString ext = QFileInfo(outputPath).suffix().toLower();
    if (ext == QStringLiteral("mp4") || ext == QStringLiteral("mov") || ext == QStringLiteral("m4v")) {
        if (hevc) {
            args << QStringLiteral("-tag:v") << QStringLiteral("hvc1");
        }
        args << QStringLiteral("-movflags") << QStringLiteral("+faststart");
    }
}

void appendAudioCodecArgs(QStringList& args, const TranscodePreset& preset) {
    switch (preset.format) {
    case AudioOutputFormat::MP3:
        args << QStringLiteral("-c:a") << QStringLiteral("libmp3lame")
             << QStringLiteral("-id3v2_version") << QStringLiteral("3");
        if (preset.bitrateKbps.has_value()) {
            args << QStringLiteral("-b:a") << QStringLiteral("%1k").arg(*preset.bitrateKbps);
        }
        break;
    case AudioOutputFormat::WAV:
        args << QStringLiteral("-c:a")
             << (preset.wavBitDepth == 24 ? QStringLiteral("pcm_s24le") : QStringLiteral("pcm_s16le"));
        break;
    case AudioOutputFormat::AAC:
        args << QStringLiteral("-c:a") << QStringLiteral("aac");
        if (preset.bitrateKbps.has_value()) {
            args << QStringLiteral("-b:a") << QStringLiteral("%1k").arg(*preset.bitrateKbps);
        }
        break;
    case AudioOutputFormat::FLAC:
        args << QStringLiteral("-c:a") << QStringLiteral("flac")
             << QStringLiteral("-compression_level") << QStringLiteral("5");
        break;
    case AudioOutputFormat::OGG:
        args << QStringLiteral("-c:a") << QStringLiteral("libvorbis");
        if (preset.bitrateKbps.has_value()) {
            args << QStringLiteral("-b:a") << QStringLiteral("%1k").arg(*preset.bitrateKbps);
        }
        break;
    case AudioOutputFormat::OPUS:
        args << QStringLiteral("-c:a") << QStringLiteral("libopus");
        if (preset.bitrateKbps.has_value()) {
            args << QStringLiteral("-b:a") << QStringLiteral("%1k").arg(*preset.bitrateKbps);
        }
        break;
    }

    if (preset.sampleRate.has_value()) {
        args << QStringLiteral("-ar") << QString::number(*preset.sampleRate);
    }
    if (preset.channels.has_value()) {
        args << QStringLiteral("-ac") << QString::number(*preset.channels);
    }
    const int maxThreads = (preset.ffmpegMaxThreads > 0)
        ? preset.ffmpegMaxThreads
        : AppSettings::instance().config().ffmpegMaxThreads;
    if (maxThreads > 0) {
        args << QStringLiteral("-threads") << QString::number(std::clamp(maxThreads, 1, 32));
    }
}

void appendAudioChainFinish(QStringList& chains,
                            const QStringList& streamLabels,
                            const std::vector<double>& durations,
                            double crossfadeSec,
                            const QStringList& dspFilters) {
    const int n = static_cast<int>(streamLabels.size());
    if (n <= 0) return;

    bool canCrossfade = (crossfadeSec >= 0.05 && n >= 2 && static_cast<int>(durations.size()) == n);
    if (canCrossfade) {
        for (double d : durations) {
            if (d < 0.12) {
                canCrossfade = false;
                break;
            }
        }
    }

    QString joinedLabel;
    if (n == 1) {
        joinedLabel = streamLabels[0];
    } else if (canCrossfade) {
        double runningDur = durations[0];
        QString curLabel = streamLabels[0];
        for (int i = 1; i < n; ++i) {
            const double fadeDur = std::max(0.02, std::min({crossfadeSec, 0.4 * runningDur, 0.4 * durations[static_cast<std::size_t>(i)]}));
            const QString outName = (i == n - 1 && dspFilters.isEmpty())
                                        ? QStringLiteral("[outa]")
                                        : QStringLiteral("[xf%1]").arg(i);
            chains << QStringLiteral("%1%2acrossfade=d=%3:c1=tri:c2=tri%4")
                          .arg(curLabel, streamLabels[i])
                          .arg(fadeDur, 0, 'f', 3)
                          .arg(outName);
            runningDur += durations[static_cast<std::size_t>(i)] - fadeDur;
            curLabel = outName;
        }
        if (dspFilters.isEmpty()) {
            return;
        }
        joinedLabel = curLabel;
    } else {
        const QString inputs = streamLabels.join(QString());
        if (dspFilters.isEmpty()) {
            chains << QStringLiteral("%1concat=n=%2:v=0:a=1[outa]").arg(inputs).arg(n);
            return;
        }
        chains << QStringLiteral("%1concat=n=%2:v=0:a=1[aconcat]").arg(inputs).arg(n);
        joinedLabel = QStringLiteral("[aconcat]");
    }

    if (dspFilters.isEmpty()) {
        chains << QStringLiteral("%1anull[outa]").arg(joinedLabel);
    } else {
        chains << QStringLiteral("%1%2[outa]").arg(joinedLabel, dspFilters.join(QLatin1Char(',')));
    }
}
} // namespace

TranscodeQueueManager::TranscodeQueueManager(QObject* parent)
    : QObject(parent) {
    const int cores = QThread::idealThreadCount();
    m_maxConcurrency = std::clamp(cores > 0 ? cores / 2 : 2, 1, 4);
}

TranscodeQueueManager::~TranscodeQueueManager() {
    cancelAllAndWait();
    persistQueue();
}

void TranscodeQueueManager::setMaxConcurrency(int count) {
    m_maxConcurrency = std::clamp(count, 1, 4);
    scheduleNext();
}

void TranscodeQueueManager::restoreSavedQueue() {
    auto loaded = QueuePersistence::loadTasks();
    if (loaded.empty()) {
        return;
    }
    m_tasks = std::move(loaded);
    MM_LOG_INFO("Queue", QStringLiteral("Restored %1 saved tasks").arg(m_tasks.size()));
    emit queueChanged();
    scheduleNext();
}

void TranscodeQueueManager::persistQueue() const {
    if (m_persistenceEnabled) {
        QueuePersistence::saveTasks(m_tasks);
    }
}

QString TranscodeQueueManager::findFfmpegExecutable() {
    const QString customPath = AppSettings::instance().config().customFfmpegPath.trimmed();
    if (!customPath.isEmpty() && QFileInfo::exists(customPath) && QFileInfo(customPath).isFile()) {
        return customPath;
    }
    const QString appDirExe = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("ffmpeg.exe"));
    if (QFileInfo::exists(appDirExe)) {
        return appDirExe;
    }
    const QString inPath = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (!inPath.isEmpty()) {
        return inPath;
    }
    return QStringLiteral("ffmpeg");
}

std::vector<VideoEncoderBackend> TranscodeQueueManager::parseAvailableVideoEncoders(const QString& encodersOutput) {
    std::vector<VideoEncoderBackend> out;
    out.push_back(VideoEncoderBackend::SoftwareX264);
    if (encodersOutput.contains(QStringLiteral("h264_nvenc"))) out.push_back(VideoEncoderBackend::NvencH264);
    if (encodersOutput.contains(QStringLiteral("h264_qsv")))   out.push_back(VideoEncoderBackend::QsvH264);
    if (encodersOutput.contains(QStringLiteral("h264_amf")))   out.push_back(VideoEncoderBackend::AmfH264);
    if (encodersOutput.contains(QStringLiteral("libx265")))    out.push_back(VideoEncoderBackend::SoftwareX265);
    if (encodersOutput.contains(QStringLiteral("hevc_nvenc"))) out.push_back(VideoEncoderBackend::NvencHevc);
    if (encodersOutput.contains(QStringLiteral("hevc_qsv")))   out.push_back(VideoEncoderBackend::QsvHevc);
    if (encodersOutput.contains(QStringLiteral("hevc_amf")))   out.push_back(VideoEncoderBackend::AmfHevc);
    return out;
}

std::vector<VideoEncoderBackend> TranscodeQueueManager::detectAvailableVideoEncoders(bool probeHardware) {
    static QMutex cacheMutex;
    static bool cached = false;
    static std::vector<VideoEncoderBackend> cachedWorking;

    QMutexLocker locker(&cacheMutex);
    if (cached && probeHardware) {
        return cachedWorking;
    }

    const QString ffmpegExe = findFfmpegExecutable();
    QProcess encProc;
    encProc.start(ffmpegExe, {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")});
    QString encStdout;
    if (encProc.waitForFinished(3000)) {
        encStdout = QString::fromUtf8(encProc.readAllStandardOutput());
    }
    const auto candidates = parseAvailableVideoEncoders(encStdout);
    if (!probeHardware) {
        return candidates;
    }

    std::vector<VideoEncoderBackend> working;
    working.push_back(VideoEncoderBackend::SoftwareX264);
    for (VideoEncoderBackend cand : candidates) {
        if (cand == VideoEncoderBackend::SoftwareX264 ||
            cand == VideoEncoderBackend::SoftwareX265 ||
            cand == VideoEncoderBackend::Auto) {
            if (cand == VideoEncoderBackend::SoftwareX265) {
                working.push_back(cand);
            }
            continue;
        }
        QProcess probe;
        probe.start(ffmpegExe, {
            QStringLiteral("-hide_banner"), QStringLiteral("-y"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("color=c=black:s=64x64:d=0.1"),
            QStringLiteral("-c:v"), videoEncoderCodecName(cand),
            QStringLiteral("-f"), QStringLiteral("null"),
            QStringLiteral("-")
        });
        if (probe.waitForFinished(3000) && probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0) {
            working.push_back(cand);
        }
    }
    cachedWorking = working;
    cached = true;
    return cachedWorking;
}

VideoEncoderBackend TranscodeQueueManager::resolveEffectiveVideoEncoder(VideoEncoderBackend requested,
                                                                        bool probeHardware) {
    if (requested != VideoEncoderBackend::Auto) {
        return requested;
    }
    const auto avail = detectAvailableVideoEncoders(probeHardware);
    for (VideoEncoderBackend cand : {VideoEncoderBackend::NvencH264,
                                     VideoEncoderBackend::QsvH264,
                                     VideoEncoderBackend::AmfH264}) {
        if (std::find(avail.begin(), avail.end(), cand) != avail.end()) {
            return cand;
        }
    }
    return VideoEncoderBackend::SoftwareX264;
}

bool TranscodeQueueManager::isMp4CopyCompatibleAudioCodec(const QString& codecName,
                                                          const QString& sourceExt) {
    const QString c = codecName.trimmed().toLower();
    if (!c.isEmpty()) {
        if (c == QStringLiteral("aac") || c == QStringLiteral("mp3") ||
            c == QStringLiteral("mp2") || c == QStringLiteral("alac") ||
            c == QStringLiteral("ac3") || c == QStringLiteral("eac3")) {
            return true;
        }
        if (c == QStringLiteral("opus") || c == QStringLiteral("vorbis") ||
            c == QStringLiteral("flac") || c.startsWith(QStringLiteral("pcm_")) ||
            c.startsWith(QStringLiteral("wma"))) {
            return false;
        }
    }
    const QString ext = sourceExt.trimmed().toLower();
    if (ext == QStringLiteral("webm") || ext == QStringLiteral("ogv") ||
        ext == QStringLiteral("avi") || ext == QStringLiteral("wmv") ||
        ext == QStringLiteral("flv") || ext == QStringLiteral("vob")) {
        return false;
    }
    return true;
}

QString TranscodeQueueManager::escapeSubtitleFilterPath(const QString& subtitlePath) {
    QString p = QDir::fromNativeSeparators(subtitlePath);
    p.replace(QStringLiteral("\\"), QStringLiteral("/"));
    p.replace(QStringLiteral(":"), QStringLiteral("\\:"));
    p.replace(QStringLiteral("'"), QStringLiteral("\\'"));
    return p;
}

QString TranscodeQueueManager::parseLoudnormTwoPassFilter(const QString& ffmpegStderr, LoudnessStandard std) {
    const int lastClose = ffmpegStderr.lastIndexOf(QLatin1Char('}'));
    if (lastClose < 0) return {};
    const int openIdx = ffmpegStderr.lastIndexOf(QLatin1Char('{'), lastClose);
    if (openIdx < 0) return {};

    const QByteArray jsonSlice = ffmpegStderr.mid(openIdx, lastClose - openIdx + 1).toUtf8();
    const QJsonDocument doc = QJsonDocument::fromJson(jsonSlice);
    if (!doc.isObject()) return {};
    const QJsonObject obj = doc.object();

    const QString measuredI = obj[QStringLiteral("input_i")].toString().trimmed();
    const QString measuredTp = obj[QStringLiteral("input_tp")].toString().trimmed();
    const QString measuredLra = obj[QStringLiteral("input_lra")].toString().trimmed();
    const QString measuredThresh = obj[QStringLiteral("input_thresh")].toString().trimmed();
    const QString targetOffset = obj[QStringLiteral("target_offset")].toString().trimmed();
    if (measuredI.isEmpty() || measuredTp.isEmpty() || measuredLra.isEmpty() ||
        measuredThresh.isEmpty() || targetOffset.isEmpty()) {
        return {};
    }

    return QStringLiteral("%1:measured_I=%2:measured_TP=%3:measured_LRA=%4:measured_thresh=%5:offset=%6:linear=true")
        .arg(loudnormFilterSpec(std), measuredI, measuredTp, measuredLra, measuredThresh, targetOffset);
}

LoudnessReport TranscodeQueueManager::parseLoudnormReport(const QString& ffmpegStderr) {
    LoudnessReport rep;
    const int lastClose = ffmpegStderr.lastIndexOf(QLatin1Char('}'));
    if (lastClose < 0) {
        rep.errorMessage = QStringLiteral("未检测到 loudnorm JSON 测量输出");
        return rep;
    }
    const int openIdx = ffmpegStderr.lastIndexOf(QLatin1Char('{'), lastClose);
    if (openIdx < 0) {
        rep.errorMessage = QStringLiteral("loudnorm JSON 输出格式无效");
        return rep;
    }
    const QByteArray jsonSlice = ffmpegStderr.mid(openIdx, lastClose - openIdx + 1).toUtf8();
    const QJsonDocument doc = QJsonDocument::fromJson(jsonSlice);
    if (!doc.isObject()) {
        rep.errorMessage = QStringLiteral("loudnorm JSON 解析失败");
        return rep;
    }
    const QJsonObject obj = doc.object();
    bool okI = false, okTp = false, okLra = false, okTh = false;
    rep.integratedLufs = obj[QStringLiteral("input_i")].toString().toDouble(&okI);
    rep.truePeakDbtp = obj[QStringLiteral("input_tp")].toString().toDouble(&okTp);
    rep.loudnessRangeLu = obj[QStringLiteral("input_lra")].toString().toDouble(&okLra);
    rep.thresholdLufs = obj[QStringLiteral("input_thresh")].toString().toDouble(&okTh);
    if (!okI || !okTp) {
        rep.errorMessage = QStringLiteral("无法读取有效响度指标（可能音频为纯静音）");
        return rep;
    }
    rep.success = true;
    return rep;
}

LoudnessReport TranscodeQueueManager::measureAudioLoudness(const QString& mediaPath,
                                                           int audioIndex,
                                                           const ClipRegion& clip,
                                                           LoudnessStandard std) {
    LoudnessReport rep;
    if (!QFileInfo::exists(mediaPath)) {
        rep.errorMessage = QStringLiteral("媒体文件不存在");
        return rep;
    }
    QStringList args;
    args << QStringLiteral("-hide_banner") << QStringLiteral("-y");
    if (clip.enabled && clip.endSec > clip.startSec + 0.05) {
        args << QStringLiteral("-ss") << QString::number(clip.startSec, 'f', 3)
             << QStringLiteral("-t") << QString::number(clip.endSec - clip.startSec, 'f', 3);
    }
#ifdef Q_OS_WIN
    const QString nullSink = QStringLiteral("NUL");
#else
    const QString nullSink = QStringLiteral("/dev/null");
#endif
    args << QStringLiteral("-i") << mediaPath
         << QStringLiteral("-vn") << QStringLiteral("-sn") << QStringLiteral("-dn")
         << QStringLiteral("-map") << QStringLiteral("0:a:%1").arg(std::max(0, audioIndex))
         << QStringLiteral("-af") << (loudnormFilterSpec(std) + QStringLiteral(":print_format=json"))
         << QStringLiteral("-f") << QStringLiteral("null")
         << nullSink;

    QProcess proc;
    proc.start(findFfmpegExecutable(), args);
    if (!proc.waitForFinished(90000)) {
        proc.kill();
        rep.errorMessage = QStringLiteral("响度测量超时");
        return rep;
    }
    const QString stderrText = QString::fromUtf8(proc.readAllStandardError());
    if (proc.exitCode() != 0) {
        rep.errorMessage = stderrText.trimmed().isEmpty()
            ? QStringLiteral("FFmpeg 响度测量失败 (exitCode=%1)").arg(proc.exitCode())
            : stderrText.right(300);
        return rep;
    }
    return parseLoudnormReport(stderrText);
}

bool TranscodeQueueManager::extractEmbeddedSubtitleToSrt(const QString& mediaPath,
                                                         int subtitleOrderIndex,
                                                         QString& outSrtContent,
                                                         QString* errorOut) {
    outSrtContent.clear();
    if (!QFileInfo::exists(mediaPath)) {
        if (errorOut) *errorOut = QStringLiteral("文件不存在");
        return false;
    }
    QStringList args;
    args << QStringLiteral("-hide_banner")
         << QStringLiteral("-y")
         << QStringLiteral("-i") << mediaPath
         << QStringLiteral("-map") << QStringLiteral("0:s:%1").arg(std::max(0, subtitleOrderIndex))
         << QStringLiteral("-f") << QStringLiteral("srt")
         << QStringLiteral("pipe:1");

    QProcess proc;
    proc.start(findFfmpegExecutable(), args);
    if (!proc.waitForFinished(30000)) {
        proc.kill();
        if (errorOut) *errorOut = QStringLiteral("提取内置字幕超时");
        return false;
    }
    if (proc.exitCode() != 0) {
        const QString errText = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (errorOut) {
            *errorOut = errText.isEmpty()
                ? QStringLiteral("无法将该内置字幕轨提取为文本 SRT（可能为图形字幕 PGS/DVDSub）")
                : errText.right(260);
        }
        return false;
    }
    outSrtContent = QString::fromUtf8(proc.readAllStandardOutput());
    if (outSrtContent.trimmed().isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("内置字幕轨内容为空");
        return false;
    }
    return true;
}

QStringList TranscodeQueueManager::buildVideoTransformFilters(const TranscodePreset& preset) {
    QStringList vf;
    const int rot = ((preset.videoRotateDegrees % 360) + 360) % 360;
    if (rot == 90) {
        vf << QStringLiteral("transpose=1");
    } else if (rot == 180) {
        vf << QStringLiteral("transpose=1,transpose=1");
    } else if (rot == 270) {
        vf << QStringLiteral("transpose=2");
    }
    if (preset.targetVideoWidth > 0 && preset.targetVideoHeight > 0) {
        const int tw = (preset.targetVideoWidth / 2) * 2;
        const int th = (preset.targetVideoHeight / 2) * 2;
        vf << QStringLiteral("scale=%1:%2:force_original_aspect_ratio=decrease").arg(tw).arg(th)
           << QStringLiteral("pad=%1:%2:(ow-iw)/2:(oh-ih)/2").arg(tw).arg(th);
    } else if (preset.targetVideoWidth > 0) {
        const int tw = (preset.targetVideoWidth / 2) * 2;
        vf << QStringLiteral("scale=%1:-2").arg(tw);
    } else if (preset.targetVideoHeight > 0) {
        const int th = (preset.targetVideoHeight / 2) * 2;
        vf << QStringLiteral("scale=-2:%1").arg(th);
    }
    if (preset.targetVideoFps > 0) {
        vf << QStringLiteral("fps=%1").arg(std::clamp(preset.targetVideoFps, 1, 120));
    }
    return vf;
}

QString TranscodeQueueManager::prepareStyledSubtitleContent(const QString& subContent,
                                                            const SubtitleBurnStyle& style) {
    std::vector<SubtitleSegment> segments = SpeechTranscriber::parseSubtitleText(subContent);
    if (segments.empty()) {
        return subContent;
    }

    const QString primaryHex = normalizeHexRgb(style.primaryColorHex, QStringLiteral("#FFFFFF"));
    const QString secondaryHex = normalizeHexRgb(style.secondaryColorHex, QStringLiteral("#FACC15"));
    const bool applySecondary = style.applyBilingualSecondaryColor && (secondaryHex != primaryHex);

    for (auto& seg : segments) {
        if (!applySecondary) {
            continue;
        }
        // Skip cues that already contain inline styling tags.
        if (seg.text.contains(QStringLiteral("<font"), Qt::CaseInsensitive)) {
            continue;
        }
        QStringList lines = seg.text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        if (lines.size() == 1 && lines[0].contains(QStringLiteral(" | "))) {
            const int sepIdx = lines[0].indexOf(QStringLiteral(" | "));
            const QString line1 = lines[0].left(sepIdx).trimmed();
            const QString line2 = lines[0].mid(sepIdx + 3).trimmed();
            if (!line1.isEmpty() && !line2.isEmpty()) {
                lines = QStringList{line1, line2};
            }
        }
        if (lines.size() >= 2) {
            for (int i = 1; i < lines.size(); ++i) {
                lines[i] = QStringLiteral("<font color=\"%1\">%2</font>").arg(secondaryHex, lines[i]);
            }
            seg.text = lines.join(QLatin1Char('\n'));
        }
    }

    return SpeechTranscriber::formatAsSrt(segments);
}

QString TranscodeQueueManager::formatOutputBaseName(const QString& baseName,
                                                    const QString& suffixTag,
                                                    const QString& ext,
                                                    const QString& nameTemplate) {
    QString tpl = nameTemplate.trimmed();
    if (tpl.isEmpty() || tpl == QStringLiteral("{name}")) {
        return baseName + suffixTag;
    }
    QString modeTag = suffixTag;
    if (modeTag.startsWith(QLatin1Char('_'))) {
        modeTag = modeTag.mid(1);
    }
    if (modeTag.isEmpty()) {
        modeTag = ext.toLower();
    }
    QString result = tpl;
    result.replace(QStringLiteral("{name}"), baseName, Qt::CaseInsensitive);
    result.replace(QStringLiteral("{format}"), ext.toLower(), Qt::CaseInsensitive);
    result.replace(QStringLiteral("{ext}"), ext.toLower(), Qt::CaseInsensitive);
    result.replace(QStringLiteral("{date}"), QDate::currentDate().toString(QStringLiteral("yyyyMMdd")), Qt::CaseInsensitive);
    result.replace(QStringLiteral("{mode}"), modeTag, Qt::CaseInsensitive);

    static const QString kIllegal = QStringLiteral("\\/:*?\"<>|");
    for (const QChar ch : kIllegal) {
        result.replace(ch, QLatin1Char('_'));
    }
    result = result.trimmed();
    return result.isEmpty() ? (baseName + suffixTag) : result;
}

QString TranscodeQueueManager::exportTypeSubfolderName(ExportMode mode) {
    switch (mode) {
    case ExportMode::AudioOnly:               return QStringLiteral("音频导出");
    case ExportMode::VideoTrimCopy:           return QStringLiteral("视频快剪");
    case ExportMode::VideoMute:               return QStringLiteral("视频静音");
    case ExportMode::VideoMuxAudio:           return QStringLiteral("音画合成");
    case ExportMode::VideoBurnSubtitles:      return QStringLiteral("字幕烧录");
    case ExportMode::VideoSoftSubtitles:      return QStringLiteral("软字幕封装");
    case ExportMode::VideoTranscodeTransform: return QStringLiteral("视频压制");
    case ExportMode::VideoToGif:              return QStringLiteral("GIF动图");
    case ExportMode::ConcatKeepAudio:
    case ExportMode::ConcatKeepVideo:         return QStringLiteral("时间轴拼合");
    case ExportMode::SpliceFilesAudio:
    case ExportMode::SpliceFilesVideo:        return QStringLiteral("多文件拼接");
    }
    return QStringLiteral("其他导出");
}

QString TranscodeQueueManager::resolveOutputDirectoryForMode(const QString& baseDir, ExportMode mode) {
    const AppConfig& appCfg = AppSettings::instance().config();
    const bool isAudioOutput = (mode == ExportMode::AudioOnly ||
                                mode == ExportMode::ConcatKeepAudio ||
                                mode == ExportMode::SpliceFilesAudio);
    const OutputArchiveMode archiveMode =
        (appCfg.outputArchiveMode == OutputArchiveMode::Flat && appCfg.organizeOutputByMediaKind)
            ? OutputArchiveMode::ByMediaKind
            : appCfg.outputArchiveMode;

    if (archiveMode == OutputArchiveMode::ByMediaKind) {
        return QDir(baseDir).filePath(isAudioOutput ? QStringLiteral("Audio") : QStringLiteral("Video"));
    }
    if (archiveMode == OutputArchiveMode::ByExportType) {
        return QDir(baseDir).filePath(exportTypeSubfolderName(mode));
    }
    if (archiveMode == OutputArchiveMode::CustomPerExportType) {
        QString customDir;
        switch (mode) {
        case ExportMode::AudioOnly:
            customDir = appCfg.outputDirAudio.trimmed();
            break;
        case ExportMode::VideoTrimCopy:
        case ExportMode::VideoMute:
        case ExportMode::VideoMuxAudio:
        case ExportMode::VideoTranscodeTransform:
        case ExportMode::VideoToGif:
            customDir = appCfg.outputDirVideoEdit.trimmed();
            break;
        case ExportMode::VideoBurnSubtitles:
        case ExportMode::VideoSoftSubtitles:
            customDir = appCfg.outputDirSubtitleBurn.trimmed();
            break;
        case ExportMode::ConcatKeepAudio:
        case ExportMode::ConcatKeepVideo:
            customDir = appCfg.outputDirConcat.trimmed();
            break;
        case ExportMode::SpliceFilesAudio:
        case ExportMode::SpliceFilesVideo:
            customDir = appCfg.outputDirSplice.trimmed();
            break;
        }
        if (!customDir.isEmpty()) {
            return customDir;
        }
    }
    return baseDir;
}

QString TranscodeQueueManager::resolveFinalOutputPath(const MediaAsset& asset,
                                                      const TranscodePreset& preset,
                                                      const QSet<QString>& reservedPaths) {
    const QFileInfo srcInfo(asset.filePath);
    const QString baseName = srcInfo.completeBaseName();
    const QString baseDir = preset.outputDir.isEmpty() ? srcInfo.absolutePath() : preset.outputDir;
    const QString targetDir = resolveOutputDirectoryForMode(baseDir, preset.exportMode);

    const bool isAudioOutput = (preset.exportMode == ExportMode::AudioOnly ||
                                preset.exportMode == ExportMode::ConcatKeepAudio ||
                                preset.exportMode == ExportMode::SpliceFilesAudio);
    const AppConfig& appCfg = AppSettings::instance().config();
    QDir().mkpath(targetDir);

    QString ext;
    QString suffixTag;
    if (isAudioOutput) {
        ext = formatExtension(preset.format);
        if (preset.exportMode == ExportMode::ConcatKeepAudio) {
            suffixTag = QStringLiteral("_concat");
        } else if (preset.exportMode == ExportMode::SpliceFilesAudio) {
            suffixTag = QStringLiteral("_splice");
        } else if (preset.clip.enabled && preset.clip.endSec > preset.clip.startSec) {
            suffixTag = QStringLiteral("_clip");
        }
    } else if (preset.exportMode == ExportMode::VideoToGif) {
        ext = QStringLiteral("gif");
        suffixTag = QStringLiteral("_gif");
    } else {
        ext = srcInfo.suffix().toLower();
        if (preset.exportMode == ExportMode::VideoSoftSubtitles && preset.softSubPreferMkv) {
            ext = QStringLiteral("mkv");
        } else {
            const bool needMp4Fallback = ext.isEmpty() ||
                                        ((preset.exportMode == ExportMode::VideoMuxAudio ||
                                          preset.exportMode == ExportMode::VideoBurnSubtitles ||
                                          preset.exportMode == ExportMode::VideoSoftSubtitles ||
                                          preset.exportMode == ExportMode::VideoTranscodeTransform ||
                                          preset.exportMode == ExportMode::ConcatKeepVideo ||
                                          preset.exportMode == ExportMode::SpliceFilesVideo) &&
                                         ext != QStringLiteral("mp4") &&
                                         ext != QStringLiteral("mkv") &&
                                         ext != QStringLiteral("mov"));
            if (needMp4Fallback) {
                ext = QStringLiteral("mp4");
            }
        }
        if (preset.exportMode == ExportMode::VideoTrimCopy) suffixTag = QStringLiteral("_trim");
        else if (preset.exportMode == ExportMode::VideoMute) suffixTag = QStringLiteral("_mute");
        else if (preset.exportMode == ExportMode::VideoMuxAudio) suffixTag = QStringLiteral("_mux");
        else if (preset.exportMode == ExportMode::VideoBurnSubtitles) suffixTag = QStringLiteral("_sub");
        else if (preset.exportMode == ExportMode::VideoSoftSubtitles) suffixTag = QStringLiteral("_softsub");
        else if (preset.exportMode == ExportMode::VideoTranscodeTransform) suffixTag = QStringLiteral("_transcode");
        else if (preset.exportMode == ExportMode::ConcatKeepVideo) suffixTag = QStringLiteral("_concat");
        else if (preset.exportMode == ExportMode::SpliceFilesVideo) suffixTag = QStringLiteral("_splice");
    }

    const QString renderedBase = formatOutputBaseName(baseName, suffixTag, ext, appCfg.outputNameTemplate);
    QString candidate = QDir(targetDir).filePath(QStringLiteral("%1.%2").arg(renderedBase, ext));

    auto isTaken = [&](const QString& path) {
        return QFileInfo::exists(path) || reservedPaths.contains(QDir::cleanPath(path));
    };

    if (preset.conflictStrategy == ConflictStrategy::Rename) {
        int index = 1;
        const QFileInfo candInfo(candidate);
        const QString stem = candInfo.completeBaseName();
        while (isTaken(candidate)) {
            candidate = QDir(targetDir).filePath(QStringLiteral("%1_(%2).%3").arg(stem).arg(index).arg(ext));
            ++index;
        }
    }
    return candidate;
}

QString TranscodeQueueManager::buildTempPartPath(const QString& finalOutputPath) {
    const QFileInfo fi(finalOutputPath);
    return QDir(fi.absolutePath()).filePath(
        QStringLiteral("%1.part.%2").arg(fi.completeBaseName(), fi.suffix()));
}

QString TranscodeQueueManager::buildConcatFilterScript(const ConvertTask& task,
                                                       bool sourceHasVideoAudio) {
    const auto& preset = task.preset;
    std::vector<SegmentMarker> validSegs;
    for (const auto& s : preset.keepSegments) {
        if (s.endSec > s.startSec + 0.05) {
            validSegs.push_back(s);
        }
    }
    if (validSegs.empty()) {
        return {};
    }

    QStringList chains;
    QString concatInputs;
    const int n = static_cast<int>(validSegs.size());

    if (preset.exportMode == ExportMode::ConcatKeepAudio) {
        QStringList labels;
        std::vector<double> durs;
        labels.reserve(n);
        durs.reserve(n);
        for (int i = 0; i < n; ++i) {
            const auto& s = validSegs[static_cast<std::size_t>(i)];
            const QString lbl = QStringLiteral("[a%1]").arg(i);
            const QString volMute = s.muted ? QStringLiteral(",volume=0") : QString();
            chains << QStringLiteral("[0:a:%1]atrim=start=%2:end=%3,asetpts=PTS-STARTPTS,"
                                     "aresample=44100:async=1,aformat=sample_fmts=fltp:channel_layouts=stereo%4%5")
                          .arg(preset.audioIndex)
                          .arg(s.startSec, 0, 'f', 3)
                          .arg(s.endSec, 0, 'f', 3)
                          .arg(volMute, lbl);
            labels << lbl;
            durs.push_back(s.endSec - s.startSec);
        }
        const QStringList dspFilters = buildAudioDspFilters(preset, task.expectedDurationSec, true);
        appendAudioChainFinish(chains, labels, durs, preset.segmentCrossfadeSec, dspFilters);
    } else {
        // ConcatKeepVideo: normalize audio sync, apply DSP filters, and guarantee even video dimensions
        for (int i = 0; i < n; ++i) {
            const auto& s = validSegs[static_cast<std::size_t>(i)];
            chains << QStringLiteral("[0:v:0]trim=start=%1:end=%2,setpts=PTS-STARTPTS[v%3]")
                          .arg(s.startSec, 0, 'f', 3)
                          .arg(s.endSec, 0, 'f', 3)
                          .arg(i);
            concatInputs += QStringLiteral("[v%1]").arg(i);
            if (sourceHasVideoAudio) {
                const QString volMute = s.muted ? QStringLiteral(",volume=0") : QString();
                chains << QStringLiteral("[0:a:%1]atrim=start=%2:end=%3,asetpts=PTS-STARTPTS,"
                                         "aresample=48000:async=1,aformat=sample_fmts=fltp:channel_layouts=stereo%4[a%5]")
                              .arg(preset.audioIndex)
                              .arg(s.startSec, 0, 'f', 3)
                              .arg(s.endSec, 0, 'f', 3)
                              .arg(volMute)
                              .arg(i);
                concatInputs += QStringLiteral("[a%1]").arg(i);
            }
        }
        const QStringList dspFilters = sourceHasVideoAudio
            ? buildAudioDspFilters(preset, task.expectedDurationSec, true)
            : QStringList{};
        if (sourceHasVideoAudio) {
            if (dspFilters.isEmpty()) {
                chains << QStringLiteral("%1concat=n=%2:v=1:a=1[vcat][outa]").arg(concatInputs).arg(n);
            } else {
                chains << QStringLiteral("%1concat=n=%2:v=1:a=1[vcat][acat]").arg(concatInputs).arg(n);
                chains << QStringLiteral("[acat]%1[outa]").arg(dspFilters.join(QLatin1Char(',')));
            }
        } else {
            chains << QStringLiteral("%1concat=n=%2:v=1:a=0[vcat]").arg(concatInputs).arg(n);
        }
        chains << QStringLiteral("[vcat]pad=ceil(iw/2)*2:ceil(ih/2)*2[outv]");
    }

    return chains.join(QStringLiteral(";\n"));
}

QString TranscodeQueueManager::buildSpliceFilterScript(const ConvertTask& task) {
    const auto& preset = task.preset;
    const auto& sources = preset.spliceSources;
    if (sources.empty()) {
        return {};
    }

    QStringList chains;
    const int n = static_cast<int>(sources.size());

    if (preset.exportMode == ExportMode::SpliceFilesAudio) {
        QStringList labels;
        std::vector<double> durs;
        labels.reserve(n);
        durs.reserve(n);
        const int targetSr = preset.sampleRate.value_or(44100);
        const QString targetLayout = (preset.channels.has_value() && *preset.channels == 1)
                                         ? QStringLiteral("mono")
                                         : QStringLiteral("stereo");
        for (int i = 0; i < n; ++i) {
            const auto& src = sources[static_cast<std::size_t>(i)];
            const QString lbl = QStringLiteral("[a%1]").arg(i);
            chains << QStringLiteral("[%1:a:%2]asetpts=PTS-STARTPTS,aresample=%4:async=1,"
                                     "aformat=sample_fmts=fltp:channel_layouts=%5%3")
                          .arg(i)
                          .arg(std::max(0, src.audioIndex))
                          .arg(lbl)
                          .arg(targetSr)
                          .arg(targetLayout);
            labels << lbl;
            durs.push_back(src.durationSec);
        }
        const QStringList dspFilters = buildAudioDspFilters(preset, task.expectedDurationSec, true);
        appendAudioChainFinish(chains, labels, durs, preset.segmentCrossfadeSec, dspFilters);
    } else {
        // SpliceFilesVideo: honor explicit target resolution/FPS if specified, else follow first video source
        int targetW = 1280;
        int targetH = 720;
        double targetFps = 30.0;
        bool anyAudio = false;
        for (const auto& src : sources) {
            if (src.hasVideo && src.videoWidth > 16 && src.videoHeight > 16) {
                targetW = src.videoWidth;
                targetH = src.videoHeight;
                if (src.videoFps >= 10.0 && src.videoFps <= 120.0) {
                    targetFps = src.videoFps;
                }
                break;
            }
        }
        if (preset.targetVideoWidth > 16 && preset.targetVideoHeight > 16) {
            targetW = preset.targetVideoWidth;
            targetH = preset.targetVideoHeight;
        } else if (preset.targetVideoWidth > 16 && targetW > 16) {
            targetH = static_cast<int>(std::round(
                static_cast<double>(preset.targetVideoWidth) * targetH / static_cast<double>(targetW)));
            targetW = preset.targetVideoWidth;
        }
        if (preset.targetVideoFps >= 10 && preset.targetVideoFps <= 120) {
            targetFps = static_cast<double>(preset.targetVideoFps);
        }
        targetW = (targetW + 1) & ~1;
        targetH = (targetH + 1) & ~1;
        const QString fpsStr = (std::abs(targetFps - std::round(targetFps)) < 0.05)
            ? QString::number(static_cast<int>(std::round(targetFps)))
            : QString::number(targetFps, 'f', 3);
        for (const auto& src : sources) {
            if (src.hasAudio) {
                anyAudio = true;
                break;
            }
        }

        QString concatInputs;
        for (int i = 0; i < n; ++i) {
            const auto& src = sources[static_cast<std::size_t>(i)];
            if (src.hasVideo) {
                chains << QStringLiteral("[%1:v:0]scale=%2:%3:force_original_aspect_ratio=decrease,"
                                         "pad=%2:%3:(ow-iw)/2:(oh-ih)/2,setsar=1,fps=%4,format=yuv420p,"
                                         "setpts=PTS-STARTPTS[v%1]")
                              .arg(i)
                              .arg(targetW)
                              .arg(targetH)
                              .arg(fpsStr);
            } else {
                const double d = std::max(0.5, src.durationSec);
                chains << QStringLiteral("color=c=black:s=%1x%2:r=%3:d=%4,setsar=1,format=yuv420p[v%5]")
                              .arg(targetW)
                              .arg(targetH)
                              .arg(fpsStr)
                              .arg(d, 0, 'f', 3)
                              .arg(i);
            }
            concatInputs += QStringLiteral("[v%1]").arg(i);
            if (anyAudio) {
                if (src.hasAudio) {
                    chains << QStringLiteral("[%1:a:%2]asetpts=PTS-STARTPTS,aresample=48000:async=1,"
                                             "aformat=sample_fmts=fltp:channel_layouts=stereo[a%1]")
                                  .arg(i)
                                  .arg(std::max(0, src.audioIndex));
                } else {
                    const double d = std::max(0.1, src.durationSec);
                    chains << QStringLiteral("anullsrc=channel_layout=stereo:sample_rate=48000:d=%1[a%2]")
                                  .arg(d, 0, 'f', 3)
                                  .arg(i);
                }
                concatInputs += QStringLiteral("[a%1]").arg(i);
            }
        }
        if (anyAudio) {
            chains << QStringLiteral("%1concat=n=%2:v=1:a=1[outv][outa]").arg(concatInputs).arg(n);
        } else {
            chains << QStringLiteral("%1concat=n=%2:v=1:a=0[outv]").arg(concatInputs).arg(n);
        }
    }

    return chains.join(QStringLiteral(";\n"));
}

QStringList TranscodeQueueManager::buildFfmpegArgs(const ConvertTask& task,
                                                   const QString& tempOutputPath,
                                                   const QString& filterScriptPath,
                                                   const QString& overrideSubPath,
                                                   const QString& loudnormOverride) {
    QStringList args;
    args << QStringLiteral("-hide_banner")
         << QStringLiteral("-y");

    const auto& preset = task.preset;
    const bool hasClip = preset.clip.enabled && (preset.clip.endSec > preset.clip.startSec + 0.01);
    auto overlayCoordExpr = [](int corner) -> QString {
        switch (corner) {
        case 0: return QStringLiteral("20:20");
        case 2: return QStringLiteral("20:H-h-20");
        case 3: return QStringLiteral("W-w-20:H-h-20");
        case 1:
        default:
            return QStringLiteral("W-w-20:20");
        }
    };

    // 1. Video lossless trim
    if (preset.exportMode == ExportMode::VideoTrimCopy) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        args << QStringLiteral("-i") << task.sourcePath
             << QStringLiteral("-c") << QStringLiteral("copy")
             << QStringLiteral("-avoid_negative_ts") << QStringLiteral("make_zero")
             << QStringLiteral("-map_metadata") << QStringLiteral("0")
             << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 2. Video mute (strip audio)
    if (preset.exportMode == ExportMode::VideoMute) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        args << QStringLiteral("-i") << task.sourcePath
             << QStringLiteral("-c:v") << QStringLiteral("copy")
             << QStringLiteral("-an")
             << QStringLiteral("-avoid_negative_ts") << QStringLiteral("make_zero")
             << QStringLiteral("-map_metadata") << QStringLiteral("0")
             << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 3. Video + external audio mux/mix
    if (preset.exportMode == ExportMode::VideoMuxAudio) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        args << QStringLiteral("-i") << task.sourcePath
             << QStringLiteral("-i") << preset.externalAudioPath;

        if (preset.muxMode == MuxAudioMode::MixWithOriginal) {
            const QString filterComplex = QStringLiteral(
                "[0:a:%1][1:a:0]amix=inputs=2:duration=first:dropout_transition=2[aout]")
                                              .arg(preset.audioIndex);
            args << QStringLiteral("-filter_complex") << filterComplex
                 << QStringLiteral("-map") << QStringLiteral("0:v:0")
                 << QStringLiteral("-map") << QStringLiteral("[aout]");
        } else {
            args << QStringLiteral("-map") << QStringLiteral("0:v:0")
                 << QStringLiteral("-map") << QStringLiteral("1:a:0");
        }

        args << QStringLiteral("-c:v") << QStringLiteral("copy")
             << QStringLiteral("-c:a") << QStringLiteral("aac")
             << QStringLiteral("-b:a") << QStringLiteral("192k")
             << QStringLiteral("-shortest")
             << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 4. Video subtitle hard burn-in (supports optional transform & watermark)
    if (preset.exportMode == ExportMode::VideoBurnSubtitles) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        const bool hasWm = !preset.watermarkImagePath.trimmed().isEmpty() &&
                           QFileInfo::exists(preset.watermarkImagePath);
        args << QStringLiteral("-i") << task.sourcePath;
        if (hasWm) {
            args << QStringLiteral("-i") << preset.watermarkImagePath;
        }
        const QString effectiveSub = overrideSubPath.isEmpty() ? preset.subtitleFilePath : overrideSubPath;
        const QString escapedSub = escapeSubtitleFilterPath(effectiveSub);
        const QString subExt = QFileInfo(effectiveSub).suffix().toLower();
        const QString subFilter = (subExt == QStringLiteral("ass") || subExt == QStringLiteral("ssa"))
            ? QStringLiteral("subtitles='%1'").arg(escapedSub)
            : QStringLiteral("subtitles='%1':force_style='%2'")
                  .arg(escapedSub, buildSubtitleForceStyle(preset.subtitleStyle));

        QStringList vfChain = buildVideoTransformFilters(preset);
        vfChain << subFilter << QStringLiteral("pad=ceil(iw/2)*2:ceil(ih/2)*2");

        if (hasWm) {
            const QString fc = QStringLiteral(
                "[0:v]%1[vbase];[1:v]format=rgba,colorchannelmixer=aa=%2[wm];[vbase][wm]overlay=%3[vout]")
                                   .arg(vfChain.join(QLatin1Char(',')))
                                   .arg(std::clamp(preset.watermarkOpacity, 0.1, 1.0), 0, 'f', 2)
                                   .arg(overlayCoordExpr(preset.watermarkCorner));
            args << QStringLiteral("-filter_complex") << fc
                 << QStringLiteral("-map") << QStringLiteral("[vout]")
                 << QStringLiteral("-map") << QStringLiteral("0:a:%1?").arg(std::max(0, preset.audioIndex));
        } else {
            args << QStringLiteral("-vf") << vfChain.join(QLatin1Char(','));
        }

        appendVideoCodecArgs(args, preset.videoQuality, preset.videoEncoder, tempOutputPath,
                             preset.customVideoCrf, preset.ffmpegMaxThreads);
        const QString outExt = QFileInfo(tempOutputPath).suffix().toLower();
        const QString srcExt = QFileInfo(task.sourcePath).suffix().toLower();
        const bool mp4Target = (outExt == QStringLiteral("mp4") || outExt == QStringLiteral("mov") ||
                                outExt == QStringLiteral("m4v"));
        if (mp4Target && !isMp4CopyCompatibleAudioCodec(preset.sourceAudioCodec, srcExt)) {
            args << QStringLiteral("-c:a") << QStringLiteral("aac")
                 << QStringLiteral("-b:a") << QStringLiteral("192k");
        } else {
            args << QStringLiteral("-c:a") << QStringLiteral("copy");
        }
        args << QStringLiteral("-map_metadata") << QStringLiteral("0")
             << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 4.2 Video soft subtitle lossless muxing (MKV / MP4 mov_text, no video re-encode)
    if (preset.exportMode == ExportMode::VideoSoftSubtitles) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        const QString effectiveSub = overrideSubPath.isEmpty() ? preset.subtitleFilePath : overrideSubPath;
        args << QStringLiteral("-i") << task.sourcePath
             << QStringLiteral("-i") << effectiveSub
             << QStringLiteral("-map") << QStringLiteral("0:v:0")
             << QStringLiteral("-map") << QStringLiteral("0:a?")
             << QStringLiteral("-map") << QStringLiteral("1:0")
             << QStringLiteral("-c:v") << QStringLiteral("copy");

        const QString outExt = QFileInfo(tempOutputPath).suffix().toLower();
        const QString srcExt = QFileInfo(task.sourcePath).suffix().toLower();
        const QString subExt = QFileInfo(effectiveSub).suffix().toLower();
        const bool mp4Target = (outExt == QStringLiteral("mp4") || outExt == QStringLiteral("mov") ||
                                outExt == QStringLiteral("m4v"));
        if (mp4Target && !isMp4CopyCompatibleAudioCodec(preset.sourceAudioCodec, srcExt)) {
            args << QStringLiteral("-c:a") << QStringLiteral("aac")
                 << QStringLiteral("-b:a") << QStringLiteral("192k");
        } else {
            args << QStringLiteral("-c:a") << QStringLiteral("copy");
        }
        if (mp4Target) {
            args << QStringLiteral("-c:s") << QStringLiteral("mov_text");
        } else if (subExt == QStringLiteral("ass") || subExt == QStringLiteral("ssa")) {
            args << QStringLiteral("-c:s") << QStringLiteral("ass");
        } else {
            args << QStringLiteral("-c:s") << QStringLiteral("srt");
        }
        args << QStringLiteral("-metadata:s:s:0") << QStringLiteral("language=chi")
             << QStringLiteral("-disposition:s:0") << QStringLiteral("default")
             << QStringLiteral("-map_metadata") << QStringLiteral("0")
             << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 4.5 Video transcode transform (scale / FPS / rotate / watermark / GPU encoder)
    if (preset.exportMode == ExportMode::VideoTranscodeTransform) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        const bool hasWm = !preset.watermarkImagePath.trimmed().isEmpty() &&
                           QFileInfo::exists(preset.watermarkImagePath);
        args << QStringLiteral("-i") << task.sourcePath;
        if (hasWm) {
            args << QStringLiteral("-i") << preset.watermarkImagePath;
        }
        QStringList vfChain = buildVideoTransformFilters(preset);
        vfChain << QStringLiteral("pad=ceil(iw/2)*2:ceil(ih/2)*2");

        if (hasWm) {
            const QString fc = QStringLiteral(
                "[0:v]%1[vbase];[1:v]format=rgba,colorchannelmixer=aa=%2[wm];[vbase][wm]overlay=%3[vout]")
                                   .arg(vfChain.join(QLatin1Char(',')))
                                   .arg(std::clamp(preset.watermarkOpacity, 0.1, 1.0), 0, 'f', 2)
                                   .arg(overlayCoordExpr(preset.watermarkCorner));
            args << QStringLiteral("-filter_complex") << fc
                 << QStringLiteral("-map") << QStringLiteral("[vout]")
                 << QStringLiteral("-map") << QStringLiteral("0:a:%1?").arg(std::max(0, preset.audioIndex));
        } else {
            args << QStringLiteral("-map") << QStringLiteral("0:v:0")
                 << QStringLiteral("-map") << QStringLiteral("0:a:%1?").arg(std::max(0, preset.audioIndex))
                 << QStringLiteral("-vf") << vfChain.join(QLatin1Char(','));
        }

        appendVideoCodecArgs(args, preset.videoQuality, preset.videoEncoder, tempOutputPath,
                             preset.customVideoCrf, preset.ffmpegMaxThreads);
        const QString outExt = QFileInfo(tempOutputPath).suffix().toLower();
        const QString srcExt = QFileInfo(task.sourcePath).suffix().toLower();
        const bool mp4Target = (outExt == QStringLiteral("mp4") || outExt == QStringLiteral("mov") ||
                                outExt == QStringLiteral("m4v"));
        const QStringList audioFilters = buildAudioDspFilters(preset, task.expectedDurationSec, true, loudnormOverride);
        if (!audioFilters.isEmpty() || (mp4Target && !isMp4CopyCompatibleAudioCodec(preset.sourceAudioCodec, srcExt))) {
            args << QStringLiteral("-c:a") << QStringLiteral("aac")
                 << QStringLiteral("-b:a") << QStringLiteral("192k");
            if (!audioFilters.isEmpty()) {
                args << QStringLiteral("-af") << audioFilters.join(QLatin1Char(','));
            }
        } else {
            args << QStringLiteral("-c:a") << QStringLiteral("copy");
        }
        args << QStringLiteral("-map_metadata") << QStringLiteral("0")
             << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 4.8 High-quality animated GIF (two-stage palettegen + paletteuse)
    if (preset.exportMode == ExportMode::VideoToGif) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        args << QStringLiteral("-i") << task.sourcePath;
        const int gifFps = (preset.targetVideoFps > 0) ? std::clamp(preset.targetVideoFps, 5, 30) : 12;
        const int gifW = (preset.targetVideoWidth > 0) ? std::clamp(preset.targetVideoWidth, 160, 1280) : 480;
        QStringList pre;
        const int rot = ((preset.videoRotateDegrees % 360) + 360) % 360;
        if (rot == 90) pre << QStringLiteral("transpose=1");
        else if (rot == 180) pre << QStringLiteral("transpose=1,transpose=1");
        else if (rot == 270) pre << QStringLiteral("transpose=2");
        pre << QStringLiteral("fps=%1").arg(gifFps)
            << QStringLiteral("scale=%1:-1:flags=lanczos").arg(gifW);
        const QString gifVf = QStringLiteral(
            "%1,split[s0][s1];[s0]palettegen=stats_mode=diff[p];[s1][p]paletteuse=dither=bayer:bayer_scale=5")
                                  .arg(pre.join(QLatin1Char(',')));
        args << QStringLiteral("-vf") << gifVf
             << QStringLiteral("-an")
             << QStringLiteral("-loop") << QStringLiteral("0")
             << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 5. Multi-segment concatenation (silence removal & merge)
    if (preset.exportMode == ExportMode::ConcatKeepAudio ||
        preset.exportMode == ExportMode::ConcatKeepVideo) {
        args << QStringLiteral("-i") << task.sourcePath;
        if (!filterScriptPath.isEmpty()) {
            args << QStringLiteral("-/filter_complex") << filterScriptPath;
        } else {
            const QString inlineScript = buildConcatFilterScript(task, true);
            args << QStringLiteral("-filter_complex") << inlineScript;
        }

        if (preset.exportMode == ExportMode::ConcatKeepAudio) {
            args << QStringLiteral("-map") << QStringLiteral("[outa]")
                 << QStringLiteral("-vn");
            appendAudioCodecArgs(args, preset);
        } else {
            args << QStringLiteral("-map") << QStringLiteral("[outv]");
            const bool hasAudioStream = task.expectedDurationSec > 0.0 && preset.audioIndex >= 0;
            if (hasAudioStream) {
                args << QStringLiteral("-map") << QStringLiteral("[outa]?")
                     << QStringLiteral("-c:a") << QStringLiteral("aac")
                     << QStringLiteral("-b:a") << QStringLiteral("192k");
            }
            appendVideoCodecArgs(args, preset.videoQuality, preset.videoEncoder, tempOutputPath,
                             preset.customVideoCrf, preset.ffmpegMaxThreads);
        }

        args << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 5.5 Multi-file audio / video splicing
    if (preset.exportMode == ExportMode::SpliceFilesAudio ||
        preset.exportMode == ExportMode::SpliceFilesVideo) {
        for (const auto& src : preset.spliceSources) {
            args << QStringLiteral("-i") << src.filePath;
        }
        if (!filterScriptPath.isEmpty()) {
            args << QStringLiteral("-/filter_complex") << filterScriptPath;
        } else {
            args << QStringLiteral("-filter_complex") << buildSpliceFilterScript(task);
        }

        if (preset.exportMode == ExportMode::SpliceFilesAudio) {
            args << QStringLiteral("-map") << QStringLiteral("[outa]")
                 << QStringLiteral("-vn");
            appendAudioCodecArgs(args, preset);
        } else {
            args << QStringLiteral("-map") << QStringLiteral("[outv]");
            bool anyAudio = false;
            for (const auto& src : preset.spliceSources) {
                if (src.hasAudio) {
                    anyAudio = true;
                    break;
                }
            }
            if (anyAudio) {
                args << QStringLiteral("-map") << QStringLiteral("[outa]?")
                     << QStringLiteral("-c:a") << QStringLiteral("aac")
                     << QStringLiteral("-b:a") << QStringLiteral("192k");
            }
            appendVideoCodecArgs(args, preset.videoQuality, preset.videoEncoder, tempOutputPath,
                             preset.customVideoCrf, preset.ffmpegMaxThreads);
        }

        args << QStringLiteral("-progress") << QStringLiteral("pipe:1")
             << QStringLiteral("-nostats")
             << tempOutputPath;
        return args;
    }

    // 6. AudioOnly (Video-to-Audio / Audio transcode + DSP filters + Metadata + Cover)
    const bool canAttachCover = !preset.metadata.coverImagePath.isEmpty() &&
                                QFileInfo::exists(preset.metadata.coverImagePath) &&
                                (preset.format == AudioOutputFormat::MP3 ||
                                 preset.format == AudioOutputFormat::AAC ||
                                 preset.format == AudioOutputFormat::FLAC);

    if (hasClip) {
        args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
             << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
    }

    args << QStringLiteral("-i") << task.sourcePath;
    if (canAttachCover) {
        args << QStringLiteral("-i") << preset.metadata.coverImagePath;
    }

    args << QStringLiteral("-map") << QStringLiteral("0:a:%1").arg(preset.audioIndex);
    if (canAttachCover) {
        args << QStringLiteral("-map") << QStringLiteral("1:0");
    } else {
        args << QStringLiteral("-vn");
    }

    appendAudioCodecArgs(args, preset);

    if (canAttachCover) {
        if (preset.format == AudioOutputFormat::FLAC) {
            args << QStringLiteral("-c:v") << QStringLiteral("copy");
        } else {
            args << QStringLiteral("-c:v") << QStringLiteral("mjpeg");
        }
        args << QStringLiteral("-disposition:v:0") << QStringLiteral("attached_pic")
             << QStringLiteral("-metadata:s:v") << QStringLiteral("title=Album cover")
             << QStringLiteral("-metadata:s:v") << QStringLiteral("comment=Cover (front)");
    }

    const QStringList audioFilters = buildAudioDspFilters(preset, task.expectedDurationSec, true, loudnormOverride);
    if (!audioFilters.isEmpty()) {
        args << QStringLiteral("-af") << audioFilters.join(QLatin1Char(','));
    }

    args << QStringLiteral("-map_metadata") << QStringLiteral("0");
    if (!preset.metadata.title.trimmed().isEmpty()) {
        args << QStringLiteral("-metadata") << QStringLiteral("title=%1").arg(preset.metadata.title.trimmed());
    }
    if (!preset.metadata.artist.trimmed().isEmpty()) {
        args << QStringLiteral("-metadata") << QStringLiteral("artist=%1").arg(preset.metadata.artist.trimmed());
    }
    if (!preset.metadata.album.trimmed().isEmpty()) {
        args << QStringLiteral("-metadata") << QStringLiteral("album=%1").arg(preset.metadata.album.trimmed());
    }

    args << QStringLiteral("-progress") << QStringLiteral("pipe:1")
         << QStringLiteral("-nostats")
         << tempOutputPath;

    return args;
}

void TranscodeQueueManager::enqueueTasks(const std::vector<ConvertTask>& tasks) {
    for (ConvertTask t : tasks) {
        t.status = TaskStatus::Queued;
        t.progressPercent = 0.0;
        t.errorMessage.clear();
        t.speedText.clear();
        t.etaSeconds.reset();
        m_tasks.push_back(std::move(t));
    }
    MM_LOG_INFO("Queue", QStringLiteral("Enqueued %1 task(s)").arg(tasks.size()));
    persistQueue();
    emit queueChanged();
    scheduleNext();
}

void TranscodeQueueManager::cancelTask(const QString& taskId) {
    ConvertTask* task = findTask(taskId);
    if (!task) return;
    if (task->status == TaskStatus::Queued) {
        task->status = TaskStatus::Cancelled;
        persistQueue();
        emit taskUpdated(*task);
        emit queueChanged();
        return;
    }
    if (task->status == TaskStatus::Running && m_processes.contains(taskId)) {
        auto& handle = m_processes[taskId];
        handle.cancelRequested = true;
        if (handle.process && handle.process->state() != QProcess::NotRunning) {
            handle.process->write("q\n");
            handle.process->closeWriteChannel();
            QPointer<QProcess> procPtr(handle.process);
            QTimer::singleShot(1500, this, [procPtr]() {
                if (procPtr && procPtr->state() != QProcess::NotRunning) {
                    procPtr->kill();
                }
            });
        }
    }
}

void TranscodeQueueManager::retryTask(const QString& taskId) {
    ConvertTask* task = findTask(taskId);
    if (!task) return;
    if (task->status == TaskStatus::Failed || task->status == TaskStatus::Cancelled) {
        task->status = TaskStatus::Queued;
        task->progressPercent = 0.0;
        task->errorMessage.clear();
        task->speedText.clear();
        task->etaSeconds.reset();
        persistQueue();
        emit taskUpdated(*task);
        emit queueChanged();
        scheduleNext();
    }
}

void TranscodeQueueManager::retryAllFailed() {
    bool any = false;
    for (auto& task : m_tasks) {
        if (task.status == TaskStatus::Failed || task.status == TaskStatus::Cancelled) {
            task.status = TaskStatus::Queued;
            task.progressPercent = 0.0;
            task.errorMessage.clear();
            task.speedText.clear();
            task.etaSeconds.reset();
            any = true;
        }
    }
    if (any) {
        persistQueue();
        emit queueChanged();
        scheduleNext();
    }
}

void TranscodeQueueManager::removeTask(const QString& taskId) {
    if (m_processes.contains(taskId)) {
        cancelTask(taskId);
        return;
    }
    const auto it = std::remove_if(m_tasks.begin(), m_tasks.end(), [&](const ConvertTask& t) {
        return t.taskId == taskId;
    });
    if (it != m_tasks.end()) {
        m_tasks.erase(it, m_tasks.end());
        persistQueue();
        emit queueChanged();
    }
}

void TranscodeQueueManager::clearCompleted() {
    const auto it = std::remove_if(m_tasks.begin(), m_tasks.end(), [](const ConvertTask& t) {
        return t.status == TaskStatus::Completed ||
               t.status == TaskStatus::Failed ||
               t.status == TaskStatus::Cancelled;
    });
    if (it != m_tasks.end()) {
        m_tasks.erase(it, m_tasks.end());
        persistQueue();
        emit queueChanged();
    }
}

void TranscodeQueueManager::cancelAllAndWait() {
    for (auto& task : m_tasks) {
        if (task.status == TaskStatus::Queued) {
            task.status = TaskStatus::Cancelled;
        }
    }
    const QList<QString> runningIds = m_processes.keys();
    for (const QString& id : runningIds) {
        auto handle = m_processes.take(id);
        if (handle.process) {
            handle.process->disconnect(this);
            if (handle.process->state() != QProcess::NotRunning) {
                handle.process->kill();
                handle.process->waitForFinished(2000);
            }
            handle.process->deleteLater();
        }
        if (!handle.tempPath.isEmpty()) QFile::remove(handle.tempPath);
        if (!handle.tempScriptPath.isEmpty()) QFile::remove(handle.tempScriptPath);
        if (ConvertTask* t = findTask(id)) {
            t->status = TaskStatus::Queued;
            t->progressPercent = 0.0;
        }
    }
}

ConvertTask* TranscodeQueueManager::findTask(const QString& taskId) {
    for (auto& t : m_tasks) {
        if (t.taskId == taskId) return &t;
    }
    return nullptr;
}

void TranscodeQueueManager::scheduleNext() {
    while (static_cast<int>(m_processes.size()) < m_maxConcurrency) {
        ConvertTask* nextTask = nullptr;
        for (auto& t : m_tasks) {
            if (t.status == TaskStatus::Queued) {
                nextTask = &t;
                break;
            }
        }
        if (!nextTask) break;
        startTask(*nextTask);
    }
}

void TranscodeQueueManager::startTask(ConvertTask& task) {
    if (!QFileInfo::exists(task.sourcePath)) {
        task.status = TaskStatus::Failed;
        task.errorMessage = QStringLiteral("源文件不存在或已被移动");
        MM_LOG_ERR("Queue", task.errorMessage + QStringLiteral(": ") + task.sourcePath);
        persistQueue();
        emit taskUpdated(task);
        emit taskFinished(task);
        emit queueChanged();
        return;
    }

    if (task.preset.exportMode == ExportMode::VideoMuxAudio &&
        !QFileInfo::exists(task.preset.externalAudioPath)) {
        task.status = TaskStatus::Failed;
        task.errorMessage = QStringLiteral("外部音频文件不存在：%1").arg(task.preset.externalAudioPath);
        persistQueue();
        emit taskUpdated(task);
        emit taskFinished(task);
        emit queueChanged();
        return;
    }

    if ((task.preset.exportMode == ExportMode::VideoBurnSubtitles ||
         task.preset.exportMode == ExportMode::VideoSoftSubtitles) &&
        !QFileInfo::exists(task.preset.subtitleFilePath)) {
        task.status = TaskStatus::Failed;
        task.errorMessage = QStringLiteral("字幕文件不存在：%1").arg(task.preset.subtitleFilePath);
        persistQueue();
        emit taskUpdated(task);
        emit taskFinished(task);
        emit queueChanged();
        return;
    }

    if ((task.preset.exportMode == ExportMode::ConcatKeepAudio ||
         task.preset.exportMode == ExportMode::ConcatKeepVideo) &&
        task.preset.keepSegments.empty()) {
        task.status = TaskStatus::Failed;
        task.errorMessage = QStringLiteral("没有可拼合的有效分段，请先执行静音分段或添加分段标记");
        persistQueue();
        emit taskUpdated(task);
        emit taskFinished(task);
        emit queueChanged();
        return;
    }

    if (task.preset.conflictStrategy == ConflictStrategy::Skip &&
        QFileInfo::exists(task.outputPath)) {
        task.status = TaskStatus::Completed;
        task.progressPercent = 100.0;
        task.speedText = QStringLiteral("已跳过");
        persistQueue();
        emit taskUpdated(task);
        emit taskFinished(task);
        emit queueChanged();
        return;
    }

    QDir().mkpath(QFileInfo(task.outputPath).absolutePath());
    const QString tempPath = buildTempPartPath(task.outputPath);
    QFile::remove(tempPath);

    QString scriptPath;
    QString overrideSubPath;
    if (task.preset.exportMode == ExportMode::ConcatKeepAudio ||
        task.preset.exportMode == ExportMode::ConcatKeepVideo) {
        bool srcHasAudio = true;
        if (task.preset.exportMode == ExportMode::ConcatKeepVideo) {
            const auto probe = MediaProbe::probeFile(task.sourcePath);
            if (probe.success) {
                srcHasAudio = probe.asset.hasAudio &&
                              task.preset.audioIndex < static_cast<int>(probe.asset.audioTracks.size());
            }
        }
        const QString scriptContent = buildConcatFilterScript(task, srcHasAudio);
        scriptPath = QDir(QFileInfo(task.outputPath).absolutePath())
                         .filePath(QStringLiteral(".concat_%1.ffscript").arg(task.taskId));
        QFile sf(scriptPath);
        if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            sf.write(scriptContent.toUtf8());
            sf.close();
        }
    } else if (task.preset.exportMode == ExportMode::SpliceFilesAudio ||
               task.preset.exportMode == ExportMode::SpliceFilesVideo) {
        const QString scriptContent = buildSpliceFilterScript(task);
        scriptPath = QDir(QFileInfo(task.outputPath).absolutePath())
                         .filePath(QStringLiteral(".splice_%1.ffscript").arg(task.taskId));
        QFile sf(scriptPath);
        if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            sf.write(scriptContent.toUtf8());
            sf.close();
        }
    } else if (task.preset.exportMode == ExportMode::VideoBurnSubtitles) {
        const QFileInfo subInfo(task.preset.subtitleFilePath);
        const QString ext = subInfo.suffix().toLower();
        if (ext != QStringLiteral("ass") && ext != QStringLiteral("ssa") && subInfo.exists()) {
            QFile srcSub(task.preset.subtitleFilePath);
            if (srcSub.open(QIODevice::ReadOnly)) {
                const QByteArray rawBytes = srcSub.readAll();
                srcSub.close();
                QString rawText = QString::fromUtf8(rawBytes);
                if (!rawBytes.startsWith("\xEF\xBB\xBF") && rawText.contains(QChar(0xFFFD))) {
                    rawText = QString::fromLocal8Bit(rawBytes);
                }
                const QString styledContent = prepareStyledSubtitleContent(rawText, task.preset.subtitleStyle);
                if (!styledContent.isEmpty()) {
                    const QString tempSubPath = QDir(QFileInfo(task.outputPath).absolutePath())
                                                    .filePath(QStringLiteral(".styled_sub_%1.srt").arg(task.taskId));
                    QFile dstSub(tempSubPath);
                    if (dstSub.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                        dstSub.write(styledContent.toUtf8());
                        dstSub.close();
                        overrideSubPath = tempSubPath;
                        scriptPath = tempSubPath;
                    }
                }
            }
        }
    }

    const bool isVideoEncode = (task.preset.exportMode == ExportMode::VideoBurnSubtitles ||
                                task.preset.exportMode == ExportMode::VideoTranscodeTransform ||
                                task.preset.exportMode == ExportMode::ConcatKeepVideo ||
                                task.preset.exportMode == ExportMode::SpliceFilesVideo);
    const VideoEncoderBackend resolvedEncoder =
        isVideoEncode ? resolveEffectiveVideoEncoder(task.preset.videoEncoder) : VideoEncoderBackend::SoftwareX264;

    const bool useTwoPassLoudnorm =
        (task.preset.exportMode == ExportMode::AudioOnly &&
         task.preset.normalizeLoudness &&
         task.preset.twoPassLoudnorm);

    auto* proc = new QProcess(this);
    const QString taskId = task.taskId;

    RunningHandle handle;
    handle.process = proc;
    handle.tempPath = tempPath;
    handle.tempScriptPath = scriptPath;
    handle.overrideSubPath = overrideSubPath;
    handle.isLoudnormPass1 = useTwoPassLoudnorm;
    handle.activeEncoder = resolvedEncoder;
    m_processes.insert(taskId, std::move(handle));

    task.status = TaskStatus::Running;
    task.progressPercent = 0.0;

    connect(proc, &QProcess::readyReadStandardOutput, this, [this, taskId]() { handleStdout(taskId); });
    connect(proc, &QProcess::readyReadStandardError, this, [this, taskId]() { handleStderr(taskId); });
    connect(proc, &QProcess::finished, this,
            [this, taskId](int exitCode, QProcess::ExitStatus exitStatus) {
                handleProcessFinished(taskId, exitCode, exitStatus);
            });
    connect(proc, &QProcess::errorOccurred, this, [this, taskId](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart) {
            handleProcessFinished(taskId, -1, QProcess::CrashExit);
        }
    });

    const QString ffmpegExe = findFfmpegExecutable();
    if (useTwoPassLoudnorm) {
        QStringList p1Args;
        p1Args << QStringLiteral("-hide_banner") << QStringLiteral("-y");
        if (task.preset.clip.enabled && task.preset.clip.endSec > task.preset.clip.startSec + 0.01) {
            p1Args << QStringLiteral("-ss") << QString::number(task.preset.clip.startSec, 'f', 3)
                   << QStringLiteral("-t") << QString::number(task.preset.clip.endSec - task.preset.clip.startSec, 'f', 3);
        }
#ifdef Q_OS_WIN
        const QString nullSink = QStringLiteral("NUL");
#else
        const QString nullSink = QStringLiteral("/dev/null");
#endif
        const QString pass1Loud = loudnormFilterSpec(task.preset.loudnessStandard) + QStringLiteral(":print_format=json");
        const QStringList p1Filters = buildAudioDspFilters(task.preset, task.expectedDurationSec, true, pass1Loud);
        p1Args << QStringLiteral("-i") << task.sourcePath
               << QStringLiteral("-vn") << QStringLiteral("-sn") << QStringLiteral("-dn")
               << QStringLiteral("-map") << QStringLiteral("0:a:%1").arg(std::max(0, task.preset.audioIndex))
               << QStringLiteral("-af") << p1Filters.join(QLatin1Char(','))
               << QStringLiteral("-f") << QStringLiteral("null")
               << QStringLiteral("-progress") << QStringLiteral("pipe:1")
               << QStringLiteral("-nostats")
               << nullSink;
        task.speedText = QStringLiteral("第1/2遍响度测量...");
        MM_LOG_INFO("Queue", QStringLiteral("Starting two-pass loudnorm Pass 1 for %1").arg(task.sourceName));
        emit taskUpdated(task);
        emit queueChanged();
        proc->start(ffmpegExe, p1Args);
        return;
    }

    ConvertTask effectiveTask = task;
    effectiveTask.preset.videoEncoder = resolvedEncoder;
    const QStringList args = buildFfmpegArgs(effectiveTask, tempPath, scriptPath, overrideSubPath);
    MM_LOG_INFO("Queue", QStringLiteral("Starting task %1 -> %2 (enc=%3)")
                             .arg(task.sourceName, task.outputPath, videoEncoderCodecName(resolvedEncoder)));
    emit taskUpdated(task);
    emit queueChanged();

    proc->start(ffmpegExe, args);
}

void TranscodeQueueManager::handleStdout(const QString& taskId) {
    if (!m_processes.contains(taskId)) return;
    auto& handle = m_processes[taskId];
    handle.stdoutBuffer.append(handle.process->readAllStandardOutput());

    ConvertTask* task = findTask(taskId);
    if (!task) return;

    bool updated = false;
    while (true) {
        const int newlineIdx = handle.stdoutBuffer.indexOf('\n');
        if (newlineIdx < 0) break;
        const QString line = QString::fromUtf8(handle.stdoutBuffer.left(newlineIdx)).trimmed();
        handle.stdoutBuffer.remove(0, newlineIdx + 1);

        const int eqIdx = line.indexOf(QLatin1Char('='));
        if (eqIdx <= 0) continue;
        const QString key = line.left(eqIdx);
        const QString val = line.mid(eqIdx + 1);

        if (key == QStringLiteral("out_time_us") && task->expectedDurationSec > 0.0) {
            bool ok = false;
            const int64_t outUs = val.toLongLong(&ok);
            if (ok && outUs >= 0) {
                const double effectiveDur = (task->preset.exportMode == ExportMode::AudioOnly)
                    ? (task->expectedDurationSec / std::max(0.25, task->preset.tempo))
                    : task->expectedDurationSec;
                const double totalUs = effectiveDur * 1'000'000.0;
                const double rawPct = std::clamp((static_cast<double>(outUs) / totalUs) * 100.0, 0.0, 99.9);
                if (handle.isLoudnormPass1) {
                    task->progressPercent = rawPct * 0.35;
                } else if (task->preset.exportMode == ExportMode::AudioOnly &&
                           task->preset.normalizeLoudness &&
                           task->preset.twoPassLoudnorm) {
                    task->progressPercent = 35.0 + rawPct * 0.649;
                } else {
                    task->progressPercent = rawPct;
                }
                updated = true;
            }
        } else if (key == QStringLiteral("speed")) {
            task->speedText = handle.isLoudnormPass1
                                  ? QStringLiteral("第1/2遍测量 %1").arg(val)
                                  : val;
            QString numStr = val;
            numStr.remove(QLatin1Char('x'));
            bool ok = false;
            const double spd = numStr.toDouble(&ok);
            if (ok && spd > 0.01 && task->expectedDurationSec > 0.0) {
                const double remSec = task->expectedDurationSec * (1.0 - task->progressPercent / 100.0);
                task->etaSeconds = static_cast<int>(std::max(0.0, remSec / spd));
            }
            updated = true;
        }
    }

    if (updated) emit taskUpdated(*task);
}

void TranscodeQueueManager::handleStderr(const QString& taskId) {
    if (!m_processes.contains(taskId)) return;
    auto& handle = m_processes[taskId];
    const QString text = QString::fromUtf8(handle.process->readAllStandardError());
    handle.fullStderr.append(text);
    if (handle.fullStderr.size() > 65536) {
        handle.fullStderr = handle.fullStderr.right(32768);
    }
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& l : lines) {
        handle.stderrTail.append(l.trimmed());
        if (handle.stderrTail.size() > 20) handle.stderrTail.removeFirst();
    }
}

void TranscodeQueueManager::handleProcessFinished(const QString& taskId,
                                                  int exitCode,
                                                  QProcess::ExitStatus exitStatus) {
    if (!m_processes.contains(taskId)) return;
    auto handle = m_processes.take(taskId);
    if (handle.process) handle.process->deleteLater();

    ConvertTask* task = findTask(taskId);
    if (!task) {
        if (!handle.tempScriptPath.isEmpty()) QFile::remove(handle.tempScriptPath);
        QFile::remove(handle.tempPath);
        scheduleNext();
        return;
    }

    if (handle.isLoudnormPass1 && !handle.cancelRequested &&
        exitStatus == QProcess::NormalExit && exitCode == 0) {
        const QString linearFilter = parseLoudnormTwoPassFilter(handle.fullStderr, task->preset.loudnessStandard);
        auto* proc2 = new QProcess(this);
        RunningHandle pass2Handle;
        pass2Handle.process = proc2;
        pass2Handle.tempPath = handle.tempPath;
        pass2Handle.tempScriptPath = handle.tempScriptPath;
        pass2Handle.overrideSubPath = handle.overrideSubPath;
        pass2Handle.isLoudnormPass1 = false;
        pass2Handle.activeEncoder = handle.activeEncoder;
        m_processes.insert(taskId, std::move(pass2Handle));

        connect(proc2, &QProcess::readyReadStandardOutput, this, [this, taskId]() { handleStdout(taskId); });
        connect(proc2, &QProcess::readyReadStandardError, this, [this, taskId]() { handleStderr(taskId); });
        connect(proc2, &QProcess::finished, this,
                [this, taskId](int ec, QProcess::ExitStatus es) {
                    handleProcessFinished(taskId, ec, es);
                });
        connect(proc2, &QProcess::errorOccurred, this, [this, taskId](QProcess::ProcessError err) {
            if (err == QProcess::FailedToStart) {
                handleProcessFinished(taskId, -1, QProcess::CrashExit);
            }
        });

        ConvertTask pass2Task = *task;
        pass2Task.preset.videoEncoder = handle.activeEncoder;
        const QStringList p2Args = buildFfmpegArgs(
            pass2Task, handle.tempPath, handle.tempScriptPath, handle.overrideSubPath, linearFilter);
        task->progressPercent = 35.0;
        task->speedText = QStringLiteral("第2/2遍线性校准...");
        MM_LOG_INFO("Queue", QStringLiteral("Starting two-pass loudnorm Pass 2 (%1) for %2")
                                 .arg(linearFilter.isEmpty() ? QStringLiteral("fallback-1pass") : QStringLiteral("linear"),
                                      task->sourceName));
        emit taskUpdated(*task);
        proc2->start(findFfmpegExecutable(), p2Args);
        return;
    }

    if (!handle.tempScriptPath.isEmpty()) QFile::remove(handle.tempScriptPath);

    if (handle.cancelRequested) {
        QFile::remove(handle.tempPath);
        task->status = TaskStatus::Cancelled;
        task->errorMessage = QStringLiteral("任务已取消");
    } else if (exitStatus == QProcess::NormalExit && exitCode == 0 &&
               QFileInfo::exists(handle.tempPath) && QFileInfo(handle.tempPath).size() > 0) {
        if (QFileInfo::exists(task->outputPath)) QFile::remove(task->outputPath);
        if (QFile::rename(handle.tempPath, task->outputPath)) {
            task->status = TaskStatus::Completed;
            task->progressPercent = 100.0;
            task->etaSeconds = 0;
            MM_LOG_INFO("Queue", QStringLiteral("Task completed: %1").arg(task->outputPath));
        } else {
            QFile::remove(handle.tempPath);
            task->status = TaskStatus::Failed;
            task->errorMessage = QStringLiteral("无法重命名临时文件至目标路径：%1").arg(task->outputPath);
            MM_LOG_ERR("Queue", task->errorMessage);
        }
    } else {
        QFile::remove(handle.tempPath);
        if (handle.activeEncoder != VideoEncoderBackend::SoftwareX264 &&
            handle.activeEncoder != VideoEncoderBackend::SoftwareX265 &&
            !m_hwRetriedTaskIds.contains(taskId)) {
            m_hwRetriedTaskIds.insert(taskId);
            const VideoEncoderBackend swFallback = isHevcVideoEncoder(handle.activeEncoder)
                ? VideoEncoderBackend::SoftwareX265
                : VideoEncoderBackend::SoftwareX264;
            MM_LOG_WARN("Queue", QStringLiteral("Hardware encoder %1 failed for %2, falling back to %3")
                                     .arg(videoEncoderCodecName(handle.activeEncoder),
                                          task->sourceName,
                                          videoEncoderCodecName(swFallback)));
            task->preset.videoEncoder = swFallback;
            task->status = TaskStatus::Queued;
            task->progressPercent = 0.0;
            task->errorMessage.clear();
            task->speedText = QStringLiteral("回退软编码...");
            persistQueue();
            emit taskUpdated(*task);
            emit queueChanged();
            scheduleNext();
            return;
        }
        task->status = TaskStatus::Failed;
        task->errorMessage = handle.stderrTail.isEmpty()
            ? QStringLiteral("FFmpeg 启动或执行失败 (exitCode=%1)").arg(exitCode)
            : handle.stderrTail.last();
        MM_LOG_ERR("Queue", QStringLiteral("Task failed (%1): %2").arg(task->sourceName, task->errorMessage));
    }

    persistQueue();
    emit taskUpdated(*task);
    emit taskFinished(*task);
    emit queueChanged();
    scheduleNext();
}

double TranscodeQueueManager::overallProgressPercent(int* outRunningOrQueued, int* outTotalBatch) const {
    int active = 0;
    int relevantTotal = 0;
    double sum = 0.0;
    for (const auto& t : m_tasks) {
        if (t.status == TaskStatus::Running || t.status == TaskStatus::Queued) {
            ++active;
            ++relevantTotal;
            sum += std::clamp(t.progressPercent, 0.0, 100.0);
        } else if (t.status == TaskStatus::Completed) {
            ++relevantTotal;
            sum += 100.0;
        }
    }
    if (outRunningOrQueued) *outRunningOrQueued = active;
    if (outTotalBatch) *outTotalBatch = relevantTotal;
    if (active == 0) return 0.0;
    return (relevantTotal > 0) ? (sum / static_cast<double>(relevantTotal)) : 0.0;
}

} // namespace mm
