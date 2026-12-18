#pragma once

#include "CollapsibleSection.hpp"
#include "core/MediaTypes.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QWidget>
#include <optional>

namespace mm {

struct AppConfig;

class ExportPanel : public QWidget {
    Q_OBJECT
public:
    explicit ExportPanel(QWidget* parent = nullptr);

    void setActiveAsset(const std::optional<MediaAsset>& asset);
    void setClipRegion(const ClipRegion& clip);
    void setKeepSegments(const std::vector<SegmentMarker>& segments);
    void setSelectedSegmentId(const QString& markerId);
    void appendSpliceSource(const MediaAsset& asset);
    void setSpliceSourcesFromAssets(const std::vector<MediaAsset>& assets);
    void setExportMode(ExportMode mode);
    void applySpliceResolutionAndFps(int targetW, int targetH, int targetFps);
    void applySpliceAudioOptions(AudioOutputFormat fmt,
                                 std::optional<int> bitrateKbps,
                                 std::optional<int> sampleRate,
                                 double crossfadeSec,
                                 bool normalizeLoudness);
    [[nodiscard]] ExportMode currentExportMode() const;
    void setDefaultOutputDir(const QString& dir);
    void applyDeliveryDefaults(const AppConfig& cfg);
    void setSubtitleBurnStyle(const SubtitleBurnStyle& style);
    void setCoverImagePath(const QString& path);
    void setExternalAudioPath(const QString& path);
    void setSubtitleFilePath(const QString& path);
    void setVideoRotateDegrees(int degrees);

    [[nodiscard]] TranscodePreset buildPreset() const;
    [[nodiscard]] SubtitleBurnStyle activeBurnStyle() const { return m_burnStyle; }
    [[nodiscard]] QString liveAudioFilterChain() const;
    [[nodiscard]] int selectedAudioIndex() const;

signals:
    void audioTrackChanged(int audioIndex);
    void clipRegionEdited(const mm::ClipRegion& clip);
    void liveFilterChanged(const QString& lavfiChain);
    void subtitleFileSelected(const QString& subPath);
    void useWorkbenchSubtitlesRequested();
    void subtitleStylePreviewChanged(const mm::SubtitleBurnStyle& style);
    void autoDetectSilenceRequested();
    void timelineSegmentSelected(const QString& segmentId);
    void timelineSegmentMoveRequested(const QString& segmentId, int delta);
    void timelineSegmentDeleteRequested(const QString& segmentId);
    void timelineSegmentRenameRequested(const QString& segmentId, const QString& newLabel);
    void timelineSegmentDuplicateRequested(const QString& segmentId);
    void timelineSegmentToggleMuteRequested(const QString& segmentId);
    void timelineSegmentExportSingleRequested(const QString& segmentId);
    void timelineSegmentMergeNextRequested(const QString& segmentId);
    void timelineMergeReloadRequested();
    void timelineResetRequested();
    void importLibraryToSpliceRequested();
    void addMarkerRequested();
    void exportAllMarkersRequested();
    void captureFrameCoverRequested();
    void previewMuxAudioRequested(const QString& audioPath);
    void extractEmbeddedSubtitleRequested();
    void syncPreviewRotateRequested();
    void openDeliverySettingsRequested();
    void exportCurrentRequested();
    void enqueueCurrentRequested();

private slots:
    void onModeOrFormatChanged();
    void onClipInputEdited();
    void emitLiveFilter();

private:
    void updateActionAvailability();
    void refreshSectionSummaries();
    void refreshBurnStyleSummary();
    void refreshTimelineClipList();
    void refreshSpliceSourcesList();

    std::optional<MediaAsset> m_asset;
    ClipRegion m_clip;
    std::vector<SegmentMarker> m_keepSegments;
    QString m_selectedSegmentId;
    std::vector<SpliceSourceItem> m_spliceSources;
    SubtitleBurnStyle m_burnStyle;
    VideoQualityPreset m_videoQuality = VideoQualityPreset::Balanced;
    VideoEncoderBackend m_videoEncoder = VideoEncoderBackend::Auto;
    bool m_updatingUi = false;

    QComboBox* m_comboMode = nullptr;

    // Audio format drawer
    CollapsibleSection* m_encGroup = nullptr;
    QComboBox* m_comboFormat = nullptr;
    QComboBox* m_comboTrack = nullptr;
    QComboBox* m_comboBitrate = nullptr;
    QComboBox* m_comboSampleRate = nullptr;
    QComboBox* m_comboChannels = nullptr;
    QComboBox* m_comboWavDepth = nullptr;

    // Audio DSP drawer
    CollapsibleSection* m_dspGroup = nullptr;
    QCheckBox* m_checkLivePreview = nullptr;
    QDoubleSpinBox* m_spinVolumeDb = nullptr;
    QDoubleSpinBox* m_spinTempo = nullptr;
    QDoubleSpinBox* m_spinFadeIn = nullptr;
    QDoubleSpinBox* m_spinFadeOut = nullptr;
    QCheckBox* m_checkNormalize = nullptr;
    QCheckBox* m_checkTwoPassLoudnorm = nullptr;
    QComboBox* m_comboLoudnessStd = nullptr;
    QCheckBox* m_checkDenoise = nullptr;
    QCheckBox* m_checkHighpass = nullptr;
    QDoubleSpinBox* m_spinEqLowDb = nullptr;
    QDoubleSpinBox* m_spinEqMidDb = nullptr;
    QDoubleSpinBox* m_spinEqHighDb = nullptr;

    // Video transform / watermark / GIF drawer
    CollapsibleSection* m_videoGroup = nullptr;
    QComboBox* m_comboResolution = nullptr;
    QComboBox* m_comboFps = nullptr;
    QComboBox* m_comboRotate = nullptr;
    QPushButton* m_btnSyncRotate = nullptr;
    QWidget* m_watermarkRowWidget = nullptr;
    QLineEdit* m_editWatermarkPath = nullptr;
    QPushButton* m_btnBrowseWatermark = nullptr;
    QComboBox* m_comboWatermarkCorner = nullptr;
    QSpinBox* m_spinWatermarkOpacity = nullptr;

    // Video + External audio mux drawer
    CollapsibleSection* m_muxGroup = nullptr;
    QLineEdit* m_editExtAudio = nullptr;
    QPushButton* m_btnBrowseExtAudio = nullptr;
    QPushButton* m_btnPreviewExtAudio = nullptr;
    QComboBox* m_comboMuxMode = nullptr;

    // Subtitle burn-in / soft-sub drawer
    CollapsibleSection* m_subBurnGroup = nullptr;
    QLineEdit* m_editSubtitlePath = nullptr;
    QPushButton* m_btnBrowseSubtitle = nullptr;
    QPushButton* m_btnUseWorkbenchSub = nullptr;
    QPushButton* m_btnExtractEmbeddedSub = nullptr;
    QCheckBox* m_checkSoftSubMkv = nullptr;
    QWidget* m_subStyleControlsBox = nullptr;
    QFontComboBox* m_comboSubFont = nullptr;
    QSpinBox* m_spinSubFontSize = nullptr;
    QComboBox* m_comboSubAlign = nullptr;
    QSpinBox* m_spinSubMarginV = nullptr;
    QDoubleSpinBox* m_spinSubOutline = nullptr;
    QPushButton* m_btnSubPrimaryColor = nullptr;
    QPushButton* m_btnSubSecondaryColor = nullptr;
    QPushButton* m_btnSubOutlineColor = nullptr;
    QCheckBox* m_checkSubBgEnabled = nullptr;
    QPushButton* m_btnSubBgColor = nullptr;
    QSpinBox* m_spinSubBgOpacity = nullptr;
    QLabel* m_lblBurnStyleSummary = nullptr;
    QPushButton* m_btnEditBurnStyle = nullptr;

    // Silence & timeline clip concat drawer
    CollapsibleSection* m_concatGroup = nullptr;
    QLabel* m_lblConcatInfo = nullptr;
    QListWidget* m_listTimelineClips = nullptr;
    QPushButton* m_btnClipUp = nullptr;
    QPushButton* m_btnClipDown = nullptr;
    QPushButton* m_btnClipMergeNext = nullptr;
    QPushButton* m_btnClipRename = nullptr;
    QPushButton* m_btnClipDup = nullptr;
    QPushButton* m_btnClipMute = nullptr;
    QPushButton* m_btnClipExportOne = nullptr;
    QPushButton* m_btnClipMergeReload = nullptr;
    QPushButton* m_btnClipDel = nullptr;
    QPushButton* m_btnClipReset = nullptr;
    QDoubleSpinBox* m_spinConcatCrossfade = nullptr;
    QPushButton* m_btnDetectSilenceForConcat = nullptr;

    // Multi-file splice drawer
    CollapsibleSection* m_spliceGroup = nullptr;
    QLabel* m_lblSpliceInfo = nullptr;
    QListWidget* m_listSpliceFiles = nullptr;
    QPushButton* m_btnSpliceAddFiles = nullptr;
    QPushButton* m_btnSpliceFromLib = nullptr;
    QPushButton* m_btnSpliceUp = nullptr;
    QPushButton* m_btnSpliceDown = nullptr;
    QPushButton* m_btnSpliceRemove = nullptr;
    QPushButton* m_btnSpliceClear = nullptr;
    QDoubleSpinBox* m_spinSpliceCrossfade = nullptr;

    // Metadata & Cover drawer
    CollapsibleSection* m_metaGroup = nullptr;
    QLineEdit* m_editTitle = nullptr;
    QLineEdit* m_editArtist = nullptr;
    QLineEdit* m_editAlbum = nullptr;
    QLineEdit* m_editCoverPath = nullptr;
    QPushButton* m_btnBrowseCover = nullptr;
    QPushButton* m_btnCaptureCover = nullptr;

    // Clip / Marker drawer
    CollapsibleSection* m_rangeGroup = nullptr;
    QRadioButton* m_radioFull = nullptr;
    QRadioButton* m_radioClip = nullptr;
    QLineEdit* m_editStart = nullptr;
    QLineEdit* m_editEnd = nullptr;
    QLabel* m_lblClipDur = nullptr;
    QPushButton* m_btnClearClip = nullptr;
    QPushButton* m_btnAddMarker = nullptr;
    QPushButton* m_btnExportMarkers = nullptr;

    // Output directory drawer
    CollapsibleSection* m_outGroup = nullptr;
    QLineEdit* m_editOutputDir = nullptr;
    QPushButton* m_btnBrowseDir = nullptr;
    QCheckBox* m_checkExportToSourceDir = nullptr;
    QComboBox* m_comboConflict = nullptr;

    // Action buttons
    QPushButton* m_btnExportNow = nullptr;
    QPushButton* m_btnAddQueue = nullptr;
};

} // namespace mm
