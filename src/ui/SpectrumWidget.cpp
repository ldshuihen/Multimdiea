#include "SpectrumWidget.hpp"
#include "ThemePalette.hpp"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mm {

SpectrumWidget::SpectrumWidget(AudioPcmWindowProvider* pcmProvider, QWidget* parent)
    : QWidget(parent),
      m_pcmProvider(pcmProvider),
      m_pcmSlice(kFftSize, 0.0f),
      m_displayBands(kNumBands, 0.0f),
      m_peakCaps(kNumBands, 0.0f),
      m_peakHoldTicks(kNumBands, 0.0f),
      m_oscSamples(kFftSize, 0.0f) {
    setMinimumSize(180, 48);
    m_timer.setInterval(16);
    connect(&m_timer, &QTimer::timeout, this, &SpectrumWidget::onTick);
}

void SpectrumWidget::setTimeProvider(std::function<double()> timeFn) {
    m_timeProvider = std::move(timeFn);
}

void SpectrumWidget::setPlaying(bool playing) {
    m_playing = playing;
    if (m_analysisEnabled && m_playing && m_hasAudio && !m_timer.isActive()) {
        m_timer.start();
    } else if (!m_timer.isActive()) {
        update();
    }
}

void SpectrumWidget::setHasAudio(bool hasAudio) {
    m_hasAudio = hasAudio;
    if (!m_hasAudio) {
        std::fill(m_displayBands.begin(), m_displayBands.end(), 0.0f);
        std::fill(m_peakCaps.begin(), m_peakCaps.end(), 0.0f);
        std::fill(m_oscSamples.begin(), m_oscSamples.end(), 0.0f);
        m_meterPeakL = m_meterPeakR = m_meterRmsL = m_meterRmsR = m_meterHoldL = m_meterHoldR = 0.0f;
        if (!m_spectrogramImg.isNull()) {
            m_spectrogramImg.fill(mm::theme::isLight() ? QColor(249, 248, 244) : QColor(12, 14, 17));
        }
    } else if (m_analysisEnabled && m_playing && !m_timer.isActive()) {
        m_timer.start();
    }
    update();
}

void SpectrumWidget::setAnalysisEnabled(bool enabled) {
    if (m_analysisEnabled == enabled) {
        return;
    }
    m_analysisEnabled = enabled;
    if (!m_analysisEnabled) {
        m_timer.stop();
        std::fill(m_displayBands.begin(), m_displayBands.end(), 0.0f);
        std::fill(m_peakCaps.begin(), m_peakCaps.end(), 0.0f);
        std::fill(m_oscSamples.begin(), m_oscSamples.end(), 0.0f);
        m_meterPeakL = m_meterPeakR = m_meterRmsL = m_meterRmsR = m_meterHoldL = m_meterHoldR = 0.0f;
    } else if (m_playing && m_hasAudio && !m_timer.isActive()) {
        m_timer.start();
    }
    update();
}

void SpectrumWidget::refreshTheme() {
    if (!m_spectrogramImg.isNull()) {
        m_spectrogramImg.fill(mm::theme::isLight() ? QColor(249, 248, 244) : QColor(12, 14, 17));
    }
    update();
}

void SpectrumWidget::setMode(VisualizerMode mode) {
    m_mode = mode;
    update();
}

void SpectrumWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const int w = std::max(64, width());
    const int h = std::max(48, height());
    QImage resized(w, h, QImage::Format_RGB32);
    resized.fill(mm::theme::isLight() ? QColor(249, 248, 244) : QColor(12, 14, 17));
    if (!m_spectrogramImg.isNull()) {
        QPainter p(&resized);
        p.drawImage(QRect(0, 0, w, h), m_spectrogramImg);
    }
    m_spectrogramImg = std::move(resized);
}

QColor SpectrumWidget::spectrogramColor(float v) {
    const float x = std::clamp(v, 0.0f, 1.0f);
    if (mm::theme::isLight()) {
        if (x < 0.25f) {
            const float t = x / 0.25f;
            return QColor(static_cast<int>(246 - t * 38),
                          static_cast<int>(249 - t * 18),
                          static_cast<int>(253 - t * 3));
        }
        if (x < 0.55f) {
            const float t = (x - 0.25f) / 0.30f;
            return QColor(static_cast<int>(208 - t * 194),
                          static_cast<int>(231 - t * 99),
                          static_cast<int>(250 - t * 51));
        }
        if (x < 0.82f) {
            const float t = (x - 0.55f) / 0.27f;
            return QColor(static_cast<int>(14 + t * 220),
                          static_cast<int>(132 - t * 20),
                          static_cast<int>(199 - t * 175));
        }
        const float t = (x - 0.82f) / 0.18f;
        return QColor(234, static_cast<int>(112 - t * 68), static_cast<int>(24 + t * 20));
    }
    if (x < 0.25f) {
        const float t = x / 0.25f;
        return QColor(15, static_cast<int>(19 + t * 50), static_cast<int>(26 + t * 110));
    }
    if (x < 0.55f) {
        const float t = (x - 0.25f) / 0.30f;
        return QColor(static_cast<int>(15 + t * 20),
                      static_cast<int>(69 + t * 140),
                      static_cast<int>(136 + t * 90));
    }
    if (x < 0.82f) {
        const float t = (x - 0.55f) / 0.27f;
        return QColor(static_cast<int>(35 + t * 215),
                      static_cast<int>(209 - t * 20),
                      static_cast<int>(226 - t * 190));
    }
    const float t = (x - 0.82f) / 0.18f;
    return QColor(250, static_cast<int>(189 - t * 125), static_cast<int>(36 + t * 25));
}

void SpectrumWidget::appendSpectrogramColumn() {
    if (m_spectrogramImg.isNull()) {
        m_spectrogramImg = QImage(std::max(64, width()), std::max(48, height()), QImage::Format_RGB32);
        m_spectrogramImg.fill(mm::theme::isLight() ? QColor(246, 249, 253) : QColor(11, 14, 20));
    }
    const int w = m_spectrogramImg.width();
    const int h = m_spectrogramImg.height();
    constexpr int kScrollPx = 2;

    // Shift existing pixels left
    for (int y = 0; y < h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(m_spectrogramImg.scanLine(y));
        std::memmove(line, line + kScrollPx, static_cast<std::size_t>(w - kScrollPx) * sizeof(QRgb));
    }

    // Draw newest frequency column on the right
    for (int y = 0; y < h; ++y) {
        const float freqFrac = 1.0f - static_cast<float>(y) / static_cast<float>(std::max(1, h - 1));
        const std::size_t bandIdx = std::min<std::size_t>(
            kNumBands - 1,
            static_cast<std::size_t>(freqFrac * static_cast<float>(kNumBands)));
        const QRgb rgb = spectrogramColor(m_targetBands[bandIdx]).rgb();
        QRgb* line = reinterpret_cast<QRgb*>(m_spectrogramImg.scanLine(y));
        for (int dx = w - kScrollPx; dx < w; ++dx) {
            line[dx] = rgb;
        }
    }
}

void SpectrumWidget::onTick() {
    bool anyActive = false;

    if (m_playing && m_hasAudio && m_pcmProvider && m_timeProvider) {
        const double timeSec = m_timeProvider();
        m_pcmProvider->updatePlayhead(timeSec);

        if (m_pcmProvider->getSliceCenteredAt(timeSec, kFftSize, m_pcmSlice)) {
            m_oscSamples = m_pcmSlice;
            m_fft.computeMagnitudeSpectrum(m_pcmSlice, m_magnitudes);
            m_fft.mapToLogBands(m_magnitudes, AudioPcmWindowProvider::kAnalysisSampleRate,
                                kNumBands, m_targetBands);

            if (m_mode == VisualizerMode::Spectrogram) {
                appendSpectrogramColumn();
            }

            for (std::size_t i = 0; i < kNumBands; ++i) {
                const float target = m_targetBands[i];
                if (target > m_displayBands[i]) {
                    m_displayBands[i] = m_displayBands[i] * 0.35f + target * 0.65f;
                } else {
                    m_displayBands[i] = std::max(0.0f, m_displayBands[i] * 0.84f);
                }

                if (m_displayBands[i] >= m_peakCaps[i]) {
                    m_peakCaps[i] = m_displayBands[i];
                    m_peakHoldTicks[i] = 14.0f;
                } else if (m_peakHoldTicks[i] > 0.0f) {
                    m_peakHoldTicks[i] -= 1.0f;
                } else {
                    m_peakCaps[i] = std::max(0.0f, m_peakCaps[i] - 0.018f);
                }
            }

            float pL = 0.0f, pR = 0.0f, rL = 0.0f, rR = 0.0f;
            if (m_pcmProvider->getStereoLevelsAt(timeSec, 1024, pL, pR, rL, rR)) {
                m_meterPeakL = (pL > m_meterPeakL) ? pL : m_meterPeakL * 0.84f;
                m_meterPeakR = (pR > m_meterPeakR) ? pR : m_meterPeakR * 0.84f;
                m_meterRmsL = m_meterRmsL * 0.45f + rL * 0.55f;
                m_meterRmsR = m_meterRmsR * 0.45f + rR * 0.55f;

                if (m_meterPeakL >= m_meterHoldL) { m_meterHoldL = m_meterPeakL; m_meterHoldTicksL = 28; }
                else if (m_meterHoldTicksL > 0) { --m_meterHoldTicksL; }
                else { m_meterHoldL = std::max(0.0f, m_meterHoldL - 0.015f); }

                if (m_meterPeakR >= m_meterHoldR) { m_meterHoldR = m_meterPeakR; m_meterHoldTicksR = 28; }
                else if (m_meterHoldTicksR > 0) { --m_meterHoldTicksR; }
                else { m_meterHoldR = std::max(0.0f, m_meterHoldR - 0.015f); }
            }
            anyActive = true;
        }
    } else {
        for (std::size_t i = 0; i < kNumBands; ++i) {
            m_displayBands[i] = std::max(0.0f, m_displayBands[i] * 0.85f);
            m_peakCaps[i] = std::max(0.0f, m_peakCaps[i] * 0.88f);
            if (m_displayBands[i] > 0.004f || m_peakCaps[i] > 0.004f) {
                anyActive = true;
            } else {
                m_displayBands[i] = 0.0f;
                m_peakCaps[i] = 0.0f;
            }
        }
        for (float& s : m_oscSamples) {
            s *= 0.82f;
            if (std::abs(s) > 0.004f) anyActive = true;
            else s = 0.0f;
        }
        m_meterPeakL *= 0.85f;
        m_meterPeakR *= 0.85f;
        m_meterRmsL *= 0.85f;
        m_meterRmsR *= 0.85f;
        m_meterHoldL *= 0.88f;
        m_meterHoldR *= 0.88f;
        if (m_meterHoldL > 0.004f || m_meterHoldR > 0.004f) anyActive = true;
    }

    update();
    if (!m_playing && !anyActive) {
        m_timer.stop();
    }
}

void SpectrumWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = rect();
    const bool light = mm::theme::isLight();
    painter.fillRect(r, light ? QColor(249, 248, 244) : QColor(12, 14, 17));

    if (!m_hasAudio) {
        painter.setPen(light ? QColor(123, 129, 142) : QColor(104, 114, 130));
        painter.drawText(r, Qt::AlignCenter, QStringLiteral("待接入音频信号  ·  支持 60fps 实时频谱 / 示波 / 语谱 / 电平表"));
        return;
    }

    if (m_mode == VisualizerMode::Spectrogram) {
        if (!m_spectrogramImg.isNull()) {
            painter.drawImage(rect(), m_spectrogramImg);
        }
        painter.setPen(light ? QColor(30, 41, 59, 200) : QColor(226, 232, 240, 180));
        QFont f = painter.font();
        f.setPointSize(8);
        painter.setFont(f);
        painter.drawText(QRect(8, 4, 140, 18), Qt::AlignLeft, QStringLiteral("20kHz 语谱瀑布图"));
        painter.drawText(QRect(8, height() - 20, 100, 18), Qt::AlignLeft, QStringLiteral("24Hz"));
        return;
    }

    if (m_mode == VisualizerMode::StereoMeter) {
        auto toNormDb = [](float linear) -> float {
            const float db = 20.0f * std::log10(std::max(linear, 1e-4f));
            return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
        };
        auto dbText = [](float linear) -> QString {
            if (linear < 1e-4f) return QStringLiteral("-inf dB");
            const float db = 20.0f * std::log10(linear);
            return QStringLiteral("%1 dB").arg(db, 5, 'f', 1);
        };

        const qreal padL = 36.0;
        const qreal padR = 86.0;
        const qreal barW = std::max(20.0, r.width() - padL - padR);
        const qreal barH = std::max(12.0, (r.height() - 32.0) * 0.36);

        QLinearGradient meterGrad(padL, 0, padL + barW, 0);
        meterGrad.setColorAt(0.0, QColor(16, 185, 129));   // -60 dB Green
        meterGrad.setColorAt(0.75, QColor(245, 158, 11));  // -15..-3 dB Amber
        meterGrad.setColorAt(0.95, QColor(239, 68, 68));   // >-3 dB Red Clip

        auto drawChannelBar = [&](const QString& label, qreal y, float peak, float rms, float hold) {
            painter.setPen(light ? QColor(51, 65, 85) : QColor(148, 163, 184));
            painter.drawText(QRectF(8, y, 24, barH), Qt::AlignCenter, label);

            const QRectF track(padL, y, barW, barH);
            painter.fillRect(track, light ? QColor(226, 232, 240) : QColor(24, 30, 40));
            painter.setPen(light ? QColor(203, 213, 225) : QColor(42, 50, 66));
            painter.drawRect(track);

            const qreal normPeak = toNormDb(peak);
            const qreal normRms = toNormDb(rms);
            const qreal normHold = toNormDb(hold);

            painter.setPen(Qt::NoPen);
            painter.setBrush(meterGrad);
            painter.setOpacity(0.38);
            painter.drawRect(QRectF(padL, y + 1, barW * normPeak, barH - 2));
            painter.setOpacity(1.0);
            painter.drawRect(QRectF(padL, y + 3, barW * normRms, barH - 6));

            if (normHold > 0.01) {
                const qreal hx = padL + barW * normHold;
                const QColor holdCol = normHold > 0.94
                                           ? QColor(220, 38, 38)
                                           : (light ? QColor(15, 23, 42) : QColor(248, 250, 252));
                painter.setPen(QPen(holdCol, 2.0));
                painter.drawLine(QPointF(hx, y + 1), QPointF(hx, y + barH - 1));
            }

            painter.setPen(light ? QColor(15, 23, 42) : QColor(226, 232, 240));
            painter.drawText(QRectF(padL + barW + 8, y, 72, barH),
                             Qt::AlignLeft | Qt::AlignVCenter, dbText(hold));
        };

        const qreal yL = r.height() * 0.24 - barH * 0.5;
        const qreal yR = r.height() * 0.62 - barH * 0.5;
        drawChannelBar(QStringLiteral("L"), yL, m_meterPeakL, m_meterRmsL, m_meterHoldL);
        drawChannelBar(QStringLiteral("R"), yR, m_meterPeakR, m_meterRmsR, m_meterHoldR);

        // dB scale footer
        painter.setPen(light ? QColor(71, 85, 105) : QColor(100, 116, 139));
        QFont f = painter.font();
        f.setPointSize(8);
        painter.setFont(f);
        static constexpr int kDbMarks[] = {-60, -45, -30, -18, -12, -6, -3, 0};
        const qreal scaleY = yR + barH + 14;
        for (int db : kDbMarks) {
            const qreal frac = (static_cast<qreal>(db) + 60.0) / 60.0;
            const qreal x = padL + barW * frac;
            painter.drawLine(QPointF(x, yR + barH + 2), QPointF(x, yR + barH + 6));
            painter.drawText(QRectF(x - 14, scaleY - 8, 28, 14), Qt::AlignCenter,
                             QString::number(db));
        }
        return;
    }

    // Subtle horizontal grid lines
    painter.setPen(QPen(light ? QColor(226, 224, 216) : QColor(28, 32, 40), 1.0));
    painter.drawLine(QPointF(0, r.height() * 0.25), QPointF(r.width(), r.height() * 0.25));
    painter.drawLine(QPointF(0, r.height() * 0.50), QPointF(r.width(), r.height() * 0.50));
    painter.drawLine(QPointF(0, r.height() * 0.75), QPointF(r.width(), r.height() * 0.75));

    const qreal padX = 10.0;
    const qreal padY = 8.0;
    const qreal drawW = std::max(1.0, r.width() - padX * 2.0);
    const qreal drawH = std::max(1.0, r.height() - padY * 2.0);

    if (m_mode == VisualizerMode::SpectrumBars) {
        const qreal slotW = drawW / static_cast<qreal>(kNumBands);
        const qreal barW = std::max(2.0, slotW * 0.70);

        QLinearGradient grad(0, r.height() - padY, 0, padY);
        grad.setColorAt(0.0, QColor(2, 132, 199));
        grad.setColorAt(0.55, QColor(20, 184, 166));
        grad.setColorAt(0.88, QColor(245, 158, 11));
        grad.setColorAt(1.0, QColor(239, 68, 68));

        painter.setPen(Qt::NoPen);
        for (std::size_t i = 0; i < kNumBands; ++i) {
            const qreal x = padX + static_cast<qreal>(i) * slotW + (slotW - barW) * 0.5;
            const qreal barH = static_cast<qreal>(m_displayBands[i]) * drawH;
            if (barH > 1.0) {
                const QRectF barRect(x, r.height() - padY - barH, barW, barH);
                painter.setBrush(grad);
                painter.drawRoundedRect(barRect, 2.0, 2.0);
            }

            const qreal capVal = static_cast<qreal>(m_peakCaps[i]);
            if (capVal > 0.01) {
                const qreal capY = r.height() - padY - capVal * drawH;
                painter.setBrush(light ? QColor(3, 105, 161, 220) : QColor(248, 250, 252, 210));
                painter.drawRect(QRectF(x, capY - 2.0, barW, 2.0));
            }
        }
    } else {
        const qreal midY = r.height() * 0.5;
        const qreal amp = drawH * 0.46;
        const std::size_t stride = std::max<std::size_t>(1, m_oscSamples.size() / static_cast<std::size_t>(std::max(128.0, drawW)));

        QPainterPath path;
        bool first = true;
        const std::size_t count = m_oscSamples.size();
        for (std::size_t i = 0; i < count; i += stride) {
            const qreal t = static_cast<qreal>(i) / static_cast<qreal>(count - 1);
            const qreal x = padX + t * drawW;
            const qreal y = midY - static_cast<qreal>(std::clamp(m_oscSamples[i], -1.0f, 1.0f)) * amp;
            if (first) {
                path.moveTo(x, y);
                first = false;
            } else {
                path.lineTo(x, y);
            }
        }

        painter.setPen(QPen(light ? QColor(2, 132, 199, 55) : QColor(56, 189, 248, 65),
                            5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
        painter.setPen(QPen(light ? QColor(3, 105, 161) : QColor(125, 211, 252),
                            2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
    }
}

} // namespace mm
