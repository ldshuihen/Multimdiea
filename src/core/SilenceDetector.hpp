#pragma once

#include "MediaTypes.hpp"
#include <QObject>
#include <QProcess>
#include <vector>

namespace mm {

class SilenceDetector : public QObject {
    Q_OBJECT
public:
    explicit SilenceDetector(QObject* parent = nullptr);
    ~SilenceDetector() override;

    void detectSpeechSegments(const MediaAsset& asset,
                              int audioIndex,
                              double noiseThresholdDb = -35.0,
                              double minSilenceDurationSec = 0.6);
    void cancel();

    /**
     * @brief Parses ffmpeg silencedetect stderr text into active non-silent SegmentMarker intervals.
     */
    [[nodiscard]] static std::vector<SegmentMarker> parseSilenceOutput(
        const QString& stderrText,
        double totalDurationSec,
        double minSegmentSec = 0.35);

signals:
    void finished(bool success, const std::vector<mm::SegmentMarker>& segments, const QString& errorMessage);

private:
    QProcess* m_proc = nullptr;
    double m_totalDurationSec = 0.0;
    QString m_stderrAcc;
};

} // namespace mm
