#pragma once

#include "core/MediaTypes.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <vector>

namespace mm {

/**
 * @brief Interactive modal dialog for ordering and merging multiple imported videos
 *        or audios into a single unified file (SpliceFilesVideo / SpliceFilesAudio).
 */
class VideoMergeDialog : public QDialog {
    Q_OBJECT
public:
    enum class MergeKind {
        Video,
        Audio
    };

    enum class ResultAction {
        None,
        ExportNow,
        SendToPanel
    };

    explicit VideoMergeDialog(const std::vector<MediaAsset>& initialItems,
                              const std::vector<MediaAsset>& allLibraryItems = {},
                              const TranscodePreset& basePreset = {},
                              QWidget* parent = nullptr,
                              MergeKind kind = MergeKind::Video);

    void appendVideoAsset(const MediaAsset& asset);
    void appendAudioAsset(const MediaAsset& asset);

    [[nodiscard]] MergeKind mergeKind() const { return m_kind; }
    [[nodiscard]] ResultAction resultAction() const { return m_resultAction; }
    [[nodiscard]] std::vector<MediaAsset> orderedItems() const { return m_videos; }
    [[nodiscard]] std::vector<MediaAsset> orderedVideos() const { return m_videos; }
    [[nodiscard]] TranscodePreset buildMergePreset() const;
    [[nodiscard]] bool autoLoadMergedToLibrary() const;
    [[nodiscard]] QList<MediaAsset> newlyProbedAssets() const { return m_newlyProbed; }

private slots:
    void onAddFiles();
    void onImportRemainingFromLibrary();
    void onMoveUp();
    void onMoveDown();
    void onReverseOrder();
    void onRemoveSelected();

private:
    bool acceptsAsset(const MediaAsset& asset) const;
    void rebuildList(int selectRow = -1);
    void syncOrderFromListWidget();
    void updateSummaryAndButtons();

    MergeKind m_kind = MergeKind::Video;
    std::vector<MediaAsset> m_videos;
    std::vector<MediaAsset> m_libraryVideos;
    QList<MediaAsset> m_newlyProbed;
    TranscodePreset m_basePreset;
    ResultAction m_resultAction = ResultAction::None;

    QListWidget* m_list = nullptr;
    QLabel* m_lblSummary = nullptr;
    QPushButton* m_btnAddFiles = nullptr;
    QPushButton* m_btnAddFromLib = nullptr;
    QPushButton* m_btnUp = nullptr;
    QPushButton* m_btnDown = nullptr;
    QPushButton* m_btnReverse = nullptr;
    QPushButton* m_btnRemove = nullptr;
    QComboBox* m_comboResolution = nullptr;
    QComboBox* m_comboFps = nullptr;
    QComboBox* m_comboAudioFormat = nullptr;
    QComboBox* m_comboAudioBitrate = nullptr;
    QComboBox* m_comboAudioSampleRate = nullptr;
    QDoubleSpinBox* m_spinCrossfadeSec = nullptr;
    QCheckBox* m_checkAudioNormalize = nullptr;
    QCheckBox* m_checkAutoLoadResult = nullptr;
    QPushButton* m_btnExportNow = nullptr;
    QPushButton* m_btnSendToPanel = nullptr;
};

} // namespace mm
