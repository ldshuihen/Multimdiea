#pragma once

#include "MediaTypes.hpp"
#include <QObject>
#include <QString>
#include <atomic>
#include <memory>
#include <vector>

namespace mm {

class SpeechTranscriber : public QObject {
    Q_OBJECT
public:
    explicit SpeechTranscriber(QObject* parent = nullptr);
    ~SpeechTranscriber() override;

    void startTranscription(const MediaAsset& asset,
                            int audioIndex,
                            const QString& modelPath,
                            const QString& language = QStringLiteral("auto"),
                            const QString& initialPrompt = {});
    void cancel();

    [[nodiscard]] static QString formatAsSrt(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsVtt(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsAss(const std::vector<SubtitleSegment>& segments,
                                             const SubtitleBurnStyle& style = {});
    [[nodiscard]] static QString formatAsLrc(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsSbv(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsTtml(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsJson(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsCsv(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsMarkdown(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatAsPlainText(const std::vector<SubtitleSegment>& segments);
    [[nodiscard]] static QString formatSubtitles(const std::vector<SubtitleSegment>& segments,
                                                 SubtitleExportFormat fmt,
                                                 const SubtitleBurnStyle& style = {});
    [[nodiscard]] static std::vector<SubtitleSegment> parseSubtitleText(const QString& text);
    [[nodiscard]] static std::vector<SubtitleSegment> parseSubtitleFile(const QString& filePath);

signals:
    void progressChanged(int percent, const QString& statusText);
    void segmentRecognized(const mm::SubtitleSegment& segment);
    void finished(bool success, const std::vector<mm::SubtitleSegment>& segments, const QString& errorMessage);

private:
    std::shared_ptr<std::atomic_bool> m_cancelFlag;
};

} // namespace mm
