#include "ExportPanel.hpp"
#include "SubtitleStyleUiHelper.hpp"
#include "core/AppSettings.hpp"
#include "core/MediaProbe.hpp"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>

namespace mm {

ExportPanel::ExportPanel(QWidget* parent)
    : QWidget(parent) {
    setMinimumWidth(240);
    setMinimumHeight(120);

    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(4, 4, 4, 4);
    outerLayout->setSpacing(6);

    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));

    auto* contentWidget = new QWidget(scrollArea);
    contentWidget->setStyleSheet(QStringLiteral("background: transparent;"));
    auto* root = new QVBoxLayout(contentWidget);
    root->setContentsMargins(2, 2, 10, 2);
    root->setSpacing(8);

    // 0. Mode selector
    auto* modeGroup = new QGroupBox(QStringLiteral("处理模式"), contentWidget);
    auto* modeForm = new QFormLayout(modeGroup);
    m_comboMode = new QComboBox(modeGroup);
    m_comboMode->addItem(exportModeDisplayName(ExportMode::AudioOnly), static_cast<int>(ExportMode::AudioOnly));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::VideoTrimCopy), static_cast<int>(ExportMode::VideoTrimCopy));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::VideoMute), static_cast<int>(ExportMode::VideoMute));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::VideoMuxAudio), static_cast<int>(ExportMode::VideoMuxAudio));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::VideoBurnSubtitles), static_cast<int>(ExportMode::VideoBurnSubtitles));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::ConcatKeepAudio), static_cast<int>(ExportMode::ConcatKeepAudio));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::ConcatKeepVideo), static_cast<int>(ExportMode::ConcatKeepVideo));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::SpliceFilesAudio), static_cast<int>(ExportMode::SpliceFilesAudio));
    m_comboMode->addItem(exportModeDisplayName(ExportMode::SpliceFilesVideo), static_cast<int>(ExportMode::SpliceFilesVideo));
    modeForm->addRow(QStringLiteral("导出类型:"), m_comboMode);
    root->addWidget(modeGroup);

    // 1. Audio encoding parameters group
    m_encGroup = new QGroupBox(QStringLiteral("音频编码参数"), contentWidget);
    auto* encForm = new QFormLayout(m_encGroup);
    encForm->setSpacing(6);

    m_comboFormat = new QComboBox(m_encGroup);
    m_comboFormat->addItem(formatDisplayName(AudioOutputFormat::MP3), static_cast<int>(AudioOutputFormat::MP3));
    m_comboFormat->addItem(formatDisplayName(AudioOutputFormat::WAV), static_cast<int>(AudioOutputFormat::WAV));
    m_comboFormat->addItem(formatDisplayName(AudioOutputFormat::AAC), static_cast<int>(AudioOutputFormat::AAC));
    m_comboFormat->addItem(formatDisplayName(AudioOutputFormat::FLAC), static_cast<int>(AudioOutputFormat::FLAC));
    m_comboFormat->addItem(formatDisplayName(AudioOutputFormat::OGG), static_cast<int>(AudioOutputFormat::OGG));
    m_comboFormat->addItem(formatDisplayName(AudioOutputFormat::OPUS), static_cast<int>(AudioOutputFormat::OPUS));
    encForm->addRow(QStringLiteral("目标格式:"), m_comboFormat);

    m_comboTrack = new QComboBox(m_encGroup);
    encForm->addRow(QStringLiteral("音轨选择:"), m_comboTrack);

    m_comboBitrate = new QComboBox(m_encGroup);
    m_comboBitrate->addItem(QStringLiteral("128 kbps"), 128);
    m_comboBitrate->addItem(QStringLiteral("192 kbps"), 192);
    m_comboBitrate->addItem(QStringLiteral("256 kbps"), 256);
    m_comboBitrate->addItem(QStringLiteral("320 kbps"), 320);
    m_comboBitrate->setCurrentIndex(3);
    encForm->addRow(QStringLiteral("比特率:"), m_comboBitrate);

    m_comboWavDepth = new QComboBox(m_encGroup);
    m_comboWavDepth->addItem(QStringLiteral("16-bit PCM"), 16);
    m_comboWavDepth->addItem(QStringLiteral("24-bit PCM"), 24);
    encForm->addRow(QStringLiteral("WAV 位深:"), m_comboWavDepth);

    m_comboSampleRate = new QComboBox(m_encGroup);
    m_comboSampleRate->addItem(QStringLiteral("保持原样"), 0);
    m_comboSampleRate->addItem(QStringLiteral("44100 Hz"), 44100);
    m_comboSampleRate->addItem(QStringLiteral("48000 Hz"), 48000);
    m_comboSampleRate->addItem(QStringLiteral("96000 Hz"), 96000);
    encForm->addRow(QStringLiteral("采样率:"), m_comboSampleRate);

    m_comboChannels = new QComboBox(m_encGroup);
    m_comboChannels->addItem(QStringLiteral("保持原样"), 0);
    m_comboChannels->addItem(QStringLiteral("立体声 (2ch)"), 2);
    m_comboChannels->addItem(QStringLiteral("单声道 (1ch)"), 1);
    encForm->addRow(QStringLiteral("声道:"), m_comboChannels);

    root->addWidget(m_encGroup);

    // 2. Audio DSP filters group
    m_dspGroup = new QGroupBox(QStringLiteral("音频滤镜与三段 EQ (支持实时试听)"), contentWidget);
    auto* dspForm = new QFormLayout(m_dspGroup);
    dspForm->setSpacing(6);

    m_checkLivePreview = new QCheckBox(QStringLiteral("实时试听滤镜 (所听即所得)"), m_dspGroup);
    m_checkLivePreview->setToolTip(QStringLiteral("开启后将实时把高通滤波、3段EQ、增益与人声降噪注入播放器试听"));
    dspForm->addRow(QString(), m_checkLivePreview);

    m_spinVolumeDb = new QDoubleSpinBox(m_dspGroup);
    m_spinVolumeDb->setRange(-24.0, 24.0);
    m_spinVolumeDb->setSingleStep(1.0);
    m_spinVolumeDb->setSuffix(QStringLiteral(" dB"));
    dspForm->addRow(QStringLiteral("音量增益:"), m_spinVolumeDb);

    auto makeEqSpin = [this]() {
        auto* sp = new QDoubleSpinBox(m_dspGroup);
        sp->setRange(-12.0, 12.0);
        sp->setSingleStep(1.0);
        sp->setDecimals(1);
        sp->setSuffix(QStringLiteral(" dB"));
        return sp;
    };
    m_spinEqLowDb = makeEqSpin();
    m_spinEqMidDb = makeEqSpin();
    m_spinEqHighDb = makeEqSpin();
    auto* eqRow = new QHBoxLayout();
    eqRow->setSpacing(4);
    eqRow->addWidget(m_spinEqLowDb);
    eqRow->addWidget(m_spinEqMidDb);
    eqRow->addWidget(m_spinEqHighDb);
    dspForm->addRow(QStringLiteral("低/中/高 EQ:"), eqRow);

    m_spinTempo = new QDoubleSpinBox(m_dspGroup);
    m_spinTempo->setRange(0.50, 2.00);
    m_spinTempo->setSingleStep(0.05);
    m_spinTempo->setValue(1.0);
    m_spinTempo->setSuffix(QStringLiteral("x"));
    dspForm->addRow(QStringLiteral("导出变速:"), m_spinTempo);

    auto* fadeRow = new QHBoxLayout();
    m_spinFadeIn = new QDoubleSpinBox(m_dspGroup);
    m_spinFadeIn->setRange(0.0, 10.0);
    m_spinFadeIn->setSingleStep(0.2);
    m_spinFadeIn->setSuffix(QStringLiteral("s"));
    m_spinFadeOut = new QDoubleSpinBox(m_dspGroup);
    m_spinFadeOut->setRange(0.0, 10.0);
    m_spinFadeOut->setSingleStep(0.2);
    m_spinFadeOut->setSuffix(QStringLiteral("s"));
    fadeRow->addWidget(m_spinFadeIn);
    fadeRow->addWidget(new QLabel(QStringLiteral("/"), m_dspGroup));
    fadeRow->addWidget(m_spinFadeOut);
    dspForm->addRow(QStringLiteral("淡入 / 淡出:"), fadeRow);

    m_checkHighpass = new QCheckBox(QStringLiteral("80Hz 低切去嗡嗡声 (highpass)"), m_dspGroup);
    m_checkNormalize = new QCheckBox(QStringLiteral("响度标准化 (loudnorm)"), m_dspGroup);
    m_comboLoudnessStd = new QComboBox(m_dspGroup);
    for (LoudnessStandard stdKind : {
             LoudnessStandard::PodcastOrWebMinus16,
             LoudnessStandard::ShortVideoMinus14,
             LoudnessStandard::BroadcastMinus23}) {
        m_comboLoudnessStd->addItem(loudnessStandardDisplayName(stdKind), static_cast<int>(stdKind));
    }
    m_comboLoudnessStd->setEnabled(false);
    m_checkDenoise = new QCheckBox(QStringLiteral("人声降噪 (afftdn)"), m_dspGroup);
    dspForm->addRow(QString(), m_checkHighpass);
    dspForm->addRow(QString(), m_checkDenoise);
    dspForm->addRow(QString(), m_checkNormalize);
    dspForm->addRow(QStringLiteral("响度标准预设:"), m_comboLoudnessStd);

    root->addWidget(m_dspGroup);

    // 3. Video + External Audio Muxing group
    m_muxGroup = new QGroupBox(QStringLiteral("音视频配音 / 混音设置"), contentWidget);
    auto* muxLayout = new QVBoxLayout(m_muxGroup);
    muxLayout->setSpacing(6);

    auto* extRow = new QHBoxLayout();
    m_editExtAudio = new QLineEdit(m_muxGroup);
    m_editExtAudio->setPlaceholderText(QStringLiteral("选择外部音频文件..."));
    m_btnBrowseExtAudio = new QPushButton(QStringLiteral("选择"), m_muxGroup);
    extRow->addWidget(m_editExtAudio, 1);
    extRow->addWidget(m_btnBrowseExtAudio);
    muxLayout->addLayout(extRow);

    auto* muxForm = new QFormLayout();
    m_comboMuxMode = new QComboBox(m_muxGroup);
    m_comboMuxMode->addItem(QStringLiteral("替换视频原声"), static_cast<int>(MuxAudioMode::ReplaceOriginal));
    m_comboMuxMode->addItem(QStringLiteral("与原声双轨混音"), static_cast<int>(MuxAudioMode::MixWithOriginal));
    muxForm->addRow(QStringLiteral("合成方式:"), m_comboMuxMode);
    muxLayout->addLayout(muxForm);

    m_btnPreviewExtAudio = new QPushButton(QStringLiteral("在播放器中对比/试听此音轨"), m_muxGroup);
    muxLayout->addWidget(m_btnPreviewExtAudio);

    root->addWidget(m_muxGroup);

    // 3.5 Video Subtitle Burn-in & Live Style group
    m_subBurnGroup = new QGroupBox(QStringLiteral("视频字幕显示样式与硬烧录"), contentWidget);
    auto* subBurnLayout = new QVBoxLayout(m_subBurnGroup);
    subBurnLayout->setSpacing(6);

    auto* subFileRow = new QHBoxLayout();
    m_editSubtitlePath = new QLineEdit(m_subBurnGroup);
    m_editSubtitlePath->setPlaceholderText(QStringLiteral("选择 .srt / .vtt / .ass / .lrc / .sbv / .ttml / .json / .csv..."));
    m_btnBrowseSubtitle = new QPushButton(QStringLiteral("浏览"), m_subBurnGroup);
    subFileRow->addWidget(m_editSubtitlePath, 1);
    subFileRow->addWidget(m_btnBrowseSubtitle);
    subBurnLayout->addLayout(subFileRow);

    m_btnUseWorkbenchSub = new QPushButton(QStringLiteral("使用当前工作台时间轴字幕"), m_subBurnGroup);
    subBurnLayout->addWidget(m_btnUseWorkbenchSub);

    auto* posForm = new QFormLayout();
    posForm->setSpacing(4);
    m_comboSubFont = new QFontComboBox(m_subBurnGroup);
    m_comboSubFont->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_comboSubFont->setMinimumContentsLength(8);
    m_comboSubFont->setToolTip(QStringLiteral("调整视频画面中显示的字幕字体"));

    auto* sizeOutRow = new QHBoxLayout();
    sizeOutRow->setSpacing(4);
    m_spinSubFontSize = new QSpinBox(m_subBurnGroup);
    m_spinSubFontSize->setRange(10, 72);
    m_spinSubFontSize->setSuffix(QStringLiteral(" px"));
    m_spinSubFontSize->setToolTip(QStringLiteral("调整视频画面中字幕文字大小"));
    m_spinSubOutline = new QDoubleSpinBox(m_subBurnGroup);
    m_spinSubOutline->setRange(0.0, 6.0);
    m_spinSubOutline->setSingleStep(0.5);
    m_spinSubOutline->setSuffix(QStringLiteral(" px"));
    m_spinSubOutline->setToolTip(QStringLiteral("文字描边粗细"));
    sizeOutRow->addWidget(m_spinSubFontSize, 1);
    sizeOutRow->addWidget(new QLabel(QStringLiteral("描边:"), m_subBurnGroup));
    sizeOutRow->addWidget(m_spinSubOutline, 1);

    m_comboSubAlign = new QComboBox(m_subBurnGroup);
    ui::fillSubtitleAlignmentCombo(m_comboSubAlign);
    m_comboSubAlign->setToolTip(QStringLiteral("调整字幕在视频画面中的位置（实时同步预览与最终烧录）"));

    m_spinSubMarginV = new QSpinBox(m_subBurnGroup);
    m_spinSubMarginV->setRange(0, 240);
    m_spinSubMarginV->setSingleStep(4);
    m_spinSubMarginV->setSuffix(QStringLiteral(" px"));
    m_spinSubMarginV->setToolTip(QStringLiteral("控制字幕距离视频底部/顶部的垂直边距"));

    auto* colorBtnRow = new QHBoxLayout();
    colorBtnRow->setSpacing(4);
    m_btnSubPrimaryColor = new QPushButton(m_subBurnGroup);
    m_btnSubSecondaryColor = new QPushButton(m_subBurnGroup);
    m_btnSubOutlineColor = new QPushButton(m_subBurnGroup);
    m_btnSubPrimaryColor->setToolTip(QStringLiteral("调整主行字幕文字颜色"));
    m_btnSubSecondaryColor->setToolTip(QStringLiteral("调整双语第二行字幕文字颜色"));
    m_btnSubOutlineColor->setToolTip(QStringLiteral("调整文字描边颜色"));
    colorBtnRow->addWidget(m_btnSubPrimaryColor, 1);
    colorBtnRow->addWidget(m_btnSubSecondaryColor, 1);
    colorBtnRow->addWidget(m_btnSubOutlineColor, 1);

    auto* bgRow = new QHBoxLayout();
    bgRow->setSpacing(4);
    m_checkSubBgEnabled = new QCheckBox(QStringLiteral("底框"), m_subBurnGroup);
    m_checkSubBgEnabled->setToolTip(QStringLiteral("为字幕开启纯色或半透明背景色块"));
    m_btnSubBgColor = new QPushButton(m_subBurnGroup);
    m_btnSubBgColor->setToolTip(QStringLiteral("选择字幕背景色"));
    m_spinSubBgOpacity = new QSpinBox(m_subBurnGroup);
    m_spinSubBgOpacity->setRange(10, 100);
    m_spinSubBgOpacity->setSingleStep(5);
    m_spinSubBgOpacity->setSuffix(QStringLiteral(" %"));
    m_spinSubBgOpacity->setToolTip(QStringLiteral("字幕背景不透明度"));
    bgRow->addWidget(m_checkSubBgEnabled);
    bgRow->addWidget(m_btnSubBgColor, 1);
    bgRow->addWidget(m_spinSubBgOpacity);

    posForm->addRow(QStringLiteral("字幕字体:"), m_comboSubFont);
    posForm->addRow(QStringLiteral("字号 / 描边:"), sizeOutRow);
    posForm->addRow(QStringLiteral("画面位置:"), m_comboSubAlign);
    posForm->addRow(QStringLiteral("垂直边距:"), m_spinSubMarginV);
    posForm->addRow(QStringLiteral("文字配色:"), colorBtnRow);
    posForm->addRow(QStringLiteral("字幕背景:"), bgRow);
    subBurnLayout->addLayout(posForm);

    m_lblBurnStyleSummary = new QLabel(m_subBurnGroup);
    m_lblBurnStyleSummary->setWordWrap(true);
    m_lblBurnStyleSummary->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
    m_btnEditBurnStyle = new QPushButton(QStringLiteral("高级外观 / 16:9 样张预览..."), m_subBurnGroup);
    subBurnLayout->addWidget(m_lblBurnStyleSummary);
    subBurnLayout->addWidget(m_btnEditBurnStyle);
    root->addWidget(m_subBurnGroup);

    // 3.6 Timeline Clip Edit & Concat group
    m_concatGroup = new QGroupBox(QStringLiteral("时间轴剪辑片段顺序与拼合"), contentWidget);
    auto* concatLayout = new QVBoxLayout(m_concatGroup);
    concatLayout->setSpacing(6);
    m_lblConcatInfo = new QLabel(QStringLiteral("当前保留分段: 0 段"), m_concatGroup);
    m_lblConcatInfo->setWordWrap(true);
    m_lblConcatInfo->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 12px;"));
    concatLayout->addWidget(m_lblConcatInfo);

    m_listTimelineClips = new QListWidget(m_concatGroup);
    m_listTimelineClips->setMaximumHeight(124);
    m_listTimelineClips->setStyleSheet(QStringLiteral("font-size: 11px;"));
    concatLayout->addWidget(m_listTimelineClips);

    auto* clipEditRow = new QHBoxLayout();
    clipEditRow->setSpacing(4);
    m_btnClipUp = new QPushButton(QStringLiteral("↑上移"), m_concatGroup);
    m_btnClipDown = new QPushButton(QStringLiteral("↓下移"), m_concatGroup);
    m_btnClipMergeNext = new QPushButton(QStringLiteral("向后合并"), m_concatGroup);
    m_btnClipMergeNext->setToolTip(QStringLiteral("当本段与下一段紧密相邻时，直接消融切缝合并为一段"));
    m_btnClipDel = new QPushButton(QStringLiteral("删除"), m_concatGroup);
    clipEditRow->addWidget(m_btnClipUp);
    clipEditRow->addWidget(m_btnClipDown);
    clipEditRow->addWidget(m_btnClipMergeNext);
    clipEditRow->addWidget(m_btnClipDel);
    concatLayout->addLayout(clipEditRow);

    auto* clipEditRow2 = new QHBoxLayout();
    clipEditRow2->setSpacing(4);
    m_btnClipDup = new QPushButton(QStringLiteral("复制"), m_concatGroup);
    m_btnClipMute = new QPushButton(QStringLiteral("段静音"), m_concatGroup);
    m_btnClipRename = new QPushButton(QStringLiteral("改名"), m_concatGroup);
    m_btnClipExportOne = new QPushButton(QStringLiteral("导本段"), m_concatGroup);
    clipEditRow2->addWidget(m_btnClipDup);
    clipEditRow2->addWidget(m_btnClipMute);
    clipEditRow2->addWidget(m_btnClipRename);
    clipEditRow2->addWidget(m_btnClipExportOne);
    concatLayout->addLayout(clipEditRow2);

    auto* xfadeForm = new QFormLayout();
    m_spinConcatCrossfade = new QDoubleSpinBox(m_concatGroup);
    m_spinConcatCrossfade->setRange(0.0, 0.5);
    m_spinConcatCrossfade->setSingleStep(0.02);
    m_spinConcatCrossfade->setDecimals(2);
    m_spinConcatCrossfade->setSuffix(QStringLiteral(" s"));
    m_spinConcatCrossfade->setToolTip(QStringLiteral("仅音频拼合生效：建议 0.02~0.05s 在拼接点平滑淡化防爆音"));
    xfadeForm->addRow(QStringLiteral("段间防爆音交叉淡化:"), m_spinConcatCrossfade);
    concatLayout->addLayout(xfadeForm);

    m_btnClipMergeReload = new QPushButton(QStringLiteral("合并保留片段并载入工作台 (继续剪辑)"), m_concatGroup);
    m_btnClipMergeReload->setObjectName(QStringLiteral("accentButton"));
    m_btnClipMergeReload->setToolTip(QStringLiteral("将删除间隔后的保留分段合成为全新完整文件并自动切入时间轴"));
    concatLayout->addWidget(m_btnClipMergeReload);

    m_btnExportMarkers = new QPushButton(QStringLiteral("批量独立导出全部分段 (0)"), m_concatGroup);
    m_btnExportMarkers->setEnabled(false);
    concatLayout->addWidget(m_btnExportMarkers);

    auto* concatUtilRow = new QHBoxLayout();
    concatUtilRow->setSpacing(4);
    m_btnDetectSilenceForConcat = new QPushButton(QStringLiteral("自动静音分段..."), m_concatGroup);
    m_btnClipReset = new QPushButton(QStringLiteral("清空全部分段"), m_concatGroup);
    concatUtilRow->addWidget(m_btnDetectSilenceForConcat, 1);
    concatUtilRow->addWidget(m_btnClipReset);
    concatLayout->addLayout(concatUtilRow);
    root->addWidget(m_concatGroup);

    // 3.7 Multi-File Audio / Video Splice group
    m_spliceGroup = new QGroupBox(QStringLiteral("多文件顺序拼接工作台"), contentWidget);
    auto* spliceLayout = new QVBoxLayout(m_spliceGroup);
    spliceLayout->setSpacing(6);
    m_lblSpliceInfo = new QLabel(QStringLiteral("请添加至少 2 个待拼接文件（按列表顺序首尾衔接）"), m_spliceGroup);
    m_lblSpliceInfo->setWordWrap(true);
    m_lblSpliceInfo->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    spliceLayout->addWidget(m_lblSpliceInfo);

    m_listSpliceFiles = new QListWidget(m_spliceGroup);
    m_listSpliceFiles->setMaximumHeight(130);
    m_listSpliceFiles->setStyleSheet(QStringLiteral("font-size: 11px;"));
    spliceLayout->addWidget(m_listSpliceFiles);

    auto* spliceAddRow = new QHBoxLayout();
    m_btnSpliceAddFiles = new QPushButton(QStringLiteral("+ 添加文件..."), m_spliceGroup);
    m_btnSpliceFromLib = new QPushButton(QStringLiteral("+ 导入全部媒体库"), m_spliceGroup);
    spliceAddRow->addWidget(m_btnSpliceAddFiles, 1);
    spliceAddRow->addWidget(m_btnSpliceFromLib, 1);
    spliceLayout->addLayout(spliceAddRow);

    auto* spliceOrderRow = new QHBoxLayout();
    m_btnSpliceUp = new QPushButton(QStringLiteral("↑ 上移"), m_spliceGroup);
    m_btnSpliceDown = new QPushButton(QStringLiteral("↓ 下移"), m_spliceGroup);
    m_btnSpliceRemove = new QPushButton(QStringLiteral("移除"), m_spliceGroup);
    m_btnSpliceClear = new QPushButton(QStringLiteral("清空"), m_spliceGroup);
    spliceOrderRow->addWidget(m_btnSpliceUp);
    spliceOrderRow->addWidget(m_btnSpliceDown);
    spliceOrderRow->addWidget(m_btnSpliceRemove);
    spliceOrderRow->addWidget(m_btnSpliceClear);
    spliceLayout->addLayout(spliceOrderRow);

    auto* spliceFadeForm = new QFormLayout();
    m_spinSpliceCrossfade = new QDoubleSpinBox(m_spliceGroup);
    m_spinSpliceCrossfade->setRange(0.0, 1.0);
    m_spinSpliceCrossfade->setSingleStep(0.05);
    m_spinSpliceCrossfade->setDecimals(2);
    m_spinSpliceCrossfade->setSuffix(QStringLiteral(" s"));
    spliceFadeForm->addRow(QStringLiteral("音频拼接平滑过渡:"), m_spinSpliceCrossfade);
    spliceLayout->addLayout(spliceFadeForm);
    root->addWidget(m_spliceGroup);

    // 4. Metadata & Cover group
    m_metaGroup = new QGroupBox(QStringLiteral("元数据标签与封面"), contentWidget);
    auto* metaForm = new QFormLayout(m_metaGroup);
    metaForm->setSpacing(6);
    m_editTitle = new QLineEdit(m_metaGroup);
    m_editArtist = new QLineEdit(m_metaGroup);
    m_editAlbum = new QLineEdit(m_metaGroup);
    metaForm->addRow(QStringLiteral("标题:"), m_editTitle);
    metaForm->addRow(QStringLiteral("艺术家:"), m_editArtist);
    metaForm->addRow(QStringLiteral("专辑:"), m_editAlbum);

    auto* coverRow = new QHBoxLayout();
    m_editCoverPath = new QLineEdit(m_metaGroup);
    m_editCoverPath->setPlaceholderText(QStringLiteral("可选封面图..."));
    m_btnBrowseCover = new QPushButton(QStringLiteral("选图"), m_metaGroup);
    m_btnCaptureCover = new QPushButton(QStringLiteral("截帧"), m_metaGroup);
    m_btnCaptureCover->setToolTip(QStringLiteral("截取当前视频帧作为音频专辑封面"));
    coverRow->addWidget(m_editCoverPath, 1);
    coverRow->addWidget(m_btnBrowseCover);
    coverRow->addWidget(m_btnCaptureCover);
    metaForm->addRow(QStringLiteral("封面:"), coverRow);

    root->addWidget(m_metaGroup);

    // 5. Clip range group (only shown for single-range modes)
    m_rangeGroup = new QGroupBox(QStringLiteral("单段导出范围 (A-B 选区)"), contentWidget);
    auto* rangeLayout = new QVBoxLayout(m_rangeGroup);
    rangeLayout->setSpacing(6);

    m_radioFull = new QRadioButton(QStringLiteral("完整文件"), m_rangeGroup);
    m_radioClip = new QRadioButton(QStringLiteral("仅导出声波选中区间"), m_rangeGroup);
    m_radioFull->setChecked(true);
    rangeLayout->addWidget(m_radioFull);
    rangeLayout->addWidget(m_radioClip);

    auto* timeGrid = new QFormLayout();
    m_editStart = new QLineEdit(QStringLiteral("00:00:00.000"), m_rangeGroup);
    m_editEnd = new QLineEdit(QStringLiteral("00:00:00.000"), m_rangeGroup);
    timeGrid->addRow(QStringLiteral("起点 (I):"), m_editStart);
    timeGrid->addRow(QStringLiteral("终点 (O):"), m_editEnd);
    rangeLayout->addLayout(timeGrid);

    auto* clipMetaRow = new QHBoxLayout();
    m_lblClipDur = new QLabel(QStringLiteral("选区: 0.00s"), m_rangeGroup);
    m_lblClipDur->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    m_btnClearClip = new QPushButton(QStringLiteral("清除"), m_rangeGroup);
    m_btnAddMarker = new QPushButton(QStringLiteral("设为保留段"), m_rangeGroup);
    clipMetaRow->addWidget(m_lblClipDur, 1);
    clipMetaRow->addWidget(m_btnAddMarker);
    clipMetaRow->addWidget(m_btnClearClip);
    rangeLayout->addLayout(clipMetaRow);

    root->addWidget(m_rangeGroup);

    // 6. Output directory & conflict
    auto* outGroup = new QGroupBox(QStringLiteral("输出位置"), contentWidget);
    auto* outLayout = new QVBoxLayout(outGroup);
    outLayout->setSpacing(6);

    auto* dirRow = new QHBoxLayout();
    m_editOutputDir = new QLineEdit(AppSettings::instance().config().defaultOutputDir, outGroup);
    m_btnBrowseDir = new QPushButton(QStringLiteral("浏览"), outGroup);
    dirRow->addWidget(m_editOutputDir, 1);
    dirRow->addWidget(m_btnBrowseDir);
    outLayout->addLayout(dirRow);

    m_checkExportToSourceDir = new QCheckBox(QStringLiteral("导出到源文件同级目录"), outGroup);
    m_checkExportToSourceDir->setToolTip(QStringLiteral("勾选后自动将输出文件保存至对应源素材所在文件夹"));
    outLayout->addWidget(m_checkExportToSourceDir);
    connect(m_checkExportToSourceDir, &QCheckBox::toggled, this, [this](bool sameAsSrc) {
        m_editOutputDir->setEnabled(!sameAsSrc);
        m_btnBrowseDir->setEnabled(!sameAsSrc);
    });

    auto* conflictRow = new QFormLayout();
    m_comboConflict = new QComboBox(outGroup);
    m_comboConflict->addItem(QStringLiteral("重名时自动重命名"), static_cast<int>(ConflictStrategy::Rename));
    m_comboConflict->addItem(QStringLiteral("覆盖已有文件"), static_cast<int>(ConflictStrategy::Overwrite));
    m_comboConflict->addItem(QStringLiteral("跳过已有文件"), static_cast<int>(ConflictStrategy::Skip));
    conflictRow->addRow(QStringLiteral("重名策略:"), m_comboConflict);
    outLayout->addLayout(conflictRow);

    root->addWidget(outGroup);
    root->addStretch(1);

    scrollArea->setWidget(contentWidget);
    outerLayout->addWidget(scrollArea, 1);

    m_btnExportNow = new QPushButton(QStringLiteral("立即开始导出"), this);
    m_btnExportNow->setObjectName(QStringLiteral("primaryButton"));
    m_btnExportNow->setMinimumHeight(34);

    m_btnAddQueue = new QPushButton(QStringLiteral("加入批量转换队列"), this);
    m_btnAddQueue->setMinimumHeight(30);

    outerLayout->addWidget(m_btnExportNow);
    outerLayout->addWidget(m_btnAddQueue);

    connect(m_comboMode, &QComboBox::currentIndexChanged, this, &ExportPanel::onModeOrFormatChanged);
    connect(m_comboFormat, &QComboBox::currentIndexChanged, this, &ExportPanel::onModeOrFormatChanged);
    connect(m_comboTrack, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (!m_updatingUi && idx >= 0) {
            emit audioTrackChanged(m_comboTrack->currentData().toInt());
        }
    });
    connect(m_btnBrowseDir, &QPushButton::clicked, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择输出目录"), m_editOutputDir->text());
        if (!dir.isEmpty()) m_editOutputDir->setText(dir);
    });
    connect(m_btnBrowseExtAudio, &QPushButton::clicked, this, [this]() {
        const QString file = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择外部音频文件"), {},
            QStringLiteral("音频文件 (*.mp3 *.wav *.aac *.m4a *.flac *.ogg *.opus);;所有文件 (*.*)"));
        if (!file.isEmpty()) {
            m_editExtAudio->setText(file);
            emit previewMuxAudioRequested(file);
        }
    });
    connect(m_btnPreviewExtAudio, &QPushButton::clicked, this, [this]() {
        if (!m_editExtAudio->text().trimmed().isEmpty()) {
            emit previewMuxAudioRequested(m_editExtAudio->text().trimmed());
        }
    });
    connect(m_btnBrowseCover, &QPushButton::clicked, this, [this]() {
        const QString img = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择封面图片"), {},
            QStringLiteral("图片文件 (*.png *.jpg *.jpeg *.webp);;所有文件 (*.*)"));
        if (!img.isEmpty()) m_editCoverPath->setText(img);
    });
    connect(m_btnCaptureCover, &QPushButton::clicked, this, &ExportPanel::captureFrameCoverRequested);

    connect(m_editStart, &QLineEdit::editingFinished, this, &ExportPanel::onClipInputEdited);
    connect(m_editEnd, &QLineEdit::editingFinished, this, &ExportPanel::onClipInputEdited);
    connect(m_radioFull, &QRadioButton::toggled, this, [this](bool fullChecked) {
        if (!m_updatingUi && m_clip.enabled == fullChecked) {
            m_clip.enabled = !fullChecked;
            emit clipRegionEdited(m_clip);
        }
    });
    connect(m_btnClearClip, &QPushButton::clicked, this, [this]() {
        m_clip = {};
        setClipRegion(m_clip);
        emit clipRegionEdited(m_clip);
    });
    connect(m_btnAddMarker, &QPushButton::clicked, this, &ExportPanel::addMarkerRequested);
    connect(m_btnExportMarkers, &QPushButton::clicked, this, &ExportPanel::exportAllMarkersRequested);
    connect(m_btnBrowseSubtitle, &QPushButton::clicked, this, [this]() {
        const QString subFile = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择字幕文件"), {}, subtitleFileDialogFilter());
        if (!subFile.isEmpty()) {
            m_editSubtitlePath->setText(subFile);
            emit subtitleFileSelected(subFile);
        }
    });
    connect(m_btnUseWorkbenchSub, &QPushButton::clicked, this, &ExportPanel::useWorkbenchSubtitlesRequested);
    auto emitSubPreview = [this]() {
        if (m_updatingUi) return;
        refreshBurnStyleSummary();
        emit subtitleStylePreviewChanged(m_burnStyle);
    };
    connect(m_comboSubFont, &QFontComboBox::currentFontChanged, this, [this, emitSubPreview](const QFont& f) {
        if (m_updatingUi) return;
        const QString fam = f.family().trimmed();
        if (!fam.isEmpty()) m_burnStyle.fontName = fam;
        emitSubPreview();
    });
    connect(m_spinSubFontSize, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, emitSubPreview](int val) {
        if (m_updatingUi) return;
        m_burnStyle.fontSize = std::clamp(val, 10, 72);
        emitSubPreview();
    });
    connect(m_spinSubOutline, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, emitSubPreview](double val) {
        if (m_updatingUi) return;
        m_burnStyle.outlineWidth = std::clamp(val, 0.0, 6.0);
        emitSubPreview();
    });
    connect(m_comboSubAlign, &QComboBox::currentIndexChanged, this, [this, emitSubPreview](int) {
        if (m_updatingUi) return;
        m_burnStyle.alignment = clampSubtitleAlignment(m_comboSubAlign->currentData().toInt());
        emitSubPreview();
    });
    connect(m_spinSubMarginV, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, emitSubPreview](int val) {
        if (m_updatingUi) return;
        m_burnStyle.marginV = std::clamp(val, 0, 240);
        emitSubPreview();
    });
    auto bindSubColor = [this, emitSubPreview](QPushButton* btn, QString* hexPtr, const QString& title, const QString& tag) {
        connect(btn, &QPushButton::clicked, this, [this, btn, hexPtr, title, tag, emitSubPreview]() {
            if (ui::pickSubtitleColorButton(this, btn, hexPtr, title, tag)) {
                emitSubPreview();
            }
        });
    };
    bindSubColor(m_btnSubPrimaryColor, &m_burnStyle.primaryColorHex, QStringLiteral("选择主字幕文字颜色"), QStringLiteral("主"));
    bindSubColor(m_btnSubSecondaryColor, &m_burnStyle.secondaryColorHex, QStringLiteral("选择双语副行字幕颜色"), QStringLiteral("副"));
    bindSubColor(m_btnSubOutlineColor, &m_burnStyle.outlineColorHex, QStringLiteral("选择字幕描边颜色"), QStringLiteral("边"));
    bindSubColor(m_btnSubBgColor, &m_burnStyle.backgroundColorHex, QStringLiteral("选择字幕背景色"), QStringLiteral("底"));
    connect(m_checkSubBgEnabled, &QCheckBox::toggled, this, [this, emitSubPreview](bool checked) {
        if (m_updatingUi) return;
        m_burnStyle.backgroundEnabled = checked;
        if (m_btnSubBgColor) m_btnSubBgColor->setEnabled(checked);
        if (m_spinSubBgOpacity) m_spinSubBgOpacity->setEnabled(checked);
        emitSubPreview();
    });
    connect(m_spinSubBgOpacity, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, emitSubPreview](int val) {
        if (m_updatingUi) return;
        m_burnStyle.backgroundOpacityPct = std::clamp(val, 10, 100);
        emitSubPreview();
    });
    connect(m_btnEditBurnStyle, &QPushButton::clicked, this, &ExportPanel::openDeliverySettingsRequested);
    connect(m_btnDetectSilenceForConcat, &QPushButton::clicked, this, &ExportPanel::autoDetectSilenceRequested);

    connect(m_listTimelineClips, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const QString id = item->data(Qt::UserRole).toString();
        m_selectedSegmentId = id;
        emit timelineSegmentSelected(id);
        updateActionAvailability();
    });
    connect(m_btnClipUp, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row > 0 && row < static_cast<int>(m_keepSegments.size())) {
            emit timelineSegmentMoveRequested(m_keepSegments[static_cast<std::size_t>(row)].id, -1);
        }
    });
    connect(m_btnClipDown, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row >= 0 && row + 1 < static_cast<int>(m_keepSegments.size())) {
            emit timelineSegmentMoveRequested(m_keepSegments[static_cast<std::size_t>(row)].id, +1);
        }
    });
    connect(m_btnClipRename, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row < 0 || row >= static_cast<int>(m_keepSegments.size())) return;
        const auto& seg = m_keepSegments[static_cast<std::size_t>(row)];
        bool ok = false;
        const QString newName = QInputDialog::getText(
            this, QStringLiteral("重命名时间轴分段"), QStringLiteral("分段名称:"),
            QLineEdit::Normal, seg.label, &ok).trimmed();
        if (ok && !newName.isEmpty()) {
            emit timelineSegmentRenameRequested(seg.id, newName);
        }
    });
    connect(m_btnClipDel, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row >= 0 && row < static_cast<int>(m_keepSegments.size())) {
            emit timelineSegmentDeleteRequested(m_keepSegments[static_cast<std::size_t>(row)].id);
        }
    });
    connect(m_btnClipDup, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row >= 0 && row < static_cast<int>(m_keepSegments.size())) {
            emit timelineSegmentDuplicateRequested(m_keepSegments[static_cast<std::size_t>(row)].id);
        }
    });
    connect(m_btnClipMute, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row >= 0 && row < static_cast<int>(m_keepSegments.size())) {
            emit timelineSegmentToggleMuteRequested(m_keepSegments[static_cast<std::size_t>(row)].id);
        }
    });
    connect(m_btnClipExportOne, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row >= 0 && row < static_cast<int>(m_keepSegments.size())) {
            emit timelineSegmentExportSingleRequested(m_keepSegments[static_cast<std::size_t>(row)].id);
        }
    });
    connect(m_btnClipMergeNext, &QPushButton::clicked, this, [this]() {
        const int row = m_listTimelineClips->currentRow();
        if (row >= 0 && row + 1 < static_cast<int>(m_keepSegments.size())) {
            emit timelineSegmentMergeNextRequested(m_keepSegments[static_cast<std::size_t>(row)].id);
        }
    });
    connect(m_btnClipMergeReload, &QPushButton::clicked, this, &ExportPanel::timelineMergeReloadRequested);
    connect(m_btnClipReset, &QPushButton::clicked, this, &ExportPanel::timelineResetRequested);

    connect(m_btnSpliceAddFiles, &QPushButton::clicked, this, [this]() {
        const QStringList files = QFileDialog::getOpenFileNames(
            this, QStringLiteral("选择多个待拼接的音视频文件"), {},
            QStringLiteral("音视频文件 (*.mp3 *.wav *.aac *.m4a *.flac *.ogg *.opus *.mp4 *.mkv *.mov *.avi *.webm);;所有文件 (*.*)"));
        for (const QString& f : files) {
            const auto probe = MediaProbe::probeFile(f);
            if (probe.success) {
                appendSpliceSource(probe.asset);
            }
        }
    });
    connect(m_btnSpliceFromLib, &QPushButton::clicked, this, &ExportPanel::importLibraryToSpliceRequested);
    connect(m_listSpliceFiles, &QListWidget::currentRowChanged, this, [this](int) {
        updateActionAvailability();
    });
    connect(m_btnSpliceUp, &QPushButton::clicked, this, [this]() {
        const int row = m_listSpliceFiles->currentRow();
        if (row > 0 && row < static_cast<int>(m_spliceSources.size())) {
            std::swap(m_spliceSources[static_cast<std::size_t>(row)],
                      m_spliceSources[static_cast<std::size_t>(row - 1)]);
            refreshSpliceSourcesList();
            m_listSpliceFiles->setCurrentRow(row - 1);
            updateActionAvailability();
        }
    });
    connect(m_btnSpliceDown, &QPushButton::clicked, this, [this]() {
        const int row = m_listSpliceFiles->currentRow();
        if (row >= 0 && row + 1 < static_cast<int>(m_spliceSources.size())) {
            std::swap(m_spliceSources[static_cast<std::size_t>(row)],
                      m_spliceSources[static_cast<std::size_t>(row + 1)]);
            refreshSpliceSourcesList();
            m_listSpliceFiles->setCurrentRow(row + 1);
            updateActionAvailability();
        }
    });
    connect(m_btnSpliceRemove, &QPushButton::clicked, this, [this]() {
        const int row = m_listSpliceFiles->currentRow();
        if (row >= 0 && row < static_cast<int>(m_spliceSources.size())) {
            m_spliceSources.erase(m_spliceSources.begin() + row);
            refreshSpliceSourcesList();
            updateActionAvailability();
        }
    });
    connect(m_btnSpliceClear, &QPushButton::clicked, this, [this]() {
        m_spliceSources.clear();
        refreshSpliceSourcesList();
        updateActionAvailability();
    });

    connect(m_checkNormalize, &QCheckBox::toggled, m_comboLoudnessStd, &QComboBox::setEnabled);
    connect(m_checkLivePreview, &QCheckBox::toggled, this, &ExportPanel::emitLiveFilter);
    connect(m_checkHighpass, &QCheckBox::toggled, this, &ExportPanel::emitLiveFilter);
    connect(m_checkDenoise, &QCheckBox::toggled, this, &ExportPanel::emitLiveFilter);
    connect(m_spinVolumeDb, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &ExportPanel::emitLiveFilter);
    connect(m_spinEqLowDb, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &ExportPanel::emitLiveFilter);
    connect(m_spinEqMidDb, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &ExportPanel::emitLiveFilter);
    connect(m_spinEqHighDb, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &ExportPanel::emitLiveFilter);

    connect(m_btnExportNow, &QPushButton::clicked, this, &ExportPanel::exportCurrentRequested);
    connect(m_btnAddQueue, &QPushButton::clicked, this, &ExportPanel::enqueueCurrentRequested);

    applyDeliveryDefaults(AppSettings::instance().config());
    onModeOrFormatChanged();
    updateActionAvailability();
}

void ExportPanel::setActiveAsset(const std::optional<MediaAsset>& asset) {
    m_updatingUi = true;
    m_asset = asset;
    m_comboTrack->clear();
    m_clip = {};
    m_keepSegments.clear();
    m_lblConcatInfo->setText(QStringLiteral("尚未生成分段，请先点击下方自动检测或在声波上存为分段"));
    m_lblConcatInfo->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 12px;"));
    m_btnExportMarkers->setText(QStringLiteral("批量导出全部分段 (0)"));
    m_btnExportMarkers->setEnabled(false);

    if (m_asset.has_value()) {
        m_editTitle->setText(m_asset->metadata.title);
        m_editArtist->setText(m_asset->metadata.artist);
        m_editAlbum->setText(m_asset->metadata.album);
        m_editCoverPath->setText(m_asset->metadata.coverImagePath);
        if (m_asset->hasAudio) {
            for (const auto& track : m_asset->audioTracks) {
                m_comboTrack->addItem(track.displayLabel(), track.audioIndex);
            }
        }
    } else {
        m_editTitle->clear();
        m_editArtist->clear();
        m_editAlbum->clear();
        m_editCoverPath->clear();
    }

    m_updatingUi = false;
    setClipRegion(m_clip);
    onModeOrFormatChanged();
    updateActionAvailability();
}

void ExportPanel::setClipRegion(const ClipRegion& clip) {
    m_updatingUi = true;
    m_clip = clip;

    if (m_clip.enabled && m_clip.endSec > m_clip.startSec) {
        m_radioClip->setChecked(true);
        m_editStart->setText(formatTimeMs(m_clip.startSec));
        m_editEnd->setText(formatTimeMs(m_clip.endSec));
        m_lblClipDur->setText(QStringLiteral("选区: %1s").arg(m_clip.endSec - m_clip.startSec, 0, 'f', 2));
    } else {
        m_radioFull->setChecked(true);
        m_editStart->setText(formatTimeMs(0.0));
        m_editEnd->setText(formatTimeMs(m_asset.has_value() ? m_asset->durationSec : 0.0));
        m_lblClipDur->setText(QStringLiteral("选区: 0.00s"));
    }
    m_updatingUi = false;
}

void ExportPanel::setKeepSegments(const std::vector<SegmentMarker>& segments) {
    m_keepSegments = segments;
    const int count = static_cast<int>(m_keepSegments.size());
    m_btnExportMarkers->setText(QStringLiteral("批量导出全部分段 (%1)").arg(count));

    if (count > 0) {
        double keptTotal = 0.0;
        for (const auto& s : m_keepSegments) {
            keptTotal += std::max(0.0, s.endSec - s.startSec);
        }
        m_lblConcatInfo->setText(
            QStringLiteral("当前保留 %1 个片段，拼合总时长 %2 (%3 秒)")
                .arg(count)
                .arg(formatTimeShort(keptTotal))
                .arg(keptTotal, 0, 'f', 2));
        m_lblConcatInfo->setStyleSheet(QStringLiteral("color: #2dd4bf; font-size: 12px;"));
    } else {
        m_lblConcatInfo->setText(QStringLiteral("尚未分割/保留片段（可直接点时间轴上方「分割 / 裁剪 / 静音分段」）"));
        m_lblConcatInfo->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 12px;"));
    }
    refreshTimelineClipList();
    updateActionAvailability();
}

void ExportPanel::setSelectedSegmentId(const QString& markerId) {
    m_selectedSegmentId = markerId;
    QSignalBlocker blk(m_listTimelineClips);
    for (int i = 0; i < m_listTimelineClips->count(); ++i) {
        if (m_listTimelineClips->item(i)->data(Qt::UserRole).toString() == markerId) {
            m_listTimelineClips->setCurrentRow(i);
            break;
        }
    }
    updateActionAvailability();
}

void ExportPanel::appendSpliceSource(const MediaAsset& asset) {
    SpliceSourceItem item;
    item.filePath = asset.filePath;
    item.displayName = asset.fileName;
    item.audioIndex = 0;
    item.durationSec = asset.durationSec;
    item.hasVideo = (asset.kind == MediaKind::Video && asset.videoTrack.has_value());
    item.hasAudio = asset.hasAudio;
    if (asset.videoTrack.has_value()) {
        item.videoWidth = std::max(16, asset.videoTrack->width);
        item.videoHeight = std::max(16, asset.videoTrack->height);
    }
    m_spliceSources.push_back(std::move(item));
    refreshSpliceSourcesList();
    updateActionAvailability();
}

void ExportPanel::setSpliceSourcesFromAssets(const std::vector<MediaAsset>& assets) {
    m_spliceSources.clear();
    for (const auto& a : assets) {
        appendSpliceSource(a);
    }
}

void ExportPanel::setExportMode(ExportMode mode) {
    const int idx = m_comboMode->findData(static_cast<int>(mode));
    if (idx >= 0 && m_comboMode->currentIndex() != idx) {
        m_comboMode->setCurrentIndex(idx);
    }
}

void ExportPanel::refreshTimelineClipList() {
    QSignalBlocker blk(m_listTimelineClips);
    m_listTimelineClips->clear();
    int selRow = -1;
    for (int i = 0; i < static_cast<int>(m_keepSegments.size()); ++i) {
        const auto& s = m_keepSegments[static_cast<std::size_t>(i)];
        const double dur = std::max(0.0, s.endSec - s.startSec);
        const QString mutePrefix = s.muted ? QStringLiteral("[已静音] ") : QString();
        const QString text = QStringLiteral("#%1 %2%3  [%4 → %5 · %6s]")
                                 .arg(i + 1)
                                 .arg(mutePrefix,
                                      s.label.isEmpty() ? QStringLiteral("片段") : s.label,
                                      formatTimeShort(s.startSec),
                                      formatTimeShort(s.endSec))
                                 .arg(dur, 0, 'f', 2);
        auto* item = new QListWidgetItem(text, m_listTimelineClips);
        if (s.muted) {
            item->setForeground(QColor(QStringLiteral("#94a3b8")));
        }
        item->setData(Qt::UserRole, s.id);
        if (!m_selectedSegmentId.isEmpty() && s.id == m_selectedSegmentId) {
            selRow = i;
        }
    }
    if (selRow >= 0) {
        m_listTimelineClips->setCurrentRow(selRow);
    }
}

void ExportPanel::refreshSpliceSourcesList() {
    QSignalBlocker blk(m_listSpliceFiles);
    m_listSpliceFiles->clear();
    double totalDur = 0.0;
    for (int i = 0; i < static_cast<int>(m_spliceSources.size()); ++i) {
        const auto& s = m_spliceSources[static_cast<std::size_t>(i)];
        totalDur += std::max(0.0, s.durationSec);
        const QString tag = s.hasVideo ? QStringLiteral("视频") : QStringLiteral("音频");
        const QString text = QStringLiteral("#%1 [%2] %3 (%4)")
                                 .arg(i + 1)
                                 .arg(tag, s.displayName, formatTimeShort(s.durationSec));
        m_listSpliceFiles->addItem(text);
    }
    if (m_spliceSources.size() >= 2) {
        m_lblSpliceInfo->setText(
            QStringLiteral("已就绪 %1 个文件，拼接总时长 %2 (%3 秒)")
                .arg(m_spliceSources.size())
                .arg(formatTimeShort(totalDur))
                .arg(totalDur, 0, 'f', 1));
        m_lblSpliceInfo->setStyleSheet(QStringLiteral("color: #2dd4bf; font-size: 12px;"));
    } else {
        m_lblSpliceInfo->setText(QStringLiteral("请添加至少 2 个待拼接文件（右键媒体库或点击下方导入）"));
        m_lblSpliceInfo->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 12px;"));
    }
}

void ExportPanel::setSubtitleFilePath(const QString& path) {
    m_editSubtitlePath->setText(path);
    onModeOrFormatChanged();
}

void ExportPanel::setSubtitleBurnStyle(const SubtitleBurnStyle& style) {
    const bool prevUpdating = m_updatingUi;
    m_updatingUi = true;
    m_burnStyle = style;
    m_burnStyle.alignment = clampSubtitleAlignment(m_burnStyle.alignment);
    if (m_comboSubFont) {
        QSignalBlocker bFont(m_comboSubFont);
        m_comboSubFont->setCurrentFont(QFont(m_burnStyle.fontName));
    }
    if (m_spinSubFontSize) {
        QSignalBlocker bSz(m_spinSubFontSize);
        m_spinSubFontSize->setValue(std::clamp(m_burnStyle.fontSize, 10, 72));
    }
    if (m_spinSubOutline) {
        QSignalBlocker bOut(m_spinSubOutline);
        m_spinSubOutline->setValue(std::clamp(m_burnStyle.outlineWidth, 0.0, 6.0));
    }
    if (m_comboSubAlign) {
        QSignalBlocker bAlign(m_comboSubAlign);
        const int idx = m_comboSubAlign->findData(m_burnStyle.alignment);
        m_comboSubAlign->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_spinSubMarginV) {
        QSignalBlocker bMar(m_spinSubMarginV);
        m_spinSubMarginV->setValue(std::clamp(m_burnStyle.marginV, 0, 240));
    }
    ui::updateColorSwatchButton(m_btnSubPrimaryColor, m_burnStyle.primaryColorHex, QStringLiteral("主"));
    ui::updateColorSwatchButton(m_btnSubSecondaryColor, m_burnStyle.secondaryColorHex, QStringLiteral("副"));
    ui::updateColorSwatchButton(m_btnSubOutlineColor, m_burnStyle.outlineColorHex, QStringLiteral("边"));
    ui::updateColorSwatchButton(m_btnSubBgColor, m_burnStyle.backgroundColorHex, QStringLiteral("底"));
    if (m_checkSubBgEnabled) {
        QSignalBlocker bBgEn(m_checkSubBgEnabled);
        m_checkSubBgEnabled->setChecked(m_burnStyle.backgroundEnabled);
    }
    if (m_spinSubBgOpacity) {
        QSignalBlocker bBgOp(m_spinSubBgOpacity);
        m_spinSubBgOpacity->setValue(std::clamp(m_burnStyle.backgroundOpacityPct, 10, 100));
        m_spinSubBgOpacity->setEnabled(m_burnStyle.backgroundEnabled);
    }
    if (m_btnSubBgColor) {
        m_btnSubBgColor->setEnabled(m_burnStyle.backgroundEnabled);
    }
    if (m_btnSubSecondaryColor) {
        m_btnSubSecondaryColor->setEnabled(m_burnStyle.applyBilingualSecondaryColor);
    }
    m_updatingUi = prevUpdating;
    refreshBurnStyleSummary();
}

QString ExportPanel::liveAudioFilterChain() const {
    if (!m_checkLivePreview || !m_checkLivePreview->isChecked()) {
        return {};
    }
    return buildAudioDspFilters(buildPreset(), 0.0, false).join(QLatin1Char(','));
}

void ExportPanel::emitLiveFilter() {
    if (!m_updatingUi) {
        emit liveFilterChanged(liveAudioFilterChain());
    }
}

void ExportPanel::setDefaultOutputDir(const QString& dir) {
    if (!dir.isEmpty()) {
        m_editOutputDir->setText(dir);
    }
}

void ExportPanel::applyDeliveryDefaults(const AppConfig& cfg) {
    m_updatingUi = true;
    setDefaultOutputDir(cfg.defaultOutputDir);
    if (m_checkExportToSourceDir) {
        QSignalBlocker bSrc(m_checkExportToSourceDir);
        m_checkExportToSourceDir->setChecked(cfg.exportToSourceDir);
        m_editOutputDir->setEnabled(!cfg.exportToSourceDir);
        m_btnBrowseDir->setEnabled(!cfg.exportToSourceDir);
    }

    const int fmtIdx = m_comboFormat->findData(static_cast<int>(cfg.defaultAudioFormat));
    if (fmtIdx >= 0) m_comboFormat->setCurrentIndex(fmtIdx);

    const int brIdx = m_comboBitrate->findData(cfg.defaultAudioBitrateKbps);
    if (brIdx >= 0) m_comboBitrate->setCurrentIndex(brIdx);

    const int confIdx = m_comboConflict->findData(static_cast<int>(cfg.defaultConflictStrategy));
    if (confIdx >= 0) m_comboConflict->setCurrentIndex(confIdx);

    const int stdIdx = m_comboLoudnessStd->findData(static_cast<int>(cfg.defaultLoudnessStandard));
    if (stdIdx >= 0) {
        m_comboLoudnessStd->setCurrentIndex(stdIdx);
    }
    m_videoQuality = cfg.defaultVideoQuality;
    setSubtitleBurnStyle(cfg.defaultBurnStyle);
    m_updatingUi = false;
    onModeOrFormatChanged();
    refreshBurnStyleSummary();
}

void ExportPanel::refreshBurnStyleSummary() {
    if (!m_lblBurnStyleSummary) return;
    const QString bilingualMode = m_burnStyle.applyBilingualSecondaryColor
                                      ? QStringLiteral("双语双色 (%1 / %2)")
                                            .arg(m_burnStyle.primaryColorHex, m_burnStyle.secondaryColorHex)
                                      : QStringLiteral("单色 (%1)").arg(m_burnStyle.primaryColorHex);
    const QString bgDesc = m_burnStyle.backgroundEnabled
                               ? QStringLiteral(" · 底框 %1 (%2%)")
                                     .arg(normalizeHexRgb(m_burnStyle.backgroundColorHex, QStringLiteral("#0F172A")))
                                     .arg(std::clamp(m_burnStyle.backgroundOpacityPct, 10, 100))
                               : QStringLiteral(" · 无背景");
    m_lblBurnStyleSummary->setText(
        QStringLiteral("当前样式：%1 %2px · %3 · %4 · 边距 %5px · 描边 %6px%7")
            .arg(m_burnStyle.fontName)
            .arg(m_burnStyle.fontSize)
            .arg(subtitleAlignmentDisplayName(m_burnStyle.alignment), bilingualMode)
            .arg(m_burnStyle.marginV)
            .arg(m_burnStyle.outlineWidth, 0, 'f', 1)
            .arg(bgDesc));
}

void ExportPanel::setCoverImagePath(const QString& path) {
    m_editCoverPath->setText(path);
}

void ExportPanel::setExternalAudioPath(const QString& path) {
    m_editExtAudio->setText(path);
}

int ExportPanel::selectedAudioIndex() const {
    if (m_comboTrack->count() == 0) return 0;
    return m_comboTrack->currentData().toInt();
}

void ExportPanel::onModeOrFormatChanged() {
    const auto mode = static_cast<ExportMode>(m_comboMode->currentData().toInt());
    const bool isAudioEnc = (mode == ExportMode::AudioOnly ||
                             mode == ExportMode::ConcatKeepAudio ||
                             mode == ExportMode::SpliceFilesAudio);
    const bool isDspVisible = isAudioEnc;
    const bool isMux = (mode == ExportMode::VideoMuxAudio);
    const bool isSubBurn = (mode == ExportMode::VideoBurnSubtitles);
    const bool hasVideoSubOverlay = m_asset.has_value() &&
                                    (m_asset->kind == MediaKind::Video) &&
                                    !m_editSubtitlePath->text().trimmed().isEmpty();
    const bool isConcat = (mode == ExportMode::ConcatKeepAudio || mode == ExportMode::ConcatKeepVideo);
    const bool isSplice = (mode == ExportMode::SpliceFilesAudio || mode == ExportMode::SpliceFilesVideo);

    m_encGroup->setVisible(isAudioEnc);
    m_dspGroup->setVisible(isDspVisible);
    m_metaGroup->setVisible(mode == ExportMode::AudioOnly);
    m_muxGroup->setVisible(isMux);
    m_subBurnGroup->setVisible(isSubBurn || hasVideoSubOverlay);
    m_concatGroup->setVisible(isConcat);
    m_spliceGroup->setVisible(isSplice);
    if (m_rangeGroup) {
        m_rangeGroup->setVisible(!isConcat && !isSplice);
    }

    if (m_spinConcatCrossfade) {
        m_spinConcatCrossfade->setEnabled(mode == ExportMode::ConcatKeepAudio);
    }
    if (m_spinSpliceCrossfade) {
        m_spinSpliceCrossfade->setEnabled(mode == ExportMode::SpliceFilesAudio);
    }

    if (isAudioEnc) {
        const auto fmt = static_cast<AudioOutputFormat>(m_comboFormat->currentData().toInt());
        const bool isLossy = (fmt == AudioOutputFormat::MP3 ||
                              fmt == AudioOutputFormat::AAC ||
                              fmt == AudioOutputFormat::OGG ||
                              fmt == AudioOutputFormat::OPUS);
        const bool isWav = (fmt == AudioOutputFormat::WAV);
        m_comboBitrate->setEnabled(isLossy);
        m_comboWavDepth->setEnabled(isWav);
    }
    updateActionAvailability();
}

void ExportPanel::onClipInputEdited() {
    if (m_updatingUi || !m_asset.has_value()) return;
    bool okStart = false, okEnd = false;
    double s = parseTimeText(m_editStart->text(), &okStart);
    double e = parseTimeText(m_editEnd->text(), &okEnd);
    if (!okStart || !okEnd) {
        setClipRegion(m_clip);
        return;
    }

    const double maxDur = std::max(0.0, m_asset->durationSec);
    s = std::clamp(s, 0.0, maxDur);
    e = std::clamp(e, 0.0, maxDur);
    if (e <= s + 0.05) return;

    m_clip.enabled = true;
    m_clip.startSec = s;
    m_clip.endSec = e;
    setClipRegion(m_clip);
    emit clipRegionEdited(m_clip);
}

void ExportPanel::updateActionAvailability() {
    const bool hasAsset = m_asset.has_value();
    const bool hasAudio = hasAsset && m_asset->hasAudio;
    const bool isVideo = hasAsset && m_asset->kind == MediaKind::Video;
    const auto mode = static_cast<ExportMode>(m_comboMode->currentData().toInt());

    bool canRun = false;
    if (mode == ExportMode::AudioOnly || mode == ExportMode::ConcatKeepAudio) {
        canRun = hasAudio;
    } else if (mode == ExportMode::VideoTrimCopy ||
               mode == ExportMode::VideoMute ||
               mode == ExportMode::VideoMuxAudio ||
               mode == ExportMode::VideoBurnSubtitles ||
               mode == ExportMode::ConcatKeepVideo) {
        canRun = isVideo;
    } else if (mode == ExportMode::SpliceFilesAudio) {
        canRun = m_spliceSources.size() >= 2 &&
                 std::all_of(m_spliceSources.begin(), m_spliceSources.end(),
                             [](const SpliceSourceItem& s) { return s.hasAudio; });
    } else if (mode == ExportMode::SpliceFilesVideo) {
        canRun = m_spliceSources.size() >= 2 &&
                 std::all_of(m_spliceSources.begin(), m_spliceSources.end(),
                             [](const SpliceSourceItem& s) { return s.hasVideo; });
    }

    const int clipRow = m_listTimelineClips ? m_listTimelineClips->currentRow() : -1;
    const int clipCount = static_cast<int>(m_keepSegments.size());
    if (m_btnClipUp) m_btnClipUp->setEnabled(clipRow > 0 && clipRow < clipCount);
    if (m_btnClipDown) m_btnClipDown->setEnabled(clipRow >= 0 && clipRow + 1 < clipCount);
    if (m_btnClipRename) m_btnClipRename->setEnabled(clipRow >= 0 && clipRow < clipCount);
    if (m_btnClipDup) m_btnClipDup->setEnabled(clipRow >= 0 && clipRow < clipCount);
    if (m_btnClipMute) m_btnClipMute->setEnabled(clipRow >= 0 && clipRow < clipCount);
    if (m_btnClipExportOne) m_btnClipExportOne->setEnabled(hasAsset && clipRow >= 0 && clipRow < clipCount);
    const bool canMergeAdj = (clipRow >= 0 && clipRow + 1 < clipCount) &&
                             (m_keepSegments[static_cast<std::size_t>(clipRow)].muted ==
                              m_keepSegments[static_cast<std::size_t>(clipRow + 1)].muted) &&
                             (std::abs(m_keepSegments[static_cast<std::size_t>(clipRow + 1)].startSec -
                                       m_keepSegments[static_cast<std::size_t>(clipRow)].endSec) <= 0.05);
    if (m_btnClipMergeNext) m_btnClipMergeNext->setEnabled(canMergeAdj);
    if (m_btnClipMergeReload) m_btnClipMergeReload->setEnabled(hasAsset && clipCount >= 2);
    if (m_btnClipDel) m_btnClipDel->setEnabled(clipRow >= 0 && clipRow < clipCount);
    if (m_btnClipReset) m_btnClipReset->setEnabled(hasAsset && clipCount > 0);

    const int spRow = m_listSpliceFiles ? m_listSpliceFiles->currentRow() : -1;
    const int spCount = static_cast<int>(m_spliceSources.size());
    if (m_btnSpliceUp) m_btnSpliceUp->setEnabled(spRow > 0 && spRow < spCount);
    if (m_btnSpliceDown) m_btnSpliceDown->setEnabled(spRow >= 0 && spRow + 1 < spCount);
    if (m_btnSpliceRemove) m_btnSpliceRemove->setEnabled(spRow >= 0 && spRow < spCount);
    if (m_btnSpliceClear) m_btnSpliceClear->setEnabled(spCount > 0);

    m_btnExportNow->setEnabled(canRun);
    m_btnAddQueue->setEnabled(canRun);
    m_comboTrack->setEnabled(hasAudio && m_asset->audioTracks.size() > 1);
    m_btnCaptureCover->setEnabled(isVideo);
    m_btnDetectSilenceForConcat->setEnabled(hasAudio);
    m_radioClip->setEnabled(hasAsset);
    m_editStart->setEnabled(hasAsset);
    m_editEnd->setEnabled(hasAsset);
    m_btnClearClip->setEnabled(hasAsset);
    m_btnAddMarker->setEnabled(hasAsset);
    m_btnExportMarkers->setEnabled(hasAsset && !m_keepSegments.empty());
}

TranscodePreset ExportPanel::buildPreset() const {
    TranscodePreset p;
    p.exportMode = static_cast<ExportMode>(m_comboMode->currentData().toInt());
    p.format = static_cast<AudioOutputFormat>(m_comboFormat->currentData().toInt());
    p.audioIndex = selectedAudioIndex();
    if (m_comboBitrate->isEnabled()) {
        p.bitrateKbps = m_comboBitrate->currentData().toInt();
    } else {
        p.bitrateKbps.reset();
    }
    const int sr = m_comboSampleRate->currentData().toInt();
    if (sr > 0) p.sampleRate = sr;

    const int ch = m_comboChannels->currentData().toInt();
    if (ch > 0) p.channels = ch;

    p.wavBitDepth = m_comboWavDepth->currentData().toInt();
    p.normalizeLoudness = m_checkNormalize->isChecked();
    p.loudnessStandard = static_cast<LoudnessStandard>(m_comboLoudnessStd->currentData().toInt());
    p.denoiseAudio = m_checkDenoise->isChecked();
    p.highpassEnabled = m_checkHighpass->isChecked();
    p.eqLowDb = m_spinEqLowDb->value();
    p.eqMidDb = m_spinEqMidDb->value();
    p.eqHighDb = m_spinEqHighDb->value();
    p.volumeDb = m_spinVolumeDb->value();
    p.tempo = m_spinTempo->value();
    p.fadeInSec = m_spinFadeIn->value();
    p.fadeOutSec = m_spinFadeOut->value();

    p.externalAudioPath = m_editExtAudio->text().trimmed();
    p.muxMode = static_cast<MuxAudioMode>(m_comboMuxMode->currentData().toInt());
    p.subtitleFilePath = m_editSubtitlePath->text().trimmed();
    p.subtitleStyle = m_burnStyle;
    p.videoQuality = m_videoQuality;
    p.keepSegments = m_keepSegments;
    p.spliceSources = m_spliceSources;
    p.segmentCrossfadeSec = (p.exportMode == ExportMode::SpliceFilesAudio && m_spinSpliceCrossfade)
                                ? m_spinSpliceCrossfade->value()
                                : (m_spinConcatCrossfade ? m_spinConcatCrossfade->value() : 0.0);

    p.metadata.title = m_editTitle->text().trimmed();
    p.metadata.artist = m_editArtist->text().trimmed();
    p.metadata.album = m_editAlbum->text().trimmed();
    p.metadata.coverImagePath = m_editCoverPath->text().trimmed();

    p.clip = m_clip;
    p.clip.enabled = m_radioClip->isChecked() && m_clip.endSec > m_clip.startSec + 0.05;
    p.outputDir = (m_checkExportToSourceDir && m_checkExportToSourceDir->isChecked())
                      ? QString()
                      : m_editOutputDir->text().trimmed();
    p.conflictStrategy = static_cast<ConflictStrategy>(m_comboConflict->currentData().toInt());
    return p;
}

} // namespace mm
