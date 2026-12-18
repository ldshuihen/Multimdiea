#include "SubtitleDialog.hpp"
#include "SettingsDialog.hpp"
#include "SubtitleStyleUiHelper.hpp"
#include "ThemePalette.hpp"
#include "core/AppSettings.hpp"
#include "core/WaveformCache.hpp"

#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace mm {

SubtitleDialog::SubtitleDialog(const MediaAsset& asset,
                               int audioIndex,
                               const std::vector<SubtitleSegment>& initialSubtitles,
                               std::optional<SubtitleBurnStyle> initialStyle,
                               QWidget* parent)
    : QDialog(parent),
      m_asset(asset),
      m_audioIndex(audioIndex),
      m_subStyle(initialStyle.value_or(AppSettings::instance().config().defaultBurnStyle)) {
    m_subStyle.alignment = clampSubtitleAlignment(m_subStyle.alignment);
    setWindowTitle(QStringLiteral("多模型 AI 语音转字幕与智能校对 (Whisper / 千问 / 豆包 / 腾讯 / 百度 / Ollama) - %1").arg(asset.fileName));
    resize(920, 660);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(8);

    // 1. ASR Recognition Bar
    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(6);

    m_comboAsrProfile = new QComboBox(this);
    m_comboAsrProfile->setMinimumWidth(230);

    m_comboLanguage = new QComboBox(this);
    m_comboLanguage->addItem(QStringLiteral("自动检测"), QStringLiteral("auto"));
    m_comboLanguage->addItem(QStringLiteral("中文 (zh)"), QStringLiteral("zh"));
    m_comboLanguage->addItem(QStringLiteral("英语 (en)"), QStringLiteral("en"));
    m_comboLanguage->addItem(QStringLiteral("日语 (ja)"), QStringLiteral("ja"));
    m_comboLanguage->addItem(QStringLiteral("韩语 (ko)"), QStringLiteral("ko"));

    m_btnManageModels = new QPushButton(QStringLiteral("模型管理 / 下载"), this);
    m_btnImportSub = new QPushButton(QStringLiteral("导入字幕..."), this);
    m_btnImportSub->setToolTip(QStringLiteral("支持导入 .srt / .vtt / .ass / .ssa / .lrc / .sbv / .ttml / .json / .bcc / .csv"));
    m_btnRun = new QPushButton(QStringLiteral("开始 AI 识别"), this);
    m_btnRun->setObjectName(QStringLiteral("primaryButton"));

    topRow->addWidget(new QLabel(QStringLiteral("ASR 模型:"), this));
    topRow->addWidget(m_comboAsrProfile, 1);
    topRow->addWidget(m_comboLanguage);
    topRow->addWidget(m_btnManageModels);
    topRow->addWidget(m_btnImportSub);
    topRow->addWidget(m_btnRun);
    root->addLayout(topRow);

    // 2. Progress Row
    auto* progRow = new QHBoxLayout();
    m_progressBar = new QProgressBar(this);
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_lblStatus = new QLabel(
        QStringLiteral("支持 Whisper / 通义千问 / 豆包 / 腾讯 / 百度语音转录，及本地 Ollama / 文心 / 混元字幕校对与翻译（双击行可跳转）"),
        this);
    m_lblStatus->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    progRow->addWidget(m_progressBar, 1);
    progRow->addWidget(m_lblStatus, 2);
    root->addLayout(progRow);

    // 3. Editable Subtitle Table + quick editing tools
    auto* tableToolsRow = new QHBoxLayout();
    tableToolsRow->setSpacing(6);
    m_btnAddRow = new QPushButton(QStringLiteral("+ 新增字幕行"), this);
    m_btnDelRow = new QPushButton(QStringLiteral("删除选中行"), this);
    m_btnMergeRows = new QPushButton(QStringLiteral("合并选中行"), this);
    m_btnMergeRows->setToolTip(QStringLiteral("选中 2 条或更多连续字幕合并为 1 条，并自动取首尾时间范围"));
    m_btnSplitLine = new QPushButton(QStringLiteral("拆分长句"), this);
    m_btnSplitLine->setToolTip(QStringLiteral("按标点或语义中点将当前选中行一分为二，并按字数比例分配起止时间"));
    m_btnShiftTime = new QPushButton(QStringLiteral("整体时间偏移..."), this);
    m_btnShiftTime->setToolTip(QStringLiteral("将全部字幕的起止时间统一提前或延后指定秒数（用于校正音画字幕不同步）"));
    tableToolsRow->addWidget(m_btnAddRow);
    tableToolsRow->addWidget(m_btnDelRow);
    tableToolsRow->addWidget(m_btnMergeRows);
    tableToolsRow->addWidget(m_btnSplitLine);
    tableToolsRow->addWidget(m_btnShiftTime);
    tableToolsRow->addStretch(1);
    root->addLayout(tableToolsRow);

    auto* findReplaceRow = new QHBoxLayout();
    findReplaceRow->setSpacing(6);
    m_editFind = new QLineEdit(this);
    m_editFind->setPlaceholderText(QStringLiteral("查找字幕关键词..."));
    m_editFind->setClearButtonEnabled(true);
    m_editReplace = new QLineEdit(this);
    m_editReplace->setPlaceholderText(QStringLiteral("替换为..."));
    m_editReplace->setClearButtonEnabled(true);
    m_btnFindNext = new QPushButton(QStringLiteral("查找下一处"), this);
    m_btnReplaceAll = new QPushButton(QStringLiteral("全部替换"), this);
    findReplaceRow->addWidget(new QLabel(QStringLiteral("查找:"), this));
    findReplaceRow->addWidget(m_editFind, 1);
    findReplaceRow->addWidget(new QLabel(QStringLiteral("替换:"), this));
    findReplaceRow->addWidget(m_editReplace, 1);
    findReplaceRow->addWidget(m_btnFindNext);
    findReplaceRow->addWidget(m_btnReplaceAll);
    root->addLayout(findReplaceRow);

    m_table = new QTableWidget(0, 4, this);
    m_table->setHorizontalHeaderLabels({
        QStringLiteral("#"),
        QStringLiteral("开始时间"),
        QStringLiteral("结束时间"),
        QStringLiteral("字幕文本（可直接双击编辑修改）")
    });
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_table->setAlternatingRowColors(true);
    root->addWidget(m_table, 1);

    // 4. LLM Post-Processing Row (Qwen-Plus / Ollama)
    auto* llmRow = new QHBoxLayout();
    llmRow->setSpacing(6);
    m_comboLlmProfile = new QComboBox(this);
    m_comboLlmProfile->setMinimumWidth(200);

    m_comboTargetLang = new QComboBox(this);
    m_comboTargetLang->addItem(QStringLiteral("翻译目标: 英文"), QStringLiteral("英文"));
    m_comboTargetLang->addItem(QStringLiteral("翻译目标: 中文"), QStringLiteral("中文"));
    m_comboTargetLang->addItem(QStringLiteral("翻译目标: 日文"), QStringLiteral("日文"));
    m_comboTargetLang->addItem(QStringLiteral("翻译目标: 韩文"), QStringLiteral("韩文"));

    m_btnProofread = new QPushButton(QStringLiteral("AI 润色校对"), this);
    m_btnTranslate = new QPushButton(QStringLiteral("AI 双语翻译"), this);
    m_btnSummarize = new QPushButton(QStringLiteral("AI 内容纪要"), this);

    llmRow->addWidget(new QLabel(QStringLiteral("LLM 引擎:"), this));
    llmRow->addWidget(m_comboLlmProfile, 1);
    llmRow->addWidget(m_btnProofread);
    llmRow->addWidget(m_comboTargetLang);
    llmRow->addWidget(m_btnTranslate);
    llmRow->addWidget(m_btnSummarize);
    root->addLayout(llmRow);

    // 4.5 Inline Video Subtitle Font / Size / Position / Color Controls
    auto* styleGroup = new QGroupBox(QStringLiteral("视频字幕显示样式（字体 / 大小 / 画面位置 / 颜色，调整即同步视频显示与导出）"), this);
    auto* styleOuter = new QVBoxLayout(styleGroup);
    styleOuter->setContentsMargins(8, 6, 8, 6);
    styleOuter->setSpacing(6);

    auto* presetRow = new QHBoxLayout();
    presetRow->setSpacing(6);
    presetRow->addWidget(new QLabel(QStringLiteral("快捷样式预设:"), styleGroup));
    auto* btnPresetClassic = new QPushButton(QStringLiteral("电影白字黑边"), styleGroup);
    auto* btnPresetShort = new QPushButton(QStringLiteral("短视频醒目黄"), styleGroup);
    auto* btnPresetCinema = new QPushButton(QStringLiteral("影院半透底框"), styleGroup);
    for (auto* btn : {btnPresetClassic, btnPresetShort, btnPresetCinema}) {
        btn->setStyleSheet(QStringLiteral("padding: 2px 10px; font-size: 11px;"));
        presetRow->addWidget(btn);
    }
    presetRow->addStretch(1);
    styleOuter->addLayout(presetRow);

    connect(btnPresetClassic, &QPushButton::clicked, this, [this]() {
        applyStylePreset(18, 2, 28, 2.2, QStringLiteral("#FFFFFF"), QStringLiteral("#000000"),
                         false, QStringLiteral("#0F172A"), 70, QStringLiteral("电影白字黑边"));
    });
    connect(btnPresetShort, &QPushButton::clicked, this, [this]() {
        applyStylePreset(24, 2, 44, 2.8, QStringLiteral("#FACC15"), QStringLiteral("#0F172A"),
                         false, QStringLiteral("#0F172A"), 70, QStringLiteral("短视频醒目黄"));
    });
    connect(btnPresetCinema, &QPushButton::clicked, this, [this]() {
        applyStylePreset(18, 2, 24, 1.0, QStringLiteral("#F8FAFC"), QStringLiteral("#0F172A"),
                         true, QStringLiteral("#0F172A"), 72, QStringLiteral("影院半透底框"));
    });

    auto* styleRow1 = new QHBoxLayout();
    styleRow1->setSpacing(6);
    m_comboSubFont = new QFontComboBox(styleGroup);
    m_comboSubFont->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_comboSubFont->setMinimumContentsLength(9);
    m_comboSubFont->setCurrentFont(QFont(m_subStyle.fontName));

    m_spinSubFontSize = new QSpinBox(styleGroup);
    m_spinSubFontSize->setRange(10, 72);
    m_spinSubFontSize->setSuffix(QStringLiteral(" px"));
    m_spinSubFontSize->setValue(std::clamp(m_subStyle.fontSize, 10, 72));

    m_comboSubAlign = new QComboBox(styleGroup);
    ui::fillSubtitleAlignmentCombo(m_comboSubAlign);
    const int alignIdx = m_comboSubAlign->findData(m_subStyle.alignment);
    m_comboSubAlign->setCurrentIndex(alignIdx >= 0 ? alignIdx : 0);

    m_spinSubMarginV = new QSpinBox(styleGroup);
    m_spinSubMarginV->setRange(0, 240);
    m_spinSubMarginV->setSingleStep(4);
    m_spinSubMarginV->setSuffix(QStringLiteral(" px"));
    m_spinSubMarginV->setValue(std::clamp(m_subStyle.marginV, 0, 240));

    styleRow1->addWidget(new QLabel(QStringLiteral("字体:"), styleGroup));
    styleRow1->addWidget(m_comboSubFont, 1);
    styleRow1->addWidget(new QLabel(QStringLiteral("大小:"), styleGroup));
    styleRow1->addWidget(m_spinSubFontSize);
    styleRow1->addWidget(new QLabel(QStringLiteral("位置:"), styleGroup));
    styleRow1->addWidget(m_comboSubAlign);
    styleRow1->addWidget(new QLabel(QStringLiteral("边距:"), styleGroup));
    styleRow1->addWidget(m_spinSubMarginV);
    styleOuter->addLayout(styleRow1);

    auto* styleRow2 = new QHBoxLayout();
    styleRow2->setSpacing(6);
    m_spinSubOutline = new QDoubleSpinBox(styleGroup);
    m_spinSubOutline->setRange(0.0, 6.0);
    m_spinSubOutline->setSingleStep(0.5);
    m_spinSubOutline->setSuffix(QStringLiteral(" px"));
    m_spinSubOutline->setValue(std::clamp(m_subStyle.outlineWidth, 0.0, 6.0));

    m_btnSubPrimaryColor = new QPushButton(styleGroup);
    m_btnSubSecondaryColor = new QPushButton(styleGroup);
    m_btnSubOutlineColor = new QPushButton(styleGroup);
    ui::updateColorSwatchButton(m_btnSubPrimaryColor, m_subStyle.primaryColorHex, QStringLiteral("主色"));
    ui::updateColorSwatchButton(m_btnSubSecondaryColor, m_subStyle.secondaryColorHex, QStringLiteral("副色"));
    ui::updateColorSwatchButton(m_btnSubOutlineColor, m_subStyle.outlineColorHex, QStringLiteral("描边色"));
    m_btnSubSecondaryColor->setEnabled(m_subStyle.applyBilingualSecondaryColor);

    m_checkSubBilingual = new QCheckBox(QStringLiteral("双语分色"), styleGroup);
    m_checkSubBilingual->setChecked(m_subStyle.applyBilingualSecondaryColor);

    styleRow2->addWidget(new QLabel(QStringLiteral("描边粗细:"), styleGroup));
    styleRow2->addWidget(m_spinSubOutline);
    styleRow2->addWidget(m_btnSubPrimaryColor);
    styleRow2->addWidget(m_btnSubSecondaryColor);
    styleRow2->addWidget(m_btnSubOutlineColor);
    styleRow2->addWidget(m_checkSubBilingual);
    styleRow2->addStretch(1);
    styleOuter->addLayout(styleRow2);

    auto* styleRow3 = new QHBoxLayout();
    styleRow3->setSpacing(6);
    m_checkSubBgEnabled = new QCheckBox(QStringLiteral("启用背景底框"), styleGroup);
    m_checkSubBgEnabled->setChecked(m_subStyle.backgroundEnabled);
    m_btnSubBgColor = new QPushButton(styleGroup);
    ui::updateColorSwatchButton(m_btnSubBgColor, m_subStyle.backgroundColorHex, QStringLiteral("背景色"));
    m_btnSubBgColor->setEnabled(m_subStyle.backgroundEnabled);
    m_spinSubBgOpacity = new QSpinBox(styleGroup);
    m_spinSubBgOpacity->setRange(10, 100);
    m_spinSubBgOpacity->setSingleStep(5);
    m_spinSubBgOpacity->setSuffix(QStringLiteral(" %"));
    m_spinSubBgOpacity->setValue(std::clamp(m_subStyle.backgroundOpacityPct, 10, 100));
    m_spinSubBgOpacity->setEnabled(m_subStyle.backgroundEnabled);

    styleRow3->addWidget(m_checkSubBgEnabled);
    styleRow3->addWidget(m_btnSubBgColor);
    styleRow3->addWidget(new QLabel(QStringLiteral("背景不透明度:"), styleGroup));
    styleRow3->addWidget(m_spinSubBgOpacity);
    styleRow3->addStretch(1);
    styleOuter->addLayout(styleRow3);
    root->addWidget(styleGroup);

    // 5. Bottom Actions & Timeline/Video Apply
    m_checkAutoApplyVideo = new QCheckBox(
        QStringLiteral("识别 / 校对完成后自动挂载到视频对应时间位置与声波时间轴（按「设置」画面位置/外观实时呈现）"),
        this);
    m_checkAutoApplyVideo->setChecked(AppSettings::instance().config().autoApplySubtitlesToVideo);
    m_checkAutoApplyVideo->setStyleSheet(QStringLiteral("font-size: 12px;"));
    connect(m_checkAutoApplyVideo, &QCheckBox::toggled, this, [](bool checked) {
        AppConfig cfg = AppSettings::instance().config();
        if (cfg.autoApplySubtitlesToVideo != checked) {
            cfg.autoApplySubtitlesToVideo = checked;
            AppSettings::instance().updateConfig(cfg);
        }
    });
    root->addWidget(m_checkAutoApplyVideo);

    auto* bottomRow = new QHBoxLayout();
    m_btnApplyWorkbench = new QPushButton(QStringLiteral("同步到视频预览与时间轴"), this);
    m_btnApplyWorkbench->setObjectName(QStringLiteral("accentButton"));
    m_btnApplyAndBurn = new QPushButton(QStringLiteral("应用并切到视频硬烧录"), this);
    m_btnApplyAndBurn->setToolTip(QStringLiteral("将字幕挂入当前视频并自动切到右侧「视频硬字幕烧录」模式调整位置/导出"));
    m_btnSrt = new QPushButton(QStringLiteral("导出 .SRT"), this);
    m_btnVtt = new QPushButton(QStringLiteral("导出 .VTT"), this);
    m_btnAss = new QPushButton(QStringLiteral("导出 .ASS"), this);
    m_btnMoreFormats = new QPushButton(QStringLiteral("更多字幕格式 ▾"), this);
    auto* moreMenu = new QMenu(m_btnMoreFormats);
    for (SubtitleExportFormat fmt : {
             SubtitleExportFormat::Lrc,
             SubtitleExportFormat::Sbv,
             SubtitleExportFormat::Ttml,
             SubtitleExportFormat::Json,
             SubtitleExportFormat::Csv,
             SubtitleExportFormat::Markdown,
             SubtitleExportFormat::Txt}) {
        QAction* act = moreMenu->addAction(subtitleFormatDisplayName(fmt));
        connect(act, &QAction::triggered, this, [this, fmt]() {
            exportSubtitleFormat(fmt);
        });
    }
    moreMenu->addSeparator();
    QAction* actBatch = moreMenu->addAction(QStringLiteral("批量多格式一键导出到目录..."));
    connect(actBatch, &QAction::triggered, this, &SubtitleDialog::onBatchExportFormats);
    m_btnMoreFormats->setMenu(moreMenu);
    auto* btnClose = new QPushButton(QStringLiteral("关闭"), this);

    bottomRow->addWidget(m_btnApplyWorkbench);
    bottomRow->addWidget(m_btnApplyAndBurn);
    bottomRow->addSpacing(8);
    bottomRow->addWidget(m_btnSrt);
    bottomRow->addWidget(m_btnVtt);
    bottomRow->addWidget(m_btnAss);
    bottomRow->addWidget(m_btnMoreFormats);
    bottomRow->addStretch(1);
    bottomRow->addWidget(btnClose);
    root->addLayout(bottomRow);

    // Populate models and initial table
    refreshModelCombos();
    populateTable(initialSubtitles);
    setActionButtonsEnabled(!initialSubtitles.empty(), false);

    // Wiring
    connect(m_btnManageModels, &QPushButton::clicked, this, &SubtitleDialog::onManageModels);
    connect(m_btnImportSub, &QPushButton::clicked, this, &SubtitleDialog::onImportSubtitleFile);
    connect(m_btnRun, &QPushButton::clicked, this, &SubtitleDialog::onStartOrCancel);
    connect(m_btnProofread, &QPushButton::clicked, this, [this]() {
        onRunLlmTask(static_cast<int>(LlmTaskKind::Proofread));
    });
    connect(m_btnTranslate, &QPushButton::clicked, this, [this]() {
        onRunLlmTask(static_cast<int>(LlmTaskKind::TranslateBilingual));
    });
    connect(m_btnSummarize, &QPushButton::clicked, this, [this]() {
        onRunLlmTask(static_cast<int>(LlmTaskKind::Summarize));
    });
    connect(m_comboSubFont, &QFontComboBox::currentFontChanged, this, [this](const QFont& f) {
        if (m_updatingStyleUi) return;
        const QString fam = f.family().trimmed();
        if (!fam.isEmpty()) m_subStyle.fontName = fam;
        emitStyleChanged();
    });
    connect(m_spinSubFontSize, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        if (m_updatingStyleUi) return;
        m_subStyle.fontSize = std::clamp(val, 10, 72);
        emitStyleChanged();
    });
    connect(m_comboSubAlign, &QComboBox::currentIndexChanged, this, [this](int) {
        if (m_updatingStyleUi) return;
        m_subStyle.alignment = clampSubtitleAlignment(m_comboSubAlign->currentData().toInt());
        emitStyleChanged();
    });
    connect(m_spinSubMarginV, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        if (m_updatingStyleUi) return;
        m_subStyle.marginV = std::clamp(val, 0, 240);
        emitStyleChanged();
    });
    connect(m_spinSubOutline, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double val) {
        if (m_updatingStyleUi) return;
        m_subStyle.outlineWidth = std::clamp(val, 0.0, 6.0);
        emitStyleChanged();
    });
    connect(m_checkSubBilingual, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_updatingStyleUi) return;
        m_subStyle.applyBilingualSecondaryColor = checked;
        m_btnSubSecondaryColor->setEnabled(checked);
        emitStyleChanged();
    });
    connect(m_btnSubPrimaryColor, &QPushButton::clicked, this, [this]() {
        if (ui::pickSubtitleColorButton(this, m_btnSubPrimaryColor, &m_subStyle.primaryColorHex,
                                        QStringLiteral("选择主字幕颜色"), QStringLiteral("主色"))) {
            emitStyleChanged();
        }
    });
    connect(m_btnSubSecondaryColor, &QPushButton::clicked, this, [this]() {
        if (ui::pickSubtitleColorButton(this, m_btnSubSecondaryColor, &m_subStyle.secondaryColorHex,
                                        QStringLiteral("选择双语副行字幕颜色"), QStringLiteral("副色"))) {
            emitStyleChanged();
        }
    });
    connect(m_btnSubOutlineColor, &QPushButton::clicked, this, [this]() {
        if (ui::pickSubtitleColorButton(this, m_btnSubOutlineColor, &m_subStyle.outlineColorHex,
                                        QStringLiteral("选择字幕描边颜色"), QStringLiteral("描边色"))) {
            emitStyleChanged();
        }
    });
    connect(m_checkSubBgEnabled, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_updatingStyleUi) return;
        m_subStyle.backgroundEnabled = checked;
        m_btnSubBgColor->setEnabled(checked);
        m_spinSubBgOpacity->setEnabled(checked);
        emitStyleChanged();
    });
    connect(m_btnSubBgColor, &QPushButton::clicked, this, [this]() {
        if (ui::pickSubtitleColorButton(this, m_btnSubBgColor, &m_subStyle.backgroundColorHex,
                                        QStringLiteral("选择字幕背景颜色"), QStringLiteral("背景色"))) {
            emitStyleChanged();
        }
    });
    connect(m_spinSubBgOpacity, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int val) {
        if (m_updatingStyleUi) return;
        m_subStyle.backgroundOpacityPct = std::clamp(val, 10, 100);
        emitStyleChanged();
    });

    connect(m_btnApplyWorkbench, &QPushButton::clicked, this, &SubtitleDialog::onApplyToWorkbench);
    connect(m_btnApplyAndBurn, &QPushButton::clicked, this, [this]() {
        const auto segs = currentSegmentsFromTable();
        if (segs.empty()) return;
        m_tableDirty = false;
        m_forceClosing = true;
        emit applyAndPrepareBurnIn(segs);
        accept();
    });
    connect(m_btnAddRow, &QPushButton::clicked, this, &SubtitleDialog::onAddSubtitleRow);
    connect(m_btnDelRow, &QPushButton::clicked, this, &SubtitleDialog::onDeleteSelectedRows);
    connect(m_btnMergeRows, &QPushButton::clicked, this, &SubtitleDialog::onMergeSelectedRows);
    connect(m_btnSplitLine, &QPushButton::clicked, this, &SubtitleDialog::onSplitLongLine);
    connect(m_btnShiftTime, &QPushButton::clicked, this, &SubtitleDialog::onShiftAllTimestamps);
    connect(m_btnFindNext, &QPushButton::clicked, this, &SubtitleDialog::onFindNext);
    connect(m_btnReplaceAll, &QPushButton::clicked, this, &SubtitleDialog::onReplaceAll);
    connect(m_editFind, &QLineEdit::returnPressed, this, &SubtitleDialog::onFindNext);
    connect(m_table, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (!m_updatingTable) {
            m_tableDirty = true;
            if (col == 3) {
                updateRowCharacterHint(row);
            }
        }
    });
    connect(m_btnSrt, &QPushButton::clicked, this, [this]() {
        exportSubtitleFormat(SubtitleExportFormat::Srt);
    });
    connect(m_btnVtt, &QPushButton::clicked, this, [this]() {
        exportSubtitleFormat(SubtitleExportFormat::Vtt);
    });
    connect(m_btnAss, &QPushButton::clicked, this, [this]() {
        exportSubtitleFormat(SubtitleExportFormat::Ass);
    });
    connect(btnClose, &QPushButton::clicked, this, [this]() {
        if (confirmCloseWithUnsavedTable()) {
            m_forceClosing = true;
            accept();
        }
    });

    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
        if (col != 3 && row >= 0 && m_table->item(row, 1)) {
            bool ok = false;
            const double sec = parseTimeText(m_table->item(row, 1)->text(), &ok);
            if (ok) emit seekRequested(sec);
        }
    });

    connect(&m_aiService, &AiSpeechService::progressChanged, this,
            [this](int pct, const QString& text) {
                m_progressBar->setValue(pct);
                m_lblStatus->setText(text);
            });

    connect(&m_aiService, &AiSpeechService::segmentRecognized, this,
            [this](const SubtitleSegment& seg) {
                m_updatingTable = true;
                const int row = m_table->rowCount();
                m_table->insertRow(row);
                auto* idxItem = new QTableWidgetItem(QString::number(seg.index));
                idxItem->setFlags(idxItem->flags() & ~Qt::ItemIsEditable);
                m_table->setItem(row, 0, idxItem);
                m_table->setItem(row, 1, new QTableWidgetItem(formatTimeMs(seg.startSec)));
                m_table->setItem(row, 2, new QTableWidgetItem(formatTimeMs(seg.endSec)));
                m_table->setItem(row, 3, new QTableWidgetItem(seg.text));
                updateRowCharacterHint(row);
                m_updatingTable = false;
                setActionButtonsEnabled(true, m_runningAsr || m_runningLlm);
            });

    connect(&m_aiService, &AiSpeechService::transcriptionFinished, this,
            [this](bool ok, const std::vector<SubtitleSegment>& segs, const QString& err) {
                m_runningAsr = false;
                m_btnRun->setText(QStringLiteral("开始 AI 识别"));
                if (!ok) {
                    m_lblStatus->setText(err);
                    setActionButtonsEnabled(m_table->rowCount() > 0, false);
                    QMessageBox::warning(this, QStringLiteral("语音识别提示"), err);
                } else {
                    if (m_table->rowCount() == 0 && !segs.empty()) {
                        populateTable(segs);
                    }
                    m_progressBar->setValue(100);
                    setActionButtonsEnabled(!segs.empty(), false);
                    if (!segs.empty() && m_checkAutoApplyVideo && m_checkAutoApplyVideo->isChecked()) {
                        m_tableDirty = false;
                        emit applySubtitlesToWorkbench(segs);
                        m_lblStatus->setText(
                            QStringLiteral("识别完成，共 %1 条字幕 — 已自动挂载到视频画面对应时间与位置").arg(segs.size()));
                    } else {
                        m_tableDirty = !segs.empty();
                        m_lblStatus->setText(
                            QStringLiteral("识别完成，共 %1 条字幕（可编辑或点下方同步到视频预览）").arg(segs.size()));
                    }
                }
            });

    connect(&m_aiService, &AiSpeechService::llmFinished, this,
            [this](bool ok, LlmTaskKind kind, const std::vector<SubtitleSegment>& updated, const QString& summary, const QString& err) {
                m_runningLlm = false;
                setActionButtonsEnabled(m_table->rowCount() > 0, false);
                if (!ok) {
                    m_lblStatus->setText(err);
                    QMessageBox::warning(this, QStringLiteral("AI 文本处理失败"), err);
                    return;
                }
                m_progressBar->setValue(100);
                if (kind == LlmTaskKind::Summarize) {
                    m_lblStatus->setText(QStringLiteral("AI 纪要生成完成"));
                    QDialog dlg(this);
                    dlg.setWindowTitle(QStringLiteral("AI 音视频内容纪要总结"));
                    dlg.resize(620, 440);
                    auto* lay = new QVBoxLayout(&dlg);
                    auto* edit = new QPlainTextEdit(summary, &dlg);
                    edit->setReadOnly(true);
                    lay->addWidget(edit, 1);
                    auto* row = new QHBoxLayout();
                    auto* btnCopy = new QPushButton(QStringLiteral("复制全部内容"), &dlg);
                    auto* btnOk = new QPushButton(QStringLiteral("关闭"), &dlg);
                    row->addWidget(btnCopy);
                    row->addStretch(1);
                    row->addWidget(btnOk);
                    lay->addLayout(row);
                    connect(btnCopy, &QPushButton::clicked, &dlg, [summary]() {
                        if (auto* cb = QGuiApplication::clipboard()) {
                            cb->setText(summary);
                        }
                    });
                    connect(btnOk, &QPushButton::clicked, &dlg, &QDialog::accept);
                    dlg.exec();
                } else {
                    if (!updated.empty()) {
                        std::vector<SubtitleSegment> finalUpdated = updated;
                        if (kind == LlmTaskKind::Proofread) {
                            const int maxChars = AppSettings::instance().config().subtitleMaxLineChars;
                            if (maxChars >= 6) {
                                finalUpdated = AiSpeechService::applySubtitleFormattingPolicy(updated, maxChars, 0.0);
                            }
                        }
                        populateTable(finalUpdated);
                        if (m_checkAutoApplyVideo && m_checkAutoApplyVideo->isChecked()) {
                            m_tableDirty = false;
                            emit applySubtitlesToWorkbench(finalUpdated);
                        } else {
                            m_tableDirty = true;
                        }
                    }
                    m_lblStatus->setText(kind == LlmTaskKind::TranslateBilingual
                                             ? QStringLiteral("AI 双语翻译已更新并同步至视频预览（双语双色）")
                                             : QStringLiteral("AI 字幕润色校对已完成并同步至视频预览"));
                }
            });
}

SubtitleDialog::~SubtitleDialog() {
    m_aiService.cancel();
}

void SubtitleDialog::refreshModelCombos() {
    const AppConfig& cfg = AppSettings::instance().config();
    const QString prevAsr = m_comboAsrProfile->currentData().toString();
    const QString prevLlm = m_comboLlmProfile->currentData().toString();

    m_comboAsrProfile->clear();
    m_comboLlmProfile->clear();

    for (const auto& p : cfg.aiProfiles) {
        if (p.supportsAsr()) {
            m_comboAsrProfile->addItem(p.name, p.id);
        }
        if (p.supportsLlm()) {
            m_comboLlmProfile->addItem(p.name, p.id);
        }
    }

    const QString targetAsr = !prevAsr.isEmpty() ? prevAsr : cfg.activeAsrProfileId;
    const QString targetLlm = !prevLlm.isEmpty() ? prevLlm : cfg.activeLlmProfileId;
    const int asrIdx = m_comboAsrProfile->findData(targetAsr);
    if (asrIdx >= 0) m_comboAsrProfile->setCurrentIndex(asrIdx);
    const int llmIdx = m_comboLlmProfile->findData(targetLlm);
    if (llmIdx >= 0) m_comboLlmProfile->setCurrentIndex(llmIdx);

    const int langIdx = m_comboLanguage->findData(cfg.whisperLanguage);
    if (langIdx >= 0) m_comboLanguage->setCurrentIndex(langIdx);

    if (m_comboTargetLang) {
        const int tlIdx = m_comboTargetLang->findData(cfg.aiTranslateTargetLang);
        if (tlIdx >= 0) m_comboTargetLang->setCurrentIndex(tlIdx);
    }
}

void SubtitleDialog::populateTable(const std::vector<SubtitleSegment>& segs) {
    m_updatingTable = true;
    m_table->setRowCount(0);
    for (const auto& seg : segs) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        auto* idxItem = new QTableWidgetItem(QString::number(row + 1));
        idxItem->setFlags(idxItem->flags() & ~Qt::ItemIsEditable);
        m_table->setItem(row, 0, idxItem);
        m_table->setItem(row, 1, new QTableWidgetItem(formatTimeMs(seg.startSec)));
        m_table->setItem(row, 2, new QTableWidgetItem(formatTimeMs(seg.endSec)));
        m_table->setItem(row, 3, new QTableWidgetItem(seg.text));
        updateRowCharacterHint(row);
    }
    m_lastSearchRow = -1;
    m_updatingTable = false;
}

void SubtitleDialog::updateRowCharacterHint(int row) {
    if (!m_table || row < 0 || row >= m_table->rowCount()) return;
    QTableWidgetItem* textItem = m_table->item(row, 3);
    if (!textItem) return;

    const QString txt = textItem->text();
    const QStringList lines = txt.split(QLatin1Char('\n'));
    int longestUnits = 0;
    for (const QString& ln : lines) {
        int units = 0;
        for (const QChar ch : ln) {
            units += (ch.unicode() > 0x2E7F) ? 2 : 1; // CJK ~2 units, ASCII ~1 unit
        }
        longestUnits = std::max(longestUnits, units);
    }

    const bool tooLong = (longestUnits > 52); // >26 CJK chars or >52 ASCII chars on a single line
    if (tooLong) {
        const bool light = mm::theme::isLight();
        textItem->setBackground(light ? QColor(QStringLiteral("#fef3c7"))
                                      : QColor(QStringLiteral("#451a03")));
        textItem->setToolTip(QStringLiteral("单行长度偏长（约 %1 个半角字符当量），建议点击「拆分长句」拆分为两条或换行")
                                 .arg(longestUnits));
    } else {
        textItem->setBackground(QBrush());
        textItem->setToolTip(QString());
    }
}

void SubtitleDialog::applyStylePreset(int fontSize,
                                      int alignment,
                                      int marginV,
                                      double outlineWidth,
                                      const QString& primaryHex,
                                      const QString& outlineHex,
                                      bool bgEnabled,
                                      const QString& bgHex,
                                      int bgOpacityPct,
                                      const QString& presetLabel) {
    m_updatingStyleUi = true;
    m_subStyle.fontSize = std::clamp(fontSize, 10, 72);
    m_subStyle.alignment = clampSubtitleAlignment(alignment);
    m_subStyle.marginV = std::clamp(marginV, 0, 240);
    m_subStyle.outlineWidth = std::clamp(outlineWidth, 0.0, 6.0);
    m_subStyle.primaryColorHex = primaryHex;
    m_subStyle.outlineColorHex = outlineHex;
    m_subStyle.backgroundEnabled = bgEnabled;
    m_subStyle.backgroundColorHex = bgHex;
    m_subStyle.backgroundOpacityPct = std::clamp(bgOpacityPct, 10, 100);

    if (m_spinSubFontSize) m_spinSubFontSize->setValue(m_subStyle.fontSize);
    if (m_comboSubAlign) {
        const int idx = m_comboSubAlign->findData(m_subStyle.alignment);
        if (idx >= 0) m_comboSubAlign->setCurrentIndex(idx);
    }
    if (m_spinSubMarginV) m_spinSubMarginV->setValue(m_subStyle.marginV);
    if (m_spinSubOutline) m_spinSubOutline->setValue(m_subStyle.outlineWidth);
    if (m_btnSubPrimaryColor) ui::updateColorSwatchButton(m_btnSubPrimaryColor, m_subStyle.primaryColorHex, QStringLiteral("主色"));
    if (m_btnSubOutlineColor) ui::updateColorSwatchButton(m_btnSubOutlineColor, m_subStyle.outlineColorHex, QStringLiteral("描边色"));
    if (m_checkSubBgEnabled) m_checkSubBgEnabled->setChecked(m_subStyle.backgroundEnabled);
    if (m_btnSubBgColor) {
        ui::updateColorSwatchButton(m_btnSubBgColor, m_subStyle.backgroundColorHex, QStringLiteral("背景色"));
        m_btnSubBgColor->setEnabled(m_subStyle.backgroundEnabled);
    }
    if (m_spinSubBgOpacity) {
        m_spinSubBgOpacity->setValue(m_subStyle.backgroundOpacityPct);
        m_spinSubBgOpacity->setEnabled(m_subStyle.backgroundEnabled);
    }
    m_updatingStyleUi = false;

    emitStyleChanged();
    if (m_lblStatus) {
        m_lblStatus->setText(QStringLiteral("已应用预设样式「%1」并同步到视频预览").arg(presetLabel));
    }
}

void SubtitleDialog::setActionButtonsEnabled(bool hasRows, bool busy) {
    m_btnManageModels->setEnabled(!busy);
    m_btnImportSub->setEnabled(!busy);
    if (m_btnAddRow) m_btnAddRow->setEnabled(!busy);
    if (m_btnDelRow) m_btnDelRow->setEnabled(hasRows && !busy);
    if (m_btnMergeRows) m_btnMergeRows->setEnabled(hasRows && !busy);
    if (m_btnSplitLine) m_btnSplitLine->setEnabled(hasRows && !busy);
    if (m_btnShiftTime) m_btnShiftTime->setEnabled(hasRows && !busy);
    if (m_btnFindNext) m_btnFindNext->setEnabled(hasRows && !busy);
    if (m_btnReplaceAll) m_btnReplaceAll->setEnabled(hasRows && !busy);
    m_btnProofread->setEnabled(hasRows && !busy);
    m_btnTranslate->setEnabled(hasRows && !busy);
    m_btnSummarize->setEnabled(hasRows && !busy);
    m_btnApplyWorkbench->setEnabled(hasRows && !busy);
    if (m_btnApplyAndBurn) m_btnApplyAndBurn->setEnabled(hasRows && !busy);
    m_btnSrt->setEnabled(hasRows && !busy);
    m_btnVtt->setEnabled(hasRows && !busy);
    m_btnAss->setEnabled(hasRows && !busy);
    m_btnMoreFormats->setEnabled(hasRows && !busy);
}

void SubtitleDialog::onManageModels() {
    WaveformCache dummyCache(
        {},
        static_cast<int64_t>(AppSettings::instance().config().waveformCacheLimitMb) * 1024LL * 1024LL);
    SettingsDialog dlg(dummyCache, this, 1);
    connect(&dlg, &SettingsDialog::settingsApplied, this, [this](const AppConfig&) {
        refreshModelCombos();
    });
    if (dlg.exec() == QDialog::Accepted) {
        AppSettings::instance().updateConfig(dlg.resultConfig());
        refreshModelCombos();
    } else {
        // Still refresh in case a model was downloaded
        refreshModelCombos();
    }
}

void SubtitleDialog::onImportSubtitleFile() {
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入现有字幕文件"), {}, subtitleFileDialogFilter());
    if (file.isEmpty()) return;

    const auto segs = SpeechTranscriber::parseSubtitleFile(file);
    if (segs.empty()) {
        QMessageBox::warning(this, QStringLiteral("导入失败"), QStringLiteral("未在该文件中解析到有效字幕条目。"));
        return;
    }
    populateTable(segs);
    m_tableDirty = true;
    setActionButtonsEnabled(true, false);
    m_lblStatus->setText(QStringLiteral("已导入 %1 条字幕 (%2)，可直接校对、翻译或应用到工作台")
                             .arg(segs.size())
                             .arg(QFileInfo(file).fileName()));
}

void SubtitleDialog::onStartOrCancel() {
    if (m_runningAsr) {
        m_aiService.cancel();
        m_lblStatus->setText(QStringLiteral("正在取消识别..."));
        return;
    }

    const QString profId = m_comboAsrProfile->currentData().toString();
    auto profOpt = AppSettings::instance().findProfileById(profId);
    if (!profOpt.has_value()) {
        QMessageBox::warning(this, QStringLiteral("配置错误"), QStringLiteral("请先在「模型管理 / 下载」中配置 ASR 模型。"));
        return;
    }

    AiModelProfile profile = *profOpt;
    profile.language = m_comboLanguage->currentData().toString();

    if (profile.backend == AiBackendKind::LocalWhisperCpp &&
        (profile.localModelPath.isEmpty() || !QFileInfo::exists(profile.localModelPath))) {
        const auto ans = QMessageBox::question(
            this,
            QStringLiteral("未配置本地 Whisper 模型"),
            QStringLiteral("当前本地 Whisper GGML 模型 (.bin) 尚未下载或选择。\n是否打开「模型管理 / 下载」一键下载 ggml-base.bin？"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::Yes);
        if (ans == QMessageBox::Yes) {
            onManageModels();
        }
        return;
    }

    AppConfig c = AppSettings::instance().config();
    c.activeAsrProfileId = profile.id;
    c.whisperLanguage = profile.language;
    AppSettings::instance().updateConfig(c);

    m_table->setRowCount(0);
    m_progressBar->setValue(0);
    m_runningAsr = true;
    m_btnRun->setText(QStringLiteral("取消识别"));
    setActionButtonsEnabled(false, true);
    m_aiService.startTranscription(m_asset, m_audioIndex, profile);
}

void SubtitleDialog::onRunLlmTask(int taskKindInt) {
    const auto segs = currentSegmentsFromTable();
    if (segs.empty() || m_runningLlm || m_runningAsr) {
        return;
    }
    const QString profId = m_comboLlmProfile->currentData().toString();
    auto profOpt = AppSettings::instance().findProfileById(profId);
    if (!profOpt.has_value()) {
        QMessageBox::warning(this, QStringLiteral("缺少 LLM 引擎"), QStringLiteral("请先在「模型管理」中选择或配置 Qwen / Ollama 等大语言模型。"));
        return;
    }

    AppConfig c = AppSettings::instance().config();
    c.activeLlmProfileId = profOpt->id;
    AppSettings::instance().updateConfig(c);

    m_runningLlm = true;
    m_progressBar->setValue(10);
    setActionButtonsEnabled(true, true);
    m_aiService.startLlmPostProcess(segs, *profOpt, static_cast<LlmTaskKind>(taskKindInt),
                                    m_comboTargetLang->currentData().toString());
}

void SubtitleDialog::emitStyleChanged() {
    emit subtitleStyleChanged(m_subStyle);
}

void SubtitleDialog::onApplyToWorkbench() {
    const auto segs = currentSegmentsFromTable();
    if (segs.empty()) return;
    m_tableDirty = false;
    emit subtitleStyleChanged(m_subStyle);
    emit applySubtitlesToWorkbench(segs);
    m_lblStatus->setText(QStringLiteral("已应用 %1 条字幕到时间轴轨道、播放器预览及硬烧录路径").arg(segs.size()));
}

void SubtitleDialog::onAddSubtitleRow() {
    auto segs = currentSegmentsFromTable();
    const int curRow = m_table->currentRow();
    const int insertPos = (curRow >= 0 && curRow < static_cast<int>(segs.size()))
                              ? (curRow + 1)
                              : static_cast<int>(segs.size());
    double startSec = 0.0;
    if (insertPos > 0) {
        startSec = segs[static_cast<std::size_t>(insertPos - 1)].endSec;
    }
    double endSec = startSec + 2.0;
    if (m_asset.durationSec > 0.1) {
        startSec = std::min(startSec, std::max(0.0, m_asset.durationSec - 0.5));
        endSec = std::min(m_asset.durationSec, std::max(startSec + 0.5, endSec));
    }
    SubtitleSegment added;
    added.startSec = startSec;
    added.endSec = endSec;
    added.text = QStringLiteral("新字幕内容");
    segs.insert(segs.begin() + insertPos, std::move(added));
    populateTable(segs);
    m_tableDirty = true;
    setActionButtonsEnabled(!segs.empty(), m_runningAsr || m_runningLlm);
    m_table->selectRow(insertPos);
    if (auto* item = m_table->item(insertPos, 3)) {
        m_table->editItem(item);
    }
}

void SubtitleDialog::onDeleteSelectedRows() {
    const auto ranges = m_table->selectedRanges();
    QList<int> rowsToDelete;
    for (const auto& r : ranges) {
        for (int row = r.topRow(); row <= r.bottomRow(); ++row) {
            if (!rowsToDelete.contains(row)) rowsToDelete.append(row);
        }
    }
    if (rowsToDelete.isEmpty() && m_table->currentRow() >= 0) {
        rowsToDelete.append(m_table->currentRow());
    }
    if (rowsToDelete.isEmpty()) return;

    std::sort(rowsToDelete.begin(), rowsToDelete.end(), std::greater<int>());
    m_updatingTable = true;
    for (int row : rowsToDelete) {
        m_table->removeRow(row);
    }
    for (int r = 0; r < m_table->rowCount(); ++r) {
        if (auto* idxItem = m_table->item(r, 0)) {
            idxItem->setText(QString::number(r + 1));
        }
    }
    m_updatingTable = false;
    m_tableDirty = true;
    setActionButtonsEnabled(m_table->rowCount() > 0, m_runningAsr || m_runningLlm);
}

void SubtitleDialog::onShiftAllTimestamps() {
    auto segs = currentSegmentsFromTable();
    if (segs.empty()) return;

    bool ok = false;
    const double deltaSec = QInputDialog::getDouble(
        this,
        QStringLiteral("整体时间偏移"),
        QStringLiteral("输入偏移秒数（正数延后，负数提前，如 -0.50 或 +1.20）："),
        0.0, -3600.0, 3600.0, 2, &ok);
    if (!ok || std::abs(deltaSec) < 1e-4) return;

    for (auto& s : segs) {
        const double dur = std::max(0.1, s.endSec - s.startSec);
        s.startSec = std::max(0.0, s.startSec + deltaSec);
        s.endSec = std::max(s.startSec + 0.1, s.endSec + deltaSec);
        if (m_asset.durationSec > 0.1 && s.startSec >= m_asset.durationSec) {
            s.startSec = std::max(0.0, m_asset.durationSec - dur);
            s.endSec = m_asset.durationSec;
        }
    }
    populateTable(segs);
    m_tableDirty = true;
    m_lblStatus->setText(QStringLiteral("已将全部 %1 条字幕整体偏移 %2%3 秒（点击同步生效）")
                             .arg(segs.size())
                             .arg(deltaSec > 0 ? QStringLiteral("+") : QString())
                             .arg(deltaSec, 0, 'f', 2));
}

void SubtitleDialog::onMergeSelectedRows() {
    auto segs = currentSegmentsFromTable();
    if (segs.size() < 2) return;

    QList<int> selectedRows;
    for (const auto& r : m_table->selectedRanges()) {
        for (int row = r.topRow(); row <= r.bottomRow(); ++row) {
            if (row >= 0 && row < static_cast<int>(segs.size()) && !selectedRows.contains(row)) {
                selectedRows.append(row);
            }
        }
    }
    if (selectedRows.size() < 2) {
        const int cur = m_table->currentRow();
        if (cur >= 0 && cur + 1 < static_cast<int>(segs.size())) {
            selectedRows = {cur, cur + 1};
        } else {
            QMessageBox::information(this, QStringLiteral("提示"),
                                     QStringLiteral("请按住 Ctrl / Shift 选中 2 条及以上字幕行后再合并。"));
            return;
        }
    }
    std::sort(selectedRows.begin(), selectedRows.end());
    const int firstRow = selectedRows.first();
    const int lastRow = selectedRows.last();

    QStringList joined;
    for (int r : selectedRows) {
        const QString t = segs[static_cast<std::size_t>(r)].text.trimmed();
        if (!t.isEmpty()) joined << t;
    }

    SubtitleSegment merged;
    merged.startSec = segs[static_cast<std::size_t>(firstRow)].startSec;
    merged.endSec = std::max(merged.startSec + 0.1, segs[static_cast<std::size_t>(lastRow)].endSec);
    merged.text = joined.join(QStringLiteral(" "));

    // Rebuild list replacing selected indices with one merged row at firstRow
    std::vector<SubtitleSegment> updated;
    updated.reserve(segs.size() - static_cast<std::size_t>(selectedRows.size()) + 1);
    for (int i = 0; i < static_cast<int>(segs.size()); ++i) {
        if (i == firstRow) {
            updated.push_back(merged);
        } else if (!selectedRows.contains(i)) {
            updated.push_back(segs[static_cast<std::size_t>(i)]);
        }
    }
    populateTable(updated);
    m_tableDirty = true;
    setActionButtonsEnabled(!updated.empty(), m_runningAsr || m_runningLlm);
    m_table->selectRow(std::min(firstRow, static_cast<int>(updated.size()) - 1));
    m_lblStatus->setText(QStringLiteral("已合并 %1 条选中字幕为 1 条（点击同步生效）").arg(selectedRows.size()));
}

void SubtitleDialog::onSplitLongLine() {
    auto segs = currentSegmentsFromTable();
    if (segs.empty()) return;

    int row = m_table->currentRow();
    if (row < 0 || row >= static_cast<int>(segs.size())) {
        // Automatically find first over-long row if none selected
        for (int i = 0; i < static_cast<int>(segs.size()); ++i) {
            if (segs[static_cast<std::size_t>(i)].text.size() >= 18) {
                row = i;
                break;
            }
        }
    }
    if (row < 0 || row >= static_cast<int>(segs.size())) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先点击选中要拆分的字幕行。"));
        return;
    }

    const SubtitleSegment& orig = segs[static_cast<std::size_t>(row)];
    const QString text = orig.text.trimmed();
    if (text.size() < 4) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("当前字幕字符过短，无需拆分。"));
        return;
    }

    // Prefer explicit newline split, else nearest punctuation around midpoint, else midpoint
    int splitIdx = text.indexOf(QLatin1Char('\n'));
    bool dropSplitChar = (splitIdx > 0 && splitIdx < text.size() - 1);
    if (!dropSplitChar) {
        const int mid = text.size() / 2;
        const QString puncts = QStringLiteral("，。！？；、,!?;");
        int bestIdx = -1;
        int bestDist = text.size();
        for (int i = 2; i < text.size() - 2; ++i) {
            const QChar ch = text.at(i);
            if (puncts.contains(ch) || ch == QLatin1Char(' ')) {
                const int d = std::abs(i - mid);
                if (d < bestDist) {
                    bestDist = d;
                    bestIdx = i;
                }
            }
        }
        if (bestIdx >= 2 && bestIdx < text.size() - 2) {
            splitIdx = (text.at(bestIdx) == QLatin1Char(' ')) ? bestIdx : (bestIdx + 1);
            dropSplitChar = (text.at(bestIdx) == QLatin1Char(' '));
        } else {
            splitIdx = mid;
            dropSplitChar = false;
        }
    }

    const QString leftText = text.left(splitIdx).trimmed();
    const QString rightText = text.mid(dropSplitChar ? (splitIdx + 1) : splitIdx).trimmed();
    if (leftText.isEmpty() || rightText.isEmpty()) return;

    const double totalDur = std::max(0.4, orig.endSec - orig.startSec);
    const double ratio = std::clamp(
        static_cast<double>(leftText.size()) / static_cast<double>(leftText.size() + rightText.size()),
        0.25, 0.75);
    const double midSec = orig.startSec + totalDur * ratio;

    SubtitleSegment first = orig;
    first.endSec = midSec;
    first.text = leftText;

    SubtitleSegment second = orig;
    second.startSec = midSec;
    second.endSec = std::max(midSec + 0.2, orig.endSec);
    second.text = rightText;

    segs[static_cast<std::size_t>(row)] = first;
    segs.insert(segs.begin() + row + 1, second);

    populateTable(segs);
    m_tableDirty = true;
    setActionButtonsEnabled(!segs.empty(), m_runningAsr || m_runningLlm);
    m_table->selectRow(row);
    m_lblStatus->setText(QStringLiteral("已按语义位置拆分为两条字幕（点击同步生效）"));
}

void SubtitleDialog::onFindNext() {
    if (!m_table || !m_editFind) return;
    const QString query = m_editFind->text();
    const int rows = m_table->rowCount();
    if (query.isEmpty() || rows <= 0) return;

    const int startRow = (m_lastSearchRow >= 0 && m_lastSearchRow < rows - 1)
                             ? (m_lastSearchRow + 1)
                             : 0;
    for (int step = 0; step < rows; ++step) {
        const int r = (startRow + step) % rows;
        QTableWidgetItem* it = m_table->item(r, 3);
        if (it && it->text().contains(query, Qt::CaseInsensitive)) {
            m_lastSearchRow = r;
            m_table->selectRow(r);
            m_table->scrollToItem(it, QAbstractItemView::PositionAtCenter);
            m_lblStatus->setText(QStringLiteral("已定位到第 %1 行匹配内容").arg(r + 1));
            return;
        }
    }
    m_lastSearchRow = -1;
    m_lblStatus->setText(QStringLiteral("未找到包含「%1」的字幕").arg(query));
}

void SubtitleDialog::onReplaceAll() {
    if (!m_table || !m_editFind || !m_editReplace) return;
    const QString query = m_editFind->text();
    if (query.isEmpty() || m_table->rowCount() <= 0) return;

    const QString repl = m_editReplace->text();
    int replacedRows = 0;
    m_updatingTable = true;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        QTableWidgetItem* it = m_table->item(r, 3);
        if (it && it->text().contains(query, Qt::CaseInsensitive)) {
            QString updated = it->text();
            updated.replace(query, repl, Qt::CaseInsensitive);
            it->setText(updated);
            updateRowCharacterHint(r);
            ++replacedRows;
        }
    }
    m_updatingTable = false;
    if (replacedRows > 0) {
        m_tableDirty = true;
        m_lblStatus->setText(QStringLiteral("已完成替换：共更新 %1 行字幕（点击同步生效）").arg(replacedRows));
    } else {
        m_lblStatus->setText(QStringLiteral("未找到可替换的内容「%1」").arg(query));
    }
}

bool SubtitleDialog::confirmCloseWithUnsavedTable() {
    if (!m_tableDirty || m_table->rowCount() == 0) {
        return true;
    }
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(QStringLiteral("未同步的字幕修改"));
    box.setText(QStringLiteral("当前字幕表格包含尚未同步到视频工作台的编辑内容。"));
    box.setInformativeText(QStringLiteral("关闭窗口前是否先同步到视频与时间轴？"));
    QPushButton* btnSync = box.addButton(QStringLiteral("同步并关闭"), QMessageBox::AcceptRole);
    QPushButton* btnDiscard = box.addButton(QStringLiteral("直接关闭"), QMessageBox::DestructiveRole);
    box.addButton(QStringLiteral("继续编辑"), QMessageBox::RejectRole);
    box.setDefaultButton(btnSync);
    box.exec();
    if (box.clickedButton() == btnSync) {
        onApplyToWorkbench();
        return true;
    }
    if (box.clickedButton() == btnDiscard) {
        m_tableDirty = false;
        return true;
    }
    return false;
}

void SubtitleDialog::reject() {
    if (m_forceClosing || confirmCloseWithUnsavedTable()) {
        m_forceClosing = true;
        QDialog::reject();
    }
}

void SubtitleDialog::closeEvent(QCloseEvent* event) {
    if (m_forceClosing || confirmCloseWithUnsavedTable()) {
        m_forceClosing = true;
        event->accept();
    } else {
        event->ignore();
    }
}

std::vector<SubtitleSegment> SubtitleDialog::currentSegmentsFromTable() const {
    std::vector<SubtitleSegment> segs;
    const int rows = m_table->rowCount();
    segs.reserve(static_cast<std::size_t>(rows));
    for (int r = 0; r < rows; ++r) {
        if (!m_table->item(r, 1) || !m_table->item(r, 2) || !m_table->item(r, 3)) {
            continue;
        }
        SubtitleSegment s;
        s.index = r + 1;
        s.startSec = parseTimeText(m_table->item(r, 1)->text());
        s.endSec = parseTimeText(m_table->item(r, 2)->text());
        s.text = m_table->item(r, 3)->text().trimmed();
        if (!s.text.isEmpty()) {
            segs.push_back(std::move(s));
        }
    }
    return segs;
}

void SubtitleDialog::exportSubtitleFormat(SubtitleExportFormat fmt) {
    const auto segs = currentSegmentsFromTable();
    if (segs.empty()) return;

    const QString ext = subtitleFormatExtension(fmt);
    const QString label = subtitleFormatDisplayName(fmt);
    const QFileInfo fi(m_asset.filePath);
    const QString defaultPath = QDir(fi.absolutePath()).filePath(
        QStringLiteral("%1.%2").arg(fi.completeBaseName(), ext));
    const QString savePath = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出 - %1").arg(label), defaultPath,
        QStringLiteral("%1 (*.%2);;所有文件 (*.*)").arg(label, ext));
    if (savePath.isEmpty()) return;

    const QString content = SpeechTranscriber::formatSubtitles(segs, fmt, m_subStyle);
    QFile f(savePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), QStringLiteral("无法写入文件：%1").arg(savePath));
        return;
    }
    f.write(content.toUtf8());
    QMessageBox::information(this, QStringLiteral("导出成功"), QStringLiteral("已保存 %1：\n%2").arg(label, savePath));
}

void SubtitleDialog::onBatchExportFormats() {
    const auto segs = currentSegmentsFromTable();
    if (segs.empty()) return;

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("批量导出多种字幕格式"));
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QStringLiteral("勾选需要同时生成的字幕格式（将按媒体文件名导出到选定目录）:"), &dlg));

    struct FmtOpt { SubtitleExportFormat fmt; bool defChecked; };
    const std::vector<FmtOpt> options = {
        {SubtitleExportFormat::Srt, true},
        {SubtitleExportFormat::Vtt, true},
        {SubtitleExportFormat::Ass, true},
        {SubtitleExportFormat::Lrc, false},
        {SubtitleExportFormat::Sbv, false},
        {SubtitleExportFormat::Ttml, false},
        {SubtitleExportFormat::Json, false},
        {SubtitleExportFormat::Csv, false},
        {SubtitleExportFormat::Markdown, false},
        {SubtitleExportFormat::Txt, true}
    };
    QList<std::pair<SubtitleExportFormat, QCheckBox*>> checks;
    for (const auto& opt : options) {
        auto* cb = new QCheckBox(subtitleFormatDisplayName(opt.fmt), &dlg);
        cb->setChecked(opt.defChecked);
        lay->addWidget(cb);
        checks.append({opt.fmt, cb});
    }

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    box->button(QDialogButtonBox::Ok)->setText(QStringLiteral("选择目录并导出"));
    box->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    lay->addWidget(box);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return;

    const QFileInfo fi(m_asset.filePath);
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择字幕导出目录"), fi.absolutePath());
    if (dir.isEmpty()) return;

    const SubtitleBurnStyle burnStyle = m_subStyle;
    int count = 0;
    for (const auto& pair : checks) {
        if (!pair.second->isChecked()) continue;
        const QString outPath = QDir(dir).filePath(
            QStringLiteral("%1.%2").arg(fi.completeBaseName(), subtitleFormatExtension(pair.first)));
        QFile f(outPath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(SpeechTranscriber::formatSubtitles(segs, pair.first, burnStyle).toUtf8());
            ++count;
        }
    }
    QMessageBox::information(this, QStringLiteral("批量导出完成"),
                             QStringLiteral("已在目标目录生成 %1 个不同格式的字幕文件：\n%2").arg(count).arg(dir));
}

} // namespace mm
