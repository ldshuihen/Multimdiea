#pragma once

#include "MediaTypes.hpp"
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace mm::timeline {

inline constexpr double kMinSegmentDurationSec = 0.05;

[[nodiscard]] inline std::vector<SegmentMarker> ensureBaselineTimeline(
    const std::vector<SegmentMarker>& current,
    double totalDurationSec) {
    if (!current.empty() || totalDurationSec <= kMinSegmentDurationSec) {
        return current;
    }
    SegmentMarker baseline;
    baseline.label = QStringLiteral("片段 1");
    baseline.startSec = 0.0;
    baseline.endSec = totalDurationSec;
    return {baseline};
}

[[nodiscard]] inline bool splitSegmentsAt(std::vector<SegmentMarker>& segments,
                                          double splitSec,
                                          double totalDurationSec = 0.0) {
    if (segments.empty() && totalDurationSec > kMinSegmentDurationSec) {
        segments = ensureBaselineTimeline(segments, totalDurationSec);
    }
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const auto& seg = segments[i];
        if (splitSec > seg.startSec + kMinSegmentDurationSec &&
            splitSec < seg.endSec - kMinSegmentDurationSec) {
            SegmentMarker left = seg;
            left.endSec = splitSec;
            if (left.label.isEmpty()) {
                left.label = QStringLiteral("片段 %1").arg(i + 1);
            }

            SegmentMarker right;
            right.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            right.label = left.label + QStringLiteral("B");
            right.startSec = splitSec;
            right.endSec = seg.endSec;
            right.muted = seg.muted;

            segments[i] = std::move(left);
            segments.insert(segments.begin() + static_cast<std::ptrdiff_t>(i + 1), std::move(right));
            return true;
        }
    }
    return false;
}

/**
 * @brief Slices timeline segments at selection boundaries [selStartSec, selEndSec] without
 *        deleting anything: e.g. selecting [0..5] on a 20s file splits it into 2 parts [0..5] and [5..20],
 *        while selecting [5..10] splits into [0..5], [5..10], [10..20].
 * @return ID of the resulting segment matching [selStartSec, selEndSec] if changed.
 */
[[nodiscard]] inline bool splitSegmentsByRange(std::vector<SegmentMarker>& segments,
                                               double selStartSec,
                                               double selEndSec,
                                               double totalDurationSec = 0.0,
                                               QString* focusSegmentId = nullptr) {
    if (selEndSec <= selStartSec + kMinSegmentDurationSec) {
        return false;
    }
    if (segments.empty() && totalDurationSec > kMinSegmentDurationSec) {
        segments = ensureBaselineTimeline(segments, totalDurationSec);
    }
    if (segments.empty()) {
        return false;
    }

    const bool cutStart = splitSegmentsAt(segments, selStartSec, totalDurationSec);
    const bool cutEnd = splitSegmentsAt(segments, selEndSec, totalDurationSec);
    if (!cutStart && !cutEnd) {
        return false;
    }

    if (focusSegmentId) {
        const double mid = 0.5 * (selStartSec + selEndSec);
        for (const auto& s : segments) {
            if (mid >= s.startSec - 1e-4 && mid <= s.endSec + 1e-4) {
                *focusSegmentId = s.id;
                break;
            }
        }
    }
    return true;
}

/**
 * @brief Trims a single segment (identified by `segmentId`) to [cropStartSec, cropEndSec]
 *        while keeping all other timeline segments intact.
 */
[[nodiscard]] inline bool trimSingleSegmentToRange(std::vector<SegmentMarker>& segments,
                                                   const QString& segmentId,
                                                   double cropStartSec,
                                                   double cropEndSec) {
    if (segmentId.isEmpty() || cropEndSec <= cropStartSec + kMinSegmentDurationSec) {
        return false;
    }
    for (auto& seg : segments) {
        if (seg.id != segmentId) continue;
        const double s = std::max(seg.startSec, cropStartSec);
        const double e = std::min(seg.endSec, cropEndSec);
        if (e - s < kMinSegmentDurationSec) {
            return false;
        }
        if (std::abs(s - seg.startSec) < 1e-4 && std::abs(e - seg.endSec) < 1e-4) {
            return false;
        }
        seg.startSec = s;
        seg.endSec = e;
        return true;
    }
    return false;
}

[[nodiscard]] inline bool trimSegmentEdgeToTime(std::vector<SegmentMarker>& segments,
                                                const QString& segmentId,
                                                bool trimStart,
                                                double playheadSec) {
    for (auto& seg : segments) {
        if (seg.id != segmentId) continue;
        if (trimStart) {
            if (playheadSec > seg.startSec + 1e-3 && playheadSec < seg.endSec - kMinSegmentDurationSec) {
                seg.startSec = playheadSec;
                return true;
            }
        } else {
            if (playheadSec < seg.endSec - 1e-3 && playheadSec > seg.startSec + kMinSegmentDurationSec) {
                seg.endSec = playheadSec;
                return true;
            }
        }
        return false;
    }
    return false;
}

[[nodiscard]] inline bool duplicateSegmentById(std::vector<SegmentMarker>& segments,
                                               const QString& segmentId,
                                               QString* newSegmentId = nullptr) {
    for (std::size_t i = 0; i < segments.size(); ++i) {
        if (segments[i].id == segmentId) {
            SegmentMarker copy = segments[i];
            copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            copy.label = (copy.label.isEmpty() ? QStringLiteral("片段") : copy.label) + QStringLiteral(" (副本)");
            if (newSegmentId) *newSegmentId = copy.id;
            segments.insert(segments.begin() + static_cast<std::ptrdiff_t>(i + 1), std::move(copy));
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool toggleMuteSegmentById(std::vector<SegmentMarker>& segments,
                                                const QString& segmentId,
                                                bool* outMuted = nullptr) {
    for (auto& seg : segments) {
        if (seg.id == segmentId) {
            seg.muted = !seg.muted;
            if (outMuted) *outMuted = seg.muted;
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool deleteRangeFromSegments(std::vector<SegmentMarker>& segments,
                                                    double delStartSec,
                                                    double delEndSec,
                                                    double totalDurationSec = 0.0) {
    if (delEndSec <= delStartSec + kMinSegmentDurationSec) {
        return false;
    }
    if (segments.empty() && totalDurationSec > kMinSegmentDurationSec) {
        segments = ensureBaselineTimeline(segments, totalDurationSec);
    }
    if (segments.empty()) {
        return false;
    }

    std::vector<SegmentMarker> result;
    result.reserve(segments.size() + 1);
    bool changed = false;

    for (const auto& seg : segments) {
        if (seg.endSec <= delStartSec + 1e-4 || seg.startSec >= delEndSec - 1e-4) {
            result.push_back(seg);
            continue;
        }
        changed = true;
        // Left remainder before deleted region
        if (delStartSec - seg.startSec >= kMinSegmentDurationSec) {
            SegmentMarker left = seg;
            left.endSec = delStartSec;
            result.push_back(std::move(left));
        }
        // Right remainder after deleted region
        if (seg.endSec - delEndSec >= kMinSegmentDurationSec) {
            SegmentMarker right = seg;
            if (delStartSec - seg.startSec >= kMinSegmentDurationSec) {
                right.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                right.label = seg.label.isEmpty() ? QStringLiteral("剩余段") : (seg.label + QStringLiteral("B"));
            }
            right.startSec = delEndSec;
            result.push_back(std::move(right));
        }
    }

    if (changed) {
        segments = std::move(result);
    }
    return changed;
}

[[nodiscard]] inline bool cropSegmentsToRange(std::vector<SegmentMarker>& segments,
                                                double cropStartSec,
                                                double cropEndSec,
                                                double totalDurationSec = 0.0) {
    if (cropEndSec <= cropStartSec + kMinSegmentDurationSec) {
        return false;
    }
    if (segments.empty() && totalDurationSec > kMinSegmentDurationSec) {
        segments = ensureBaselineTimeline(segments, totalDurationSec);
    }

    std::vector<SegmentMarker> result;
    for (const auto& seg : segments) {
        const double s = std::max(seg.startSec, cropStartSec);
        const double e = std::min(seg.endSec, cropEndSec);
        if (e - s >= kMinSegmentDurationSec) {
            SegmentMarker clipped = seg;
            clipped.startSec = s;
            clipped.endSec = e;
            result.push_back(std::move(clipped));
        }
    }

    if (result.empty()) {
        SegmentMarker fallback;
        fallback.label = QStringLiteral("裁剪保留 1");
        fallback.startSec = cropStartSec;
        fallback.endSec = cropEndSec;
        result.push_back(std::move(fallback));
    }

    segments = std::move(result);
    return true;
}

[[nodiscard]] inline bool removeSegmentById(std::vector<SegmentMarker>& segments, const QString& id) {
    const auto prevSize = segments.size();
    segments.erase(std::remove_if(segments.begin(), segments.end(),
                                  [&](const SegmentMarker& s) { return s.id == id; }),
                   segments.end());
    return segments.size() != prevSize;
}

[[nodiscard]] inline bool moveSegmentOrder(std::vector<SegmentMarker>& segments, int index, int delta) {
    const int target = index + delta;
    if (index < 0 || index >= static_cast<int>(segments.size()) ||
        target < 0 || target >= static_cast<int>(segments.size()) ||
        index == target) {
        return false;
    }
    SegmentMarker item = std::move(segments[static_cast<std::size_t>(index)]);
    segments.erase(segments.begin() + index);
    segments.insert(segments.begin() + target, std::move(item));
    return true;
}

[[nodiscard]] inline bool areSegmentsContiguous(const SegmentMarker& first,
                                                const SegmentMarker& second,
                                                double toleranceSec = 0.05) {
    return first.muted == second.muted &&
           std::abs(second.startSec - first.endSec) <= toleranceSec;
}

/**
 * @brief Dissolves the split seam between `segmentId` and its immediate successor
 *        when they are contiguous on the source timeline (same mute state, gap <= 0.05s).
 */
[[nodiscard]] inline bool mergeSegmentWithNext(std::vector<SegmentMarker>& segments,
                                               const QString& segmentId,
                                               double toleranceSec = 0.05) {
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
        if (segments[i].id != segmentId) continue;
        if (!areSegmentsContiguous(segments[i], segments[i + 1], toleranceSec)) {
            return false;
        }
        segments[i].endSec = segments[i + 1].endSec;
        if (segments[i + 1].label == segments[i].label + QStringLiteral("B") &&
            segments[i].label.size() > 1) {
            // Keep clean left label when undoing a split pair
        }
        segments.erase(segments.begin() + static_cast<std::ptrdiff_t>(i + 1));
        return true;
    }
    return false;
}

/**
 * @brief Merges all back-to-back contiguous segments in `segments` while preserving
 *        any deleted gaps between non-contiguous segments.
 * @return Number of seam merges performed.
 */
[[nodiscard]] inline int mergeAllAdjacentSegments(std::vector<SegmentMarker>& segments,
                                                  double toleranceSec = 0.05) {
    int merges = 0;
    std::size_t i = 0;
    while (i + 1 < segments.size()) {
        if (areSegmentsContiguous(segments[i], segments[i + 1], toleranceSec)) {
            segments[i].endSec = segments[i + 1].endSec;
            segments.erase(segments.begin() + static_cast<std::ptrdiff_t>(i + 1));
            ++merges;
        } else {
            ++i;
        }
    }
    return merges;
}

[[nodiscard]] inline double computeTotalSegmentsDuration(const std::vector<SegmentMarker>& segments) {
    double total = 0.0;
    for (const auto& s : segments) {
        if (s.endSec > s.startSec) {
            total += (s.endSec - s.startSec);
        }
    }
    return total;
}

/**
 * @brief Synchronizes subtitle timestamps after deleting a timeline range [delStartSec, delEndSec].
 *        Subtitles inside the deleted span are clipped or removed; trailing cues shift left.
 */
[[nodiscard]] inline std::vector<SubtitleSegment> rippleShiftSubtitlesAfterDelete(
    const std::vector<SubtitleSegment>& subs,
    double delStartSec,
    double delEndSec) {
    const double delDur = std::max(0.0, delEndSec - delStartSec);
    if (delDur < kMinSegmentDurationSec) {
        return subs;
    }

    std::vector<SubtitleSegment> out;
    out.reserve(subs.size());
    int nextIdx = 1;
    for (const auto& cue : subs) {
        if (cue.endSec <= delStartSec) {
            SubtitleSegment s = cue;
            s.index = nextIdx++;
            out.push_back(std::move(s));
        } else if (cue.startSec >= delEndSec) {
            SubtitleSegment s = cue;
            s.index = nextIdx++;
            s.startSec -= delDur;
            s.endSec -= delDur;
            out.push_back(std::move(s));
        } else {
            // Partially overlaps deleted span
            double newStart = cue.startSec;
            double newEnd = cue.endSec;
            if (newStart < delStartSec) {
                newEnd = (newEnd > delEndSec) ? (newEnd - delDur) : delStartSec;
            } else {
                // Starts inside deleted interval and extends past delEndSec
                if (newEnd > delEndSec) {
                    newStart = delStartSec;
                    newEnd = newEnd - delDur;
                } else {
                    continue; // Wholly inside deleted interval
                }
            }
            if (newEnd - newStart >= kMinSegmentDurationSec) {
                SubtitleSegment s = cue;
                s.index = nextIdx++;
                s.startSec = std::max(0.0, newStart);
                s.endSec = newEnd;
                out.push_back(std::move(s));
            }
        }
    }
    return out;
}

/**
 * @brief Determines the next jump timestamp when previewing an edited timeline sequentially.
 * @return Nullopt if currently inside a kept segment; otherwise the target seek timestamp (or ReachedEnd=true).
 */
[[nodiscard]] inline std::optional<double> findNextPlaybackJump(
    const std::vector<SegmentMarker>& segments,
    double currentPlayheadSec,
    bool* reachedEnd = nullptr,
    double toleranceSec = 0.025) {
    if (reachedEnd) *reachedEnd = false;
    if (segments.empty()) {
        return std::nullopt;
    }

    for (std::size_t i = 0; i < segments.size(); ++i) {
        const auto& seg = segments[i];
        if (currentPlayheadSec >= seg.startSec - toleranceSec &&
            currentPlayheadSec < seg.endSec - toleranceSec) {
            return std::nullopt; // Currently inside a valid kept clip
        }
    }

    // Find nearest upcoming kept clip after or containing currentPlayheadSec
    double bestNextStart = -1.0;
    for (const auto& seg : segments) {
        if (seg.startSec > currentPlayheadSec + toleranceSec * 0.5) {
            if (bestNextStart < 0.0 || seg.startSec < bestNextStart) {
                bestNextStart = seg.startSec;
            }
        }
    }
    if (bestNextStart >= 0.0) {
        return bestNextStart;
    }

    if (reachedEnd) *reachedEnd = true;
    return std::nullopt;
}

/**
 * @brief Remaps original media subtitle cues onto the concatenated output timeline of `segments`
 *        (supporting deletions, crops, and arbitrary segment reordering).
 */
[[nodiscard]] inline std::vector<SubtitleSegment> remapSubtitlesToTimelineSegments(
    const std::vector<SegmentMarker>& segments,
    const std::vector<SubtitleSegment>& sourceSubs) {
    if (segments.empty() || sourceSubs.empty()) {
        return {};
    }

    std::vector<SubtitleSegment> result;
    double outputOffsetSec = 0.0;
    int nextIdx = 1;

    for (const auto& seg : segments) {
        const double segDur = seg.endSec - seg.startSec;
        if (segDur < kMinSegmentDurationSec) {
            continue;
        }
        for (const auto& cue : sourceSubs) {
            const double ovStart = std::max(seg.startSec, cue.startSec);
            const double ovEnd = std::min(seg.endSec, cue.endSec);
            if (ovEnd - ovStart >= kMinSegmentDurationSec) {
                SubtitleSegment mapped;
                mapped.index = nextIdx++;
                mapped.startSec = outputOffsetSec + (ovStart - seg.startSec);
                mapped.endSec = outputOffsetSec + (ovEnd - seg.startSec);
                mapped.text = cue.text;
                result.push_back(std::move(mapped));
            }
        }
        outputOffsetSec += segDur;
    }
    return result;
}

/**
 * @brief Computes a duration-adaptive maximum waveform zoom factor so both few-second clips
 *        and multi-hour recordings can zoom smoothly down to sub-second editing detail.
 */
[[nodiscard]] inline double computeWaveformMaxZoom(double durationSec) {
    constexpr double kMinVisibleWindowSec = 0.25;
    if (durationSec <= 0.0) {
        return 4.0;
    }
    return std::clamp(durationSec / kMinVisibleWindowSec, 4.0, 50000.0);
}

/**
 * @brief Selects readable ruler tick intervals from 50ms up to 2 hours depending on visible span.
 */
[[nodiscard]] inline double chooseTimelineTickInterval(double visibleSec, int pixelWidth) {
    if (visibleSec <= 0.0 || pixelWidth <= 0) {
        return 10.0;
    }
    const double approxLabelWidth = (visibleSec < 8.0) ? 125.0 : 105.0;
    const double targetTicks = std::max(2.0, static_cast<double>(pixelWidth) / approxLabelWidth);
    const double raw = visibleSec / targetTicks;
    static constexpr double kSteps[] = {
        0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0,
        60.0, 120.0, 300.0, 600.0, 1800.0, 3600.0, 7200.0
    };
    for (double step : kSteps) {
        if (step >= raw) {
            return step;
        }
    }
    return 7200.0;
}

} // namespace mm::timeline
