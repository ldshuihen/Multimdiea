#pragma once

#include "MediaTypes.hpp"
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

namespace mm {

struct ProjectDocument {
    int schemaVersion = 1;
    QStringList mediaPaths;
    QString activeFilePath;
    int activeAudioIndex = 0;
    ClipRegion clipRegion;
    std::vector<SegmentMarker> segments;
    std::vector<SubtitleSegment> subtitles;
    SubtitleBurnStyle subtitleStyle;
    double playbackRate = 1.0;
};

class ProjectFile {
public:
    static constexpr int kCurrentSchemaVersion = 1;

    [[nodiscard]] static QString defaultAutosavePath();
    static bool save(const QString& filePath, const ProjectDocument& doc, QString* errorOut = nullptr);
    [[nodiscard]] static std::optional<ProjectDocument> load(const QString& filePath, QString* errorOut = nullptr);
};

} // namespace mm
