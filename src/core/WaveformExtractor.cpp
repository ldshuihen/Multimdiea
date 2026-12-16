#include "WaveformExtractor.hpp"
#include "FFmpegRAII.hpp"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mm {

namespace {
constexpr int kTargetSampleRate = 8000;
constexpr int kPeaksPerSecond = 100;
constexpr int kFramesPerPeak = kTargetSampleRate / kPeaksPerSecond; // 80 frames = 10 ms
constexpr int kChunkEmitThreshold = 200; // emit every 2 seconds
} // namespace

WaveformExtractor::WaveformExtractor(QObject* parent)
    : QObject(parent) {}

WaveformExtractor::~WaveformExtractor() {
    cancel();
}

void WaveformExtractor::setCacheLimitMb(int limitMb) {
    m_cache.setMaxCacheBytes(static_cast<int64_t>(limitMb) * 1024LL * 1024LL);
}

void WaveformExtractor::cancel() {
    if (m_cancelFlag) {
        m_cancelFlag->store(true, std::memory_order_relaxed);
    }
}

void WaveformExtractor::startExtraction(const MediaAsset& asset, int audioIndex) {
    cancel();
    m_cancelFlag = std::make_shared<std::atomic_bool>(false);
    auto cancelFlag = m_cancelFlag;
    const WaveformCache cache = m_cache;
    QPointer<WaveformExtractor> self(this);

    auto emitCacheHitSafe = [self](const QString& assetId, int audioIdx, int channels,
                                   const std::vector<PeakSample>& samples) {
        if (!self || !QCoreApplication::instance()) return;
        QMetaObject::invokeMethod(self, [self, assetId, audioIdx, channels, samples]() {
            if (self) emit self->cacheHit(assetId, audioIdx, channels, samples);
        }, Qt::QueuedConnection);
    };
    auto emitChunkReadySafe = [self](const QString& assetId, int audioIdx, int channels,
                                     int offset, const std::vector<PeakSample>& chunk) {
        if (!self || !QCoreApplication::instance()) return;
        QMetaObject::invokeMethod(self, [self, assetId, audioIdx, channels, offset, chunk]() {
            if (self) emit self->chunkReady(assetId, audioIdx, channels, offset, chunk);
        }, Qt::QueuedConnection);
    };
    auto emitFinishedSafe = [self](const QString& assetId, int audioIdx, bool ok, const QString& err) {
        if (!self || !QCoreApplication::instance()) return;
        QMetaObject::invokeMethod(self, [self, assetId, audioIdx, ok, err]() {
            if (self) emit self->finished(assetId, audioIdx, ok, err);
        }, Qt::QueuedConnection);
    };

    QThreadPool::globalInstance()->start([self, emitCacheHitSafe, emitChunkReadySafe, emitFinishedSafe,
                                          asset, audioIndex, cancelFlag, cache]() {
        if (cancelFlag->load(std::memory_order_relaxed) || !self) {
            return;
        }

        if (!asset.hasAudio || audioIndex < 0 || audioIndex >= static_cast<int>(asset.audioTracks.size())) {
            emitFinishedSafe(asset.id, audioIndex, false, QStringLiteral("指定音轨不存在"));
            return;
        }

        const int sourceChannels = asset.audioTracks[static_cast<std::size_t>(audioIndex)].channels;
        const int targetChannels = (sourceChannels == 1) ? 1 : 2;

        // 1. Check disk cache first
        if (const auto cached = cache.load(asset, audioIndex); cached.has_value()) {
            if (!cancelFlag->load(std::memory_order_relaxed) && self) {
                emitCacheHitSafe(asset.id, audioIndex, cached->channels, cached->samples);
                emitFinishedSafe(asset.id, audioIndex, true, QString());
            }
            return;
        }

        // 2. Open input & configure decoder for target audio stream only
        AVFormatContext* rawFmt = nullptr;
        const QByteArray utf8Path = asset.filePath.toUtf8();
        int err = avformat_open_input(&rawFmt, utf8Path.constData(), nullptr, nullptr);
        if (err < 0) {
            emitFinishedSafe(asset.id, audioIndex, false, raii::ffErrorString(err));
            return;
        }
        raii::FormatCtxPtr fmtCtx(rawFmt);

        err = avformat_find_stream_info(fmtCtx.get(), nullptr);
        if (err < 0) {
            emitFinishedSafe(asset.id, audioIndex, false, raii::ffErrorString(err));
            return;
        }

        const int targetStreamIdx = asset.audioTracks[static_cast<std::size_t>(audioIndex)].streamIndex;
        if (targetStreamIdx < 0 || targetStreamIdx >= static_cast<int>(fmtCtx->nb_streams)) {
            emitFinishedSafe(asset.id, audioIndex, false, QStringLiteral("音轨流索引无效"));
            return;
        }

        for (unsigned int i = 0; i < fmtCtx->nb_streams; ++i) {
            if (static_cast<int>(i) != targetStreamIdx) {
                fmtCtx->streams[i]->discard = AVDISCARD_ALL;
            }
        }

        AVStream* stream = fmtCtx->streams[targetStreamIdx];
        const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        if (!decoder) {
            emitFinishedSafe(asset.id, audioIndex, false, QStringLiteral("找不到音频解码器"));
            return;
        }

        raii::CodecCtxPtr decCtx(avcodec_alloc_context3(decoder));
        if (!decCtx) {
            emitFinishedSafe(asset.id, audioIndex, false, QStringLiteral("分配解码上下文失败"));
            return;
        }

        err = avcodec_parameters_to_context(decCtx.get(), stream->codecpar);
        if (err < 0) {
            emitFinishedSafe(asset.id, audioIndex, false, raii::ffErrorString(err));
            return;
        }
        decCtx->thread_count = 0;

        err = avcodec_open2(decCtx.get(), decoder, nullptr);
        if (err < 0) {
            emitFinishedSafe(asset.id, audioIndex, false, raii::ffErrorString(err));
            return;
        }

        // 3. Configure SwrContext -> 8kHz float (mono or stereo interleaved)
        AVChannelLayout outLayout = (targetChannels == 1)
            ? AVChannelLayout(AV_CHANNEL_LAYOUT_MONO)
            : AVChannelLayout(AV_CHANNEL_LAYOUT_STEREO);
        SwrContext* rawSwr = nullptr;
        err = swr_alloc_set_opts2(
            &rawSwr,
            &outLayout,
            AV_SAMPLE_FMT_FLT,
            kTargetSampleRate,
            &decCtx->ch_layout,
            decCtx->sample_fmt,
            decCtx->sample_rate > 0 ? decCtx->sample_rate : 44100,
            0,
            nullptr);
        if (err < 0 || !rawSwr) {
            emitFinishedSafe(asset.id, audioIndex, false, QStringLiteral("初始化重采样器失败"));
            return;
        }
        raii::SwrCtxPtr swr(rawSwr);
        err = swr_init(swr.get());
        if (err < 0) {
            emitFinishedSafe(asset.id, audioIndex, false, raii::ffErrorString(err));
            return;
        }

        raii::PacketPtr pkt(av_packet_alloc());
        raii::FramePtr frame(av_frame_alloc());
        if (!pkt || !frame) {
            emitFinishedSafe(asset.id, audioIndex, false, QStringLiteral("分配包/帧缓存失败"));
            return;
        }

        WaveformData fullData;
        fullData.assetId = asset.id;
        fullData.audioIndex = audioIndex;
        fullData.channels = targetChannels;
        fullData.peaksPerSecond = kPeaksPerSecond;
        if (asset.durationSec > 0.0) {
            fullData.samples.reserve(static_cast<std::size_t>(asset.durationSec * kPeaksPerSecond) + 128);
        }

        std::vector<PeakSample> pendingChunk;
        pendingChunk.reserve(kChunkEmitThreshold);
        std::vector<float> resampledBuf;

        float minL = 1.0f, maxL = -1.0f;
        float minR = 1.0f, maxR = -1.0f;
        double sumSqL = 0.0, sumSqR = 0.0;
        int winCount = 0;

        auto pushResampled = [&](const float* samples, int frames) {
            for (int i = 0; i < frames; ++i) {
                const float l = std::clamp(samples[i * targetChannels], -1.0f, 1.0f);
                const float r = (targetChannels == 2)
                    ? std::clamp(samples[i * 2 + 1], -1.0f, 1.0f)
                    : l;

                minL = std::min(minL, l);
                maxL = std::max(maxL, l);
                sumSqL += static_cast<double>(l) * static_cast<double>(l);

                minR = std::min(minR, r);
                maxR = std::max(maxR, r);
                sumSqR += static_cast<double>(r) * static_cast<double>(r);

                ++winCount;

                if (winCount >= kFramesPerPeak) {
                    PeakSample peak;
                    peak.minL = minL;
                    peak.maxL = maxL;
                    peak.rmsL = static_cast<float>(std::sqrt(sumSqL / static_cast<double>(winCount)));
                    peak.minR = minR;
                    peak.maxR = maxR;
                    peak.rmsR = static_cast<float>(std::sqrt(sumSqR / static_cast<double>(winCount)));
                    pendingChunk.push_back(peak);
                    fullData.samples.push_back(peak);

                    minL = 1.0f; maxL = -1.0f; sumSqL = 0.0;
                    minR = 1.0f; maxR = -1.0f; sumSqR = 0.0;
                    winCount = 0;

                    if (static_cast<int>(pendingChunk.size()) >= kChunkEmitThreshold) {
                        const int offset = static_cast<int>(fullData.samples.size() - pendingChunk.size());
                        emitChunkReadySafe(asset.id, audioIndex, targetChannels, offset, pendingChunk);
                        pendingChunk.clear();
                    }
                }
            }
        };

        auto drainFrame = [&](const AVFrame* decFrame) {
            const int inRate = decCtx->sample_rate > 0 ? decCtx->sample_rate : 44100;
            const int inSamples = decFrame ? decFrame->nb_samples : 0;
            const int64_t delay = swr_get_delay(swr.get(), inRate);
            const int outMax = static_cast<int>(
                av_rescale_rnd(delay + inSamples, kTargetSampleRate, inRate, AV_ROUND_UP)) + 32;
            const std::size_t neededFloats = static_cast<std::size_t>(outMax) * static_cast<std::size_t>(targetChannels);
            if (resampledBuf.size() < neededFloats) {
                resampledBuf.resize(neededFloats);
            }
            uint8_t* outPtr = reinterpret_cast<uint8_t*>(resampledBuf.data());
            const uint8_t** inPtr = decFrame
                ? const_cast<const uint8_t**>(decFrame->extended_data)
                : nullptr;
            const int converted = swr_convert(swr.get(), &outPtr, outMax, inPtr, inSamples);
            if (converted > 0) {
                pushResampled(resampledBuf.data(), converted);
            }
        };

        int consecutiveErrors = 0;
        while (!cancelFlag->load(std::memory_order_relaxed) && self) {
            const int readRes = av_read_frame(fmtCtx.get(), pkt.get());
            if (readRes < 0) {
                break;
            }
            if (pkt->stream_index != targetStreamIdx) {
                av_packet_unref(pkt.get());
                continue;
            }

            const int sendRes = avcodec_send_packet(decCtx.get(), pkt.get());
            av_packet_unref(pkt.get());
            if (sendRes < 0 && sendRes != AVERROR(EAGAIN)) {
                if (++consecutiveErrors > 256) {
                    break;
                }
                continue;
            }
            consecutiveErrors = 0;

            while (!cancelFlag->load(std::memory_order_relaxed) && self) {
                const int recvRes = avcodec_receive_frame(decCtx.get(), frame.get());
                if (recvRes == AVERROR(EAGAIN) || recvRes == AVERROR_EOF) {
                    break;
                }
                if (recvRes < 0) {
                    break;
                }
                drainFrame(frame.get());
                av_frame_unref(frame.get());
            }
        }

        if (cancelFlag->load(std::memory_order_relaxed) || !self) {
            return;
        }

        avcodec_send_packet(decCtx.get(), nullptr);
        while (avcodec_receive_frame(decCtx.get(), frame.get()) >= 0) {
            drainFrame(frame.get());
            av_frame_unref(frame.get());
        }
        drainFrame(nullptr);

        if (winCount > 0) {
            PeakSample peak;
            peak.minL = minL;
            peak.maxL = maxL;
            peak.rmsL = static_cast<float>(std::sqrt(sumSqL / static_cast<double>(winCount)));
            peak.minR = minR;
            peak.maxR = maxR;
            peak.rmsR = static_cast<float>(std::sqrt(sumSqR / static_cast<double>(winCount)));
            pendingChunk.push_back(peak);
            fullData.samples.push_back(peak);
        }

        if (!pendingChunk.empty()) {
            const int offset = static_cast<int>(fullData.samples.size() - pendingChunk.size());
            emitChunkReadySafe(asset.id, audioIndex, targetChannels, offset, pendingChunk);
        }

        fullData.isComplete = true;
        cache.save(asset, fullData);
        emitFinishedSafe(asset.id, audioIndex, true, QString());
    });
}

} // namespace mm
