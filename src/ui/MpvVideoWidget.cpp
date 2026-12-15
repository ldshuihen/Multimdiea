#include "MpvVideoWidget.hpp"

#include <QMetaObject>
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
    m_emptyOverlay->setStyleSheet(QStringLiteral(
        "background-color: #0b0e14; border: 1px solid #1e2636; border-radius: 8px; padding: 16px;"));
    m_emptyOverlay->setText(QStringLiteral(
        "<div style='color:#cbd5e1; font-size:15px; font-weight:600; margin-bottom:6px;'>"
        "媒体工作台监视视口</div>"
        "<div style='color:#64748b; font-size:12px;'>"
        "拖放视频 / 音频 / 字幕（SRT/VTT/ASS/LRC 等）到此区域，或点击左上角「导入视频 / 音频」</div>"));

    m_mpv = mpv_create();
    if (!m_mpv) {
        return;
    }

    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "background-color", "#0b0e14");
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
    if (!m_mpv || m_mpvGL) {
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

void MpvVideoWidget::loadFile(const QString& filePath, bool enableVideo) {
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
    setPaused(false);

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

QImage MpvVideoWidget::captureCurrentFrame() {
    if (!m_hasMedia) {
        return {};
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

} // namespace mm
