#pragma once

#include <QString>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace mm {

class AudioPcmWindowProvider {
public:
    static constexpr int kAnalysisSampleRate = 44100;
    static constexpr int kChannels = 2; // Stereo L/R interleaved

    AudioPcmWindowProvider();
    ~AudioPcmWindowProvider();

    void openTrack(const QString& filePath, int streamIndex);
    void close();

    void updatePlayhead(double timeSec);

    /**
     * @brief Copies `count` mono-mixed float samples centered around `timeSec` for FFT/oscilloscope.
     */
    bool getSliceCenteredAt(double timeSec, std::size_t count, std::vector<float>& outMonoSamples) const;

    /**
     * @brief Computes stereo peak and RMS levels in [0, 1] over a short window around `timeSec`.
     */
    bool getStereoLevelsAt(double timeSec,
                           std::size_t frameCount,
                           float& outPeakL,
                           float& outPeakR,
                           float& outRmsL,
                           float& outRmsR) const;

private:
    void workerLoop(std::stop_token stopToken);

    mutable std::mutex m_mutex;
    std::condition_variable_any m_cv;

    QString m_targetPath;
    int m_targetStreamIndex = -1;
    uint64_t m_trackGeneration = 0;

    double m_requestedPlayheadSec = 0.0;
    bool m_hasTrack = false;
    bool m_seekRequested = false;

    double m_windowStartSec = 0.0;
    std::vector<float> m_interleavedSamples; // L0, R0, L1, R1, ...

    std::jthread m_worker;
};

} // namespace mm
