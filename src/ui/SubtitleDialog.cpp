#include "SubtitleDialog.hpp"
#include "SettingsDialog.hpp"
#include "SubtitleStyleUiHelper.hpp"
#include "core/AppSettings.hpp"
#include "core/WaveformCache.hpp"

#include <QCheckBox>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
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

    // 3. Editable Subtitle Table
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
    m_checkAutoApplyVideo->setStyleSheet(QStringLiteral("color: #cbd5e1; font-size: 12px;"));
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
        emit applyAndPrepareBurnIn(segs);
        accept();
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
    connect(btnClose, &QPushButton::clicked, this, &QDialog::accept);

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
                const int row = m_table->rowCount();
                m_table->insertRow(row);
                auto* idxItem = new QTableWidgetItem(QString::number(seg.index));
                idxItem->setFlags(idxItem->flags() & ~Qt::ItemIsEditable);
                m_table->setItem(row, 0, idxItem);
                m_table->setItem(row, 1, new QTableWidgetItem(formatTimeMs(seg.startSec)));
                m_table->setItem(row, 2, new QTableWidgetItem(formatTimeMs(seg.endSec)));
                m_table->setItem(row, 3, new QTableWidgetItem(seg.text));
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
                        emit applySubtitlesToWorkbench(segs);
                        m_lblStatus->setText(
                            QStringLiteral("识别完成，共 %1 条字幕 — 已自动挂载到视频画面对应时间与位置").arg(segs.size()));
                    } else {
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
                        populateTable(updated);
                        if (m_checkAutoApplyVideo && m_checkAutoApplyVideo->isChecked()) {
                            emit applySubtitlesToWorkbench(updated);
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
}

void SubtitleDialog::populateTable(const std::vector<SubtitleSegment>& segs) {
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
    }
}

void SubtitleDialog::setActionButtonsEnabled(bool hasRows, bool busy) {
    m_btnManageModels->setEnabled(!busy);
    m_btnImportSub->setEnabled(!busy);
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
    emit subtitleStyleChanged(m_subStyle);
    emit applySubtitlesToWorkbench(segs);
    m_lblStatus->setText(QStringLiteral("已应用 %1 条字幕到时间轴轨道、播放器预览及硬烧录路径").arg(segs.size()));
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
