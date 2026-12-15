#include "MediaQueuePanel.hpp"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>

namespace mm {

namespace {
bool isSameMediaPath(const QString& a, const QString& b) {
#ifdef Q_OS_WIN
    return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
#else
    return QDir::cleanPath(a) == QDir::cleanPath(b);
#endif
}
} // namespace

MediaQueuePanel::MediaQueuePanel(QWidget* parent)
    : QWidget(parent) {
    setMinimumWidth(185);
    setMinimumHeight(120);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    m_tabs = new QTabWidget(this);
    root->addWidget(m_tabs);

    // Tab 1: Media Library
    auto* mediaTab = new QWidget(this);
    auto* mediaLayout = new QVBoxLayout(mediaTab);
    mediaLayout->setContentsMargins(6, 6, 6, 6);
    mediaLayout->setSpacing(6);

    m_mediaList = new QListWidget(mediaTab);
    m_mediaList->setAlternatingRowColors(true);
    m_mediaList->setContextMenuPolicy(Qt::CustomContextMenu);
    mediaLayout->addWidget(m_mediaList, 1);

    connect(m_mediaList, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = m_mediaList->itemAt(pos);
        if (!item) return;
        const int row = m_mediaList->row(item);
        if (row < 0 || row >= static_cast<int>(m_assets.size())) return;
        const MediaAsset& asset = m_assets[static_cast<std::size_t>(row)];

        QMenu menu(this);
        if (asset.hasAudio) {
            QAction* actCmp = menu.addAction(QStringLiteral("设为双声波对比 / 外部配音音轨"));
            connect(actCmp, &QAction::triggered, this, [this, asset]() {
                emit compareAudioRequested(asset);
            });
        }
        QAction* actSplice = menu.addAction(QStringLiteral("加入多文件音视频拼接列表"));
        connect(actSplice, &QAction::triggered, this, [this, asset]() {
            emit addAssetToSpliceRequested(asset);
        });
        menu.exec(m_mediaList->mapToGlobal(pos));
    });

    auto* mediaBtns = new QHBoxLayout();
    m_btnBatchQueue = new QPushButton(QStringLiteral("全部加入队列"), mediaTab);
    m_btnBatchQueue->setObjectName(QStringLiteral("accentButton"));
    m_btnBatchQueue->setEnabled(false);
    m_btnRemoveAsset = new QPushButton(QStringLiteral("移除"), mediaTab);
    m_btnRemoveAsset->setEnabled(false);
    mediaBtns->addWidget(m_btnBatchQueue, 1);
    mediaBtns->addWidget(m_btnRemoveAsset);
    mediaLayout->addLayout(mediaBtns);

    m_tabs->addTab(mediaTab, QStringLiteral("媒体库 (0)"));

    // Tab 2: Batch Queue
    auto* queueTab = new QWidget(this);
    auto* queueLayout = new QVBoxLayout(queueTab);
    queueLayout->setContentsMargins(6, 6, 6, 6);
    queueLayout->setSpacing(6);

    m_queueList = new QListWidget(queueTab);
    m_queueList->setSelectionMode(QAbstractItemView::NoSelection);
    queueLayout->addWidget(m_queueList, 1);

    m_btnClearDone = new QPushButton(QStringLiteral("清理已完成 / 已取消"), queueTab);
    queueLayout->addWidget(m_btnClearDone);

    m_tabs->addTab(queueTab, QStringLiteral("转换队列 (0)"));

    connect(m_mediaList, &QListWidget::currentRowChanged,
            this, &MediaQueuePanel::onMediaSelectionChanged);
    connect(m_btnRemoveAsset, &QPushButton::clicked,
            this, &MediaQueuePanel::onRemoveSelectedAsset);
    connect(m_btnBatchQueue, &QPushButton::clicked, this, [this]() {
        if (!m_assets.empty()) {
            emit batchEnqueueRequested(m_assets);
        }
    });
    connect(m_btnClearDone, &QPushButton::clicked,
            this, &MediaQueuePanel::clearCompletedRequested);
}

void MediaQueuePanel::addOrSelectAsset(const MediaAsset& asset, bool selectInList) {
    for (int i = 0; i < static_cast<int>(m_assets.size()); ++i) {
        if (isSameMediaPath(m_assets[static_cast<std::size_t>(i)].filePath, asset.filePath)) {
            m_assets[static_cast<std::size_t>(i)] = asset;
            if (QListWidgetItem* existingItem = m_mediaList->item(i)) {
                existingItem->setData(Qt::UserRole, asset.id);
                existingItem->setToolTip(asset.filePath);
                QWidget* refreshed = createMediaItemWidget(asset);
                existingItem->setSizeHint(QSize(refreshed->sizeHint().width(), std::max(54, refreshed->sizeHint().height())));
                QSignalBlocker blk(m_mediaList);
                m_mediaList->setItemWidget(existingItem, refreshed);
            }
            if (selectInList) {
                m_mediaList->setCurrentRow(i);
            }
            return;
        }
    }

    m_assets.push_back(asset);

    auto* item = new QListWidgetItem();
    item->setData(Qt::UserRole, asset.id);
    item->setToolTip(asset.filePath);
    QWidget* widget = createMediaItemWidget(asset);
    item->setSizeHint(QSize(widget->sizeHint().width(), std::max(54, widget->sizeHint().height())));
    {
        QSignalBlocker blk(m_mediaList);
        m_mediaList->addItem(item);
        m_mediaList->setItemWidget(item, widget);
    }

    m_tabs->setTabText(0, QStringLiteral("媒体库 (%1)").arg(m_assets.size()));
    m_btnBatchQueue->setEnabled(!m_assets.empty());
    if (selectInList) {
        m_mediaList->setCurrentItem(item);
    }
}

QWidget* MediaQueuePanel::createMediaItemWidget(const MediaAsset& asset) {
    auto* card = new QWidget(m_mediaList);
    card->setStyleSheet(QStringLiteral("background: transparent;"));
    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(8, 6, 8, 6);
    lay->setSpacing(4);

    auto* top = new QHBoxLayout();
    top->setSpacing(6);

    const bool isVideo = (asset.kind == MediaKind::Video);
    auto* badge = new QLabel(isVideo ? QStringLiteral("VIDEO") : QStringLiteral("AUDIO"), card);
    badge->setStyleSheet(
        isVideo
            ? QStringLiteral("background:#1e1b4b; color:#a5b4fc; border:1px solid #4338ca; "
                             "border-radius:4px; padding:1px 5px; font-size:10px; font-weight:700;")
            : QStringLiteral("background:#042f2e; color:#5eead4; border:1px solid #0f766e; "
                             "border-radius:4px; padding:1px 5px; font-size:10px; font-weight:700;"));

    auto* nameLbl = new QLabel(asset.fileName, card);
    nameLbl->setStyleSheet(QStringLiteral("color:#f1f5f9; font-size:12px; font-weight:600;"));
    nameLbl->setMinimumWidth(80);

    auto* durLbl = new QLabel(formatTimeShort(asset.durationSec), card);
    durLbl->setStyleSheet(QStringLiteral("color:#7dd3fc; font-family:Consolas, monospace; font-size:11px;"));

    top->addWidget(badge);
    top->addWidget(nameLbl, 1);
    top->addWidget(durLbl);
    lay->addLayout(top);

    QStringList specs;
    if (asset.videoTrack.has_value()) {
        specs << asset.videoTrack->codecName.toUpper()
              << QStringLiteral("%1×%2").arg(asset.videoTrack->width).arg(asset.videoTrack->height);
    }
    if (asset.hasAudio && !asset.audioTracks.empty()) {
        const auto& at = asset.audioTracks.front();
        specs << QStringLiteral("%1 %2ch").arg(at.codecName.toUpper()).arg(at.channels);
        if (asset.audioTracks.size() > 1) {
            specs << QStringLiteral("%1音轨").arg(asset.audioTracks.size());
        }
    } else if (!asset.hasAudio) {
        specs << QStringLiteral("无音轨");
    }

    auto* subLbl = new QLabel(specs.join(QStringLiteral("  ·  ")), card);
    subLbl->setStyleSheet(QStringLiteral("color:#8b98ab; font-size:11px;"));
    lay->addWidget(subLbl);

    return card;
}

std::optional<MediaAsset> MediaQueuePanel::currentAsset() const {
    const int row = m_mediaList->currentRow();
    if (row < 0 || row >= static_cast<int>(m_assets.size())) {
        return std::nullopt;
    }
    return m_assets[static_cast<std::size_t>(row)];
}

void MediaQueuePanel::onMediaSelectionChanged() {
    const int row = m_mediaList->currentRow();
    m_btnRemoveAsset->setEnabled(row >= 0);
    if (row >= 0 && row < static_cast<int>(m_assets.size())) {
        emit assetSelected(m_assets[static_cast<std::size_t>(row)].id);
    }
}

void MediaQueuePanel::onRemoveSelectedAsset() {
    const int row = m_mediaList->currentRow();
    if (row < 0 || row >= static_cast<int>(m_assets.size())) {
        return;
    }
    const QString removedId = m_assets[static_cast<std::size_t>(row)].id;
    m_assets.erase(m_assets.begin() + row);
    delete m_mediaList->takeItem(row);

    m_tabs->setTabText(0, QStringLiteral("媒体库 (%1)").arg(m_assets.size()));
    m_btnBatchQueue->setEnabled(!m_assets.empty());
    emit assetRemoved(removedId);
}

void MediaQueuePanel::switchToMediaTab() {
    m_tabs->setCurrentIndex(0);
}

void MediaQueuePanel::switchToQueueTab() {
    m_tabs->setCurrentIndex(1);
}

QString MediaQueuePanel::statusLabel(TaskStatus status) {
    switch (status) {
    case TaskStatus::Queued:    return QStringLiteral("等待中");
    case TaskStatus::Running:   return QStringLiteral("转换中");
    case TaskStatus::Completed: return QStringLiteral("已完成");
    case TaskStatus::Failed:    return QStringLiteral("失败");
    case TaskStatus::Cancelled: return QStringLiteral("已取消");
    }
    return {};
}

QWidget* MediaQueuePanel::createTaskItemWidget(const ConvertTask& task) {
    auto* container = new QWidget(m_queueList);
    container->setStyleSheet(QStringLiteral("background: transparent;"));
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(8, 7, 8, 7);
    layout->setSpacing(5);

    auto* topRow = new QHBoxLayout();
    QString targetTag = QFileInfo(task.outputPath).suffix().toUpper();
    if (task.preset.exportMode == ExportMode::VideoTrimCopy) targetTag = QStringLiteral("快剪 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoMute) targetTag = QStringLiteral("静音 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoMuxAudio) targetTag = QStringLiteral("合成 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoBurnSubtitles) targetTag = QStringLiteral("烧录 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::ConcatKeepAudio ||
             task.preset.exportMode == ExportMode::ConcatKeepVideo) targetTag = QStringLiteral("拼合 ") + targetTag;

    auto* nameLbl = new QLabel(QStringLiteral("%1  ->  %2").arg(task.sourceName, targetTag), container);
    nameLbl->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 12px; color: #e2e8f0;"));
    nameLbl->setToolTip(task.outputPath);

    auto* stateLbl = new QLabel(statusLabel(task.status), container);
    stateLbl->setObjectName(QStringLiteral("stateLbl"));
    QString badgeStyle = QStringLiteral("background:#1e293b; color:#94a3b8; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    if (task.status == TaskStatus::Running) {
        badgeStyle = QStringLiteral("background:#0c4a6e; color:#7dd3fc; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    } else if (task.status == TaskStatus::Completed) {
        badgeStyle = QStringLiteral("background:#064e3b; color:#6ee7b7; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    } else if (task.status == TaskStatus::Failed) {
        badgeStyle = QStringLiteral("background:#450a0a; color:#fca5a5; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    }
    stateLbl->setStyleSheet(badgeStyle);

    topRow->addWidget(nameLbl, 1);
    topRow->addWidget(stateLbl);
    layout->addLayout(topRow);

    auto* progRow = new QHBoxLayout();
    progRow->setSpacing(6);
    auto* bar = new QProgressBar(container);
    bar->setObjectName(QStringLiteral("progressBar"));
    bar->setRange(0, 100);
    bar->setTextVisible(false);
    bar->setFixedHeight(6);
    bar->setValue(static_cast<int>(task.progressPercent + 0.5));

    auto* pctLbl = new QLabel(QStringLiteral("%1%").arg(static_cast<int>(task.progressPercent + 0.5)), container);
    pctLbl->setObjectName(QStringLiteral("pctLbl"));
    pctLbl->setStyleSheet(QStringLiteral("color:#94a3b8; font-family:Consolas, monospace; font-size:11px;"));
    pctLbl->setFixedWidth(34);
    pctLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    progRow->addWidget(bar, 1);
    progRow->addWidget(pctLbl);
    layout->addLayout(progRow);

    QString detail = task.errorMessage;
    if (detail.isEmpty() && task.status == TaskStatus::Running) {
        detail = task.speedText.isEmpty() ? QStringLiteral("准备中...") : QStringLiteral("速率: %1").arg(task.speedText);
        if (task.etaSeconds.has_value()) {
            detail += QStringLiteral(" | 剩余 %1s").arg(*task.etaSeconds);
        }
    } else if (detail.isEmpty() && task.status == TaskStatus::Completed) {
        detail = QDir::toNativeSeparators(task.outputPath);
    }

    auto* detailLbl = new QLabel(detail, container);
    detailLbl->setObjectName(QStringLiteral("detailLbl"));
    detailLbl->setStyleSheet(QStringLiteral("color: #8b95a5; font-size: 11px;"));
    detailLbl->setTextFormat(Qt::PlainText);
    detailLbl->setWordWrap(false);
    detailLbl->setMinimumWidth(40);
    detailLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    detailLbl->setToolTip(detail);

    if (task.status == TaskStatus::Completed) {
        // Show full-width output path row, then left-align action buttons cleanly below it
        layout->addWidget(detailLbl);

        auto* actionRow = new QHBoxLayout();
        actionRow->setSpacing(6);

        auto* btnLoadLib = new QPushButton(QStringLiteral("载入媒体库"), container);
        btnLoadLib->setFixedHeight(22);
        btnLoadLib->setStyleSheet(QStringLiteral("padding: 1px 8px; font-size: 11px;"));
        btnLoadLib->setToolTip(QStringLiteral("将该成品加入左侧媒体库并立即载入查看声波与试听"));
        connect(btnLoadLib, &QPushButton::clicked, this, [this, out = task.outputPath]() {
            emit loadOutputToLibraryRequested(out);
        });

        auto* btnOpen = new QPushButton(QStringLiteral("定位文件夹"), container);
        btnOpen->setFixedHeight(22);
        btnOpen->setStyleSheet(QStringLiteral("padding: 1px 8px; font-size: 11px;"));
        btnOpen->setToolTip(QStringLiteral("在文件管理器中打开所在文件夹并选中该文件"));
        connect(btnOpen, &QPushButton::clicked, this, [this, out = task.outputPath]() {
            emit openOutputFolderRequested(out);
        });

        actionRow->addWidget(btnLoadLib);
        actionRow->addWidget(btnOpen);
        actionRow->addStretch(1);
        layout->addLayout(actionRow);
    } else {
        auto* bottomRow = new QHBoxLayout();
        bottomRow->addWidget(detailLbl, 1);

        if (task.status == TaskStatus::Queued || task.status == TaskStatus::Running) {
            auto* btnCancel = new QPushButton(QStringLiteral("取消"), container);
            btnCancel->setFixedHeight(22);
            connect(btnCancel, &QPushButton::clicked, this, [this, id = task.taskId]() {
                emit cancelTaskRequested(id);
            });
            bottomRow->addWidget(btnCancel);
        } else {
            auto* btnRetry = new QPushButton(QStringLiteral("重试"), container);
            btnRetry->setFixedHeight(22);
            connect(btnRetry, &QPushButton::clicked, this, [this, id = task.taskId]() {
                emit retryTaskRequested(id);
            });
            auto* btnDel = new QPushButton(QStringLiteral("移除"), container);
            btnDel->setFixedHeight(22);
            connect(btnDel, &QPushButton::clicked, this, [this, id = task.taskId]() {
                emit removeTaskRequested(id);
            });
            bottomRow->addWidget(btnRetry);
            bottomRow->addWidget(btnDel);
        }

        layout->addLayout(bottomRow);
    }
    return container;
}

void MediaQueuePanel::refreshQueue(const std::vector<ConvertTask>& tasks) {
    m_queueList->clear();
    m_taskItems.clear();

    int activeOrPending = 0;
    for (const ConvertTask& t : tasks) {
        if (t.status == TaskStatus::Queued || t.status == TaskStatus::Running) {
            ++activeOrPending;
        }
        auto* item = new QListWidgetItem(m_queueList);
        QWidget* widget = createTaskItemWidget(t);
        item->setSizeHint(widget->sizeHint());
        m_queueList->addItem(item);
        m_queueList->setItemWidget(item, widget);
        m_taskItems.insert(t.taskId, item);
    }

    m_tabs->setTabText(1, QStringLiteral("转换队列 (%1)").arg(tasks.size()));
    if (activeOrPending > 0) {
        m_tabs->setTabText(1, QStringLiteral("转换队列 (%1/%2)").arg(activeOrPending).arg(tasks.size()));
    }
}

void MediaQueuePanel::updateSingleTask(const ConvertTask& task) {
    if (!m_taskItems.contains(task.taskId)) {
        return;
    }
    QListWidgetItem* item = m_taskItems.value(task.taskId);
    QWidget* oldWidget = m_queueList->itemWidget(item);
    if (!oldWidget) {
        return;
    }

    if (task.status == TaskStatus::Running) {
        if (auto* bar = oldWidget->findChild<QProgressBar*>(QStringLiteral("progressBar"))) {
            bar->setValue(static_cast<int>(task.progressPercent + 0.5));
        }
        if (auto* pctLbl = oldWidget->findChild<QLabel*>(QStringLiteral("pctLbl"))) {
            pctLbl->setText(QStringLiteral("%1%").arg(static_cast<int>(task.progressPercent + 0.5)));
        }
        if (auto* detailLbl = oldWidget->findChild<QLabel*>(QStringLiteral("detailLbl"))) {
            QString detail = task.speedText.isEmpty()
                ? QStringLiteral("处理中...")
                : QStringLiteral("速率: %1").arg(task.speedText);
            if (task.etaSeconds.has_value()) {
                detail += QStringLiteral(" | 剩余 %1s").arg(*task.etaSeconds);
            }
            detailLbl->setText(detail);
        }
        if (auto* stateLbl = oldWidget->findChild<QLabel*>(QStringLiteral("stateLbl"))) {
            stateLbl->setText(statusLabel(task.status));
            stateLbl->setStyleSheet(QStringLiteral("background:#0c4a6e; color:#7dd3fc; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;"));
        }
    } else {
        // State transition changes action buttons -> rebuild item widget cleanly
        QWidget* newWidget = createTaskItemWidget(task);
        item->setSizeHint(newWidget->sizeHint());
        m_queueList->setItemWidget(item, newWidget);
    }
}

} // namespace mm
