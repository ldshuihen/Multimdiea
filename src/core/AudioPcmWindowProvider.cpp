#include "AudioPcmWindowProvider.hpp"
#include "FFmpegRAII.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mm {

namespace {
constexpr double kMaxBackBufferSec = 3.0;
constexpr double kLookaheadTargetSec = 9.0;
constexpr double kRefillTriggerSec = 4.5;
constexpr double kSeekBackMarginSec = 0.5;
} // namespace

AudioPcmWindowProvider::AudioPcmWindowProvider() {
    m_worker = std::jthread([this](std::stop_token st) { workerLoop(st); });
}

AudioPcmWindowProvider::~AudioPcmWindowProvider() {
    m_worker.request_stop();
    m_cv.notify_all();
}

void AudioPcmWindowProvider::openTrack(const QString& filePath, int streamIndex) {
    {
        std::lock_guard lock(m_mutex);
        m_targetPath = filePath;
        m_targetStreamIndex = streamIndex;
        m_hasTrack = !filePath.isEmpty() && streamIndex >= 0;
        m_requestedPlayheadSec = 0.0;
        m_seekRequested = true;
        m_windowStartSec = 0.0;
        m_interleavedSamples.clear();
        ++m_trackGeneration;
    }
    m_cv.notify_all();
}

void AudioPcmWindowProvider::close() {
    {
        std::lock_guard lock(m_mutex);
        m_hasTrack = false;
        m_targetPath.clear();
        m_targetStreamIndex = -1;
        m_interleavedSamples.clear();
        ++m_trackGeneration;
    }
    m_cv.notify_all();
}

void AudioPcmWindowProvider::updatePlayhead(double timeSec) {
    bool shouldWake = false;
    {
        std::lock_guard lock(m_mutex);
        if (!m_hasTrack) {
            return;
        }
        m_requestedPlayheadSec = std::max(0.0, timeSec);
        const std::size_t bufferedFrames = m_interleavedSamples.size() / kChannels;
        const double windowEndSec = m_windowStartSec +
            static_cast<double>(bufferedFrames) / static_cast<double>(kAnalysisSampleRate);

        if (m_interleavedSamples.empty() ||
            m_requestedPlayheadSec < m_windowStartSec - 0.1 ||
            m_requestedPlayheadSec > windowEndSec + 0.15) {
            m_seekRequested = true;
            shouldWake = true;
        } else if (windowEndSec - m_requestedPlayheadSec < kRefillTriggerSec) {
            shouldWake = true;
        }
    }
    if (shouldWake) {
        m_cv.notify_one();
    }
}

bool AudioPcmWindowProvider::getSliceCenteredAt(double timeSec,
                                                std::size_t count,
                                                std::vector<float>& outMonoSamples) const {
    outMonoSamples.assign(count, 0.0f);
    if (count == 0) {
        return false;
    }

    std::lock_guard lock(m_mutex);
    const int64_t bufFrames = static_cast<int64_t>(m_interleavedSamples.size() / kChannels);
    if (!m_hasTrack || bufFrames == 0) {
        return false;
    }

    const double centerIdx = (timeSec - m_windowStartSec) * static_cast<double>(kAnalysisSampleRate);
    const int64_t startFrame = static_cast<int64_t>(std::llround(centerIdx)) -
                               static_cast<int64_t>(count / 2);

    if (startFrame + static_cast<int64_t>(count) <= 0 || startFrame >= bufFrames) {
        return false;
    }

    const int64_t srcBegin = std::max<int64_t>(0, startFrame);
    const int64_t srcEnd = std::min<int64_t>(bufFrames, startFrame + static_cast<int64_t>(count));
    const int64_t dstBegin = srcBegin - startFrame;
    const int64_t copyFrames = srcEnd - srcBegin;

    for (int64_t i = 0; i < copyFrames; ++i) {
        const std::size_t srcIdx = static_cast<std::size_t>(srcBegin + i) * kChannels;
        outMonoSamples[static_cast<std::size_t>(dstBegin + i)] =
            0.5f * (m_interleavedSamples[srcIdx] + m_interleavedSamples[srcIdx + 1]);
    }
    return copyFrames > 0;
}

bool AudioPcmWindowProvider::getStereoLevelsAt(double timeSec,
                                               std::size_t frameCount,
                                               float& outPeakL,
                                               float& outPeakR,
                                               float& outRmsL,
                                               float& outRmsR) const {
    outPeakL = outPeakR = outRmsL = outRmsR = 0.0f;
    if (frameCount == 0) {
        return false;
    }

    std::lock_guard lock(m_mutex);
    const int64_t bufFrames = static_cast<int64_t>(m_interleavedSamples.size() / kChannels);
    if (!m_hasTrack || bufFrames == 0) {
        return false;
    }

    const double centerIdx = (timeSec - m_windowStartSec) * static_cast<double>(kAnalysisSampleRate);
    const int64_t startFrame = static_cast<int64_t>(std::llround(centerIdx)) -
                               static_cast<int64_t>(frameCount / 2);

    const int64_t srcBegin = std::max<int64_t>(0, startFrame);
    const int64_t srcEnd = std::min<int64_t>(bufFrames, startFrame + static_cast<int64_t>(frameCount));
    if (srcEnd <= srcBegin) {
        return false;
    }

    double sumL = 0.0, sumR = 0.0;
    const int64_t count = srcEnd - srcBegin;
    for (int64_t i = srcBegin; i < srcEnd; ++i) {
        const float l = std::abs(m_interleavedSamples[static_cast<std::size_t>(i) * 2]);
        const float r = std::abs(m_interleavedSamples[static_cast<std::size_t>(i) * 2 + 1]);
        outPeakL = std::max(outPeakL, l);
        outPeakR = std::max(outPeakR, r);
        sumL += static_cast<double>(l) * static_cast<double>(l);
        sumR += static_cast<double>(r) * static_cast<double>(r);
    }

    outPeakL = std::clamp(outPeakL, 0.0f, 1.0f);
    outPeakR = std::clamp(outPeakR, 0.0f, 1.0f);
    outRmsL = std::clamp(static_cast<float>(std::sqrt(sumL / static_cast<double>(count))), 0.0f, 1.0f);
    outRmsR = std::clamp(static_cast<float>(std::sqrt(sumR / static_cast<double>(count))), 0.0f, 1.0f);
    return true;
}

void AudioPcmWindowProvider::workerLoop(std::stop_token stopToken) {
    raii::FormatCtxPtr fmtCtx;
    raii::CodecCtxPtr decCtx;
    raii::SwrCtxPtr swr;
    raii::PacketPtr pkt(av_packet_alloc());
    raii::FramePtr frame(av_frame_alloc());

    uint64_t loadedGeneration = 0;
    int streamIndex = -1;
    AVRational timeBase{1, 1000};
    bool reachedEof = false;
    double decodedCursorSec = 0.0;
    std::vector<float> resampledBuf;

    auto closeDecoder = [&]() {
        swr.reset();
        decCtx.reset();
        fmtCtx.reset();
        streamIndex = -1;
        reachedEof = false;
    };

    auto openDecoder = [&](const QString& path, int targetIdx) -> bool {
        closeDecoder();
        AVFormatContext* rawFmt = nullptr;
        const QByteArray utf8 = path.toUtf8();
        if (avformat_open_input(&rawFmt, utf8.constData(), nullptr, nullptr) < 0) {
            return false;
        }
        fmtCtx.reset(rawFmt);
        if (avformat_find_stream_info(fmtCtx.get(), nullptr) < 0) {
            closeDecoder();
            return false;
        }
        if (targetIdx < 0 || targetIdx >= static_cast<int>(fmtCtx->nb_streams)) {
            closeDecoder();
            return false;
        }
        for (unsigned int i = 0; i < fmtCtx->nb_streams; ++i) {
            if (static_cast<int>(i) != targetIdx) {
                fmtCtx->streams[i]->discard = AVDISCARD_ALL;
            }
        }
        streamIndex = targetIdx;
        AVStream* stream = fmtCtx->streams[streamIndex];
        timeBase = stream->time_base;

        const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
        if (!decoder) {
            closeDecoder();
            return false;
        }
        decCtx.reset(avcodec_alloc_context3(decoder));
        if (!decCtx || avcodec_parameters_to_context(decCtx.get(), stream->codecpar) < 0 ||
            avcodec_open2(decCtx.get(), decoder, nullptr) < 0) {
            closeDecoder();
            return false;
        }

        AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
        SwrContext* rawSwr = nullptr;
        if (swr_alloc_set_opts2(
                &rawSwr,
                &outLayout,
                AV_SAMPLE_FMT_FLT,
                kAnalysisSampleRate,
                &decCtx->ch_layout,
                decCtx->sample_fmt,
                decCtx->sample_rate > 0 ? decCtx->sample_rate : 44100,
                0,
                nullptr) < 0 ||
            !rawSwr) {
            closeDecoder();
            return false;
        }
        swr.reset(rawSwr);
        if (swr_init(swr.get()) < 0) {
            closeDecoder();
            return false;
        }
        return true;
    };

    while (!stopToken.stop_requested()) {
        QString path;
        int reqStreamIdx = -1;
        uint64_t reqGen = 0;
        double playheadSec = 0.0;
        bool needSeek = false;
        bool needTrackReload = false;

        {
            std::unique_lock lock(m_mutex);
            m_cv.wait(lock, stopToken, [&]() {
                if (stopToken.stop_requested()) {
                    return true;
                }
                if (!m_hasTrack) {
                    return loadedGeneration != m_trackGeneration;
                }
                if (loadedGeneration != m_trackGeneration || m_seekRequested) {
                    return true;
                }
                if (reachedEof) {
                    return false;
                }
                const std::size_t bufferedFrames = m_interleavedSamples.size() / kChannels;
                const double windowEndSec = m_windowStartSec +
                    static_cast<double>(bufferedFrames) / static_cast<double>(kAnalysisSampleRate);
                return (windowEndSec - m_requestedPlayheadSec) < kRefillTriggerSec;
            });

            if (stopToken.stop_requested()) {
                break;
            }

            if (!m_hasTrack) {
                loadedGeneration = m_trackGeneration;
                lock.unlock();
                closeDecoder();
                continue;
            }

            if (loadedGeneration != m_trackGeneration) {
                needTrackReload = true;
                loadedGeneration = m_trackGeneration;
            }
            path = m_targetPath;
            reqStreamIdx = m_targetStreamIndex;
            reqGen = loadedGeneration;
            playheadSec = m_requestedPlayheadSec;
            needSeek = m_seekRequested;
            m_seekRequested = false;
        }

        if (needTrackReload) {
            if (!openDecoder(path, reqStreamIdx)) {
                std::lock_guard lock(m_mutex);
                if (reqGen == m_trackGeneration) {
                    reachedEof = true;
                }
                continue;
            }
            needSeek = true;
        }

        if (!fmtCtx || !decCtx || !swr || !pkt || !frame) {
            continue;
        }

        if (needSeek) {
            const double targetStart = std::max(0.0, playheadSec - kSeekBackMarginSec);
            const int64_t seekTs = static_cast<int64_t>(targetStart / av_q2d(timeBase));
            av_seek_frame(fmtCtx.get(), streamIndex, seekTs, AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(decCtx.get());
            swr_convert(swr.get(), nullptr, 0, nullptr, 0);
            reachedEof = false;
            decodedCursorSec = targetStart;

            std::lock_guard lock(m_mutex);
            if (reqGen != m_trackGeneration) {
                continue;
            }
            m_interleavedSamples.clear();
            m_windowStartSec = targetStart;
        }

        bool firstFrameAfterSeek = needSeek;
        while (!stopToken.stop_requested() && !reachedEof) {
            {
                std::lock_guard lock(m_mutex);
                if (reqGen != m_trackGeneration || m_seekRequested) {
                    break;
                }
                const std::size_t bufferedFrames = m_interleavedSamples.size() / kChannels;
                const double windowEndSec = m_windowStartSec +
                    static_cast<double>(bufferedFrames) / static_cast<double>(kAnalysisSampleRate);
                if (windowEndSec >= m_requestedPlayheadSec + kLookaheadTargetSec) {
                    const double historySec = m_requestedPlayheadSec - m_windowStartSec;
                    if (historySec > kMaxBackBufferSec + 1.5) {
                        const std::size_t dropFrames = static_cast<std::size_t>(
                            (historySec - kMaxBackBufferSec) * static_cast<double>(kAnalysisSampleRate));
                        const std::size_t dropFloats = dropFrames * kChannels;
                        if (dropFloats > 0 && dropFloats < m_interleavedSamples.size()) {
                            m_interleavedSamples.erase(
                                m_interleavedSamples.begin(),
                                m_interleavedSamples.begin() + static_cast<ptrdiff_t>(dropFloats));
                            m_windowStartSec += static_cast<double>(dropFrames) / static_cast<double>(kAnalysisSampleRate);
                        }
                    }
                    break;
                }
            }

            const int readRes = av_read_frame(fmtCtx.get(), pkt.get());
            if (readRes < 0) {
                reachedEof = true;
                break;
            }
            if (pkt->stream_index != streamIndex) {
                av_packet_unref(pkt.get());
                continue;
            }

            const int sendRes = avcodec_send_packet(decCtx.get(), pkt.get());
            av_packet_unref(pkt.get());
            if (sendRes < 0 && sendRes != AVERROR(EAGAIN)) {
                continue;
            }

            while (avcodec_receive_frame(decCtx.get(), frame.get()) >= 0) {
                double framePtsSec = decodedCursorSec;
                const int64_t bestPts = frame->best_effort_timestamp != AV_NOPTS_VALUE
                    ? frame->best_effort_timestamp
                    : frame->pts;
                if (bestPts != AV_NOPTS_VALUE) {
                    framePtsSec = static_cast<double>(bestPts) * av_q2d(timeBase);
                }

                const int inRate = decCtx->sample_rate > 0 ? decCtx->sample_rate : 44100;
                const double frameDurSec = static_cast<double>(frame->nb_samples) / static_cast<double>(inRate);
                const double frameEndSec = framePtsSec + frameDurSec;

                const double targetTrimSec = std::max(0.0, playheadSec - kSeekBackMarginSec);
                if (firstFrameAfterSeek && frameEndSec < targetTrimSec) {
                    decodedCursorSec = frameEndSec;
                    av_frame_unref(frame.get());
                    continue;
                }

                const int64_t delay = swr_get_delay(swr.get(), inRate);
                const int outMax = static_cast<int>(
                    av_rescale_rnd(delay + frame->nb_samples, kAnalysisSampleRate, inRate, AV_ROUND_UP)) + 32;
                const std::size_t neededFloats = static_cast<std::size_t>(outMax) * kChannels;
                if (resampledBuf.size() < neededFloats) {
                    resampledBuf.resize(neededFloats);
                }

                uint8_t* outPtr = reinterpret_cast<uint8_t*>(resampledBuf.data());
                const uint8_t** inPtr = const_cast<const uint8_t**>(frame->extended_data);
                const int converted = swr_convert(swr.get(), &outPtr, outMax, inPtr, frame->nb_samples);

                if (converted > 0) {
                    std::lock_guard lock(m_mutex);
                    if (reqGen == m_trackGeneration && !m_seekRequested) {
                        if (firstFrameAfterSeek) {
                            m_windowStartSec = framePtsSec;
                            firstFrameAfterSeek = false;
                        }
                        m_interleavedSamples.insert(
                            m_interleavedSamples.end(),
                            resampledBuf.begin(),
                            resampledBuf.begin() + static_cast<ptrdiff_t>(converted) * kChannels);
                    }
                }
                decodedCursorSec = frameEndSec;
                av_frame_unref(frame.get());
            }
        }
    }

    closeDecoder();
}

} // namespace mm
