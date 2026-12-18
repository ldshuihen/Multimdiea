#pragma once

#include "ToastOverlay.hpp"
#include "core/AudioPcmWindowProvider.hpp"
#include "core/MediaProbe.hpp"
#include "core/MediaTypes.hpp"
#include "core/SilenceDetector.hpp"
#include "core/TranscodeQueue.hpp"
#include "core/WaveformExtractor.hpp"

#include <QComboBox>
#include <QElapsedTimer>
#include <QHash>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <optional>
#include <vector>

namespace mm {

class MpvVideoWidget;
class AudioStageWidget;
class SpectrumWidget;
class StudioSplitter;
class WaveformWidget;
class MediaQueuePanel;
class ExportPanel;

enum class WorkspaceLayoutPreset {
    Balanced,
    VideoFocus,
    AudioFocus
};

enum class VideoViewportMode {
    Normal,
    Minimized,
    Maximized,
    Fullscreen
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void openInitialPaths(const QStringList& paths);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onImportFiles();
    void onImportFolder();
    void onSaveProject();
    void onOpenProject();
    void onToggleTheme();
    void onAssetSelected(const QString& assetId);
    void onAssetRemoved(const QString& assetId);
    void onAssetsRemoved(const QStringList& assetIds);
    void onAudioTrackChanged(int audioIndex);
    void onClipRegionChanged(const mm::ClipRegion& region);
    void onExportCurrentRequested();
    void onQuickVideoToAudio();
    void onMergeVideosRequested(const std::vector<mm::MediaAsset>& preferredVideos = {});
    void onMergeAudiosRequested(const std::vector<mm::MediaAsset>& preferredAudios = {});
    void onEnqueueCurrentRequested();
    void onBatchEnqueueRequested(const std::vector<mm::MediaAsset>& assets);
    void onExportAllMarkersRequested();
    void onRunSilenceDetection();
    void onOpenSubtitleDialog();
    void onExtractEmbeddedSubtitle();
    void onAnalyzeAudioLoudness();
    void onOpenSettingsDialog();
    void onCaptureFrameToCover();
    void onCaptureFrameSnapshot();
    void onCompareAudioRequested(const mm::MediaAsset& asset);
    void onToggleLoop(bool checked);
    void onShowInFolder(const QString& filePath);

private:
    void setupMenus();
    void setupUi();
    void setupShortcuts();
    void connectSignals();
    void rebuildRecentMenu();
    void applyAppSettings();
    void applyShortcutPreset(ShortcutPreset preset);
    void saveAutosaveProjectDraft() const;
    void applyUiTheme(UiTheme theme);
    void refreshThemeIcons(bool light);
    void showToast(const QString& message, ToastLevel level = ToastLevel::Info, int durationMs = 3600);
    bool loadProjectFromPath(const QString& path);
    void openSettingsAtTab(int initialTab);
    void applyWindowsDarkTitleBar(bool useDark = true);
    void applyWorkspacePreset(WorkspaceLayoutPreset preset, bool persist = false);
    void setTimelineCollapsed(bool collapsed);
    void setRealtimeSpectrumEnabled(bool enabled, bool persist = false);
    void setVideoViewportMode(VideoViewportMode mode);
    void setAlwaysOnTop(bool enabled);
    void restoreWorkspaceLayout();
    void saveWorkspaceLayout() const;
    void applyWorkbenchSubtitles(const std::vector<SubtitleSegment>& subs, const QString& externalFilePath = {});
    void scheduleLiveVideoSubtitleOverlay(const SubtitleBurnStyle& style);
    void refreshLiveVideoSubtitleOverlay(const SubtitleBurnStyle& style);
    void clearWorkbenchSubtitles();
    void resetTimelineHistory();
    void updateTimelineHistoryButtons();
    void updateTimelineSelectionInfo();
    void commitTimelineEdit(std::vector<SegmentMarker> newMarkers,
                            std::vector<SubtitleSegment> newSubs,
                            bool subsChanged,
                            const QString& selectedId,
                            const QString& statusText);
    void onTimelineSplitAt(double splitSec);
    void onTimelineSplitSelection();
    void onTimelineCropSelection();
    void onTimelineCropGlobalSelection();
    void onTimelineDeleteSelection();
    void onTimelineDeleteSegment(const QString& segmentId);
    void onTimelineMoveSegment(const QString& segmentId, int delta);
    void onTimelineRenameSegment(const QString& segmentId, const QString& newLabel);
    void onTimelineTrimSegmentEdge(const QString& segmentId, bool trimStart, double timeSec);
    void onTimelineDuplicateSegment(const QString& segmentId);
    void onTimelineToggleMuteSegment(const QString& segmentId);
    void onExportSingleSegment(const QString& segmentId);
    void onSmartMergeTimeline();
    void onMergeSegmentWithNext(const QString& segmentId);
    void onMergeAllAdjacentSegments();
    void onRenderMergeAndReload();
    void onTimelineInitializeBaseline();
    void onTimelineReset();
    void onTimelineUndo();
    void onTimelineRedo();
    void importPaths(const QStringList& paths);
    void loadOutputFileIntoLibrary(const QString& filePath,
                                   bool selectAndActivate,
                                   bool switchToMediaTab,
                                   const QString& statusPrefix = {});
    void activateAsset(const MediaAsset& asset);
    void enqueueAssets(const std::vector<MediaAsset>& assets, bool switchToQueue, bool isSingleImmediate = false);
    void enqueueSplicePreset(const TranscodePreset& preset, bool isSingleImmediate, bool forceAutoLoadToLibrary = false);
    void runMergeWorkflow(bool audioMerge, const std::vector<MediaAsset>& preferredItems);
    void updateTransportLabels();
    void updateTimelineZoomHud();
    void updatePlaybackButtonsState();
    void updateLoopPlayback();
    void updateGlobalQueueStatusBar();

    AudioPcmWindowProvider m_pcmProvider;
    WaveformExtractor m_waveExtractor;
    WaveformExtractor m_refWaveExtractor;
    SilenceDetector m_silenceDetector;
    TranscodeQueueManager m_queueMgr;

    QHash<QString, MediaAsset> m_assetMap;
    QHash<QString, QImage> m_coverMap;
    std::optional<MediaAsset> m_activeAsset;
    int m_activeAudioIndex = 0;

    QString m_refAssetId;
    QString m_refAssetName;
    double m_refDurationSec = 0.0;

    std::vector<SubtitleSegment> m_workbenchSubtitles;
    QString m_workbenchSubtitleSrtPath;
    QString m_pendingInitialSubPath;
    QTimer m_subOverlayTimer;
    QTimer m_autosaveTimer;
    SubtitleBurnStyle m_pendingOverlayStyle;

    QShortcut* m_scLoop = nullptr;
    QShortcut* m_scSplit = nullptr;
    QShortcut* m_scSliceSel = nullptr;
    QShortcut* m_scCrop = nullptr;
    QShortcut* m_scMerge = nullptr;

    struct TimelineEditSnapshot {
        std::vector<SegmentMarker> markers;
        std::vector<SubtitleSegment> subtitles;
        QString selectedSegmentId;
    };
    std::vector<TimelineEditSnapshot> m_timelineUndoStack;
    std::vector<TimelineEditSnapshot> m_timelineRedoStack;
    struct PendingMergeReload {
        QString sourceAssetId;
        std::vector<SubtitleSegment> remappedSubtitles;
        bool hasSubtitles = false;
    };
    QHash<QString, PendingMergeReload> m_pendingMergeReloads;
    QSet<QString> m_singleImmediateTaskIds;
    QSet<QString> m_forceAutoLoadTaskIds;
    int m_auditionSegIndex = 0;
    QElapsedTimer m_auditionSeekGuard;

    QMenu* m_recentMenu = nullptr;

    // UI Components
    QToolBar* m_mainToolBar = nullptr;
    QLabel* m_lblHeaderInfo = nullptr;
    StudioSplitter* m_mainVerticalSplit = nullptr;
    StudioSplitter* m_upperSplit = nullptr;
    StudioSplitter* m_centerSplit = nullptr;
    QAction* m_actToggleLeftPanel = nullptr;
    QAction* m_actToggleRightPanel = nullptr;
    QAction* m_actToggleTimeline = nullptr;
    QAction* m_actToggleSpectrum = nullptr;
    QWidget* m_videoStageContainer = nullptr;
    QWidget* m_specContainer = nullptr;
    QWidget* m_specModeFrame = nullptr;
    QLabel* m_lblSpecTitle = nullptr;
    QPushButton* m_btnToggleSpectrum = nullptr;
    QWidget* m_waveContainer = nullptr;
    QWidget* m_waveBodyWidget = nullptr;
    QWidget* m_waveTopControls = nullptr;
    QPushButton* m_btnToggleTimeline = nullptr;
    QPushButton* m_btnVideoMinimize = nullptr;
    QPushButton* m_btnVideoMaximize = nullptr;
    QPushButton* m_btnVideoFullscreen = nullptr;
    QPushButton* m_btnVideoRotate = nullptr;
    QPushButton* m_btnVideoSnapshot = nullptr;
    QPushButton* m_btnVideoPin = nullptr;
    QComboBox* m_comboVideoAspect = nullptr;
    VideoViewportMode m_videoViewportMode = VideoViewportMode::Normal;
    int m_videoRotateDeg = 0;
    bool m_savedLeftVisible = true;
    bool m_savedRightVisible = true;
    bool m_savedSpecVisible = true;
    bool m_savedTimelineCollapsed = false;
    bool m_savedWasWindowMaximized = false;
    QList<int> m_savedCenterSizes;
    bool m_timelineCollapsed = false;
    int m_savedTimelineHeight = 215;
    bool m_realtimeSpectrumEnabled = true;
    int m_savedSpecHeight = 128;
    bool m_userAdjustedCenterSplit = false;
    bool m_layoutRestored = false;
    QStackedWidget* m_stageStack = nullptr;
    MpvVideoWidget* m_mpvWidget = nullptr;
    AudioStageWidget* m_audioStage = nullptr;
    SpectrumWidget* m_spectrumWidget = nullptr;
    WaveformWidget* m_waveformWidget = nullptr;
    MediaQueuePanel* m_leftPanel = nullptr;
    ExportPanel* m_exportPanel = nullptr;

    QPushButton* m_btnModeBars = nullptr;
    QPushButton* m_btnModeOsc = nullptr;
    QPushButton* m_btnModeSpec = nullptr;
    QPushButton* m_btnModeMeter = nullptr;
    QPushButton* m_btnImportFiles = nullptr;
    QPushButton* m_btnImportDir = nullptr;
    QPushButton* m_btnOpenProj = nullptr;
    QPushButton* m_btnSaveProj = nullptr;
    QPushButton* m_btnSubtitle = nullptr;
    QPushButton* m_btnSettings = nullptr;
    QPushButton* m_btnTopVideoToAudio = nullptr;
    QPushButton* m_btnTopMergeVideos = nullptr;
    QPushButton* m_btnTopMergeAudios = nullptr;
    QPushButton* m_btnThemeToggle = nullptr;
    QWidget* m_globalQueueWidget = nullptr;
    QPushButton* m_btnGlobalQueueStatus = nullptr;
    QProgressBar* m_progGlobalQueue = nullptr;
    ToastOverlay* m_toast = nullptr;
    QString m_currentProjectPath;
    QSlider* m_sliderSeek = nullptr;
    QLabel* m_lblSeekCur = nullptr;
    QLabel* m_lblSeekTotal = nullptr;
    QPushButton* m_btnBack5 = nullptr;
    QPushButton* m_btnPlay = nullptr;
    QPushButton* m_btnPause = nullptr;
    QPushButton* m_btnStop = nullptr;
    QPushButton* m_btnFwd5 = nullptr;
    QPushButton* m_btnLoopRegion = nullptr;
    QPushButton* m_btnMute = nullptr;
    QSlider* m_sliderVolume = nullptr;
    QComboBox* m_comboSpeed = nullptr;
    QLabel* m_lblTimeCode = nullptr;
    QLabel* m_lblZoom = nullptr;
    QSlider* m_sliderZoom = nullptr;
    QLabel* m_lblTimelineSelection = nullptr;
    QPushButton* m_btnTimelineSliceSel = nullptr;
    QPushButton* m_btnTimelineSplit = nullptr;
    QPushButton* m_btnTimelineCrop = nullptr;
    QPushButton* m_btnTimelineDelete = nullptr;
    QPushButton* m_btnTimelineTrimLeft = nullptr;
    QPushButton* m_btnTimelineTrimRight = nullptr;
    QToolButton* m_btnTimelineMerge = nullptr;
    QToolButton* m_btnTimelineClipOps = nullptr;
    QToolButton* m_btnTimelineTools = nullptr;
    QAction* m_actZeroSnapToggle = nullptr;
    QAction* m_actMergeNext = nullptr;
    QAction* m_actMergeAllAdjacent = nullptr;
    QAction* m_actMergeRenderReload = nullptr;
    QAction* m_actMergeExport = nullptr;
    QAction* m_actSegDup = nullptr;
    QAction* m_actSegMute = nullptr;
    QAction* m_actSegMoveUp = nullptr;
    QAction* m_actSegMoveDown = nullptr;
    QAction* m_actSegExportOne = nullptr;
    QPushButton* m_btnTimelineUndo = nullptr;
    QPushButton* m_btnTimelineRedo = nullptr;
    QPushButton* m_btnTimelinePreview = nullptr;
    QPushButton* m_btnTimelineSyncSub = nullptr;
    QPushButton* m_btnTimelineQuickConcat = nullptr;

    bool m_muted = false;
    bool m_loopEnabled = false;
    bool m_isPaused = true;
    bool m_isScrubbingSeek = false;
    double m_durationSec = 0.0;
    double m_positionSec = 0.0;
    int m_seekStepSec = 5;
    QElapsedTimer m_seekThrottleTimer;
};

} // namespace mm
