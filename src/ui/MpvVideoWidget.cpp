#include "MpvVideoWidget.hpp"
#include "ThemePalette.hpp"

#include <QMetaObject>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <algorithm>
#include <cstring>

namespace mm {

MpvVideoWidget::MpvVideoWidget(QWidget* parent)
    : QOpenGLWidget(parent) {
    setMinimumSize(180, 80);

    m_emptyOverlay = new QLabel(this);
    m_emptyOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_emptyOverlay->setAlignment(Qt::AlignCenter);

    m_mpv = mpv_create();
    if (!m_mpv) {
        applyTheme(mm::theme::isLight());
        return;
    }

    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "background-color", mm::theme::isLight() ? "#f5f4ef" : "#0c0e11");
    mpv_set_option_string(m_mpv, "hwdec", "auto-safe");
    mpv_set_option_string(m_mpv, "keep-open", "yes");
    mpv_set_option_string(m_mpv, "hr-seek", "yes");
    mpv_set_option_string(m_mpv, "audio-pitch-correction", "yes");
    mpv_set_option_string(m_mpv, "idle", "yes");
    mpv_set_option_string(m_mpv, "ytdl", "no");
    mpv_set_option_string(m_mpv, "osd-level", "0");
    mpv_set_option_string(m_mpv, "sub-font-size", "42");
    mpv_set_option_string(m_mpv, "sub-ass-override", "no");

    if (mpv_initialize(m_mpv) < 0) {
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
        return;
    }

    mpv_observe_property(m_mpv, 1, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 2, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 3, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 4, "eof-reached", MPV_FORMAT_FLAG);

    mpv_set_wakeup_callback(m_mpv, &MpvVideoWidget::onMpvWakeup, this);
    m_clockSinceTimeObs.start();
    applyTheme(mm::theme::isLight());
}

void MpvVideoWidget::applyTheme(bool light) {
    if (!m_emptyOverlay) return;
    if (m_mpv && !m_emptyOverlay->isHidden()) {
        mpv_set_property_string(m_mpv, "background-color", light ? "#f5f4ef" : "#0c0e11");
    }
    if (light) {
        m_emptyOverlay->setStyleSheet(QStringLiteral(
            "background-color: #f5f4ef; border: none; border-radius: 0px; padding: 18px;"));
        m_emptyOverlay->setText(QStringLiteral(
            "<div style='color:#17191e; font-size:15px; font-weight:700; margin-bottom:6px;'>"
            "媒体工作台监视视口</div>"
            "<div style='color:#6b7280; font-size:12px;'>"
            "拖放视频 / 音频 / 字幕（SRT / VTT / ASS / LRC 等）到此区域，或点击左上角「导入媒体」</div>"));
    } else {
        m_emptyOverlay->setStyleSheet(QStringLiteral(
            "background-color: #0c0e11; border: none; border-radius: 0px; padding: 18px;"));
        m_emptyOverlay->setText(QStringLiteral(
            "<div style='color:#edeff3; font-size:15px; font-weight:700; margin-bottom:6px;'>"
            "媒体工作台监视视口</div>"
            "<div style='color:#687282; font-size:12px;'>"
            "拖放视频 / 音频 / 字幕（SRT / VTT / ASS / LRC 等）到此区域，或点击左上角「导入媒体」</div>"));
    }
    update();
}

MpvVideoWidget::~MpvVideoWidget() {
    shutdown();
}

void MpvVideoWidget::shutdown() {
    if (m_mpvGL) {
        makeCurrent();
        mpv_render_context_set_update_callback(m_mpvGL, nullptr, nullptr);
        mpv_render_context_free(m_mpvGL);
        m_mpvGL = nullptr;
        doneCurrent();
    }
    if (m_mpv) {
        mpv_set_wakeup_callback(m_mpv, nullptr, nullptr);
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
    }
}

void MpvVideoWidget::cleanupGL() {
    if (m_mpvGL) {
        mpv_render_context_set_update_callback(m_mpvGL, nullptr, nullptr);
        mpv_render_context_free(m_mpvGL);
        m_mpvGL = nullptr;
    }
}

void* MpvVideoWidget::getProcAddress(void* ctx, const char* name) {
    auto* glCtx = static_cast<QOpenGLContext*>(ctx);
    if (!glCtx) {
        glCtx = QOpenGLContext::currentContext();
    }
    if (!glCtx) {
        return nullptr;
    }
    return reinterpret_cast<void*>(glCtx->getProcAddress(QByteArray(name)));
}

void MpvVideoWidget::initializeGL() {
    if (!m_mpv || m_mpvGL || !context() || !context()->isValid()) {
        return;
    }

    connect(context(), &QOpenGLContext::aboutToBeDestroyed,
            this, &MpvVideoWidget::cleanupGL, Qt::DirectConnection);

    mpv_opengl_init_params glInit{&MpvVideoWidget::getProcAddress, context()};
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit},
        {MPV_RENDER_PARAM_INVALID, nullptr}
    };

    if (mpv_render_context_create(&m_mpvGL, m_mpv, params) >= 0) {
        mpv_render_context_set_update_callback(m_mpvGL, &MpvVideoWidget::onMpvUpdateCallback, this);
    }
}

void MpvVideoWidget::resizeEvent(QResizeEvent* event) {
    QOpenGLWidget::resizeEvent(event);
    if (m_emptyOverlay) {
        m_emptyOverlay->setGeometry(rect());
    }
}

void MpvVideoWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit doubleClicked();
        event->accept();
        return;
    }
    QOpenGLWidget::mouseDoubleClickEvent(event);
}

void MpvVideoWidget::paintGL() {
    if (!m_mpvGL) {
        return;
    }
    const qreal dpr = devicePixelRatioF();
    const int w = std::max(1, static_cast<int>(width() * dpr));
    const int h = std::max(1, static_cast<int>(height() * dpr));

    mpv_opengl_fbo mpfbo{static_cast<int>(defaultFramebufferObject()), w, h, 0};
    int flipY = 1;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &mpfbo},
        {MPV_RENDER_PARAM_FLIP_Y, &flipY},
        {MPV_RENDER_PARAM_INVALID, nullptr}
    };
    mpv_render_context_render(m_mpvGL, params);
}

void MpvVideoWidget::onMpvWakeup(void* ctx) {
    auto* self = static_cast<MpvVideoWidget*>(ctx);
    QMetaObject::invokeMethod(self, &MpvVideoWidget::onMpvEvents, Qt::QueuedConnection);
}

void MpvVideoWidget::onMpvUpdateCallback(void* ctx) {
    auto* self = static_cast<MpvVideoWidget*>(ctx);
    QMetaObject::invokeMethod(self, &MpvVideoWidget::onMpvRenderUpdate, Qt::QueuedConnection);
}

void MpvVideoWidget::onMpvRenderUpdate() {
    update();
}

void MpvVideoWidget::onMpvEvents() {
    if (!m_mpv) {
        return;
    }
    while (m_mpv) {
        mpv_event* event = mpv_wait_event(m_mpv, 0);
        if (!event || event->event_id == MPV_EVENT_NONE) {
            break;
        }
        handleMpvEvent(event);
    }
}

void MpvVideoWidget::handleMpvEvent(mpv_event* event) {
    switch (event->event_id) {
    case MPV_EVENT_FILE_LOADED: {
        m_hasMedia = true;
        m_eofReached = false;
        if (m_emptyOverlay) {
            m_emptyOverlay->hide();
        }
        if (m_mpv) {
            mpv_set_property_string(m_mpv, "background-color", "#0b0e14");
        }
        if (!m_pendingSubPath.isEmpty()) {
            const QString pending = m_pendingSubPath;
            m_pendingSubPath.clear();
            setExternalSubtitleFile(pending);
        }
        emit mediaLoaded();
        break;
    }
    case MPV_EVENT_END_FILE: {
        auto* endInfo = static_cast<mpv_event_end_file*>(event->data);
        if (endInfo && endInfo->reason == MPV_END_FILE_REASON_ERROR) {
            emit mpvError(QStringLiteral("播放失败 (error=%1)").arg(endInfo->error));
        } else if (endInfo && endInfo->reason == MPV_END_FILE_REASON_EOF) {
            m_eofReached = true;
            emit endReached();
        }
        break;
    }
    case MPV_EVENT_PROPERTY_CHANGE: {
        auto* prop = static_cast<mpv_event_property*>(event->data);
        if (!prop || !prop->name) {
            break;
        }
        if (std::strcmp(prop->name, "time-pos") == 0 && prop->format == MPV_FORMAT_DOUBLE) {
            m_timePosSec = *static_cast<double*>(prop->data);
            m_clockSinceTimeObs.restart();
            emit positionChanged(m_timePosSec);
        } else if (std::strcmp(prop->name, "duration") == 0 && prop->format == MPV_FORMAT_DOUBLE) {
            m_durationSec = *static_cast<double*>(prop->data);
            emit durationChanged(m_durationSec);
        } else if (std::strcmp(prop->name, "pause") == 0 && prop->format == MPV_FORMAT_FLAG) {
            m_paused = (*static_cast<int*>(prop->data)) != 0;
            m_clockSinceTimeObs.restart();
            emit pauseStateChanged(m_paused);
        } else if (std::strcmp(prop->name, "eof-reached") == 0 && prop->format == MPV_FORMAT_FLAG) {
            const bool eof = (*static_cast<int*>(prop->data)) != 0;
            m_eofReached = eof;
            if (eof) {
                emit endReached();
            }
        }
        break;
    }
    default:
        break;
    }
}

double MpvVideoWidget::currentSmoothTimeSec() const {
    if (m_paused || !m_hasMedia) {
        return m_timePosSec;
    }
    const double elapsedSec = static_cast<double>(m_clockSinceTimeObs.elapsed()) / 1000.0;
    const double interpolated = m_timePosSec + elapsedSec * m_playbackRate;
    if (m_durationSec > 0.0) {
        return std::clamp(interpolated, 0.0, m_durationSec);
    }
    return std::max(0.0, interpolated);
}

void MpvVideoWidget::loadFile(const QString& filePath, bool enableVideo, bool autoPlay) {
    if (!m_mpv) {
        return;
    }
    m_timePosSec = 0.0;
    m_durationSec = 0.0;
    m_hasMedia = false;
    m_eofReached = false;
    m_pendingSubPath.clear();
    m_clockSinceTimeObs.restart();

    mpv_set_property_string(m_mpv, "vid", enableVideo ? "auto" : "no");
    setPaused(!autoPlay);

    const QByteArray utf8 = filePath.toUtf8();
    const char* cmd[] = {"loadfile", utf8.constData(), "replace", nullptr};
    mpv_command_async(m_mpv, 0, cmd);
}

void MpvVideoWidget::stop() {
    if (!m_mpv) {
        return;
    }
    m_hasMedia = false;
    m_eofReached = false;
    m_pendingSubPath.clear();
    m_paused = true;
    m_timePosSec = 0.0;
    m_durationSec = 0.0;
    if (m_emptyOverlay) {
        m_emptyOverlay->show();
    }
    if (m_mpv) {
        mpv_set_property_string(m_mpv, "background-color", mm::theme::isLight() ? "#f5f8fc" : "#0b0e14");
    }
    const char* cmd[] = {"stop", nullptr};
    mpv_command_async(m_mpv, 0, cmd);
    emit positionChanged(0.0);
    emit pauseStateChanged(true);
}

void MpvVideoWidget::play() {
    if (!m_mpv || !m_hasMedia) {
        return;
    }
    if (m_eofReached || (m_durationSec > 0.0 && m_timePosSec >= m_durationSec - 0.05)) {
        seekAbsolute(0.0);
    }
    setPaused(false);
}

void MpvVideoWidget::pause() {
    if (!m_mpv || !m_hasMedia) {
        return;
    }
    setPaused(true);
}

void MpvVideoWidget::stopPlayback() {
    if (!m_mpv || !m_hasMedia) {
        return;
    }
    m_eofReached = false;
    m_paused = true;
    setPaused(true);
    seekAbsolute(0.0);
    emit positionChanged(0.0);
    emit pauseStateChanged(true);
}

void MpvVideoWidget::setPaused(bool paused) {
    if (!m_mpv) {
        return;
    }
    m_paused = paused;
    int flag = paused ? 1 : 0;
    mpv_set_property_async(m_mpv, 0, "pause", MPV_FORMAT_FLAG, &flag);
    emit pauseStateChanged(m_paused);
}

void MpvVideoWidget::togglePlayPause() {
    if (m_paused) {
        play();
    } else {
        pause();
    }
}

void MpvVideoWidget::seekAbsolute(double seconds) {
    if (!m_mpv || !m_hasMedia) {
        return;
    }
    const double clamped = std::max(0.0, m_durationSec > 0.0 ? std::min(seconds, m_durationSec) : seconds);
    m_eofReached = false;
    const QByteArray secStr = QByteArray::number(clamped, 'f', 3);
    const char* cmd[] = {"seek", secStr.constData(), "absolute+exact", nullptr};
    mpv_command_async(m_mpv, 0, cmd);
    m_timePosSec = clamped;
    m_clockSinceTimeObs.restart();
}

void MpvVideoWidget::seekRelative(double deltaSeconds) {
    if (!m_mpv || !m_hasMedia) {
        return;
    }
    seekAbsolute(m_timePosSec + deltaSeconds);
}

void MpvVideoWidget::stepFrame(bool forward) {
    if (!m_mpv || !m_hasMedia) {
        return;
    }
    const char* cmd[] = {forward ? "frame-step" : "frame-back-step", nullptr};
    mpv_command_async(m_mpv, 0, cmd);
}

void MpvVideoWidget::setPlaybackRate(double rate) {
    if (!m_mpv) {
        return;
    }
    m_playbackRate = std::clamp(rate, 0.25, 4.0);
    mpv_set_property_async(m_mpv, 0, "speed", MPV_FORMAT_DOUBLE, &m_playbackRate);
}

void MpvVideoWidget::setVolume(int volume0to100) {
    if (!m_mpv) {
        return;
    }
    double vol = static_cast<double>(std::clamp(volume0to100, 0, 100));
    mpv_set_property_async(m_mpv, 0, "volume", MPV_FORMAT_DOUBLE, &vol);
}

void MpvVideoWidget::setMuted(bool muted) {
    if (!m_mpv) {
        return;
    }
    int flag = muted ? 1 : 0;
    mpv_set_property_async(m_mpv, 0, "mute", MPV_FORMAT_FLAG, &flag);
}

void MpvVideoWidget::setAudioTrackIndex(int zeroBasedAudioIndex) {
    if (!m_mpv) {
        return;
    }
    int64_t aid = static_cast<int64_t>(zeroBasedAudioIndex) + 1;
    mpv_set_property_async(m_mpv, 0, "aid", MPV_FORMAT_INT64, &aid);
}

void MpvVideoWidget::addExternalAudioAndSelect(const QString& audioPath) {
    if (!m_mpv || audioPath.isEmpty()) {
        return;
    }
    // Remove previously added external audio tracks to avoid track buildup
    int64_t count = 0;
    if (mpv_get_property(m_mpv, "track-list/count", MPV_FORMAT_INT64, &count) >= 0) {
        for (int64_t i = count - 1; i >= 0; --i) {
            char* type = nullptr;
            const QByteArray typeProp = QByteArray("track-list/") + QByteArray::number(i) + "/type";
            mpv_get_property(m_mpv, typeProp.constData(), MPV_FORMAT_STRING, &type);
            const bool isAudio = (type && std::strcmp(type, "audio") == 0);
            if (type) mpv_free(type);
            if (!isAudio) continue;

            int extFlag = 0;
            const QByteArray extProp = QByteArray("track-list/") + QByteArray::number(i) + "/external";
            mpv_get_property(m_mpv, extProp.constData(), MPV_FORMAT_FLAG, &extFlag);
            if (!extFlag) continue;

            int64_t id = 0;
            const QByteArray idProp = QByteArray("track-list/") + QByteArray::number(i) + "/id";
            if (mpv_get_property(m_mpv, idProp.constData(), MPV_FORMAT_INT64, &id) >= 0 && id > 0) {
                const QByteArray idStr = QByteArray::number(id);
                const char* rmCmd[] = {"audio-remove", idStr.constData(), nullptr};
                mpv_command(m_mpv, rmCmd);
            }
        }
    }
    const QByteArray utf8 = audioPath.toUtf8();
    const char* cmd[] = {"audio-add", utf8.constData(), "select", nullptr};
    mpv_command_async(m_mpv, 0, cmd);
}

void MpvVideoWidget::setHardwareDecoding(bool enabled) {
    if (!m_mpv) {
        return;
    }
    mpv_set_property_string(m_mpv, "hwdec", enabled ? "auto-safe" : "no");
}

void MpvVideoWidget::setPitchCorrection(bool enabled) {
    if (!m_mpv) {
        return;
    }
    mpv_set_property_string(m_mpv, "audio-pitch-correction", enabled ? "yes" : "no");
}

QImage MpvVideoWidget::captureCurrentFrame() {
    if (!m_hasMedia) {
        return {};
    }
    // Prefer native-resolution, subtitle-free frame capture directly from libmpv
    if (m_mpv) {
        mpv_node args[2]{};
        args[0].format = MPV_FORMAT_STRING;
        args[0].u.string = const_cast<char*>("screenshot-raw");
        args[1].format = MPV_FORMAT_STRING;
        args[1].u.string = const_cast<char*>("video");

        mpv_node_list list{};
        list.num = 2;
        list.values = args;

        mpv_node cmd{};
        cmd.format = MPV_FORMAT_NODE_ARRAY;
        cmd.u.list = &list;

        mpv_node res{};
        if (mpv_command_node(m_mpv, &cmd, &res) >= 0) {
            QImage nativeImg;
            if (res.format == MPV_FORMAT_NODE_MAP && res.u.list) {
                int w = 0, h = 0, stride = 0;
                const uchar* pixels = nullptr;
                std::size_t pixelBytes = 0;
                for (int i = 0; i < res.u.list->num; ++i) {
                    const char* k = res.u.list->keys[i];
                    const mpv_node& v = res.u.list->values[i];
                    if (!k) continue;
                    if (std::strcmp(k, "w") == 0 && v.format == MPV_FORMAT_INT64) w = static_cast<int>(v.u.int64);
                    else if (std::strcmp(k, "h") == 0 && v.format == MPV_FORMAT_INT64) h = static_cast<int>(v.u.int64);
                    else if (std::strcmp(k, "stride") == 0 && v.format == MPV_FORMAT_INT64) stride = static_cast<int>(v.u.int64);
                    else if (std::strcmp(k, "data") == 0 && v.format == MPV_FORMAT_BYTE_ARRAY && v.u.ba) {
                        pixels = static_cast<const uchar*>(v.u.ba->data);
                        pixelBytes = v.u.ba->size;
                    }
                }
                if (w > 0 && h > 0 && stride >= w * 4 && pixels &&
                    pixelBytes >= static_cast<std::size_t>(stride) * static_cast<std::size_t>(h)) {
                    // libmpv screenshot-raw returns BGR0 (Format_RGB32 on little-endian)
                    nativeImg = QImage(pixels, w, h, stride, QImage::Format_RGB32).copy();
                }
            }
            mpv_free_node_contents(&res);
            if (!nativeImg.isNull()) {
                return nativeImg;
            }
        }
    }
    return grabFramebuffer();
}

void MpvVideoWidget::setLoopRegion(bool enabled, double startSec, double endSec) {
    if (!m_mpv) {
        return;
    }
    if (enabled && endSec > startSec + 0.05) {
        mpv_set_property_async(m_mpv, 0, "ab-loop-a", MPV_FORMAT_DOUBLE, &startSec);
        mpv_set_property_async(m_mpv, 0, "ab-loop-b", MPV_FORMAT_DOUBLE, &endSec);
    } else {
        mpv_set_property_string(m_mpv, "ab-loop-a", "no");
        mpv_set_property_string(m_mpv, "ab-loop-b", "no");
    }
}

void MpvVideoWidget::setLiveAudioFilter(const QString& lavfiChain) {
    if (!m_mpv) {
        return;
    }
    const QString trimmed = lavfiChain.trimmed();
    int rc = 0;
    if (trimmed.isEmpty()) {
        rc = mpv_set_property_string(m_mpv, "af", "");
    } else {
        const QByteArray spec = QStringLiteral("lavfi=[%1]").arg(trimmed).toUtf8();
        rc = mpv_set_property_string(m_mpv, "af", spec.constData());
    }
    if (rc < 0) {
        emit mpvError(QStringLiteral("实时音频滤镜初始化失败 (code=%1): %2").arg(rc).arg(trimmed));
    }
}

void MpvVideoWidget::clearExternalSubtitles() {
    m_pendingSubPath.clear();
    if (!m_mpv) {
        return;
    }
    int64_t count = 0;
    if (mpv_get_property(m_mpv, "track-list/count", MPV_FORMAT_INT64, &count) >= 0) {
        for (int64_t i = count - 1; i >= 0; --i) {
            char* type = nullptr;
            const QByteArray typeProp = QByteArray("track-list/") + QByteArray::number(i) + "/type";
            mpv_get_property(m_mpv, typeProp.constData(), MPV_FORMAT_STRING, &type);
            const bool isSub = (type && std::strcmp(type, "sub") == 0);
            if (type) {
                mpv_free(type);
            }
            if (!isSub) {
                continue;
            }
            int extFlag = 0;
            const QByteArray extProp = QByteArray("track-list/") + QByteArray::number(i) + "/external";
            mpv_get_property(m_mpv, extProp.constData(), MPV_FORMAT_FLAG, &extFlag);
            if (!extFlag) {
                continue;
            }
            int64_t id = 0;
            const QByteArray idProp = QByteArray("track-list/") + QByteArray::number(i) + "/id";
            if (mpv_get_property(m_mpv, idProp.constData(), MPV_FORMAT_INT64, &id) >= 0 && id > 0) {
                const QByteArray idStr = QByteArray::number(id);
                const char* cmd[] = {"sub-remove", idStr.constData(), nullptr};
                mpv_command(m_mpv, cmd);
            }
        }
    }
    mpv_set_property_string(m_mpv, "sub-visibility", "no");
}

void MpvVideoWidget::setExternalSubtitleFile(const QString& subPath) {
    if (!m_mpv) {
        return;
    }
    if (subPath.trimmed().isEmpty()) {
        clearExternalSubtitles();
        return;
    }
    if (!m_hasMedia) {
        m_pendingSubPath = subPath;
        return;
    }
    clearExternalSubtitles();
    mpv_set_property_string(m_mpv, "sub-visibility", "yes");
    const QByteArray utf8 = subPath.toUtf8();
    const char* cmd[] = {"sub-add", utf8.constData(), "select", nullptr};
    mpv_command_async(m_mpv, 0, cmd);
}

void MpvVideoWidget::setVideoRotate(int degrees) {
    if (!m_mpv) {
        return;
    }
    const int norm = ((degrees % 360) + 360) % 360;
    const QByteArray val = QByteArray::number(norm);
    mpv_set_property_string(m_mpv, "video-rotate", val.constData());
}

void MpvVideoWidget::setAspectMode(const QString& mode) {
    if (!m_mpv) {
        return;
    }
    if (mode == QStringLiteral("fill")) {
        mpv_set_property_string(m_mpv, "video-aspect-override", "-1");
        double ps = 1.0;
        mpv_set_property_async(m_mpv, 0, "panscan", MPV_FORMAT_DOUBLE, &ps);
    } else if (mode == QStringLiteral("16:9") || mode == QStringLiteral("4:3") || mode == QStringLiteral("9:16")) {
        double ps = 0.0;
        mpv_set_property_async(m_mpv, 0, "panscan", MPV_FORMAT_DOUBLE, &ps);
        const QByteArray ratio = mode.toLatin1();
        mpv_set_property_string(m_mpv, "video-aspect-override", ratio.constData());
    } else {
        double ps = 0.0;
        mpv_set_property_async(m_mpv, 0, "panscan", MPV_FORMAT_DOUBLE, &ps);
        mpv_set_property_string(m_mpv, "video-aspect-override", "-1");
    }
}

} // namespace mm
