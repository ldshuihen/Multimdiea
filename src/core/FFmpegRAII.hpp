#pragma once

#include <QString>
#include <array>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libswresample/swresample.h>
}

namespace mm::raii {

struct AVFormatInputDeleter {
    void operator()(AVFormatContext* ctx) const noexcept {
        if (ctx) {
            avformat_close_input(&ctx);
        }
    }
};

struct AVCodecContextDeleter {
    void operator()(AVCodecContext* ctx) const noexcept {
        if (ctx) {
            avcodec_free_context(&ctx);
        }
    }
};

struct AVFrameDeleter {
    void operator()(AVFrame* frame) const noexcept {
        if (frame) {
            av_frame_free(&frame);
        }
    }
};

struct AVPacketDeleter {
    void operator()(AVPacket* pkt) const noexcept {
        if (pkt) {
            av_packet_free(&pkt);
        }
    }
};

struct SwrContextDeleter {
    void operator()(SwrContext* swr) const noexcept {
        if (swr) {
            swr_free(&swr);
        }
    }
};

using FormatCtxPtr = std::unique_ptr<AVFormatContext, AVFormatInputDeleter>;
using CodecCtxPtr  = std::unique_ptr<AVCodecContext, AVCodecContextDeleter>;
using FramePtr     = std::unique_ptr<AVFrame, AVFrameDeleter>;
using PacketPtr    = std::unique_ptr<AVPacket, AVPacketDeleter>;
using SwrCtxPtr    = std::unique_ptr<SwrContext, SwrContextDeleter>;

[[nodiscard]] inline QString ffErrorString(int errnum) {
    std::array<char, AV_ERROR_MAX_STRING_SIZE> buf{};
    av_strerror(errnum, buf.data(), buf.size());
    return QString::fromUtf8(buf.data());
}

} // namespace mm::raii
