#pragma once

#include "core/AudioPcmWindowProvider.hpp"
#include "core/SimpleFFT.hpp"
#include <QImage>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <vector>

namespace mm {

enum class VisualizerMode {
    SpectrumBars,
    Oscilloscope,
    Spectrogram,
    StereoMeter
};

class SpectrumWidget : public QWidget {
    Q_OBJECT
public:
    explicit SpectrumWidget(AudioPcmWindowProvider* pcmProvider, QWidget* parent = nullptr);

    void setTimeProvider(std::function<double()> timeFn);
    void setPlaying(bool playing);
    void setHasAudio(bool hasAudio);
    void setAnalysisEnabled(bool enabled);
    [[nodiscard]] bool isAnalysisEnabled() const { return m_analysisEnabled; }
    void setMode(VisualizerMode mode);
    void refreshTheme();
    [[nodiscard]] VisualizerMode mode() const { return m_mode; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private slots:
    void onTick();

private:
    static constexpr std::size_t kFftSize = 2048;
    static constexpr std::size_t kNumBands = 64;

    static QColor spectrogramColor(float normValue);
    void appendSpectrogramColumn();

    AudioPcmWindowProvider* m_pcmProvider = nullptr;
    std::function<double()> m_timeProvider;

    VisualizerMode m_mode = VisualizerMode::SpectrumBars;
    bool m_playing = false;
    bool m_hasAudio = false;
    bool m_analysisEnabled = true;

    dsp::SimpleFFT m_fft{kFftSize};
    std::vector<float> m_pcmSlice;
    std::vector<float> m_magnitudes;
    std::vector<float> m_targetBands;
    std::vector<float> m_displayBands;
    std::vector<float> m_peakCaps;
    std::vector<float> m_peakHoldTicks;
    std::vector<float> m_oscSamples;

    QImage m_spectrogramImg;

    float m_meterPeakL = 0.0f;
    float m_meterPeakR = 0.0f;
    float m_meterRmsL = 0.0f;
    float m_meterRmsR = 0.0f;
    float m_meterHoldL = 0.0f;
    float m_meterHoldR = 0.0f;
    int m_meterHoldTicksL = 0;
    int m_meterHoldTicksR = 0;

    QTimer m_timer;
};

} // namespace mm
