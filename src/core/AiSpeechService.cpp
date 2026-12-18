#include "AiSpeechService.hpp"
#include "AppLogger.hpp"
#include "AppSettings.hpp"
#include "SilenceDetector.hpp"
#include "TranscodeQueue.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace mm {

namespace {
QString normalizeApiBase(QString url) {
    url = url.trimmed();
    while (url.endsWith(QLatin1Char('/'))) {
        url.chop(1);
    }
    return url;
}

QString stripMarkdownCodeFence(QString s) {
    s = s.trimmed();
    if (s.startsWith(QStringLiteral("```"))) {
        const int firstNewline = s.indexOf(QLatin1Char('\n'));
        if (firstNewline >= 0) {
            s = s.mid(firstNewline + 1);
        }
        const int endFence = s.lastIndexOf(QStringLiteral("```"));
        if (endFence >= 0) {
            s = s.left(endFence);
        }
    }
    return s.trimmed();
}

bool isOllamaUrl(const QString& baseUrl) {
    const QString lower = baseUrl.toLower();
    return lower.contains(QStringLiteral("11434")) || lower.contains(QStringLiteral("ollama"));
}

int aiTransferTimeoutMs() {
    return std::clamp(AppSettings::instance().config().aiRequestTimeoutSec, 30, 600) * 1000;
}

double readDecodedPcmWavDurationSec(const QString& wavPath, double fallbackSec) {
    QFile f(wavPath);
    if (!f.open(QIODevice::ReadOnly) || f.size() < 44) {
        return std::max(0.5, fallbackSec);
    }
    const QByteArray head = f.read(std::min<qint64>(f.size(), 4096));
    const int dataIdx = head.indexOf("data");
    if (dataIdx >= 0 && dataIdx + 8 <= head.size()) {
        const auto* p = reinterpret_cast<const unsigned char*>(head.constData() + dataIdx + 4);
        const quint32 dataBytes = static_cast<quint32>(p[0])
                                | (static_cast<quint32>(p[1]) << 8)
                                | (static_cast<quint32>(p[2]) << 16)
                                | (static_cast<quint32>(p[3]) << 24);
        if (dataBytes > 0) {
            return std::max(0.5, static_cast<double>(dataBytes) / (16000.0 * 2.0));
        }
    }
    return std::max(0.5, static_cast<double>(f.size() - 44) / (16000.0 * 2.0));
}

bool parseQwenTimestampValue(const QJsonValue& val, double* outSec, bool* outAmbiguousNumeric) {
    if (outAmbiguousNumeric) {
        *outAmbiguousNumeric = false;
    }
    if (val.isDouble()) {
        const double v = val.toDouble();
        if (!std::isfinite(v) || v < 0.0) {
            return false;
        }
        *outSec = v;
        if (outAmbiguousNumeric) {
            *outAmbiguousNumeric = true;
        }
        return true;
    }
    if (!val.isString()) {
        return false;
    }

    QString s = val.toString().trimmed();
    if (s.isEmpty()) {
        return false;
    }
    if ((s.startsWith(QLatin1Char('[')) && s.endsWith(QLatin1Char(']'))) ||
        (s.startsWith(QLatin1Char('<')) && s.endsWith(QLatin1Char('>')))) {
        s = s.mid(1, s.size() - 2).trimmed();
    }

    bool explicitMs = false;
    bool explicitSec = false;
    if (s.endsWith(QStringLiteral("ms"), Qt::CaseInsensitive)) {
        s.chop(2);
        s = s.trimmed();
        explicitMs = true;
    } else if (s.endsWith(QStringLiteral("sec"), Qt::CaseInsensitive)) {
        s.chop(3);
        s = s.trimmed();
        explicitSec = true;
    } else if (s.endsWith(QStringLiteral("s"), Qt::CaseInsensitive)) {
        s.chop(1);
        s = s.trimmed();
        explicitSec = true;
    } else if (s.endsWith(QStringLiteral("秒"))) {
        s.chop(1);
        s = s.trimmed();
        explicitSec = true;
    }
    s.replace(QLatin1Char(','), QLatin1Char('.'));

    bool okNum = false;
    const double plain = s.toDouble(&okNum);
    if (okNum && std::isfinite(plain) && plain >= 0.0) {
        if (explicitMs) {
            *outSec = plain / 1000.0;
        } else {
            *outSec = plain;
            if (!explicitSec && outAmbiguousNumeric) {
                *outAmbiguousNumeric = true;
            }
        }
        return true;
    }

    const QStringList parts = s.split(QLatin1Char(':'));
    if (parts.size() == 2) {
        bool okM = false;
        bool okS = false;
        const double m = parts[0].trimmed().toDouble(&okM);
        const double sec = parts[1].trimmed().toDouble(&okS);
        if (okM && okS && m >= 0.0 && sec >= 0.0) {
            *outSec = m * 60.0 + sec;
            return true;
        }
    } else if (parts.size() == 3) {
        bool okH = false;
        bool okM = false;
        bool okS = false;
        const double h = parts[0].trimmed().toDouble(&okH);
        const double m = parts[1].trimmed().toDouble(&okM);
        const double sec = parts[2].trimmed().toDouble(&okS);
        if (okH && okM && okS && h >= 0.0 && m >= 0.0 && sec >= 0.0) {
            *outSec = h * 3600.0 + m * 60.0 + sec;
            return true;
        }
    }
    return false;
}

QJsonDocument extractBalancedJsonDocument(const QString& raw) {
    const QString cleaned = stripMarkdownCodeFence(raw);
    QJsonParseError err;
    QJsonDocument direct = QJsonDocument::fromJson(cleaned.toUtf8(), &err);
    if (err.error == QJsonParseError::NoError && (direct.isArray() || direct.isObject())) {
        return direct;
    }

    for (int i = 0; i < cleaned.size(); ++i) {
        const QChar opener = cleaned[i];
        if (opener != QLatin1Char('[') && opener != QLatin1Char('{')) {
            continue;
        }
        const QChar closer = (opener == QLatin1Char('[')) ? QLatin1Char(']') : QLatin1Char('}');
        int depth = 0;
        bool inString = false;
        bool escaped = false;
        for (int j = i; j < cleaned.size(); ++j) {
            const QChar ch = cleaned[j];
            if (escaped) {
                escaped = false;
                continue;
            }
            if (inString) {
                if (ch == QLatin1Char('\\')) {
                    escaped = true;
                } else if (ch == QLatin1Char('"')) {
                    inString = false;
                }
                continue;
            }
            if (ch == QLatin1Char('"')) {
                inString = true;
            } else if (ch == opener) {
                ++depth;
            } else if (ch == closer) {
                --depth;
                if (depth == 0) {
                    const QString slice = cleaned.mid(i, j - i + 1);
                    QJsonParseError sliceErr;
                    QJsonDocument candidate = QJsonDocument::fromJson(slice.toUtf8(), &sliceErr);
                    if (sliceErr.error == QJsonParseError::NoError &&
                        (candidate.isArray() || candidate.isObject())) {
                        return candidate;
                    }
                    break;
                }
            }
        }
    }
    return {};
}

QJsonArray extractCueArrayFromDoc(const QJsonDocument& doc) {
    if (doc.isArray()) {
        return doc.array();
    }
    if (!doc.isObject()) {
        return {};
    }
    const QJsonObject root = doc.object();
    static const QStringList arrayKeys = {
        QStringLiteral("subtitles"), QStringLiteral("segments"), QStringLiteral("items"),
        QStringLiteral("cues"), QStringLiteral("results"), QStringLiteral("transcript"),
        QStringLiteral("lines"), QStringLiteral("data")
    };
    for (const QString& key : arrayKeys) {
        const QJsonValue val = root.value(key);
        if (val.isArray()) {
            return val.toArray();
        }
        if (val.isObject()) {
            const QJsonObject inner = val.toObject();
            for (const QString& subKey : arrayKeys) {
                if (inner.value(subKey).isArray()) {
                    return inner.value(subKey).toArray();
                }
            }
        }
    }
    if (root.contains(QStringLiteral("text")) || root.contains(QStringLiteral("content")) ||
        root.contains(QStringLiteral("sentence"))) {
        QJsonArray single;
        single.append(root);
        return single;
    }
    return {};
}

struct ParsedRawQwenCue {
    double startSec = 0.0;
    double endSec = 0.0;
    bool hasStart = false;
    bool hasEnd = false;
    bool ambiguousStartNum = false;
    bool ambiguousEndNum = false;
    QString text;
};

std::vector<std::pair<double, double>> sanitizeSpeechWindows(
    const std::vector<std::pair<double, double>>& speechWindows,
    double safeDur) {
    std::vector<std::pair<double, double>> valid;
    for (const auto& [ws, we] : speechWindows) {
        const double cs = std::clamp(ws, 0.0, safeDur);
        const double ce = std::clamp(we, 0.0, safeDur);
        if (ce - cs >= 0.08) {
            valid.emplace_back(cs, ce);
        }
    }
    std::sort(valid.begin(), valid.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    std::vector<std::pair<double, double>> merged;
    for (const auto& w : valid) {
        if (merged.empty() || w.first > merged.back().second + 0.05) {
            merged.push_back(w);
        } else {
            merged.back().second = std::max(merged.back().second, w.second);
        }
    }
    return merged;
}

void distributeTextsAcrossWindows(std::vector<ParsedRawQwenCue>& cues,
                                  const std::vector<std::pair<double, double>>& windows,
                                  double safeDur) {
    if (cues.empty()) {
        return;
    }
    const auto active = windows.empty()
                            ? std::vector<std::pair<double, double>>{{0.0, safeDur}}
                            : windows;

    if (active.size() == cues.size()) {
        for (std::size_t i = 0; i < cues.size(); ++i) {
            cues[i].startSec = active[i].first;
            cues[i].endSec = active[i].second;
            cues[i].hasStart = true;
            cues[i].hasEnd = true;
        }
        return;
    }

    double totalSpeech = 0.0;
    for (const auto& [ws, we] : active) {
        totalSpeech += (we - ws);
    }
    int totalChars = 0;
    for (const auto& c : cues) {
        totalChars += std::max(1, static_cast<int>(c.text.length()));
    }

    auto mapSpeechOffset = [&active](double speechU) -> double {
        double rem = std::max(0.0, speechU);
        for (const auto& [ws, we] : active) {
            const double len = we - ws;
            if (rem <= len + 1e-9) {
                return ws + rem;
            }
            rem -= len;
        }
        return active.back().second;
    };

    double uCursor = 0.0;
    for (std::size_t i = 0; i < cues.size(); ++i) {
        const double frac = static_cast<double>(std::max(1, static_cast<int>(cues[i].text.length()))) / totalChars;
        const double uNext = (i + 1 == cues.size()) ? totalSpeech : (uCursor + totalSpeech * frac);
        cues[i].startSec = mapSpeechOffset(uCursor);
        cues[i].endSec = std::max(cues[i].startSec + 0.15, mapSpeechOffset(uNext));
        cues[i].hasStart = true;
        cues[i].hasEnd = true;
        uCursor = uNext;
    }
}

std::vector<SubtitleSegment> finalizeAndAlignQwenCues(
    std::vector<ParsedRawQwenCue>& cues,
    double chunkOffsetSec,
    double chunkDurationSec,
    const std::vector<std::pair<double, double>>& speechWindows) {
    if (cues.empty()) {
        return {};
    }

    const double safeDur = std::max(0.5, chunkDurationSec);
    const auto windows = sanitizeSpeechWindows(speechWindows, safeDur);

    double maxAmbiguous = 0.0;
    bool hasAnyAmbiguous = false;
    for (const auto& c : cues) {
        if (c.hasStart && c.ambiguousStartNum) {
            maxAmbiguous = std::max(maxAmbiguous, c.startSec);
            hasAnyAmbiguous = true;
        }
        if (c.hasEnd && c.ambiguousEndNum) {
            maxAmbiguous = std::max(maxAmbiguous, c.endSec);
            hasAnyAmbiguous = true;
        }
    }
    if (hasAnyAmbiguous &&
        maxAmbiguous > std::max(30.0, safeDur * 2.5) &&
        (maxAmbiguous / 1000.0) <= (safeDur * 1.5 + 2.0)) {
        for (auto& c : cues) {
            if (c.hasStart && c.ambiguousStartNum) c.startSec /= 1000.0;
            if (c.hasEnd && c.ambiguousEndNum) c.endSec /= 1000.0;
        }
    }

    bool allMissing = true;
    double minSeen = safeDur;
    double maxSeen = 0.0;
    for (const auto& c : cues) {
        if (c.hasStart || c.hasEnd) {
            allMissing = false;
            if (c.hasStart) {
                minSeen = std::min(minSeen, c.startSec);
                maxSeen = std::max(maxSeen, c.startSec);
            }
            if (c.hasEnd) {
                minSeen = std::min(minSeen, c.endSec);
                maxSeen = std::max(maxSeen, c.endSec);
            }
        }
    }
    const bool collapsedMulti = (cues.size() >= 2) && (allMissing || (maxSeen - minSeen) < 0.05);
    if (collapsedMulti) {
        distributeTextsAcrossWindows(cues, windows, safeDur);
    } else if (cues.size() == 1 && allMissing) {
        cues[0].startSec = windows.empty() ? 0.0 : windows.front().first;
        cues[0].endSec = windows.empty() ? safeDur : windows.back().second;
        cues[0].hasStart = true;
        cues[0].hasEnd = true;
    }

    for (std::size_t i = 0; i < cues.size(); ++i) {
        if (!cues[i].hasStart) {
            cues[i].startSec = (i == 0) ? (windows.empty() ? 0.0 : windows.front().first) : cues[i - 1].endSec;
        }
        cues[i].startSec = std::clamp(cues[i].startSec, 0.0, safeDur);
        if (!cues[i].hasEnd || cues[i].endSec <= cues[i].startSec) {
            const double est = std::clamp(static_cast<double>(cues[i].text.length()) * 0.22, 1.0, 4.5);
            double nextBound = safeDur;
            if (i + 1 < cues.size() && cues[i + 1].hasStart && cues[i + 1].startSec > cues[i].startSec) {
                nextBound = cues[i + 1].startSec;
            }
            cues[i].endSec = std::min(nextBound, cues[i].startSec + est);
        }
        cues[i].endSec = std::clamp(cues[i].endSec, cues[i].startSec, safeDur);
    }

    if (!windows.empty() && !collapsedMulti) {
        const double firstSpeech = windows.front().first;
        const double lastSpeech = windows.back().second;
        for (auto& c : cues) {
            const double origDur = std::max(0.35, c.endSec - c.startSec);
            std::vector<std::pair<double, double>> overlapping;
            for (const auto& w : windows) {
                if (w.second >= c.startSec - 0.15 && w.first <= c.endSec + 0.15) {
                    overlapping.push_back(w);
                }
            }
            if (!overlapping.empty()) {
                const double winStart = overlapping.front().first;
                const double winEnd = overlapping.back().second;
                if (c.startSec < winStart - 0.15) {
                    c.startSec = winStart;
                    c.endSec = std::min(safeDur, std::max(c.endSec, c.startSec + origDur));
                }
                if (c.endSec > winEnd + 0.35 && (c.endSec - winEnd) > 0.35) {
                    const double trimmedEnd = std::min(safeDur, winEnd + 0.15);
                    if (trimmedEnd - c.startSec >= 0.30) {
                        c.endSec = trimmedEnd;
                    }
                }
            } else {
                if (c.startSec < firstSpeech - 0.12) {
                    c.startSec = firstSpeech;
                    c.endSec = std::min(safeDur, std::max(c.startSec + origDur, c.endSec));
                }
                if (c.endSec > lastSpeech + 0.35 && (lastSpeech + 0.15) - c.startSec >= 0.30) {
                    c.endSec = std::min(safeDur, lastSpeech + 0.15);
                }
            }
        }
    }

    std::vector<SubtitleSegment> relOut;
    relOut.reserve(cues.size());
    bool overflowed = false;
    for (std::size_t i = 0; i < cues.size(); ++i) {
        double s = std::clamp(cues[i].startSec, 0.0, safeDur);
        double e = std::clamp(cues[i].endSec, 0.0, safeDur);
        const double origDur = std::clamp(e - s, 0.35, 8.0);

        if (!relOut.empty()) {
            SubtitleSegment& prev = relOut.back();
            if (s < prev.endSec) {
                const double overlap = prev.endSec - s;
                if (overlap <= 0.65 && (s - prev.startSec) >= 0.25) {
                    prev.endSec = s;
                } else {
                    s = prev.endSec;
                    e = std::min(safeDur, std::max(e, s + origDur));
                }
            }
        }
        if (s > safeDur - 0.15) {
            overflowed = true;
            break;
        }
        e = std::clamp(std::max(e, s + 0.25), s + 0.15, safeDur);

        SubtitleSegment seg;
        seg.index = static_cast<int>(relOut.size()) + 1;
        seg.startSec = s;
        seg.endSec = e;
        seg.text = cues[i].text;
        relOut.push_back(std::move(seg));
    }

    if (overflowed || relOut.size() != cues.size()) {
        const double anchorStart = windows.empty() ? 0.0 : std::clamp(cues.front().startSec, 0.0, safeDur * 0.5);
        const double availSpan = std::max(0.5, safeDur - anchorStart);
        int totalChars = 0;
        for (const auto& c : cues) {
            totalChars += std::max(1, static_cast<int>(c.text.length()));
        }
        relOut.clear();
        double cursor = anchorStart;
        for (std::size_t i = 0; i < cues.size(); ++i) {
            const double frac = static_cast<double>(std::max(1, static_cast<int>(cues[i].text.length()))) / totalChars;
            const double nextEnd = (i + 1 == cues.size())
                                       ? safeDur
                                       : std::min(safeDur, cursor + availSpan * frac);
            SubtitleSegment seg;
            seg.index = static_cast<int>(i) + 1;
            seg.startSec = cursor;
            seg.endSec = std::max(cursor + 0.15, nextEnd);
            seg.text = cues[i].text;
            cursor = seg.endSec;
            relOut.push_back(std::move(seg));
        }
    }

    for (auto& seg : relOut) {
        seg.startSec += chunkOffsetSec;
        seg.endSec += chunkOffsetSec;
    }
    return relOut;
}

std::vector<ParsedRawQwenCue> parseQwenTimedTextLines(const QString& cleaned) {
    std::vector<ParsedRawQwenCue> cues;
    static const QRegularExpression reRangeLine(QStringLiteral(
        "^\\s*[\\[<]?([0-9]+(?::[0-9]{1,2}){0,2}(?:[\\.,][0-9]+)?(?:ms|sec|s|秒)?)[\\]>]?\\s*"
        "(?:-->|->|[-–—~至到])\\s*"
        "[\\[<]?([0-9]+(?::[0-9]{1,2}){0,2}(?:[\\.,][0-9]+)?(?:ms|sec|s|秒)?)[\\]>]?\\s*[:：]?\\s*(.+)$"));
    static const QRegularExpression reAudioTokenSpan(QStringLiteral(
        "<\\|?([0-9]+(?:\\.[0-9]+)?)\\|?>\\s*([^<]+?)\\s*(?:<\\|?([0-9]+(?:\\.[0-9]+)?)\\|?>)?(?=\\s*(?:<\\|?|$))"));

    const QStringList lines = cleaned.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty()) continue;

        if (const auto m = reRangeLine.match(line); m.hasMatch()) {
            ParsedRawQwenCue cue;
            cue.hasStart = parseQwenTimestampValue(m.captured(1), &cue.startSec, &cue.ambiguousStartNum);
            cue.hasEnd = parseQwenTimestampValue(m.captured(2), &cue.endSec, &cue.ambiguousEndNum);
            cue.text = m.captured(3).trimmed();
            if (!cue.text.isEmpty()) {
                cues.push_back(std::move(cue));
            }
            continue;
        }

        auto it = reAudioTokenSpan.globalMatch(line);
        while (it.hasNext()) {
            const auto m = it.next();
            ParsedRawQwenCue cue;
            cue.hasStart = parseQwenTimestampValue(m.captured(1), &cue.startSec, &cue.ambiguousStartNum);
            cue.text = m.captured(2).trimmed();
            if (!m.captured(3).isEmpty()) {
                cue.hasEnd = parseQwenTimestampValue(m.captured(3), &cue.endSec, &cue.ambiguousEndNum);
            }
            if (!cue.text.isEmpty() && cue.hasStart) {
                cues.push_back(std::move(cue));
            }
        }
    }
    return cues;
}

std::vector<SubtitleSegment> splitSentenceTextAcrossChunk(const QString& text,
                                                          double chunkOffsetSec,
                                                          double chunkDurationSec) {
    std::vector<SubtitleSegment> out;
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return out;
    }

    static const QRegularExpression reSentSplit(QStringLiteral("(?<=[。！？!?])\\s*"));
    const QStringList rawParts = trimmed.split(reSentSplit, Qt::SkipEmptyParts);
    QStringList parts;
    for (const QString& p : rawParts) {
        const QString c = p.trimmed();
        if (!c.isEmpty()) {
            parts << c;
        }
    }
    if (parts.size() <= 1) {
        SubtitleSegment seg;
        seg.index = 1;
        seg.startSec = chunkOffsetSec;
        seg.endSec = chunkOffsetSec + std::max(0.8, chunkDurationSec);
        seg.text = trimmed;
        out.push_back(std::move(seg));
        return out;
    }

    int totalChars = 0;
    for (const QString& p : parts) {
        totalChars += std::max(1, static_cast<int>(p.length()));
    }
    double cursor = chunkOffsetSec;
    const double span = std::max(1.0, chunkDurationSec);
    for (int i = 0; i < parts.size(); ++i) {
        const double frac = static_cast<double>(std::max(1, static_cast<int>(parts[i].length()))) / totalChars;
        const double dur = std::max(0.5, span * frac);
        SubtitleSegment seg;
        seg.index = i + 1;
        seg.startSec = cursor;
        seg.endSec = (i == parts.size() - 1) ? (chunkOffsetSec + span) : std::min(chunkOffsetSec + span, cursor + dur);
        seg.text = parts[i];
        cursor = seg.endSec;
        out.push_back(std::move(seg));
    }
    return out;
}
} // namespace

AiSpeechService::AiSpeechService(QObject* parent)
    : QObject(parent) {
    connect(&m_localWhisper, &SpeechTranscriber::progressChanged,
            this, &AiSpeechService::progressChanged);
    connect(&m_localWhisper, &SpeechTranscriber::segmentRecognized,
            this, &AiSpeechService::segmentRecognized);
    connect(&m_localWhisper, &SpeechTranscriber::finished, this,
            [this](bool ok, const std::vector<SubtitleSegment>& segs, const QString& err) {
                if (!ok) {
                    emit transcriptionFinished(false, segs, err);
                    return;
                }
                const auto& cfg = AppSettings::instance().config();
                auto formatted = applySubtitleFormattingPolicy(
                    segs, cfg.subtitleMaxLineChars, cfg.subtitleMaxSegDurationSec);
                emit transcriptionFinished(true, formatted, err);
            });

    m_tencentPollTimer.setInterval(1200);
    m_tencentPollTimer.setSingleShot(true);
    connect(&m_tencentPollTimer, &QTimer::timeout, this, &AiSpeechService::pollTencentTask);

    m_retryTimer.setSingleShot(true);
}

AiSpeechService::~AiSpeechService() {
    cancel();
}

void AiSpeechService::cleanupActiveJobs() {
    m_tencentPollTimer.stop();
    m_retryTimer.stop();
    m_retryTimer.disconnect(this);
    if (m_prepProcess) {
        m_prepProcess->disconnect(this);
        if (m_prepProcess->state() != QProcess::NotRunning) {
            m_prepProcess->kill();
            m_prepProcess->waitForFinished(1500);
        }
        m_prepProcess->deleteLater();
        m_prepProcess = nullptr;
    }
    if (m_activeReply) {
        m_activeReply->disconnect(this);
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply = nullptr;
    }
    m_chunks.clear();
    m_chunkIdx = 0;
    m_chunkRetryCount = 0;
    m_collectedSegments.clear();
    m_baiduAccessToken.clear();
    m_decodedWavPath.clear();
    m_qwenPrepStderr.clear();
    m_currentTencentTaskId = 0;
    m_tencentPollAttempts = 0;
    m_llmBatches.clear();
    m_llmBatchIdx = 0;
    m_llmRetryCount = 0;
    m_llmAccumulated.clear();
    m_tempDir.reset();
}

bool AiSpeechService::isTransientHttpFailure(int httpStatusCode, QNetworkReply::NetworkError netErr) {
    if (httpStatusCode == 408 || httpStatusCode == 429 ||
        httpStatusCode == 500 || httpStatusCode == 502 ||
        httpStatusCode == 503 || httpStatusCode == 504) {
        return true;
    }
    return netErr == QNetworkReply::TimeoutError ||
           netErr == QNetworkReply::TemporaryNetworkFailureError ||
           netErr == QNetworkReply::RemoteHostClosedError ||
           netErr == QNetworkReply::NetworkSessionFailedError ||
           netErr == QNetworkReply::UnknownNetworkError;
}

std::vector<std::vector<SubtitleSegment>> AiSpeechService::splitSubtitleBatches(
    const std::vector<SubtitleSegment>& segments,
    int maxCuesPerBatch,
    int maxCharsPerBatch) {
    std::vector<std::vector<SubtitleSegment>> batches;
    if (segments.empty()) {
        return batches;
    }
    const int cueCap = std::max(1, maxCuesPerBatch);
    const int charCap = std::max(200, maxCharsPerBatch);

    std::vector<SubtitleSegment> cur;
    int curChars = 0;
    for (const auto& seg : segments) {
        const int segChars = static_cast<int>(seg.text.size()) + 12;
        if (!cur.empty() &&
            (static_cast<int>(cur.size()) >= cueCap || curChars + segChars > charCap)) {
            batches.push_back(std::move(cur));
            cur.clear();
            curChars = 0;
        }
        cur.push_back(seg);
        curChars += segChars;
    }
    if (!cur.empty()) {
        batches.push_back(std::move(cur));
    }
    return batches;
}

bool AiSpeechService::scheduleChunkRetryIfTransient(int httpCode,
                                                    QNetworkReply::NetworkError netErr,
                                                    const QString& vendorTag) {
    constexpr int kMaxChunkRetries = 2;
    if (!isTransientHttpFailure(httpCode, netErr) || m_chunkRetryCount >= kMaxChunkRetries) {
        return false;
    }
    ++m_chunkRetryCount;
    const int delayMs = 1200 * (1 << (m_chunkRetryCount - 1));
    AppLogger::instance().log(
        LogLevel::Warning,
        vendorTag,
        QStringLiteral("Transient HTTP/network error (http=%1, err=%2) on chunk %3/%4, retrying #%5 in %6ms")
            .arg(httpCode)
            .arg(static_cast<int>(netErr))
            .arg(m_chunkIdx + 1)
            .arg(m_chunks.size())
            .arg(m_chunkRetryCount)
            .arg(delayMs));
    emit progressChanged(
        15 + static_cast<int>((static_cast<double>(m_chunkIdx) / std::max<double>(1.0, static_cast<double>(m_chunks.size()))) * 80.0),
        QStringLiteral("%1 分片 %2/%3 遇到网络抖动/限流，%4 秒后自动第 %5 次重试...")
            .arg(vendorTag)
            .arg(m_chunkIdx + 1)
            .arg(m_chunks.size())
            .arg(delayMs / 1000.0, 0, 'f', 1)
            .arg(m_chunkRetryCount));
    m_retryTimer.disconnect(this);
    connect(&m_retryTimer, &QTimer::timeout, this, &AiSpeechService::processNextChunk);
    m_retryTimer.start(delayMs);
    return true;
}

void AiSpeechService::cancel() {
    m_cancelled = true;
    m_localWhisper.cancel();
    cleanupActiveJobs();
}

void AiSpeechService::startTranscription(const MediaAsset& asset,
                                         int audioIndex,
                                         const AiModelProfile& profile) {
    cancel();
    m_cancelled = false;
    m_activeAsset = asset;
    m_activeAudioIndex = audioIndex;
    m_activeProfile = profile;

    if (!asset.hasAudio || audioIndex < 0 || audioIndex >= static_cast<int>(asset.audioTracks.size())) {
        emit transcriptionFinished(false, {}, QStringLiteral("当前媒体不包含可用的音频轨道"));
        return;
    }

    if (profile.backend == AiBackendKind::LocalWhisperCpp) {
        m_localWhisper.startTranscription(asset, audioIndex, profile.localModelPath, profile.language,
                                          AppSettings::instance().config().aiGlossaryPrompt);
        return;
    }

    if (profile.baseUrl.trimmed().isEmpty() || profile.modelName.trimmed().isEmpty()) {
        emit transcriptionFinished(false, {}, QStringLiteral("模型配置缺少接口地址 (Base URL) 或模型/引擎名称"));
        return;
    }

    switch (profile.backend) {
    case AiBackendKind::OpenAiAudioTranscription:
        // OpenAI-compatible /audio/transcriptions typically caps single uploads at ~25MB.
        // At 64kbps mono MP3 (~0.48MB/min), chunk anything over 20 minutes into 15-minute segments.
        if (asset.durationSec > 1200.0) {
            startChunkedAsr(asset, audioIndex, profile, 900.0, QStringLiteral("mp3"));
        } else {
            runOpenAiTranscription(asset, audioIndex, profile);
        }
        break;
    case AiBackendKind::QwenAudioChat:
        startQwenAcousticAsr(asset, audioIndex, profile);
        break;
    case AiBackendKind::BaiduSpeechAsr:
        if (profile.apiKey.trimmed().isEmpty() || profile.secretKey.trimmed().isEmpty()) {
            emit transcriptionFinished(false, {}, QStringLiteral("请先填写百度智能云语音 API Key 和 Secret Key"));
            return;
        }
        emit progressChanged(4, QStringLiteral("正在获取百度语音 Access Token..."));
        fetchBaiduToken(profile.apiKey, profile.secretKey, [this, asset, audioIndex, profile](bool ok, const QString& token, const QString& err) {
            if (m_cancelled) {
                emit transcriptionFinished(false, {}, QStringLiteral("已取消"));
                return;
            }
            if (!ok) {
                emit transcriptionFinished(false, {}, err);
                return;
            }
            m_baiduAccessToken = token;
            startChunkedAsr(asset, audioIndex, profile, 50.0, QStringLiteral("wav"));
        });
        break;
    case AiBackendKind::ByteDanceSpeechFlash:
        if (profile.apiKey.trimmed().isEmpty()) {
            emit transcriptionFinished(false, {}, QStringLiteral("请先填写字节火山引擎语音 App Key / X-Api-Key"));
            return;
        }
        startChunkedAsr(asset, audioIndex, profile, 60.0, QStringLiteral("mp3"));
        break;
    case AiBackendKind::TencentCloudAsr:
        if (profile.apiKey.trimmed().isEmpty() || profile.secretKey.trimmed().isEmpty()) {
            emit transcriptionFinished(false, {}, QStringLiteral("请先填写腾讯云 SecretId 与 SecretKey"));
            return;
        }
        startChunkedAsr(asset, audioIndex, profile, 120.0, QStringLiteral("mp3"));
        break;
    case AiBackendKind::LlmTextOnly:
    case AiBackendKind::LocalWhisperCpp:
        emit transcriptionFinished(false, {}, QStringLiteral("所选模型为纯文本大模型，不支持直接音频转录（请用于字幕校对/翻译/总结）"));
        break;
    }
}

void AiSpeechService::runOpenAiTranscription(const MediaAsset& asset,
                                             int audioIndex,
                                             const AiModelProfile& profile) {
    m_tempDir = std::make_unique<QTemporaryDir>();
    if (!m_tempDir->isValid()) {
        emit transcriptionFinished(false, {}, QStringLiteral("创建临时目录失败"));
        return;
    }

    const QString mp3Path = m_tempDir->filePath(QStringLiteral("asr_upload.mp3"));
    emit progressChanged(8, QStringLiteral("正在压缩音频为 16kHz 单声道以准备上传..."));

    m_prepProcess = new QProcess(this);
    connect(m_prepProcess, &QProcess::finished, this,
            [this, mp3Path, profile](int exitCode, QProcess::ExitStatus status) {
                if (m_prepProcess) {
                    m_prepProcess->deleteLater();
                    m_prepProcess = nullptr;
                }
                if (m_cancelled) {
                    emit transcriptionFinished(false, {}, QStringLiteral("已取消"));
                    return;
                }
                if (status != QProcess::NormalExit || exitCode != 0 || !QFileInfo::exists(mp3Path)) {
                    emit transcriptionFinished(false, {}, QStringLiteral("FFmpeg 提取音频失败"));
                    return;
                }

                emit progressChanged(25, QStringLiteral("正在调用 %1 转录...").arg(profile.modelName));

                auto* multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
                QHttpPart modelPart;
                modelPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"model\"")));
                modelPart.setBody(profile.modelName.toUtf8());
                multiPart->append(modelPart);

                QHttpPart fmtPart;
                fmtPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"response_format\"")));
                fmtPart.setBody("verbose_json");
                multiPart->append(fmtPart);

                if (!profile.language.isEmpty() && profile.language != QStringLiteral("auto")) {
                    QHttpPart langPart;
                    langPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"language\"")));
                    langPart.setBody(profile.language.toUtf8());
                    multiPart->append(langPart);
                }
                const QString glossaryPrompt = AppSettings::instance().config().aiGlossaryPrompt.trimmed();
                if (!glossaryPrompt.isEmpty()) {
                    QHttpPart promptPart;
                    promptPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"prompt\"")));
                    promptPart.setBody(glossaryPrompt.toUtf8());
                    multiPart->append(promptPart);
                }

                auto* audioFile = new QFile(mp3Path, multiPart);
                if (!audioFile->open(QIODevice::ReadOnly)) {
                    multiPart->deleteLater();
                    emit transcriptionFinished(false, {}, QStringLiteral("无法读取临时音频文件"));
                    return;
                }
                QHttpPart filePart;
                filePart.setHeader(QNetworkRequest::ContentTypeHeader, QVariant(QStringLiteral("audio/mpeg")));
                filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                                   QVariant(QStringLiteral("form-data; name=\"file\"; filename=\"audio.mp3\"")));
                filePart.setBodyDevice(audioFile);
                multiPart->append(filePart);

                const QUrl url(normalizeApiBase(profile.baseUrl) + QStringLiteral("/audio/transcriptions"));
                QNetworkRequest req(url);
                req.setTransferTimeout(aiTransferTimeoutMs());
                if (!profile.apiKey.trimmed().isEmpty()) {
                    req.setRawHeader("Authorization", QByteArray("Bearer ") + profile.apiKey.trimmed().toUtf8());
                }

                m_activeReply = m_nam.post(req, multiPart);
                multiPart->setParent(m_activeReply);

                connect(m_activeReply, &QNetworkReply::finished, this, [this]() {
                    QNetworkReply* reply = m_activeReply;
                    m_activeReply = nullptr;
                    if (!reply) return;
                    reply->deleteLater();

                    if (m_cancelled) {
                        emit transcriptionFinished(false, {}, QStringLiteral("已取消"));
                        return;
                    }

                    const QByteArray resp = reply->readAll();
                    if (reply->error() != QNetworkReply::NoError) {
                        const QString err = QStringLiteral("接口请求失败 (%1): %2")
                                                .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
                                                .arg(resp.isEmpty() ? reply->errorString() : QString::fromUtf8(resp.left(400)));
                        MM_LOG_ERR("AI-ASR", err);
                        emit transcriptionFinished(false, {}, err);
                        return;
                    }

                    auto segs = parseOpenAiTranscriptionJson(resp, m_activeAsset.durationSec);
                    const auto& cfg = AppSettings::instance().config();
                    segs = applySubtitleFormattingPolicy(segs, cfg.subtitleMaxLineChars, cfg.subtitleMaxSegDurationSec);
                    for (const auto& s : segs) {
                        emit segmentRecognized(s);
                    }
                    emit progressChanged(100, QStringLiteral("识别完成（共 %1 条字幕）").arg(segs.size()));
                    emit transcriptionFinished(true, segs, QString());
                    m_tempDir.reset();
                });
            });

    m_prepProcess->start(TranscodeQueueManager::findFfmpegExecutable(), {
        QStringLiteral("-y"),
        QStringLiteral("-i"), asset.filePath,
        QStringLiteral("-map"), QStringLiteral("0:a:%1").arg(audioIndex),
        QStringLiteral("-vn"),
        QStringLiteral("-af"), QStringLiteral("aresample=async=1:first_pts=0"),
        QStringLiteral("-ar"), QStringLiteral("16000"),
        QStringLiteral("-ac"), QStringLiteral("1"),
        QStringLiteral("-c:a"), QStringLiteral("libmp3lame"),
        QStringLiteral("-b:a"), QStringLiteral("64k"),
        mp3Path
    });
}

void AiSpeechService::startChunkedAsr(const MediaAsset& asset,
                                      int audioIndex,
                                      const AiModelProfile& profile,
                                      double chunkLenSec,
                                      const QString& ext) {
    m_tempDir = std::make_unique<QTemporaryDir>();
    if (!m_tempDir->isValid()) {
        emit transcriptionFinished(false, {}, QStringLiteral("创建临时目录失败"));
        return;
    }

    const double totalDur = std::max(1.0, asset.durationSec);
    const int numChunks = std::max(1, static_cast<int>(std::ceil(totalDur / chunkLenSec)));
    m_chunks.clear();
    m_chunkIdx = 0;
    m_collectedSegments.clear();

    emit progressChanged(8, QStringLiteral("正在按 %1 秒分片准备音频 (%2 片) 供 %3 识别...")
                                .arg(static_cast<int>(chunkLenSec))
                                .arg(numChunks)
                                .arg(profile.name));

    const QString pattern = m_tempDir->filePath(QStringLiteral("chunk_%03d.%1").arg(ext));
    const QString listCsvPath = m_tempDir->filePath(QStringLiteral("segments.csv"));
    m_prepProcess = new QProcess(this);
    connect(m_prepProcess, &QProcess::finished, this,
            [this, totalDur, chunkLenSec, ext, listCsvPath](int exitCode, QProcess::ExitStatus status) {
                if (m_prepProcess) {
                    m_prepProcess->deleteLater();
                    m_prepProcess = nullptr;
                }
                if (m_cancelled) {
                    emit transcriptionFinished(false, {}, QStringLiteral("已取消"));
                    return;
                }
                if (status != QProcess::NormalExit || exitCode != 0) {
                    emit transcriptionFinished(false, {}, QStringLiteral("FFmpeg 音频切片失败"));
                    return;
                }

                QDir dir(m_tempDir->path());
                QFile csvFile(listCsvPath);
                if (csvFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    while (!csvFile.atEnd()) {
                        const QString line = QString::fromUtf8(csvFile.readLine()).trimmed();
                        if (line.isEmpty()) continue;
                        const QStringList cols = line.split(QLatin1Char(','));
                        if (cols.size() >= 3) {
                            bool okStart = false, okEnd = false;
                            const double segStart = cols[1].trimmed().toDouble(&okStart);
                            const double segEnd = cols[2].trimmed().toDouble(&okEnd);
                            const QString chunkFile = dir.filePath(QFileInfo(cols[0].trimmed()).fileName());
                            if (okStart && okEnd && QFileInfo::exists(chunkFile)) {
                                AudioChunkJob job;
                                job.filePath = chunkFile;
                                job.startSec = std::max(0.0, segStart);
                                job.durationSec = std::max(0.25, segEnd - job.startSec);
                                m_chunks.push_back(std::move(job));
                            }
                        }
                    }
                }

                if (m_chunks.empty()) {
                    const QStringList files = dir.entryList({QStringLiteral("chunk_*.%1").arg(ext)}, QDir::Files, QDir::Name);
                    double cursor = 0.0;
                    for (const QString& f : files) {
                        AudioChunkJob job;
                        job.filePath = dir.filePath(f);
                        job.startSec = cursor;
                        job.durationSec = std::min(chunkLenSec, std::max(1.0, totalDur - cursor));
                        cursor += chunkLenSec;
                        m_chunks.push_back(std::move(job));
                    }
                }

                if (m_chunks.empty()) {
                    emit transcriptionFinished(false, {}, QStringLiteral("未生成有效音频切片"));
                    return;
                }
                processNextChunk();
            });

    QStringList args = {
        QStringLiteral("-y"),
        QStringLiteral("-i"), asset.filePath,
        QStringLiteral("-map"), QStringLiteral("0:a:%1").arg(audioIndex),
        QStringLiteral("-vn"),
        QStringLiteral("-af"), QStringLiteral("aresample=async=1:first_pts=0"),
        QStringLiteral("-ar"), QStringLiteral("16000"),
        QStringLiteral("-ac"), QStringLiteral("1")
    };
    if (ext == QStringLiteral("wav")) {
        args << QStringLiteral("-c:a") << QStringLiteral("pcm_s16le");
    } else {
        args << QStringLiteral("-c:a") << QStringLiteral("libmp3lame")
             << QStringLiteral("-b:a") << QStringLiteral("64k");
    }
    args << QStringLiteral("-f") << QStringLiteral("segment")
         << QStringLiteral("-segment_time") << QString::number(chunkLenSec, 'f', 1)
         << QStringLiteral("-segment_list") << listCsvPath
         << QStringLiteral("-segment_list_type") << QStringLiteral("csv")
         << QStringLiteral("-reset_timestamps") << QStringLiteral("1")
         << pattern;

    m_prepProcess->start(TranscodeQueueManager::findFfmpegExecutable(), args);
}

std::vector<AiSpeechService::AudioChunkJob> AiSpeechService::buildAcousticQwenChunks(
    const std::vector<SegmentMarker>& speechSegments,
    double totalDurationSec,
    double maxChunkSec) {
    std::vector<AudioChunkJob> chunks;
    if (totalDurationSec <= 0.0) {
        return chunks;
    }

    const double safeMaxChunk = std::clamp(maxChunkSec, 4.0, 45.0);
    std::vector<std::pair<double, double>> cleanSegs;
    cleanSegs.reserve(speechSegments.size());
    for (const auto& s : speechSegments) {
        const double st = std::clamp(s.startSec, 0.0, totalDurationSec);
        const double en = std::clamp(s.endSec, 0.0, totalDurationSec);
        if (en - st >= 0.08) {
            cleanSegs.emplace_back(st, en);
        }
    }
    std::sort(cleanSegs.begin(), cleanSegs.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });

    if (cleanSegs.empty()) {
        double cursor = 0.0;
        while (cursor < totalDurationSec - 0.05) {
            const double dur = std::min(safeMaxChunk, totalDurationSec - cursor);
            AudioChunkJob job;
            job.startSec = cursor;
            job.durationSec = dur;
            job.speechWindows.emplace_back(0.0, dur);
            chunks.push_back(std::move(job));
            cursor += dur;
        }
        return chunks;
    }

    constexpr double kPadBefore = 0.12;
    constexpr double kPadAfter = 0.18;
    constexpr double kMaxMergeGapSec = 2.0;

    auto appendJob = [&chunks](double cutStart, double cutEnd,
                                const std::vector<std::pair<double, double>>& rawSegsInChunk) {
        const double prevEnd = chunks.empty() ? 0.0 : (chunks.back().startSec + chunks.back().durationSec);
        const double finalStart = std::max(prevEnd, cutStart);
        const double finalEnd = std::max(finalStart + 0.15, cutEnd);
        const double dur = finalEnd - finalStart;
        AudioChunkJob job;
        job.startSec = finalStart;
        job.durationSec = dur;
        for (const auto& [rs, re] : rawSegsInChunk) {
            const double relS = std::clamp(rs - finalStart, 0.0, dur);
            const double relE = std::clamp(re - finalStart, 0.0, dur);
            if (relE - relS >= 0.05) {
                job.speechWindows.emplace_back(relS, relE);
            }
        }
        chunks.push_back(std::move(job));
    };

    std::size_t idx = 0;
    while (idx < cleanSegs.size()) {
        const double prevChunkEnd = chunks.empty() ? 0.0 : (chunks.back().startSec + chunks.back().durationSec);
        const auto& first = cleanSegs[idx];
        const double firstDur = first.second - first.first;

        if (firstDur > safeMaxChunk) {
            const double fullStart = std::max(prevChunkEnd, first.first - kPadBefore);
            const double fullEnd = std::min(totalDurationSec, first.second + kPadAfter);
            const int parts = std::max(2, static_cast<int>(std::ceil((fullEnd - fullStart) / safeMaxChunk)));
            const double step = (fullEnd - fullStart) / parts;
            for (int p = 0; p < parts; ++p) {
                const double ps = (p == 0) ? fullStart : (fullStart + p * step);
                const double pe = (p + 1 == parts) ? fullEnd : (fullStart + (p + 1) * step);
                appendJob(ps, pe, {first});
            }
            ++idx;
            continue;
        }

        const double chunkStart = std::max(prevChunkEnd, first.first - kPadBefore);
        double chunkEnd = std::min(totalDurationSec, first.second + kPadAfter);
        std::vector<std::pair<double, double>> grouped = {first};
        ++idx;

        while (idx < cleanSegs.size()) {
            const auto& next = cleanSegs[idx];
            const double gap = next.first - grouped.back().second;
            const double candidateEnd = std::min(totalDurationSec, next.second + kPadAfter);
            if (gap <= kMaxMergeGapSec && (candidateEnd - chunkStart) <= safeMaxChunk) {
                chunkEnd = std::max(chunkEnd, candidateEnd);
                grouped.push_back(next);
                ++idx;
            } else {
                break;
            }
        }
        appendJob(chunkStart, chunkEnd, grouped);
    }

    return chunks;
}

void AiSpeechService::startQwenAcousticAsr(const MediaAsset& asset,
                                           int audioIndex,
                                           const AiModelProfile& profile) {
    m_tempDir = std::make_unique<QTemporaryDir>();
    if (!m_tempDir->isValid()) {
        emit transcriptionFinished(false, {}, QStringLiteral("创建临时目录失败"));
        return;
    }

    m_chunks.clear();
    m_chunkIdx = 0;
    m_collectedSegments.clear();
    m_qwenPrepStderr.clear();
    m_decodedWavPath = m_tempDir->filePath(QStringLiteral("decoded_16k.wav"));

    emit progressChanged(8, QStringLiteral("正在对音频重采样对齐与检测人声区间 (%1)...").arg(profile.name));

    m_prepProcess = new QProcess(this);
    connect(m_prepProcess, &QProcess::readyReadStandardError, this, [this]() {
        if (m_prepProcess) {
            m_qwenPrepStderr.append(QString::fromUtf8(m_prepProcess->readAllStandardError()));
        }
    });
    connect(m_prepProcess, &QProcess::finished, this,
            [this, asset](int exitCode, QProcess::ExitStatus status) {
                if (m_prepProcess) {
                    m_qwenPrepStderr.append(QString::fromUtf8(m_prepProcess->readAllStandardError()));
                    m_prepProcess->deleteLater();
                    m_prepProcess = nullptr;
                }
                if (m_cancelled) {
                    emit transcriptionFinished(false, {}, QStringLiteral("已取消"));
                    return;
                }
                if (status != QProcess::NormalExit || exitCode != 0 || !QFileInfo::exists(m_decodedWavPath)) {
                    emit transcriptionFinished(false, {}, QStringLiteral("FFmpeg 时间轴重采样与人声检测失败"));
                    return;
                }

                const double actualDur = readDecodedPcmWavDurationSec(m_decodedWavPath, asset.durationSec);
                const auto speechSegs = SilenceDetector::parseSilenceOutput(m_qwenPrepStderr, actualDur, 0.35);
                const double maxChunkSec = static_cast<double>(
                    std::clamp(AppSettings::instance().config().asrChunkDurationSec, 10, 45));
                m_chunks = buildAcousticQwenChunks(speechSegs, actualDur, maxChunkSec);
                for (std::size_t i = 0; i < m_chunks.size(); ++i) {
                    m_chunks[i].filePath = m_tempDir->filePath(
                        QStringLiteral("qwen_chunk_%1.mp3").arg(static_cast<int>(i), 3, 10, QChar('0')));
                }

                MM_LOG_INFO("AI-Qwen",
                            QStringLiteral("decodedDur=%1s, assetDur=%2s, speechSegs=%3, acousticChunks=%4")
                                .arg(actualDur, 0, 'f', 3)
                                .arg(asset.durationSec, 0, 'f', 3)
                                .arg(speechSegs.size())
                                .arg(m_chunks.size()));

                if (m_chunks.empty()) {
                    emit transcriptionFinished(false, {}, QStringLiteral("未检测到有效音频片段"));
                    return;
                }
                processNextChunk();
            });

    m_prepProcess->start(TranscodeQueueManager::findFfmpegExecutable(), {
        QStringLiteral("-y"),
        QStringLiteral("-i"), asset.filePath,
        QStringLiteral("-map"), QStringLiteral("0:a:%1").arg(audioIndex),
        QStringLiteral("-vn"),
        QStringLiteral("-af"), QStringLiteral("aresample=async=1:first_pts=0,silencedetect=noise=-38dB:d=0.45"),
        QStringLiteral("-ar"), QStringLiteral("16000"),
        QStringLiteral("-ac"), QStringLiteral("1"),
        QStringLiteral("-c:a"), QStringLiteral("pcm_s16le"),
        m_decodedWavPath
    });
}

void AiSpeechService::finishChunkCollection() {
    const auto& cfg = AppSettings::instance().config();
    m_collectedSegments = applySubtitleFormattingPolicy(
        m_collectedSegments, cfg.subtitleMaxLineChars, cfg.subtitleMaxSegDurationSec);
    for (std::size_t i = 0; i < m_collectedSegments.size(); ++i) {
        m_collectedSegments[i].index = static_cast<int>(i) + 1;
    }
    emit progressChanged(100, QStringLiteral("识别完成（共 %1 条字幕）").arg(m_collectedSegments.size()));
    emit transcriptionFinished(true, m_collectedSegments, QString());
    m_tempDir.reset();
}

void AiSpeechService::processNextChunk() {
    if (m_cancelled) {
        emit transcriptionFinished(false, {}, QStringLiteral("已取消"));
        return;
    }
    if (m_chunkIdx >= m_chunks.size()) {
        finishChunkCollection();
        return;
    }

    const AudioChunkJob& job = m_chunks[m_chunkIdx];
    const int pct = 15 + static_cast<int>(
        (static_cast<double>(m_chunkIdx) / static_cast<double>(m_chunks.size())) * 80.0);
    emit progressChanged(pct, QStringLiteral("正在识别分片 %1/%2 (%3)...")
                                  .arg(m_chunkIdx + 1)
                                  .arg(m_chunks.size())
                                  .arg(m_activeProfile.name));

    switch (m_activeProfile.backend) {
    case AiBackendKind::OpenAiAudioTranscription:
        processOpenAiChunk(job);
        break;
    case AiBackendKind::QwenAudioChat:
        processQwenChunk(job);
        break;
    case AiBackendKind::BaiduSpeechAsr:
        processBaiduChunk(job);
        break;
    case AiBackendKind::ByteDanceSpeechFlash:
        processByteDanceChunk(job);
        break;
    case AiBackendKind::TencentCloudAsr:
        processTencentChunk(job);
        break;
    default:
        emit transcriptionFinished(false, {}, QStringLiteral("不支持的分片识别后端"));
        break;
    }
}

void AiSpeechService::processOpenAiChunk(const AudioChunkJob& job) {
    auto* multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart modelPart;
    modelPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"model\"")));
    modelPart.setBody(m_activeProfile.modelName.toUtf8());
    multiPart->append(modelPart);

    QHttpPart fmtPart;
    fmtPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"response_format\"")));
    fmtPart.setBody("verbose_json");
    multiPart->append(fmtPart);

    if (!m_activeProfile.language.isEmpty() && m_activeProfile.language != QStringLiteral("auto")) {
        QHttpPart langPart;
        langPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"language\"")));
        langPart.setBody(m_activeProfile.language.toUtf8());
        multiPart->append(langPart);
    }
    const QString glossaryPrompt = AppSettings::instance().config().aiGlossaryPrompt.trimmed();
    if (!glossaryPrompt.isEmpty()) {
        QHttpPart promptPart;
        promptPart.setHeader(QNetworkRequest::ContentDispositionHeader, QVariant(QStringLiteral("form-data; name=\"prompt\"")));
        promptPart.setBody(glossaryPrompt.toUtf8());
        multiPart->append(promptPart);
    }

    auto* audioFile = new QFile(job.filePath, multiPart);
    if (!audioFile->open(QIODevice::ReadOnly)) {
        multiPart->deleteLater();
        emit transcriptionFinished(false, {}, QStringLiteral("无法读取音频分片文件"));
        return;
    }
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentTypeHeader, QVariant(QStringLiteral("audio/mpeg")));
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QStringLiteral("form-data; name=\"file\"; filename=\"chunk.mp3\"")));
    filePart.setBodyDevice(audioFile);
    multiPart->append(filePart);

    const QUrl url(normalizeApiBase(m_activeProfile.baseUrl) + QStringLiteral("/audio/transcriptions"));
    QNetworkRequest req(url);
    req.setTransferTimeout(aiTransferTimeoutMs());
    if (!m_activeProfile.apiKey.trimmed().isEmpty()) {
        req.setRawHeader("Authorization", QByteArray("Bearer ") + m_activeProfile.apiKey.trimmed().toUtf8());
    }

    m_activeReply = m_nam.post(req, multiPart);
    multiPart->setParent(m_activeReply);
    connect(m_activeReply, &QNetworkReply::finished, this, [this, job]() {
        QNetworkReply* reply = m_activeReply;
        m_activeReply = nullptr;
        if (!reply) return;
        reply->deleteLater();
        if (m_cancelled) { emit transcriptionFinished(false, {}, QStringLiteral("已取消")); return; }

        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray resp = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            if (scheduleChunkRetryIfTransient(httpCode, reply->error(), QStringLiteral("AI-OpenAI"))) {
                return;
            }
            const QString err = QStringLiteral("OpenAI 音频分片请求失败 (%1): %2")
                                    .arg(httpCode)
                                    .arg(resp.isEmpty() ? reply->errorString() : QString::fromUtf8(resp.left(400)));
            MM_LOG_ERR("AI-OpenAI", err);
            emit transcriptionFinished(false, {}, err);
            return;
        }

        auto chunkSegs = parseOpenAiTranscriptionJson(resp, job.durationSec);
        for (SubtitleSegment& seg : chunkSegs) {
            seg.startSec += job.startSec;
            seg.endSec += job.startSec;
            seg.index = static_cast<int>(m_collectedSegments.size()) + 1;
            m_collectedSegments.push_back(seg);
            emit segmentRecognized(seg);
        }
        m_chunkRetryCount = 0;
        ++m_chunkIdx;
        processNextChunk();
    });
}

void AiSpeechService::processQwenChunk(const AudioChunkJob& job) {
    if (!QFileInfo::exists(job.filePath) && !m_decodedWavPath.isEmpty() && QFileInfo::exists(m_decodedWavPath)) {
        m_prepProcess = new QProcess(this);
        connect(m_prepProcess, &QProcess::finished, this,
                [this, job](int exitCode, QProcess::ExitStatus status) {
                    if (m_prepProcess) {
                        m_prepProcess->deleteLater();
                        m_prepProcess = nullptr;
                    }
                    if (m_cancelled) {
                        emit transcriptionFinished(false, {}, QStringLiteral("已取消"));
                        return;
                    }
                    if (status != QProcess::NormalExit || exitCode != 0 || !QFileInfo::exists(job.filePath)) {
                        emit transcriptionFinished(false, {}, QStringLiteral("提取人声切片失败"));
                        return;
                    }
                    sendQwenChunkHttpRequest(job);
                });
        m_prepProcess->start(TranscodeQueueManager::findFfmpegExecutable(), {
            QStringLiteral("-y"),
            QStringLiteral("-ss"), QString::number(job.startSec, 'f', 3),
            QStringLiteral("-t"), QString::number(job.durationSec, 'f', 3),
            QStringLiteral("-i"), m_decodedWavPath,
            QStringLiteral("-ar"), QStringLiteral("16000"),
            QStringLiteral("-ac"), QStringLiteral("1"),
            QStringLiteral("-c:a"), QStringLiteral("libmp3lame"),
            QStringLiteral("-b:a"), QStringLiteral("64k"),
            job.filePath
        });
        return;
    }
    sendQwenChunkHttpRequest(job);
}

void AiSpeechService::sendQwenChunkHttpRequest(const AudioChunkJob& job) {
    QFile f(job.filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        emit transcriptionFinished(false, {}, QStringLiteral("读取音频分片失败"));
        return;
    }
    const QByteArray b64 = f.readAll().toBase64();

    QJsonObject audioObj;
    audioObj[QStringLiteral("data")] = QStringLiteral("data:audio/mp3;base64,") + QString::fromLatin1(b64);
    audioObj[QStringLiteral("format")] = QStringLiteral("mp3");

    QJsonObject audioContent;
    audioContent[QStringLiteral("type")] = QStringLiteral("input_audio");
    audioContent[QStringLiteral("input_audio")] = audioObj;

    QString langHint = QStringLiteral("请按原语言识别");
    if (!m_activeProfile.language.isEmpty() && m_activeProfile.language != QStringLiteral("auto")) {
        langHint = QStringLiteral("请以语言代码 %1 识别").arg(m_activeProfile.language);
    }

    QString windowHint;
    if (!job.speechWindows.empty()) {
        QStringList winParts;
        for (const auto& [ws, we] : job.speechWindows) {
            winParts << QStringLiteral("[%1-%2]").arg(ws, 0, 'f', 2).arg(we, 0, 'f', 2);
        }
        windowHint = QStringLiteral("；人声活跃参考区间(秒): %1").arg(winParts.join(QStringLiteral(", ")));
    }

    const QString glossary = AppSettings::instance().config().aiGlossaryPrompt.trimmed();
    const QString glossaryHint = glossary.isEmpty()
        ? QString()
        : QStringLiteral("；专有名词与术语参考（请优先按此拼写）：%1").arg(glossary);

    QJsonObject textContent;
    textContent[QStringLiteral("type")] = QStringLiteral("text");
    textContent[QStringLiteral("text")] = QStringLiteral(
        "请将这段音频逐句转录为精确时间戳字幕，%1%4。"
        "当前片段从 0.0 秒开始，总时长 %2 秒%3。"
        "要求：1) start 与 end 必须为相对本片段开头的浮点秒数(0.0 ~ %2)，严禁全填 0 或用毫秒；"
        "2) 按语音先后顺序分段，不要跨过长静音；"
        "3) 只输出标准 JSON 数组，不要多余文字，格式：[{\"start\":0.15,\"end\":3.40,\"text\":\"...\"}]。"
        "若整段无清晰人声请输出 []。")
        .arg(langHint)
        .arg(QString::number(job.durationSec, 'f', 2))
        .arg(windowHint, glossaryHint);

    QJsonArray contentArr;
    contentArr.append(audioContent);
    contentArr.append(textContent);

    QJsonObject userMsg;
    userMsg[QStringLiteral("role")] = QStringLiteral("user");
    userMsg[QStringLiteral("content")] = contentArr;

    QJsonArray msgs;
    msgs.append(userMsg);

    QJsonObject payload;
    payload[QStringLiteral("model")] = m_activeProfile.modelName;
    payload[QStringLiteral("messages")] = msgs;
    payload[QStringLiteral("temperature")] = 0.1;

    const QUrl url(normalizeApiBase(m_activeProfile.baseUrl) + QStringLiteral("/chat/completions"));
    QNetworkRequest req(url);
    req.setTransferTimeout(aiTransferTimeoutMs());
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!m_activeProfile.apiKey.trimmed().isEmpty()) {
        req.setRawHeader("Authorization", QByteArray("Bearer ") + m_activeProfile.apiKey.trimmed().toUtf8());
    }

    m_activeReply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    connect(m_activeReply, &QNetworkReply::finished, this, [this, job]() {
        QNetworkReply* reply = m_activeReply;
        m_activeReply = nullptr;
        if (!reply) return;
        reply->deleteLater();
        if (m_cancelled) { emit transcriptionFinished(false, {}, QStringLiteral("已取消")); return; }

        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray resp = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            if (scheduleChunkRetryIfTransient(httpCode, reply->error(), QStringLiteral("AI-Qwen"))) {
                return;
            }
            const QString err = QStringLiteral("Qwen 音频请求失败 (%1): %2")
                                    .arg(httpCode)
                                    .arg(resp.isEmpty() ? reply->errorString() : QString::fromUtf8(resp.left(400)));
            MM_LOG_ERR("AI-Qwen", err);
            emit transcriptionFinished(false, {}, err);
            return;
        }

        const QString rawText = extractChatCompletionContent(resp);
        const auto chunkSegs = parseQwenChatSubtitles(rawText, job.startSec, job.durationSec, job.speechWindows);
        MM_LOG_INFO("AI-Qwen",
                    QStringLiteral("chunk[%1..%2s] cues=%3 (rawLen=%4)")
                        .arg(job.startSec, 0, 'f', 2)
                        .arg(job.startSec + job.durationSec, 0, 'f', 2)
                        .arg(chunkSegs.size())
                        .arg(rawText.size()));
        for (SubtitleSegment seg : chunkSegs) {
            seg.index = static_cast<int>(m_collectedSegments.size()) + 1;
            m_collectedSegments.push_back(seg);
            emit segmentRecognized(seg);
        }
        m_chunkRetryCount = 0;
        ++m_chunkIdx;
        processNextChunk();
    });
}

void AiSpeechService::fetchBaiduToken(const QString& apiKey,
                                      const QString& secretKey,
                                      std::function<void(bool, const QString&, const QString&)> callback) {
    QUrl url(QStringLiteral("https://aip.baidubce.com/oauth/2.0/token"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("client_credentials"));
    q.addQueryItem(QStringLiteral("client_id"), apiKey.trimmed());
    q.addQueryItem(QStringLiteral("client_secret"), secretKey.trimmed());
    url.setQuery(q);

    QNetworkRequest req(url);
    req.setTransferTimeout(15000);
    QNetworkReply* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [reply, callback = std::move(callback)]() {
        reply->deleteLater();
        const QByteArray body = reply->readAll();
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        const QJsonObject obj = doc.object();
        const QString token = obj[QStringLiteral("access_token")].toString();
        if (!token.isEmpty()) {
            callback(true, token, {});
        } else {
            const QString desc = obj[QStringLiteral("error_description")].toString();
            callback(false, {}, QStringLiteral("百度鉴权失败: %1")
                                    .arg(!desc.isEmpty() ? desc : (body.isEmpty() ? reply->errorString() : QString::fromUtf8(body.left(200)))));
        }
    });
}

void AiSpeechService::processBaiduChunk(const AudioChunkJob& job) {
    QFile f(job.filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        emit transcriptionFinished(false, {}, QStringLiteral("读取音频分片失败"));
        return;
    }
    const QByteArray raw = f.readAll();

    int devPid = m_activeProfile.modelName.trimmed().toInt();
    if (devPid <= 0) {
        devPid = (m_activeProfile.language == QStringLiteral("en")) ? 1737 : 1537;
    }

    QJsonObject payload;
    payload[QStringLiteral("format")] = QStringLiteral("wav");
    payload[QStringLiteral("rate")] = 16000;
    payload[QStringLiteral("channel")] = 1;
    payload[QStringLiteral("cuid")] = QStringLiteral("MultimediaWorkbench");
    payload[QStringLiteral("dev_pid")] = devPid;
    payload[QStringLiteral("token")] = m_baiduAccessToken;
    payload[QStringLiteral("len")] = static_cast<qint64>(raw.size());
    payload[QStringLiteral("speech")] = QString::fromLatin1(raw.toBase64());

    QNetworkRequest req(QUrl(m_activeProfile.baseUrl.trimmed()));
    req.setTransferTimeout(aiTransferTimeoutMs());
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    m_activeReply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    connect(m_activeReply, &QNetworkReply::finished, this, [this, job]() {
        QNetworkReply* reply = m_activeReply;
        m_activeReply = nullptr;
        if (!reply) return;
        reply->deleteLater();
        if (m_cancelled) { emit transcriptionFinished(false, {}, QStringLiteral("已取消")); return; }

        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray resp = reply->readAll();
        if (reply->error() != QNetworkReply::NoError && resp.isEmpty()) {
            if (scheduleChunkRetryIfTransient(httpCode, reply->error(), QStringLiteral("AI-Baidu"))) {
                return;
            }
            emit transcriptionFinished(false, {}, QStringLiteral("百度语音请求失败: %1").arg(reply->errorString()));
            return;
        }
        QString apiErr;
        const auto chunkSegs = parseBaiduAsrJson(resp, job.startSec, job.durationSec, &apiErr);
        if (!apiErr.isEmpty()) {
            MM_LOG_ERR("AI-Baidu", apiErr);
            emit transcriptionFinished(false, {}, apiErr);
            return;
        }
        for (SubtitleSegment seg : chunkSegs) {
            seg.index = static_cast<int>(m_collectedSegments.size()) + 1;
            m_collectedSegments.push_back(seg);
            emit segmentRecognized(seg);
        }
        m_chunkRetryCount = 0;
        ++m_chunkIdx;
        processNextChunk();
    });
}

void AiSpeechService::processByteDanceChunk(const AudioChunkJob& job) {
    QFile f(job.filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        emit transcriptionFinished(false, {}, QStringLiteral("读取音频分片失败"));
        return;
    }
    const QByteArray b64 = f.readAll().toBase64();

    QJsonObject userObj;
    userObj[QStringLiteral("uid")] = QStringLiteral("mm_workbench");

    QJsonObject audioObj;
    audioObj[QStringLiteral("format")] = QStringLiteral("mp3");
    audioObj[QStringLiteral("data")] = QString::fromLatin1(b64);

    QJsonObject reqObj;
    reqObj[QStringLiteral("model_name")] = QStringLiteral("bigmodel");
    reqObj[QStringLiteral("enable_itn")] = true;
    reqObj[QStringLiteral("enable_punc")] = true;
    reqObj[QStringLiteral("show_utterances")] = true;

    QJsonObject payload;
    payload[QStringLiteral("user")] = userObj;
    payload[QStringLiteral("audio")] = audioObj;
    payload[QStringLiteral("request")] = reqObj;

    QNetworkRequest req(QUrl(m_activeProfile.baseUrl.trimmed()));
    req.setTransferTimeout(aiTransferTimeoutMs());
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    const QString key1 = m_activeProfile.apiKey.trimmed();
    const QString key2 = m_activeProfile.secretKey.trimmed();
    if (key2.isEmpty()) {
        req.setRawHeader("X-Api-Key", key1.toUtf8());
    } else {
        req.setRawHeader("X-Api-App-Key", key1.toUtf8());
        req.setRawHeader("X-Api-Access-Key", key2.toUtf8());
    }
    const QString resId = m_activeProfile.modelName.trimmed().isEmpty()
        ? QStringLiteral("volc.bigasr.auc_turbo")
        : m_activeProfile.modelName.trimmed();
    req.setRawHeader("X-Api-Resource-Id", resId.toUtf8());
    req.setRawHeader("X-Api-Request-Id", QUuid::createUuid().toString(QUuid::WithoutBraces).toUtf8());
    req.setRawHeader("X-Api-Sequence", "-1");

    m_activeReply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    connect(m_activeReply, &QNetworkReply::finished, this, [this, job]() {
        QNetworkReply* reply = m_activeReply;
        m_activeReply = nullptr;
        if (!reply) return;
        reply->deleteLater();
        if (m_cancelled) { emit transcriptionFinished(false, {}, QStringLiteral("已取消")); return; }

        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray resp = reply->readAll();
        const QString apiStatus = QString::fromUtf8(reply->rawHeader("X-Api-Status-Code"));
        const QString apiMsg = QString::fromUtf8(reply->rawHeader("X-Api-Message"));

        if (reply->error() != QNetworkReply::NoError && resp.isEmpty()) {
            if (scheduleChunkRetryIfTransient(httpCode, reply->error(), QStringLiteral("AI-ByteDance"))) {
                return;
            }
            emit transcriptionFinished(false, {}, QStringLiteral("字节豆包语音请求失败: %1 %2").arg(reply->errorString(), apiMsg));
            return;
        }
        if (!apiStatus.isEmpty() && apiStatus != QStringLiteral("20000000")) {
            const QString err = QStringLiteral("豆包语音识别错误 (%1): %2")
                                    .arg(apiStatus, apiMsg.isEmpty() ? QString::fromUtf8(resp.left(300)) : apiMsg);
            MM_LOG_ERR("AI-ByteDance", err);
            emit transcriptionFinished(false, {}, err);
            return;
        }

        QString apiErr;
        const auto chunkSegs = parseByteDanceFlashJson(resp, job.startSec, job.durationSec, &apiErr);
        if (!apiErr.isEmpty()) {
            MM_LOG_ERR("AI-ByteDance", apiErr);
            emit transcriptionFinished(false, {}, apiErr);
            return;
        }
        for (SubtitleSegment seg : chunkSegs) {
            seg.index = static_cast<int>(m_collectedSegments.size()) + 1;
            m_collectedSegments.push_back(seg);
            emit segmentRecognized(seg);
        }
        m_chunkRetryCount = 0;
        ++m_chunkIdx;
        processNextChunk();
    });
}

void AiSpeechService::postTencentSigned(const AiModelProfile& profile,
                                        const QString& action,
                                        const QByteArray& bodyBytes,
                                        std::function<void(int, const QByteArray&, const QString&)> callback) {
    const QUrl url(profile.baseUrl.trimmed().isEmpty()
                       ? QStringLiteral("https://asr.tencentcloudapi.com")
                       : profile.baseUrl.trimmed());
    const QString host = url.host();
    const qint64 ts = QDateTime::currentSecsSinceEpoch();
    const QByteArray auth = buildTencentTc3Authorization(
        profile.apiKey.trimmed(), profile.secretKey.trimmed(), QStringLiteral("asr"), host, bodyBytes, ts);

    QNetworkRequest req(url);
    req.setTransferTimeout(aiTransferTimeoutMs());
    req.setRawHeader("Host", host.toUtf8());
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
    req.setRawHeader("X-TC-Version", "2019-06-14");
    req.setRawHeader("X-TC-Region", "ap-guangzhou");
    req.setRawHeader("X-TC-Action", action.toUtf8());
    req.setRawHeader("X-TC-Timestamp", QByteArray::number(ts));
    req.setRawHeader("Authorization", auth);

    QNetworkReply* reply = m_nam.post(req, bodyBytes);
    connect(reply, &QNetworkReply::finished, this, [reply, callback = std::move(callback)]() {
        reply->deleteLater();
        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray resp = reply->readAll();
        callback(httpCode, resp, reply->error() == QNetworkReply::NoError ? QString() : reply->errorString());
    });
}

void AiSpeechService::processTencentChunk(const AudioChunkJob& job) {
    QFile f(job.filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        emit transcriptionFinished(false, {}, QStringLiteral("读取音频分片失败"));
        return;
    }
    const QByteArray b64 = f.readAll().toBase64();

    QString engine = m_activeProfile.modelName.trimmed();
    if (engine.isEmpty() || engine == QStringLiteral("16k_zh")) {
        if (m_activeProfile.language == QStringLiteral("en")) engine = QStringLiteral("16k_en");
        else if (m_activeProfile.language == QStringLiteral("ja")) engine = QStringLiteral("16k_ja");
        else if (m_activeProfile.language == QStringLiteral("ko")) engine = QStringLiteral("16k_ko");
        else engine = QStringLiteral("16k_zh");
    }

    QJsonObject payload;
    payload[QStringLiteral("EngineModelType")] = engine;
    payload[QStringLiteral("ChannelNum")] = 1;
    payload[QStringLiteral("ResTextFormat")] = 2;
    payload[QStringLiteral("SourceType")] = 1;
    payload[QStringLiteral("SoundFormat")] = QStringLiteral("mp3");
    payload[QStringLiteral("Data")] = QString::fromLatin1(b64);

    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    postTencentSigned(m_activeProfile, QStringLiteral("CreateRecTask"), body,
                      [this](int httpCode, const QByteArray& resp, const QString& netErr) {
                          if (m_cancelled) { emit transcriptionFinished(false, {}, QStringLiteral("已取消")); return; }
                          if (!netErr.isEmpty() && resp.isEmpty()) {
                              emit transcriptionFinished(false, {}, QStringLiteral("腾讯云请求失败 (HTTP %1): %2").arg(httpCode).arg(netErr));
                              return;
                          }
                          const QJsonObject root = QJsonDocument::fromJson(resp).object()[QStringLiteral("Response")].toObject();
                          if (root.contains(QStringLiteral("Error"))) {
                              const QString msg = root[QStringLiteral("Error")].toObject()[QStringLiteral("Message")].toString();
                              emit transcriptionFinished(false, {}, QStringLiteral("腾讯云 ASR 提交失败: %1").arg(msg));
                              return;
                          }
                          m_currentTencentTaskId = root[QStringLiteral("Data")].toObject()[QStringLiteral("TaskId")].toVariant().toLongLong();
                          if (m_currentTencentTaskId <= 0) {
                              emit transcriptionFinished(false, {}, QStringLiteral("腾讯云未返回有效 TaskId"));
                              return;
                          }
                          m_tencentPollAttempts = 0;
                          m_tencentPollTimer.start();
                      });
}

void AiSpeechService::pollTencentTask() {
    if (m_cancelled || m_chunkIdx >= m_chunks.size()) {
        return;
    }
    if (++m_tencentPollAttempts > 150) {
        emit transcriptionFinished(false, {}, QStringLiteral("腾讯云录音识别超时"));
        return;
    }

    QJsonObject payload;
    payload[QStringLiteral("TaskId")] = m_currentTencentTaskId;
    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    const AudioChunkJob job = m_chunks[m_chunkIdx];

    postTencentSigned(m_activeProfile, QStringLiteral("DescribeTaskStatus"), body,
                      [this, job](int httpCode, const QByteArray& resp, const QString& netErr) {
                          if (m_cancelled) { emit transcriptionFinished(false, {}, QStringLiteral("已取消")); return; }
                          if (!netErr.isEmpty() && resp.isEmpty()) {
                              emit transcriptionFinished(false, {}, QStringLiteral("腾讯云轮询失败 (HTTP %1): %2").arg(httpCode).arg(netErr));
                              return;
                          }
                          int status = -1;
                          QString err;
                          const auto chunkSegs = parseTencentTaskStatusJson(resp, job.startSec, &status, &err);
                          if (!err.isEmpty()) {
                              emit transcriptionFinished(false, {}, err);
                              return;
                          }
                          if (status == 2) {
                              for (SubtitleSegment seg : chunkSegs) {
                                  seg.index = static_cast<int>(m_collectedSegments.size()) + 1;
                                  m_collectedSegments.push_back(seg);
                                  emit segmentRecognized(seg);
                              }
                              ++m_chunkIdx;
                              processNextChunk();
                          } else {
                              m_tencentPollTimer.start();
                          }
                      });
}

void AiSpeechService::startLlmPostProcess(const std::vector<SubtitleSegment>& segments,
                                          const AiModelProfile& profile,
                                          LlmTaskKind kind,
                                          const QString& targetLanguage) {
    cancel();
    m_cancelled = false;

    if (segments.empty()) {
        emit llmFinished(false, kind, {}, {}, QStringLiteral("当前没有可处理的字幕内容"));
        return;
    }
    if (profile.baseUrl.trimmed().isEmpty() || profile.modelName.trimmed().isEmpty()) {
        emit llmFinished(false, kind, {}, {}, QStringLiteral("大模型配置缺少 Base URL 或模型名"));
        return;
    }

    m_llmProfile = profile;
    m_llmKind = kind;
    m_llmTargetLang = targetLanguage;
    m_llmBatchIdx = 0;
    m_llmRetryCount = 0;
    m_llmAccumulated.clear();

    if (kind == LlmTaskKind::Summarize) {
        m_llmBatches = {segments};
    } else {
        m_llmBatches = splitSubtitleBatches(segments, 50, 3500);
    }
    processNextLlmBatch();
}

void AiSpeechService::processNextLlmBatch() {
    if (m_cancelled) {
        emit llmFinished(false, m_llmKind, {}, {}, QStringLiteral("已取消"));
        return;
    }
    if (m_llmBatchIdx >= m_llmBatches.size()) {
        for (std::size_t i = 0; i < m_llmAccumulated.size(); ++i) {
            m_llmAccumulated[i].index = static_cast<int>(i) + 1;
        }
        emit progressChanged(100, QStringLiteral("字幕处理完成"));
        emit llmFinished(true, m_llmKind, m_llmAccumulated, {}, QString());
        return;
    }

    const auto& batch = m_llmBatches[m_llmBatchIdx];
    QStringList numberedLines;
    numberedLines.reserve(static_cast<int>(batch.size()));
    for (int i = 0; i < static_cast<int>(batch.size()); ++i) {
        numberedLines << QStringLiteral("[%1] %2").arg(i + 1).arg(batch[static_cast<std::size_t>(i)].text);
    }
    QString joined = numberedLines.join(QLatin1Char('\n'));
    if (m_llmKind == LlmTaskKind::Summarize && joined.size() > 60000) {
        joined = joined.left(60000) + QStringLiteral("\n...(后续内容过长已截断)...");
    }

    QString sysPrompt;
    QString userPrompt;
    if (m_llmKind == LlmTaskKind::Proofread) {
        sysPrompt = QStringLiteral("你是专业音视频字幕校对助手。请修正错别字、同音误识别与标点，保持每行 [编号] 严格一一对应，不要合并或删行。");
        userPrompt = QStringLiteral("请校对以下字幕，仅按原编号格式 `[编号] 校对后文本` 逐行输出：\n\n%1").arg(joined);
    } else if (m_llmKind == LlmTaskKind::TranslateBilingual) {
        sysPrompt = QStringLiteral("你是专业双语字幕翻译助手。请保留原句并附带自然流畅的%1译文，用 ` | ` 分隔，保持每行 [编号] 严格一一对应。").arg(m_llmTargetLang);
        userPrompt = QStringLiteral("请将以下字幕翻译为双语（格式：`[编号] 原文 | %1译文`），仅逐行输出：\n\n%2").arg(m_llmTargetLang, joined);
    } else {
        sysPrompt = QStringLiteral("你是专业的视频会议与内容分析助手。请输出结构化的中文内容纪要。");
        userPrompt = QStringLiteral("请根据以下带编号的语音字幕稿，提炼：\n1. 核心主题摘要\n2. 关键要点列表\n3. 行动项/结论（如有）\n\n%1").arg(joined);
    }
    const QString glossary = AppSettings::instance().config().aiGlossaryPrompt.trimmed();
    if (!glossary.isEmpty()) {
        sysPrompt += QStringLiteral(" 术语词表参考（请统一使用标准写法）：%1。").arg(glossary);
    }

    QJsonObject sysMsg;
    sysMsg[QStringLiteral("role")] = QStringLiteral("system");
    sysMsg[QStringLiteral("content")] = sysPrompt;

    QJsonObject usrMsg;
    usrMsg[QStringLiteral("role")] = QStringLiteral("user");
    usrMsg[QStringLiteral("content")] = userPrompt;

    QJsonArray msgs;
    msgs.append(sysMsg);
    msgs.append(usrMsg);

    QJsonObject payload;
    payload[QStringLiteral("model")] = m_llmProfile.modelName;
    payload[QStringLiteral("messages")] = msgs;
    payload[QStringLiteral("temperature")] = 0.3;

    const QUrl url(normalizeApiBase(m_llmProfile.baseUrl) + QStringLiteral("/chat/completions"));
    QNetworkRequest req(url);
    req.setTransferTimeout(aiTransferTimeoutMs());
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!m_llmProfile.apiKey.trimmed().isEmpty()) {
        req.setRawHeader("Authorization", QByteArray("Bearer ") + m_llmProfile.apiKey.trimmed().toUtf8());
    }

    const int pct = 15 + static_cast<int>(
        (static_cast<double>(m_llmBatchIdx) / std::max<double>(1.0, static_cast<double>(m_llmBatches.size()))) * 80.0);
    emit progressChanged(pct, m_llmBatches.size() > 1
                                  ? QStringLiteral("正在调用 %1 分批处理字幕 (%2/%3)...")
                                        .arg(m_llmProfile.modelName)
                                        .arg(m_llmBatchIdx + 1)
                                        .arg(m_llmBatches.size())
                                  : QStringLiteral("正在调用 %1 处理字幕...").arg(m_llmProfile.modelName));

    m_activeReply = m_nam.post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    connect(m_activeReply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply* reply = m_activeReply;
        m_activeReply = nullptr;
        if (!reply) return;
        reply->deleteLater();
        if (m_cancelled) { emit llmFinished(false, m_llmKind, {}, {}, QStringLiteral("已取消")); return; }

        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray resp = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            constexpr int kMaxLlmRetries = 2;
            if (isTransientHttpFailure(httpCode, reply->error()) && m_llmRetryCount < kMaxLlmRetries) {
                ++m_llmRetryCount;
                const int delayMs = 1200 * (1 << (m_llmRetryCount - 1));
                MM_LOG_WARN("AI-LLM", QStringLiteral("Transient LLM error (http=%1) on batch %2/%3, retrying #%4")
                                          .arg(httpCode)
                                          .arg(m_llmBatchIdx + 1)
                                          .arg(m_llmBatches.size())
                                          .arg(m_llmRetryCount));
                m_retryTimer.disconnect(this);
                connect(&m_retryTimer, &QTimer::timeout, this, &AiSpeechService::processNextLlmBatch);
                m_retryTimer.start(delayMs);
                return;
            }
            const QString err = QStringLiteral("大模型请求失败 (%1): %2")
                                    .arg(httpCode)
                                    .arg(resp.isEmpty() ? reply->errorString() : QString::fromUtf8(resp.left(400)));
            MM_LOG_ERR("AI-LLM", err);
            emit llmFinished(false, m_llmKind, {}, {}, err);
            return;
        }

        const QString content = extractChatCompletionContent(resp);
        if (content.isEmpty()) {
            emit llmFinished(false, m_llmKind, {}, {}, QStringLiteral("模型返回内容为空"));
            return;
        }

        if (m_llmKind == LlmTaskKind::Summarize) {
            emit progressChanged(100, QStringLiteral("内容纪要生成完成"));
            emit llmFinished(true, m_llmKind, {}, content, QString());
            return;
        }

        const auto updated = parseAnnotatedSubtitleLines(content, m_llmBatches[m_llmBatchIdx]);
        m_llmAccumulated.insert(m_llmAccumulated.end(), updated.begin(), updated.end());
        m_llmRetryCount = 0;
        ++m_llmBatchIdx;
        processNextLlmBatch();
    });
}

void AiSpeechService::fetchOllamaModels(const QString& baseUrl) {
    const QUrl url(buildOllamaTagsUrl(baseUrl));
    if (!url.isValid()) {
        emit ollamaModelsFetched(false, {}, QStringLiteral("Ollama 地址无效"));
        return;
    }
    QNetworkRequest req(url);
    req.setTransferTimeout(5000);
    QNetworkReply* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        const QByteArray body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            emit ollamaModelsFetched(false, {}, QStringLiteral("未检测到运行中的本地 Ollama (%1)").arg(reply->errorString()));
            return;
        }
        const QStringList models = parseOllamaTagsJson(body);
        if (models.isEmpty()) {
            emit ollamaModelsFetched(false, {}, QStringLiteral("Ollama 服务已启动，但尚未拉取本地模型（请先执行 ollama pull qwen2.5:7b）"));
        } else {
            emit ollamaModelsFetched(true, models, QStringLiteral("检测到 %1 个本地 Ollama 模型").arg(models.size()));
        }
    });
}

void AiSpeechService::testConnection(const AiModelProfile& profile) {
    if (profile.backend == AiBackendKind::LocalWhisperCpp) {
        if (!profile.localModelPath.isEmpty() && QFileInfo::exists(profile.localModelPath)) {
            emit connectionTestFinished(true, QStringLiteral("本地 Whisper 模型文件有效：%1").arg(profile.localModelPath));
        } else {
            emit connectionTestFinished(false, QStringLiteral("本地 Whisper 模型文件不存在，请选择或一键下载 GGML 模型"));
        }
        return;
    }

    if (profile.backend == AiBackendKind::BaiduSpeechAsr) {
        if (profile.apiKey.trimmed().isEmpty() || profile.secretKey.trimmed().isEmpty()) {
            emit connectionTestFinished(false, QStringLiteral("请填写百度语音 API Key 与 Secret Key"));
            return;
        }
        fetchBaiduToken(profile.apiKey, profile.secretKey, [this](bool ok, const QString&, const QString& err) {
            emit connectionTestFinished(ok, ok ? QStringLiteral("百度智能云 OAuth 鉴权校验成功") : err);
        });
        return;
    }

    if (profile.backend == AiBackendKind::TencentCloudAsr) {
        if (profile.apiKey.trimmed().isEmpty() || profile.secretKey.trimmed().isEmpty()) {
            emit connectionTestFinished(false, QStringLiteral("请填写腾讯云 SecretId 与 SecretKey"));
            return;
        }
        const QByteArray dummyPayload = "{\"TaskId\":0}";
        postTencentSigned(profile, QStringLiteral("DescribeTaskStatus"), dummyPayload,
                          [this](int httpCode, const QByteArray& resp, const QString& netErr) {
                              if (!netErr.isEmpty() && resp.isEmpty()) {
                                  emit connectionTestFinished(false, QStringLiteral("连接失败: %1").arg(netErr));
                                  return;
                              }
                              const QJsonObject errObj = QJsonDocument::fromJson(resp).object()[QStringLiteral("Response")].toObject()[QStringLiteral("Error")].toObject();
                              const QString code = errObj[QStringLiteral("Code")].toString();
                              const QString msg = errObj[QStringLiteral("Message")].toString();
                              if (code.startsWith(QStringLiteral("AuthFailure"))) {
                                  emit connectionTestFinished(false, QStringLiteral("腾讯云签名鉴权失败 (%1): %2").arg(code, msg));
                              } else if (!code.isEmpty() || httpCode == 200) {
                                  emit connectionTestFinished(true, QStringLiteral("腾讯云 TC3-HMAC-SHA256 签名与服务连通验证成功"));
                              } else {
                                  emit connectionTestFinished(false, QStringLiteral("HTTP %1: %2").arg(httpCode).arg(QString::fromUtf8(resp.left(200))));
                              }
                          });
        return;
    }

    if (profile.backend == AiBackendKind::ByteDanceSpeechFlash) {
        if (profile.apiKey.trimmed().isEmpty()) {
            emit connectionTestFinished(false, QStringLiteral("请先填写火山引擎 App Key / X-Api-Key"));
            return;
        }
        QNetworkRequest req(QUrl(profile.baseUrl.trimmed()));
        req.setTransferTimeout(8000);
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        const QString k1 = profile.apiKey.trimmed();
        const QString k2 = profile.secretKey.trimmed();
        if (k2.isEmpty()) req.setRawHeader("X-Api-Key", k1.toUtf8());
        else {
            req.setRawHeader("X-Api-App-Key", k1.toUtf8());
            req.setRawHeader("X-Api-Access-Key", k2.toUtf8());
        }
        req.setRawHeader("X-Api-Resource-Id", profile.modelName.trimmed().toUtf8());
        req.setRawHeader("X-Api-Request-Id", QUuid::createUuid().toString(QUuid::WithoutBraces).toUtf8());
        req.setRawHeader("X-Api-Sequence", "-1");

        QNetworkReply* reply = m_nam.post(req, QByteArray("{\"user\":{\"uid\":\"ping\"},\"audio\":{\"format\":\"mp3\",\"data\":\"\"},\"request\":{\"model_name\":\"bigmodel\"}}"));
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QString apiStatus = QString::fromUtf8(reply->rawHeader("X-Api-Status-Code"));
            const QString apiMsg = QString::fromUtf8(reply->rawHeader("X-Api-Message"));
            if (httpCode == 401 || httpCode == 403 || apiStatus.startsWith(QStringLiteral("450000"))) {
                emit connectionTestFinished(false, QStringLiteral("火山豆包鉴权/资源权限校验失败 (%1): %2").arg(apiStatus, apiMsg));
            } else if (httpCode > 0) {
                emit connectionTestFinished(true, QStringLiteral("字节火山引擎服务可达且鉴权头部已通过 (HTTP %1)").arg(httpCode));
            } else {
                emit connectionTestFinished(false, QStringLiteral("网络不可达: %1").arg(reply->errorString()));
            }
        });
        return;
    }

    if (profile.backend == AiBackendKind::LlmTextOnly && isOllamaUrl(profile.baseUrl)) {
        QNetworkRequest req(QUrl(buildOllamaTagsUrl(profile.baseUrl)));
        req.setTransferTimeout(5000);
        QNetworkReply* reply = m_nam.get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                emit connectionTestFinished(false, QStringLiteral("无法连接本地 Ollama 服务: %1").arg(reply->errorString()));
                return;
            }
            const QStringList models = parseOllamaTagsJson(reply->readAll());
            if (models.isEmpty()) {
                emit connectionTestFinished(true, QStringLiteral("Ollama 服务在线，但当前未拉取本地模型"));
            } else {
                emit connectionTestFinished(true, QStringLiteral("Ollama 在线，本地可用模型: %1").arg(models.join(QStringLiteral(", "))));
            }
        });
        return;
    }

    const QUrl url(normalizeApiBase(profile.baseUrl) + QStringLiteral("/models"));
    if (!url.isValid() || profile.baseUrl.trimmed().isEmpty()) {
        emit connectionTestFinished(false, QStringLiteral("Base URL 格式无效"));
        return;
    }

    QNetworkRequest req(url);
    req.setTransferTimeout(8000);
    if (!profile.apiKey.trimmed().isEmpty()) {
        req.setRawHeader("Authorization", QByteArray("Bearer ") + profile.apiKey.trimmed().toUtf8());
    }

    QNetworkReply* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() == QNetworkReply::NoError || (code >= 200 && code < 300)) {
            emit connectionTestFinished(true, QStringLiteral("接口连接成功 (HTTP %1)").arg(code));
        } else {
            const QByteArray body = reply->readAll();
            emit connectionTestFinished(false, QStringLiteral("连接失败 (HTTP %1): %2")
                                                   .arg(code)
                                                   .arg(body.isEmpty() ? reply->errorString() : QString::fromUtf8(body.left(200))));
        }
    });
}

QString AiSpeechService::buildOllamaTagsUrl(const QString& baseUrl) {
    QString u = normalizeApiBase(baseUrl);
    if (u.endsWith(QStringLiteral("/v1"), Qt::CaseInsensitive)) {
        u.chop(3);
    }
    return normalizeApiBase(u) + QStringLiteral("/api/tags");
}

QStringList AiSpeechService::parseOllamaTagsJson(const QByteArray& jsonData) {
    QStringList names;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData);
    if (!doc.isObject()) return names;
    const QJsonArray models = doc.object()[QStringLiteral("models")].toArray();
    for (const QJsonValue& val : models) {
        if (!val.isObject()) continue;
        const QString name = val.toObject()[QStringLiteral("name")].toString().trimmed();
        if (!name.isEmpty()) {
            names << name;
        }
    }
    return names;
}

std::vector<SubtitleSegment> AiSpeechService::parseBaiduAsrJson(
    const QByteArray& jsonData, double chunkOffsetSec, double chunkDurationSec, QString* outError) {
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData);
    if (!doc.isObject()) {
        if (outError) *outError = QStringLiteral("百度语音返回非 JSON 数据");
        return {};
    }
    const QJsonObject obj = doc.object();
    const int errNo = obj[QStringLiteral("err_no")].toInt(-1);
    if (errNo != 0) {
        if (outError) {
            *outError = QStringLiteral("百度语音识别失败 (err_no=%1): %2")
                            .arg(errNo)
                            .arg(obj[QStringLiteral("err_msg")].toString());
        }
        return {};
    }
    QStringList parts;
    for (const QJsonValue& v : obj[QStringLiteral("result")].toArray()) {
        const QString t = v.toString().trimmed();
        if (!t.isEmpty()) parts << t;
    }
    return splitSentenceTextAcrossChunk(parts.join(QLatin1Char(' ')), chunkOffsetSec, chunkDurationSec);
}

std::vector<SubtitleSegment> AiSpeechService::parseByteDanceFlashJson(
    const QByteArray& jsonData, double chunkOffsetSec, double chunkDurationSec, QString* outError) {
    std::vector<SubtitleSegment> out;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData);
    if (!doc.isObject()) {
        if (outError) *outError = QStringLiteral("豆包语音返回非 JSON 响应");
        return out;
    }
    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("error")) && !root[QStringLiteral("error")].toString().isEmpty()) {
        if (outError) *outError = root[QStringLiteral("error")].toString();
        return out;
    }
    const QJsonObject resultObj = root[QStringLiteral("result")].toObject();
    const QJsonArray utterances = resultObj[QStringLiteral("utterances")].toArray();
    for (const QJsonValue& v : utterances) {
        if (!v.isObject()) continue;
        const QJsonObject u = v.toObject();
        const QString text = u[QStringLiteral("text")].toString().trimmed();
        if (text.isEmpty()) continue;
        const double stMs = u[QStringLiteral("start_time")].toDouble(-1.0);
        const double edMs = u[QStringLiteral("end_time")].toDouble(-1.0);
        if (stMs < 0.0 || edMs <= stMs) continue;

        SubtitleSegment seg;
        seg.index = static_cast<int>(out.size()) + 1;
        seg.startSec = chunkOffsetSec + stMs * 0.001;
        seg.endSec = chunkOffsetSec + edMs * 0.001;
        seg.text = text;
        out.push_back(std::move(seg));
    }

    if (out.empty()) {
        const QString fallbackText = resultObj[QStringLiteral("text")].toString().trimmed();
        if (!fallbackText.isEmpty()) {
            return splitSentenceTextAcrossChunk(fallbackText, chunkOffsetSec, chunkDurationSec);
        }
    }
    return out;
}

QByteArray AiSpeechService::buildTencentTc3Authorization(const QString& secretId,
                                                       const QString& secretKey,
                                                       const QString& service,
                                                       const QString& host,
                                                       const QByteArray& payloadBytes,
                                                       qint64 timestampSec,
                                                       QString* outSignatureHex) {
    const QString dateStr = QDateTime::fromSecsSinceEpoch(timestampSec, QTimeZone::utc()).toString(QStringLiteral("yyyy-MM-dd"));
    const QByteArray canonicalHeaders = QByteArray("content-type:application/json; charset=utf-8\nhost:") + host.toUtf8() + "\n";
    const QByteArray signedHeaders = "content-type;host";
    const QByteArray hashedPayload = QCryptographicHash::hash(payloadBytes, QCryptographicHash::Sha256).toHex();
    const QByteArray canonicalRequest =
        "POST\n/\n\n" + canonicalHeaders + "\n" + signedHeaders + "\n" + hashedPayload;

    const QByteArray credentialScope = dateStr.toUtf8() + "/" + service.toUtf8() + "/tc3_request";
    const QByteArray hashedCanonical = QCryptographicHash::hash(canonicalRequest, QCryptographicHash::Sha256).toHex();
    const QByteArray stringToSign =
        "TC3-HMAC-SHA256\n" + QByteArray::number(timestampSec) + "\n" + credentialScope + "\n" + hashedCanonical;

    const QByteArray kDate = QMessageAuthenticationCode::hash(
        dateStr.toUtf8(), QByteArray("TC3") + secretKey.toUtf8(), QCryptographicHash::Sha256);
    const QByteArray kService = QMessageAuthenticationCode::hash(
        service.toUtf8(), kDate, QCryptographicHash::Sha256);
    const QByteArray kSigning = QMessageAuthenticationCode::hash(
        QByteArray("tc3_request"), kService, QCryptographicHash::Sha256);
    const QByteArray sigHex = QMessageAuthenticationCode::hash(
        stringToSign, kSigning, QCryptographicHash::Sha256).toHex();

    if (outSignatureHex) {
        *outSignatureHex = QString::fromLatin1(sigHex);
    }

    return QByteArray("TC3-HMAC-SHA256 Credential=") + secretId.toUtf8() + "/" + credentialScope +
           ", SignedHeaders=" + signedHeaders + ", Signature=" + sigHex;
}

std::vector<SubtitleSegment> AiSpeechService::parseTencentTaskStatusJson(
    const QByteArray& jsonData, double chunkOffsetSec, int* outStatus, QString* outError) {
    std::vector<SubtitleSegment> out;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData);
    if (!doc.isObject()) {
        if (outError) *outError = QStringLiteral("腾讯云返回非 JSON 响应");
        return out;
    }
    const QJsonObject resp = doc.object()[QStringLiteral("Response")].toObject();
    if (resp.contains(QStringLiteral("Error"))) {
        if (outError) *outError = resp[QStringLiteral("Error")].toObject()[QStringLiteral("Message")].toString();
        return out;
    }

    const QJsonObject data = resp[QStringLiteral("Data")].toObject();
    const int status = data[QStringLiteral("Status")].toInt(-1);
    if (outStatus) *outStatus = status;

    if (status == 3) {
        if (outError) {
            const QString msg = data[QStringLiteral("ErrorMsg")].toString();
            *outError = msg.isEmpty() ? QStringLiteral("腾讯云录音识别任务执行失败") : msg;
        }
        return out;
    }
    if (status != 2) {
        return out;
    }

    const QJsonArray details = data[QStringLiteral("ResultDetail")].toArray();
    for (const QJsonValue& v : details) {
        if (!v.isObject()) continue;
        const QJsonObject item = v.toObject();
        QString sentence = item[QStringLiteral("FinalSentence")].toString().trimmed();
        if (sentence.isEmpty()) {
            sentence = item[QStringLiteral("SliceSentence")].toString().trimmed();
        }
        if (sentence.isEmpty()) continue;

        const double startMs = item[QStringLiteral("StartMs")].toDouble(0.0);
        const double endMs = item[QStringLiteral("EndMs")].toDouble(startMs + 1000.0);
        SubtitleSegment seg;
        seg.index = static_cast<int>(out.size()) + 1;
        seg.startSec = chunkOffsetSec + std::max(0.0, startMs * 0.001);
        seg.endSec = chunkOffsetSec + std::max(startMs * 0.001 + 0.2, endMs * 0.001);
        seg.text = sentence;
        out.push_back(std::move(seg));
    }

    if (out.empty()) {
        const QString resultTxt = data[QStringLiteral("Result")].toString().trimmed();
        if (!resultTxt.isEmpty()) {
            static const QRegularExpression reTcLine(
                QStringLiteral("^\\[\\d+:([0-9\\.]+),\\d+:([0-9\\.]+)\\]\\s*(.+)$"));
            for (const QString& line : resultTxt.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                const auto m = reTcLine.match(line.trimmed());
                if (m.hasMatch()) {
                    SubtitleSegment seg;
                    seg.index = static_cast<int>(out.size()) + 1;
                    seg.startSec = chunkOffsetSec + m.captured(1).toDouble();
                    seg.endSec = chunkOffsetSec + std::max(m.captured(1).toDouble() + 0.2, m.captured(2).toDouble());
                    seg.text = m.captured(3).trimmed();
                    if (!seg.text.isEmpty()) out.push_back(std::move(seg));
                }
            }
        }
    }
    return out;
}

std::vector<SubtitleSegment> AiSpeechService::parseOpenAiTranscriptionJson(
    const QByteArray& jsonData, double fallbackDurationSec) {
    std::vector<SubtitleSegment> out;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData);
    if (!doc.isObject()) return out;

    const QJsonObject obj = doc.object();
    if (obj.contains(QStringLiteral("segments")) && obj[QStringLiteral("segments")].isArray()) {
        const QJsonArray arr = obj[QStringLiteral("segments")].toArray();
        for (const QJsonValue& v : arr) {
            if (!v.isObject()) continue;
            const QJsonObject sObj = v.toObject();
            const QString txt = sObj[QStringLiteral("text")].toString().trimmed();
            if (txt.isEmpty()) continue;
            SubtitleSegment seg;
            seg.index = static_cast<int>(out.size()) + 1;
            seg.startSec = sObj[QStringLiteral("start")].toDouble(0.0);
            seg.endSec = sObj[QStringLiteral("end")].toDouble(seg.startSec + 1.0);
            seg.text = txt;
            out.push_back(std::move(seg));
        }
    }

    if (out.empty() && obj.contains(QStringLiteral("text"))) {
        const QString fullText = obj[QStringLiteral("text")].toString().trimmed();
        if (!fullText.isEmpty()) {
            SubtitleSegment seg;
            seg.index = 1;
            seg.startSec = 0.0;
            seg.endSec = std::max(1.0, fallbackDurationSec);
            seg.text = fullText;
            out.push_back(std::move(seg));
        }
    }
    return out;
}

QString AiSpeechService::extractChatCompletionContent(const QByteArray& jsonData) {
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData);
    if (!doc.isObject()) return {};
    const QJsonArray choices = doc.object()[QStringLiteral("choices")].toArray();
    if (choices.isEmpty()) return {};
    const QJsonObject msg = choices.first().toObject()[QStringLiteral("message")].toObject();
    const QJsonValue contentVal = msg[QStringLiteral("content")];
    if (contentVal.isString()) {
        return contentVal.toString().trimmed();
    }
    if (contentVal.isArray()) {
        QStringList parts;
        for (const QJsonValue& item : contentVal.toArray()) {
            if (item.isObject() && item.toObject().contains(QStringLiteral("text"))) {
                parts << item.toObject()[QStringLiteral("text")].toString();
            }
        }
        return parts.join(QLatin1Char('\n')).trimmed();
    }
    return {};
}

std::vector<SubtitleSegment> AiSpeechService::parseQwenChatSubtitles(
    const QString& contentText,
    double chunkOffsetSec,
    double chunkDurationSec,
    const std::vector<std::pair<double, double>>& speechWindows) {
    const QString cleaned = stripMarkdownCodeFence(contentText);
    if (cleaned.isEmpty() || cleaned == QStringLiteral("[]")) {
        return {};
    }

    std::vector<ParsedRawQwenCue> rawCues;
    const QJsonDocument doc = extractBalancedJsonDocument(cleaned);
    const QJsonArray arr = extractCueArrayFromDoc(doc);

    auto pickFirstString = [](const QJsonObject& o, const QStringList& keys) -> QString {
        for (const QString& k : keys) {
            if (o.contains(k) && o.value(k).isString()) {
                const QString v = o.value(k).toString().trimmed();
                if (!v.isEmpty()) return v;
            }
        }
        return {};
    };
    auto pickFirstTimestamp = [](const QJsonObject& o, const QStringList& keys,
                                 double* outSec, bool* outAmb) -> bool {
        for (const QString& k : keys) {
            if (o.contains(k)) {
                if (parseQwenTimestampValue(o.value(k), outSec, outAmb)) {
                    return true;
                }
            }
        }
        return false;
    };

    static const QStringList textKeys = {
        QStringLiteral("text"), QStringLiteral("content"), QStringLiteral("sentence"),
        QStringLiteral("transcript"), QStringLiteral("utterance"), QStringLiteral("caption")
    };
    static const QStringList startKeys = {
        QStringLiteral("start"), QStringLiteral("start_time"), QStringLiteral("startTime"),
        QStringLiteral("start_sec"), QStringLiteral("startSec"), QStringLiteral("from"),
        QStringLiteral("begin"), QStringLiteral("begin_time")
    };
    static const QStringList endKeys = {
        QStringLiteral("end"), QStringLiteral("end_time"), QStringLiteral("endTime"),
        QStringLiteral("end_sec"), QStringLiteral("endSec"), QStringLiteral("to"),
        QStringLiteral("finish_time")
    };
    static const QStringList spanKeys = {
        QStringLiteral("time"), QStringLiteral("timestamp"), QStringLiteral("ts"), QStringLiteral("range")
    };
    static const QRegularExpression reSpanSplit(QStringLiteral("\\s*(?:-->|->|[-–—~])\\s*"));

    if (!arr.isEmpty()) {
        for (const QJsonValue& v : arr) {
            if (!v.isObject()) continue;
            const QJsonObject o = v.toObject();
            const QString txt = pickFirstString(o, textKeys);
            if (txt.isEmpty()) continue;

            ParsedRawQwenCue cue;
            cue.text = txt;
            cue.hasStart = pickFirstTimestamp(o, startKeys, &cue.startSec, &cue.ambiguousStartNum);
            cue.hasEnd = pickFirstTimestamp(o, endKeys, &cue.endSec, &cue.ambiguousEndNum);

            if (!cue.hasStart || !cue.hasEnd) {
                const QString spanStr = pickFirstString(o, spanKeys);
                if (!spanStr.isEmpty()) {
                    const QStringList parts = spanStr.split(reSpanSplit, Qt::SkipEmptyParts);
                    if (parts.size() >= 2) {
                        if (!cue.hasStart) {
                            cue.hasStart = parseQwenTimestampValue(parts[0], &cue.startSec, &cue.ambiguousStartNum);
                        }
                        if (!cue.hasEnd) {
                            cue.hasEnd = parseQwenTimestampValue(parts[1], &cue.endSec, &cue.ambiguousEndNum);
                        }
                    }
                }
            }
            rawCues.push_back(std::move(cue));
        }
        if (!rawCues.empty()) {
            return finalizeAndAlignQwenCues(rawCues, chunkOffsetSec, chunkDurationSec, speechWindows);
        }
        return {};
    }

    if (cleaned.contains(QStringLiteral("-->")) ||
        cleaned.startsWith(QStringLiteral("WEBVTT"), Qt::CaseInsensitive) ||
        cleaned.contains(QStringLiteral("Dialogue:"))) {
        const auto parsedStd = SpeechTranscriber::parseSubtitleText(cleaned);
        if (!parsedStd.empty()) {
            for (const auto& s : parsedStd) {
                ParsedRawQwenCue cue;
                cue.startSec = s.startSec;
                cue.endSec = s.endSec;
                cue.hasStart = true;
                cue.hasEnd = (s.endSec > s.startSec);
                cue.text = s.text;
                rawCues.push_back(std::move(cue));
            }
            return finalizeAndAlignQwenCues(rawCues, chunkOffsetSec, chunkDurationSec, speechWindows);
        }
    }

    rawCues = parseQwenTimedTextLines(cleaned);
    if (!rawCues.empty()) {
        return finalizeAndAlignQwenCues(rawCues, chunkOffsetSec, chunkDurationSec, speechWindows);
    }

    static const QRegularExpression reSentSplit(QStringLiteral("(?<=[。！？!?\\n])\\s*"));
    const QStringList sentParts = cleaned.split(reSentSplit, Qt::SkipEmptyParts);
    for (const QString& p : sentParts) {
        const QString trimmed = p.trimmed();
        if (!trimmed.isEmpty()) {
            ParsedRawQwenCue cue;
            cue.text = trimmed;
            rawCues.push_back(std::move(cue));
        }
    }
    if (rawCues.empty()) {
        ParsedRawQwenCue single;
        single.text = cleaned;
        rawCues.push_back(std::move(single));
    }
    return finalizeAndAlignQwenCues(rawCues, chunkOffsetSec, chunkDurationSec, speechWindows);
}

std::vector<SubtitleSegment> AiSpeechService::parseAnnotatedSubtitleLines(
    const QString& llmOutput, const std::vector<SubtitleSegment>& originals) {
    std::vector<SubtitleSegment> updated = originals;
    static const QRegularExpression reLine(QStringLiteral("^\\s*\\[?(\\d+)\\]?[\\.:\\s]+(.+)$"));

    const QStringList lines = llmOutput.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        const auto m = reLine.match(line.trimmed());
        if (!m.hasMatch()) continue;
        bool ok = false;
        const int oneBased = m.captured(1).toInt(&ok);
        const QString newText = m.captured(2).trimmed();
        if (ok && oneBased >= 1 && oneBased <= static_cast<int>(updated.size()) && !newText.isEmpty()) {
            updated[static_cast<std::size_t>(oneBased - 1)].text = newText;
        }
    }
    return updated;
}

std::vector<SubtitleSegment> AiSpeechService::applySubtitleFormattingPolicy(
    const std::vector<SubtitleSegment>& segments,
    int maxLineChars,
    double maxSegmentDurationSec) {
    if (segments.empty()) return {};

    auto findNaturalSplitPos = [](const QString& txt, int targetPos) -> std::pair<int, bool> {
        const int n = txt.size();
        const int lo = std::max(1, targetPos - std::max(3, n / 4));
        const int hi = std::min(n - 1, targetPos + std::max(3, n / 4));
        const QString puncts = QStringLiteral("。！？!?；;，,、 ");
        int bestIdx = -1;
        int bestDist = 1 << 29;
        for (int i = lo; i <= hi; ++i) {
            if (puncts.contains(txt.at(i))) {
                const int d = std::abs(i - targetPos);
                if (d < bestDist) {
                    bestDist = d;
                    bestIdx = i;
                }
            }
        }
        if (bestIdx > 0 && bestIdx < n - 1) {
            const bool isSpace = (txt.at(bestIdx) == QLatin1Char(' '));
            const int splitAt = isSpace ? bestIdx : (bestIdx + 1);
            if (splitAt > 0 && splitAt < n) {
                return {splitAt, isSpace};
            }
        }
        return {std::clamp(targetPos, 1, n - 1), false};
    };

    auto wrapLineText = [&findNaturalSplitPos](const QString& line, int limit) -> QString {
        QString rem = line.trimmed();
        if (limit < 6 || rem.size() <= limit) return rem;
        QStringList outLines;
        while (rem.size() > limit) {
            auto [cutAt, dropChar] = findNaturalSplitPos(rem, limit);
            if (cutAt > limit) cutAt = limit;
            const QString head = rem.left(cutAt).trimmed();
            if (head.isEmpty()) break;
            outLines << head;
            rem = rem.mid(dropChar ? (cutAt + 1) : cutAt).trimmed();
        }
        if (!rem.isEmpty()) outLines << rem;
        return outLines.join(QLatin1Char('\n'));
    };

    std::vector<SubtitleSegment> result;
    result.reserve(segments.size());

    for (const auto& orig : segments) {
        QString text = orig.text.trimmed();
        if (text.isEmpty()) continue;

        const double dur = std::max(0.05, orig.endSec - orig.startSec);
        if (maxSegmentDurationSec > 0.5 && dur > maxSegmentDurationSec && text.size() >= 6) {
            QString flat = text;
            flat.replace(QLatin1Char('\n'), QLatin1Char(' '));
            flat = flat.simplified();
            const int wantParts = std::min(12, std::max(2, static_cast<int>(std::ceil(dur / maxSegmentDurationSec))));
            int curPos = 0;
            QStringList chunks;
            for (int p = 0; p < wantParts - 1; ++p) {
                const int remParts = wantParts - p;
                const int remLen = flat.size() - curPos;
                if (remLen < remParts * 2) break;
                const int approxStep = remLen / remParts;
                const QString sub = flat.mid(curPos);
                auto [relCut, dropChar] = findNaturalSplitPos(sub, approxStep);
                const QString piece = sub.left(relCut).trimmed();
                if (!piece.isEmpty()) {
                    chunks << piece;
                    curPos += (dropChar ? (relCut + 1) : relCut);
                } else {
                    break;
                }
            }
            const QString tail = flat.mid(curPos).trimmed();
            if (!tail.isEmpty()) chunks << tail;

            if (chunks.size() >= 2) {
                int totalChars = 0;
                for (const QString& c : chunks) totalChars += std::max(1, static_cast<int>(c.size()));
                double cursor = orig.startSec;
                for (int i = 0; i < chunks.size(); ++i) {
                    const double frac = static_cast<double>(std::max(1, static_cast<int>(chunks[i].size()))) /
                                        static_cast<double>(std::max(1, totalChars));
                    const double nextEnd = (i + 1 == chunks.size())
                                               ? orig.endSec
                                               : std::min(orig.endSec, cursor + std::max(0.25, dur * frac));
                    SubtitleSegment subSeg = orig;
                    subSeg.startSec = cursor;
                    subSeg.endSec = std::max(cursor + 0.2, nextEnd);
                    subSeg.text = (maxLineChars >= 6) ? wrapLineText(chunks[i], maxLineChars) : chunks[i];
                    result.push_back(std::move(subSeg));
                    cursor = result.back().endSec;
                }
                continue;
            }
        }

        SubtitleSegment copy = orig;
        if (maxLineChars >= 6) {
            const QStringList rawLines = copy.text.split(QLatin1Char('\n'));
            QStringList wrapped;
            for (const QString& ln : rawLines) {
                const QString w = wrapLineText(ln, maxLineChars);
                if (!w.isEmpty()) wrapped << w;
            }
            if (!wrapped.isEmpty()) {
                copy.text = wrapped.join(QLatin1Char('\n'));
            }
        }
        result.push_back(std::move(copy));
    }

    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i].index = static_cast<int>(i) + 1;
    }
    return result;
}

} // namespace mm
