#include "ProjectFile.hpp"
#include "AppSettings.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

namespace mm {

QString ProjectFile::defaultAutosavePath() {
    return QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("autosave_draft.mwb"));
}

bool ProjectFile::save(const QString& filePath, const ProjectDocument& doc, QString* errorOut) {
    if (filePath.trimmed().isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("工程文件路径为空");
        return false;
    }

    QJsonObject root;
    root[QStringLiteral("format")] = QStringLiteral("MultimediaWorkbenchProject");
    root[QStringLiteral("schemaVersion")] = kCurrentSchemaVersion;
    root[QStringLiteral("activeFilePath")] = doc.activeFilePath;
    root[QStringLiteral("activeAudioIndex")] = doc.activeAudioIndex;
    root[QStringLiteral("playbackRate")] = std::clamp(doc.playbackRate, 0.25, 4.0);

    QJsonArray mediaArr;
    for (const QString& p : doc.mediaPaths) {
        if (!p.trimmed().isEmpty()) mediaArr.append(p);
    }
    root[QStringLiteral("mediaPaths")] = mediaArr;

    QJsonObject clipObj;
    clipObj[QStringLiteral("enabled")] = doc.clipRegion.enabled;
    clipObj[QStringLiteral("startSec")] = doc.clipRegion.startSec;
    clipObj[QStringLiteral("endSec")] = doc.clipRegion.endSec;
    root[QStringLiteral("clipRegion")] = clipObj;

    QJsonArray segArr;
    for (const auto& s : doc.segments) {
        QJsonObject o;
        o[QStringLiteral("id")] = s.id;
        o[QStringLiteral("label")] = s.label;
        o[QStringLiteral("startSec")] = s.startSec;
        o[QStringLiteral("endSec")] = s.endSec;
        o[QStringLiteral("muted")] = s.muted;
        segArr.append(o);
    }
    root[QStringLiteral("segments")] = segArr;

    QJsonArray subArr;
    for (const auto& sub : doc.subtitles) {
        QJsonObject o;
        o[QStringLiteral("index")] = sub.index;
        o[QStringLiteral("startSec")] = sub.startSec;
        o[QStringLiteral("endSec")] = sub.endSec;
        o[QStringLiteral("text")] = sub.text;
        subArr.append(o);
    }
    root[QStringLiteral("subtitles")] = subArr;

    QJsonObject st;
    st[QStringLiteral("fontName")] = doc.subtitleStyle.fontName;
    st[QStringLiteral("fontSize")] = doc.subtitleStyle.fontSize;
    st[QStringLiteral("primaryColorHex")] = doc.subtitleStyle.primaryColorHex;
    st[QStringLiteral("secondaryColorHex")] = doc.subtitleStyle.secondaryColorHex;
    st[QStringLiteral("outlineColorHex")] = doc.subtitleStyle.outlineColorHex;
    st[QStringLiteral("backgroundEnabled")] = doc.subtitleStyle.backgroundEnabled;
    st[QStringLiteral("backgroundColorHex")] = doc.subtitleStyle.backgroundColorHex;
    st[QStringLiteral("backgroundOpacityPct")] = doc.subtitleStyle.backgroundOpacityPct;
    st[QStringLiteral("outlineWidth")] = doc.subtitleStyle.outlineWidth;
    st[QStringLiteral("shadowDepth")] = doc.subtitleStyle.shadowDepth;
    st[QStringLiteral("marginV")] = doc.subtitleStyle.marginV;
    st[QStringLiteral("alignment")] = doc.subtitleStyle.alignment;
    st[QStringLiteral("applyBilingualSecondaryColor")] = doc.subtitleStyle.applyBilingualSecondaryColor;
    root[QStringLiteral("subtitleStyle")] = st;

    QDir().mkpath(QFileInfo(filePath).absolutePath());
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    const QString tmpPath = filePath + QStringLiteral(".tmp");
    QFile f(tmpPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errorOut) *errorOut = QStringLiteral("无法写入工程文件：%1").arg(filePath);
        return false;
    }
    if (f.write(payload) != payload.size() || !f.flush()) {
        f.close();
        QFile::remove(tmpPath);
        if (errorOut) *errorOut = QStringLiteral("工程文件写入失败（请检查磁盘空间）");
        return false;
    }
    f.close();
    QFile::remove(filePath);
    if (!QFile::rename(tmpPath, filePath)) {
        QFile::remove(tmpPath);
        if (errorOut) *errorOut = QStringLiteral("无法替换工程文件：%1").arg(filePath);
        return false;
    }
    return true;
}

std::optional<ProjectDocument> ProjectFile::load(const QString& filePath, QString* errorOut) {
    QFile f(filePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("无法打开工程文件：%1").arg(filePath);
        return std::nullopt;
    }
    const QJsonDocument jdoc = QJsonDocument::fromJson(f.readAll());
    if (!jdoc.isObject()) {
        if (errorOut) *errorOut = QStringLiteral("工程文件格式无效（非 JSON 对象）");
        return std::nullopt;
    }

    const QJsonObject root = jdoc.object();
    ProjectDocument doc;
    doc.schemaVersion = root[QStringLiteral("schemaVersion")].toInt(1);
    doc.activeFilePath = root[QStringLiteral("activeFilePath")].toString();
    doc.activeAudioIndex = std::max(0, root[QStringLiteral("activeAudioIndex")].toInt(0));
    doc.playbackRate = std::clamp(root[QStringLiteral("playbackRate")].toDouble(1.0), 0.25, 4.0);

    for (const QJsonValue& v : root[QStringLiteral("mediaPaths")].toArray()) {
        const QString p = v.toString().trimmed();
        if (!p.isEmpty()) doc.mediaPaths << p;
    }

    const QJsonObject clipObj = root[QStringLiteral("clipRegion")].toObject();
    doc.clipRegion.enabled = clipObj[QStringLiteral("enabled")].toBool(false);
    doc.clipRegion.startSec = std::max(0.0, clipObj[QStringLiteral("startSec")].toDouble(0.0));
    doc.clipRegion.endSec = std::max(0.0, clipObj[QStringLiteral("endSec")].toDouble(0.0));

    for (const QJsonValue& v : root[QStringLiteral("segments")].toArray()) {
        if (!v.isObject()) continue;
        const QJsonObject o = v.toObject();
        SegmentMarker s;
        const QString id = o[QStringLiteral("id")].toString();
        if (!id.isEmpty()) s.id = id;
        s.label = o[QStringLiteral("label")].toString();
        s.startSec = std::max(0.0, o[QStringLiteral("startSec")].toDouble(0.0));
        s.endSec = std::max(0.0, o[QStringLiteral("endSec")].toDouble(0.0));
        s.muted = o[QStringLiteral("muted")].toBool(false);
        if (s.endSec > s.startSec + 0.01) {
            doc.segments.push_back(std::move(s));
        }
    }

    for (const QJsonValue& v : root[QStringLiteral("subtitles")].toArray()) {
        if (!v.isObject()) continue;
        const QJsonObject o = v.toObject();
        SubtitleSegment sub;
        sub.index = o[QStringLiteral("index")].toInt(static_cast<int>(doc.subtitles.size()) + 1);
        sub.startSec = std::max(0.0, o[QStringLiteral("startSec")].toDouble(0.0));
        sub.endSec = std::max(sub.startSec + 0.05, o[QStringLiteral("endSec")].toDouble(sub.startSec + 1.0));
        sub.text = o[QStringLiteral("text")].toString();
        if (!sub.text.trimmed().isEmpty()) {
            doc.subtitles.push_back(std::move(sub));
        }
    }

    if (root.contains(QStringLiteral("subtitleStyle")) && root[QStringLiteral("subtitleStyle")].isObject()) {
        const QJsonObject st = root[QStringLiteral("subtitleStyle")].toObject();
        const QString fn = st[QStringLiteral("fontName")].toString();
        if (!fn.isEmpty()) doc.subtitleStyle.fontName = fn;
        doc.subtitleStyle.fontSize = std::clamp(st[QStringLiteral("fontSize")].toInt(22), 10, 72);
        doc.subtitleStyle.primaryColorHex = normalizeHexRgb(st[QStringLiteral("primaryColorHex")].toString(), QStringLiteral("#FFFFFF"));
        doc.subtitleStyle.secondaryColorHex = normalizeHexRgb(st[QStringLiteral("secondaryColorHex")].toString(), QStringLiteral("#FACC15"));
        doc.subtitleStyle.outlineColorHex = normalizeHexRgb(st[QStringLiteral("outlineColorHex")].toString(), QStringLiteral("#000000"));
        doc.subtitleStyle.backgroundEnabled = st[QStringLiteral("backgroundEnabled")].toBool(false);
        doc.subtitleStyle.backgroundColorHex = normalizeHexRgb(st[QStringLiteral("backgroundColorHex")].toString(), QStringLiteral("#0F172A"));
        doc.subtitleStyle.backgroundOpacityPct = std::clamp(st[QStringLiteral("backgroundOpacityPct")].toInt(70), 0, 100);
        doc.subtitleStyle.outlineWidth = std::clamp(st[QStringLiteral("outlineWidth")].toDouble(2.0), 0.0, 6.0);
        doc.subtitleStyle.shadowDepth = std::clamp(st[QStringLiteral("shadowDepth")].toDouble(1.0), 0.0, 6.0);
        doc.subtitleStyle.marginV = std::clamp(st[QStringLiteral("marginV")].toInt(28), 0, 240);
        doc.subtitleStyle.alignment = clampSubtitleAlignment(st[QStringLiteral("alignment")].toInt(2));
        doc.subtitleStyle.applyBilingualSecondaryColor = st[QStringLiteral("applyBilingualSecondaryColor")].toBool(true);
    }

    return doc;
}

} // namespace mm
