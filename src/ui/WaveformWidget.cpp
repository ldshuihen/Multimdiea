#include "WaveformWidget.hpp"
#include "ThemePalette.hpp"
#include "core/TimelineOps.hpp"

#include <QAction>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace mm {

WaveformWidget::WaveformWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(88);
    setMouseTracking(true);
    setToolTip(QStringLiteral(
        "声波时间轴：左键拖拽框选区间 | 顶部小地图条缩放/平移可视窗口 | Ctrl+滚轮（或标尺区滚轮）缩放时间轴"));
}

void WaveformWidget::clear() {
    m_hasMedia = false;
    m_hasAudio = false;
    m_extracting = false;
    m_durationSec = 0.0;
    m_playheadSec = 0.0;
    m_clip = {};
    m_markers.clear();
    m_preDragMarkers.clear();
    m_selectedMarkerId.clear();
    m_dragMarkerIndex = -1;
    m_subtitles.clear();
    m_zoom = 1.0;
    m_viewStartSec = 0.0;
    m_peaks.clear();
    m_statusText.clear();
    m_cacheDirty = true;
    emit markersChanged(m_markers);
    emit zoomChanged(m_zoom);
    update();
}

void WaveformWidget::configureMedia(double durationSec, bool hasAudio, int channels, int peaksPerSecond) {
    m_hasMedia = true;
    m_hasAudio = hasAudio;
    m_channels = std::clamp(channels, 1, 2);
    m_durationSec = std::max(0.0, durationSec);
    m_peaksPerSec = std::max(1, peaksPerSecond);
    m_playheadSec = 0.0;
    m_clip = {};
    m_markers.clear();
    m_preDragMarkers.clear();
    m_selectedMarkerId.clear();
    m_dragMarkerIndex = -1;
    m_subtitles.clear();
    m_zoom = 1.0;
    m_viewStartSec = 0.0;
    m_peaks.clear();
    m_extracting = hasAudio;
    m_statusText = hasAudio ? QStringLiteral("正在提取声波...") : QStringLiteral("当前视频无音轨");
    m_cacheDirty = true;
    emit zoomChanged(m_zoom);
    emit clipRegionChanged(m_clip);
    emit markersChanged(m_markers);
    update();
}

void WaveformWidget::setFullWaveform(int channels, const std::vector<PeakSample>& samples) {
    m_channels = std::clamp(channels, 1, 2);
    m_peaks = samples;
    m_extracting = false;
    m_statusText.clear();
    if (m_durationSec <= 0.0 && !m_peaks.empty()) {
        m_durationSec = static_cast<double>(m_peaks.size()) / static_cast<double>(m_peaksPerSec);
    }
    m_cacheDirty = true;
    update();
}

void WaveformWidget::appendPeakChunk(int channels, int offset, const std::vector<PeakSample>& chunk) {
    if (chunk.empty()) {
        return;
    }
    m_channels = std::clamp(channels, 1, 2);
    const std::size_t needed = static_cast<std::size_t>(std::max(0, offset)) + chunk.size();
    if (m_peaks.size() < needed) {
        m_peaks.resize(needed);
    }
    std::copy(chunk.begin(), chunk.end(), m_peaks.begin() + std::max(0, offset));
    m_cacheDirty = true;
    update();
}

void WaveformWidget::markExtractionFinished(bool success, const QString& errorMsg) {
    m_extracting = false;
    if (!success && m_peaks.empty()) {
        m_statusText = errorMsg.isEmpty() ? QStringLiteral("声波提取失败") : errorMsg;
    } else {
        m_statusText.clear();
    }
    if (m_durationSec <= 0.0 && !m_peaks.empty()) {
        m_durationSec = static_cast<double>(m_peaks.size()) / static_cast<double>(m_peaksPerSec);
    }
    m_cacheDirty = true;
    update();
}

void WaveformWidget::setStereoMode(bool enabled) {
    if (m_stereoMode != enabled) {
        m_stereoMode = enabled;
        m_cacheDirty = true;
        update();
    }
}

void WaveformWidget::setZeroCrossingSnap(bool enabled) {
    m_zeroCrossingSnap = enabled;
}

void WaveformWidget::setReferenceWaveform(const QString& label, double durationSec, const std::vector<PeakSample>& samples) {
    m_refLabel = label;
    m_refDurationSec = std::max(0.0, durationSec);
    m_refPeaks = samples;
    m_cacheDirty = true;
    update();
}

void WaveformWidget::clearReferenceWaveform() {
    m_refLabel.clear();
    m_refDurationSec = 0.0;
    m_refPeaks.clear();
    m_cacheDirty = true;
    update();
}

void WaveformWidget::setSegmentMarkers(const std::vector<SegmentMarker>& markers) {
    const bool laneVisibilityChanged = (m_markers.empty() != markers.empty());
    m_markers = markers;
    const bool stillExists = !m_selectedMarkerId.isEmpty() &&
                             std::any_of(m_markers.begin(), m_markers.end(), [&](const SegmentMarker& m) {
                                 return m.id == m_selectedMarkerId;
                             });
    if (!stillExists) {
        m_selectedMarkerId.clear();
    }
    if (laneVisibilityChanged) {
        m_cacheDirty = true;
    }
    emit markersChanged(m_markers);
    update();
}

void WaveformWidget::setSelectedMarkerId(const QString& id) {
    if (m_selectedMarkerId != id) {
        m_selectedMarkerId = id;
        update();
    }
}

void WaveformWidget::addCurrentClipAsMarker() {
    if (!m_clip.enabled || m_clip.endSec <= m_clip.startSec + 0.05) {
        return;
    }
    const bool wasEmpty = m_markers.empty();
    SegmentMarker seg;
    seg.label = QStringLiteral("分段 %1").arg(m_markers.size() + 1);
    seg.startSec = m_clip.startSec;
    seg.endSec = m_clip.endSec;
    m_selectedMarkerId = seg.id;
    m_markers.push_back(std::move(seg));
    if (wasEmpty) {
        m_cacheDirty = true;
    }
    emit markersChanged(m_markers);
    emit markerSelected(m_selectedMarkerId);
    update();
}

void WaveformWidget::clearSegmentMarkers() {
    if (!m_markers.empty() || !m_selectedMarkerId.isEmpty()) {
        const bool wasNonEmpty = !m_markers.empty();
        m_markers.clear();
        m_selectedMarkerId.clear();
        if (wasNonEmpty) {
            m_cacheDirty = true;
        }
        emit markersChanged(m_markers);
        update();
    }
}

void WaveformWidget::setSubtitles(const std::vector<SubtitleSegment>& subtitles) {
    const bool laneVisibilityChanged = (m_subtitles.empty() != subtitles.empty());
    m_subtitles = subtitles;
    if (laneVisibilityChanged) {
        m_cacheDirty = true;
    }
    update();
}

void WaveformWidget::clearSubtitles() {
    if (m_subtitles.empty()) {
        return;
    }
    m_subtitles.clear();
    m_cacheDirty = true;
    update();
}

void WaveformWidget::setPlayheadSec(double seconds) {
    m_playheadSec = std::clamp(seconds, 0.0, effectiveDurationSec());
    if (m_zoom > 1.0 && m_dragMode == DragMode::None) {
        ensurePlayheadVisible();
    }
    update();
}

void WaveformWidget::setClipRegion(const ClipRegion& region) {
    m_clip = region;
    const double dur = effectiveDurationSec();
    if (dur > 0.0) {
        m_clip.startSec = std::clamp(m_clip.startSec, 0.0, dur);
        m_clip.endSec = std::clamp(m_clip.endSec, 0.0, dur);
        if (m_clip.endSec < m_clip.startSec) {
            std::swap(m_clip.startSec, m_clip.endSec);
        }
    }
    update();
}

void WaveformWidget::setZoomFactor(double zoom) {
    const double anchor = (m_playheadSec >= m_viewStartSec && m_playheadSec <= m_viewStartSec + viewDurationSec())
        ? timeToX(m_playheadSec)
        : static_cast<qreal>(width()) * 0.5;
    zoomAtPixel(anchor, zoom);
}

double WaveformWidget::maxZoomFactor() const {
    return timeline::computeWaveformMaxZoom(effectiveDurationSec());
}

void WaveformWidget::zoomIn() { setZoomFactor(m_zoom * 1.45); }
void WaveformWidget::zoomOut() { setZoomFactor(m_zoom / 1.45); }
void WaveformWidget::resetZoom() { setZoomFactor(1.0); }

void WaveformWidget::zoomToRange(double startSec, double endSec) {
    const double dur = effectiveDurationSec();
    if (!m_hasMedia || dur <= 0.0) {
        return;
    }
    double s = std::clamp(std::min(startSec, endSec), 0.0, dur);
    double e = std::clamp(std::max(startSec, endSec), 0.0, dur);
    if (e - s < 0.05) {
        const double center = (s + e) * 0.5;
        const double half = std::min(dur * 0.5, 1.5);
        s = std::max(0.0, center - half);
        e = std::min(dur, center + half);
    }
    const double rawSpan = std::max(0.15, e - s);
    const double paddedSpan = std::min(dur, rawSpan * 1.25);
    const double center = 0.5 * (s + e);
    const double targetZoom = std::clamp(dur / paddedSpan, 1.0, maxZoomFactor());
    m_zoom = targetZoom;
    m_viewStartSec = center - viewDurationSec() * 0.5;
    clampViewStart();
    m_cacheDirty = true;
    emit zoomChanged(m_zoom);
    update();
}

double WaveformWidget::effectiveDurationSec() const {
    if (m_durationSec > 0.0) return m_durationSec;
    if (!m_peaks.empty()) return static_cast<double>(m_peaks.size()) / static_cast<double>(m_peaksPerSec);
    return 1.0;
}

double WaveformWidget::viewDurationSec() const {
    return effectiveDurationSec() / std::max(1.0, m_zoom);
}

double WaveformWidget::xToTime(qreal x) const {
    const int w = std::max(1, width());
    const qreal frac = std::clamp(x / static_cast<qreal>(w), 0.0, 1.0);
    return std::clamp(m_viewStartSec + frac * viewDurationSec(), 0.0, effectiveDurationSec());
}

qreal WaveformWidget::timeToX(double sec) const {
    const double vd = viewDurationSec();
    if (vd <= 0.0) return 0.0;
    return ((sec - m_viewStartSec) / vd) * static_cast<qreal>(width());
}

qreal WaveformWidget::minimapTimeToX(double sec) const {
    const double dur = effectiveDurationSec();
    if (dur <= 0.0) return 0.0;
    return (sec / dur) * static_cast<qreal>(width());
}

double WaveformWidget::minimapXToTime(qreal x) const {
    const int w = std::max(1, width());
    const qreal frac = std::clamp(x / static_cast<qreal>(w), 0.0, 1.0);
    return frac * effectiveDurationSec();
}

double WaveformWidget::snapToLowEnergy(double timeSec) const {
    if (!m_zeroCrossingSnap || m_peaks.empty()) {
        return timeSec;
    }
    const int centerIdx = static_cast<int>(timeSec * m_peaksPerSec);
    const int radius = std::max(2, m_peaksPerSec / 20); // +-50ms
    const int i0 = std::clamp(centerIdx - radius, 0, static_cast<int>(m_peaks.size()) - 1);
    const int i1 = std::clamp(centerIdx + radius, 0, static_cast<int>(m_peaks.size()) - 1);

    int bestIdx = centerIdx;
    float minEnergy = 10.0f;
    for (int i = i0; i <= i1; ++i) {
        const float e = m_peaks[static_cast<std::size_t>(i)].combinedRms();
        if (e < minEnergy) {
            minEnergy = e;
            bestIdx = i;
        }
    }
    return static_cast<double>(bestIdx) / static_cast<double>(m_peaksPerSec);
}

void WaveformWidget::clampViewStart() {
    const double maxStart = std::max(0.0, effectiveDurationSec() - viewDurationSec());
    m_viewStartSec = std::clamp(m_viewStartSec, 0.0, maxStart);
}

void WaveformWidget::ensurePlayheadVisible() {
    const double vd = viewDurationSec();
    if (m_playheadSec < m_viewStartSec) {
        m_viewStartSec = m_playheadSec;
        clampViewStart();
        m_cacheDirty = true;
    } else if (m_playheadSec > m_viewStartSec + vd) {
        m_viewStartSec = m_playheadSec - vd * 0.85;
        clampViewStart();
        m_cacheDirty = true;
    }
}

void WaveformWidget::zoomAtPixel(qreal anchorX, double newZoom) {
    const double clampedZoom = std::clamp(newZoom, 1.0, maxZoomFactor());
    if (std::abs(clampedZoom - m_zoom) < 1e-4) {
        return;
    }
    const double anchorTime = xToTime(anchorX);
    const qreal frac = std::clamp(anchorX / static_cast<qreal>(std::max(1, width())), 0.0, 1.0);
    m_zoom = clampedZoom;
    m_viewStartSec = anchorTime - frac * viewDurationSec();
    clampViewStart();
    m_cacheDirty = true;
    emit zoomChanged(m_zoom);
    update();
}

double WaveformWidget::chooseTickInterval(double visibleSec, int pixelWidth) {
    return timeline::chooseTimelineTickInterval(visibleSec, pixelWidth);
}

void WaveformWidget::rebuildStaticCache() {
    const int w = std::max(1, width());
    const int h = std::max(1, height());
    const qreal dpr = devicePixelRatioF();
    const bool light = mm::theme::isLight();

    m_cachedBackground = QPixmap(static_cast<int>(w * dpr), static_cast<int>(h * dpr));
    m_cachedBackground.setDevicePixelRatio(dpr);
    m_cachedBackground.fill(light ? QColor(250, 252, 255) : QColor(11, 14, 20));

    QPainter p(&m_cachedBackground);
    p.setRenderHint(QPainter::Antialiasing, false);

    // 1. Minimap background & full overview waveform
    p.fillRect(QRect(0, 0, w, kMinimapH), light ? QColor(237, 242, 249) : QColor(9, 12, 17));
    p.setPen(light ? QColor(208, 218, 231) : QColor(30, 38, 52));
    p.drawLine(0, kMinimapH - 1, w, kMinimapH - 1);

    if (m_hasAudio && !m_peaks.empty()) {
        const qreal miniMid = kMinimapH * 0.5;
        const qreal miniAmp = (kMinimapH - 4) * 0.5;
        const int totalPeaks = static_cast<int>(m_peaks.size());
        p.setPen(light ? QColor(2, 132, 199, 155) : QColor(56, 139, 189, 170));

        for (int px = 0; px < w; ++px) {
            const int i0 = static_cast<int>((static_cast<double>(px) / w) * totalPeaks);
            const int i1 = std::max(i0 + 1, static_cast<int>((static_cast<double>(px + 1) / w) * totalPeaks));
            float mn = 0.0f;
            float mx = 0.0f;
            for (int k = i0; k < std::min(i1, totalPeaks); ++k) {
                mn = std::min(mn, m_peaks[static_cast<std::size_t>(k)].combinedMin());
                mx = std::max(mx, m_peaks[static_cast<std::size_t>(k)].combinedMax());
            }
            const int yTop = static_cast<int>(miniMid - mx * miniAmp);
            const int yBot = static_cast<int>(miniMid - mn * miniAmp);
            p.drawLine(px, yTop, px, std::max(yTop, yBot));
        }
    }

    // 2. Time ruler
    p.fillRect(QRect(0, kMinimapH, w, kRulerH), light ? QColor(244, 247, 252) : QColor(17, 22, 32));
    p.setPen(light ? QColor(213, 222, 233) : QColor(34, 42, 58));
    p.drawLine(0, kTopHeadersH - 1, w, kTopHeadersH - 1);

    if (m_hasMedia) {
        const double vd = viewDurationSec();
        const double tickStep = chooseTickInterval(vd, w);
        const double firstTick = std::floor(m_viewStartSec / tickStep) * tickStep;

        QFont tickFont = p.font();
        tickFont.setPointSize(8);
        p.setFont(tickFont);

        for (double t = firstTick; t <= m_viewStartSec + vd + tickStep * 0.5; t += tickStep) {
            if (t < m_viewStartSec - tickStep * 0.1) continue;
            const int x = static_cast<int>(std::llround(timeToX(t)));
            if (x < 0 || x > w) continue;
            p.setPen(light ? QColor(148, 163, 184) : QColor(70, 82, 102));
            p.drawLine(x, kTopHeadersH - 6, x, kTopHeadersH - 1);
            p.setPen(light ? QColor(231, 237, 245) : QColor(28, 34, 46));
            p.drawLine(x, kTopHeadersH, x, h);

            p.setPen(light ? QColor(71, 85, 105) : QColor(148, 163, 184));
            QString label;
            if (tickStep < 1.0) {
                label = (effectiveDurationSec() >= 3600.0) ? formatTimeMs(t) : formatTimeMs(t).mid(3);
            } else {
                label = formatTimeShort(t);
            }
            p.drawText(x + 4, kMinimapH + 14, label);
        }
    }

    // 2.5 Optional Subtitle Track lane & Segment Track lane
    const int bodyTop = timelineBodyTop();
    if (!m_subtitles.empty()) {
        p.fillRect(QRect(0, kTopHeadersH, w, kSubtitleLaneH), light ? QColor(245, 243, 255) : QColor(14, 18, 28));
        p.setPen(light ? QColor(221, 214, 254) : QColor(36, 45, 64));
        p.drawLine(0, segmentLaneTop() - 1, w, segmentLaneTop() - 1);
    }
    if (!m_markers.empty()) {
        p.fillRect(QRect(0, segmentLaneTop(), w, kSegmentLaneH), light ? QColor(240, 253, 250) : QColor(12, 16, 25));
        p.setPen(light ? QColor(204, 251, 241) : QColor(36, 45, 64));
        p.drawLine(0, bodyTop - 1, w, bodyTop - 1);
    }

    // 3. Main waveform lanes (Primary + optional Reference comparison lane)
    const bool hasRef = !m_refPeaks.empty();
    const int bodyH = std::max(1, h - bodyTop);
    const int primaryH = hasRef ? static_cast<int>(bodyH * 0.64) : bodyH;
    const int refTop = bodyTop + primaryH;
    const int refH = bodyH - primaryH;

    auto drawWaveformBand = [&](int topY, int bandH,
                                const std::vector<PeakSample>& data,
                                double dataDur,
                                const QColor& peakCol,
                                const QColor& rmsCol,
                                bool splitStereo) {
        const int totalPeaks = static_cast<int>(data.size());
        const double dur = (dataDur > 0.0) ? dataDur : effectiveDurationSec();
        const double vd = viewDurationSec();

        if (splitStereo) {
            const int halfH = std::max(1, bandH / 2);
            const qreal midL = topY + halfH * 0.5;
            const qreal midR = topY + halfH + halfH * 0.5;
            const qreal amp = std::max(4.0, (halfH - 8) * 0.5);

            p.setPen(light ? QColor(235, 241, 248) : QColor(24, 31, 44));
            p.drawLine(0, static_cast<int>(midL - amp * 0.5), w, static_cast<int>(midL - amp * 0.5));
            p.drawLine(0, static_cast<int>(midL + amp * 0.5), w, static_cast<int>(midL + amp * 0.5));
            p.drawLine(0, static_cast<int>(midR - amp * 0.5), w, static_cast<int>(midR - amp * 0.5));
            p.drawLine(0, static_cast<int>(midR + amp * 0.5), w, static_cast<int>(midR + amp * 0.5));
            p.setPen(light ? QColor(215, 224, 236) : QColor(36, 46, 64));
            p.drawLine(0, static_cast<int>(midL), w, static_cast<int>(midL));
            p.drawLine(0, static_cast<int>(midR), w, static_cast<int>(midR));
            p.setPen(light ? QColor(203, 213, 225) : QColor(42, 52, 72));
            p.drawLine(0, topY + halfH, w, topY + halfH);

            if (!data.empty()) {
                for (int px = 0; px < w; ++px) {
                    const double t0 = m_viewStartSec + (static_cast<double>(px) / w) * vd;
                    const double t1 = m_viewStartSec + (static_cast<double>(px + 1) / w) * vd;
                    if (t0 > dur) break;

                    const int i0 = std::clamp(static_cast<int>(t0 * m_peaksPerSec), 0, totalPeaks - 1);
                    const int i1 = std::clamp(static_cast<int>(std::ceil(t1 * m_peaksPerSec)), i0 + 1, totalPeaks);

                    float mnL = 0.0f, mxL = 0.0f, rmsL = 0.0f;
                    float mnR = 0.0f, mxR = 0.0f, rmsR = 0.0f;
                    for (int k = i0; k < i1; ++k) {
                        const auto& pk = data[static_cast<std::size_t>(k)];
                        mnL = std::min(mnL, pk.minL); mxL = std::max(mxL, pk.maxL); rmsL = std::max(rmsL, pk.rmsL);
                        mnR = std::min(mnR, pk.minR); mxR = std::max(mxR, pk.maxR); rmsR = std::max(rmsR, pk.rmsR);
                    }

                    p.setPen(peakCol);
                    p.drawLine(px, static_cast<int>(midL - mxL * amp), px, static_cast<int>(midL - mnL * amp));
                    p.drawLine(px, static_cast<int>(midR - mxR * amp), px, static_cast<int>(midR - mnR * amp));

                    p.setPen(rmsCol);
                    p.drawLine(px, static_cast<int>(midL - rmsL * amp), px, static_cast<int>(midL + rmsL * amp));
                    p.drawLine(px, static_cast<int>(midR - rmsR * amp), px, static_cast<int>(midR + rmsR * amp));
                }
            }

            QFont chFont = p.font();
            chFont.setPointSize(8);
            chFont.setBold(true);
            p.setFont(chFont);
            auto drawChBadge = [&](int bx, int by, const QString& ch) {
                const QRect badgeRect(bx, by, 16, 15);
                p.fillRect(badgeRect, light ? QColor(255, 255, 255, 230) : QColor(20, 27, 40, 220));
                p.setPen(light ? QColor(186, 200, 218) : QColor(46, 58, 80));
                p.drawRect(badgeRect);
                p.setPen(light ? QColor(51, 65, 85) : QColor(148, 163, 184));
                p.drawText(badgeRect, Qt::AlignCenter, ch);
            };
            drawChBadge(6, topY + 4, QStringLiteral("L"));
            drawChBadge(6, topY + halfH + 4, QStringLiteral("R"));
        } else {
            const qreal midY = topY + bandH * 0.5;
            const qreal amp = std::max(4.0, (bandH - 12) * 0.5);
            p.setPen(light ? QColor(215, 224, 236) : QColor(34, 42, 56));
            p.drawLine(0, static_cast<int>(midY), w, static_cast<int>(midY));

            if (!data.empty()) {
                for (int px = 0; px < w; ++px) {
                    const double t0 = m_viewStartSec + (static_cast<double>(px) / w) * vd;
                    const double t1 = m_viewStartSec + (static_cast<double>(px + 1) / w) * vd;
                    if (t0 > dur) break;

                    const int i0 = std::clamp(static_cast<int>(t0 * m_peaksPerSec), 0, totalPeaks - 1);
                    const int i1 = std::clamp(static_cast<int>(std::ceil(t1 * m_peaksPerSec)), i0 + 1, totalPeaks);

                    float mn = 0.0f, mx = 0.0f, maxRms = 0.0f;
                    for (int k = i0; k < i1; ++k) {
                        const auto& pk = data[static_cast<std::size_t>(k)];
                        mn = std::min(mn, pk.combinedMin());
                        mx = std::max(mx, pk.combinedMax());
                        maxRms = std::max(maxRms, pk.combinedRms());
                    }
                    p.setPen(peakCol);
                    p.drawLine(px, static_cast<int>(midY - mx * amp), px, static_cast<int>(midY - mn * amp));
                    p.setPen(rmsCol);
                    p.drawLine(px, static_cast<int>(midY - maxRms * amp), px, static_cast<int>(midY + maxRms * amp));
                }
            }
        }
    };

    if (m_hasAudio) {
        const bool useStereo = m_stereoMode && (m_channels == 2);
        drawWaveformBand(bodyTop, primaryH, m_peaks, m_durationSec,
                         light ? QColor(2, 132, 199) : QColor(14, 116, 168),
                         light ? QColor(56, 189, 248) : QColor(56, 189, 248),
                         useStereo);
    } else {
        p.setPen(light ? QColor(213, 222, 233) : QColor(34, 42, 56));
        p.drawLine(0, bodyTop + primaryH / 2, w, bodyTop + primaryH / 2);
    }

    if (hasRef) {
        p.fillRect(QRect(0, refTop, w, refH), light ? QColor(240, 253, 250) : QColor(14, 21, 28));
        p.setPen(light ? QColor(153, 246, 228) : QColor(52, 65, 84));
        p.drawLine(0, refTop, w, refTop);
        drawWaveformBand(refTop, refH, m_refPeaks, m_refDurationSec,
                         QColor(13, 148, 136), QColor(45, 212, 191), false);
        QFont f = p.font();
        f.setPointSize(8);
        p.setFont(f);
        p.setPen(light ? QColor(15, 118, 110) : QColor(94, 234, 212, 210));
        p.drawText(8, refTop + 14, QStringLiteral("对比/配音音轨: %1").arg(m_refLabel));
    }

    m_cacheDirty = false;
}

void WaveformWidget::refreshTheme() {
    m_cacheDirty = true;
    update();
}

void WaveformWidget::paintEvent(QPaintEvent* /*event*/) {
    if (m_cacheDirty || m_cachedBackground.isNull()) {
        rebuildStaticCache();
    }

    QPainter p(this);
    p.drawPixmap(0, 0, m_cachedBackground);

    const int w = width();
    const int h = height();
    const bool light = mm::theme::isLight();

    // Zoom viewport indicator in Minimap
    if (m_hasMedia) {
        const qreal x0 = minimapTimeToX(m_viewStartSec);
        const qreal x1 = minimapTimeToX(m_viewStartSec + viewDurationSec());
        const qreal boxW = std::max(6.0, x1 - x0);
        p.fillRect(QRectF(x0, 1, boxW, kMinimapH - 3),
                   light ? QColor(14, 165, 233, 42) : QColor(56, 189, 248, 45));
        p.setPen(light ? QColor(2, 132, 199, 210) : QColor(56, 189, 248, 200));
        p.drawRect(QRectF(x0, 1, boxW, kMinimapH - 3));
        // Edge handles on minimap box
        p.fillRect(QRectF(x0, 1, 3.0, kMinimapH - 2), light ? QColor(2, 132, 199) : QColor(125, 211, 252));
        p.fillRect(QRectF(x0 + boxW - 3.0, 1, 3.0, kMinimapH - 2), light ? QColor(2, 132, 199) : QColor(125, 211, 252));
    }

    const int bodyTop = timelineBodyTop();

    if (!m_hasMedia) {
        p.setPen(light ? QColor(100, 116, 139) : QColor(115, 128, 148));
        p.drawText(QRect(0, bodyTop, w, h - bodyTop), Qt::AlignCenter,
                   QStringLiteral("导入视频或音频文件后，此处将显示高精度双声道声波（支持缩放、定位、字幕联动与多段去静音）"));
        return;
    }

    if (!m_statusText.isEmpty()) {
        p.setPen(light ? QColor(71, 85, 105) : QColor(148, 163, 184));
        if (!m_hasAudio) {
            p.drawText(QRect(0, bodyTop, w, h - bodyTop), Qt::AlignCenter, m_statusText);
        } else {
            p.drawText(QRect(12, bodyTop + 8, 220, 24), Qt::AlignLeft | Qt::AlignVCenter, m_statusText);
        }
    }

    // Synchronized Subtitle Lane Blocks
    if (!m_subtitles.empty()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        QFont subFont = p.font();
        subFont.setPointSize(8);
        p.setFont(subFont);
        for (const auto& sub : m_subtitles) {
            const qreal sx = timeToX(sub.startSec);
            const qreal ex = timeToX(sub.endSec);
            if (ex < 0.0 || sx > w) continue;
            const qreal left = std::max<qreal>(0.0, sx);
            const qreal right = std::min<qreal>(w, ex);
            const qreal blockW = std::max<qreal>(4.0, right - left);
            const bool active = (m_playheadSec >= sub.startSec && m_playheadSec <= sub.endSec);
            const QRectF subRect(left, kTopHeadersH + 2.5, blockW, kSubtitleLaneH - 5.0);
            if (light) {
                p.setBrush(active ? QColor(109, 40, 217, 225) : QColor(221, 214, 254, 190));
                p.setPen(QPen(active ? QColor(76, 29, 149) : QColor(139, 92, 246, 180), 1.0));
            } else {
                p.setBrush(active ? QColor(79, 70, 229, 210) : QColor(30, 58, 138, 115));
                p.setPen(QPen(active ? QColor(165, 180, 252) : QColor(59, 130, 246, 150), 1.0));
            }
            p.drawRoundedRect(subRect, 4.0, 4.0);
            if (blockW > 20.0) {
                const QString cleanText = sub.text.simplified();
                const QString elided = p.fontMetrics().elidedText(cleanText, Qt::ElideRight,
                                                                  static_cast<int>(blockW) - 10);
                p.setPen(active ? QColor(255, 255, 255)
                                : (light ? QColor(76, 29, 149) : QColor(219, 234, 254)));
                p.drawText(subRect.adjusted(6.0, 0.0, -5.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft, elided);
            }
        }
        p.restore();
    }

    // Excluded / Deleted timeline gap shading when timeline segments are defined
    if (!m_markers.empty()) {
        std::vector<std::pair<double, double>> kept;
        kept.reserve(m_markers.size());
        for (const auto& s : m_markers) {
            if (s.endSec > s.startSec) {
                kept.emplace_back(std::max(0.0, s.startSec), std::min(effectiveDurationSec(), s.endSec));
            }
        }
        std::sort(kept.begin(), kept.end());
        auto paintGap = [&](double gStart, double gEnd) {
            if (gEnd <= gStart + 0.01) return;
            const qreal gx0 = std::max<qreal>(0.0, timeToX(gStart));
            const qreal gx1 = std::min<qreal>(w, timeToX(gEnd));
            if (gx1 <= gx0) return;
            const QRectF gr(gx0, bodyTop, gx1 - gx0, h - bodyTop);
            p.fillRect(gr, light ? QColor(203, 213, 225, 115) : QColor(8, 12, 20, 145));
            p.fillRect(gr, QBrush(light ? QColor(100, 116, 139, 45) : QColor(148, 163, 184, 38), Qt::BDiagPattern));
        };
        double cursor = 0.0;
        for (const auto& [ks, ke] : kept) {
            if (ks > cursor) {
                paintGap(cursor, ks);
            }
            cursor = std::max(cursor, ke);
        }
        if (cursor < effectiveDurationSec()) {
            paintGap(cursor, effectiveDurationSec());
        }
    }

    // Multi-segment timeline clips (both interactive clip lane + waveform overlays)
    if (!m_markers.empty()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        static const QColor kLaneFills[] = {
            QColor(13, 148, 136, 175), // teal
            QColor(2, 132, 199, 175),  // sky
            QColor(124, 58, 237, 175), // violet
            QColor(79, 70, 229, 175)   // indigo
        };
        const int segLaneY = segmentLaneTop();
        for (std::size_t idx = 0; idx < m_markers.size(); ++idx) {
            const auto& seg = m_markers[idx];
            const qreal sx = timeToX(seg.startSec);
            const qreal ex = timeToX(seg.endSec);
            if (ex < 0.0 || sx > w) continue;
            const qreal left = std::max<qreal>(0.0, sx);
            const qreal right = std::min<qreal>(w, ex);
            const qreal spanW = std::max<qreal>(4.0, right - left);
            const bool isSel = (!m_selectedMarkerId.isEmpty() && seg.id == m_selectedMarkerId);
            const QColor baseFill = seg.muted
                                        ? QColor(51, 65, 85, 165)
                                        : kLaneFills[idx % 4];

            // Waveform body tint + cut seam dividers
            p.fillRect(QRectF(left, bodyTop, std::max(1.0, right - left), h - bodyTop),
                       seg.muted ? QColor(30, 41, 59, 95)
                                 : (isSel ? QColor(56, 189, 248, 44) : QColor(20, 184, 166, 22)));
            p.setPen(QPen(isSel ? QColor(56, 189, 248, 235)
                                : (seg.muted ? QColor(100, 116, 139, 170) : QColor(45, 212, 191, 160)),
                          isSel ? 2.0 : 1.0,
                          isSel ? Qt::SolidLine : Qt::DashLine));
            if (sx >= 0 && sx <= w) p.drawLine(QPointF(sx, bodyTop), QPointF(sx, h));
            if (ex >= 0 && ex <= w) p.drawLine(QPointF(ex, bodyTop), QPointF(ex, h));

            // Clickable DAW Clip Capsule in Segment Track Lane
            const QRectF laneRect(left + 0.5, segLaneY + 2.5, std::max(3.0, spanW - 1.0), kSegmentLaneH - 5.0);
            p.setBrush(baseFill);
            p.setPen(QPen(isSel ? QColor(224, 242, 254) : QColor(148, 163, 184, 140), isSel ? 1.8 : 1.0));
            p.drawRoundedRect(laneRect, 4.0, 4.0);

            if (spanW > 28.0) {
                QFont f = p.font();
                f.setPointSize(8);
                f.setBold(isSel);
                p.setFont(f);
                const QString muteTag = seg.muted ? QStringLiteral("[静音] ") : QString();
                const QString cap = QStringLiteral("%1#%2 %3 (%4s)")
                                        .arg(muteTag)
                                        .arg(idx + 1)
                                        .arg(seg.label.isEmpty() ? QStringLiteral("片段") : seg.label)
                                        .arg(std::max(0.0, seg.endSec - seg.startSec), 0, 'f', 1);
                p.setPen(seg.muted ? QColor(203, 213, 225) : QColor(248, 250, 252));
                const QString elidedCap = p.fontMetrics().elidedText(cap, Qt::ElideRight,
                                                                     static_cast<int>(laneRect.width()) - 8);
                p.drawText(laneRect.adjusted(4, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, elidedCap);
            }
        }
        p.restore();
    }

    // Active A-B Clip Selection Overlay
    if (m_clip.enabled && m_clip.endSec > m_clip.startSec) {
        const qreal sx = timeToX(m_clip.startSec);
        const qreal ex = timeToX(m_clip.endSec);
        const qreal visLeft = std::max<qreal>(0.0, sx);
        const qreal visRight = std::min<qreal>(w, ex);

        if (visRight > visLeft) {
            p.fillRect(QRectF(visLeft, bodyTop, visRight - visLeft, h - bodyTop),
                       QColor(245, 158, 11, 55));
        }

        auto drawEdgeHandle = [&](qreal edgeX, bool isStart) {
            if (edgeX < -4.0 || edgeX > w + 4.0) return;
            p.setPen(QPen(QColor(251, 191, 36), 2.0));
            p.drawLine(QPointF(edgeX, bodyTop), QPointF(edgeX, h));
            p.setBrush(QColor(251, 191, 36));
            p.setPen(Qt::NoPen);
            const qreal tabX = isStart ? edgeX : edgeX - 8.0;
            p.drawRect(QRectF(tabX, bodyTop, 8.0, 14.0));
        };
        drawEdgeHandle(sx, true);
        drawEdgeHandle(ex, false);
    }

    // Playhead Cursor
    const qreal playX = timeToX(m_playheadSec);
    if (playX >= 0.0 && playX <= w) {
        p.setPen(QPen(QColor(244, 63, 94, 55), 5.0));
        p.drawLine(QPointF(playX, kMinimapH), QPointF(playX, h));
        p.setPen(QPen(QColor(251, 113, 133), 2.0));
        p.drawLine(QPointF(playX, kMinimapH), QPointF(playX, h));

        QPainterPath tri;
        tri.moveTo(playX - 6.0, kMinimapH);
        tri.lineTo(playX + 6.0, kMinimapH);
        tri.lineTo(playX, kMinimapH + 8.0);
        tri.closeSubpath();
        p.setBrush(QColor(244, 63, 94));
        p.setPen(Qt::NoPen);
        p.drawPath(tri);
    }

    const qreal miniPlayX = minimapTimeToX(m_playheadSec);
    p.setPen(QPen(QColor(244, 63, 94, 210), 1.5));
    p.drawLine(QPointF(miniPlayX, 0), QPointF(miniPlayX, kMinimapH));

    // Hover timestamp + dB tooltip HUD
    if (m_hoverPos.x() >= 0.0 && m_hoverPos.y() > kMinimapH && m_hoverPos.x() <= w) {
        const double hoverSec = xToTime(m_hoverPos.x());
        QString tip = formatTimeMs(hoverSec);
        if (m_hasAudio && !m_peaks.empty()) {
            const std::size_t idx = std::min<std::size_t>(
                m_peaks.size() - 1,
                static_cast<std::size_t>(std::max(0.0, hoverSec * m_peaksPerSec)));
            const float peakAmp = std::max(std::abs(m_peaks[idx].combinedMin()),
                                           std::abs(m_peaks[idx].combinedMax()));
            const float db = (peakAmp > 1e-4f) ? 20.0f * std::log10(peakAmp) : -80.0f;
            tip += QStringLiteral("  %1 dB").arg(db, 0, 'f', 1);
        }

        if (!m_subtitles.empty() && m_hoverPos.y() >= kTopHeadersH && m_hoverPos.y() < bodyTop) {
            for (const auto& sub : m_subtitles) {
                if (hoverSec >= sub.startSec && hoverSec <= sub.endSec) {
                    tip += QStringLiteral("  |  ") + sub.text.simplified();
                    break;
                }
            }
        }

        QFont f = p.font();
        f.setPointSize(8);
        p.setFont(f);
        const int boxW = std::clamp(p.fontMetrics().horizontalAdvance(tip) + 16, 145, 360);
        const int boxH = 18;
        const QString tipElided = p.fontMetrics().elidedText(tip, Qt::ElideRight, boxW - 10);
        const qreal bx = std::clamp(m_hoverPos.x() + 10.0, 4.0, static_cast<qreal>(std::max(4, w - boxW - 4)));
        const qreal by = bodyTop + 4.0;
        p.fillRect(QRectF(bx, by, boxW, boxH),
                   light ? QColor(255, 255, 255, 242) : QColor(15, 23, 42, 225));
        p.setPen(light ? QColor(148, 163, 184) : QColor(71, 85, 105));
        p.drawRect(QRectF(bx, by, boxW, boxH));
        p.setPen(light ? QColor(15, 23, 42) : QColor(226, 232, 240));
        p.drawText(QRectF(bx + 4, by, boxW - 8, boxH), Qt::AlignCenter, tipElided);
    }
}

void WaveformWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    m_cacheDirty = true;
}

void WaveformWidget::mousePressEvent(QMouseEvent* event) {
    if (!m_hasMedia) return;
    if (event->button() == Qt::RightButton) {
        const double clickSec = xToTime(event->position().x());
        int hitMarkerIdx = -1;
        for (int i = 0; i < static_cast<int>(m_markers.size()); ++i) {
            const auto& m = m_markers[static_cast<std::size_t>(i)];
            if (clickSec >= m.startSec && clickSec <= m.endSec) {
                hitMarkerIdx = i;
                if (m.id == m_selectedMarkerId) break;
            }
        }
        if (hitMarkerIdx >= 0) {
            m_selectedMarkerId = m_markers[static_cast<std::size_t>(hitMarkerIdx)].id;
            emit markerSelected(m_selectedMarkerId);
            update();
        }

        QMenu menu(this);
        if (m_hasAudio) {
            QAction* actSplit = menu.addAction(QStringLiteral("在此处分割时间轴 (%1)").arg(formatTimeShort(clickSec)));
            connect(actSplit, &QAction::triggered, this, [this, clickSec]() {
                emit splitRequestedAt(clickSec);
            });
        }
        const bool hasValidClip = m_clip.enabled && (m_clip.endSec > m_clip.startSec + 0.05);
        if (hasValidClip) {
            QAction* actSliceSel = menu.addAction(QStringLiteral("按选区切分为独立片段 (X)"));
            QAction* actCrop = menu.addAction(
                m_markers.size() >= 2 ? QStringLiteral("裁剪所在分段至选区 (C)")
                                      : QStringLiteral("裁剪：仅保留选中区间 (C)"));
            QAction* actDeleteSel = menu.addAction(QStringLiteral("删除选中区间并拼合 (Del)"));
            connect(actSliceSel, &QAction::triggered, this, &WaveformWidget::splitSelectionRequested);
            connect(actCrop, &QAction::triggered, this, &WaveformWidget::cropSelectionRequested);
            connect(actDeleteSel, &QAction::triggered, this, &WaveformWidget::deleteSelectionRequested);
            if (m_markers.size() >= 2) {
                QAction* actCropGlobal = menu.addAction(QStringLiteral("全局仅留选区 (舍弃其余各段)"));
                connect(actCropGlobal, &QAction::triggered, this, &WaveformWidget::cropGlobalSelectionRequested);
            }
            QAction* actSaveSeg = menu.addAction(QStringLiteral("将选区存为新分段"));
            connect(actSaveSeg, &QAction::triggered, this, &WaveformWidget::addCurrentClipAsMarker);
        }
        if (hitMarkerIdx >= 0) {
            menu.addSeparator();
            const SegmentMarker seg = m_markers[static_cast<std::size_t>(hitMarkerIdx)];
            QAction* actSelectClip = menu.addAction(QStringLiteral("框选并定位分段「%1」").arg(seg.label));
            QAction* actTrimStart = menu.addAction(QStringLiteral("将「%1」起点裁至此处 (%2) [").arg(seg.label, formatTimeShort(clickSec)));
            QAction* actTrimEnd = menu.addAction(QStringLiteral("将「%1」终点裁至此处 (%2) ]").arg(seg.label, formatTimeShort(clickSec)));
            actTrimStart->setEnabled(clickSec > seg.startSec + 0.05 && clickSec < seg.endSec - 0.05);
            actTrimEnd->setEnabled(clickSec < seg.endSec - 0.05 && clickSec > seg.startSec + 0.05);
            QAction* actDup = menu.addAction(QStringLiteral("复制一份分段「%1」(D)").arg(seg.label));
            QAction* actMute = menu.addAction(seg.muted ? QStringLiteral("取消分段静音「%1」(M)").arg(seg.label)
                                                        : QStringLiteral("静音此分段保留时长「%1」(M)").arg(seg.label));
            QAction* actExportOne = menu.addAction(QStringLiteral("单独导出分段「%1」...").arg(seg.label));
            QAction* actMoveUp = menu.addAction(QStringLiteral("提前此分段排序 (↑ 上移)"));
            QAction* actMoveDown = menu.addAction(QStringLiteral("延后此分段排序 (↓ 下移)"));
            QAction* actMergeNext = menu.addAction(QStringLiteral("与下一分段合并 (消融切缝 J)"));
            QAction* actDelMarker = menu.addAction(QStringLiteral("从时间轴删除分段「%1」").arg(seg.label));
            actMoveUp->setEnabled(hitMarkerIdx > 0);
            actMoveDown->setEnabled(hitMarkerIdx + 1 < static_cast<int>(m_markers.size()));
            const bool canMergeNext = (hitMarkerIdx + 1 < static_cast<int>(m_markers.size())) &&
                                      seg.muted == m_markers[static_cast<std::size_t>(hitMarkerIdx + 1)].muted &&
                                      std::abs(m_markers[static_cast<std::size_t>(hitMarkerIdx + 1)].startSec - seg.endSec) <= 0.05;
            actMergeNext->setEnabled(canMergeNext);
            connect(actSelectClip, &QAction::triggered, this, [this, seg]() {
                m_clip = {true, seg.startSec, seg.endSec};
                emit clipRegionChanged(m_clip);
                emit seekRequested(seg.startSec);
                update();
            });
            connect(actTrimStart, &QAction::triggered, this, [this, seg, clickSec]() {
                emit trimSegmentEdgeRequested(seg.id, true, clickSec);
            });
            connect(actTrimEnd, &QAction::triggered, this, [this, seg, clickSec]() {
                emit trimSegmentEdgeRequested(seg.id, false, clickSec);
            });
            connect(actDup, &QAction::triggered, this, [this, seg]() {
                emit duplicateMarkerRequested(seg.id);
            });
            connect(actMute, &QAction::triggered, this, [this, seg]() {
                emit toggleMuteMarkerRequested(seg.id);
            });
            connect(actExportOne, &QAction::triggered, this, [this, seg]() {
                emit exportSingleMarkerRequested(seg.id);
            });
            connect(actMoveUp, &QAction::triggered, this, [this, seg]() {
                emit moveMarkerRequested(seg.id, -1);
            });
            connect(actMoveDown, &QAction::triggered, this, [this, seg]() {
                emit moveMarkerRequested(seg.id, +1);
            });
            connect(actMergeNext, &QAction::triggered, this, [this, seg]() {
                emit mergeWithNextRequested(seg.id);
            });
            connect(actDelMarker, &QAction::triggered, this, [this, seg]() {
                emit deleteMarkerRequested(seg.id);
            });
        }
        if (m_markers.size() >= 2) {
            menu.addSeparator();
            QAction* actMergeTimeline = menu.addAction(QStringLiteral("合并当前保留片段并载入时间轴 (Ctrl+M)"));
            connect(actMergeTimeline, &QAction::triggered, this, &WaveformWidget::mergeTimelineRequested);
        }
        if (hasValidClip) {
            menu.addSeparator();
            QAction* actClearClip = menu.addAction(QStringLiteral("清除当前选区"));
            connect(actClearClip, &QAction::triggered, this, [this]() {
                m_clip.enabled = false;
                emit clipRegionChanged(m_clip);
                update();
            });
        }
        if (!menu.isEmpty()) {
            menu.exec(event->globalPosition().toPoint());
        }
        return;
    }
    if (event->button() != Qt::LeftButton) return;

    m_pressPos = event->position();
    m_dragMoved = false;

    if (m_pressPos.y() <= kMinimapH) {
        const qreal vx0 = minimapTimeToX(m_viewStartSec);
        const qreal vx1 = minimapTimeToX(m_viewStartSec + viewDurationSec());
        if (m_zoom > 1.0 && std::abs(m_pressPos.x() - vx0) <= 6.0) {
            m_dragMode = DragMode::ZoomMinimapLeft;
            m_fixedEdgeSec = m_viewStartSec + viewDurationSec();
        } else if (m_zoom > 1.0 && std::abs(m_pressPos.x() - vx1) <= 6.0) {
            m_dragMode = DragMode::ZoomMinimapRight;
            m_fixedEdgeSec = m_viewStartSec;
        } else {
            m_dragMode = DragMode::PanMinimap;
            m_dragAnchorSec = minimapXToTime(m_pressPos.x());
        }
        return;
    }

    if (!m_subtitles.empty() && m_pressPos.y() >= kTopHeadersH && m_pressPos.y() < segmentLaneTop()) {
        for (int i = 0; i < static_cast<int>(m_subtitles.size()); ++i) {
            const auto& sub = m_subtitles[static_cast<std::size_t>(i)];
            const qreal ssx = timeToX(sub.startSec);
            const qreal sex = timeToX(sub.endSec);
            if (std::abs(m_pressPos.x() - ssx) <= 6.0) {
                m_dragMode = DragMode::ResizeSubtitleStart;
                m_dragSubtitleIndex = i;
                m_preDragSubtitles = m_subtitles;
                return;
            }
            if (std::abs(m_pressPos.x() - sex) <= 6.0) {
                m_dragMode = DragMode::ResizeSubtitleEnd;
                m_dragSubtitleIndex = i;
                m_preDragSubtitles = m_subtitles;
                return;
            }
        }
        const double clickSec = xToTime(m_pressPos.x());
        for (int i = 0; i < static_cast<int>(m_subtitles.size()); ++i) {
            const auto& sub = m_subtitles[static_cast<std::size_t>(i)];
            if (clickSec >= sub.startSec && clickSec <= sub.endSec) {
                m_dragMode = DragMode::MoveSubtitle;
                m_dragSubtitleIndex = i;
                m_preDragSubtitles = m_subtitles;
                m_dragAnchorSec = clickSec;
                m_dragSubInitialStart = sub.startSec;
                m_dragSubInitialEnd = sub.endSec;
                return;
            }
        }
        m_dragMode = DragMode::ScrubRuler;
        emit seekRequested(clickSec);
        return;
    }

    // Click or drag boundary in Segment Track Lane
    if (!m_markers.empty() && m_pressPos.y() >= segmentLaneTop() && m_pressPos.y() < timelineBodyTop()) {
        for (int i = 0; i < static_cast<int>(m_markers.size()); ++i) {
            const auto& seg = m_markers[static_cast<std::size_t>(i)];
            const qreal msx = timeToX(seg.startSec);
            const qreal mex = timeToX(seg.endSec);
            if (std::abs(m_pressPos.x() - msx) <= 6.0) {
                m_selectedMarkerId = seg.id;
                emit markerSelected(seg.id);
                m_dragMode = DragMode::ResizeMarkerStart;
                m_dragMarkerIndex = i;
                m_preDragMarkers = m_markers;
                update();
                return;
            }
            if (std::abs(m_pressPos.x() - mex) <= 6.0) {
                m_selectedMarkerId = seg.id;
                emit markerSelected(seg.id);
                m_dragMode = DragMode::ResizeMarkerEnd;
                m_dragMarkerIndex = i;
                m_preDragMarkers = m_markers;
                update();
                return;
            }
        }
        const double clickSec = xToTime(m_pressPos.x());
        for (const auto& seg : m_markers) {
            if (clickSec >= seg.startSec && clickSec <= seg.endSec) {
                m_selectedMarkerId = seg.id;
                emit markerSelected(seg.id);
                update();
                return;
            }
        }
        m_dragMode = DragMode::ScrubRuler;
        emit seekRequested(clickSec);
        return;
    }

    if (m_pressPos.y() <= timelineBodyTop() || std::abs(m_pressPos.x() - timeToX(m_playheadSec)) <= 10.0) {
        m_dragMode = DragMode::ScrubRuler;
        emit seekRequested(xToTime(m_pressPos.x()));
        return;
    }

    if (m_hasAudio && m_clip.enabled && m_clip.endSec > m_clip.startSec) {
        const qreal sx = timeToX(m_clip.startSec);
        const qreal ex = timeToX(m_clip.endSec);
        if (std::abs(m_pressPos.x() - sx) <= 8.0) {
            m_dragMode = DragMode::ResizeClipStart;
            return;
        }
        if (std::abs(m_pressPos.x() - ex) <= 8.0) {
            m_dragMode = DragMode::ResizeClipEnd;
            return;
        }
    }

    // Selected marker edge trimming
    if (m_hasAudio && !m_selectedMarkerId.isEmpty()) {
        for (int i = 0; i < static_cast<int>(m_markers.size()); ++i) {
            const auto& seg = m_markers[static_cast<std::size_t>(i)];
            if (seg.id != m_selectedMarkerId) continue;
            const qreal msx = timeToX(seg.startSec);
            const qreal mex = timeToX(seg.endSec);
            if (std::abs(m_pressPos.x() - msx) <= 7.0) {
                m_dragMode = DragMode::ResizeMarkerStart;
                m_dragMarkerIndex = i;
                m_preDragMarkers = m_markers;
                return;
            }
            if (std::abs(m_pressPos.x() - mex) <= 7.0) {
                m_dragMode = DragMode::ResizeMarkerEnd;
                m_dragMarkerIndex = i;
                m_preDragMarkers = m_markers;
                return;
            }
            break;
        }
    }

    if (m_hasAudio && !(event->modifiers() & Qt::AltModifier)) {
        m_dragMode = DragMode::CreateClip;
        m_dragAnchorSec = xToTime(m_pressPos.x());
    } else {
        m_dragMode = DragMode::ScrubRuler;
        emit seekRequested(xToTime(m_pressPos.x()));
    }
}

void WaveformWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!m_hasMedia) return;
    const QPointF pos = event->position();
    m_hoverPos = pos;

    if (m_dragMode == DragMode::None) {
        if (pos.y() <= kMinimapH) {
            const qreal vx0 = minimapTimeToX(m_viewStartSec);
            const qreal vx1 = minimapTimeToX(m_viewStartSec + viewDurationSec());
            if (m_zoom > 1.0 && (std::abs(pos.x() - vx0) <= 6.0 || std::abs(pos.x() - vx1) <= 6.0)) {
                setCursor(Qt::SizeHorCursor);
            } else {
                setCursor(Qt::OpenHandCursor);
            }
        } else if (!m_subtitles.empty() && pos.y() >= kTopHeadersH && pos.y() < segmentLaneTop()) {
            bool onEdge = false;
            bool insideSub = false;
            const double hoverSec = xToTime(pos.x());
            for (const auto& sub : m_subtitles) {
                if (std::abs(pos.x() - timeToX(sub.startSec)) <= 6.0 ||
                    std::abs(pos.x() - timeToX(sub.endSec)) <= 6.0) {
                    onEdge = true;
                    break;
                }
                if (hoverSec >= sub.startSec && hoverSec <= sub.endSec) {
                    insideSub = true;
                }
            }
            setCursor(onEdge ? Qt::SizeHorCursor : (insideSub ? Qt::OpenHandCursor : Qt::PointingHandCursor));
        } else if (pos.y() <= timelineBodyTop() || std::abs(pos.x() - timeToX(m_playheadSec)) <= 10.0) {
            setCursor(Qt::PointingHandCursor);
        } else if (m_hasAudio && m_clip.enabled && m_clip.endSec > m_clip.startSec &&
                   (std::abs(pos.x() - timeToX(m_clip.startSec)) <= 8.0 ||
                    std::abs(pos.x() - timeToX(m_clip.endSec)) <= 8.0)) {
            setCursor(Qt::SizeHorCursor);
        } else if (m_hasAudio && !m_selectedMarkerId.isEmpty() && [&]() {
                       for (const auto& seg : m_markers) {
                           if (seg.id == m_selectedMarkerId) {
                               return std::abs(pos.x() - timeToX(seg.startSec)) <= 7.0 ||
                                      std::abs(pos.x() - timeToX(seg.endSec)) <= 7.0;
                           }
                       }
                       return false;
                   }()) {
            setCursor(Qt::SizeHorCursor);
        } else if (m_hasAudio && m_clip.enabled && m_clip.endSec > m_clip.startSec) {
            setCursor(Qt::IBeamCursor);
        } else {
            setCursor(Qt::ArrowCursor);
        }
        update();
        return;
    }

    if (std::abs(pos.x() - m_pressPos.x()) >= 4.0) {
        m_dragMoved = true;
    }

    if (m_dragMode == DragMode::PanMinimap) {
        const double t = minimapXToTime(pos.x());
        m_viewStartSec = t - viewDurationSec() * 0.5;
        clampViewStart();
        m_cacheDirty = true;
        update();
    } else if (m_dragMode == DragMode::ZoomMinimapLeft) {
        const double maxZ = maxZoomFactor();
        const double minSpan = effectiveDurationSec() / maxZ;
        const double newLeft = std::min(minimapXToTime(pos.x()), m_fixedEdgeSec - minSpan);
        const double span = std::max(minSpan, m_fixedEdgeSec - std::max(0.0, newLeft));
        m_zoom = std::clamp(effectiveDurationSec() / span, 1.0, maxZ);
        m_viewStartSec = std::max(0.0, m_fixedEdgeSec - viewDurationSec());
        clampViewStart();
        m_cacheDirty = true;
        emit zoomChanged(m_zoom);
        update();
    } else if (m_dragMode == DragMode::ZoomMinimapRight) {
        const double maxZ = maxZoomFactor();
        const double minSpan = effectiveDurationSec() / maxZ;
        const double newRight = std::max(minimapXToTime(pos.x()), m_fixedEdgeSec + minSpan);
        const double span = std::max(minSpan, std::min(effectiveDurationSec(), newRight) - m_fixedEdgeSec);
        m_zoom = std::clamp(effectiveDurationSec() / span, 1.0, maxZ);
        m_viewStartSec = m_fixedEdgeSec;
        clampViewStart();
        m_cacheDirty = true;
        emit zoomChanged(m_zoom);
        update();
    } else if (m_dragMode == DragMode::ScrubRuler) {
        emit seekRequested(xToTime(pos.x()));
    } else if (m_dragMode == DragMode::CreateClip && m_dragMoved) {
        const double curr = xToTime(pos.x());
        m_clip.enabled = true;
        m_clip.startSec = std::min(m_dragAnchorSec, curr);
        m_clip.endSec = std::max(m_dragAnchorSec, curr);
        emit clipRegionChanged(m_clip);
        update();
    } else if (m_dragMode == DragMode::ResizeClipStart) {
        const double curr = std::min(xToTime(pos.x()), m_clip.endSec - 0.05);
        m_clip.startSec = std::max(0.0, curr);
        emit clipRegionChanged(m_clip);
        update();
    } else if (m_dragMode == DragMode::ResizeClipEnd) {
        const double curr = std::max(xToTime(pos.x()), m_clip.startSec + 0.05);
        m_clip.endSec = std::min(effectiveDurationSec(), curr);
        emit clipRegionChanged(m_clip);
        update();
    } else if (m_dragMode == DragMode::ResizeMarkerStart &&
               m_dragMarkerIndex >= 0 && m_dragMarkerIndex < static_cast<int>(m_markers.size())) {
        auto& seg = m_markers[static_cast<std::size_t>(m_dragMarkerIndex)];
        const double minAllowed = (m_dragMarkerIndex > 0)
            ? m_markers[static_cast<std::size_t>(m_dragMarkerIndex - 1)].endSec
            : 0.0;
        const double curr = std::min(xToTime(pos.x()), seg.endSec - 0.05);
        seg.startSec = std::max(minAllowed, curr);
        emit markersChanged(m_markers);
        update();
    } else if (m_dragMode == DragMode::ResizeMarkerEnd &&
               m_dragMarkerIndex >= 0 && m_dragMarkerIndex < static_cast<int>(m_markers.size())) {
        auto& seg = m_markers[static_cast<std::size_t>(m_dragMarkerIndex)];
        const double maxAllowed = (m_dragMarkerIndex + 1 < static_cast<int>(m_markers.size()))
            ? m_markers[static_cast<std::size_t>(m_dragMarkerIndex + 1)].startSec
            : effectiveDurationSec();
        const double curr = std::max(xToTime(pos.x()), seg.startSec + 0.05);
        seg.endSec = std::min(maxAllowed, curr);
        emit markersChanged(m_markers);
        update();
    } else if (m_dragMode == DragMode::ResizeSubtitleStart &&
               m_dragSubtitleIndex >= 0 && m_dragSubtitleIndex < static_cast<int>(m_subtitles.size())) {
        auto& sub = m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex)];
        const double minAllowed = (m_dragSubtitleIndex > 0)
            ? m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex - 1)].endSec
            : 0.0;
        sub.startSec = std::clamp(xToTime(pos.x()), minAllowed, std::max(minAllowed, sub.endSec - 0.10));
        update();
    } else if (m_dragMode == DragMode::ResizeSubtitleEnd &&
               m_dragSubtitleIndex >= 0 && m_dragSubtitleIndex < static_cast<int>(m_subtitles.size())) {
        auto& sub = m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex)];
        const double maxAllowed = (m_dragSubtitleIndex + 1 < static_cast<int>(m_subtitles.size()))
            ? m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex + 1)].startSec
            : effectiveDurationSec();
        sub.endSec = std::clamp(xToTime(pos.x()), std::min(maxAllowed, sub.startSec + 0.10), maxAllowed);
        update();
    } else if (m_dragMode == DragMode::MoveSubtitle && m_dragMoved &&
               m_dragSubtitleIndex >= 0 && m_dragSubtitleIndex < static_cast<int>(m_subtitles.size())) {
        auto& sub = m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex)];
        const double span = std::max(0.10, m_dragSubInitialEnd - m_dragSubInitialStart);
        const double minAllowed = (m_dragSubtitleIndex > 0)
            ? m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex - 1)].endSec
            : 0.0;
        const double maxAllowed = (m_dragSubtitleIndex + 1 < static_cast<int>(m_subtitles.size()))
            ? m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex + 1)].startSec
            : effectiveDurationSec();
        const double delta = xToTime(pos.x()) - m_dragAnchorSec;
        const double maxStart = std::max(minAllowed, maxAllowed - span);
        const double newStart = std::clamp(m_dragSubInitialStart + delta, minAllowed, maxStart);
        sub.startSec = newStart;
        sub.endSec = std::min(maxAllowed, newStart + span);
        update();
    }
}

void WaveformWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || m_dragMode == DragMode::None) return;

    if (m_dragMode == DragMode::CreateClip && !m_dragMoved) {
        const double clickSec = xToTime(event->position().x());
        QString hitId;
        for (const auto& seg : m_markers) {
            if (clickSec >= seg.startSec && clickSec <= seg.endSec) {
                hitId = seg.id;
                if (event->modifiers() & Qt::ControlModifier) {
                    m_clip.enabled = true;
                    m_clip.startSec = seg.startSec;
                    m_clip.endSec = seg.endSec;
                    emit clipRegionChanged(m_clip);
                }
                break;
            }
        }
        if (m_selectedMarkerId != hitId) {
            m_selectedMarkerId = hitId;
            emit markerSelected(m_selectedMarkerId);
        }
        if (!(event->modifiers() & Qt::ControlModifier)) {
            emit seekRequested(clickSec);
        }
        update();
    } else if (m_dragMode == DragMode::ResizeMarkerStart || m_dragMode == DragMode::ResizeMarkerEnd) {
        if (m_dragMoved && !m_preDragMarkers.empty()) {
            emit markersEditedFromDrag(m_preDragMarkers, m_markers);
        }
        m_dragMarkerIndex = -1;
        m_preDragMarkers.clear();
    } else if (m_dragMode == DragMode::ResizeSubtitleStart ||
               m_dragMode == DragMode::ResizeSubtitleEnd ||
               m_dragMode == DragMode::MoveSubtitle) {
        if (m_dragMoved && !m_preDragSubtitles.empty()) {
            emit subtitlesEditedFromDrag(m_preDragSubtitles, m_subtitles);
        } else if (m_dragSubtitleIndex >= 0 && m_dragSubtitleIndex < static_cast<int>(m_subtitles.size())) {
            emit seekRequested(m_subtitles[static_cast<std::size_t>(m_dragSubtitleIndex)].startSec);
        }
        m_dragSubtitleIndex = -1;
        m_preDragSubtitles.clear();
    } else if (m_dragMode == DragMode::CreateClip ||
               m_dragMode == DragMode::ResizeClipStart ||
               m_dragMode == DragMode::ResizeClipEnd) {
        if (m_zeroCrossingSnap && m_clip.enabled && m_clip.endSec > m_clip.startSec) {
            m_clip.startSec = snapToLowEnergy(m_clip.startSec);
            m_clip.endSec = std::max(m_clip.startSec + 0.05, snapToLowEnergy(m_clip.endSec));
            emit clipRegionChanged(m_clip);
        }
    } else if (m_dragMode == DragMode::PanMinimap && !m_dragMoved) {
        const double t = minimapXToTime(event->position().x());
        m_viewStartSec = t - viewDurationSec() * 0.5;
        clampViewStart();
        m_cacheDirty = true;
        update();
    }

    m_dragMode = DragMode::None;
    m_dragMoved = false;
}

void WaveformWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!m_hasMedia || event->button() != Qt::LeftButton || m_markers.empty()) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    const QPointF pos = event->position();
    if (pos.y() >= segmentLaneTop()) {
        const double clickSec = xToTime(pos.x());
        for (const auto& seg : m_markers) {
            if (clickSec >= seg.startSec && clickSec <= seg.endSec) {
                m_selectedMarkerId = seg.id;
                m_clip = {true, seg.startSec, seg.endSec};
                emit markerSelected(seg.id);
                emit clipRegionChanged(m_clip);
                emit seekRequested(seg.startSec);
                update();
                return;
            }
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void WaveformWidget::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    m_hoverPos = QPointF(-1.0, -1.0);
    update();
}

void WaveformWidget::wheelEvent(QWheelEvent* event) {
    if (!m_hasMedia) return;
    const qreal deltaY = event->angleDelta().y();
    if (deltaY == 0.0) return;

    if ((event->modifiers() & Qt::ControlModifier) || event->position().y() <= kTopHeadersH) {
        const double factor = deltaY > 0 ? 1.28 : 0.78;
        zoomAtPixel(event->position().x(), m_zoom * factor);
        event->accept();
    } else if (m_zoom > 1.0) {
        const double panStep = viewDurationSec() * 0.12 * (deltaY > 0 ? -1.0 : 1.0);
        m_viewStartSec += panStep;
        clampViewStart();
        m_cacheDirty = true;
        update();
        event->accept();
    }
}

} // namespace mm
