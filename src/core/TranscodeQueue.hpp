#pragma once

#include "MediaTypes.hpp"
#include <QHash>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QStringList>
#include <vector>

namespace mm {

class TranscodeQueueManager : public QObject {
    Q_OBJECT
public:
    explicit TranscodeQueueManager(QObject* parent = nullptr);
    ~TranscodeQueueManager() override;

    void setMaxConcurrency(int count);
    [[nodiscard]] int maxConcurrency() const { return m_maxConcurrency; }

    void restoreSavedQueue();
    void enqueueTasks(const std::vector<ConvertTask>& tasks);
    void cancelTask(const QString& taskId);
    void retryTask(const QString& taskId);
    void retryAllFailed();
    void removeTask(const QString& taskId);
    void clearCompleted();
    void cancelAllAndWait();

    [[nodiscard]] const std::vector<ConvertTask>& tasks() const { return m_tasks; }
    [[nodiscard]] int activeCount() const { return static_cast<int>(m_processes.size()); }

    [[nodiscard]] static QString findFfmpegExecutable();
    [[nodiscard]] static std::vector<VideoEncoderBackend> parseAvailableVideoEncoders(const QString& encodersOutput);
    [[nodiscard]] static std::vector<VideoEncoderBackend> detectAvailableVideoEncoders(bool probeHardware = true);
    [[nodiscard]] static VideoEncoderBackend resolveEffectiveVideoEncoder(VideoEncoderBackend requested,
                                                                           bool probeHardware = true);
    [[nodiscard]] static bool isMp4CopyCompatibleAudioCodec(const QString& codecName,
                                                              const QString& sourceExt = {});
    [[nodiscard]] static QString resolveFinalOutputPath(const MediaAsset& asset,
                                                        const TranscodePreset& preset,
                                                        const QSet<QString>& reservedPaths = {});
    [[nodiscard]] static QString resolveOutputDirectoryForMode(const QString& baseDir,
                                                               ExportMode mode);
    [[nodiscard]] static QString exportTypeSubfolderName(ExportMode mode);
    [[nodiscard]] static QString formatOutputBaseName(const QString& baseName,
                                                      const QString& suffixTag,
                                                      const QString& ext,
                                                      const QString& nameTemplate);
    [[nodiscard]] static QString buildTempPartPath(const QString& finalOutputPath);
    [[nodiscard]] static QString escapeSubtitleFilterPath(const QString& subtitlePath);
    [[nodiscard]] static QString parseLoudnormTwoPassFilter(const QString& ffmpegStderr, LoudnessStandard std);
    [[nodiscard]] static LoudnessReport parseLoudnormReport(const QString& ffmpegStderr);
    [[nodiscard]] static LoudnessReport measureAudioLoudness(
        const QString& mediaPath,
        int audioIndex = 0,
        const ClipRegion& clip = {},
        LoudnessStandard std = LoudnessStandard::PodcastOrWebMinus16);
    static bool extractEmbeddedSubtitleToSrt(
        const QString& mediaPath,
        int subtitleOrderIndex,
        QString& outSrtContent,
        QString* errorOut = nullptr);
    [[nodiscard]] static QStringList buildVideoTransformFilters(const TranscodePreset& preset);
    [[nodiscard]] static QString prepareStyledSubtitleContent(const QString& subContent,
                                                                const SubtitleBurnStyle& style);
    [[nodiscard]] static QString buildConcatFilterScript(const ConvertTask& task,
                                                           bool sourceHasVideoAudio);
    [[nodiscard]] static QString buildSpliceFilterScript(const ConvertTask& task);
    [[nodiscard]] static QStringList buildFfmpegArgs(const ConvertTask& task,
                                                       const QString& tempOutputPath,
                                                       const QString& filterScriptPath = {},
                                                       const QString& overrideSubPath = {},
                                                       const QString& loudnormOverride = {});
    [[nodiscard]] double overallProgressPercent(int* outRunningOrQueued = nullptr,
                                                int* outTotalBatch = nullptr) const;

signals:
    void queueChanged();
    void taskUpdated(const mm::ConvertTask& task);
    void taskFinished(const mm::ConvertTask& task);

private:
    struct RunningHandle {
        QProcess* process = nullptr;
        QString tempPath;
        QString tempScriptPath;
        QString overrideSubPath;
        QByteArray stdoutBuffer;
        QStringList stderrTail;
        QString fullStderr;
        bool cancelRequested = false;
        bool isLoudnormPass1 = false;
        VideoEncoderBackend activeEncoder = VideoEncoderBackend::SoftwareX264;
    };

    void persistQueue() const;
    void scheduleNext();
    void startTask(ConvertTask& task);
    void handleStdout(const QString& taskId);
    void handleStderr(const QString& taskId);
    void handleProcessFinished(const QString& taskId, int exitCode, QProcess::ExitStatus exitStatus);
    ConvertTask* findTask(const QString& taskId);

    std::vector<ConvertTask> m_tasks;
    QHash<QString, RunningHandle> m_processes;
    QSet<QString> m_hwRetriedTaskIds;
    int m_maxConcurrency = 2;
    bool m_persistenceEnabled = true;
};

} // namespace mm
