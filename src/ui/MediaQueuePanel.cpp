#include "MediaQueuePanel.hpp"
#include "StudioIcons.hpp"
#include "ThemePalette.hpp"

#include <QAbstractButton>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>
#include <algorithm>

namespace mm {

namespace {
class ElidedLabel final : public QLabel {
public:
    explicit ElidedLabel(const QString& text,
                         Qt::TextElideMode mode = Qt::ElideMiddle,
                         QWidget* parent = nullptr)
        : QLabel(text, parent), m_elideMode(mode) {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(24);
    }

    QSize sizeHint() const override {
        return QSize(40, QLabel::sizeHint().height());
    }

    QSize minimumSizeHint() const override {
        return QSize(24, QLabel::minimumSizeHint().height());
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter p(this);
        const QRect cr = contentsRect();
        const QString elided = fontMetrics().elidedText(text(), m_elideMode, std::max(0, cr.width()));
        style()->drawItemText(&p, cr, alignment() | Qt::TextSingleLine, palette(), isEnabled(), elided, foregroundRole());
    }

private:
    Qt::TextElideMode m_elideMode = Qt::ElideMiddle;
};

QString formatCompactSize(qint64 bytes) {
    if (bytes <= 0) return {};
    if (bytes >= 1024LL * 1024 * 1024) {
        return QStringLiteral("%1 GB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
    }
    if (bytes >= 1024LL * 1024) {
        return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    }
    return QStringLiteral("%1 KB").arg(std::max<qint64>(1, bytes / 1024));
}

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

    m_mediaStack = new QStackedWidget(mediaTab);

    // Empty state guide card
    auto* emptyPage = new QWidget(m_mediaStack);
    auto* emptyLay = new QVBoxLayout(emptyPage);
    emptyLay->setContentsMargins(14, 24, 14, 24);
    emptyLay->setSpacing(10);
    emptyLay->addStretch(1);

    auto* emptyIcon = new QLabel(emptyPage);
    emptyIcon->setAlignment(Qt::AlignCenter);
    emptyIcon->setPixmap(mm::icons::importFile(QColor(QStringLiteral("#2563EB"))).pixmap(QSize(34, 34)));
    emptyIcon->setStyleSheet(QStringLiteral("background: transparent;"));
    m_emptyTitle = new QLabel(QStringLiteral("媒体库暂无素材"), emptyPage);
    m_emptyTitle->setAlignment(Qt::AlignCenter);
    m_emptyHint = new QLabel(QStringLiteral("拖拽视频 / 音频文件到窗口，或点击下方快速开始"), emptyPage);
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setWordWrap(true);

    auto* btnEmptyImport = new QPushButton(mm::icons::importFile(mm::theme::iconOnAccentColor()),
                                           QStringLiteral("导入视频 / 音频"), emptyPage);
    btnEmptyImport->setObjectName(QStringLiteral("primaryButton"));
    btnEmptyImport->setIconSize(QSize(14, 14));
    auto* btnEmptyOpenProj = new QPushButton(QStringLiteral("打开工程文件 (.mwb)"), emptyPage);
    connect(btnEmptyImport, &QPushButton::clicked, this, &MediaQueuePanel::importFilesRequested);
    connect(btnEmptyOpenProj, &QPushButton::clicked, this, &MediaQueuePanel::openProjectRequested);

    emptyLay->addWidget(emptyIcon);
    emptyLay->addWidget(m_emptyTitle);
    emptyLay->addWidget(m_emptyHint);
    emptyLay->addSpacing(6);
    emptyLay->addWidget(btnEmptyImport);
    emptyLay->addWidget(btnEmptyOpenProj);
    emptyLay->addStretch(2);
    m_mediaStack->addWidget(emptyPage);

    auto* libraryPage = new QWidget(m_mediaStack);
    auto* libraryLay = new QVBoxLayout(libraryPage);
    libraryLay->setContentsMargins(0, 0, 0, 0);
    libraryLay->setSpacing(5);

    m_editSearchMedia = new QLineEdit(libraryPage);
    m_editSearchMedia->setPlaceholderText(QStringLiteral("搜索媒体名称 / 编码..."));
    m_editSearchMedia->setClearButtonEnabled(true);
    m_editSearchMedia->setFixedHeight(26);
    libraryLay->addWidget(m_editSearchMedia);

    auto* filterToolsRow = new QHBoxLayout();
    filterToolsRow->setSpacing(6);
    auto* filterSeg = new QFrame(libraryPage);
    filterSeg->setObjectName(QStringLiteral("segFrame"));
    auto* filterSegLay = new QHBoxLayout(filterSeg);
    filterSegLay->setContentsMargins(2, 2, 2, 2);
    filterSegLay->setSpacing(2);

    m_filterKindGroup = new QButtonGroup(libraryPage);
    m_filterKindGroup->setExclusive(true);
    m_btnFilterAll = new QPushButton(QStringLiteral("全部"), filterSeg);
    m_btnFilterVideo = new QPushButton(QStringLiteral("视频"), filterSeg);
    m_btnFilterAudio = new QPushButton(QStringLiteral("音频"), filterSeg);
    int kIdx = 0;
    for (auto* btn : {m_btnFilterAll, m_btnFilterVideo, m_btnFilterAudio}) {
        btn->setObjectName(QStringLiteral("segButton"));
        btn->setCheckable(true);
        btn->setFixedHeight(20);
        m_filterKindGroup->addButton(btn, kIdx++);
        filterSegLay->addWidget(btn);
    }
    m_btnFilterAll->setChecked(true);
    filterToolsRow->addWidget(filterSeg);

    m_comboMediaSort = new QComboBox(libraryPage);
    m_comboMediaSort->setFixedHeight(22);
    m_comboMediaSort->addItem(QStringLiteral("默认"), 0);
    m_comboMediaSort->addItem(QStringLiteral("按名称"), 1);
    m_comboMediaSort->addItem(QStringLiteral("按时长"), 2);
    filterToolsRow->addStretch(1);
    filterToolsRow->addWidget(m_comboMediaSort);
    libraryLay->addLayout(filterToolsRow);

    m_mediaList = new QListWidget(libraryPage);
    m_mediaList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_mediaList->setAlternatingRowColors(true);
    m_mediaList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_mediaList->setContextMenuPolicy(Qt::CustomContextMenu);
    libraryLay->addWidget(m_mediaList, 1);

    m_mediaStack->addWidget(libraryPage);
    m_mediaStack->setCurrentIndex(0);
    mediaLayout->addWidget(m_mediaStack, 1);

    connect(m_editSearchMedia, &QLineEdit::textChanged, this, [this](const QString&) {
        rebuildFilteredMediaList();
    });
    connect(m_filterKindGroup, &QButtonGroup::idClicked, this, [this](int id) {
        m_mediaFilterKind = id;
        rebuildFilteredMediaList();
    });
    connect(m_comboMediaSort, &QComboBox::currentIndexChanged, this, [this](int) {
        rebuildFilteredMediaList();
    });

    connect(m_mediaList, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = m_mediaList->itemAt(pos);
        if (!item) return;
        const auto assetOpt = findAssetById(item->data(Qt::UserRole).toString());
        if (!assetOpt.has_value()) return;
        const MediaAsset& asset = *assetOpt;

        QMenu menu(this);
        const auto selected = selectedAssets();
        std::vector<MediaAsset> selectedVideos;
        std::vector<MediaAsset> selectedAudios;
        for (const auto& s : selected) {
            if (s.kind == MediaKind::Video) selectedVideos.push_back(s);
            if (s.hasAudio) selectedAudios.push_back(s);
        }
        if (selectedVideos.size() >= 2) {
            QAction* actMergeSelVid = menu.addAction(
                QStringLiteral("合并选中的 %1 个视频为一个视频...").arg(selectedVideos.size()));
            connect(actMergeSelVid, &QAction::triggered, this, [this, selectedVideos]() {
                emit mergeVideosRequested(selectedVideos);
            });
        }
        if (selectedAudios.size() >= 2) {
            QAction* actMergeSelAud = menu.addAction(
                QStringLiteral("合并选中的 %1 个音频/音轨为完整音频...").arg(selectedAudios.size()));
            connect(actMergeSelAud, &QAction::triggered, this, [this, selectedAudios]() {
                emit mergeAudiosRequested(selectedAudios);
            });
        }
        if (selected.size() > 1) {
            QAction* actEnqueueSel = menu.addAction(
                QStringLiteral("将选中的 %1 个媒体加入转换队列").arg(selected.size()));
            connect(actEnqueueSel, &QAction::triggered, this, [this, selected]() {
                emit batchEnqueueRequested(selected);
            });
            QAction* actRemoveSel = menu.addAction(
                QStringLiteral("从媒体库移除选中的 %1 项").arg(selected.size()));
            connect(actRemoveSel, &QAction::triggered, this, &MediaQueuePanel::onRemoveSelectedAsset);
            menu.addSeparator();
        }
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
    mediaBtns->setSpacing(5);
    m_btnBatchQueue = new QPushButton(QStringLiteral("全部加入队列"), mediaTab);
    m_btnBatchQueue->setObjectName(QStringLiteral("accentButton"));
    m_btnBatchQueue->setEnabled(false);
    m_btnRemoveAsset = new QPushButton(QStringLiteral("移除"), mediaTab);
    m_btnRemoveAsset->setEnabled(false);
    mediaBtns->addWidget(m_btnBatchQueue, 1);
    mediaBtns->addWidget(m_btnRemoveAsset);
    mediaLayout->addLayout(mediaBtns);

    auto* mergeBtns = new QHBoxLayout();
    mergeBtns->setSpacing(5);
    m_btnMergeVideos = new QPushButton(mm::icons::mergeVideos(mm::theme::iconNormalColor()),
                                       QStringLiteral("合并视频"), mediaTab);
    m_btnMergeVideos->setIconSize(QSize(13, 13));
    m_btnMergeVideos->setEnabled(false);
    m_btnMergeVideos->setToolTip(QStringLiteral("导入 2 个及以上视频后，可按顺序合并为一个完整视频"));

    m_btnMergeAudios = new QPushButton(mm::icons::mergeAudios(mm::theme::iconNormalColor()),
                                       QStringLiteral("合并音频"), mediaTab);
    m_btnMergeAudios->setIconSize(QSize(13, 13));
    m_btnMergeAudios->setEnabled(false);
    m_btnMergeAudios->setToolTip(QStringLiteral("导入 2 个及以上音频后，可按顺序合并为一条完整音频（支持交叉淡化过渡）"));

    mergeBtns->addWidget(m_btnMergeVideos, 1);
    mergeBtns->addWidget(m_btnMergeAudios, 1);
    mediaLayout->addLayout(mergeBtns);

    m_tabs->addTab(mediaTab, QStringLiteral("媒体库 (0)"));

    // Tab 2: Batch Queue
    auto* queueTab = new QWidget(this);
    auto* queueLayout = new QVBoxLayout(queueTab);
    queueLayout->setContentsMargins(6, 6, 6, 6);
    queueLayout->setSpacing(6);

    auto* filterRow = new QHBoxLayout();
    filterRow->setSpacing(6);
    filterRow->addWidget(new QLabel(QStringLiteral("筛选:"), queueTab));
    m_comboQueueFilter = new QComboBox(queueTab);
    m_comboQueueFilter->addItem(QStringLiteral("全部任务"), 0);
    m_comboQueueFilter->addItem(QStringLiteral("进行中 / 等待中"), 1);
    m_comboQueueFilter->addItem(QStringLiteral("已完成"), 2);
    m_comboQueueFilter->addItem(QStringLiteral("失败 / 已取消"), 3);
    connect(m_comboQueueFilter, &QComboBox::currentIndexChanged, this, [this](int) {
        rebuildFilteredQueueList();
    });
    filterRow->addWidget(m_comboQueueFilter, 1);
    queueLayout->addLayout(filterRow);

    m_queueList = new QListWidget(queueTab);
    m_queueList->setSelectionMode(QAbstractItemView::NoSelection);
    m_queueList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    queueLayout->addWidget(m_queueList, 1);

    auto* queueBtns = new QHBoxLayout();
    queueBtns->setSpacing(6);
    m_btnRetryFailed = new QPushButton(QStringLiteral("重试失败"), queueTab);
    m_btnRetryFailed->setEnabled(false);
    m_btnClearDone = new QPushButton(QStringLiteral("清理已完成"), queueTab);
    queueBtns->addWidget(m_btnRetryFailed);
    queueBtns->addWidget(m_btnClearDone, 1);
    queueLayout->addLayout(queueBtns);

    m_tabs->addTab(queueTab, QStringLiteral("转换队列 (0)"));

    connect(m_mediaList, &QListWidget::currentRowChanged,
            this, &MediaQueuePanel::onMediaSelectionChanged);
    connect(m_mediaList, &QListWidget::itemSelectionChanged,
            this, &MediaQueuePanel::updateMediaActionButtons);
    connect(m_btnRemoveAsset, &QPushButton::clicked,
            this, &MediaQueuePanel::onRemoveSelectedAsset);
    connect(m_btnBatchQueue, &QPushButton::clicked, this, [this]() {
        const auto selected = selectedAssets();
        if (selected.size() > 1) {
            emit batchEnqueueRequested(selected);
            return;
        }
        const auto vis = visibleAssets();
        if (!vis.empty()) {
            emit batchEnqueueRequested(vis);
        }
    });
    connect(m_btnMergeVideos, &QPushButton::clicked, this, [this]() {
        std::vector<MediaAsset> picked;
        for (const auto& s : selectedAssets()) {
            if (s.kind == MediaKind::Video) picked.push_back(s);
        }
        if (picked.size() >= 2) {
            emit mergeVideosRequested(picked);
            return;
        }
        const auto allVids = libraryVideos();
        if (allVids.size() >= 2) {
            emit mergeVideosRequested(allVids);
        }
    });
    connect(m_btnMergeAudios, &QPushButton::clicked, this, [this]() {
        std::vector<MediaAsset> picked;
        for (const auto& s : selectedAssets()) {
            if (s.hasAudio) picked.push_back(s);
        }
        if (picked.size() >= 2) {
            emit mergeAudiosRequested(picked);
            return;
        }
        const auto allAuds = libraryAudios();
        if (allAuds.size() >= 2) {
            emit mergeAudiosRequested(allAuds);
        }
    });
    connect(m_btnRetryFailed, &QPushButton::clicked,
            this, &MediaQueuePanel::retryAllFailedRequested);
    connect(m_btnClearDone, &QPushButton::clicked,
            this, &MediaQueuePanel::clearCompletedRequested);
    refreshThemeStyles();
}

void MediaQueuePanel::refreshThemeStyles() {
    const bool light = mm::theme::isLight();
    if (m_emptyTitle) {
        m_emptyTitle->setStyleSheet(
            QStringLiteral("font-size: 13px; font-weight: 700; color: %1; background: transparent;")
                .arg(mm::theme::textPrimaryHex(light)));
    }
    if (m_emptyHint) {
        m_emptyHint->setStyleSheet(
            QStringLiteral("font-size: 11px; color: %1; background: transparent;")
                .arg(mm::theme::textMutedHex(light)));
    }
    if (m_btnMergeVideos) {
        m_btnMergeVideos->setIcon(mm::icons::mergeVideos(mm::theme::iconNormalColor(light)));
    }
    if (m_btnMergeAudios) {
        m_btnMergeAudios->setIcon(mm::icons::mergeAudios(mm::theme::iconNormalColor(light)));
    }
    for (int i = 0; i < m_mediaList->count(); ++i) {
        if (QListWidgetItem* it = m_mediaList->item(i)) {
            const auto assetOpt = findAssetById(it->data(Qt::UserRole).toString());
            if (!assetOpt.has_value()) continue;
            QWidget* refreshed = createMediaItemWidget(*assetOpt);
            it->setSizeHint(QSize(0, std::max(56, refreshed->sizeHint().height())));
            m_mediaList->setItemWidget(it, refreshed);
        }
    }
    rebuildFilteredQueueList();
}

void MediaQueuePanel::syncMediaEmptyState() {
    if (m_mediaStack) {
        m_mediaStack->setCurrentIndex(m_assets.empty() ? 0 : 1);
    }
    m_tabs->setTabText(0, QStringLiteral("媒体库 (%1)").arg(m_assets.size()));
    updateMediaActionButtons();
}

void MediaQueuePanel::clearAssets() {
    QSignalBlocker blk(m_mediaList);
    m_assets.clear();
    m_thumbs.clear();
    m_mediaList->clear();
    syncMediaEmptyState();
}

void MediaQueuePanel::setMediaSearchFilter(const QString& text, int kindFilter) {
    if (kindFilter >= 0 && kindFilter <= 2) {
        m_mediaFilterKind = kindFilter;
        if (QAbstractButton* btn = m_filterKindGroup ? m_filterKindGroup->button(kindFilter) : nullptr) {
            btn->setChecked(true);
        }
    }
    if (m_editSearchMedia && m_editSearchMedia->text() != text) {
        QSignalBlocker blk(m_editSearchMedia);
        m_editSearchMedia->setText(text);
    }
    rebuildFilteredMediaList();
}

int MediaQueuePanel::visibleAssetCount() const {
    return m_mediaList ? m_mediaList->count() : 0;
}

std::optional<MediaAsset> MediaQueuePanel::findAssetById(const QString& id) const {
    for (const auto& a : m_assets) {
        if (a.id == id) return a;
    }
    return std::nullopt;
}

std::vector<MediaAsset> MediaQueuePanel::visibleAssets() const {
    const QString query = m_editSearchMedia ? m_editSearchMedia->text().trimmed() : QString();
    std::vector<MediaAsset> out;
    out.reserve(m_assets.size());
    for (const auto& a : m_assets) {
        if (m_mediaFilterKind == 1 && a.kind != MediaKind::Video) continue;
        if (m_mediaFilterKind == 2 && a.kind == MediaKind::Video) continue;
        if (!query.isEmpty()) {
            bool matched = a.fileName.contains(query, Qt::CaseInsensitive) ||
                           a.filePath.contains(query, Qt::CaseInsensitive);
            if (!matched && a.videoTrack.has_value()) {
                matched = a.videoTrack->codecName.contains(query, Qt::CaseInsensitive);
            }
            if (!matched && !a.audioTracks.empty()) {
                matched = a.audioTracks.front().codecName.contains(query, Qt::CaseInsensitive);
            }
            if (!matched) continue;
        }
        out.push_back(a);
    }

    const int sortMode = m_comboMediaSort ? m_comboMediaSort->currentData().toInt() : 0;
    if (sortMode == 1) {
        std::sort(out.begin(), out.end(), [](const MediaAsset& x, const MediaAsset& y) {
            return QString::localeAwareCompare(x.fileName, y.fileName) < 0;
        });
    } else if (sortMode == 2) {
        std::sort(out.begin(), out.end(), [](const MediaAsset& x, const MediaAsset& y) {
            return x.durationSec > y.durationSec;
        });
    }
    return out;
}

void MediaQueuePanel::rebuildFilteredMediaList(const QString& selectAssetId) {
    if (!m_mediaList) return;
    QString targetId = selectAssetId;
    if (targetId.isEmpty()) {
        if (const auto cur = currentAsset()) {
            targetId = cur->id;
        }
    }

    const auto visible = visibleAssets();
    int targetRow = -1;
    {
        QSignalBlocker blk(m_mediaList);
        m_mediaList->clear();
        for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
            const auto& asset = visible[static_cast<std::size_t>(i)];
            auto* item = new QListWidgetItem();
            item->setData(Qt::UserRole, asset.id);
            item->setToolTip(asset.filePath);
            QWidget* widget = createMediaItemWidget(asset);
            item->setSizeHint(QSize(0, std::max(56, widget->sizeHint().height())));
            m_mediaList->addItem(item);
            m_mediaList->setItemWidget(item, widget);
            if (!targetId.isEmpty() && asset.id == targetId) {
                targetRow = i;
            }
        }
    }

    syncMediaEmptyState();
    if (targetRow >= 0) {
        m_mediaList->setCurrentRow(targetRow);
    } else {
        if (m_mediaList->count() > 0) {
            QSignalBlocker blk(m_mediaList);
            m_mediaList->setCurrentRow(0);
        }
        updateMediaActionButtons();
    }
}

std::vector<MediaAsset> MediaQueuePanel::libraryVideos() const {
    std::vector<MediaAsset> vids;
    for (const auto& a : m_assets) {
        if (a.kind == MediaKind::Video) {
            vids.push_back(a);
        }
    }
    return vids;
}

std::vector<MediaAsset> MediaQueuePanel::libraryAudios() const {
    std::vector<MediaAsset> auds;
    for (const auto& a : m_assets) {
        if (a.kind == MediaKind::Audio && a.hasAudio) {
            auds.push_back(a);
        }
    }
    return auds;
}

void MediaQueuePanel::updateMediaActionButtons() {
    const auto selected = selectedAssets();
    const int visCount = m_mediaList ? m_mediaList->count() : 0;
    int selectedVideoCount = 0;
    int selectedAudioCount = 0;
    for (const auto& s : selected) {
        if (s.kind == MediaKind::Video) ++selectedVideoCount;
        if (s.kind == MediaKind::Audio && s.hasAudio) ++selectedAudioCount;
    }
    const int totalVideoCount = static_cast<int>(libraryVideos().size());
    const int totalAudioCount = static_cast<int>(libraryAudios().size());

    if (m_btnBatchQueue) {
        if (selected.size() > 1) {
            m_btnBatchQueue->setText(QStringLiteral("选中 %1 项加入队列").arg(selected.size()));
            m_btnBatchQueue->setEnabled(true);
        } else if (visCount < static_cast<int>(m_assets.size())) {
            m_btnBatchQueue->setText(QStringLiteral("筛选 %1 项加入队列").arg(visCount));
            m_btnBatchQueue->setEnabled(visCount > 0);
        } else {
            m_btnBatchQueue->setText(QStringLiteral("全部加入队列"));
            m_btnBatchQueue->setEnabled(!m_assets.empty());
        }
    }
    if (m_btnMergeVideos) {
        if (selectedVideoCount >= 2) {
            m_btnMergeVideos->setText(QStringLiteral("合选视频(%1)").arg(selectedVideoCount));
            m_btnMergeVideos->setEnabled(true);
        } else if (totalVideoCount >= 2) {
            m_btnMergeVideos->setText(QStringLiteral("合并视频(%1)").arg(totalVideoCount));
            m_btnMergeVideos->setEnabled(true);
        } else {
            m_btnMergeVideos->setText(QStringLiteral("合并视频(≥2)"));
            m_btnMergeVideos->setEnabled(false);
        }
    }
    if (m_btnMergeAudios) {
        if (selectedAudioCount >= 2) {
            m_btnMergeAudios->setText(QStringLiteral("合选音频(%1)").arg(selectedAudioCount));
            m_btnMergeAudios->setEnabled(true);
        } else if (totalAudioCount >= 2) {
            m_btnMergeAudios->setText(QStringLiteral("合并音频(%1)").arg(totalAudioCount));
            m_btnMergeAudios->setEnabled(true);
        } else {
            m_btnMergeAudios->setText(QStringLiteral("合并音频(≥2)"));
            m_btnMergeAudios->setEnabled(false);
        }
    }
    if (m_btnRemoveAsset) {
        if (selected.size() > 1) {
            m_btnRemoveAsset->setText(QStringLiteral("移除 (%1)").arg(selected.size()));
            m_btnRemoveAsset->setEnabled(true);
        } else {
            m_btnRemoveAsset->setText(QStringLiteral("移除"));
            m_btnRemoveAsset->setEnabled(currentAsset().has_value());
        }
    }
}

void MediaQueuePanel::addOrSelectAsset(const MediaAsset& asset, bool selectInList, const QImage& thumbnail) {
    if (!thumbnail.isNull()) {
        m_thumbs.insert(asset.id, thumbnail);
    }
    QString effectiveId = asset.id;
    bool updatedExisting = false;
    for (auto& existing : m_assets) {
        if (isSameMediaPath(existing.filePath, asset.filePath)) {
            effectiveId = asset.id;
            existing = asset;
            updatedExisting = true;
            break;
        }
    }
    if (!updatedExisting) {
        m_assets.push_back(asset);
    }

    // If caller wants this item selected, make sure it is not hidden by an active search/filter.
    if (selectInList) {
        const auto visBefore = visibleAssets();
        const bool isVis = std::any_of(visBefore.begin(), visBefore.end(),
                                       [&](const MediaAsset& a) { return a.id == effectiveId; });
        if (!isVis) {
            m_mediaFilterKind = 0;
            if (m_btnFilterAll) m_btnFilterAll->setChecked(true);
            if (m_editSearchMedia) {
                QSignalBlocker blk(m_editSearchMedia);
                m_editSearchMedia->clear();
            }
        }
    }

    rebuildFilteredMediaList(selectInList ? effectiveId : QString());
}

QWidget* MediaQueuePanel::createMediaItemWidget(const MediaAsset& asset) {
    auto* card = new QWidget(m_mediaList);
    card->setObjectName(QStringLiteral("mediaItemCard"));
    card->setStyleSheet(QStringLiteral("#mediaItemCard { background: transparent; }"));
    auto* outerRow = new QHBoxLayout(card);
    outerRow->setContentsMargins(6, 5, 8, 5);
    outerRow->setSpacing(8);

    const bool light = mm::theme::isLight();
    const bool isVideo = (asset.kind == MediaKind::Video);
    auto* thumbLbl = new QLabel(card);
    thumbLbl->setFixedSize(56, 36);
    thumbLbl->setAlignment(Qt::AlignCenter);
    const QImage thumb = m_thumbs.value(asset.id);
    if (!thumb.isNull()) {
        thumbLbl->setPixmap(QPixmap::fromImage(thumb).scaled(
            thumbLbl->size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        thumbLbl->setStyleSheet(
            light ? QStringLiteral("border: 1px solid #cbd5e1; border-radius: 4px; background: #e2e8f0;")
                  : QStringLiteral("border: 1px solid #2b3548; border-radius: 4px; background: #0b0e14;"));
    } else {
        thumbLbl->setText(isVideo ? QStringLiteral("VID") : QStringLiteral("♪"));
        if (light) {
            thumbLbl->setStyleSheet(
                isVideo
                    ? QStringLiteral("background:#e0e7ff; color:#3730a3; border:1px solid #a5b4fc; border-radius:4px; font-size:10px; font-weight:700;")
                    : QStringLiteral("background:#ccfbf1; color:#0f766e; border:1px solid #5eead4; border-radius:4px; font-size:14px; font-weight:700;"));
        } else {
            thumbLbl->setStyleSheet(
                isVideo
                    ? QStringLiteral("background:#1e1b4b; color:#a5b4fc; border:1px solid #4338ca; border-radius:4px; font-size:10px; font-weight:700;")
                    : QStringLiteral("background:#042f2e; color:#5eead4; border:1px solid #0f766e; border-radius:4px; font-size:14px; font-weight:700;"));
        }
    }
    outerRow->addWidget(thumbLbl);

    auto* lay = new QVBoxLayout();
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(3);

    auto* top = new QHBoxLayout();
    top->setSpacing(5);

    auto* nameLbl = new ElidedLabel(asset.fileName, Qt::ElideMiddle, card);
    nameLbl->setStyleSheet(
        QStringLiteral("font-size:12px; font-weight:600; color:%1;").arg(mm::theme::textPrimaryHex(light)));
    nameLbl->setToolTip(asset.filePath);

    auto* durLbl = new QLabel(formatTimeShort(asset.durationSec), card);
    durLbl->setStyleSheet(
        QStringLiteral("color:%1; font-family:Consolas, monospace; font-size:11px; font-weight:600;")
            .arg(mm::theme::accentSkyHex(light)));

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

    auto* subLbl = new ElidedLabel(specs.join(QStringLiteral(" · ")), Qt::ElideRight, card);
    subLbl->setStyleSheet(
        QStringLiteral("color:%1; font-size:11px;").arg(mm::theme::textMutedHex(light)));
    lay->addWidget(subLbl);

    outerRow->addLayout(lay, 1);
    return card;
}

std::optional<MediaAsset> MediaQueuePanel::currentAsset() const {
    if (!m_mediaList) return std::nullopt;
    QListWidgetItem* item = m_mediaList->currentItem();
    if (!item) return std::nullopt;
    return findAssetById(item->data(Qt::UserRole).toString());
}

std::vector<MediaAsset> MediaQueuePanel::selectedAssets() const {
    std::vector<MediaAsset> out;
    if (!m_mediaList) return out;
    for (QListWidgetItem* item : m_mediaList->selectedItems()) {
        if (const auto asset = findAssetById(item->data(Qt::UserRole).toString())) {
            out.push_back(*asset);
        }
    }
    return out;
}

void MediaQueuePanel::onMediaSelectionChanged() {
    const auto cur = currentAsset();
    updateMediaActionButtons();
    if (cur.has_value()) {
        emit assetSelected(cur->id);
    }
}

void MediaQueuePanel::onRemoveSelectedAsset() {
    const auto selected = selectedAssets();
    QStringList removeIds;
    for (const auto& a : selected) {
        removeIds.append(a.id);
    }
    if (removeIds.isEmpty()) {
        if (const auto cur = currentAsset()) {
            removeIds.append(cur->id);
        }
    }
    if (removeIds.isEmpty()) return;

    m_assets.erase(std::remove_if(m_assets.begin(), m_assets.end(),
                                  [&](const MediaAsset& a) { return removeIds.contains(a.id); }),
                   m_assets.end());
    for (const QString& id : removeIds) {
        m_thumbs.remove(id);
    }

    rebuildFilteredMediaList();
    if (removeIds.size() == 1) {
        emit assetRemoved(removeIds.first());
    } else {
        emit assetsRemoved(removeIds);
    }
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
    case TaskStatus::Completed: return QStringLiteral("✓ 已完成");
    case TaskStatus::Failed:    return QStringLiteral("✕ 失败");
    case TaskStatus::Cancelled: return QStringLiteral("已取消");
    }
    return {};
}

QWidget* MediaQueuePanel::createTaskItemWidget(const ConvertTask& task) {
    auto* container = new QWidget(m_queueList);
    container->setObjectName(QStringLiteral("taskItemCard"));
    container->setStyleSheet(QStringLiteral("#taskItemCard { background: transparent; }"));
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(8, 7, 8, 7);
    layout->setSpacing(5);

    const bool light = mm::theme::isLight();

    QString targetTag = QFileInfo(task.outputPath).suffix().toUpper();
    if (task.preset.exportMode == ExportMode::VideoTrimCopy) targetTag = QStringLiteral("快剪 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoTranscodeTransform) targetTag = QStringLiteral("精转 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoMute) targetTag = QStringLiteral("静音 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoMuxAudio) targetTag = QStringLiteral("合成 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoBurnSubtitles) targetTag = QStringLiteral("烧录 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoSoftSubtitles) targetTag = QStringLiteral("软字 ") + targetTag;
    else if (task.preset.exportMode == ExportMode::VideoToGif) targetTag = QStringLiteral("GIF 动图");
    else if (task.preset.exportMode == ExportMode::ConcatKeepAudio ||
             task.preset.exportMode == ExportMode::ConcatKeepVideo) targetTag = QStringLiteral("拼合 ") + targetTag;

    // Row 1: Left-pinned status badge + target format tag + right-aligned metric (always 100% visible!)
    auto* headerRow = new QHBoxLayout();
    headerRow->setSpacing(6);

    auto* stateLbl = new QLabel(statusLabel(task.status), container);
    stateLbl->setObjectName(QStringLiteral("stateLbl"));
    QString badgeStyle = light
        ? QStringLiteral("background:#ECE9E0; color:#505662; border:1px solid #D6D2C7; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;")
        : QStringLiteral("background:#1D2129; color:#9BA3B4; border:1px solid #2C3340; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    if (task.status == TaskStatus::Running) {
        badgeStyle = light
            ? QStringLiteral("background:#E5EEFA; color:#1E5FAF; border:1px solid #B6CEF0; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;")
            : QStringLiteral("background:#162B4D; color:#7BB4FA; border:1px solid #26487D; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    } else if (task.status == TaskStatus::Completed) {
        badgeStyle = light
            ? QStringLiteral("background:#E6F2EE; color:#125C4D; border:1px solid #96C8B9; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;")
            : QStringLiteral("background:#15312A; color:#5CC9A7; border:1px solid #24574A; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    } else if (task.status == TaskStatus::Failed) {
        badgeStyle = light
            ? QStringLiteral("background:#FBEAE9; color:#B42318; border:1px solid #E5ABA7; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;")
            : QStringLiteral("background:#3A181D; color:#F28B82; border:1px solid #6E2932; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;");
    }
    stateLbl->setStyleSheet(badgeStyle);

    auto* tagLbl = new QLabel(targetTag.isEmpty() ? QStringLiteral("输出") : targetTag, container);
    tagLbl->setStyleSheet(
        light
            ? QStringLiteral("background:#f1f5f9; color:#334155; border:1px solid #cbd5e1; border-radius:4px; padding:1px 5px; font-size:10px; font-weight:600;")
            : QStringLiteral("background:#1a2232; color:#cbd5e1; border:1px solid #2b364a; border-radius:4px; padding:1px 5px; font-size:10px; font-weight:600;"));

    QString rightMetric;
    if (task.status == TaskStatus::Completed) {
        const QFileInfo outFi(task.outputPath);
        rightMetric = outFi.exists() ? formatCompactSize(outFi.size()) : QStringLiteral("100%");
    } else if (task.status == TaskStatus::Running || task.status == TaskStatus::Queued) {
        rightMetric = QStringLiteral("%1%").arg(static_cast<int>(task.progressPercent + 0.5));
    }
    auto* pctLbl = new QLabel(rightMetric, container);
    pctLbl->setObjectName(QStringLiteral("pctLbl"));
    pctLbl->setStyleSheet(
        QStringLiteral("color:%1; font-family:Consolas, monospace; font-size:11px; font-weight:600;")
            .arg(task.status == TaskStatus::Running ? mm::theme::accentSkyHex(light)
                                                    : mm::theme::textSecondaryHex(light)));
    pctLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    headerRow->addWidget(stateLbl);
    headerRow->addWidget(tagLbl);
    headerRow->addStretch(1);
    headerRow->addWidget(pctLbl);
    layout->addLayout(headerRow);

    // Row 2: Auto-elided filename (middle ellipsis preserves start + suffix, never overflows panel!)
    const QFileInfo outFi(task.outputPath);
    const QString displayName = (task.status == TaskStatus::Completed && !outFi.fileName().isEmpty())
                                    ? outFi.fileName()
                                    : task.sourceName;
    auto* nameLbl = new ElidedLabel(displayName, Qt::ElideMiddle, container);
    nameLbl->setStyleSheet(
        QStringLiteral("font-weight: 600; font-size: 12px; color: %1;").arg(mm::theme::textPrimaryHex(light)));
    const QString fullTip = QStringLiteral("源文件：%1\n输出路径：%2")
                                .arg(task.sourceName, QDir::toNativeSeparators(task.outputPath));
    nameLbl->setToolTip(fullTip);
    layout->addWidget(nameLbl);

    // Row 3: State-specific clean footer
    if (task.status == TaskStatus::Completed) {
        auto* actionRow = new QHBoxLayout();
        actionRow->setSpacing(6);

        auto* btnLoadLib = new QPushButton(QStringLiteral("载入媒体库"), container);
        btnLoadLib->setFixedHeight(22);
        btnLoadLib->setStyleSheet(QStringLiteral("padding: 1px 8px; font-size: 11px;"));
        btnLoadLib->setToolTip(QStringLiteral("将该成品加入左侧媒体库并立即载入查看声波与试听\n%1")
                                   .arg(QDir::toNativeSeparators(task.outputPath)));
        connect(btnLoadLib, &QPushButton::clicked, this, [this, out = task.outputPath]() {
            emit loadOutputToLibraryRequested(out);
        });

        auto* btnOpen = new QPushButton(QStringLiteral("定位文件夹"), container);
        btnOpen->setFixedHeight(22);
        btnOpen->setStyleSheet(QStringLiteral("padding: 1px 8px; font-size: 11px;"));
        btnOpen->setToolTip(QStringLiteral("在文件管理器中打开所在文件夹并选中该文件\n%1")
                                .arg(QDir::toNativeSeparators(task.outputPath)));
        connect(btnOpen, &QPushButton::clicked, this, [this, out = task.outputPath]() {
            emit openOutputFolderRequested(out);
        });

        auto* btnDel = new QPushButton(QStringLiteral("×"), container);
        btnDel->setFixedSize(22, 22);
        btnDel->setStyleSheet(QStringLiteral("padding: 0px; font-size: 13px;"));
        btnDel->setToolTip(QStringLiteral("从队列记录中移除（不会删除本地成品文件）"));
        connect(btnDel, &QPushButton::clicked, this, [this, id = task.taskId]() {
            emit removeTaskRequested(id);
        });

        actionRow->addWidget(btnLoadLib);
        actionRow->addWidget(btnOpen);
        actionRow->addStretch(1);
        actionRow->addWidget(btnDel);
        layout->addLayout(actionRow);
    } else if (task.status == TaskStatus::Queued || task.status == TaskStatus::Running) {
        auto* bar = new QProgressBar(container);
        bar->setObjectName(QStringLiteral("progressBar"));
        bar->setRange(0, 100);
        bar->setTextVisible(false);
        bar->setFixedHeight(5);
        bar->setValue(static_cast<int>(task.progressPercent + 0.5));
        layout->addWidget(bar);

        QString detail = task.status == TaskStatus::Queued
                             ? QStringLiteral("排队等待空闲线程...")
                             : (task.speedText.isEmpty() ? QStringLiteral("正在准备编码...")
                                                         : QStringLiteral("速率: %1").arg(task.speedText));
        if (task.status == TaskStatus::Running && task.etaSeconds.has_value()) {
            detail += QStringLiteral(" · 剩余 %1s").arg(*task.etaSeconds);
        }

        auto* bottomRow = new QHBoxLayout();
        bottomRow->setSpacing(6);
        auto* detailLbl = new ElidedLabel(detail, Qt::ElideRight, container);
        detailLbl->setObjectName(QStringLiteral("detailLbl"));
        detailLbl->setStyleSheet(
            QStringLiteral("color: %1; font-size: 11px;").arg(mm::theme::textMutedHex(light)));
        detailLbl->setToolTip(detail);

        auto* btnCancel = new QPushButton(QStringLiteral("取消"), container);
        btnCancel->setFixedHeight(22);
        btnCancel->setStyleSheet(QStringLiteral("padding: 1px 8px; font-size: 11px;"));
        connect(btnCancel, &QPushButton::clicked, this, [this, id = task.taskId]() {
            emit cancelTaskRequested(id);
        });

        bottomRow->addWidget(detailLbl, 1);
        bottomRow->addWidget(btnCancel);
        layout->addLayout(bottomRow);
    } else {
        const QString errText = task.errorMessage.isEmpty()
                                    ? (task.status == TaskStatus::Cancelled ? QStringLiteral("任务已手动取消")
                                                                            : QStringLiteral("转码失败，请重试或检查日志"))
                                    : task.errorMessage;
        auto* bottomRow = new QHBoxLayout();
        bottomRow->setSpacing(6);
        auto* detailLbl = new ElidedLabel(errText, Qt::ElideRight, container);
        detailLbl->setObjectName(QStringLiteral("detailLbl"));
        detailLbl->setStyleSheet(
            QStringLiteral("color: %1; font-size: 11px;")
                .arg(task.status == TaskStatus::Failed ? mm::theme::accentDangerHex(light)
                                                       : mm::theme::textMutedHex(light)));
        detailLbl->setToolTip(errText);

        auto* btnRetry = new QPushButton(QStringLiteral("重试"), container);
        btnRetry->setFixedHeight(22);
        btnRetry->setStyleSheet(QStringLiteral("padding: 1px 8px; font-size: 11px;"));
        connect(btnRetry, &QPushButton::clicked, this, [this, id = task.taskId]() {
            emit retryTaskRequested(id);
        });
        auto* btnDel = new QPushButton(QStringLiteral("移除"), container);
        btnDel->setFixedHeight(22);
        btnDel->setStyleSheet(QStringLiteral("padding: 1px 8px; font-size: 11px;"));
        connect(btnDel, &QPushButton::clicked, this, [this, id = task.taskId]() {
            emit removeTaskRequested(id);
        });

        bottomRow->addWidget(detailLbl, 1);
        bottomRow->addWidget(btnRetry);
        bottomRow->addWidget(btnDel);
        layout->addLayout(bottomRow);
    }
    return container;
}

void MediaQueuePanel::refreshQueue(const std::vector<ConvertTask>& tasks) {
    m_lastTasks = tasks;
    rebuildFilteredQueueList();
}

void MediaQueuePanel::rebuildFilteredQueueList() {
    m_queueList->clear();
    m_taskItems.clear();

    const int filterMode = m_comboQueueFilter ? m_comboQueueFilter->currentData().toInt() : 0;
    int activeOrPending = 0;
    int failedOrCancelled = 0;
    for (const ConvertTask& t : m_lastTasks) {
        if (t.status == TaskStatus::Queued || t.status == TaskStatus::Running) {
            ++activeOrPending;
        }
        if (t.status == TaskStatus::Failed || t.status == TaskStatus::Cancelled) {
            ++failedOrCancelled;
        }

        bool showItem = true;
        if (filterMode == 1) {
            showItem = (t.status == TaskStatus::Queued || t.status == TaskStatus::Running);
        } else if (filterMode == 2) {
            showItem = (t.status == TaskStatus::Completed);
        } else if (filterMode == 3) {
            showItem = (t.status == TaskStatus::Failed || t.status == TaskStatus::Cancelled);
        }
        if (!showItem) {
            continue;
        }

        auto* item = new QListWidgetItem(m_queueList);
        QWidget* widget = createTaskItemWidget(t);
        item->setSizeHint(QSize(0, widget->sizeHint().height()));
        m_queueList->addItem(item);
        m_queueList->setItemWidget(item, widget);
        m_taskItems.insert(t.taskId, item);
    }

    if (m_btnRetryFailed) {
        m_btnRetryFailed->setEnabled(failedOrCancelled > 0);
    }
    m_tabs->setTabText(1, QStringLiteral("转换队列 (%1)").arg(m_lastTasks.size()));
    if (activeOrPending > 0) {
        m_tabs->setTabText(1, QStringLiteral("转换队列 (%1/%2)").arg(activeOrPending).arg(m_lastTasks.size()));
    }
}

void MediaQueuePanel::updateSingleTask(const ConvertTask& task) {
    for (auto& existing : m_lastTasks) {
        if (existing.taskId == task.taskId) {
            existing = task;
            break;
        }
    }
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
            const QString detail = task.speedText.isEmpty()
                ? QStringLiteral("正在处理...")
                : (task.speedText.startsWith(QStringLiteral("Pass"))
                       ? task.speedText
                       : QStringLiteral("速率: %1").arg(task.speedText));
            QString fullDetail = detail;
            if (task.etaSeconds.has_value()) {
                fullDetail += QStringLiteral(" · 剩余 %1s").arg(*task.etaSeconds);
            }
            detailLbl->setText(fullDetail);
        }
        if (auto* stateLbl = oldWidget->findChild<QLabel*>(QStringLiteral("stateLbl"))) {
            stateLbl->setText(statusLabel(task.status));
            stateLbl->setStyleSheet(
                mm::theme::isLight()
                    ? QStringLiteral("background:#E5EEFA; color:#1E5FAF; border:1px solid #B6CEF0; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;")
                    : QStringLiteral("background:#162B4D; color:#7BB4FA; border:1px solid #26487D; border-radius:4px; padding:1px 6px; font-size:10px; font-weight:700;"));
        }
    } else {
        // State transition changes layout -> rebuild item widget cleanly
        QWidget* newWidget = createTaskItemWidget(task);
        item->setSizeHint(QSize(0, newWidget->sizeHint().height()));
        m_queueList->setItemWidget(item, newWidget);
    }
}

} // namespace mm
