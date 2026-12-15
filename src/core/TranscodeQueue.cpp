#include "TranscodeQueue.hpp"
#include "AppLogger.hpp"
#include "MediaProbe.hpp"
#include "QueuePersistence.hpp"
#include "SpeechTranscriber.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace mm {

namespace {
void appendVideoCodecArgs(QStringList& args, VideoQualityPreset quality) {
    args << QStringLiteral("-c:v") << QStringLiteral("libx264")
         << QStringLiteral("-preset");
    switch (quality) {
    case VideoQualityPreset::FastSmall:
        args << QStringLiteral("veryfast") << QStringLiteral("-crf") << QStringLiteral("23");
        break;
    case VideoQualityPreset::HighQuality:
        args << QStringLiteral("slow") << QStringLiteral("-crf") << QStringLiteral("17");
        break;
    case VideoQualityPreset::Balanced:
    default:
        args << QStringLiteral("fast") << QStringLiteral("-crf") << QStringLiteral("20");
        break;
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

QString TranscodeQueueManager::escapeSubtitleFilterPath(const QString& subtitlePath) {
    QString p = QDir::fromNativeSeparators(subtitlePath);
    p.replace(QStringLiteral("\\"), QStringLiteral("/"));
    p.replace(QStringLiteral(":"), QStringLiteral("\\:"));
    p.replace(QStringLiteral("'"), QStringLiteral("\\'"));
    return p;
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

QString TranscodeQueueManager::resolveFinalOutputPath(const MediaAsset& asset,
                                                      const TranscodePreset& preset,
                                                      const QSet<QString>& reservedPaths) {
    const QFileInfo srcInfo(asset.filePath);
    const QString baseName = srcInfo.completeBaseName();
    const QString targetDir = preset.outputDir.isEmpty() ? srcInfo.absolutePath() : preset.outputDir;
    QDir().mkpath(targetDir);

    QString ext;
    QString suffixTag;
    if (preset.exportMode == ExportMode::AudioOnly ||
        preset.exportMode == ExportMode::ConcatKeepAudio ||
        preset.exportMode == ExportMode::SpliceFilesAudio) {
        ext = formatExtension(preset.format);
        if (preset.exportMode == ExportMode::ConcatKeepAudio) {
            suffixTag = QStringLiteral("_concat");
        } else if (preset.exportMode == ExportMode::SpliceFilesAudio) {
            suffixTag = QStringLiteral("_splice");
        } else if (preset.clip.enabled && preset.clip.endSec > preset.clip.startSec) {
            suffixTag = QStringLiteral("_clip");
        }
    } else {
        ext = srcInfo.suffix().toLower();
        const bool needMp4Fallback = ext.isEmpty() ||
                                    ((preset.exportMode == ExportMode::VideoMuxAudio ||
                                      preset.exportMode == ExportMode::VideoBurnSubtitles ||
                                      preset.exportMode == ExportMode::ConcatKeepVideo ||
                                      preset.exportMode == ExportMode::SpliceFilesVideo) &&
                                     ext != QStringLiteral("mp4") &&
                                     ext != QStringLiteral("mkv") &&
                                     ext != QStringLiteral("mov"));
        if (needMp4Fallback) {
            ext = QStringLiteral("mp4");
        }
        if (preset.exportMode == ExportMode::VideoTrimCopy) suffixTag = QStringLiteral("_trim");
        else if (preset.exportMode == ExportMode::VideoMute) suffixTag = QStringLiteral("_mute");
        else if (preset.exportMode == ExportMode::VideoMuxAudio) suffixTag = QStringLiteral("_mux");
        else if (preset.exportMode == ExportMode::VideoBurnSubtitles) suffixTag = QStringLiteral("_sub");
        else if (preset.exportMode == ExportMode::ConcatKeepVideo) suffixTag = QStringLiteral("_concat");
        else if (preset.exportMode == ExportMode::SpliceFilesVideo) suffixTag = QStringLiteral("_splice");
    }

    QString candidate = QDir(targetDir).filePath(QStringLiteral("%1%2.%3").arg(baseName, suffixTag, ext));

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
        // ConcatKeepVideo
        for (int i = 0; i < n; ++i) {
            const auto& s = validSegs[static_cast<std::size_t>(i)];
            chains << QStringLiteral("[0:v:0]trim=start=%1:end=%2,setpts=PTS-STARTPTS[v%3]")
                          .arg(s.startSec, 0, 'f', 3)
                          .arg(s.endSec, 0, 'f', 3)
                          .arg(i);
            concatInputs += QStringLiteral("[v%1]").arg(i);
            if (sourceHasVideoAudio) {
                const QString volMute = s.muted ? QStringLiteral(",volume=0") : QString();
                chains << QStringLiteral("[0:a:%1]atrim=start=%2:end=%3,asetpts=PTS-STARTPTS%4[a%5]")
                              .arg(preset.audioIndex)
                              .arg(s.startSec, 0, 'f', 3)
                              .arg(s.endSec, 0, 'f', 3)
                              .arg(volMute)
                              .arg(i);
                concatInputs += QStringLiteral("[a%1]").arg(i);
            }
        }
        if (sourceHasVideoAudio) {
            chains << QStringLiteral("%1concat=n=%2:v=1:a=1[outv][outa]").arg(concatInputs).arg(n);
        } else {
            chains << QStringLiteral("%1concat=n=%2:v=1:a=0[outv]").arg(concatInputs).arg(n);
        }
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
        for (int i = 0; i < n; ++i) {
            const auto& src = sources[static_cast<std::size_t>(i)];
            const QString lbl = QStringLiteral("[a%1]").arg(i);
            chains << QStringLiteral("[%1:a:%2]asetpts=PTS-STARTPTS,aresample=44100:async=1,"
                                     "aformat=sample_fmts=fltp:channel_layouts=stereo%3")
                          .arg(i)
                          .arg(std::max(0, src.audioIndex))
                          .arg(lbl);
            labels << lbl;
            durs.push_back(src.durationSec);
        }
        const QStringList dspFilters = buildAudioDspFilters(preset, task.expectedDurationSec, true);
        appendAudioChainFinish(chains, labels, durs, preset.segmentCrossfadeSec, dspFilters);
    } else {
        // SpliceFilesVideo: normalize video resolution/fps/SAR + uniform stereo audio
        int targetW = 1280;
        int targetH = 720;
        bool anyAudio = false;
        for (const auto& src : sources) {
            if (src.hasVideo && src.videoWidth > 16 && src.videoHeight > 16) {
                targetW = src.videoWidth;
                targetH = src.videoHeight;
                break;
            }
        }
        targetW = (targetW + 1) & ~1;
        targetH = (targetH + 1) & ~1;
        for (const auto& src : sources) {
            if (src.hasAudio) {
                anyAudio = true;
                break;
            }
        }

        QString concatInputs;
        for (int i = 0; i < n; ++i) {
            const auto& src = sources[static_cast<std::size_t>(i)];
            chains << QStringLiteral("[%1:v:0]scale=%2:%3:force_original_aspect_ratio=decrease,"
                                     "pad=%2:%3:(ow-iw)/2:(oh-ih)/2,setsar=1,fps=30,format=yuv420p,"
                                     "setpts=PTS-STARTPTS[v%1]")
                          .arg(i)
                          .arg(targetW)
                          .arg(targetH);
            concatInputs += QStringLiteral("[v%1]").arg(i);
            if (anyAudio) {
                if (src.hasAudio) {
                    chains << QStringLiteral("[%1:a:%2]asetpts=PTS-STARTPTS,aresample=44100:async=1,"
                                             "aformat=sample_fmts=fltp:channel_layouts=stereo[a%1]")
                                  .arg(i)
                                  .arg(std::max(0, src.audioIndex));
                } else {
                    const double d = std::max(0.1, src.durationSec);
                    chains << QStringLiteral("anullsrc=channel_layout=stereo:sample_rate=44100:d=%1[a%2]")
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
                                                   const QString& overrideSubPath) {
    QStringList args;
    args << QStringLiteral("-hide_banner")
         << QStringLiteral("-y");

    const auto& preset = task.preset;
    const bool hasClip = preset.clip.enabled && (preset.clip.endSec > preset.clip.startSec + 0.01);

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

    // 4. Video subtitle hard burn-in
    if (preset.exportMode == ExportMode::VideoBurnSubtitles) {
        if (hasClip) {
            args << QStringLiteral("-ss") << QString::number(preset.clip.startSec, 'f', 3)
                 << QStringLiteral("-t") << QString::number(preset.clip.endSec - preset.clip.startSec, 'f', 3);
        }
        args << QStringLiteral("-i") << task.sourcePath;
        const QString effectiveSub = overrideSubPath.isEmpty() ? preset.subtitleFilePath : overrideSubPath;
        const QString escapedSub = escapeSubtitleFilterPath(effectiveSub);
        const QString subExt = QFileInfo(effectiveSub).suffix().toLower();
        const QString vf = (subExt == QStringLiteral("ass") || subExt == QStringLiteral("ssa"))
            ? QStringLiteral("subtitles='%1'").arg(escapedSub)
            : QStringLiteral("subtitles='%1':force_style='%2'")
                  .arg(escapedSub, buildSubtitleForceStyle(preset.subtitleStyle));
        args << QStringLiteral("-vf") << vf;
        appendVideoCodecArgs(args, preset.videoQuality);
        args << QStringLiteral("-c:a") << QStringLiteral("copy")
             << QStringLiteral("-map_metadata") << QStringLiteral("0")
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
            args << QStringLiteral("-filter_complex_script") << filterScriptPath;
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
            appendVideoCodecArgs(args, preset.videoQuality);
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
            args << QStringLiteral("-filter_complex_script") << filterScriptPath;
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
            appendVideoCodecArgs(args, preset.videoQuality);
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

    const QStringList audioFilters = buildAudioDspFilters(preset, task.expectedDurationSec, true);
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

    if (task.preset.exportMode == ExportMode::VideoBurnSubtitles &&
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
        if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            sf.write(scriptContent.toUtf8());
            sf.close();
        }
    } else if (task.preset.exportMode == ExportMode::SpliceFilesAudio ||
               task.preset.exportMode == ExportMode::SpliceFilesVideo) {
        const QString scriptContent = buildSpliceFilterScript(task);
        scriptPath = QDir(QFileInfo(task.outputPath).absolutePath())
                         .filePath(QStringLiteral(".splice_%1.ffscript").arg(task.taskId));
        QFile sf(scriptPath);
        if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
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

    auto* proc = new QProcess(this);
    const QString taskId = task.taskId;

    RunningHandle handle;
    handle.process = proc;
    handle.tempPath = tempPath;
    handle.tempScriptPath = scriptPath;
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
    const QStringList args = buildFfmpegArgs(task, tempPath, scriptPath, overrideSubPath);
    MM_LOG_INFO("Queue", QStringLiteral("Starting task %1 -> %2").arg(task.sourceName, task.outputPath));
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
                task->progressPercent = std::clamp((static_cast<double>(outUs) / totalUs) * 100.0, 0.0, 99.9);
                updated = true;
            }
        } else if (key == QStringLiteral("speed")) {
            task->speedText = val;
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
    if (!handle.tempScriptPath.isEmpty()) QFile::remove(handle.tempScriptPath);

    ConvertTask* task = findTask(taskId);
    if (!task) {
        QFile::remove(handle.tempPath);
        scheduleNext();
        return;
    }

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

} // namespace mm
