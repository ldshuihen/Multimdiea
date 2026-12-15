#include "MediaProbe.hpp"
#include "FFmpegRAII.hpp"

#include <QDateTime>
#include <QFileInfo>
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
        }
    }

    asset.hasAudio = !asset.audioTracks.empty();
    asset.kind = asset.videoTrack.has_value() ? MediaKind::Video : MediaKind::Audio;

    if (!asset.videoTrack.has_value() && !asset.hasAudio) {
        result.errorMessage = QStringLiteral("该文件不包含可识别的视频流或音频流");
        return result;
    }

    result.asset = std::move(asset);
    result.success = true;
    return result;
}

} // namespace mm
