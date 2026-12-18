#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QLabel>
#include <QOpenGLWidget>
#include <QResizeEvent>
#include <QString>
#include <mpv/client.h>
#include <mpv/render_gl.h>

namespace mm {

class MpvVideoWidget : public QOpenGLWidget {
    Q_OBJECT
public:
    explicit MpvVideoWidget(QWidget* parent = nullptr);
    ~MpvVideoWidget() override;

    void shutdown();

    void loadFile(const QString& filePath, bool enableVideo, bool autoPlay = true);
    void stop();
    void play();
    void pause();
    void stopPlayback();
    void setPaused(bool paused);
    void togglePlayPause();
    void seekAbsolute(double seconds);
    void seekRelative(double deltaSeconds);
    void stepFrame(bool forward);
    void setPlaybackRate(double rate);
    void setVolume(int volume0to100);
    void setMuted(bool muted);
    void setAudioTrackIndex(int zeroBasedAudioIndex);
    void addExternalAudioAndSelect(const QString& audioPath);
    void setHardwareDecoding(bool enabled);
    void setPitchCorrection(bool enabled);
    void setLoopRegion(bool enabled, double startSec, double endSec);
    void setLiveAudioFilter(const QString& lavfiChain);
    void setExternalSubtitleFile(const QString& subPath);
    void clearExternalSubtitles();
    void setVideoRotate(int degrees);
    void setAspectMode(const QString& mode);
    void applyTheme(bool light);
    [[nodiscard]] QImage captureCurrentFrame();

    [[nodiscard]] bool isPaused() const { return m_paused; }
    [[nodiscard]] double durationSec() const { return m_durationSec; }
    [[nodiscard]] double currentTimeSec() const { return m_timePosSec; }
    [[nodiscard]] double currentSmoothTimeSec() const;
    [[nodiscard]] double playbackRate() const { return m_playbackRate; }

signals:
    void positionChanged(double seconds);
    void durationChanged(double seconds);
    void pauseStateChanged(bool paused);
    void mediaLoaded();
    void endReached();
    void mpvError(const QString& message);
    void doubleClicked();

protected:
    void initializeGL() override;
    void paintGL() override;
    void resizeEvent(QResizeEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private slots:
    void onMpvEvents();
    void onMpvRenderUpdate();
    void cleanupGL();

private:
    static void onMpvWakeup(void* ctx);
    static void onMpvUpdateCallback(void* ctx);
    static void* getProcAddress(void* ctx, const char* name);

    void handleMpvEvent(mpv_event* event);

    mpv_handle* m_mpv = nullptr;
    mpv_render_context* m_mpvGL = nullptr;
    QLabel* m_emptyOverlay = nullptr;

    double m_timePosSec = 0.0;
    double m_durationSec = 0.0;
    double m_playbackRate = 1.0;
    bool m_paused = true;
    bool m_hasMedia = false;
    bool m_eofReached = false;

    QString m_pendingSubPath;
    QElapsedTimer m_clockSinceTimeObs;
};

} // namespace mm
