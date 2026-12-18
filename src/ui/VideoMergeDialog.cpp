#include "VideoMergeDialog.hpp"
#include "StudioIcons.hpp"
#include "ThemePalette.hpp"
#include "core/AppSettings.hpp"
#include "core/MediaProbe.hpp"

#include <QAbstractItemView>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPointer>
#include <QSignalBlocker>
#include <QThreadPool>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace mm {

namespace {
bool isSameVideoPath(const QString& a, const QString& b) {
#ifdef Q_OS_WIN
    return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
#else
    return QDir::cleanPath(a) == QDir::cleanPath(b);
#endif
}
} // namespace

VideoMergeDialog::VideoMergeDialog(const std::vector<MediaAsset>& initialItems,
                                   const std::vector<MediaAsset>& allLibraryItems,
                                   const TranscodePreset& basePreset,
                                   QWidget* parent,
                                   MergeKind kind)
    : QDialog(parent),
      m_kind(kind),
      m_videos(initialItems),
      m_libraryVideos(allLibraryItems),
      m_basePreset(basePreset) {
    const bool isAudio = (m_kind == MergeKind::Audio);
    setWindowTitle(isAudio ? QStringLiteral("多音频顺序合并导出") : QStringLiteral("多视频顺序合并导出"));
    resize(660, isAudio ? 560 : 520);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);

    auto* intro = new QLabel(
        isAudio
            ? QStringLiteral("按列表从上到下的顺序将多个音频（或含音轨视频）首尾拼接为一条完整音频（支持拖放行或上下移调整顺序、交叉淡化过渡与统一采样/响度）。")
            : QStringLiteral("按列表从上到下的顺序将多个视频首尾拼合为一个完整视频（支持拖放行或点击上下移调整顺序，自动统一画面尺寸与音轨同步）。"),
        this);
    intro->setWordWrap(true);
    intro->setStyleSheet(QStringLiteral("font-size: 12px; color: %1;")
                             .arg(mm::theme::textSecondaryHex(mm::theme::isLight())));
    root->addWidget(intro);

    // 1. Ordered clip list + action column
    auto* midRow = new QHBoxLayout();
    midRow->setSpacing(8);

    m_list = new QListWidget(this);
    m_list->setDragDropMode(QAbstractItemView::InternalMove);
    m_list->setDefaultDropAction(Qt::MoveAction);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setAlternatingRowColors(true);
    midRow->addWidget(m_list, 1);

    auto* sideBtns = new QVBoxLayout();
    sideBtns->setSpacing(6);
    m_btnAddFiles = new QPushButton(isAudio ? QStringLiteral("+ 添加音频...") : QStringLiteral("+ 添加视频..."), this);
    m_btnAddFromLib = new QPushButton(isAudio ? QStringLiteral("+ 补全媒体库音频") : QStringLiteral("+ 补全媒体库视频"), this);
    m_btnUp = new QPushButton(QStringLiteral("↑ 上移"), this);
    m_btnDown = new QPushButton(QStringLiteral("↓ 下移"), this);
    m_btnReverse = new QPushButton(QStringLiteral("⇅ 倒序排列"), this);
    m_btnRemove = new QPushButton(QStringLiteral("移除选中"), this);

    sideBtns->addWidget(m_btnAddFiles);
    sideBtns->addWidget(m_btnAddFromLib);
    sideBtns->addSpacing(8);
    sideBtns->addWidget(m_btnUp);
    sideBtns->addWidget(m_btnDown);
    sideBtns->addWidget(m_btnReverse);
    sideBtns->addWidget(m_btnRemove);
    sideBtns->addStretch(1);
    midRow->addLayout(sideBtns);
    root->addLayout(midRow, 1);

    m_lblSummary = new QLabel(this);
    m_lblSummary->setStyleSheet(QStringLiteral("font-weight: 600; font-size: 12px; color: %1;")
                                    .arg(mm::theme::accentSkyHex(mm::theme::isLight())));
    root->addWidget(m_lblSummary);

    // 2. Unified output settings
    auto* optGroup = new QGroupBox(
        isAudio ? QStringLiteral("合并输出音频规格") : QStringLiteral("合并输出画面规格"), this);
    auto* optForm = new QFormLayout(optGroup);
    optForm->setSpacing(6);

    if (isAudio) {
        auto* fmtRow = new QHBoxLayout();
        m_comboAudioFormat = new QComboBox(optGroup);
        for (AudioOutputFormat fmt : {
                 AudioOutputFormat::MP3, AudioOutputFormat::WAV, AudioOutputFormat::AAC,
                 AudioOutputFormat::FLAC, AudioOutputFormat::OGG, AudioOutputFormat::OPUS}) {
            m_comboAudioFormat->addItem(formatDisplayName(fmt), static_cast<int>(fmt));
        }
        const int fIdx = m_comboAudioFormat->findData(static_cast<int>(m_basePreset.format));
        if (fIdx >= 0) m_comboAudioFormat->setCurrentIndex(fIdx);

        m_comboAudioBitrate = new QComboBox(optGroup);
        for (int br : {128, 192, 256, 320}) {
            m_comboAudioBitrate->addItem(QStringLiteral("%1 kbps").arg(br), br);
        }
        const int brVal = m_basePreset.bitrateKbps.value_or(320);
        const int brIdx = m_comboAudioBitrate->findData(brVal);
        if (brIdx >= 0) m_comboAudioBitrate->setCurrentIndex(brIdx);

        fmtRow->addWidget(m_comboAudioFormat, 1);
        fmtRow->addWidget(m_comboAudioBitrate);
        optForm->addRow(QStringLiteral("目标格式 / 码率:"), fmtRow);

        auto* srFadeRow = new QHBoxLayout();
        m_comboAudioSampleRate = new QComboBox(optGroup);
        m_comboAudioSampleRate->addItem(QStringLiteral("标准 44100 Hz"), 44100);
        m_comboAudioSampleRate->addItem(QStringLiteral("影视 48000 Hz"), 48000);
        m_comboAudioSampleRate->addItem(QStringLiteral("母带 96000 Hz"), 96000);
        const int srIdx = m_comboAudioSampleRate->findData(m_basePreset.sampleRate.value_or(44100));
        if (srIdx >= 0) m_comboAudioSampleRate->setCurrentIndex(srIdx);

        m_spinCrossfadeSec = new QDoubleSpinBox(optGroup);
        m_spinCrossfadeSec->setRange(0.0, 5.0);
        m_spinCrossfadeSec->setSingleStep(0.25);
        m_spinCrossfadeSec->setSpecialValueText(QStringLiteral("0.00 秒 (无缝直拼)"));
        m_spinCrossfadeSec->setSuffix(QStringLiteral(" 秒"));
        m_spinCrossfadeSec->setMinimumWidth(140);
        m_spinCrossfadeSec->setValue(std::clamp(m_basePreset.segmentCrossfadeSec, 0.0, 5.0));

        srFadeRow->addWidget(m_comboAudioSampleRate, 1);
        srFadeRow->addSpacing(8);
        srFadeRow->addWidget(new QLabel(QStringLiteral("交叉淡化:"), optGroup));
        srFadeRow->addWidget(m_spinCrossfadeSec);
        optForm->addRow(QStringLiteral("采样率 / 过渡:"), srFadeRow);

        m_checkAudioNormalize = new QCheckBox(
            QStringLiteral("自动统一合并后的整体响度 (%1)").arg(loudnessStandardDisplayName(m_basePreset.loudnessStandard)),
            optGroup);
        m_checkAudioNormalize->setChecked(m_basePreset.normalizeLoudness);
        optForm->addRow(QString(), m_checkAudioNormalize);
    } else {
        m_comboResolution = new QComboBox(optGroup);
        m_comboResolution->addItem(QStringLiteral("跟随首个视频画面尺寸 (推荐)"), QSize(0, 0));
        m_comboResolution->addItem(QStringLiteral("统一横屏 1920×1080 (1080P)"), QSize(1920, 1080));
        m_comboResolution->addItem(QStringLiteral("统一横屏 1280×720 (720P)"), QSize(1280, 720));
        m_comboResolution->addItem(QStringLiteral("统一竖屏 1080×1920 (抖音/Shorts)"), QSize(1080, 1920));
        if (m_basePreset.targetVideoWidth > 0 && m_basePreset.targetVideoHeight > 0) {
            const int idx = m_comboResolution->findData(
                QSize(m_basePreset.targetVideoWidth, m_basePreset.targetVideoHeight));
            if (idx >= 0) m_comboResolution->setCurrentIndex(idx);
        }

        m_comboFps = new QComboBox(optGroup);
        m_comboFps->addItem(QStringLiteral("跟随首个视频帧率"), 0);
        m_comboFps->addItem(QStringLiteral("24 fps (电影)"), 24);
        m_comboFps->addItem(QStringLiteral("30 fps (通用)"), 30);
        m_comboFps->addItem(QStringLiteral("60 fps (流畅)"), 60);
        if (m_basePreset.targetVideoFps > 0) {
            const int idx = m_comboFps->findData(m_basePreset.targetVideoFps);
            if (idx >= 0) m_comboFps->setCurrentIndex(idx);
        }

        optForm->addRow(QStringLiteral("目标分辨率:"), m_comboResolution);
        optForm->addRow(QStringLiteral("目标帧率:"), m_comboFps);
    }

    m_checkAutoLoadResult = new QCheckBox(
        isAudio
            ? QStringLiteral("合并完成后自动加入媒体库并载入工作台查看声波")
            : QStringLiteral("合并完成后自动加入媒体库并载入工作台播放"),
        optGroup);
    m_checkAutoLoadResult->setChecked(AppSettings::instance().config().autoSelectSingleExportedInLibrary);
    optForm->addRow(QString(), m_checkAutoLoadResult);
    root->addWidget(optGroup);

    // 3. Bottom action buttons
    auto* bottomRow = new QHBoxLayout();
    bottomRow->setSpacing(8);
    m_btnSendToPanel = new QPushButton(QStringLiteral("填入右侧拼接面板"), this);
    m_btnSendToPanel->setToolTip(QStringLiteral("将当前顺序列表填入右侧「多文件顺序拼接工作台」以便调整更多滤镜或高级编码设置"));
    m_btnExportNow = new QPushButton(
        (isAudio ? mm::icons::mergeAudios(mm::theme::iconOnAccentColor())
                 : mm::icons::mergeVideos(mm::theme::iconOnAccentColor())),
        isAudio ? QStringLiteral("立即合并导出音频") : QStringLiteral("立即合并导出 MP4"),
        this);
    m_btnExportNow->setObjectName(QStringLiteral("primaryButton"));
    m_btnExportNow->setIconSize(QSize(14, 14));
    m_btnExportNow->setDefault(true);
    auto* btnCancel = new QPushButton(QStringLiteral("取消"), this);

    bottomRow->addWidget(m_btnSendToPanel);
    bottomRow->addStretch(1);
    bottomRow->addWidget(btnCancel);
    bottomRow->addWidget(m_btnExportNow);
    root->addLayout(bottomRow);

    if (m_comboAudioFormat && m_comboAudioBitrate) {
        auto syncAudioBitrateState = [this]() {
            const auto fmt = static_cast<AudioOutputFormat>(m_comboAudioFormat->currentData().toInt());
            const bool lossless = (fmt == AudioOutputFormat::WAV || fmt == AudioOutputFormat::FLAC);
            m_comboAudioBitrate->setEnabled(!lossless);
            if (m_btnExportNow) {
                m_btnExportNow->setText(
                    QStringLiteral("立即合并导出 %1").arg(formatExtension(fmt).toUpper()));
            }
        };
        connect(m_comboAudioFormat, &QComboBox::currentIndexChanged, this, [syncAudioBitrateState](int) {
            syncAudioBitrateState();
        });
        syncAudioBitrateState();
    }

    // Wiring
    connect(m_btnAddFiles, &QPushButton::clicked, this, &VideoMergeDialog::onAddFiles);
    connect(m_btnAddFromLib, &QPushButton::clicked, this, &VideoMergeDialog::onImportRemainingFromLibrary);
    connect(m_btnUp, &QPushButton::clicked, this, &VideoMergeDialog::onMoveUp);
    connect(m_btnDown, &QPushButton::clicked, this, &VideoMergeDialog::onMoveDown);
    connect(m_btnReverse, &QPushButton::clicked, this, &VideoMergeDialog::onReverseOrder);
    connect(m_btnRemove, &QPushButton::clicked, this, &VideoMergeDialog::onRemoveSelected);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int) {
        updateSummaryAndButtons();
    });
    connect(m_list->model(), &QAbstractItemModel::rowsMoved, this, [this]() {
        syncOrderFromListWidget();
    });
    connect(btnCancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_btnSendToPanel, &QPushButton::clicked, this, [this]() {
        m_resultAction = ResultAction::SendToPanel;
        accept();
    });
    connect(m_btnExportNow, &QPushButton::clicked, this, [this]() {
        m_resultAction = ResultAction::ExportNow;
        accept();
    });

    rebuildList(m_videos.empty() ? -1 : 0);
}

bool VideoMergeDialog::acceptsAsset(const MediaAsset& asset) const {
    return (m_kind == MergeKind::Video) ? (asset.kind == MediaKind::Video) : asset.hasAudio;
}

void VideoMergeDialog::appendVideoAsset(const MediaAsset& asset) {
    if (!acceptsAsset(asset)) return;
    m_videos.push_back(asset);
    rebuildList(static_cast<int>(m_videos.size()) - 1);
}

void VideoMergeDialog::appendAudioAsset(const MediaAsset& asset) {
    if (!asset.hasAudio) return;
    m_videos.push_back(asset);
    rebuildList(static_cast<int>(m_videos.size()) - 1);
}

void VideoMergeDialog::onAddFiles() {
    const bool isAudio = (m_kind == MergeKind::Audio);
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        isAudio ? QStringLiteral("选择要添加合并的音频文件") : QStringLiteral("选择要添加合并的视频文件"),
        {},
        isAudio
            ? QStringLiteral("音频文件 (*.mp3 *.wav *.flac *.aac *.m4a *.ogg *.opus *.wma *.mp4 *.mkv *.mov);;所有文件 (*.*)")
            : QStringLiteral("视频文件 (*.mp4 *.mkv *.mov *.avi *.webm *.flv *.ts *.m4v *.wmv);;所有文件 (*.*)"));
    if (files.isEmpty()) return;

    m_btnAddFiles->setEnabled(false);
    m_lblSummary->setText(QStringLiteral("正在解析新增的 %1 个媒体文件...").arg(files.size()));

    const MergeKind kind = m_kind;
    QPointer<VideoMergeDialog> self(this);
    QThreadPool::globalInstance()->start([self, files, kind]() {
        QList<MediaAsset> parsed;
        QStringList skipped;
        for (const QString& f : files) {
            const ProbeResult res = MediaProbe::probeFile(f);
            const bool valid = res.success &&
                (kind == MergeKind::Video ? (res.asset.kind == MediaKind::Video) : res.asset.hasAudio);
            if (valid) {
                parsed.append(res.asset);
            } else {
                skipped << QFileInfo(f).fileName();
            }
        }
        QMetaObject::invokeMethod(self, [self, parsed, skipped, kind]() {
            if (!self) return;
            self->m_btnAddFiles->setEnabled(true);
            for (const auto& asset : parsed) {
                self->m_newlyProbed.append(asset);
                self->m_videos.push_back(asset);
            }
            self->rebuildList(self->m_videos.empty() ? -1 : static_cast<int>(self->m_videos.size()) - 1);
            if (!skipped.isEmpty()) {
                QMessageBox::information(self, QStringLiteral("部分文件已跳过"),
                                         QStringLiteral("以下文件不含有效%1或读取失败：\n%2")
                                             .arg(kind == MergeKind::Audio ? QStringLiteral("音轨") : QStringLiteral("视频画面"),
                                                  skipped.join(QStringLiteral("\n"))));
            }
        }, Qt::QueuedConnection);
    });
}

void VideoMergeDialog::onImportRemainingFromLibrary() {
    int added = 0;
    for (const auto& libAsset : m_libraryVideos) {
        if (!acceptsAsset(libAsset)) continue;
        const bool alreadyIn = std::any_of(m_videos.begin(), m_videos.end(), [&](const MediaAsset& cur) {
            return isSameVideoPath(cur.filePath, libAsset.filePath);
        });
        if (!alreadyIn) {
            m_videos.push_back(libAsset);
            ++added;
        }
    }
    if (added > 0) {
        rebuildList(static_cast<int>(m_videos.size()) - 1);
    } else {
        QMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("当前媒体库中的可用素材都已在合并列表中。"));
    }
}

void VideoMergeDialog::onMoveUp() {
    const int row = m_list->currentRow();
    if (row <= 0 || row >= static_cast<int>(m_videos.size())) return;
    std::swap(m_videos[static_cast<std::size_t>(row)], m_videos[static_cast<std::size_t>(row - 1)]);
    rebuildList(row - 1);
}

void VideoMergeDialog::onMoveDown() {
    const int row = m_list->currentRow();
    if (row < 0 || row + 1 >= static_cast<int>(m_videos.size())) return;
    std::swap(m_videos[static_cast<std::size_t>(row)], m_videos[static_cast<std::size_t>(row + 1)]);
    rebuildList(row + 1);
}

void VideoMergeDialog::onReverseOrder() {
    if (m_videos.size() < 2) return;
    std::reverse(m_videos.begin(), m_videos.end());
    rebuildList(0);
}

void VideoMergeDialog::onRemoveSelected() {
    const int row = m_list->currentRow();
    if (row < 0 || row >= static_cast<int>(m_videos.size())) return;
    m_videos.erase(m_videos.begin() + row);
    const int nextRow = m_videos.empty() ? -1 : std::min(row, static_cast<int>(m_videos.size()) - 1);
    rebuildList(nextRow);
}

void VideoMergeDialog::syncOrderFromListWidget() {
    std::vector<MediaAsset> reordered;
    reordered.reserve(m_videos.size());
    for (int i = 0; i < m_list->count(); ++i) {
        const int origIdx = m_list->item(i)->data(Qt::UserRole).toInt();
        if (origIdx >= 0 && origIdx < static_cast<int>(m_videos.size())) {
            reordered.push_back(m_videos[static_cast<std::size_t>(origIdx)]);
        }
    }
    if (reordered.size() == m_videos.size()) {
        const int curRow = m_list->currentRow();
        m_videos = std::move(reordered);
        rebuildList(curRow);
    }
}

void VideoMergeDialog::rebuildList(int selectRow) {
    QSignalBlocker blk(m_list);
    m_list->clear();
    for (int i = 0; i < static_cast<int>(m_videos.size()); ++i) {
        const auto& v = m_videos[static_cast<std::size_t>(i)];
        QString spec;
        if (m_kind == MergeKind::Audio) {
            if (!v.audioTracks.empty()) {
                const auto& at = v.audioTracks.front();
                spec = QStringLiteral("%1 · %2Hz · %3ch")
                           .arg(at.codecName.toUpper())
                           .arg(at.sampleRate)
                           .arg(at.channels);
            }
        } else {
            if (v.videoTrack.has_value()) {
                spec = QStringLiteral("%1×%2").arg(v.videoTrack->width).arg(v.videoTrack->height);
                if (v.videoTrack->fps > 1.0) {
                    spec += QStringLiteral(" · %1fps").arg(v.videoTrack->fps, 0, 'f', 0);
                }
            }
            if (!v.hasAudio) {
                spec += spec.isEmpty() ? QStringLiteral("无音轨") : QStringLiteral(" · 无音轨");
            }
        }
        const QString text = QStringLiteral("#%1  %2  [%3 | %4]")
                                 .arg(i + 1)
                                 .arg(v.fileName,
                                      formatTimeShort(v.durationSec),
                                      spec.isEmpty() ? (m_kind == MergeKind::Audio ? QStringLiteral("音频") : QStringLiteral("视频")) : spec);
        auto* item = new QListWidgetItem(text, m_list);
        item->setData(Qt::UserRole, i);
        item->setToolTip(QDir::toNativeSeparators(v.filePath));
    }
    if (selectRow >= 0 && selectRow < m_list->count()) {
        m_list->setCurrentRow(selectRow);
    }
    updateSummaryAndButtons();
}

void VideoMergeDialog::updateSummaryAndButtons() {
    const int count = static_cast<int>(m_videos.size());
    const int row = m_list->currentRow();
    double totalDur = 0.0;
    for (const auto& v : m_videos) {
        totalDur += std::max(0.0, v.durationSec);
    }

    const QString noun = (m_kind == MergeKind::Audio) ? QStringLiteral("音频") : QStringLiteral("视频");
    if (count < 2) {
        m_lblSummary->setText(QStringLiteral("当前共 %1 个%2，请再添加至至少 2 个%2后开始合并")
                                  .arg(count)
                                  .arg(noun));
    } else {
        m_lblSummary->setText(QStringLiteral("已就绪：共 %1 个%2 · 预计合并总时长 %3 (%4 秒)")
                                  .arg(count)
                                  .arg(noun, formatTimeShort(totalDur))
                                  .arg(totalDur, 0, 'f', 1));
    }

    if (m_btnUp) m_btnUp->setEnabled(row > 0 && row < count);
    if (m_btnDown) m_btnDown->setEnabled(row >= 0 && row + 1 < count);
    if (m_btnReverse) m_btnReverse->setEnabled(count >= 2);
    if (m_btnRemove) m_btnRemove->setEnabled(row >= 0 && row < count);

    int extraLibItems = 0;
    for (const auto& libAsset : m_libraryVideos) {
        if (!acceptsAsset(libAsset)) continue;
        const bool alreadyIn = std::any_of(m_videos.begin(), m_videos.end(), [&](const MediaAsset& cur) {
            return isSameVideoPath(cur.filePath, libAsset.filePath);
        });
        if (!alreadyIn) ++extraLibItems;
    }
    if (m_btnAddFromLib) {
        m_btnAddFromLib->setEnabled(extraLibItems > 0);
        m_btnAddFromLib->setText(extraLibItems > 0
                                     ? QStringLiteral("+ 补全媒体库 (%1)").arg(extraLibItems)
                                     : QStringLiteral("+ 媒体库已全添"));
    }

    if (m_btnExportNow) m_btnExportNow->setEnabled(count >= 2);
    if (m_btnSendToPanel) m_btnSendToPanel->setEnabled(count >= 1);
}

bool VideoMergeDialog::autoLoadMergedToLibrary() const {
    return m_checkAutoLoadResult && m_checkAutoLoadResult->isChecked();
}

TranscodePreset VideoMergeDialog::buildMergePreset() const {
    TranscodePreset p = m_basePreset;
    p.exportMode = (m_kind == MergeKind::Audio) ? ExportMode::SpliceFilesAudio : ExportMode::SpliceFilesVideo;
    p.spliceSources.clear();
    p.spliceSources.reserve(m_videos.size());
    for (const auto& v : m_videos) {
        SpliceSourceItem sp;
        sp.filePath = v.filePath;
        sp.displayName = v.fileName;
        sp.audioIndex = 0;
        sp.durationSec = v.durationSec;
        sp.hasVideo = (v.kind == MediaKind::Video && v.videoTrack.has_value());
        sp.hasAudio = v.hasAudio;
        if (v.videoTrack.has_value()) {
            sp.videoWidth = std::max(16, v.videoTrack->width);
            sp.videoHeight = std::max(16, v.videoTrack->height);
            sp.videoFps = v.videoTrack->fps;
        }
        p.spliceSources.push_back(std::move(sp));
    }

    if (m_kind == MergeKind::Audio) {
        if (m_comboAudioFormat) {
            p.format = static_cast<AudioOutputFormat>(m_comboAudioFormat->currentData().toInt());
        }
        if (m_comboAudioBitrate) {
            if (p.format == AudioOutputFormat::WAV || p.format == AudioOutputFormat::FLAC) {
                p.bitrateKbps.reset();
            } else {
                p.bitrateKbps = m_comboAudioBitrate->currentData().toInt();
            }
        }
        if (m_comboAudioSampleRate) {
            p.sampleRate = m_comboAudioSampleRate->currentData().toInt();
        }
        if (m_spinCrossfadeSec) {
            p.segmentCrossfadeSec = m_spinCrossfadeSec->value();
        }
        if (m_checkAudioNormalize) {
            p.normalizeLoudness = m_checkAudioNormalize->isChecked();
        }
    } else {
        if (m_comboResolution) {
            const QSize sz = m_comboResolution->currentData().toSize();
            p.targetVideoWidth = sz.width();
            p.targetVideoHeight = sz.height();
        }
        if (m_comboFps) {
            p.targetVideoFps = m_comboFps->currentData().toInt();
        }
    }
    return p;
}

} // namespace mm
