#include "SpeechTranscriber.hpp"
#include "AppLogger.hpp"
#include "FFmpegRAII.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QTextStream>
#include <QThread>
#include <QThreadPool>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <whisper.h>

namespace mm {

namespace {
constexpr int kWhisperSampleRate = 16000;

bool decodeTo16kMonoFloat(const QString& filePath,
                          int streamIndex,
                          const std::atomic_bool& cancelFlag,
                          std::vector<float>& outSamples,
                          QString& outError) {
    AVFormatContext* rawFmt = nullptr;
    const QByteArray utf8Path = filePath.toUtf8();
    int err = avformat_open_input(&rawFmt, utf8Path.constData(), nullptr, nullptr);
    if (err < 0) {
        outError = QStringLiteral("无法打开媒体文件：%1").arg(raii::ffErrorString(err));
        return false;
    }
    raii::FormatCtxPtr fmtCtx(rawFmt);

    err = avformat_find_stream_info(fmtCtx.get(), nullptr);
    if (err < 0) {
        outError = QStringLiteral("探测流失败：%1").arg(raii::ffErrorString(err));
        return false;
    }
    if (streamIndex < 0 || streamIndex >= static_cast<int>(fmtCtx->nb_streams)) {
        outError = QStringLiteral("音频流索引无效");
        return false;
    }

    for (unsigned int i = 0; i < fmtCtx->nb_streams; ++i) {
        if (static_cast<int>(i) != streamIndex) {
            fmtCtx->streams[i]->discard = AVDISCARD_ALL;
        }
    }

    AVStream* stream = fmtCtx->streams[streamIndex];
    const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder) {
        outError = QStringLiteral("未找到音频解码器");
        return false;
    }

    raii::CodecCtxPtr decCtx(avcodec_alloc_context3(decoder));
    if (!decCtx || avcodec_parameters_to_context(decCtx.get(), stream->codecpar) < 0 ||
        avcodec_open2(decCtx.get(), decoder, nullptr) < 0) {
        outError = QStringLiteral("初始化音频解码器失败");
        return false;
    }

    AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_MONO;
    SwrContext* rawSwr = nullptr;
    if (swr_alloc_set_opts2(&rawSwr, &outLayout, AV_SAMPLE_FMT_FLT, kWhisperSampleRate,
                            &decCtx->ch_layout, decCtx->sample_fmt,
                            decCtx->sample_rate > 0 ? decCtx->sample_rate : 44100,
                            0, nullptr) < 0 || !rawSwr) {
        outError = QStringLiteral("初始化重采样器失败");
        return false;
    }
    raii::SwrCtxPtr swr(rawSwr);
    if (swr_init(swr.get()) < 0) {
        outError = QStringLiteral("重采样器 init 失败");
        return false;
    }

    raii::PacketPtr pkt(av_packet_alloc());
    raii::FramePtr frame(av_frame_alloc());
    std::vector<float> buf;

    auto drain = [&](const AVFrame* f) {
        const int inRate = decCtx->sample_rate > 0 ? decCtx->sample_rate : 44100;
        const int inSamples = f ? f->nb_samples : 0;
        const int64_t delay = swr_get_delay(swr.get(), inRate);
        const int outMax = static_cast<int>(
            av_rescale_rnd(delay + inSamples, kWhisperSampleRate, inRate, AV_ROUND_UP)) + 32;
        if (static_cast<int>(buf.size()) < outMax) {
            buf.resize(static_cast<std::size_t>(outMax));
        }
        uint8_t* outPtr = reinterpret_cast<uint8_t*>(buf.data());
        const uint8_t** inPtr = f ? const_cast<const uint8_t**>(f->extended_data) : nullptr;
        const int converted = swr_convert(swr.get(), &outPtr, outMax, inPtr, inSamples);
        if (converted > 0) {
            outSamples.insert(outSamples.end(), buf.begin(), buf.begin() + converted);
        }
    };

    while (!cancelFlag.load(std::memory_order_relaxed)) {
        if (av_read_frame(fmtCtx.get(), pkt.get()) < 0) break;
        if (pkt->stream_index != streamIndex) {
            av_packet_unref(pkt.get());
            continue;
        }
        const int sendRes = avcodec_send_packet(decCtx.get(), pkt.get());
        av_packet_unref(pkt.get());
        if (sendRes < 0 && sendRes != AVERROR(EAGAIN)) continue;
        while (!cancelFlag.load(std::memory_order_relaxed)) {
            const int recvRes = avcodec_receive_frame(decCtx.get(), frame.get());
            if (recvRes == AVERROR(EAGAIN) || recvRes == AVERROR_EOF || recvRes < 0) break;
            drain(frame.get());
            av_frame_unref(frame.get());
        }
    }

    if (cancelFlag.load(std::memory_order_relaxed)) {
        outError = QStringLiteral("语音识别已取消");
        return false;
    }

    avcodec_send_packet(decCtx.get(), nullptr);
    while (avcodec_receive_frame(decCtx.get(), frame.get()) >= 0) {
        drain(frame.get());
        av_frame_unref(frame.get());
    }
    drain(nullptr);
    return !outSamples.empty();
}

QString formatAssTimestamp(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    const int64_t totalCs = static_cast<int64_t>(seconds * 100.0 + 0.5);
    const int64_t cs = totalCs % 100;
    const int64_t totalSec = totalCs / 100;
    const int64_t s = totalSec % 60;
    const int64_t m = (totalSec / 60) % 60;
    const int64_t h = totalSec / 3600;
    return QStringLiteral("%1:%2:%3.%4")
        .arg(h)
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(cs, 2, 10, QLatin1Char('0'));
}

QString formatSbvTimestamp(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    const int64_t totalMs = static_cast<int64_t>(seconds * 1000.0 + 0.5);
    const int64_t ms = totalMs % 1000;
    const int64_t totalSec = totalMs / 1000;
    const int64_t s = totalSec % 60;
    const int64_t m = (totalSec / 60) % 60;
    const int64_t h = totalSec / 3600;
    return QStringLiteral("%1:%2:%3.%4")
        .arg(h)
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(ms, 3, 10, QLatin1Char('0'));
}

QString formatLrcTimestamp(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    const int64_t totalCs = static_cast<int64_t>(seconds * 100.0 + 0.5);
    const int64_t cs = totalCs % 100;
    const int64_t totalSec = totalCs / 100;
    const int64_t s = totalSec % 60;
    const int64_t m = totalSec / 60;
    return QStringLiteral("[%1:%2.%3]")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'))
        .arg(cs, 2, 10, QLatin1Char('0'));
}

QString escapeCsvField(const QString& val) {
    QString escaped = val;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QStringLiteral("\"%1\"").arg(escaped);
}

std::vector<QStringList> parseCsvRecords(const QString& text) {
    std::vector<QStringList> records;
    QStringList cols;
    QString cur;
    bool inQuotes = false;
    bool hasToken = false;

    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (inQuotes) {
            if (ch == QLatin1Char('"')) {
                if (i + 1 < text.size() && text[i + 1] == QLatin1Char('"')) {
                    cur += QLatin1Char('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                cur += ch;
            }
            hasToken = true;
        } else if (ch == QLatin1Char('"')) {
            inQuotes = true;
            hasToken = true;
        } else if (ch == QLatin1Char(',')) {
            cols << cur;
            cur.clear();
            hasToken = true;
        } else if (ch == QLatin1Char('\n')) {
            if (hasToken || !cols.isEmpty() || !cur.isEmpty()) {
                cols << cur;
                records.push_back(std::move(cols));
            }
            cols.clear();
            cur.clear();
            hasToken = false;
        } else {
            cur += ch;
            hasToken = true;
        }
    }
    if (hasToken || !cols.isEmpty() || !cur.isEmpty()) {
        cols << cur;
        records.push_back(std::move(cols));
    }
    return records;
}

double parseFlexibleTime(const QString& raw, bool* ok) {
    QString s = raw.trimmed();
    if (s.endsWith(QStringLiteral("ms"), Qt::CaseInsensitive)) {
        s.chop(2);
        bool k = false;
        const double v = s.toDouble(&k);
        if (ok) *ok = k && v >= 0.0;
        return k ? v * 0.001 : 0.0;
    }
    if (s.endsWith(QLatin1Char('s'), Qt::CaseInsensitive)) {
        s.chop(1);
        bool k = false;
        const double v = s.toDouble(&k);
        if (ok) *ok = k && v >= 0.0;
        return k ? v : 0.0;
    }
    return parseTimeText(s, ok);
}

std::vector<SubtitleSegment> tryParseJsonSubtitles(const QString& text) {
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    QJsonArray arr;
    if (doc.isArray()) {
        arr = doc.array();
    } else if (doc.isObject()) {
        const QJsonObject root = doc.object();
        if (root[QStringLiteral("body")].isArray()) {
            arr = root[QStringLiteral("body")].toArray(); // Bilibili BCC format
        } else if (root[QStringLiteral("segments")].isArray()) {
            arr = root[QStringLiteral("segments")].toArray();
        } else if (root[QStringLiteral("subtitles")].isArray()) {
            arr = root[QStringLiteral("subtitles")].toArray();
        }
    }
    if (arr.isEmpty()) return {};

    std::vector<SubtitleSegment> out;
    out.reserve(static_cast<std::size_t>(arr.size()));
    for (const QJsonValue& v : arr) {
        if (!v.isObject()) continue;
        const QJsonObject o = v.toObject();
        double sSec = o.contains(QStringLiteral("start")) ? o[QStringLiteral("start")].toDouble(-1.0)
                    : (o.contains(QStringLiteral("from")) ? o[QStringLiteral("from")].toDouble(-1.0)
                                                          : o[QStringLiteral("startSec")].toDouble(-1.0));
        double eSec = o.contains(QStringLiteral("end")) ? o[QStringLiteral("end")].toDouble(-1.0)
                    : (o.contains(QStringLiteral("to")) ? o[QStringLiteral("to")].toDouble(-1.0)
                                                        : o[QStringLiteral("endSec")].toDouble(-1.0));
        if (sSec < 0.0 && o[QStringLiteral("start")].isString()) {
            bool ok = false;
            sSec = parseFlexibleTime(o[QStringLiteral("start")].toString(), &ok);
            if (!ok) sSec = -1.0;
        }
        if (eSec < 0.0 && o[QStringLiteral("end")].isString()) {
            bool ok = false;
            eSec = parseFlexibleTime(o[QStringLiteral("end")].toString(), &ok);
            if (!ok) eSec = -1.0;
        }
        QString txt = o.contains(QStringLiteral("text")) ? o[QStringLiteral("text")].toString()
                                                         : o[QStringLiteral("content")].toString();
        txt = txt.trimmed();
        if (sSec >= 0.0 && eSec > sSec && !txt.isEmpty()) {
            SubtitleSegment seg;
            seg.index = static_cast<int>(out.size()) + 1;
            seg.startSec = sSec;
            seg.endSec = eSec;
            seg.text = txt;
            out.push_back(std::move(seg));
        }
    }
    return out;
}

std::vector<SubtitleSegment> tryParseAssSubtitles(const QString& normalizedText) {
    std::vector<SubtitleSegment> out;
    static const QRegularExpression reOverrideTags(QStringLiteral("\\{[^}]*\\}"));
    const QStringList lines = normalizedText.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        if (!trimmed.startsWith(QStringLiteral("Dialogue:"), Qt::CaseInsensitive)) {
            continue;
        }
        const QString body = trimmed.mid(9).trimmed();
        int commaCount = 0;
        int splitPos = -1;
        QStringList fields;
        for (int i = 0; i < body.size(); ++i) {
            if (body[i] == QLatin1Char(',')) {
                fields << body.mid(splitPos + 1, i - splitPos - 1).trimmed();
                splitPos = i;
                ++commaCount;
                if (commaCount == 9) {
                    fields << body.mid(i + 1);
                    break;
                }
            }
        }
        if (fields.size() < 10) continue;

        bool ok1 = false, ok2 = false;
        const double sSec = parseTimeText(fields[1], &ok1);
        const double eSec = parseTimeText(fields[2], &ok2);
        if (!ok1 || !ok2 || eSec <= sSec) continue;

        QString txt = fields[9];
        txt.replace(QStringLiteral("\\N"), QStringLiteral("\n"));
        txt.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
        txt.replace(QStringLiteral("\\h"), QStringLiteral(" "));
        txt.remove(reOverrideTags);
        txt = txt.trimmed();
        if (!txt.isEmpty()) {
            SubtitleSegment seg;
            seg.index = static_cast<int>(out.size()) + 1;
            seg.startSec = sSec;
            seg.endSec = eSec;
            seg.text = txt;
            out.push_back(std::move(seg));
        }
    }
    return out;
}

std::vector<SubtitleSegment> tryParseTtmlSubtitles(const QString& text) {
    std::vector<SubtitleSegment> out;
    QXmlStreamReader xml(text);
    bool inP = false;
    double pStart = 0.0, pEnd = 0.0;
    bool pValid = false;
    QString pText;

    while (!xml.atEnd()) {
        const auto tok = xml.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            const QString tag = xml.name().toString().toLower();
            if (tag == QStringLiteral("p")) {
                inP = true;
                pText.clear();
                const auto attrs = xml.attributes();
                bool ok1 = false, ok2 = false;
                pStart = parseFlexibleTime(attrs.value(QStringLiteral("begin")).toString(), &ok1);
                if (attrs.hasAttribute(QStringLiteral("end"))) {
                    pEnd = parseFlexibleTime(attrs.value(QStringLiteral("end")).toString(), &ok2);
                } else if (attrs.hasAttribute(QStringLiteral("dur"))) {
                    const double dur = parseFlexibleTime(attrs.value(QStringLiteral("dur")).toString(), &ok2);
                    pEnd = pStart + dur;
                }
                pValid = ok1 && ok2 && pEnd > pStart;
            } else if (inP && tag == QStringLiteral("br")) {
                pText += QLatin1Char('\n');
            }
        } else if (tok == QXmlStreamReader::Characters && inP) {
            pText += xml.text().toString();
        } else if (tok == QXmlStreamReader::EndElement) {
            if (inP && xml.name().toString().compare(QStringLiteral("p"), Qt::CaseInsensitive) == 0) {
                if (pValid) {
                    const QString clean = pText.trimmed();
                    if (!clean.isEmpty()) {
                        SubtitleSegment seg;
                        seg.index = static_cast<int>(out.size()) + 1;
                        seg.startSec = pStart;
                        seg.endSec = pEnd;
                        seg.text = clean;
                        out.push_back(std::move(seg));
                    }
                }
                inP = false;
            }
        }
    }
    return out;
}

std::vector<SubtitleSegment> tryParseLrcSubtitles(const QString& normalizedText) {
    struct LrcItem {
        double startSec = 0.0;
        QString text;
    };
    static const QRegularExpression reTag(QStringLiteral("\\[(\\d{1,3}:\\d{2}(?:[\\.:]\\d{1,3})?)\\]"));
    std::vector<LrcItem> rawItems;

    const QStringList lines = normalizedText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        auto it = reTag.globalMatch(line);
        std::vector<double> lineTimes;
        int lastEndPos = 0;
        while (it.hasNext()) {
            const auto m = it.next();
            bool ok = false;
            const double t = parseTimeText(m.captured(1), &ok);
            if (ok) {
                lineTimes.push_back(t);
                lastEndPos = std::max<int>(lastEndPos, static_cast<int>(m.capturedEnd()));
            }
        }
        if (lineTimes.empty()) continue;
        const QString body = line.mid(lastEndPos).trimmed();
        for (double t : lineTimes) {
            rawItems.push_back({t, body});
        }
    }
    if (rawItems.empty()) return {};

    std::stable_sort(rawItems.begin(), rawItems.end(), [](const LrcItem& a, const LrcItem& b) {
        return a.startSec < b.startSec;
    });

    std::vector<SubtitleSegment> out;
    out.reserve(rawItems.size());
    for (std::size_t i = 0; i < rawItems.size(); ++i) {
        if (rawItems[i].text.isEmpty()) {
            continue;
        }
        const double sSec = rawItems[i].startSec;
        double eSec = sSec + 3.0;
        if (i + 1 < rawItems.size() && rawItems[i + 1].startSec > sSec + 0.05) {
            eSec = rawItems[i + 1].startSec;
        }
        SubtitleSegment seg;
        seg.index = static_cast<int>(out.size()) + 1;
        seg.startSec = sSec;
        seg.endSec = eSec;
        seg.text = rawItems[i].text;
        out.push_back(std::move(seg));
    }
    return out;
}

std::vector<SubtitleSegment> tryParseSbvSubtitles(const QString& normalizedText) {
    static const QRegularExpression reSbv(
        QStringLiteral("^\\s*([0-9]+:[0-9]{2}:[0-9]{2}\\.[0-9]{1,3})\\s*,\\s*([0-9]+:[0-9]{2}:[0-9]{2}\\.[0-9]{1,3})\\s*$"));
    std::vector<SubtitleSegment> out;
    const QStringList blocks = normalizedText.split(QRegularExpression(QStringLiteral("\\n\\s*\\n")), Qt::SkipEmptyParts);
    for (const QString& blk : blocks) {
        const QStringList lines = blk.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        if (lines.size() < 2) continue;
        const auto m = reSbv.match(lines[0]);
        if (!m.hasMatch()) continue;
        bool ok1 = false, ok2 = false;
        const double sSec = parseTimeText(m.captured(1), &ok1);
        const double eSec = parseTimeText(m.captured(2), &ok2);
        if (!ok1 || !ok2 || eSec <= sSec) continue;

        QStringList bodyLines;
        for (int i = 1; i < lines.size(); ++i) bodyLines << lines[i].trimmed();
        const QString body = bodyLines.join(QLatin1Char('\n')).trimmed();
        if (!body.isEmpty()) {
            SubtitleSegment seg;
            seg.index = static_cast<int>(out.size()) + 1;
            seg.startSec = sSec;
            seg.endSec = eSec;
            seg.text = body;
            out.push_back(std::move(seg));
        }
    }
    return out;
}

std::vector<SubtitleSegment> tryParseCsvSubtitles(const QString& normalizedText) {
    std::vector<SubtitleSegment> out;
    const auto records = parseCsvRecords(normalizedText);
    for (const QStringList& cols : records) {
        if (cols.size() < 3) continue;
        bool ok1 = false, ok2 = false;
        double sSec = parseFlexibleTime(cols[1], &ok1);
        double eSec = parseFlexibleTime(cols[2], &ok2);
        int textCol = -1;
        if (ok1 && ok2 && eSec > sSec && cols.size() >= 4) {
            textCol = cols.size() >= 5 ? 4 : 3;
        } else {
            sSec = parseFlexibleTime(cols[0], &ok1);
            eSec = parseFlexibleTime(cols[1], &ok2);
            if (ok1 && ok2 && eSec > sSec) {
                textCol = 2;
            }
        }
        if (textCol < 0 || textCol >= cols.size()) continue;
        const QString txt = cols[textCol].trimmed();
        if (!txt.isEmpty()) {
            SubtitleSegment seg;
            seg.index = static_cast<int>(out.size()) + 1;
            seg.startSec = sSec;
            seg.endSec = eSec;
            seg.text = txt;
            out.push_back(std::move(seg));
        }
    }
    return out;
}
} // namespace

SpeechTranscriber::SpeechTranscriber(QObject* parent)
    : QObject(parent) {}

SpeechTranscriber::~SpeechTranscriber() {
    cancel();
}

void SpeechTranscriber::cancel() {
    if (m_cancelFlag) {
        m_cancelFlag->store(true, std::memory_order_relaxed);
    }
}

void SpeechTranscriber::startTranscription(const MediaAsset& asset,
                                           int audioIndex,
                                           const QString& modelPath,
                                           const QString& language,
                                           const QString& initialPrompt) {
    cancel();
    m_cancelFlag = std::make_shared<std::atomic_bool>(false);
    auto cancelFlag = m_cancelFlag;
    QPointer<SpeechTranscriber> self(this);

    auto emitProgressSafe = [self](int pct, const QString& text) {
        if (!self || !QCoreApplication::instance()) return;
        QMetaObject::invokeMethod(self, [self, pct, text]() {
            if (self) emit self->progressChanged(pct, text);
        }, Qt::QueuedConnection);
    };
    auto emitSegmentSafe = [self](const SubtitleSegment& seg) {
        if (!self || !QCoreApplication::instance()) return;
        QMetaObject::invokeMethod(self, [self, seg]() {
            if (self) emit self->segmentRecognized(seg);
        }, Qt::QueuedConnection);
    };
    auto emitFinishedSafe = [self](bool ok, std::vector<SubtitleSegment> segs, const QString& err) {
        if (!self || !QCoreApplication::instance()) return;
        QMetaObject::invokeMethod(self, [self, ok, segs = std::move(segs), err]() {
            if (self) emit self->finished(ok, segs, err);
        }, Qt::QueuedConnection);
    };

    QThreadPool::globalInstance()->start([self, emitProgressSafe, emitSegmentSafe, emitFinishedSafe,
                                          asset, audioIndex, modelPath, language, initialPrompt, cancelFlag]() {
        if (cancelFlag->load(std::memory_order_relaxed) || !self) {
            return;
        }
        if (!asset.hasAudio || audioIndex < 0 || audioIndex >= static_cast<int>(asset.audioTracks.size())) {
            emitFinishedSafe(false, {}, QStringLiteral("当前文件没有可识别的音轨"));
            return;
        }
        if (modelPath.isEmpty() || !QFileInfo::exists(modelPath)) {
            emitFinishedSafe(false, {}, QStringLiteral("未找到 Whisper 模型文件（.bin），请在「设置」中选择有效模型路径"));
            return;
        }

        emitProgressSafe(5, QStringLiteral("正在解码音频为 16kHz 采样流..."));
        std::vector<float> pcm16k;
        QString decodeErr;
        const int streamIdx = asset.audioTracks[static_cast<std::size_t>(audioIndex)].streamIndex;
        if (!decodeTo16kMonoFloat(asset.filePath, streamIdx, *cancelFlag, pcm16k, decodeErr)) {
            emitFinishedSafe(false, {}, decodeErr.isEmpty() ? QStringLiteral("解码音频失败") : decodeErr);
            return;
        }

        emitProgressSafe(15, QStringLiteral("正在加载本地 Whisper 推理模型..."));
        whisper_context_params cparams = whisper_context_default_params();
        const QByteArray modelUtf8 = modelPath.toUtf8();
        whisper_context* ctx = whisper_init_from_file_with_params(modelUtf8.constData(), cparams);
        if (!ctx) {
            emitFinishedSafe(false, {}, QStringLiteral("加载 Whisper 模型失败，请确认模型文件为有效的 GGML .bin 格式"));
            return;
        }

        struct CtxGuard {
            whisper_context* ptr = nullptr;
            ~CtxGuard() { if (ptr) whisper_free(ptr); }
        } guard{ctx};

        struct CallbackData {
            QPointer<SpeechTranscriber> self;
            std::atomic_bool* cancelFlag;
            int nextIndex = 1;
        } cbData{self, cancelFlag.get(), 1};

        whisper_full_params wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
        wparams.n_threads = std::clamp(QThread::idealThreadCount(), 2, 8);
        wparams.print_progress = false;
        wparams.print_special = false;
        wparams.print_realtime = false;
        wparams.print_timestamps = false;
        wparams.translate = false;

        const QByteArray langUtf8 = language.toUtf8();
        wparams.language = (language.isEmpty() || language == QStringLiteral("auto"))
            ? "auto"
            : langUtf8.constData();
        const QByteArray promptUtf8 = initialPrompt.trimmed().toUtf8();
        wparams.initial_prompt = promptUtf8.isEmpty() ? nullptr : promptUtf8.constData();

        wparams.progress_callback = [](whisper_context*, whisper_state*, int progress, void* user_data) {
            auto* data = static_cast<CallbackData*>(user_data);
            if (data->cancelFlag->load(std::memory_order_relaxed) || !data->self || !QCoreApplication::instance()) {
                return;
            }
            const int mapped = 20 + static_cast<int>(progress * 0.78);
            const QPointer<SpeechTranscriber> target = data->self;
            const QString msg = QStringLiteral("正在本地 AI 语音识别 (%1%)...").arg(progress);
            QMetaObject::invokeMethod(target, [target, mapped, msg]() {
                if (target) emit target->progressChanged(std::clamp(mapped, 20, 99), msg);
            }, Qt::QueuedConnection);
        };
        wparams.abort_callback = [](void* user_data) -> bool {
            auto* data = static_cast<CallbackData*>(user_data);
            return data->cancelFlag->load(std::memory_order_relaxed) || !data->self;
        };
        wparams.new_segment_callback = [](whisper_context* c, whisper_state*, int n_new, void* user_data) {
            auto* data = static_cast<CallbackData*>(user_data);
            if (data->cancelFlag->load(std::memory_order_relaxed) || !data->self || !QCoreApplication::instance()) {
                return;
            }
            const int total = whisper_full_n_segments(c);
            const int start = std::max(0, total - n_new);
            for (int i = start; i < total; ++i) {
                SubtitleSegment seg;
                seg.index = data->nextIndex++;
                seg.startSec = static_cast<double>(whisper_full_get_segment_t0(c, i)) * 0.01;
                seg.endSec = static_cast<double>(whisper_full_get_segment_t1(c, i)) * 0.01;
                const char* rawTxt = whisper_full_get_segment_text(c, i);
                seg.text = rawTxt ? QString::fromUtf8(rawTxt).trimmed() : QString();
                if (!seg.text.isEmpty()) {
                    const QPointer<SpeechTranscriber> target = data->self;
                    QMetaObject::invokeMethod(target, [target, seg]() {
                        if (target) emit target->segmentRecognized(seg);
                    }, Qt::QueuedConnection);
                }
            }
        };
        wparams.progress_callback_user_data = &cbData;
        wparams.abort_callback_user_data = &cbData;
        wparams.new_segment_callback_user_data = &cbData;

        emitProgressSafe(20, QStringLiteral("开始语音识别推理..."));
        const int rc = whisper_full(ctx, wparams, pcm16k.data(), static_cast<int>(pcm16k.size()));
        if (cancelFlag->load(std::memory_order_relaxed) || !self) {
            emitFinishedSafe(false, {}, QStringLiteral("语音识别已取消"));
            return;
        }
        if (rc != 0) {
            emitFinishedSafe(false, {}, QStringLiteral("Whisper 推理失败 (code=%1)").arg(rc));
            return;
        }

        std::vector<SubtitleSegment> segments;
        const int nSeg = whisper_full_n_segments(ctx);
        segments.reserve(static_cast<std::size_t>(nSeg));
        for (int i = 0; i < nSeg; ++i) {
            const char* rawTxt = whisper_full_get_segment_text(ctx, i);
            const QString txt = rawTxt ? QString::fromUtf8(rawTxt).trimmed() : QString();
            if (txt.isEmpty()) continue;
            SubtitleSegment seg;
            seg.index = static_cast<int>(segments.size()) + 1;
            seg.startSec = static_cast<double>(whisper_full_get_segment_t0(ctx, i)) * 0.01;
            seg.endSec = static_cast<double>(whisper_full_get_segment_t1(ctx, i)) * 0.01;
            seg.text = txt;
            segments.push_back(std::move(seg));
        }

        MM_LOG_INFO("Whisper", QStringLiteral("Transcribed %1 segments for %2").arg(segments.size()).arg(asset.fileName));
        emitProgressSafe(100, QStringLiteral("语音识别完成（共 %1 条字幕）").arg(segments.size()));
        emitFinishedSafe(true, std::move(segments), QString());
    });
}

QString SpeechTranscriber::formatAsSrt(const std::vector<SubtitleSegment>& segments) {
    QStringList blocks;
    int idx = 1;
    for (const auto& s : segments) {
        blocks << QStringLiteral("%1\n%2 --> %3\n%4")
                      .arg(idx++)
                      .arg(formatSrtTime(s.startSec), formatSrtTime(s.endSec), s.text);
    }
    return blocks.join(QStringLiteral("\n\n")) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatAsVtt(const std::vector<SubtitleSegment>& segments) {
    QStringList blocks;
    blocks << QStringLiteral("WEBVTT");
    for (const auto& s : segments) {
        blocks << QStringLiteral("%1 --> %2\n%3")
                      .arg(formatTimeMs(s.startSec), formatTimeMs(s.endSec), s.text);
    }
    return blocks.join(QStringLiteral("\n\n")) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatAsAss(const std::vector<SubtitleSegment>& segments,
                                       const SubtitleBurnStyle& style) {
    const SubtitleAssRenderParams p = resolveSubtitleAssRenderParams(style);
    const QString secAss = p.secondaryColorAss;

    QStringList out;
    out << QStringLiteral("[Script Info]")
        << QStringLiteral("ScriptType: v4.00+")
        << QStringLiteral("PlayResX: 384")
        << QStringLiteral("PlayResY: 288")
        << QStringLiteral("ScaledBorderAndShadow: yes")
        << QString()
        << QStringLiteral("[V4+ Styles]")
        << QStringLiteral("Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding")
        << QStringLiteral("Style: Default,%1,%2,%3,%4,%5,%6,0,0,0,0,100,100,0,0,%7,%8,%9,%10,10,10,%11,1")
               .arg(p.fontName)
               .arg(p.fontSize)
               .arg(p.primaryColorAss, p.secondaryColorAss, p.outlineColorAss, p.backColorAss)
               .arg(p.borderStyle)
               .arg(p.outlineWidth, 0, 'f', 1)
               .arg(p.shadowDepth, 0, 'f', 1)
               .arg(p.alignment)
               .arg(p.marginV)
        << QString()
        << QStringLiteral("[Events]")
        << QStringLiteral("Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text");

    const bool applySec = style.applyBilingualSecondaryColor &&
                          normalizeHexRgb(style.secondaryColorHex) != normalizeHexRgb(style.primaryColorHex);
    for (const auto& s : segments) {
        QString txt = s.text.trimmed();
        txt.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        if (applySec && !txt.contains(QStringLiteral("{\\c"))) {
            QStringList lines = txt.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            if (lines.size() == 1 && lines[0].contains(QStringLiteral(" | "))) {
                const int idx = lines[0].indexOf(QStringLiteral(" | "));
                const QString a = lines[0].left(idx).trimmed();
                const QString b = lines[0].mid(idx + 3).trimmed();
                if (!a.isEmpty() && !b.isEmpty()) lines = QStringList{a, b};
            }
            if (lines.size() >= 2) {
                for (int i = 1; i < lines.size(); ++i) {
                    lines[i] = QStringLiteral("{\\c%1&}%2").arg(secAss, lines[i]);
                }
                txt = lines.join(QStringLiteral("\\N"));
            }
        } else {
            txt.replace(QLatin1Char('\n'), QStringLiteral("\\N"));
        }
        out << QStringLiteral("Dialogue: 0,%1,%2,Default,,0,0,0,,%3")
                   .arg(formatAssTimestamp(s.startSec), formatAssTimestamp(s.endSec), txt);
    }
    return out.join(QLatin1Char('\n')) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatAsLrc(const std::vector<SubtitleSegment>& segments) {
    QStringList lines;
    lines << QStringLiteral("[re:MultimediaWorkbench]");
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const auto& s = segments[i];
        QString body = s.text.trimmed();
        body.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
        body.replace(QLatin1Char('\n'), QStringLiteral(" / "));
        lines << QStringLiteral("%1%2").arg(formatLrcTimestamp(s.startSec), body);
        const bool nextHasGap = (i + 1 == segments.size()) ||
                                (segments[i + 1].startSec > s.endSec + 0.25);
        if (nextHasGap && s.endSec > s.startSec) {
            lines << formatLrcTimestamp(s.endSec);
        }
    }
    return lines.join(QLatin1Char('\n')) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatAsSbv(const std::vector<SubtitleSegment>& segments) {
    QStringList blocks;
    for (const auto& s : segments) {
        blocks << QStringLiteral("%1,%2\n%3")
                      .arg(formatSbvTimestamp(s.startSec), formatSbvTimestamp(s.endSec), s.text);
    }
    return blocks.join(QStringLiteral("\n\n")) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatAsTtml(const std::vector<SubtitleSegment>& segments) {
    QString xmlText;
    QXmlStreamWriter w(&xmlText);
    w.setAutoFormatting(true);
    w.writeStartDocument(QStringLiteral("1.0"));
    w.writeStartElement(QStringLiteral("tt"));
    w.writeDefaultNamespace(QStringLiteral("http://www.w3.org/ns/ttml"));
    w.writeAttribute(QStringLiteral("xml:lang"), QStringLiteral("zh"));
    w.writeStartElement(QStringLiteral("body"));
    w.writeStartElement(QStringLiteral("div"));
    for (const auto& s : segments) {
        w.writeStartElement(QStringLiteral("p"));
        w.writeAttribute(QStringLiteral("begin"), formatTimeMs(s.startSec));
        w.writeAttribute(QStringLiteral("end"), formatTimeMs(s.endSec));
        const QStringList lines = s.text.split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i) {
            if (i > 0) w.writeEmptyElement(QStringLiteral("br"));
            w.writeCharacters(lines[i]);
        }
        w.writeEndElement();
    }
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndElement();
    w.writeEndDocument();
    return xmlText;
}

QString SpeechTranscriber::formatAsJson(const std::vector<SubtitleSegment>& segments) {
    QJsonArray arr;
    int idx = 1;
    for (const auto& s : segments) {
        QJsonObject obj;
        obj[QStringLiteral("index")] = idx++;
        obj[QStringLiteral("start")] = std::round(s.startSec * 1000.0) / 1000.0;
        obj[QStringLiteral("end")] = std::round(s.endSec * 1000.0) / 1000.0;
        obj[QStringLiteral("text")] = s.text;
        arr.append(obj);
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Indented));
}

QString SpeechTranscriber::formatAsCsv(const std::vector<SubtitleSegment>& segments) {
    QStringList rows;
    rows << QStringLiteral("%1\"序号\",\"开始时间\",\"结束时间\",\"时长(s)\",\"字幕文本\"").arg(QChar(0xFEFF));
    int idx = 1;
    for (const auto& s : segments) {
        const double dur = std::max(0.0, s.endSec - s.startSec);
        rows << QStringLiteral("%1,%2,%3,%4,%5")
                    .arg(idx++)
                    .arg(escapeCsvField(formatTimeMs(s.startSec)),
                         escapeCsvField(formatTimeMs(s.endSec)),
                         QString::number(dur, 'f', 3),
                         escapeCsvField(s.text));
    }
    return rows.join(QLatin1Char('\n')) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatAsMarkdown(const std::vector<SubtitleSegment>& segments) {
    QStringList lines;
    lines << QStringLiteral("# 语音转录时间轴文稿") << QString();
    for (const auto& s : segments) {
        QString body = s.text;
        body.replace(QLatin1Char('\n'), QStringLiteral("  \n  "));
        lines << QStringLiteral("- **[%1 → %2]** %3")
                     .arg(formatTimeMs(s.startSec), formatTimeMs(s.endSec), body);
    }
    return lines.join(QLatin1Char('\n')) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatAsPlainText(const std::vector<SubtitleSegment>& segments) {
    QStringList lines;
    for (const auto& s : segments) {
        lines << s.text;
    }
    return lines.join(QLatin1Char('\n')) + QStringLiteral("\n");
}

QString SpeechTranscriber::formatSubtitles(const std::vector<SubtitleSegment>& segments,
                                           SubtitleExportFormat fmt,
                                           const SubtitleBurnStyle& style) {
    switch (fmt) {
    case SubtitleExportFormat::Srt:      return formatAsSrt(segments);
    case SubtitleExportFormat::Vtt:      return formatAsVtt(segments);
    case SubtitleExportFormat::Ass:      return formatAsAss(segments, style);
    case SubtitleExportFormat::Lrc:      return formatAsLrc(segments);
    case SubtitleExportFormat::Sbv:      return formatAsSbv(segments);
    case SubtitleExportFormat::Ttml:     return formatAsTtml(segments);
    case SubtitleExportFormat::Json:     return formatAsJson(segments);
    case SubtitleExportFormat::Csv:      return formatAsCsv(segments);
    case SubtitleExportFormat::Markdown: return formatAsMarkdown(segments);
    case SubtitleExportFormat::Txt:      return formatAsPlainText(segments);
    }
    return formatAsSrt(segments);
}

std::vector<SubtitleSegment> SpeechTranscriber::parseSubtitleText(const QString& text) {
    QString normalized = text;
    if (!normalized.isEmpty() && normalized.at(0) == QChar(0xFEFF)) {
        normalized.remove(0, 1);
    }
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const QString trimmed = normalized.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    if (trimmed.startsWith(QLatin1Char('[')) || trimmed.startsWith(QLatin1Char('{'))) {
        auto res = tryParseJsonSubtitles(trimmed);
        if (!res.empty()) return res;
    }
    if (trimmed.contains(QStringLiteral("<tt"), Qt::CaseInsensitive) ||
        (trimmed.contains(QStringLiteral("<p"), Qt::CaseInsensitive) &&
         trimmed.contains(QStringLiteral("begin="), Qt::CaseInsensitive))) {
        auto res = tryParseTtmlSubtitles(trimmed);
        if (!res.empty()) return res;
    }
    if (normalized.contains(QStringLiteral("Dialogue:"), Qt::CaseInsensitive)) {
        auto res = tryParseAssSubtitles(normalized);
        if (!res.empty()) return res;
    }

    std::vector<SubtitleSegment> result;
    static const QRegularExpression reTiming(
        QStringLiteral("^\\s*([0-9:,\\.]+)\\s*-->\\s*([0-9:,\\.]+)"));

    const QStringList blocks = normalized.split(QRegularExpression(QStringLiteral("\\n\\s*\\n")), Qt::SkipEmptyParts);
    for (const QString& blk : blocks) {
        const QStringList lines = blk.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        int timingLineIdx = -1;
        double sSec = 0.0, eSec = 0.0;
        for (int i = 0; i < lines.size(); ++i) {
            const auto m = reTiming.match(lines[i]);
            if (m.hasMatch()) {
                bool ok1 = false, ok2 = false;
                sSec = parseTimeText(m.captured(1), &ok1);
                eSec = parseTimeText(m.captured(2), &ok2);
                if (ok1 && ok2 && eSec > sSec) {
                    timingLineIdx = i;
                    break;
                }
            }
        }
        if (timingLineIdx < 0 || timingLineIdx + 1 >= lines.size()) {
            continue;
        }
        QStringList textLines;
        for (int i = timingLineIdx + 1; i < lines.size(); ++i) {
            textLines << lines[i].trimmed();
        }
        const QString body = textLines.join(QLatin1Char('\n')).trimmed();
        if (!body.isEmpty()) {
            SubtitleSegment seg;
            seg.index = static_cast<int>(result.size()) + 1;
            seg.startSec = sSec;
            seg.endSec = eSec;
            seg.text = body;
            result.push_back(std::move(seg));
        }
    }
    if (!result.empty()) return result;

    if (auto sbv = tryParseSbvSubtitles(normalized); !sbv.empty()) return sbv;
    if (auto lrc = tryParseLrcSubtitles(normalized); !lrc.empty()) return lrc;
    if (auto csv = tryParseCsvSubtitles(normalized); !csv.empty()) return csv;

    return {};
}

std::vector<SubtitleSegment> SpeechTranscriber::parseSubtitleFile(const QString& filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray raw = f.readAll();
    const QString utf8Text = QString::fromUtf8(raw);
    if (!raw.startsWith("\xEF\xBB\xBF") && utf8Text.contains(QChar(0xFFFD))) {
        return parseSubtitleText(QString::fromLocal8Bit(raw));
    }
    return parseSubtitleText(utf8Text);
}

} // namespace mm
