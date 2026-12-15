#pragma once

#include "core/MediaTypes.hpp"
#include <QHash>
#include <QListWidget>
#include <QPushButton>
#include <QTabWidget>
#include <QWidget>
#include <vector>

namespace mm {

class MediaQueuePanel : public QWidget {
    Q_OBJECT
public:
    explicit MediaQueuePanel(QWidget* parent = nullptr);

    void addOrSelectAsset(const MediaAsset& asset, bool selectInList = true);
    void refreshQueue(const std::vector<ConvertTask>& tasks);
    void updateSingleTask(const ConvertTask& task);
    void switchToMediaTab();
    void switchToQueueTab();

    [[nodiscard]] const std::vector<MediaAsset>& assets() const { return m_assets; }
    [[nodiscard]] std::optional<MediaAsset> currentAsset() const;

signals:
    void assetSelected(const QString& assetId);
    void assetRemoved(const QString& assetId);
    void compareAudioRequested(const mm::MediaAsset& asset);
    void addAssetToSpliceRequested(const mm::MediaAsset& asset);
    void batchEnqueueRequested(const std::vector<mm::MediaAsset>& assets);
    void cancelTaskRequested(const QString& taskId);
    void retryTaskRequested(const QString& taskId);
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
    static QString statusLabel(TaskStatus status);

    QTabWidget* m_tabs = nullptr;
    QListWidget* m_mediaList = nullptr;
    QPushButton* m_btnBatchQueue = nullptr;
    QPushButton* m_btnRemoveAsset = nullptr;

    QListWidget* m_queueList = nullptr;
    QPushButton* m_btnClearDone = nullptr;

    std::vector<MediaAsset> m_assets;
    QHash<QString, QListWidgetItem*> m_taskItems;
};

} // namespace mm
