#pragma once

#include "core/MediaTypes.hpp"
#include <QPixmap>
#include <QWidget>
#include <vector>

namespace mm {

class WaveformWidget : public QWidget {
    Q_OBJECT
public:
    explicit WaveformWidget(QWidget* parent = nullptr);

    void clear();
    void configureMedia(double durationSec, bool hasAudio, int channels = 2, int peaksPerSecond = 100);
    void setFullWaveform(int channels, const std::vector<PeakSample>& samples);
    void appendPeakChunk(int channels, int offset, const std::vector<PeakSample>& chunk);
    void markExtractionFinished(bool success, const QString& errorMsg = {});

    void setStereoMode(bool enabled);
    void setZeroCrossingSnap(bool enabled);
    void refreshTheme();

    // Optional reference / external audio comparison waveform track
    void setReferenceWaveform(const QString& label, double durationSec, const std::vector<PeakSample>& samples);
    void clearReferenceWaveform();

    // Multi-segment markers (e.g. silence-detected speech or edited timeline blocks)
    void setSegmentMarkers(const std::vector<SegmentMarker>& markers);
    [[nodiscard]] const std::vector<SegmentMarker>& segmentMarkers() const { return m_markers; }
    void setSelectedMarkerId(const QString& id);
    [[nodiscard]] QString selectedMarkerId() const { return m_selectedMarkerId; }
    void addCurrentClipAsMarker();
    void clearSegmentMarkers();

    // Synchronized subtitle timeline track
    void setSubtitles(const std::vector<SubtitleSegment>& subtitles);
    void clearSubtitles();
    [[nodiscard]] const std::vector<SubtitleSegment>& subtitles() const { return m_subtitles; }

    void setPlayheadSec(double seconds);
    void setClipRegion(const ClipRegion& region);
    [[nodiscard]] ClipRegion clipRegion() const { return m_clip; }

    void setZoomFactor(double zoom);
    [[nodiscard]] double zoomFactor() const { return m_zoom; }
    [[nodiscard]] double maxZoomFactor() const;
    [[nodiscard]] double visibleWindowSec() const { return viewDurationSec(); }
    void zoomIn();
    void zoomOut();
    void resetZoom();
    void zoomToRange(double startSec, double endSec);

signals:
    void seekRequested(double seconds);
    void clipRegionChanged(const mm::ClipRegion& region);
    void markersChanged(const std::vector<mm::SegmentMarker>& markers);
    void markersEditedFromDrag(const std::vector<mm::SegmentMarker>& before,
                               const std::vector<mm::SegmentMarker>& after);
    void subtitlesEditedFromDrag(const std::vector<mm::SubtitleSegment>& before,
                                 const std::vector<mm::SubtitleSegment>& after);
    void markerSelected(const QString& markerId);
    void splitRequestedAt(double seconds);
    void splitSelectionRequested();
    void cropSelectionRequested();
    void cropGlobalSelectionRequested();
    void deleteSelectionRequested();
    void deleteMarkerRequested(const QString& markerId);
    void moveMarkerRequested(const QString& markerId, int delta);
    void mergeWithNextRequested(const QString& markerId);
    void mergeTimelineRequested();
    void trimSegmentEdgeRequested(const QString& markerId, bool trimStart, double timeSec);
    void duplicateMarkerRequested(const QString& markerId);
    void toggleMuteMarkerRequested(const QString& markerId);
    void exportSingleMarkerRequested(const QString& markerId);
    void zoomChanged(double zoom);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    enum class DragMode {
        None,
        PanMinimap,
        ZoomMinimapLeft,
        ZoomMinimapRight,
        ScrubRuler,
        CreateClip,
        ResizeClipStart,
        ResizeClipEnd,
        ResizeMarkerStart,
        ResizeMarkerEnd,
        ResizeSubtitleStart,
        ResizeSubtitleEnd,
        MoveSubtitle
    };

    static constexpr int kMinimapH = 24;
    static constexpr int kRulerH = 22;
    static constexpr int kTopHeadersH = kMinimapH + kRulerH;
    static constexpr int kSubtitleLaneH = 24;
    static constexpr int kSegmentLaneH = 24;

    [[nodiscard]] int subtitleLaneH() const { return m_subtitles.empty() ? 0 : kSubtitleLaneH; }
    [[nodiscard]] int segmentLaneH() const { return m_markers.empty() ? 0 : kSegmentLaneH; }
    [[nodiscard]] int segmentLaneTop() const { return kTopHeadersH + subtitleLaneH(); }
    [[nodiscard]] int timelineBodyTop() const { return kTopHeadersH + subtitleLaneH() + segmentLaneH(); }

    [[nodiscard]] double effectiveDurationSec() const;
    [[nodiscard]] double viewDurationSec() const;
    [[nodiscard]] double xToTime(qreal x) const;
    [[nodiscard]] qreal timeToX(double sec) const;
    [[nodiscard]] qreal minimapTimeToX(double sec) const;
    [[nodiscard]] double minimapXToTime(qreal x) const;
    [[nodiscard]] double snapToLowEnergy(double timeSec) const;
    void clampViewStart();
    void ensurePlayheadVisible();
    void rebuildStaticCache();
    void zoomAtPixel(qreal anchorX, double newZoom);
    [[nodiscard]] static double chooseTickInterval(double visibleSec, int pixelWidth);

    double m_durationSec = 0.0;
    bool m_hasAudio = false;
    bool m_hasMedia = false;
    bool m_extracting = false;
    int m_channels = 2;
    bool m_stereoMode = true;
    bool m_zeroCrossingSnap = false;
    QString m_statusText;
    int m_peaksPerSec = 100;
    std::vector<PeakSample> m_peaks;

    // Optional reference comparison waveform
    QString m_refLabel;
    double m_refDurationSec = 0.0;
    std::vector<PeakSample> m_refPeaks;

    std::vector<SegmentMarker> m_markers;
    std::vector<SegmentMarker> m_preDragMarkers;
    QString m_selectedMarkerId;
    int m_dragMarkerIndex = -1;
    std::vector<SubtitleSegment> m_subtitles;
    std::vector<SubtitleSegment> m_preDragSubtitles;
    int m_dragSubtitleIndex = -1;
    double m_dragSubInitialStart = 0.0;
    double m_dragSubInitialEnd = 0.0;

    double m_playheadSec = 0.0;
    ClipRegion m_clip;

    double m_zoom = 1.0;
    double m_viewStartSec = 0.0;

    QPixmap m_cachedBackground;
    bool m_cacheDirty = true;

    DragMode m_dragMode = DragMode::None;
    QPointF m_pressPos;
    QPointF m_hoverPos{-1.0, -1.0};
    double m_dragAnchorSec = 0.0;
    double m_fixedEdgeSec = 0.0;
    bool m_dragMoved = false;
};

} // namespace mm
