#include "SilenceDetector.hpp"
#include "TranscodeQueue.hpp"

#include <QRegularExpression>
#include <algorithm>
#include <utility>

namespace mm {

SilenceDetector::SilenceDetector(QObject* parent)
    : QObject(parent) {}

SilenceDetector::~SilenceDetector() {
    cancel();
}

void SilenceDetector::cancel() {
    if (m_proc) {
        m_proc->disconnect(this);
        if (m_proc->state() != QProcess::NotRunning) {
            m_proc->kill();
            m_proc->waitForFinished(1500);
        }
        m_proc->deleteLater();
        m_proc = nullptr;
    }
}

void SilenceDetector::detectSpeechSegments(const MediaAsset& asset,
                                           int audioIndex,
                                           double noiseThresholdDb,
                                           double minSilenceDurationSec) {
    cancel();
    if (!asset.hasAudio || audioIndex < 0 || audioIndex >= static_cast<int>(asset.audioTracks.size())) {
        emit finished(false, {}, QStringLiteral("当前媒体没有可用的音频轨道"));
        return;
    }

    m_totalDurationSec = asset.durationSec;
    m_stderrAcc.clear();

    m_proc = new QProcess(this);
    connect(m_proc, &QProcess::readyReadStandardError, this, [this]() {
        if (m_proc) {
            m_stderrAcc.append(QString::fromUtf8(m_proc->readAllStandardError()));
        }
    });
    connect(m_proc, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        QProcess* proc = m_proc;
        m_proc = nullptr;
        if (proc) proc->deleteLater();

        if (status != QProcess::NormalExit || exitCode != 0) {
            emit finished(false, {}, QStringLiteral("静音检测进程失败 (exit=%1)").arg(exitCode));
            return;
        }
        const auto segs = parseSilenceOutput(m_stderrAcc, m_totalDurationSec);
        emit finished(true, segs, QString());
    });

    const QString filter = QStringLiteral("silencedetect=noise=%1dB:d=%2")
                               .arg(noiseThresholdDb, 0, 'f', 1)
                               .arg(minSilenceDurationSec, 0, 'f', 2);

    const QStringList args = {
        QStringLiteral("-hide_banner"),
        QStringLiteral("-i"), asset.filePath,
        QStringLiteral("-map"), QStringLiteral("0:a:%1").arg(audioIndex),
        QStringLiteral("-vn"),
        QStringLiteral("-af"), filter,
        QStringLiteral("-f"), QStringLiteral("null"),
        QStringLiteral("-")
    };

    m_proc->start(TranscodeQueueManager::findFfmpegExecutable(), args);
}

std::vector<SegmentMarker> SilenceDetector::parseSilenceOutput(const QString& stderrText,
                                                               double totalDurationSec,
                                                               double minSegmentSec) {
    static const QRegularExpression reStart(QStringLiteral("silence_start:\\s*([0-9]+(?:\\.[0-9]+)?)"));
    static const QRegularExpression reEnd(QStringLiteral("silence_end:\\s*([0-9]+(?:\\.[0-9]+)?)"));

    std::vector<std::pair<double, double>> silences;
    double pendingStart = -1.0;

    const QStringList lines = stderrText.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        if (const auto m1 = reStart.match(line); m1.hasMatch()) {
            pendingStart = m1.captured(1).toDouble();
        }
        if (const auto m2 = reEnd.match(line); m2.hasMatch()) {
            const double endSec = m2.captured(1).toDouble();
            const double startSec = (pendingStart >= 0.0) ? pendingStart : 0.0;
            silences.emplace_back(startSec, std::max(startSec, endSec));
            pendingStart = -1.0;
        }
    }
    if (pendingStart >= 0.0 && totalDurationSec > pendingStart) {
        silences.emplace_back(pendingStart, totalDurationSec);
    }

    std::vector<SegmentMarker> segments;
    double cursor = 0.0;
    int idx = 1;

    for (const auto& [silStart, silEnd] : silences) {
        if (silStart - cursor >= minSegmentSec) {
            SegmentMarker seg;
            seg.label = QStringLiteral("分段 %1").arg(idx++);
            seg.startSec = cursor;
            seg.endSec = silStart;
            segments.push_back(std::move(seg));
        }
        cursor = std::max(cursor, silEnd);
    }

    if (totalDurationSec - cursor >= minSegmentSec) {
        SegmentMarker seg;
        seg.label = QStringLiteral("分段 %1").arg(idx++);
        seg.startSec = cursor;
        seg.endSec = totalDurationSec;
        segments.push_back(std::move(seg));
    }

    return segments;
}

} // namespace mm
