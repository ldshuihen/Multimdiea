#pragma once

#include "core/MediaTypes.hpp"
#include <QButtonGroup>
#include <QComboBox>
#include <QHash>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QStackedWidget>
#include <QStringList>
#include <QTabWidget>
#include <QWidget>
#include <vector>

namespace mm {

class MediaQueuePanel : public QWidget {
    Q_OBJECT
public:
    explicit MediaQueuePanel(QWidget* parent = nullptr);

    void addOrSelectAsset(const MediaAsset& asset, bool selectInList = true, const QImage& thumbnail = {});
    void clearAssets();
    void refreshQueue(const std::vector<ConvertTask>& tasks);
    void updateSingleTask(const ConvertTask& task);
    void switchToMediaTab();
    void switchToQueueTab();
    void refreshThemeStyles();
    void setMediaSearchFilter(const QString& text, int kindFilter = -1);
    [[nodiscard]] int visibleAssetCount() const;

    [[nodiscard]] const std::vector<MediaAsset>& assets() const { return m_assets; }
    [[nodiscard]] std::vector<MediaAsset> libraryVideos() const;
    [[nodiscard]] std::vector<MediaAsset> libraryAudios() const;
    [[nodiscard]] std::optional<MediaAsset> currentAsset() const;
    [[nodiscard]] std::vector<MediaAsset> selectedAssets() const;

signals:
    void importFilesRequested();
    void openProjectRequested();
    void assetSelected(const QString& assetId);
    void assetRemoved(const QString& assetId);
    void assetsRemoved(const QStringList& assetIds);
    void compareAudioRequested(const mm::MediaAsset& asset);
    void addAssetToSpliceRequested(const mm::MediaAsset& asset);
    void mergeVideosRequested(const std::vector<mm::MediaAsset>& videoAssets);
    void mergeAudiosRequested(const std::vector<mm::MediaAsset>& audioAssets);
    void batchEnqueueRequested(const std::vector<mm::MediaAsset>& assets);
    void cancelTaskRequested(const QString& taskId);
    void retryTaskRequested(const QString& taskId);
    void retryAllFailedRequested();
    void removeTaskRequested(const QString& taskId);
    void clearCompletedRequested();
    void openOutputFolderRequested(const QString& filePath);
    void loadOutputToLibraryRequested(const QString& filePath);

private slots:
    void onMediaSelectionChanged();
    void onRemoveSelectedAsset();

private:
    QWidget* createMediaItemWidget(const MediaAsset& asset);
    QWidget* createTaskItemWidget(const ConvertTask& task);
    void rebuildFilteredMediaList(const QString& selectAssetId = {});
    void rebuildFilteredQueueList();
    void syncMediaEmptyState();
    void updateMediaActionButtons();
    std::optional<MediaAsset> findAssetById(const QString& id) const;
    std::vector<MediaAsset> visibleAssets() const;
    static QString statusLabel(TaskStatus status);

    QTabWidget* m_tabs = nullptr;
    QStackedWidget* m_mediaStack = nullptr;
    QLabel* m_emptyTitle = nullptr;
    QLabel* m_emptyHint = nullptr;
    QLineEdit* m_editSearchMedia = nullptr;
    QButtonGroup* m_filterKindGroup = nullptr;
    QPushButton* m_btnFilterAll = nullptr;
    QPushButton* m_btnFilterVideo = nullptr;
    QPushButton* m_btnFilterAudio = nullptr;
    QComboBox* m_comboMediaSort = nullptr;
    int m_mediaFilterKind = 0; // 0=all, 1=video, 2=audio
    QListWidget* m_mediaList = nullptr;
    QPushButton* m_btnBatchQueue = nullptr;
    QPushButton* m_btnMergeVideos = nullptr;
    QPushButton* m_btnMergeAudios = nullptr;
    QPushButton* m_btnRemoveAsset = nullptr;

    QComboBox* m_comboQueueFilter = nullptr;
    QListWidget* m_queueList = nullptr;
    QPushButton* m_btnRetryFailed = nullptr;
    QPushButton* m_btnClearDone = nullptr;

    std::vector<MediaAsset> m_assets;
    QHash<QString, QImage> m_thumbs;
    std::vector<ConvertTask> m_lastTasks;
    QHash<QString, QListWidgetItem*> m_taskItems;
};

} // namespace mm
