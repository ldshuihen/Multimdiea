#include "SettingsDialog.hpp"
#include "StudioSplitter.hpp"
#include "SubtitleStyleUiHelper.hpp"
#include "core/AppLogger.hpp"

#include <QColor>
#include <QColorDialog>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMessageBox>
#include <QPainter>
#include <QPen>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <vector>

namespace mm {

namespace {
void fillLangCombo(QComboBox* combo) {
    combo->addItem(QStringLiteral("自动检测 (auto)"), QStringLiteral("auto"));
    combo->addItem(QStringLiteral("中文 (zh)"), QStringLiteral("zh"));
    combo->addItem(QStringLiteral("英语 (en)"), QStringLiteral("en"));
    combo->addItem(QStringLiteral("日语 (ja)"), QStringLiteral("ja"));
    combo->addItem(QStringLiteral("韩语 (ko)"), QStringLiteral("ko"));
}

QString loudnessSpecHint(LoudnessStandard stdKind) {
    switch (stdKind) {
    case LoudnessStandard::ShortVideoMinus14:
        return QStringLiteral(
            "适用平台：抖音 / 快手 / B站 / YouTube / Spotify 新媒体短视频\n"
            "FFmpeg 参数：%1（目标积分响度 -14 LUFS，真峰值上限 -1.0 dBTP，动态范围 LRA=9）")
            .arg(loudnormFilterSpec(stdKind));
    case LoudnessStandard::BroadcastMinus23:
        return QStringLiteral(
            "适用平台：广电总局 GY/T 262 / EBU R128 电视台及长视频审片母版\n"
            "FFmpeg 参数：%1（目标积分响度 -23 LUFS，真峰值上限 -1.0 dBTP，动态范围 LRA=7）")
            .arg(loudnormFilterSpec(stdKind));
    case LoudnessStandard::PodcastOrWebMinus16:
    default:
        return QStringLiteral(
            "适用平台：Apple Podcasts / 小宇宙播客 / 在线课程与桌面会议回放\n"
            "FFmpeg 参数：%1（目标积分响度 -16 LUFS，真峰值上限 -1.5 dBTP，动态范围 LRA=11）")
            .arg(loudnormFilterSpec(stdKind));
    }
}

class SubtitleStylePreviewWidget final : public QWidget {
public:
    explicit SubtitleStylePreviewWidget(QWidget* parent = nullptr)
        : QWidget(parent) {
        setMinimumSize(300, 185);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setStyleData(const SubtitleBurnStyle& style) {
        m_style = style;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF r = rect().adjusted(2, 2, -2, -2);
        QLinearGradient bg(r.topLeft(), r.bottomRight());
        bg.setColorAt(0.0, QColor(QStringLiteral("#0b1120")));
        bg.setColorAt(0.55, QColor(QStringLiteral("#172033")));
        bg.setColorAt(1.0, QColor(QStringLiteral("#090d16")));
        p.setBrush(bg);
        p.setPen(QPen(QColor(QStringLiteral("#334155")), 1.2));
        p.drawRoundedRect(r, 8, 8);

        // Simulated 16:9 composition guide
        const QRectF safeAction = r.adjusted(r.width() * 0.05, r.height() * 0.05, -r.width() * 0.05, -r.height() * 0.05);
        p.setPen(QPen(QColor(255, 255, 255, 22), 1.0, Qt::DotLine));
        p.drawRect(safeAction);

        // Scale MarginV proportionally in preview coordinates
        const int align = clampSubtitleAlignment(m_style.alignment);
        const int vertBand = (align - 1) / 3; // 0=Bottom, 1=Middle, 2=Top
        const int horizBand = (align - 1) % 3; // 0=Left, 1=Center, 2=Right
        const Qt::Alignment qtHorizAlign = (horizBand == 0) ? Qt::AlignLeft
                                          : (horizBand == 2 ? Qt::AlignRight : Qt::AlignHCenter);

        const double marginRatio = std::clamp(static_cast<double>(m_style.marginV) / 360.0, 0.0, 0.45);
        const double marginPx = r.height() * marginRatio;

        p.setPen(QColor(QStringLiteral("#64748b")));
        QFont badgeFont = font();
        badgeFont.setPixelSize(11);
        p.setFont(badgeFont);
        p.drawText(r.adjusted(10, 8, -10, -8), Qt::AlignTop | Qt::AlignLeft,
                   QStringLiteral("16:9 成片硬字幕实时预览 (%1)").arg(subtitleAlignmentDisplayName(align)));

        if (vertBand == 2) {
            const double safeTopY = r.top() + 24.0 + marginPx;
            p.setPen(QPen(QColor(QStringLiteral("#f59e0b")), 1.0, Qt::DashLine));
            p.drawLine(QPointF(r.left() + 8, safeTopY), QPointF(r.right() - 8, safeTopY));
            p.setPen(QColor(QStringLiteral("#f59e0b")));
            p.drawText(QRectF(r.left() + 10, std::min(r.bottom() - 18.0, safeTopY + 2.0), r.width() - 20, 15),
                       Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("顶部边距 %1px").arg(m_style.marginV));
        } else if (vertBand == 0) {
            const double safeBottomY = r.bottom() - marginPx;
            p.setPen(QPen(QColor(QStringLiteral("#f59e0b")), 1.0, Qt::DashLine));
            p.drawLine(QPointF(r.left() + 8, safeBottomY), QPointF(r.right() - 8, safeBottomY));
            p.setPen(QColor(QStringLiteral("#f59e0b")));
            p.drawText(QRectF(r.left() + 10, std::max(r.top() + 20.0, safeBottomY - 16.0), r.width() - 20, 15),
                       Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("安全边距 %1px").arg(m_style.marginV));
        }

        const int scaledPx = std::clamp(static_cast<int>(std::round(m_style.fontSize * 0.62)), 10, 38);
        QFont subFont(m_style.fontName);
        subFont.setPixelSize(scaledPx);
        subFont.setBold(true);
        p.setFont(subFont);

        const QFontMetrics fm(subFont);
        const QString line1 = QStringLiteral("Hello, Enterprise Media Studio!");
        const QString line2 = QStringLiteral("专业音视频工作台 · 双语硬字幕效果");
        const QColor primaryCol(normalizeHexRgb(m_style.primaryColorHex, QStringLiteral("#FFFFFF")));
        const QColor secondaryCol = m_style.applyBilingualSecondaryColor
                                        ? QColor(normalizeHexRgb(m_style.secondaryColorHex, QStringLiteral("#FACC15")))
                                        : primaryCol;
        const QColor outlineCol(normalizeHexRgb(m_style.outlineColorHex, QStringLiteral("#000000")));
        const bool bgActive = m_style.backgroundEnabled && std::clamp(m_style.backgroundOpacityPct, 0, 100) > 0;
        QColor bgCol(normalizeHexRgb(m_style.backgroundColorHex, QStringLiteral("#0F172A")));
        bgCol.setAlpha(std::clamp(static_cast<int>(std::round(std::clamp(m_style.backgroundOpacityPct, 0, 100) * 2.55)), 0, 255));

        const int outlineStep = std::clamp(static_cast<int>(std::round(m_style.outlineWidth * 0.7)), 0, 4);
        const int shadowOffset = std::clamp(static_cast<int>(std::round(m_style.shadowDepth * 0.9)), 0, 5);
        const int boxPadX = std::clamp(static_cast<int>(std::round((m_style.outlineWidth + 4.0) * 1.1)), 4, 14);
        const int boxPadY = std::clamp(static_cast<int>(std::round((m_style.outlineWidth + 4.0) * 0.45)), 2, 8);

        auto drawStyledLine = [&](const QString& text, double baselineBottomY, const QColor& fillCol) {
            const QRectF textBox(r.left() + 14, baselineBottomY - fm.height() - 2, r.width() - 28, fm.height() + 4);
            const Qt::Alignment alignFlags = qtHorizAlign | Qt::AlignVCenter;
            if (bgActive) {
                const int textW = fm.horizontalAdvance(text);
                double boxX = textBox.center().x() - textW * 0.5 - boxPadX;
                if (horizBand == 0) {
                    boxX = textBox.left() - boxPadX;
                } else if (horizBand == 2) {
                    boxX = textBox.right() - textW - boxPadX;
                }
                const QRectF pillRect(std::max(r.left() + 6.0, boxX),
                                      textBox.center().y() - fm.height() * 0.5 - boxPadY,
                                      std::min(r.width() - 12.0, textW + boxPadX * 2.0),
                                      fm.height() + boxPadY * 2.0);
                p.setPen(Qt::NoPen);
                p.setBrush(bgCol);
                p.drawRoundedRect(pillRect, 4, 4);
            } else {
                if (shadowOffset > 0) {
                    p.setPen(QColor(0, 0, 0, 175));
                    p.drawText(textBox.translated(shadowOffset, shadowOffset), alignFlags, text);
                }
                if (outlineStep > 0) {
                    p.setPen(outlineCol);
                    for (int dx = -outlineStep; dx <= outlineStep; ++dx) {
                        for (int dy = -outlineStep; dy <= outlineStep; ++dy) {
                            if (dx == 0 && dy == 0) continue;
                            p.drawText(textBox.translated(dx, dy), alignFlags, text);
                        }
                    }
                }
            }
            p.setPen(fillCol);
            p.drawText(textBox, alignFlags, text);
        };

        double line2Bottom = r.bottom() - marginPx - 4.0;
        if (vertBand == 2) {
            // Top-aligned block
            const double blockTop = r.top() + 26.0 + marginPx;
            line2Bottom = std::min(r.bottom() - 8.0, blockTop + fm.height() * 2.0 + 4.0);
        } else if (vertBand == 1) {
            // Middle-aligned block
            line2Bottom = r.center().y() + fm.height() + 2.0;
        } else {
            line2Bottom = std::max(r.top() + fm.height() * 2.0 + 18.0, r.bottom() - marginPx - 4.0);
        }
        const double line1Bottom = line2Bottom - fm.height() - 3.0;
        drawStyledLine(line1, line1Bottom, primaryCol);
        drawStyledLine(line2, line2Bottom, secondaryCol);
    }

private:
    SubtitleBurnStyle m_style;
};
} // namespace

SettingsDialog::SettingsDialog(const WaveformCache& cache, QWidget* parent, int initialTab)
    : QDialog(parent), m_cache(cache) {
    setWindowTitle(QStringLiteral("工作台系统与 AI 模型设置"));
    resize(920, 680);

    const AppConfig cfg = AppSettings::instance().config();
    m_profiles = cfg.aiProfiles.empty() ? AppSettings::createDefaultAiProfiles() : cfg.aiProfiles;

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);

    m_tabs = new QTabWidget(this);

    auto wrapScrollable = [&](QWidget* inner) {
        auto* area = new QScrollArea(m_tabs);
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
        inner->setStyleSheet(QStringLiteral("background: transparent;"));
        area->setWidget(inner);
        return area;
    };

    // ================= Tab 1: General Performance, Playback & Storage =================
    auto* tabGeneral = new QWidget();
    auto* genLayout = new QVBoxLayout(tabGeneral);
    genLayout->setSpacing(10);

    auto* perfGroup = new QGroupBox(QStringLiteral("性能、播控与时间轴偏好"), tabGeneral);
    auto* perfForm = new QFormLayout(perfGroup);

    m_spinConcurrency = new QSpinBox(perfGroup);
    m_spinConcurrency->setRange(1, 4);
    m_spinConcurrency->setValue(cfg.maxConcurrency);
    perfForm->addRow(QStringLiteral("批量转码最大并发数:"), m_spinConcurrency);

    m_spinSeekStepSec = new QSpinBox(perfGroup);
    m_spinSeekStepSec->setRange(1, 30);
    m_spinSeekStepSec->setSuffix(QStringLiteral(" 秒"));
    m_spinSeekStepSec->setValue(cfg.seekStepSec);
    m_spinSeekStepSec->setToolTip(QStringLiteral("控制播放器快进/快退按钮以及 Shift+左/右快捷键的跳转步长"));
    perfForm->addRow(QStringLiteral("播放快进 / 快退步长:"), m_spinSeekStepSec);

    auto* silRow = new QHBoxLayout();
    m_spinSilenceDb = new QDoubleSpinBox(perfGroup);
    m_spinSilenceDb->setRange(-70.0, -10.0);
    m_spinSilenceDb->setSingleStep(1.0);
    m_spinSilenceDb->setSuffix(QStringLiteral(" dB"));
    m_spinSilenceDb->setValue(cfg.silenceThresholdDb);
    m_spinSilenceMinDur = new QDoubleSpinBox(perfGroup);
    m_spinSilenceMinDur->setRange(0.2, 5.0);
    m_spinSilenceMinDur->setSingleStep(0.1);
    m_spinSilenceMinDur->setSuffix(QStringLiteral(" 秒"));
    m_spinSilenceMinDur->setValue(cfg.silenceMinDurationSec);
    silRow->addWidget(new QLabel(QStringLiteral("阈值:"), perfGroup));
    silRow->addWidget(m_spinSilenceDb);
    silRow->addSpacing(8);
    silRow->addWidget(new QLabel(QStringLiteral("最小时长:"), perfGroup));
    silRow->addWidget(m_spinSilenceMinDur);
    silRow->addStretch(1);
    perfForm->addRow(QStringLiteral("静音检测默认参数:"), silRow);

    m_checkHwdec = new QCheckBox(QStringLiteral("启用 GPU 硬件加速解码 (D3D11VA / DXVA2)"), perfGroup);
    m_checkHwdec->setChecked(cfg.hwdecEnabled);
    perfForm->addRow(QString(), m_checkHwdec);

    m_checkStereoWave = new QCheckBox(QStringLiteral("双声道立体声分离声波显示 (L / R)"), perfGroup);
    m_checkStereoWave->setChecked(cfg.stereoWaveformEnabled);
    perfForm->addRow(QString(), m_checkStereoWave);

    m_checkZeroSnap = new QCheckBox(QStringLiteral("裁剪区边界自动吸附低能量过零点 (防爆音)"), perfGroup);
    m_checkZeroSnap->setChecked(cfg.zeroCrossingSnap);
    perfForm->addRow(QString(), m_checkZeroSnap);
    genLayout->addWidget(perfGroup);

    auto* storeGroup = new QGroupBox(QStringLiteral("存储路径、声波缓存与临时数据清理"), tabGeneral);
    auto* storeForm = new QFormLayout(storeGroup);

    auto* outRow = new QHBoxLayout();
    m_editDefaultOutDir = new QLineEdit(cfg.defaultOutputDir, storeGroup);
    auto* btnOutDir = new QPushButton(QStringLiteral("浏览"), storeGroup);
    outRow->addWidget(m_editDefaultOutDir, 1);
    outRow->addWidget(btnOutDir);
    storeForm->addRow(QStringLiteral("默认导出目录:"), outRow);

    m_checkExportToSourceDir = new QCheckBox(
        QStringLiteral("默认直接导出到源文件所在文件夹（覆盖上面固定目录，多文件夹批量任务各自就近保存）"),
        storeGroup);
    m_checkExportToSourceDir->setChecked(cfg.exportToSourceDir);
    m_editDefaultOutDir->setEnabled(!cfg.exportToSourceDir);
    btnOutDir->setEnabled(!cfg.exportToSourceDir);
    connect(m_checkExportToSourceDir, &QCheckBox::toggled, this, [this, btnOutDir](bool useSrc) {
        m_editDefaultOutDir->setEnabled(!useSrc);
        btnOutDir->setEnabled(!useSrc);
    });
    storeForm->addRow(QString(), m_checkExportToSourceDir);

    m_spinCacheLimitMb = new QSpinBox(storeGroup);
    m_spinCacheLimitMb->setRange(50, 4096);
    m_spinCacheLimitMb->setSingleStep(50);
    m_spinCacheLimitMb->setSuffix(QStringLiteral(" MB"));
    m_spinCacheLimitMb->setValue(cfg.waveformCacheLimitMb);
    storeForm->addRow(QStringLiteral("声波缓存上限:"), m_spinCacheLimitMb);

    auto* cacheRow = new QHBoxLayout();
    m_lblCacheUsage = new QLabel(storeGroup);
    auto* btnClearCache = new QPushButton(QStringLiteral("清理声波缓存"), storeGroup);
    cacheRow->addWidget(m_lblCacheUsage, 1);
    cacheRow->addWidget(btnClearCache);
    storeForm->addRow(QStringLiteral("声波缓存占用:"), cacheRow);

    auto* tempRow = new QHBoxLayout();
    m_lblTempUsage = new QLabel(storeGroup);
    auto* btnClearTemp = new QPushButton(QStringLiteral("清理临时字幕与封面"), storeGroup);
    auto* btnOpenDataDir = new QPushButton(QStringLiteral("打开数据目录..."), storeGroup);
    tempRow->addWidget(m_lblTempUsage, 1);
    tempRow->addWidget(btnClearTemp);
    tempRow->addWidget(btnOpenDataDir);
    storeForm->addRow(QStringLiteral("临时预览缓存:"), tempRow);
    genLayout->addWidget(storeGroup);

    auto* libGroup = new QGroupBox(QStringLiteral("媒体库与导出联动"), tabGeneral);
    auto* libLayout = new QVBoxLayout(libGroup);
    libLayout->setSpacing(6);

    m_checkAutoAddExported = new QCheckBox(
        QStringLiteral("导出完成后自动将成品加入媒体库（批量队列任务默认静默加入）"), libGroup);
    m_checkAutoAddExported->setChecked(cfg.autoAddExportedToLibrary);
    m_checkAutoAddExported->setToolTip(QStringLiteral(
        "开启后，视频转音频、裁剪、拼接、烧录等任务完成时会自动将生成的成品收录至左侧「媒体库」。\n"
        "多文件批量队列会在后台静默收录，不会打断当前播放与编辑。"));
    libLayout->addWidget(m_checkAutoAddExported);

    auto* singleRow = new QHBoxLayout();
    singleRow->setContentsMargins(20, 0, 0, 0);
    m_checkAutoSelectSingleExported = new QCheckBox(
        QStringLiteral("单文件立即导出完成后自动切换载入（立即查看声波并试听）"), libGroup);
    m_checkAutoSelectSingleExported->setChecked(cfg.autoSelectSingleExportedInLibrary);
    m_checkAutoSelectSingleExported->setEnabled(cfg.autoAddExportedToLibrary);
    m_checkAutoSelectSingleExported->setToolTip(QStringLiteral(
        "仅对「视频转音频」「立即开始导出」「单独导出本段」等单文件立即导出生效；\n"
        "取消勾选时同样静默加入媒体库，由你稍后手动点击载入。"));
    singleRow->addWidget(m_checkAutoSelectSingleExported);
    libLayout->addLayout(singleRow);

    connect(m_checkAutoAddExported, &QCheckBox::toggled,
            m_checkAutoSelectSingleExported, &QCheckBox::setEnabled);

    genLayout->addWidget(libGroup);
    genLayout->addStretch(1);
    m_tabs->addTab(wrapScrollable(tabGeneral), QStringLiteral("基础性能、播控与缓存"));

    // ================= Tab 2: AI Models (Whisper + Qwen + OpenAI + Ollama) =================
    auto* tabAi = new QWidget(m_tabs);
    auto* aiOuter = new QVBoxLayout(tabAi);
    aiOuter->setSpacing(8);

    // Active default profile selectors & AI network options
    auto* defGroup = new QGroupBox(QStringLiteral("默认 AI 引擎、网络代理与请求超时"), tabAi);
    auto* defForm = new QFormLayout(defGroup);
    m_comboDefaultAsr = new QComboBox(defGroup);
    m_comboDefaultLlm = new QComboBox(defGroup);
    defForm->addRow(QStringLiteral("默认语音转字幕引擎 (ASR):"), m_comboDefaultAsr);
    defForm->addRow(QStringLiteral("默认文本润色 / 翻译引擎 (LLM):"), m_comboDefaultLlm);

    auto* netRow = new QHBoxLayout();
    m_spinAiTimeoutSec = new QSpinBox(defGroup);
    m_spinAiTimeoutSec->setRange(30, 600);
    m_spinAiTimeoutSec->setSingleStep(15);
    m_spinAiTimeoutSec->setSuffix(QStringLiteral(" 秒"));
    m_spinAiTimeoutSec->setValue(cfg.aiRequestTimeoutSec);
    m_comboProxyMode = new QComboBox(defGroup);
    for (NetworkProxyMode pm : {NetworkProxyMode::System, NetworkProxyMode::Direct, NetworkProxyMode::Custom}) {
        m_comboProxyMode->addItem(networkProxyModeDisplayName(pm), static_cast<int>(pm));
    }
    const int pmIdx = m_comboProxyMode->findData(static_cast<int>(cfg.networkProxyMode));
    if (pmIdx >= 0) m_comboProxyMode->setCurrentIndex(pmIdx);
    m_editProxyUrl = new QLineEdit(cfg.customProxyUrl, defGroup);
    m_editProxyUrl->setPlaceholderText(QStringLiteral("如 http://127.0.0.1:7890 或 socks5://127.0.0.1:1080"));
    m_editProxyUrl->setEnabled(cfg.networkProxyMode == NetworkProxyMode::Custom);
    connect(m_comboProxyMode, &QComboBox::currentIndexChanged, this, [this](int) {
        const auto mode = static_cast<NetworkProxyMode>(m_comboProxyMode->currentData().toInt());
        m_editProxyUrl->setEnabled(mode == NetworkProxyMode::Custom);
    });
    netRow->addWidget(m_spinAiTimeoutSec);
    netRow->addSpacing(8);
    netRow->addWidget(new QLabel(QStringLiteral("网络代理:"), defGroup));
    netRow->addWidget(m_comboProxyMode);
    netRow->addWidget(m_editProxyUrl, 1);
    defForm->addRow(QStringLiteral("云端请求超时:"), netRow);

    aiOuter->addWidget(defGroup);

    // Profile list + editor splitter
    auto* profSplit = new StudioSplitter(Qt::Horizontal, tabAi);

    auto* leftBox = new QWidget(profSplit);
    auto* leftLayout = new QVBoxLayout(leftBox);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);

    m_listProfiles = new QListWidget(leftBox);
    m_listProfiles->setMinimumWidth(210);
    leftLayout->addWidget(m_listProfiles, 1);

    auto* profBtnRow = new QHBoxLayout();
    auto* btnAddProf = new QPushButton(QStringLiteral("新增配置"), leftBox);
    m_btnRemoveProfile = new QPushButton(QStringLiteral("删除"), leftBox);
    auto* btnResetProf = new QPushButton(QStringLiteral("恢复模板"), leftBox);
    profBtnRow->addWidget(btnAddProf);
    profBtnRow->addWidget(m_btnRemoveProfile);
    profBtnRow->addWidget(btnResetProf);
    leftLayout->addLayout(profBtnRow);
    profSplit->addWidget(leftBox);

    auto* rightBox = new QGroupBox(QStringLiteral("选中模型配置详情"), profSplit);
    auto* rightForm = new QFormLayout(rightBox);
    rightForm->setSpacing(6);

    m_editProfName = new QLineEdit(rightBox);
    rightForm->addRow(QStringLiteral("配置名称:"), m_editProfName);

    m_comboProfBackend = new QComboBox(rightBox);
    for (AiBackendKind kind : {
             AiBackendKind::LocalWhisperCpp,
             AiBackendKind::QwenAudioChat,
             AiBackendKind::ByteDanceSpeechFlash,
             AiBackendKind::TencentCloudAsr,
             AiBackendKind::BaiduSpeechAsr,
             AiBackendKind::OpenAiAudioTranscription,
             AiBackendKind::LlmTextOnly}) {
        m_comboProfBackend->addItem(aiBackendDisplayName(kind), static_cast<int>(kind));
    }
    rightForm->addRow(QStringLiteral("协议后端:"), m_comboProfBackend);

    m_editProfBaseUrl = new QLineEdit(rightBox);
    m_editProfBaseUrl->setPlaceholderText(QStringLiteral("接口 Base URL（如 http://127.0.0.1:11434/v1 或云端服务地址）"));
    rightForm->addRow(QStringLiteral("接口地址 URL:"), m_editProfBaseUrl);

    auto* keyRow = new QHBoxLayout();
    m_editProfApiKey = new QLineEdit(rightBox);
    m_editProfApiKey->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    m_editProfApiKey->setPlaceholderText(QStringLiteral("API Key / SecretId / 百度或火山 AppKey（本地 Ollama 可留空）"));
    m_checkShowKey = new QCheckBox(QStringLiteral("显示密钥"), rightBox);
    keyRow->addWidget(m_editProfApiKey, 1);
    keyRow->addWidget(m_checkShowKey);
    rightForm->addRow(QStringLiteral("Key / Id:"), keyRow);

    m_editProfSecretKey = new QLineEdit(rightBox);
    m_editProfSecretKey->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    m_editProfSecretKey->setPlaceholderText(QStringLiteral("SecretKey / 火山 Access Key（百度/腾讯必选，豆包新版单Key或纯OpenAI可留空）"));
    rightForm->addRow(QStringLiteral("Secret Key:"), m_editProfSecretKey);

    auto* modelNameRow = new QHBoxLayout();
    m_editProfModel = new QLineEdit(rightBox);
    m_editProfModel->setPlaceholderText(QStringLiteral("如 qwen2.5:7b / doubao-1-5-pro / hunyuan-turbo / 16k_zh / volc.bigasr.auc_turbo"));
    m_btnProbeOllama = new QPushButton(QStringLiteral("探测 Ollama 模型"), rightBox);
    modelNameRow->addWidget(m_editProfModel, 1);
    modelNameRow->addWidget(m_btnProbeOllama);
    rightForm->addRow(QStringLiteral("模型 / 引擎名:"), modelNameRow);

    auto* localRow = new QHBoxLayout();
    m_editProfLocalPath = new QLineEdit(rightBox);
    m_editProfLocalPath->setPlaceholderText(QStringLiteral("GGML .bin 模型路径（本地 Whisper 专用）"));
    m_btnBrowseLocalModel = new QPushButton(QStringLiteral("浏览"), rightBox);
    localRow->addWidget(m_editProfLocalPath, 1);
    localRow->addWidget(m_btnBrowseLocalModel);
    rightForm->addRow(QStringLiteral("本地模型文件:"), localRow);

    m_comboProfLang = new QComboBox(rightBox);
    fillLangCombo(m_comboProfLang);
    rightForm->addRow(QStringLiteral("默认语言:"), m_comboProfLang);

    auto* testRow = new QHBoxLayout();
    m_btnTestConn = new QPushButton(QStringLiteral("测试当前模型连接"), rightBox);
    m_lblTestStatus = new QLabel(QStringLiteral("未测试"), rightBox);
    m_lblTestStatus->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    m_lblTestStatus->setWordWrap(true);
    testRow->addWidget(m_btnTestConn);
    testRow->addWidget(m_lblTestStatus, 1);
    rightForm->addRow(QStringLiteral("连通性校验:"), testRow);

    profSplit->addWidget(rightBox);
    profSplit->setStretchFactor(0, 1);
    profSplit->setStretchFactor(1, 2);
    aiOuter->addWidget(profSplit, 1);

    // Built-in Whisper GGML model downloader
    auto* dlGroup = new QGroupBox(QStringLiteral("本地 Whisper.cpp 模型一键下载器（下载后自动绑定到本地离线引擎）"), tabAi);
    auto* dlLayout = new QVBoxLayout(dlGroup);
    dlLayout->setSpacing(6);

    auto* dlTop = new QHBoxLayout();
    m_comboDownloadModel = new QComboBox(dlGroup);
    for (const auto& entry : WhisperModelDownloader::catalog()) {
        m_comboDownloadModel->addItem(
            QStringLiteral("%1 (%2)").arg(entry.displayName, entry.sizeHint),
            entry.fileName);
    }
    m_checkChinaMirror = new QCheckBox(QStringLiteral("国内加速源 (hf-mirror.com)"), dlGroup);
    m_checkChinaMirror->setChecked(true);
    m_btnDownloadModel = new QPushButton(QStringLiteral("一键下载模型"), dlGroup);
    m_btnDownloadModel->setObjectName(QStringLiteral("primaryButton"));
    dlTop->addWidget(m_comboDownloadModel, 1);
    dlTop->addWidget(m_checkChinaMirror);
    dlTop->addWidget(m_btnDownloadModel);
    dlLayout->addLayout(dlTop);

    auto* dlProgRow = new QHBoxLayout();
    m_dlProgress = new QProgressBar(dlGroup);
    m_dlProgress->setRange(0, 100);
    m_dlProgress->setValue(0);
    m_lblDlStatus = new QLabel(
        QStringLiteral("存放目录: %1").arg(WhisperModelDownloader::modelsDirectory()), dlGroup);
    m_lblDlStatus->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    dlProgRow->addWidget(m_dlProgress, 1);
    dlProgRow->addWidget(m_lblDlStatus, 2);
    dlLayout->addLayout(dlProgRow);

    aiOuter->addWidget(dlGroup);
    m_tabs->addTab(tabAi, QStringLiteral("AI 模型管理 (Whisper / 千问 / 豆包 / 混元 / 百度 / Ollama)"));

    // ================= Tab 3: Delivery Standards, Default Encoders & Subtitle Burn-in =================
    auto* tabDelivery = new QWidget();
    auto* delivLayout = new QVBoxLayout(tabDelivery);
    delivLayout->setSpacing(10);

    auto* loudGroup = new QGroupBox(QStringLiteral("音频响度、默认导出编码与重名策略"), tabDelivery);
    auto* loudLayout = new QVBoxLayout(loudGroup);
    auto* loudForm = new QFormLayout();
    m_comboDefaultLoudness = new QComboBox(loudGroup);
    for (LoudnessStandard stdKind : {
             LoudnessStandard::PodcastOrWebMinus16,
             LoudnessStandard::ShortVideoMinus14,
             LoudnessStandard::BroadcastMinus23}) {
        m_comboDefaultLoudness->addItem(loudnessStandardDisplayName(stdKind), static_cast<int>(stdKind));
    }
    const int loudIdx = m_comboDefaultLoudness->findData(static_cast<int>(cfg.defaultLoudnessStandard));
    if (loudIdx >= 0) m_comboDefaultLoudness->setCurrentIndex(loudIdx);
    loudForm->addRow(QStringLiteral("默认目标响度标准:"), m_comboDefaultLoudness);

    auto* audioEncRow = new QHBoxLayout();
    m_comboDefaultFormat = new QComboBox(loudGroup);
    for (AudioOutputFormat fmt : {
             AudioOutputFormat::MP3, AudioOutputFormat::WAV, AudioOutputFormat::AAC,
             AudioOutputFormat::FLAC, AudioOutputFormat::OGG, AudioOutputFormat::OPUS}) {
        m_comboDefaultFormat->addItem(formatDisplayName(fmt), static_cast<int>(fmt));
    }
    const int fmtIdx = m_comboDefaultFormat->findData(static_cast<int>(cfg.defaultAudioFormat));
    if (fmtIdx >= 0) m_comboDefaultFormat->setCurrentIndex(fmtIdx);

    m_comboDefaultBitrate = new QComboBox(loudGroup);
    for (int br : {128, 192, 256, 320}) {
        m_comboDefaultBitrate->addItem(QStringLiteral("%1 kbps").arg(br), br);
    }
    const int brIdx = m_comboDefaultBitrate->findData(cfg.defaultAudioBitrateKbps);
    if (brIdx >= 0) m_comboDefaultBitrate->setCurrentIndex(brIdx);
    connect(m_comboDefaultFormat, &QComboBox::currentIndexChanged, this, [this](int) {
        const auto fmt = static_cast<AudioOutputFormat>(m_comboDefaultFormat->currentData().toInt());
        m_comboDefaultBitrate->setEnabled(fmt != AudioOutputFormat::WAV && fmt != AudioOutputFormat::FLAC);
    });
    m_comboDefaultBitrate->setEnabled(cfg.defaultAudioFormat != AudioOutputFormat::WAV &&
                                     cfg.defaultAudioFormat != AudioOutputFormat::FLAC);
    audioEncRow->addWidget(m_comboDefaultFormat, 1);
    audioEncRow->addWidget(m_comboDefaultBitrate);
    loudForm->addRow(QStringLiteral("默认音频格式 / 码率:"), audioEncRow);

    auto* vidEncRow = new QHBoxLayout();
    m_comboDefaultVideoQuality = new QComboBox(loudGroup);
    for (VideoQualityPreset vq : {
             VideoQualityPreset::FastSmall, VideoQualityPreset::Balanced, VideoQualityPreset::HighQuality}) {
        m_comboDefaultVideoQuality->addItem(videoQualityDisplayName(vq), static_cast<int>(vq));
    }
    const int vqIdx = m_comboDefaultVideoQuality->findData(static_cast<int>(cfg.defaultVideoQuality));
    if (vqIdx >= 0) m_comboDefaultVideoQuality->setCurrentIndex(vqIdx);

    m_comboDefaultConflict = new QComboBox(loudGroup);
    m_comboDefaultConflict->addItem(QStringLiteral("重名时自动重命名"), static_cast<int>(ConflictStrategy::Rename));
    m_comboDefaultConflict->addItem(QStringLiteral("覆盖已有文件"), static_cast<int>(ConflictStrategy::Overwrite));
    m_comboDefaultConflict->addItem(QStringLiteral("跳过已有文件"), static_cast<int>(ConflictStrategy::Skip));
    const int confIdx = m_comboDefaultConflict->findData(static_cast<int>(cfg.defaultConflictStrategy));
    if (confIdx >= 0) m_comboDefaultConflict->setCurrentIndex(confIdx);
    vidEncRow->addWidget(m_comboDefaultVideoQuality, 1);
    vidEncRow->addWidget(m_comboDefaultConflict);
    loudForm->addRow(QStringLiteral("视频画质 / 重名策略:"), vidEncRow);
    loudLayout->addLayout(loudForm);

    m_lblLoudnessSpec = new QLabel(loudnessSpecHint(cfg.defaultLoudnessStandard), loudGroup);
    m_lblLoudnessSpec->setWordWrap(true);
    m_lblLoudnessSpec->setStyleSheet(
        QStringLiteral("color: #94a3b8; font-size: 12px; background-color: #0f1319; "
                       "border: 1px solid #263042; border-radius: 6px; padding: 8px;"));
    loudLayout->addWidget(m_lblLoudnessSpec);
    delivLayout->addWidget(loudGroup);

    auto* subGroup = new QGroupBox(QStringLiteral("字幕硬烧录默认外观"), tabDelivery);
    auto* subOuter = new QVBoxLayout(subGroup);
    subOuter->setSpacing(8);

    // Quick appearance presets row
    auto* presetRow = new QHBoxLayout();
    presetRow->addWidget(new QLabel(QStringLiteral("快速外观方案:"), subGroup));
    auto makePresetStyle = [](const QString& font,
                              int size,
                              const QString& pri,
                              const QString& sec,
                              const QString& out,
                              double outW,
                              double shad,
                              int marV,
                              bool bilingual,
                              bool bgEn = false,
                              const QString& bgHex = QStringLiteral("#0F172A"),
                              int bgOpacity = 70) {
        SubtitleBurnStyle st;
        st.fontName = font;
        st.fontSize = size;
        st.primaryColorHex = pri;
        st.secondaryColorHex = sec;
        st.outlineColorHex = out;
        st.outlineWidth = outW;
        st.shadowDepth = shad;
        st.marginV = marV;
        st.alignment = 2;
        st.applyBilingualSecondaryColor = bilingual;
        st.backgroundEnabled = bgEn;
        st.backgroundColorHex = bgHex;
        st.backgroundOpacityPct = bgOpacity;
        return st;
    };
    const std::vector<std::pair<QString, SubtitleBurnStyle>> burnPresets = {
        {QStringLiteral("双语白金配 (推荐)"),
         makePresetStyle(QStringLiteral("Microsoft YaHei"), 24, QStringLiteral("#FFFFFF"),
                         QStringLiteral("#FACC15"), QStringLiteral("#000000"), 2.0, 1.0, 24, true)},
        {QStringLiteral("电影院经典白"),
         makePresetStyle(QStringLiteral("Microsoft YaHei"), 22, QStringLiteral("#FFFFFF"),
                         QStringLiteral("#E2E8F0"), QStringLiteral("#000000"), 2.0, 1.5, 28, false)},
        {QStringLiteral("短视频醒目黄"),
         makePresetStyle(QStringLiteral("Microsoft YaHei"), 26, QStringLiteral("#FACC15"),
                         QStringLiteral("#FFFFFF"), QStringLiteral("#000000"), 2.5, 1.0, 36, true)},
        {QStringLiteral("半透明深底卡"),
         makePresetStyle(QStringLiteral("Microsoft YaHei"), 22, QStringLiteral("#FFFFFF"),
                         QStringLiteral("#FACC15"), QStringLiteral("#000000"), 2.0, 0.0, 28, true,
                         true, QStringLiteral("#0F172A"), 75)},
        {QStringLiteral("广电高清蓝白"),
         makePresetStyle(QStringLiteral("SimHei"), 24, QStringLiteral("#FFFFFF"),
                         QStringLiteral("#38BDF8"), QStringLiteral("#0B0F17"), 2.5, 2.0, 42, true)},
    };
    for (const auto& [title, presetStyle] : burnPresets) {
        auto* btn = new QPushButton(title, subGroup);
        connect(btn, &QPushButton::clicked, this, [this, presetStyle]() {
            applySubtitleStyleToUi(presetStyle);
        });
        presetRow->addWidget(btn);
    }
    presetRow->addStretch(1);
    subOuter->addLayout(presetRow);

    auto* subBody = new QHBoxLayout();
    subBody->setSpacing(12);

    auto* subForm = new QFormLayout();
    subForm->setSpacing(6);

    m_comboSubFont = new QFontComboBox(subGroup);
    m_spinSubFontSize = new QSpinBox(subGroup);
    m_spinSubFontSize->setRange(10, 72);
    m_spinSubFontSize->setSuffix(QStringLiteral(" px"));
    subForm->addRow(QStringLiteral("字体家族:"), m_comboSubFont);
    subForm->addRow(QStringLiteral("字号大小:"), m_spinSubFontSize);

    auto* colorRow = new QHBoxLayout();
    m_btnPrimaryColor = new QPushButton(subGroup);
    m_btnSecondaryColor = new QPushButton(subGroup);
    m_btnOutlineColor = new QPushButton(subGroup);
    colorRow->addWidget(new QLabel(QStringLiteral("主行:"), subGroup));
    colorRow->addWidget(m_btnPrimaryColor);
    colorRow->addWidget(new QLabel(QStringLiteral("副行:"), subGroup));
    colorRow->addWidget(m_btnSecondaryColor);
    colorRow->addWidget(new QLabel(QStringLiteral("描边:"), subGroup));
    colorRow->addWidget(m_btnOutlineColor);
    subForm->addRow(QStringLiteral("字体与描边配色:"), colorRow);

    auto* bgRow = new QHBoxLayout();
    m_checkSubBgEnabled = new QCheckBox(QStringLiteral("启用背景底框"), subGroup);
    m_btnBgColor = new QPushButton(subGroup);
    m_spinSubBgOpacity = new QSpinBox(subGroup);
    m_spinSubBgOpacity->setRange(10, 100);
    m_spinSubBgOpacity->setSingleStep(5);
    m_spinSubBgOpacity->setSuffix(QStringLiteral(" %"));
    m_spinSubBgOpacity->setToolTip(QStringLiteral("字幕背景底框不透明度（10%~100%）"));
    bgRow->addWidget(m_checkSubBgEnabled);
    bgRow->addWidget(new QLabel(QStringLiteral("背景色:"), subGroup));
    bgRow->addWidget(m_btnBgColor);
    bgRow->addWidget(new QLabel(QStringLiteral("不透明:"), subGroup));
    bgRow->addWidget(m_spinSubBgOpacity);
    subForm->addRow(QStringLiteral("字幕背景框:"), bgRow);

    m_checkBilingualSubColor = new QCheckBox(
        QStringLiteral("双语 / 多行字幕第 2 行自动应用副行色"), subGroup);
    subForm->addRow(QString(), m_checkBilingualSubColor);

    m_spinSubOutline = new QDoubleSpinBox(subGroup);
    m_spinSubOutline->setRange(0.0, 6.0);
    m_spinSubOutline->setSingleStep(0.5);
    m_spinSubOutline->setSuffix(QStringLiteral(" px"));
    subForm->addRow(QStringLiteral("描边粗细:"), m_spinSubOutline);

    m_spinSubShadow = new QDoubleSpinBox(subGroup);
    m_spinSubShadow->setRange(0.0, 6.0);
    m_spinSubShadow->setSingleStep(0.5);
    m_spinSubShadow->setSuffix(QStringLiteral(" px"));
    subForm->addRow(QStringLiteral("投影深度:"), m_spinSubShadow);

    m_spinSubMarginV = new QSpinBox(subGroup);
    m_spinSubMarginV->setRange(0, 240);
    m_spinSubMarginV->setSingleStep(4);
    m_spinSubMarginV->setSuffix(QStringLiteral(" px"));
    subForm->addRow(QStringLiteral("上下安全边距 (MarginV):"), m_spinSubMarginV);

    m_comboSubAlignment = new QComboBox(subGroup);
    ui::fillSubtitleAlignmentCombo(m_comboSubAlignment);
    subForm->addRow(QStringLiteral("画面显示位置:"), m_comboSubAlignment);

    subBody->addLayout(subForm, 3);

    auto* previewWidget = new SubtitleStylePreviewWidget(subGroup);
    m_subPreviewWidget = previewWidget;
    subBody->addWidget(previewWidget, 2);

    subOuter->addLayout(subBody);
    delivLayout->addWidget(subGroup, 1);

    m_tabs->addTab(wrapScrollable(tabDelivery), QStringLiteral("交付标准、默认编码与字幕外观"));

    m_tabs->setCurrentIndex(std::clamp(initialTab, 0, 2));
    root->addWidget(m_tabs, 1);

    // Bottom Actions
    auto* bottomRow = new QHBoxLayout();
    auto* btnLogs = new QPushButton(QStringLiteral("查看运行日志..."), this);
    auto* btnExportBackup = new QPushButton(QStringLiteral("导出配置..."), this);
    auto* btnImportBackup = new QPushButton(QStringLiteral("导入配置..."), this);
    auto* btnResetDefaults = new QPushButton(QStringLiteral("恢复默认"), this);
    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttonBox->button(QDialogButtonBox::Ok)->setText(QStringLiteral("保存设置"));
    buttonBox->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    bottomRow->addWidget(btnLogs);
    bottomRow->addWidget(btnExportBackup);
    bottomRow->addWidget(btnImportBackup);
    bottomRow->addWidget(btnResetDefaults);
    bottomRow->addStretch(1);
    bottomRow->addWidget(buttonBox);
    root->addLayout(bottomRow);

    // Connections
    connect(btnOutDir, &QPushButton::clicked, this, [this]() {
        const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("选择默认导出目录"), m_editDefaultOutDir->text());
        if (!d.isEmpty()) m_editDefaultOutDir->setText(d);
    });
    connect(btnClearCache, &QPushButton::clicked, this, &SettingsDialog::onClearCache);
    connect(btnClearTemp, &QPushButton::clicked, this, &SettingsDialog::onClearTempFiles);
    connect(btnOpenDataDir, &QPushButton::clicked, this, []() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(AppSettings::dataDirectory()));
    });
    connect(btnExportBackup, &QPushButton::clicked, this, &SettingsDialog::onExportBackup);
    connect(btnImportBackup, &QPushButton::clicked, this, &SettingsDialog::onImportBackup);
    connect(btnResetDefaults, &QPushButton::clicked, this, &SettingsDialog::onResetAllDefaults);
    connect(btnLogs, &QPushButton::clicked, this, &SettingsDialog::onShowLogs);
    connect(buttonBox, &QDialogButtonBox::accepted, this, [this]() {
        saveEditorToCurrentProfile();
        accept();
    });
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(m_listProfiles, &QListWidget::currentRowChanged, this, &SettingsDialog::onProfileSelected);
    connect(btnAddProf, &QPushButton::clicked, this, &SettingsDialog::onAddCustomProfile);
    connect(m_btnRemoveProfile, &QPushButton::clicked, this, &SettingsDialog::onRemoveSelectedProfile);
    connect(btnResetProf, &QPushButton::clicked, this, &SettingsDialog::onRestoreDefaultProfiles);

    connect(m_checkShowKey, &QCheckBox::toggled, this, [this](bool show) {
        const auto mode = show ? QLineEdit::Normal : QLineEdit::PasswordEchoOnEdit;
        m_editProfApiKey->setEchoMode(mode);
        m_editProfSecretKey->setEchoMode(mode);
    });
    connect(m_btnBrowseLocalModel, &QPushButton::clicked, this, [this]() {
        const QString f = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择 Whisper GGML 模型"),
            WhisperModelDownloader::modelsDirectory(),
            QStringLiteral("GGML 模型 (*.bin);;所有文件 (*.*)"));
        if (!f.isEmpty()) {
            m_editProfLocalPath->setText(f);
            saveEditorToCurrentProfile();
        }
    });

    auto syncLive = [this]() { saveEditorToCurrentProfile(); };
    connect(m_editProfName, &QLineEdit::editingFinished, this, syncLive);
    connect(m_comboProfBackend, &QComboBox::currentIndexChanged, this, [this](int) {
        saveEditorToCurrentProfile();
        loadProfileIntoEditor(m_currentProfileIdx);
    });
    connect(m_editProfBaseUrl, &QLineEdit::editingFinished, this, syncLive);
    connect(m_editProfApiKey, &QLineEdit::editingFinished, this, syncLive);
    connect(m_editProfSecretKey, &QLineEdit::editingFinished, this, syncLive);
    connect(m_editProfModel, &QLineEdit::editingFinished, this, syncLive);
    connect(m_editProfLocalPath, &QLineEdit::editingFinished, this, syncLive);
    connect(m_comboProfLang, &QComboBox::currentIndexChanged, this, syncLive);

    connect(m_btnProbeOllama, &QPushButton::clicked, this, [this]() {
        saveEditorToCurrentProfile();
        m_btnProbeOllama->setEnabled(false);
        m_lblTestStatus->setText(QStringLiteral("正在探测本地 Ollama 已安装模型..."));
        m_lblTestStatus->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
        m_tester.fetchOllamaModels(m_editProfBaseUrl->text());
    });
    connect(&m_tester, &AiSpeechService::ollamaModelsFetched, this,
            [this](bool ok, const QStringList& models, const QString& msg) {
                m_btnProbeOllama->setEnabled(true);
                m_lblTestStatus->setText(msg);
                m_lblTestStatus->setStyleSheet(
                    ok ? QStringLiteral("color: #2dd4bf; font-size: 12px;")
                       : QStringLiteral("color: #f87171; font-size: 12px;"));
                if (ok && !models.isEmpty()) {
                    bool chosenOk = false;
                    const QString picked = QInputDialog::getItem(
                        this,
                        QStringLiteral("选择本地 Ollama 模型"),
                        QStringLiteral("从正在运行的 Ollama 服务发现以下离线模型:"),
                        models,
                        std::max(0, static_cast<int>(models.indexOf(m_editProfModel->text().trimmed()))),
                        false,
                        &chosenOk);
                    if (chosenOk && !picked.isEmpty()) {
                        m_editProfModel->setText(picked);
                        saveEditorToCurrentProfile();
                    }
                }
            });

    connect(m_btnTestConn, &QPushButton::clicked, this, &SettingsDialog::onTestConnection);
    connect(&m_tester, &AiSpeechService::connectionTestFinished, this,
            [this](bool ok, const QString& msg) {
                m_btnTestConn->setEnabled(true);
                m_lblTestStatus->setText(msg);
                m_lblTestStatus->setStyleSheet(
                    ok ? QStringLiteral("color: #2dd4bf; font-size: 12px;")
                       : QStringLiteral("color: #f87171; font-size: 12px;"));
            });

    connect(m_btnDownloadModel, &QPushButton::clicked, this, &SettingsDialog::onStartOrCancelDownload);
    connect(&m_downloader, &WhisperModelDownloader::downloadProgress, this,
            [this](qint64 rec, qint64 total) {
                if (total > 0) {
                    const int pct = static_cast<int>((rec * 100) / total);
                    m_dlProgress->setValue(pct);
                    m_lblDlStatus->setText(QStringLiteral("正在下载: %1 / %2 MB")
                                               .arg(rec / (1024.0 * 1024.0), 0, 'f', 1)
                                               .arg(total / (1024.0 * 1024.0), 0, 'f', 1));
                } else {
                    m_lblDlStatus->setText(QStringLiteral("正在下载: %1 MB").arg(rec / (1024.0 * 1024.0), 0, 'f', 1));
                }
            });
    connect(&m_downloader, &WhisperModelDownloader::downloadFinished, this,
            [this](bool ok, const QString& savedPath, const QString& err) {
                m_downloading = false;
                m_btnDownloadModel->setText(QStringLiteral("一键下载模型"));
                if (!ok) {
                    m_lblDlStatus->setText(err);
                    m_lblDlStatus->setStyleSheet(QStringLiteral("color: #f87171; font-size: 12px;"));
                    return;
                }
                m_dlProgress->setValue(100);
                m_lblDlStatus->setText(QStringLiteral("下载完成: %1").arg(savedPath));
                m_lblDlStatus->setStyleSheet(QStringLiteral("color: #2dd4bf; font-size: 12px;"));

                for (auto& prof : m_profiles) {
                    if (prof.backend == AiBackendKind::LocalWhisperCpp) {
                        prof.localModelPath = savedPath;
                        break;
                    }
                }
                if (m_currentProfileIdx >= 0 &&
                    m_currentProfileIdx < static_cast<int>(m_profiles.size()) &&
                    m_profiles[static_cast<std::size_t>(m_currentProfileIdx)].backend == AiBackendKind::LocalWhisperCpp) {
                    loadProfileIntoEditor(m_currentProfileIdx);
                }
            });

    connect(m_comboDefaultLoudness, &QComboBox::currentIndexChanged, this, [this](int) {
        const auto stdKind = static_cast<LoudnessStandard>(m_comboDefaultLoudness->currentData().toInt());
        m_lblLoudnessSpec->setText(loudnessSpecHint(stdKind));
    });

    auto bindColorBtn = [this](QPushButton* btn, QString* hexStorage, const QString& title) {
        connect(btn, &QPushButton::clicked, this, [this, btn, hexStorage, title]() {
            if (ui::pickSubtitleColorButton(this, btn, hexStorage, title)) {
                refreshDeliveryPreview();
            }
        });
    };
    bindColorBtn(m_btnPrimaryColor, &m_primaryColorHex, QStringLiteral("选择主字幕颜色"));
    bindColorBtn(m_btnSecondaryColor, &m_secondaryColorHex, QStringLiteral("选择双语副行字幕颜色"));
    bindColorBtn(m_btnOutlineColor, &m_outlineColorHex, QStringLiteral("选择字幕描边颜色"));
    bindColorBtn(m_btnBgColor, &m_backgroundColorHex, QStringLiteral("选择字幕背景色"));

    connect(m_comboSubFont, &QFontComboBox::currentFontChanged, this, [this](const QFont&) { refreshDeliveryPreview(); });
    connect(m_spinSubFontSize, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { refreshDeliveryPreview(); });
    connect(m_checkSubBgEnabled, &QCheckBox::toggled, this, [this](bool checked) {
        m_btnBgColor->setEnabled(checked);
        m_spinSubBgOpacity->setEnabled(checked);
        refreshDeliveryPreview();
    });
    connect(m_spinSubBgOpacity, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { refreshDeliveryPreview(); });
    connect(m_checkBilingualSubColor, &QCheckBox::toggled, this, [this](bool checked) {
        m_btnSecondaryColor->setEnabled(checked);
        refreshDeliveryPreview();
    });
    connect(m_spinSubOutline, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { refreshDeliveryPreview(); });
    connect(m_spinSubShadow, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { refreshDeliveryPreview(); });
    connect(m_spinSubMarginV, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { refreshDeliveryPreview(); });
    connect(m_comboSubAlignment, &QComboBox::currentIndexChanged, this, [this](int) { refreshDeliveryPreview(); });

    applySubtitleStyleToUi(cfg.defaultBurnStyle);

    refreshCacheLabel();
    populateProfileList(cfg.activeAsrProfileId);
    refreshDefaultAsrLlmCombos();

    const int asrIdx = m_comboDefaultAsr->findData(cfg.activeAsrProfileId);
    if (asrIdx >= 0) m_comboDefaultAsr->setCurrentIndex(asrIdx);
    const int llmIdx = m_comboDefaultLlm->findData(cfg.activeLlmProfileId);
    if (llmIdx >= 0) m_comboDefaultLlm->setCurrentIndex(llmIdx);
}

SettingsDialog::~SettingsDialog() {
    m_downloader.cancel();
    m_tester.cancel();
}

void SettingsDialog::refreshCacheLabel() {
    const double mb = static_cast<double>(m_cache.totalCacheBytes()) / (1024.0 * 1024.0);
    m_lblCacheUsage->setText(QStringLiteral("%1 MB").arg(mb, 0, 'f', 2));
    if (m_lblTempUsage) {
        const double tempMb = static_cast<double>(AppSettings::tempWorkbenchBytes()) / (1024.0 * 1024.0);
        m_lblTempUsage->setText(QStringLiteral("%1 MB").arg(tempMb, 0, 'f', 2));
    }
}

void SettingsDialog::applyConfigToUi(const AppConfig& cfg) {
    m_spinConcurrency->setValue(cfg.maxConcurrency);
    m_spinSeekStepSec->setValue(cfg.seekStepSec);
    m_spinSilenceDb->setValue(cfg.silenceThresholdDb);
    m_spinSilenceMinDur->setValue(cfg.silenceMinDurationSec);
    m_checkHwdec->setChecked(cfg.hwdecEnabled);
    m_checkStereoWave->setChecked(cfg.stereoWaveformEnabled);
    m_checkZeroSnap->setChecked(cfg.zeroCrossingSnap);
    m_checkAutoAddExported->setChecked(cfg.autoAddExportedToLibrary);
    m_checkAutoSelectSingleExported->setChecked(cfg.autoSelectSingleExportedInLibrary);
    m_checkAutoSelectSingleExported->setEnabled(cfg.autoAddExportedToLibrary);
    m_spinCacheLimitMb->setValue(cfg.waveformCacheLimitMb);
    m_editDefaultOutDir->setText(cfg.defaultOutputDir);
    m_checkExportToSourceDir->setChecked(cfg.exportToSourceDir);

    m_spinAiTimeoutSec->setValue(cfg.aiRequestTimeoutSec);
    const int pmIdx = m_comboProxyMode->findData(static_cast<int>(cfg.networkProxyMode));
    if (pmIdx >= 0) m_comboProxyMode->setCurrentIndex(pmIdx);
    m_editProxyUrl->setText(cfg.customProxyUrl);
    m_editProxyUrl->setEnabled(cfg.networkProxyMode == NetworkProxyMode::Custom);

    m_profiles = cfg.aiProfiles.empty() ? AppSettings::createDefaultAiProfiles() : cfg.aiProfiles;
    populateProfileList(cfg.activeAsrProfileId);
    refreshDefaultAsrLlmCombos();
    const int asrIdx = m_comboDefaultAsr->findData(cfg.activeAsrProfileId);
    if (asrIdx >= 0) m_comboDefaultAsr->setCurrentIndex(asrIdx);
    const int llmIdx = m_comboDefaultLlm->findData(cfg.activeLlmProfileId);
    if (llmIdx >= 0) m_comboDefaultLlm->setCurrentIndex(llmIdx);

    const int loudIdx = m_comboDefaultLoudness->findData(static_cast<int>(cfg.defaultLoudnessStandard));
    if (loudIdx >= 0) m_comboDefaultLoudness->setCurrentIndex(loudIdx);
    const int fmtIdx = m_comboDefaultFormat->findData(static_cast<int>(cfg.defaultAudioFormat));
    if (fmtIdx >= 0) m_comboDefaultFormat->setCurrentIndex(fmtIdx);
    const int brIdx = m_comboDefaultBitrate->findData(cfg.defaultAudioBitrateKbps);
    if (brIdx >= 0) m_comboDefaultBitrate->setCurrentIndex(brIdx);
    const int vqIdx = m_comboDefaultVideoQuality->findData(static_cast<int>(cfg.defaultVideoQuality));
    if (vqIdx >= 0) m_comboDefaultVideoQuality->setCurrentIndex(vqIdx);
    const int confIdx = m_comboDefaultConflict->findData(static_cast<int>(cfg.defaultConflictStrategy));
    if (confIdx >= 0) m_comboDefaultConflict->setCurrentIndex(confIdx);

    applySubtitleStyleToUi(cfg.defaultBurnStyle);
    refreshCacheLabel();
}

void SettingsDialog::populateProfileList(const QString& selectId) {
    m_updatingProfileUi = true;
    m_listProfiles->clear();
    int selectRow = 0;
    for (int i = 0; i < static_cast<int>(m_profiles.size()); ++i) {
        const auto& p = m_profiles[static_cast<std::size_t>(i)];
        auto* item = new QListWidgetItem(p.name, m_listProfiles);
        item->setData(Qt::UserRole, p.id);
        if (!selectId.isEmpty() && p.id == selectId) {
            selectRow = i;
        }
    }
    m_updatingProfileUi = false;
    if (!m_profiles.empty()) {
        m_listProfiles->setCurrentRow(selectRow);
        loadProfileIntoEditor(selectRow);
    } else {
        m_currentProfileIdx = -1;
    }
}

void SettingsDialog::refreshDefaultAsrLlmCombos() {
    const QString prevAsr = m_comboDefaultAsr->currentData().toString();
    const QString prevLlm = m_comboDefaultLlm->currentData().toString();

    m_comboDefaultAsr->clear();
    m_comboDefaultLlm->clear();
    for (const auto& p : m_profiles) {
        if (p.supportsAsr()) {
            m_comboDefaultAsr->addItem(p.name, p.id);
        }
        if (p.supportsLlm()) {
            m_comboDefaultLlm->addItem(p.name, p.id);
        }
    }

    const int aIdx = m_comboDefaultAsr->findData(prevAsr);
    if (aIdx >= 0) m_comboDefaultAsr->setCurrentIndex(aIdx);
    const int lIdx = m_comboDefaultLlm->findData(prevLlm);
    if (lIdx >= 0) m_comboDefaultLlm->setCurrentIndex(lIdx);
}

void SettingsDialog::loadProfileIntoEditor(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_profiles.size())) {
        return;
    }
    m_updatingProfileUi = true;
    m_currentProfileIdx = idx;
    const auto& p = m_profiles[static_cast<std::size_t>(idx)];

    m_editProfName->setText(p.name);
    const int bIdx = m_comboProfBackend->findData(static_cast<int>(p.backend));
    if (bIdx >= 0) m_comboProfBackend->setCurrentIndex(bIdx);
    m_editProfBaseUrl->setText(p.baseUrl);
    m_editProfApiKey->setText(p.apiKey);
    m_editProfSecretKey->setText(p.secretKey);
    m_editProfModel->setText(p.modelName);
    m_editProfLocalPath->setText(p.localModelPath);

    const int lIdx = m_comboProfLang->findData(p.language);
    m_comboProfLang->setCurrentIndex(lIdx >= 0 ? lIdx : 0);

    const bool isLocal = (p.backend == AiBackendKind::LocalWhisperCpp);
    const bool needSecret = p.requiresSecretKey();
    const bool isOllama = (p.backend == AiBackendKind::LlmTextOnly) &&
                          (p.baseUrl.contains(QStringLiteral("11434")) ||
                           p.baseUrl.contains(QStringLiteral("ollama"), Qt::CaseInsensitive));
    m_editProfBaseUrl->setEnabled(!isLocal);
    m_editProfApiKey->setEnabled(!isLocal);
    m_editProfSecretKey->setEnabled(needSecret);
    m_editProfModel->setEnabled(!isLocal);
    m_btnProbeOllama->setVisible(isOllama || p.backend == AiBackendKind::LlmTextOnly);
    m_btnProbeOllama->setEnabled(!isLocal && p.backend == AiBackendKind::LlmTextOnly);
    m_editProfLocalPath->setEnabled(isLocal);
    m_btnBrowseLocalModel->setEnabled(isLocal);
    m_btnRemoveProfile->setEnabled(p.id != QStringLiteral("builtin-whisper-cpp"));
    m_lblTestStatus->setText(QStringLiteral("未测试"));
    m_lblTestStatus->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    m_updatingProfileUi = false;
}

void SettingsDialog::saveEditorToCurrentProfile() {
    if (m_updatingProfileUi || m_currentProfileIdx < 0 || m_currentProfileIdx >= static_cast<int>(m_profiles.size())) {
        return;
    }
    auto& p = m_profiles[static_cast<std::size_t>(m_currentProfileIdx)];
    const QString trimmedName = m_editProfName->text().trimmed();
    if (!trimmedName.isEmpty()) {
        p.name = trimmedName;
    }
    p.backend = static_cast<AiBackendKind>(m_comboProfBackend->currentData().toInt());
    p.baseUrl = m_editProfBaseUrl->text().trimmed();
    p.apiKey = m_editProfApiKey->text().trimmed();
    p.secretKey = m_editProfSecretKey->text().trimmed();
    p.modelName = m_editProfModel->text().trimmed();
    p.localModelPath = m_editProfLocalPath->text().trimmed();
    p.language = m_comboProfLang->currentData().toString();

    if (auto* item = m_listProfiles->item(m_currentProfileIdx)) {
        item->setText(p.name);
    }
    refreshDefaultAsrLlmCombos();
}

void SettingsDialog::onProfileSelected(int row) {
    if (m_updatingProfileUi || row < 0 || row >= static_cast<int>(m_profiles.size())) {
        return;
    }
    saveEditorToCurrentProfile();
    loadProfileIntoEditor(row);
}

void SettingsDialog::onAddCustomProfile() {
    saveEditorToCurrentProfile();
    AiModelProfile prof;
    prof.id = QStringLiteral("custom-") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    prof.name = QStringLiteral("自定义 OpenAI / Qwen 模型");
    prof.backend = AiBackendKind::QwenAudioChat;
    prof.baseUrl = QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1");
    prof.modelName = QStringLiteral("qwen3.5-omni-flash");
    prof.language = QStringLiteral("auto");

    m_profiles.push_back(prof);
    populateProfileList(prof.id);
    refreshDefaultAsrLlmCombos();
}

void SettingsDialog::onRemoveSelectedProfile() {
    if (m_currentProfileIdx < 0 || m_currentProfileIdx >= static_cast<int>(m_profiles.size())) {
        return;
    }
    if (m_profiles[static_cast<std::size_t>(m_currentProfileIdx)].id == QStringLiteral("builtin-whisper-cpp")) {
        return;
    }
    m_profiles.erase(m_profiles.begin() + m_currentProfileIdx);
    m_currentProfileIdx = -1;
    populateProfileList();
    refreshDefaultAsrLlmCombos();
}

void SettingsDialog::onRestoreDefaultProfiles() {
    const auto defaults = AppSettings::createDefaultAiProfiles();
    for (const auto& def : defaults) {
        bool exists = false;
        for (const auto& cur : m_profiles) {
            if (cur.id == def.id) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            m_profiles.push_back(def);
        }
    }
    populateProfileList();
    refreshDefaultAsrLlmCombos();
    QMessageBox::information(this, QStringLiteral("已恢复"), QStringLiteral("缺失的内置预设模型模板已补全。"));
}

void SettingsDialog::onTestConnection() {
    saveEditorToCurrentProfile();
    if (m_currentProfileIdx < 0 || m_currentProfileIdx >= static_cast<int>(m_profiles.size())) {
        return;
    }
    m_btnTestConn->setEnabled(false);
    m_lblTestStatus->setText(QStringLiteral("正在校验连接..."));
    m_lblTestStatus->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    m_tester.testConnection(m_profiles[static_cast<std::size_t>(m_currentProfileIdx)]);
}

void SettingsDialog::onStartOrCancelDownload() {
    if (m_downloading) {
        m_downloader.cancel();
        m_lblDlStatus->setText(QStringLiteral("正在取消下载..."));
        return;
    }
    const QString fileName = m_comboDownloadModel->currentData().toString();
    if (fileName.isEmpty()) return;

    m_downloading = true;
    m_btnDownloadModel->setText(QStringLiteral("取消下载"));
    m_dlProgress->setValue(0);
    m_lblDlStatus->setText(QStringLiteral("正在连接镜像源下载 %1...").arg(fileName));
    m_lblDlStatus->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px;"));
    m_downloader.startDownload(fileName, m_checkChinaMirror->isChecked());
}

void SettingsDialog::onClearCache() {
    m_cache.clearCache();
    refreshCacheLabel();
    emit cacheCleared();
    QMessageBox::information(this, QStringLiteral("完成"), QStringLiteral("本地声波缓存已清理完毕。"));
}

void SettingsDialog::onClearTempFiles() {
    AppSettings::clearTempWorkbenchFiles();
    refreshCacheLabel();
    QMessageBox::information(this, QStringLiteral("完成"), QStringLiteral("已清理临时预览字幕与截取封面缓存。"));
}

void SettingsDialog::onExportBackup() {
    const QString savePath = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("导出工作台设置备份"),
        QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("workbench_settings_backup.json")),
        QStringLiteral("JSON 配置文件 (*.json)"));
    if (savePath.isEmpty()) return;

    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("敏感信息提示"),
        QStringLiteral("是否在备份文件中保留各厂商 AI API 密钥？\n选择「否」将自动脱敏导出，适合团队分发。"),
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
        QMessageBox::No);
    if (ans == QMessageBox::Cancel) return;

    const AppConfig currentUiCfg = resultConfig();
    AppSettings::instance().updateConfig(currentUiCfg);
    if (AppSettings::instance().exportConfigJson(savePath, ans == QMessageBox::Yes)) {
        QMessageBox::information(this, QStringLiteral("导出成功"), QStringLiteral("配置已备份至：\n%1").arg(savePath));
    } else {
        QMessageBox::warning(this, QStringLiteral("导出失败"), QStringLiteral("无法写入备份文件：%1").arg(savePath));
    }
}

void SettingsDialog::onImportBackup() {
    const QString openPath = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入工作台设置备份"), {}, QStringLiteral("JSON 配置文件 (*.json);;所有文件 (*.*)"));
    if (openPath.isEmpty()) return;

    QString err;
    if (!AppSettings::instance().importConfigJson(openPath, &err)) {
        QMessageBox::warning(this, QStringLiteral("导入失败"), err);
        return;
    }
    applyConfigToUi(AppSettings::instance().config());
    QMessageBox::information(this, QStringLiteral("导入成功"), QStringLiteral("配置已恢复并即时刷新到各设置页。"));
}

void SettingsDialog::onResetAllDefaults() {
    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("恢复出厂默认设置"),
        QStringLiteral("确定要将所有常规参数、导出编码默认值与 AI 模板重置为出厂默认值吗？\n（已填写的云端 API Key 也将清空，建议先导出备份）"),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (ans != QMessageBox::Yes) return;

    AppSettings::instance().resetToDefaults();
    applyConfigToUi(AppSettings::instance().config());
}

void SettingsDialog::onShowLogs() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("运行日志 (%1)").arg(AppLogger::instance().logFilePath()));
    dlg.resize(760, 480);

    auto* layout = new QVBoxLayout(&dlg);
    auto* textEdit = new QPlainTextEdit(&dlg);
    textEdit->setReadOnly(true);
    textEdit->setStyleSheet(QStringLiteral("font-family: Consolas, monospace; font-size: 12px; background-color: #0f1319;"));
    textEdit->setPlainText(AppLogger::instance().readRecentLogs(500));
    layout->addWidget(textEdit, 1);

    auto* row = new QHBoxLayout();
    auto* btnClear = new QPushButton(QStringLiteral("清空日志"), &dlg);
    auto* btnClose = new QPushButton(QStringLiteral("关闭"), &dlg);
    row->addWidget(btnClear);
    row->addStretch(1);
    row->addWidget(btnClose);
    layout->addLayout(row);

    connect(btnClear, &QPushButton::clicked, &dlg, [textEdit]() {
        AppLogger::instance().clearLogs();
        textEdit->clear();
    });
    connect(btnClose, &QPushButton::clicked, &dlg, &QDialog::accept);

    dlg.exec();
}

AppConfig SettingsDialog::resultConfig() const {
    AppConfig cfg = AppSettings::instance().config();
    cfg.maxConcurrency = m_spinConcurrency->value();
    cfg.seekStepSec = m_spinSeekStepSec->value();
    cfg.silenceThresholdDb = m_spinSilenceDb->value();
    cfg.silenceMinDurationSec = m_spinSilenceMinDur->value();
    cfg.hwdecEnabled = m_checkHwdec->isChecked();
    cfg.stereoWaveformEnabled = m_checkStereoWave->isChecked();
    cfg.zeroCrossingSnap = m_checkZeroSnap->isChecked();
    cfg.autoAddExportedToLibrary = m_checkAutoAddExported->isChecked();
    cfg.autoSelectSingleExportedInLibrary = m_checkAutoSelectSingleExported->isChecked();
    cfg.waveformCacheLimitMb = m_spinCacheLimitMb->value();
    cfg.defaultOutputDir = m_editDefaultOutDir->text().trimmed();
    cfg.exportToSourceDir = m_checkExportToSourceDir->isChecked();

    cfg.aiProfiles = m_profiles;
    cfg.activeAsrProfileId = m_comboDefaultAsr->currentData().toString();
    cfg.activeLlmProfileId = m_comboDefaultLlm->currentData().toString();
    cfg.aiRequestTimeoutSec = m_spinAiTimeoutSec->value();
    cfg.networkProxyMode = static_cast<NetworkProxyMode>(m_comboProxyMode->currentData().toInt());
    cfg.customProxyUrl = m_editProxyUrl->text().trimmed();

    cfg.defaultLoudnessStandard =
        static_cast<LoudnessStandard>(m_comboDefaultLoudness->currentData().toInt());
    cfg.defaultAudioFormat =
        static_cast<AudioOutputFormat>(m_comboDefaultFormat->currentData().toInt());
    cfg.defaultAudioBitrateKbps = m_comboDefaultBitrate->currentData().toInt();
    cfg.defaultVideoQuality =
        static_cast<VideoQualityPreset>(m_comboDefaultVideoQuality->currentData().toInt());
    cfg.defaultConflictStrategy =
        static_cast<ConflictStrategy>(m_comboDefaultConflict->currentData().toInt());
    cfg.defaultBurnStyle = collectSubtitleStyleFromUi();

    for (const auto& p : cfg.aiProfiles) {
        if (p.backend == AiBackendKind::LocalWhisperCpp) {
            cfg.whisperModelPath = p.localModelPath;
            cfg.whisperLanguage = p.language;
            break;
        }
    }
    return cfg;
}

void SettingsDialog::applySubtitleStyleToUi(const SubtitleBurnStyle& style) {
    QSignalBlocker bFont(m_comboSubFont);
    QSignalBlocker bSize(m_spinSubFontSize);
    QSignalBlocker bBgEn(m_checkSubBgEnabled);
    QSignalBlocker bBgOp(m_spinSubBgOpacity);
    QSignalBlocker bBi(m_checkBilingualSubColor);
    QSignalBlocker bOut(m_spinSubOutline);
    QSignalBlocker bShad(m_spinSubShadow);
    QSignalBlocker bMar(m_spinSubMarginV);
    QSignalBlocker bAlign(m_comboSubAlignment);

    m_comboSubFont->setCurrentFont(QFont(style.fontName));
    m_spinSubFontSize->setValue(std::clamp(style.fontSize, 10, 72));
    m_primaryColorHex = normalizeHexRgb(style.primaryColorHex, QStringLiteral("#FFFFFF"));
    m_secondaryColorHex = normalizeHexRgb(style.secondaryColorHex, QStringLiteral("#FACC15"));
    m_outlineColorHex = normalizeHexRgb(style.outlineColorHex, QStringLiteral("#000000"));
    m_backgroundColorHex = normalizeHexRgb(style.backgroundColorHex, QStringLiteral("#0F172A"));
    ui::updateColorSwatchButton(m_btnPrimaryColor, m_primaryColorHex);
    ui::updateColorSwatchButton(m_btnSecondaryColor, m_secondaryColorHex);
    ui::updateColorSwatchButton(m_btnOutlineColor, m_outlineColorHex);
    ui::updateColorSwatchButton(m_btnBgColor, m_backgroundColorHex);

    m_checkSubBgEnabled->setChecked(style.backgroundEnabled);
    m_spinSubBgOpacity->setValue(std::clamp(style.backgroundOpacityPct, 10, 100));
    m_btnBgColor->setEnabled(style.backgroundEnabled);
    m_spinSubBgOpacity->setEnabled(style.backgroundEnabled);

    m_checkBilingualSubColor->setChecked(style.applyBilingualSecondaryColor);
    m_btnSecondaryColor->setEnabled(style.applyBilingualSecondaryColor);
    m_spinSubOutline->setValue(std::clamp(style.outlineWidth, 0.0, 6.0));
    m_spinSubShadow->setValue(std::clamp(style.shadowDepth, 0.0, 6.0));
    m_spinSubMarginV->setValue(std::clamp(style.marginV, 0, 240));
    const int alignIdx = m_comboSubAlignment->findData(clampSubtitleAlignment(style.alignment));
    m_comboSubAlignment->setCurrentIndex(alignIdx >= 0 ? alignIdx : 0);
    refreshDeliveryPreview();
}

SubtitleBurnStyle SettingsDialog::collectSubtitleStyleFromUi() const {
    SubtitleBurnStyle s;
    const QString family = m_comboSubFont->currentFont().family().trimmed();
    s.fontName = family.isEmpty() ? QStringLiteral("Microsoft YaHei") : family;
    s.fontSize = m_spinSubFontSize->value();
    s.primaryColorHex = normalizeHexRgb(m_primaryColorHex, QStringLiteral("#FFFFFF"));
    s.secondaryColorHex = normalizeHexRgb(m_secondaryColorHex, QStringLiteral("#FACC15"));
    s.outlineColorHex = normalizeHexRgb(m_outlineColorHex, QStringLiteral("#000000"));
    s.backgroundEnabled = m_checkSubBgEnabled->isChecked();
    s.backgroundColorHex = normalizeHexRgb(m_backgroundColorHex, QStringLiteral("#0F172A"));
    s.backgroundOpacityPct = std::clamp(m_spinSubBgOpacity->value(), 10, 100);
    s.outlineWidth = m_spinSubOutline->value();
    s.shadowDepth = m_spinSubShadow->value();
    s.marginV = m_spinSubMarginV->value();
    s.alignment = clampSubtitleAlignment(m_comboSubAlignment->currentData().toInt());
    s.applyBilingualSecondaryColor = m_checkBilingualSubColor->isChecked();
    return s;
}

void SettingsDialog::refreshDeliveryPreview() {
    if (auto* preview = static_cast<SubtitleStylePreviewWidget*>(m_subPreviewWidget)) {
        preview->setStyleData(collectSubtitleStyleFromUi());
    }
}

} // namespace mm
