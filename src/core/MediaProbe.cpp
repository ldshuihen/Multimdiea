#include "MediaProbe.hpp"
#include "FFmpegRAII.hpp"

extern "C" {
#include <libswscale/swscale.h>
}

#include <QDateTime>
#include <QFileInfo>
#include <algorithm>
#include <array>
#include <cstring>

namespace mm {

namespace {
QString readTag(const AVDictionary* dict, const char* key) {
    if (!dict) {
        return {};
    }
    const AVDictionaryEntry* entry = av_dict_get(dict, key, nullptr, 0);
    if (!entry || !entry->value) {
        return {};
    }
    return QString::fromUtf8(entry->value).trimmed();
}

QImage extractVideoThumbnail(AVFormatContext* fmtCtx, int videoStreamIndex, double durationSec) {
    if (!fmtCtx || videoStreamIndex < 0 || videoStreamIndex >= static_cast<int>(fmtCtx->nb_streams)) {
        return {};
    }
    AVStream* stream = fmtCtx->streams[videoStreamIndex];
    if (!stream || !stream->codecpar || stream->codecpar->width <= 0 || stream->codecpar->height <= 0) {
        return {};
    }
    const AVCodec* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder) {
        return {};
    }
    raii::CodecCtxPtr decCtx(avcodec_alloc_context3(decoder));
    if (!decCtx || avcodec_parameters_to_context(decCtx.get(), stream->codecpar) < 0 ||
        avcodec_open2(decCtx.get(), decoder, nullptr) < 0) {
        return {};
    }

    if (durationSec > 1.5) {
        const double seekSec = std::min(2.0, durationSec * 0.15);
        const int64_t ts = static_cast<int64_t>(seekSec / av_q2d(stream->time_base));
        av_seek_frame(fmtCtx, videoStreamIndex, ts, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(decCtx.get());
    }

    raii::PacketPtr pkt(av_packet_alloc());
    raii::FramePtr frame(av_frame_alloc());
    if (!pkt || !frame) {
        return {};
    }

    int packetsRead = 0;
    while (packetsRead < 60 && av_read_frame(fmtCtx, pkt.get()) >= 0) {
        if (pkt->stream_index != videoStreamIndex) {
            av_packet_unref(pkt.get());
            continue;
        }
        ++packetsRead;
        const int sendRes = avcodec_send_packet(decCtx.get(), pkt.get());
        av_packet_unref(pkt.get());
        if (sendRes < 0 && sendRes != AVERROR(EAGAIN)) {
            continue;
        }
        if (avcodec_receive_frame(decCtx.get(), frame.get()) >= 0 && frame->width > 0 && frame->height > 0) {
            constexpr int kThumbW = 128;
            constexpr int kThumbH = 72;
            SwsContext* sws = sws_getContext(
                frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
                kThumbW, kThumbH, AV_PIX_FMT_RGB24,
                SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!sws) {
                return {};
            }
            QImage img(kThumbW, kThumbH, QImage::Format_RGB888);
            uint8_t* dstData[4] = {img.bits(), nullptr, nullptr, nullptr};
            int dstLinesize[4] = {static_cast<int>(img.bytesPerLine()), 0, 0, 0};
            sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dstData, dstLinesize);
            sws_freeContext(sws);
            return img;
        }
    }
    return {};
}
} // namespace

ProbeResult MediaProbe::probeFile(const QString& filePath) {
    ProbeResult result;
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) {
        result.errorMessage = QStringLiteral("文件不存在或不是有效文件：%1").arg(filePath);
        return result;
    }

    AVFormatContext* rawCtx = nullptr;
    const QByteArray utf8Path = fi.absoluteFilePath().toUtf8();
    const int openErr = avformat_open_input(&rawCtx, utf8Path.constData(), nullptr, nullptr);
    if (openErr < 0) {
        result.errorMessage = QStringLiteral("无法打开媒体文件：%1").arg(raii::ffErrorString(openErr));
        return result;
    }
    raii::FormatCtxPtr fmtCtx(rawCtx);

    const int infoErr = avformat_find_stream_info(fmtCtx.get(), nullptr);
    if (infoErr < 0) {
        result.errorMessage = QStringLiteral("读取媒体流信息失败：%1").arg(raii::ffErrorString(infoErr));
        return result;
    }

    MediaAsset asset;
    asset.filePath = fi.absoluteFilePath();
    asset.fileName = fi.fileName();
    asset.fileSize = fi.size();
    asset.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
    if (fmtCtx->iformat && fmtCtx->iformat->name) {
        asset.formatName = QString::fromUtf8(fmtCtx->iformat->name);
    }
    if (fmtCtx->duration > 0) {
        asset.durationSec = static_cast<double>(fmtCtx->duration) / static_cast<double>(AV_TIME_BASE);
    }

    asset.metadata.title = readTag(fmtCtx->metadata, "title");
    asset.metadata.artist = readTag(fmtCtx->metadata, "artist");
    asset.metadata.album = readTag(fmtCtx->metadata, "album");
    if (asset.metadata.title.isEmpty()) {
        asset.metadata.title = fi.completeBaseName();
    }

    int audioCounter = 0;
    int subtitleCounter = 0;
    for (unsigned int i = 0; i < fmtCtx->nb_streams; ++i) {
        AVStream* stream = fmtCtx->streams[i];
        if (!stream || !stream->codecpar) {
            continue;
        }
        const AVCodecParameters* par = stream->codecpar;

        // Capture attached cover art separately so audio files are not misclassified as videos.
        if (par->codec_type == AVMEDIA_TYPE_VIDEO &&
            (stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
            if (result.coverArt.isNull() && stream->attached_pic.data && stream->attached_pic.size > 0) {
                result.coverArt.loadFromData(
                    reinterpret_cast<const uchar*>(stream->attached_pic.data),
                    stream->attached_pic.size);
            }
            continue;
        }

        if (par->codec_type == AVMEDIA_TYPE_VIDEO && !asset.videoTrack.has_value()) {
            VideoTrackInfo vInfo;
            vInfo.streamIndex = static_cast<int>(i);
            const AVCodecDescriptor* desc = avcodec_descriptor_get(par->codec_id);
            vInfo.codecName = desc && desc->name ? QString::fromUtf8(desc->name) : QStringLiteral("unknown");
            vInfo.width = par->width;
            vInfo.height = par->height;
            vInfo.bitrateBps = par->bit_rate;

            const AVRational fpsRat = av_guess_frame_rate(fmtCtx.get(), stream, nullptr);
            if (fpsRat.num > 0 && fpsRat.den > 0) {
                vInfo.fps = av_q2d(fpsRat);
            }
            asset.videoTrack = vInfo;
        } else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
            AudioTrackInfo aInfo;
            aInfo.streamIndex = static_cast<int>(i);
            aInfo.audioIndex = audioCounter++;
            const AVCodecDescriptor* desc = avcodec_descriptor_get(par->codec_id);
            aInfo.codecName = desc && desc->name ? QString::fromUtf8(desc->name) : QStringLiteral("unknown");
            aInfo.sampleRate = par->sample_rate;
            aInfo.channels = par->ch_layout.nb_channels;
            aInfo.bitrateBps = par->bit_rate;
            aInfo.language = readTag(stream->metadata, "language");
            aInfo.title = readTag(stream->metadata, "title");

            std::array<char, 64> layoutBuf{};
            if (av_channel_layout_describe(&par->ch_layout, layoutBuf.data(), layoutBuf.size()) >= 0) {
                aInfo.channelLayout = QString::fromUtf8(layoutBuf.data());
            }

            asset.audioTracks.push_back(std::move(aInfo));
        } else if (par->codec_type == AVMEDIA_TYPE_SUBTITLE) {
            SubtitleTrackInfo sInfo;
            sInfo.streamIndex = static_cast<int>(i);
            sInfo.subtitleIndex = subtitleCounter++;
            const AVCodecDescriptor* desc = avcodec_descriptor_get(par->codec_id);
            sInfo.codecName = desc && desc->name ? QString::fromUtf8(desc->name) : QStringLiteral("sub");
            sInfo.language = readTag(stream->metadata, "language");
            sInfo.title = readTag(stream->metadata, "title");
            asset.subtitleTracks.push_back(std::move(sInfo));
        }
    }

    asset.hasAudio = !asset.audioTracks.empty();
    asset.kind = asset.videoTrack.has_value() ? MediaKind::Video : MediaKind::Audio;

    if (!asset.videoTrack.has_value() && !asset.hasAudio) {
        result.errorMessage = QStringLiteral("该文件不包含可识别的视频流或音频流");
        return result;
    }

    if (result.coverArt.isNull() && asset.videoTrack.has_value()) {
        result.coverArt = extractVideoThumbnail(fmtCtx.get(), asset.videoTrack->streamIndex, asset.durationSec);
    }

    result.asset = std::move(asset);
    result.success = true;
    return result;
}

} // namespace mm
