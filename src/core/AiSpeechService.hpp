#pragma once

#include "MediaTypes.hpp"
#include "SpeechTranscriber.hpp"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace mm {

enum class LlmTaskKind {
    Proofread,
    TranslateBilingual,
    Summarize
};

class AiSpeechService : public QObject {
    Q_OBJECT
public:
    explicit AiSpeechService(QObject* parent = nullptr);
    ~AiSpeechService() override;

    void startTranscription(const MediaAsset& asset,
                            int audioIndex,
                            const AiModelProfile& profile);

    void startLlmPostProcess(const std::vector<SubtitleSegment>& segments,
                             const AiModelProfile& profile,
                             LlmTaskKind kind,
                             const QString& targetLanguage = QStringLiteral("英文"));

    void testConnection(const AiModelProfile& profile);
    void fetchOllamaModels(const QString& baseUrl);
    void cancel();

    struct AudioChunkJob {
        QString filePath;
        double startSec = 0.0;
        double durationSec = 0.0;
        std::vector<std::pair<double, double>> speechWindows;
    };

    // Pure testable helpers & parsers
    [[nodiscard]] static std::vector<SubtitleSegment> parseOpenAiTranscriptionJson(
        const QByteArray& jsonData, double fallbackDurationSec);
    [[nodiscard]] static std::vector<SubtitleSegment> parseQwenChatSubtitles(
        const QString& contentText,
        double chunkOffsetSec,
        double chunkDurationSec,
        const std::vector<std::pair<double, double>>& speechWindows = {});
    [[nodiscard]] static std::vector<AudioChunkJob> buildAcousticQwenChunks(
        const std::vector<SegmentMarker>& speechSegments,
        double totalDurationSec,
        double maxChunkSec = 18.0);
    [[nodiscard]] static QString extractChatCompletionContent(const QByteArray& jsonData);
    [[nodiscard]] static std::vector<SubtitleSegment> parseAnnotatedSubtitleLines(
        const QString& llmOutput, const std::vector<SubtitleSegment>& originals);
    [[nodiscard]] static std::vector<SubtitleSegment> applySubtitleFormattingPolicy(
        const std::vector<SubtitleSegment>& segments,
        int maxLineChars,
        double maxSegmentDurationSec);
    [[nodiscard]] static bool isTransientHttpFailure(int httpStatusCode, QNetworkReply::NetworkError netErr);
    [[nodiscard]] static std::vector<std::vector<SubtitleSegment>> splitSubtitleBatches(
        const std::vector<SubtitleSegment>& segments,
        int maxCuesPerBatch = 50,
        int maxCharsPerBatch = 3500);

    [[nodiscard]] static QStringList parseOllamaTagsJson(const QByteArray& jsonData);
    [[nodiscard]] static QString buildOllamaTagsUrl(const QString& baseUrl);

    [[nodiscard]] static std::vector<SubtitleSegment> parseBaiduAsrJson(
        const QByteArray& jsonData, double chunkOffsetSec, double chunkDurationSec, QString* outError = nullptr);
    [[nodiscard]] static std::vector<SubtitleSegment> parseByteDanceFlashJson(
        const QByteArray& jsonData, double chunkOffsetSec, double chunkDurationSec, QString* outError = nullptr);
    [[nodiscard]] static QByteArray buildTencentTc3Authorization(
        const QString& secretId,
        const QString& secretKey,
        const QString& service,
        const QString& host,
        const QByteArray& payloadBytes,
        qint64 timestampSec,
        QString* outSignatureHex = nullptr);
    [[nodiscard]] static std::vector<SubtitleSegment> parseTencentTaskStatusJson(
        const QByteArray& jsonData, double chunkOffsetSec, int* outStatus = nullptr, QString* outError = nullptr);

signals:
    void progressChanged(int percent, const QString& statusText);
    void segmentRecognized(const mm::SubtitleSegment& segment);
    void transcriptionFinished(bool success, const std::vector<mm::SubtitleSegment>& segments, const QString& errorMessage);

    void llmFinished(bool success,
                     mm::LlmTaskKind kind,
                     const std::vector<mm::SubtitleSegment>& updatedSegments,
                     const QString& summaryText,
                     const QString& errorMessage);

    void connectionTestFinished(bool success, const QString& message);
    void ollamaModelsFetched(bool success, const QStringList& models, const QString& message);

private:
    void runOpenAiTranscription(const MediaAsset& asset, int audioIndex, const AiModelProfile& profile);
    void startQwenAcousticAsr(const MediaAsset& asset, int audioIndex, const AiModelProfile& profile);
    void startChunkedAsr(const MediaAsset& asset,
                         int audioIndex,
                         const AiModelProfile& profile,
                         double chunkLenSec,
                         const QString& ext);
    void processNextChunk();
    void processOpenAiChunk(const AudioChunkJob& job);
    void processQwenChunk(const AudioChunkJob& job);
    void sendQwenChunkHttpRequest(const AudioChunkJob& job);
    void processBaiduChunk(const AudioChunkJob& job);
    void processByteDanceChunk(const AudioChunkJob& job);
    void processTencentChunk(const AudioChunkJob& job);
    void pollTencentTask();
    void finishChunkCollection();
    bool scheduleChunkRetryIfTransient(int httpCode, QNetworkReply::NetworkError netErr, const QString& vendorTag);
    void processNextLlmBatch();

    void fetchBaiduToken(const QString& apiKey,
                         const QString& secretKey,
                         std::function<void(bool, const QString&, const QString&)> callback);
    void postTencentSigned(const AiModelProfile& profile,
                           const QString& action,
                           const QByteArray& bodyBytes,
                           std::function<void(int, const QByteArray&, const QString&)> callback);
    void cleanupActiveJobs();

    QNetworkAccessManager m_nam;
    SpeechTranscriber m_localWhisper;

    QPointer<QProcess> m_prepProcess;
    QPointer<QNetworkReply> m_activeReply;
    std::unique_ptr<QTemporaryDir> m_tempDir;
    QTimer m_tencentPollTimer;
    QTimer m_retryTimer;

    bool m_cancelled = false;
    AiModelProfile m_activeProfile;
    MediaAsset m_activeAsset;
    int m_activeAudioIndex = 0;

    std::vector<AudioChunkJob> m_chunks;
    std::size_t m_chunkIdx = 0;
    int m_chunkRetryCount = 0;
    std::vector<SubtitleSegment> m_collectedSegments;
    QString m_baiduAccessToken;
    QString m_decodedWavPath;
    QString m_qwenPrepStderr;

    qint64 m_currentTencentTaskId = 0;
    int m_tencentPollAttempts = 0;

    // Batched LLM post-processing state
    std::vector<std::vector<SubtitleSegment>> m_llmBatches;
    std::size_t m_llmBatchIdx = 0;
    int m_llmRetryCount = 0;
    std::vector<SubtitleSegment> m_llmAccumulated;
    AiModelProfile m_llmProfile;
    LlmTaskKind m_llmKind = LlmTaskKind::Proofread;
    QString m_llmTargetLang;
};

} // namespace mm
