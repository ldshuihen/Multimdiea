#include "MainWindow.hpp"
#include "AudioStageWidget.hpp"
#include "ExportPanel.hpp"
#include "MediaQueuePanel.hpp"
#include "MpvVideoWidget.hpp"
#include "SettingsDialog.hpp"
#include "SpectrumWidget.hpp"
#include "StudioIcons.hpp"
#include "StudioSplitter.hpp"
#include "SubtitleDialog.hpp"
#include "WaveformWidget.hpp"
#include "core/AppLogger.hpp"
#include "core/AppSettings.hpp"
#include "core/SpeechTranscriber.hpp"
#include "core/TimelineOps.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QThreadPool>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>
#endif

namespace mm {

namespace {
constexpr int kSeekSliderMax = 10000;

class SeekSlider final : public QSlider {
public:
    explicit SeekSlider(QWidget* parent = nullptr)
        : QSlider(Qt::Horizontal, parent) {
        setCursor(Qt::PointingHandCursor);
        setMinimumHeight(22);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && isEnabled() && maximum() > minimum()) {
            const int val = positionToValue(event->position().x());
            setSliderDown(true);
            setValue(val);
            emit sliderPressed();
            emit sliderMoved(val);
            event->accept();
            return;
        }
        QSlider::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (isSliderDown() && (event->buttons() & Qt::LeftButton) && maximum() > minimum()) {
            const int val = positionToValue(event->position().x());
            setValue(val);
            emit sliderMoved(val);
            event->accept();
            return;
        }
        QSlider::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && isSliderDown()) {
            setSliderDown(false);
            emit sliderReleased();
            event->accept();
            return;
        }
        QSlider::mouseReleaseEvent(event);
    }

private:
    int positionToValue(qreal x) const {
        QStyleOptionSlider opt;
        initStyleOption(&opt);
        const QRect groove = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
        const QRect handle = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderHandle, this);
        const int handleW = std::max(8, handle.width());
        const int sliderMin = groove.x() + handleW / 2;
        const int sliderMax = std::max(sliderMin + 1, groove.right() - handleW / 2 + 1);
        const int clampedX = std::clamp(static_cast<int>(x), sliderMin, sliderMax);
        return QStyle::sliderValueFromPosition(minimum(), maximum(), clampedX - sliderMin, sliderMax - sliderMin);
    }
};

bool isSupportedMediaExtension(const QString& suffixLower) {
    static const QStringList kExts = {
        QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("mov"),
        QStringLiteral("avi"), QStringLiteral("webm"), QStringLiteral("flv"),
        QStringLiteral("ts"), QStringLiteral("m4v"), QStringLiteral("wmv"),
        QStringLiteral("mp3"), QStringLiteral("wav"), QStringLiteral("aac"),
        QStringLiteral("m4a"), QStringLiteral("flac"), QStringLiteral("ogg"),
        QStringLiteral("opus"), QStringLiteral("wma"), QStringLiteral("aiff")
    };
    return kExts.contains(suffixLower);
}
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("本地多媒体工作台 (C++20 / Qt6 / libmpv / FFmpeg)"));
    if (const QScreen* screen = QGuiApplication::primaryScreen()) {
        const QRect avail = screen->availableGeometry();
        resize(std::min(1360, static_cast<int>(avail.width() * 0.92)),
               std::min(830, static_cast<int>(avail.height() * 0.90)));
    } else {
        resize(1260, 740);
    }
    setAcceptDrops(true);

    setupMenus();
    setupUi();
    setupShortcuts();

    m_subOverlayTimer.setSingleShot(true);
    m_subOverlayTimer.setInterval(35);
    connect(&m_subOverlayTimer, &QTimer::timeout, this, [this]() {
        refreshLiveVideoSubtitleOverlay(m_pendingOverlayStyle);
    });

    connectSignals();
    applyAppSettings();
    restoreWorkspaceLayout();
    updatePlaybackButtonsState();
    applyWindowsDarkTitleBar();

    m_queueMgr.restoreSavedQueue();
    statusBar()->showMessage(QStringLiteral("就绪：支持拖拽或点击上方按钮导入视频与音频文件"));
}

MainWindow::~MainWindow() {
    m_silenceDetector.cancel();
    m_waveExtractor.cancel();
    m_refWaveExtractor.cancel();
    m_pcmProvider.close();
    m_queueMgr.cancelAllAndWait();
    QThreadPool::globalInstance()->waitForDone(3000);
    if (m_mpvWidget) {
        m_mpvWidget->shutdown();
    }
}

void MainWindow::applyWindowsDarkTitleBar() {
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (hwnd) {
        const BOOL useDark = TRUE;
        // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 (Win 10 20H1+ / Win 11)
        DwmSetWindowAttribute(hwnd, 20, &useDark, sizeof(useDark));
    }
#endif
}

void MainWindow::setupMenus() {
    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("文件(&F)"));
    fileMenu->addAction(QStringLiteral("导入视频 / 音频..."), QKeySequence::Open, this, &MainWindow::onImportFiles);
    fileMenu->addAction(QStringLiteral("导入文件夹..."), this, &MainWindow::onImportFolder);
    m_recentMenu = fileMenu->addMenu(QStringLiteral("最近打开"));
    rebuildRecentMenu();
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("退出"), QKeySequence::Quit, this, &QWidget::close);

    QMenu* toolsMenu = menuBar()->addMenu(QStringLiteral("工具(&T)"));
    toolsMenu->addAction(QStringLiteral("视频转音频快捷导出..."), this, &MainWindow::onQuickVideoToAudio);
    toolsMenu->addAction(QStringLiteral("静音自动分段检测..."), this, &MainWindow::onRunSilenceDetection);
    toolsMenu->addAction(QStringLiteral("AI 语音转字幕与校对 (Whisper / Qwen)..."), this, &MainWindow::onOpenSubtitleDialog);
    toolsMenu->addAction(QStringLiteral("导入字幕到时间轴与视频预览..."), this, [this]() {
        const QString sub = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择字幕文件"), {}, subtitleFileDialogFilter());
        if (sub.isEmpty()) return;
        const auto segs = SpeechTranscriber::parseSubtitleFile(sub);
        applyWorkbenchSubtitles(segs, sub);
        statusBar()->showMessage(QStringLiteral("已加载字幕到视频播放器与时间轴：%1").arg(QFileInfo(sub).fileName()), 5000);
    });
    toolsMenu->addAction(QStringLiteral("清除当前字幕预览"), this, [this]() {
        clearWorkbenchSubtitles();
        statusBar()->showMessage(QStringLiteral("已清除时间轴与播放器字幕预览"), 4000);
    });
    toolsMenu->addSeparator();
    toolsMenu->addAction(QStringLiteral("截取当前视频帧为 PNG..."), this, &MainWindow::onCaptureFrameSnapshot);
    toolsMenu->addAction(QStringLiteral("截取当前视频帧作封面"), this, &MainWindow::onCaptureFrameToCover);
    toolsMenu->addAction(QStringLiteral("清除对比声波轨"), this, [this]() {
        m_refAssetId.clear();
        m_waveformWidget->clearReferenceWaveform();
    });

    QMenu* viewMenu = menuBar()->addMenu(QStringLiteral("视图(&V)"));
    m_actToggleLeftPanel = viewMenu->addAction(QStringLiteral("显示左侧媒体库面板"));
    m_actToggleLeftPanel->setCheckable(true);
    m_actToggleLeftPanel->setChecked(true);
    m_actToggleLeftPanel->setShortcut(QKeySequence(QStringLiteral("Ctrl+B")));
    connect(m_actToggleLeftPanel, &QAction::toggled, this, [this](bool visible) {
        if (m_leftPanel) m_leftPanel->setVisible(visible);
    });

    m_actToggleRightPanel = viewMenu->addAction(QStringLiteral("显示右侧导出设置面板"));
    m_actToggleRightPanel->setCheckable(true);
    m_actToggleRightPanel->setChecked(true);
    m_actToggleRightPanel->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    connect(m_actToggleRightPanel, &QAction::toggled, this, [this](bool visible) {
        if (m_exportPanel) m_exportPanel->setVisible(visible);
    });

    viewMenu->addSeparator();
    viewMenu->addAction(QStringLiteral("标准均衡工作区"), QKeySequence(QStringLiteral("Ctrl+1")), this, [this]() {
        applyWorkspacePreset(WorkspaceLayoutPreset::Balanced, true);
    });
    viewMenu->addAction(QStringLiteral("视频大图预览优先"), QKeySequence(QStringLiteral("Ctrl+2")), this, [this]() {
        applyWorkspacePreset(WorkspaceLayoutPreset::VideoFocus, true);
    });
    viewMenu->addAction(QStringLiteral("音频分析与波形精修"), QKeySequence(QStringLiteral("Ctrl+3")), this, [this]() {
        applyWorkspacePreset(WorkspaceLayoutPreset::AudioFocus, true);
    });
    viewMenu->addSeparator();
    viewMenu->addAction(QStringLiteral("重置默认窗口布局"), this, [this]() {
        m_userAdjustedCenterSplit = false;
        m_layoutRestored = false;
        applyWorkspacePreset(WorkspaceLayoutPreset::Balanced, true);
    });

    QMenu* settingsMenu = menuBar()->addMenu(QStringLiteral("设置(&S)"));
    settingsMenu->addAction(QStringLiteral("工作台系统设置..."), this, &MainWindow::onOpenSettingsDialog);

    QMenu* helpMenu = menuBar()->addMenu(QStringLiteral("帮助(&H)"));
    helpMenu->addAction(QStringLiteral("快捷键速查"), this, [this]() {
        QMessageBox::information(
            this,
            QStringLiteral("快捷键说明"),
            QStringLiteral(
                "Space：播放 / 暂停\n"
                "Left / Right：后退 / 前进 1 秒（配合 Shift 步进 5 秒）\n"
                ", / .：按帧后退 / 前进\n"
                "I / O：设置声波裁剪起点 / 终点\n"
                "L：开启 / 关闭选区 A-B 循环试听\n"
                "Ctrl + 滚轮：以光标为中心缩放声波\n"
                "Ctrl + 左键点击分段：选中该静音自动分段\n"
                "右键点击声波：清除当前选区"));
    });
    helpMenu->addAction(QStringLiteral("关于"), this, [this]() {
        QMessageBox::about(
            this,
            QStringLiteral("关于本地多媒体工作台"),
            QStringLiteral("本地多媒体工作台 V3.0\n技术栈：C++20 + Qt 6.8 + libmpv + FFmpeg 8.1 + Whisper.cpp\n支持实时滤镜试听、字幕联动时间轴/烧录、去静音拼合导出，以及本地 Whisper / Qwen / Ollama 多模型协同工作流。"));
    });
}

void MainWindow::rebuildRecentMenu() {
    if (!m_recentMenu) return;
    m_recentMenu->clear();
    const QStringList recents = AppSettings::instance().config().recentFiles;
    if (recents.isEmpty()) {
        QAction* empty = m_recentMenu->addAction(QStringLiteral("(无最近文件)"));
        empty->setEnabled(false);
        return;
    }
    for (const QString& path : recents) {
        QAction* act = m_recentMenu->addAction(QFileInfo(path).fileName());
        act->setToolTip(path);
        connect(act, &QAction::triggered, this, [this, path]() {
            importPaths({path});
        });
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction(QStringLiteral("清空最近打开记录"), this, [this]() {
        AppSettings::instance().clearRecentFiles();
        rebuildRecentMenu();
    });
}

void MainWindow::setupUi() {
    // 1. Top Toolbar
    auto* toolbar = addToolBar(QStringLiteral("主工具栏"));
    toolbar->setMovable(false);

    auto* btnImportFiles = new QPushButton(mm::icons::importFile(), QStringLiteral("导入视频 / 音频"), this);
    btnImportFiles->setObjectName(QStringLiteral("primaryButton"));
    btnImportFiles->setIconSize(QSize(14, 14));
    auto* btnImportDir = new QPushButton(mm::icons::folder(), QStringLiteral("导入文件夹"), this);
    btnImportDir->setIconSize(QSize(14, 14));
    toolbar->addWidget(btnImportFiles);
    toolbar->addWidget(btnImportDir);
    toolbar->addSeparator();

    m_btnTopPlay = new QPushButton(mm::icons::play(), QStringLiteral("播放"), this);
    m_btnTopPlay->setObjectName(QStringLiteral("primaryButton"));
    m_btnTopPlay->setIconSize(QSize(13, 13));
    m_btnTopPause = new QPushButton(mm::icons::pause(), QStringLiteral("暂停"), this);
    m_btnTopPause->setIconSize(QSize(13, 13));
    m_btnTopStop = new QPushButton(mm::icons::stop(), QStringLiteral("停止"), this);
    m_btnTopStop->setIconSize(QSize(13, 13));
    m_btnTopVideoToAudio = new QPushButton(mm::icons::audioWave(), QStringLiteral("视频转音频"), this);
    m_btnTopVideoToAudio->setObjectName(QStringLiteral("accentButton"));
    m_btnTopVideoToAudio->setIconSize(QSize(14, 14));
    auto* btnSubtitle = new QPushButton(mm::icons::aiSparkle(), QStringLiteral("AI 转字幕"), this);
    btnSubtitle->setIconSize(QSize(14, 14));
    auto* btnSettings = new QPushButton(mm::icons::settings(), QStringLiteral("设置"), this);
    btnSettings->setIconSize(QSize(14, 14));

    toolbar->addWidget(m_btnTopPlay);
    toolbar->addWidget(m_btnTopPause);
    toolbar->addWidget(m_btnTopStop);
    toolbar->addSeparator();
    toolbar->addWidget(m_btnTopVideoToAudio);
    toolbar->addWidget(btnSubtitle);
    toolbar->addWidget(btnSettings);
    toolbar->addSeparator();

    auto* spacer = new QWidget(this);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);

    m_lblHeaderInfo = new QLabel(QStringLiteral("未加载媒体文件"), this);
    m_lblHeaderInfo->setStyleSheet(QStringLiteral(
        "background-color: #0b0e14; border: 1px solid #242d3d; border-radius: 12px; "
        "color: #cbd5e1; font-weight: 600; font-size: 12px; padding: 4px 14px;"));
    toolbar->addWidget(m_lblHeaderInfo);

    connect(btnImportFiles, &QPushButton::clicked, this, &MainWindow::onImportFiles);
    connect(btnImportDir, &QPushButton::clicked, this, &MainWindow::onImportFolder);
    connect(btnSubtitle, &QPushButton::clicked, this, &MainWindow::onOpenSubtitleDialog);
    connect(btnSettings, &QPushButton::clicked, this, &MainWindow::onOpenSettingsDialog);

    // 2. Main Central Workspace
    auto* central = new QWidget(this);
    auto* outerLayout = new QVBoxLayout(central);
    outerLayout->setContentsMargins(6, 6, 6, 6);
    outerLayout->setSpacing(6);

    m_mainVerticalSplit = new StudioSplitter(Qt::Vertical, central);
    m_upperSplit = new StudioSplitter(Qt::Horizontal, m_mainVerticalSplit);

    m_leftPanel = new MediaQueuePanel(m_upperSplit);
    m_upperSplit->addWidget(m_leftPanel);

    // Center Stage + Spectrum + Transport
    auto* centerContainer = new QWidget(m_upperSplit);
    auto* centerLayout = new QVBoxLayout(centerContainer);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(4);

    m_centerSplit = new StudioSplitter(Qt::Vertical, centerContainer);

    m_stageStack = new QStackedWidget(m_centerSplit);
    m_mpvWidget = new MpvVideoWidget(m_stageStack);
    m_audioStage = new AudioStageWidget(m_stageStack);
    m_stageStack->addWidget(m_mpvWidget);
    m_stageStack->addWidget(m_audioStage);
    m_centerSplit->addWidget(m_stageStack);

    // Spectrum container with 4 visualization modes
    auto* specContainer = new QWidget(m_centerSplit);
    specContainer->setObjectName(QStringLiteral("specContainer"));
    specContainer->setStyleSheet(QStringLiteral(
        "#specContainer { background-color: #121620; border: 1px solid #202838; border-radius: 6px; }"));
    auto* specLayout = new QVBoxLayout(specContainer);
    specLayout->setContentsMargins(0, 0, 0, 0);
    specLayout->setSpacing(0);

    auto* specBar = new QHBoxLayout();
    specBar->setContentsMargins(10, 4, 8, 4);
    auto* lblSpec = new QLabel(QStringLiteral("实时声波分析"), specContainer);
    lblSpec->setStyleSheet(QStringLiteral("color: #7dd3fc; font-size: 11px; font-weight: 700; letter-spacing: 0.5px;"));

    auto* segFrame = new QFrame(specContainer);
    segFrame->setObjectName(QStringLiteral("segFrame"));
    auto* segLayout = new QHBoxLayout(segFrame);
    segLayout->setContentsMargins(3, 2, 3, 2);
    segLayout->setSpacing(2);

    m_btnModeBars = new QPushButton(QStringLiteral("频谱图"), segFrame);
    m_btnModeOsc = new QPushButton(QStringLiteral("示波器"), segFrame);
    m_btnModeSpec = new QPushButton(QStringLiteral("语谱瀑布"), segFrame);
    m_btnModeMeter = new QPushButton(QStringLiteral("L/R电平表"), segFrame);

    auto* modeGroup = new QButtonGroup(this);
    for (auto* b : {m_btnModeBars, m_btnModeOsc, m_btnModeSpec, m_btnModeMeter}) {
        b->setCheckable(true);
        b->setObjectName(QStringLiteral("segButton"));
        modeGroup->addButton(b);
        segLayout->addWidget(b);
    }
    m_btnModeBars->setChecked(true);

    specBar->addWidget(lblSpec);
    specBar->addStretch(1);
    specBar->addWidget(segFrame);
    specLayout->addLayout(specBar);

    m_spectrumWidget = new SpectrumWidget(&m_pcmProvider, specContainer);
    m_spectrumWidget->setTimeProvider([this]() {
        return m_mpvWidget ? m_mpvWidget->currentSmoothTimeSec() : 0.0;
    });
    specLayout->addWidget(m_spectrumWidget, 1);

    m_centerSplit->addWidget(specContainer);
    m_centerSplit->setStretchFactor(0, 4);
    m_centerSplit->setStretchFactor(1, 1);
    centerLayout->addWidget(m_centerSplit, 1);

    // Transport Controls Bar
    auto* transportWidget = new QWidget(centerContainer);
    transportWidget->setObjectName(QStringLiteral("transportBar"));
    transportWidget->setStyleSheet(
        QStringLiteral("#transportBar { background-color: #141923; border: 1px solid #222b3b; border-radius: 8px; }"));
    auto* transportOuter = new QVBoxLayout(transportWidget);
    transportOuter->setContentsMargins(10, 7, 10, 8);
    transportOuter->setSpacing(6);

    auto* rowSeek = new QHBoxLayout();
    rowSeek->setSpacing(10);

    m_lblSeekCur = new QLabel(QStringLiteral("00:00"), transportWidget);
    m_lblSeekCur->setStyleSheet(QStringLiteral("font-family: Consolas, monospace; color: #cbd5e1; font-size: 12px;"));
    m_lblSeekCur->setMinimumWidth(48);

    m_sliderSeek = new SeekSlider(transportWidget);
    m_sliderSeek->setRange(0, kSeekSliderMax);
    m_sliderSeek->setValue(0);
    m_sliderSeek->setEnabled(false);
    m_sliderSeek->setToolTip(QStringLiteral("拖动或点击播放轴跳转到任意位置"));

    m_lblSeekTotal = new QLabel(QStringLiteral("00:00"), transportWidget);
    m_lblSeekTotal->setStyleSheet(QStringLiteral("font-family: Consolas, monospace; color: #64748b; font-size: 12px;"));
    m_lblSeekTotal->setMinimumWidth(48);
    m_lblSeekTotal->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    rowSeek->addWidget(m_lblSeekCur);
    rowSeek->addWidget(m_sliderSeek, 1);
    rowSeek->addWidget(m_lblSeekTotal);
    transportOuter->addLayout(rowSeek);

    auto* rowPrimary = new QHBoxLayout();
    rowPrimary->setSpacing(6);

    m_btnBack5 = new QPushButton(mm::icons::skipBack(), QStringLiteral("5s"), transportWidget);
    m_btnBack5->setIconSize(QSize(13, 13));
    m_btnPlay = new QPushButton(mm::icons::play(), QStringLiteral("播放"), transportWidget);
    m_btnPlay->setObjectName(QStringLiteral("primaryButton"));
    m_btnPlay->setIconSize(QSize(13, 13));
    m_btnPlay->setMinimumWidth(78);

    m_btnPause = new QPushButton(mm::icons::pause(), QStringLiteral("暂停"), transportWidget);
    m_btnPause->setIconSize(QSize(13, 13));
    m_btnPause->setMinimumWidth(74);

    m_btnStop = new QPushButton(mm::icons::stop(), QStringLiteral("停止"), transportWidget);
    m_btnStop->setIconSize(QSize(13, 13));
    m_btnStop->setMinimumWidth(74);

    m_btnFwd5 = new QPushButton(mm::icons::skipFwd(), QStringLiteral("5s"), transportWidget);
    m_btnFwd5->setIconSize(QSize(13, 13));

    m_lblTimeCode = new QLabel(QStringLiteral("00:00:00.000 / 00:00:00.000"), transportWidget);
    m_lblTimeCode->setStyleSheet(QStringLiteral(
        "background-color: #090c11; border: 1px solid #1e2738; border-radius: 5px; "
        "font-family: Consolas, monospace; color: #38bdf8; font-weight: 700; font-size: 12px; padding: 4px 10px;"));

    rowPrimary->addWidget(m_btnBack5);
    rowPrimary->addWidget(m_btnPlay);
    rowPrimary->addWidget(m_btnPause);
    rowPrimary->addWidget(m_btnStop);
    rowPrimary->addWidget(m_btnFwd5);
    rowPrimary->addStretch(1);
    rowPrimary->addWidget(m_lblTimeCode);

    auto* rowSecondary = new QHBoxLayout();
    rowSecondary->setSpacing(8);

    m_comboSpeed = new QComboBox(transportWidget);
    m_comboSpeed->addItem(QStringLiteral("0.5x"), 0.5);
    m_comboSpeed->addItem(QStringLiteral("0.75x"), 0.75);
    m_comboSpeed->addItem(QStringLiteral("1.0x"), 1.0);
    m_comboSpeed->addItem(QStringLiteral("1.25x"), 1.25);
    m_comboSpeed->addItem(QStringLiteral("1.5x"), 1.5);
    m_comboSpeed->addItem(QStringLiteral("2.0x"), 2.0);
    m_comboSpeed->setCurrentIndex(2);

    m_btnLoopRegion = new QPushButton(mm::icons::loopRegion(), QStringLiteral("选区循环 (L)"), transportWidget);
    m_btnLoopRegion->setObjectName(QStringLiteral("loopButton"));
    m_btnLoopRegion->setIconSize(QSize(13, 13));
    m_btnLoopRegion->setCheckable(true);

    m_btnMute = new QPushButton(mm::icons::volume(), QStringLiteral("音量"), transportWidget);
    m_btnMute->setObjectName(QStringLiteral("muteButton"));
    m_btnMute->setIconSize(QSize(13, 13));
    m_btnMute->setCheckable(true);
    m_sliderVolume = new QSlider(Qt::Horizontal, transportWidget);
    m_sliderVolume->setRange(0, 100);
    m_sliderVolume->setValue(100);
    m_sliderVolume->setFixedWidth(100);

    rowSecondary->addWidget(new QLabel(QStringLiteral("倍速:"), transportWidget));
    rowSecondary->addWidget(m_comboSpeed);
    rowSecondary->addWidget(m_btnLoopRegion);
    rowSecondary->addStretch(1);
    rowSecondary->addWidget(m_btnMute);
    rowSecondary->addWidget(m_sliderVolume);

    transportOuter->addLayout(rowPrimary);
    transportOuter->addLayout(rowSecondary);

    centerLayout->addWidget(transportWidget);
    m_upperSplit->addWidget(centerContainer);

    m_exportPanel = new ExportPanel(m_upperSplit);
    m_upperSplit->addWidget(m_exportPanel);

    m_upperSplit->setStretchFactor(0, 0);
    m_upperSplit->setStretchFactor(1, 1);
    m_upperSplit->setStretchFactor(2, 0);
    m_upperSplit->setSizes({270, 680, 340});

    m_mainVerticalSplit->addWidget(m_upperSplit);

    // Bottom Full-Width Waveform Timeline Section
    auto* waveContainer = new QWidget(m_mainVerticalSplit);
    waveContainer->setObjectName(QStringLiteral("waveContainer"));
    waveContainer->setStyleSheet(QStringLiteral(
        "#waveContainer { background-color: #121620; border: 1px solid #202838; border-radius: 6px; }"));
    auto* waveLayout = new QVBoxLayout(waveContainer);
    waveLayout->setContentsMargins(0, 0, 0, 0);
    waveLayout->setSpacing(0);

    auto makeTimelineDivider = [waveContainer]() {
        auto* sep = new QFrame(waveContainer);
        sep->setFrameShape(QFrame::VLine);
        sep->setFixedHeight(18);
        sep->setStyleSheet(QStringLiteral("color: #283244;"));
        return sep;
    };

    // Status + Global History + Preview + Zoom Header Strip
    auto* waveToolbarTop = new QHBoxLayout();
    waveToolbarTop->setContentsMargins(10, 5, 8, 2);
    waveToolbarTop->setSpacing(4);
    m_lblTimelineSelection = new QLabel(
        QStringLiteral("多轨时间轴：框选后「切分选区(X)」或红线处「分割(S)」拆段，再合并、裁剪或删段"),
        waveContainer);
    m_lblTimelineSelection->setMinimumWidth(160);
    m_lblTimelineSelection->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px; font-weight: 500;"));

    m_btnTimelineUndo = new QPushButton(QStringLiteral("撤销"), waveContainer);
    m_btnTimelineUndo->setEnabled(false);
    m_btnTimelineUndo->setToolTip(QStringLiteral("撤销时间轴剪辑 (Ctrl+Z)"));
    m_btnTimelineRedo = new QPushButton(QStringLiteral("重做"), waveContainer);
    m_btnTimelineRedo->setEnabled(false);
    m_btnTimelineRedo->setToolTip(QStringLiteral("重做时间轴剪辑 (Ctrl+Y)"));
    m_btnTimelinePreview = new QPushButton(QStringLiteral("跳删试听"), waveContainer);
    m_btnTimelinePreview->setCheckable(true);
    m_btnTimelinePreview->setToolTip(QStringLiteral("开启后按时间轴保留片段顺序自动跳过已删区间及静音片段连续试听"));
    m_btnTimelineSyncSub = new QPushButton(QStringLiteral("字幕联动"), waveContainer);
    m_btnTimelineSyncSub->setCheckable(true);
    m_btnTimelineSyncSub->setChecked(true);
    m_btnTimelineSyncSub->setToolTip(QStringLiteral("合并或导出剪辑片段时自动同步重算并生成对应 .srt 字幕"));

    auto* btnZoomOut = new QPushButton(QStringLiteral("-"), waveContainer);
    btnZoomOut->setFixedWidth(26);
    btnZoomOut->setStyleSheet(QStringLiteral("padding: 3px 4px;"));
    btnZoomOut->setToolTip(QStringLiteral("缩小时间轴（显示更长时间范围）"));

    m_sliderZoom = new QSlider(Qt::Horizontal, waveContainer);
    m_sliderZoom->setRange(0, 1000);
    m_sliderZoom->setValue(0);
    m_sliderZoom->setFixedWidth(84);
    m_sliderZoom->setToolTip(QStringLiteral("拖动连续缩放时间轴（对数刻度：自适应几秒微调到数小时超长文件）"));

    auto* btnZoomIn = new QPushButton(QStringLiteral("+"), waveContainer);
    btnZoomIn->setFixedWidth(26);
    btnZoomIn->setStyleSheet(QStringLiteral("padding: 3px 4px;"));
    btnZoomIn->setToolTip(QStringLiteral("放大时间轴（最低可精确到 0.25 秒视窗）"));

    m_lblZoom = new QLabel(QStringLiteral("1.0x · 全片"), waveContainer);
    m_lblZoom->setMinimumWidth(86);
    m_lblZoom->setAlignment(Qt::AlignCenter);
    m_lblZoom->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px; font-family: Consolas, monospace;"));

    auto* btnZoomFitSel = new QPushButton(QStringLiteral("聚焦"), waveContainer);
    btnZoomFitSel->setFixedWidth(40);
    btnZoomFitSel->setStyleSheet(QStringLiteral("padding: 3px 5px;"));
    btnZoomFitSel->setToolTip(QStringLiteral("放大到当前选区或选中分段范围 (F)"));

    auto* btnZoomReset = new QPushButton(QStringLiteral("全览"), waveContainer);
    btnZoomReset->setFixedWidth(40);
    btnZoomReset->setStyleSheet(QStringLiteral("padding: 3px 5px;"));
    btnZoomReset->setToolTip(QStringLiteral("恢复显示整段音频/视频时间轴 (1x)"));

    waveToolbarTop->addWidget(m_lblTimelineSelection, 1);
    waveToolbarTop->addWidget(m_btnTimelineUndo);
    waveToolbarTop->addWidget(m_btnTimelineRedo);
    waveToolbarTop->addWidget(makeTimelineDivider());
    waveToolbarTop->addWidget(m_btnTimelinePreview);
    waveToolbarTop->addWidget(m_btnTimelineSyncSub);
    waveToolbarTop->addWidget(makeTimelineDivider());
    waveToolbarTop->addWidget(btnZoomOut);
    waveToolbarTop->addWidget(m_sliderZoom);
    waveToolbarTop->addWidget(btnZoomIn);
    waveToolbarTop->addWidget(m_lblZoom);
    waveToolbarTop->addWidget(btnZoomFitSel);
    waveToolbarTop->addWidget(btnZoomReset);
    waveLayout->addLayout(waveToolbarTop);

    // Grouped NLE Action Bar: Selection & Split | Trim & Delete | Merge | Part Tools | Export
    auto* waveToolbarSub = new QHBoxLayout();
    waveToolbarSub->setContentsMargins(10, 1, 8, 5);
    waveToolbarSub->setSpacing(4);

    auto* btnSetIn = new QPushButton(QStringLiteral("起点(I)"), waveContainer);
    auto* btnSetOut = new QPushButton(QStringLiteral("终点(O)"), waveContainer);
    m_btnTimelineSplit = new QPushButton(QStringLiteral("分割(S)"), waveContainer);
    m_btnTimelineSplit->setToolTip(QStringLiteral("在当前播放红线处一分为二 (快捷键 S)；两次分割再删中间即可切出前后两段"));
    m_btnTimelineSliceSel = new QPushButton(QStringLiteral("切分选区(X)"), waveContainer);
    m_btnTimelineSliceSel->setToolTip(QStringLiteral("按橙色选区起止点一次性切开为多段（不删除内容，快捷键 X）"));

    m_btnTimelineCrop = new QPushButton(QStringLiteral("裁剪保留(C)"), waveContainer);
    m_btnTimelineCrop->setToolTip(QStringLiteral("保留当前选区（多段模式下仅裁剪选区所在片段，其余片段保持不变；快捷键 C）"));
    m_btnTimelineTrimLeft = new QPushButton(QStringLiteral("裁头["), waveContainer);
    m_btnTimelineTrimLeft->setEnabled(false);
    m_btnTimelineTrimLeft->setToolTip(QStringLiteral("将当前选中片段的起点裁剪缩进到播放红线处 (快捷键 [)"));
    m_btnTimelineTrimRight = new QPushButton(QStringLiteral("裁尾]"), waveContainer);
    m_btnTimelineTrimRight->setEnabled(false);
    m_btnTimelineTrimRight->setToolTip(QStringLiteral("将当前选中片段的终点裁剪缩进到播放红线处 (快捷键 ])"));
    m_btnTimelineDelete = new QPushButton(QStringLiteral("删除(Del)"), waveContainer);
    m_btnTimelineDelete->setToolTip(QStringLiteral("删除橙色选区或当前选中的分段（如删除两次分割之间的中间段，快捷键 Del）"));

    m_btnTimelineMerge = new QToolButton(waveContainer);
    m_btnTimelineMerge->setText(QStringLiteral("合并分段"));
    m_btnTimelineMerge->setPopupMode(QToolButton::MenuButtonPopup);
    m_btnTimelineMerge->setToolTip(QStringLiteral("智能合并：紧邻分段直接消缝合二为一；有删除间隔时合并成整段并重载继续编辑 (Ctrl+M)"));
    auto* mergeMenu = new QMenu(m_btnTimelineMerge);
    m_actMergeNext = mergeMenu->addAction(QStringLiteral("与下一段消融切缝合并 (J)"));
    m_actMergeAllAdjacent = mergeMenu->addAction(QStringLiteral("合并全部连续相邻切缝"));
    mergeMenu->addSeparator();
    m_actMergeRenderReload = mergeMenu->addAction(QStringLiteral("合并保留片段并载入工作台继续剪辑 (Ctrl+M)"));
    m_actMergeExport = mergeMenu->addAction(QStringLiteral("合并保留片段并直接导出成品..."));
    m_btnTimelineMerge->setMenu(mergeMenu);

    m_btnTimelineClipOps = new QToolButton(waveContainer);
    m_btnTimelineClipOps->setText(QStringLiteral("片段操作"));
    m_btnTimelineClipOps->setPopupMode(QToolButton::InstantPopup);
    m_btnTimelineClipOps->setToolTip(QStringLiteral("对当前选中片段执行复制、段静音、排序调整与单独导出"));
    auto* clipOpsMenu = new QMenu(m_btnTimelineClipOps);
    m_actSegDup = clipOpsMenu->addAction(QStringLiteral("复制当前片段 (D)"));
    m_actSegMute = clipOpsMenu->addAction(QStringLiteral("段静音 / 取消静音 (M)"));
    clipOpsMenu->addSeparator();
    m_actSegMoveUp = clipOpsMenu->addAction(QStringLiteral("提前播放排序 (↑ 上移)"));
    m_actSegMoveDown = clipOpsMenu->addAction(QStringLiteral("延后播放排序 (↓ 下移)"));
    clipOpsMenu->addSeparator();
    m_actSegExportOne = clipOpsMenu->addAction(QStringLiteral("单独导出当前选中片段..."));
    m_btnTimelineClipOps->setMenu(clipOpsMenu);

    m_btnTimelineTools = new QToolButton(waveContainer);
    m_btnTimelineTools->setText(QStringLiteral("时间轴工具"));
    m_btnTimelineTools->setPopupMode(QToolButton::InstantPopup);
    m_btnTimelineTools->setToolTip(QStringLiteral("静音自动分段、初始化整轨、全局裁剪与过零点吸附设置"));
    auto* toolsMenu = new QMenu(m_btnTimelineTools);
    auto* actSilenceDetect = toolsMenu->addAction(QStringLiteral("自动静音分段检测..."));
    auto* actInitBaseline = toolsMenu->addAction(QStringLiteral("初始化完整时间轴为单一段落 [0 → 结尾]"));
    auto* actCropGlobal = toolsMenu->addAction(QStringLiteral("全局仅留橙色选区 (舍弃其余各段)"));
    auto* actClearAll = toolsMenu->addAction(QStringLiteral("清空全部时间轴分段"));
    toolsMenu->addSeparator();
    m_actZeroSnapToggle = toolsMenu->addAction(QStringLiteral("裁剪边界自动吸附过零点 (防爆音)"));
    m_actZeroSnapToggle->setCheckable(true);
    m_btnTimelineTools->setMenu(toolsMenu);

    m_btnTimelineQuickConcat = new QPushButton(QStringLiteral("拼合导出"), waveContainer);
    m_btnTimelineQuickConcat->setObjectName(QStringLiteral("accentButton"));
    m_btnTimelineQuickConcat->setToolTip(QStringLiteral("将当前时间轴保留分段按顺序无缝拼合并加入导出队列"));

    waveToolbarSub->addWidget(btnSetIn);
    waveToolbarSub->addWidget(btnSetOut);
    waveToolbarSub->addWidget(m_btnTimelineSplit);
    waveToolbarSub->addWidget(m_btnTimelineSliceSel);
    waveToolbarSub->addWidget(makeTimelineDivider());
    waveToolbarSub->addWidget(m_btnTimelineCrop);
    waveToolbarSub->addWidget(m_btnTimelineTrimLeft);
    waveToolbarSub->addWidget(m_btnTimelineTrimRight);
    waveToolbarSub->addWidget(m_btnTimelineDelete);
    waveToolbarSub->addWidget(makeTimelineDivider());
    waveToolbarSub->addWidget(m_btnTimelineMerge);
    waveToolbarSub->addWidget(m_btnTimelineClipOps);
    waveToolbarSub->addWidget(m_btnTimelineTools);
    waveToolbarSub->addStretch(1);
    waveToolbarSub->addWidget(m_btnTimelineQuickConcat);
    waveLayout->addLayout(waveToolbarSub);

    m_waveformWidget = new WaveformWidget(waveContainer);
    waveLayout->addWidget(m_waveformWidget, 1);

    m_mainVerticalSplit->addWidget(waveContainer);
    m_mainVerticalSplit->setStretchFactor(0, 3);
    m_mainVerticalSplit->setStretchFactor(1, 1);
    m_mainVerticalSplit->setSizes({500, 215});

    connect(m_centerSplit, &QSplitter::splitterMoved, this, [this](int, int) {
        m_userAdjustedCenterSplit = true;
    });
    connect(m_centerSplit, &StudioSplitter::handleDoubleClicked, this, [this]() {
        m_userAdjustedCenterSplit = false;
        const int totalH = std::max(240, m_centerSplit->height());
        if (m_activeAsset && m_activeAsset->kind == MediaKind::Audio) {
            m_centerSplit->setSizes({totalH / 2, totalH / 2});
        } else {
            m_centerSplit->setSizes({static_cast<int>(totalH * 0.72), static_cast<int>(totalH * 0.28)});
        }
    });
    connect(m_upperSplit, &StudioSplitter::handleDoubleClicked, this, [this]() {
        const int totalW = std::max(800, m_upperSplit->width());
        const int leftW = 270;
        const int rightW = 340;
        m_upperSplit->setSizes({leftW, std::max(300, totalW - leftW - rightW), rightW});
    });
    connect(m_mainVerticalSplit, &StudioSplitter::handleDoubleClicked, this, [this]() {
        const int totalH = std::max(400, m_mainVerticalSplit->height());
        m_mainVerticalSplit->setSizes({static_cast<int>(totalH * 0.74), static_cast<int>(totalH * 0.26)});
    });

    outerLayout->addWidget(m_mainVerticalSplit);
    setCentralWidget(central);

    // Transport wiring
    auto triggerPlay = [this]() {
        if (!m_activeAsset.has_value()) return;
        m_mpvWidget->play();
    };
    auto triggerPause = [this]() {
        if (!m_activeAsset.has_value()) return;
        m_mpvWidget->pause();
    };
    auto triggerStop = [this]() {
        if (!m_activeAsset.has_value()) return;
        m_mpvWidget->stopPlayback();
        m_positionSec = 0.0;
        m_waveformWidget->setPlayheadSec(0.0);
        m_pcmProvider.updatePlayhead(0.0);
        updateTransportLabels();
    };

    connect(m_btnBack5, &QPushButton::clicked, this, [this]() {
        m_mpvWidget->seekRelative(-static_cast<double>(m_seekStepSec));
    });
    connect(m_btnFwd5, &QPushButton::clicked, this, [this]() {
        m_mpvWidget->seekRelative(static_cast<double>(m_seekStepSec));
    });
    connect(m_btnPlay, &QPushButton::clicked, this, triggerPlay);
    connect(m_btnPause, &QPushButton::clicked, this, triggerPause);
    connect(m_btnStop, &QPushButton::clicked, this, triggerStop);
    connect(m_btnTopPlay, &QPushButton::clicked, this, triggerPlay);
    connect(m_btnTopPause, &QPushButton::clicked, this, triggerPause);
    connect(m_btnTopStop, &QPushButton::clicked, this, triggerStop);
    connect(m_btnTopVideoToAudio, &QPushButton::clicked, this, &MainWindow::onQuickVideoToAudio);

    // Seek Slider scrubbing
    m_seekThrottleTimer.start();
    connect(m_sliderSeek, &QSlider::sliderPressed, this, [this]() {
        m_isScrubbingSeek = true;
    });
    connect(m_sliderSeek, &QSlider::sliderMoved, this, [this](int val) {
        if (m_durationSec <= 0.0) return;
        const double targetSec = (static_cast<double>(val) / static_cast<double>(kSeekSliderMax)) * m_durationSec;
        m_positionSec = targetSec;
        m_waveformWidget->setPlayheadSec(targetSec);
        m_lblTimeCode->setText(QStringLiteral("%1 / %2")
                                   .arg(formatTimeMs(targetSec), formatTimeMs(m_durationSec)));
        m_lblSeekCur->setText(formatTimeShort(targetSec));
        if (m_seekThrottleTimer.elapsed() >= 35) {
            m_seekThrottleTimer.restart();
            m_mpvWidget->seekAbsolute(targetSec);
            m_pcmProvider.updatePlayhead(targetSec);
        }
    });
    connect(m_sliderSeek, &QSlider::sliderReleased, this, [this]() {
        m_isScrubbingSeek = false;
        if (m_durationSec > 0.0) {
            const double targetSec =
                (static_cast<double>(m_sliderSeek->value()) / static_cast<double>(kSeekSliderMax)) * m_durationSec;
            m_mpvWidget->seekAbsolute(targetSec);
            m_positionSec = targetSec;
            m_waveformWidget->setPlayheadSec(targetSec);
            m_pcmProvider.updatePlayhead(targetSec);
            updateTransportLabels();
        }
    });

    connect(m_comboSpeed, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx >= 0) {
            m_mpvWidget->setPlaybackRate(m_comboSpeed->currentData().toDouble());
        }
    });
    connect(m_btnLoopRegion, &QPushButton::toggled, this, &MainWindow::onToggleLoop);
    connect(m_btnMute, &QPushButton::toggled, this, [this](bool muted) {
        m_muted = muted;
        m_mpvWidget->setMuted(muted);
        m_btnMute->setText(muted ? QStringLiteral("静音") : QStringLiteral("音量"));
    });
    connect(m_sliderVolume, &QSlider::valueChanged, this, [this](int val) {
        m_mpvWidget->setVolume(val);
    });

    // Spectrum mode toggles
    connect(m_btnModeBars, &QPushButton::clicked, this, [this]() {
        m_spectrumWidget->setMode(VisualizerMode::SpectrumBars);
    });
    connect(m_btnModeOsc, &QPushButton::clicked, this, [this]() {
        m_spectrumWidget->setMode(VisualizerMode::Oscilloscope);
    });
    connect(m_btnModeSpec, &QPushButton::clicked, this, [this]() {
        m_spectrumWidget->setMode(VisualizerMode::Spectrogram);
    });
    connect(m_btnModeMeter, &QPushButton::clicked, this, [this]() {
        m_spectrumWidget->setMode(VisualizerMode::StereoMeter);
    });

    // Waveform zoom & mark buttons
    connect(btnZoomIn, &QPushButton::clicked, m_waveformWidget, &WaveformWidget::zoomIn);
    connect(btnZoomOut, &QPushButton::clicked, m_waveformWidget, &WaveformWidget::zoomOut);
    connect(btnZoomReset, &QPushButton::clicked, m_waveformWidget, &WaveformWidget::resetZoom);
    connect(btnZoomFitSel, &QPushButton::clicked, this, [this]() {
        const ClipRegion clip = m_waveformWidget->clipRegion();
        if (clip.enabled && clip.endSec > clip.startSec + 0.05) {
            m_waveformWidget->zoomToRange(clip.startSec, clip.endSec);
            return;
        }
        const QString selId = m_waveformWidget->selectedMarkerId();
        for (const auto& seg : m_waveformWidget->segmentMarkers()) {
            if (seg.id == selId && seg.endSec > seg.startSec + 0.05) {
                m_waveformWidget->zoomToRange(seg.startSec, seg.endSec);
                return;
            }
        }
        m_waveformWidget->zoomToRange(std::max(0.0, m_positionSec - 3.0),
                                      std::min(std::max(0.5, m_durationSec), m_positionSec + 3.0));
    });
    connect(m_sliderZoom, &QSlider::valueChanged, this, [this](int val) {
        const double maxZ = std::max(1.0, m_waveformWidget->maxZoomFactor());
        const double ratio = std::clamp(static_cast<double>(val) / 1000.0, 0.0, 1.0);
        const double targetZoom = (val <= 0) ? 1.0 : std::pow(maxZ, ratio);
        m_waveformWidget->setZoomFactor(targetZoom);
    });
    connect(m_btnTimelineSliceSel, &QPushButton::clicked, this, &MainWindow::onTimelineSplitSelection);
    connect(m_btnTimelineSplit, &QPushButton::clicked, this, [this]() {
        onTimelineSplitAt(m_positionSec);
    });
    connect(m_btnTimelineCrop, &QPushButton::clicked, this, &MainWindow::onTimelineCropSelection);
    connect(m_btnTimelineDelete, &QPushButton::clicked, this, &MainWindow::onTimelineDeleteSelection);
    connect(m_btnTimelineTrimLeft, &QPushButton::clicked, this, [this]() {
        onTimelineTrimSegmentEdge(m_waveformWidget->selectedMarkerId(), true, m_positionSec);
    });
    connect(m_btnTimelineTrimRight, &QPushButton::clicked, this, [this]() {
        onTimelineTrimSegmentEdge(m_waveformWidget->selectedMarkerId(), false, m_positionSec);
    });

    connect(m_btnTimelineMerge, &QToolButton::clicked, this, &MainWindow::onSmartMergeTimeline);
    connect(m_actMergeNext, &QAction::triggered, this, [this]() {
        onMergeSegmentWithNext(m_waveformWidget->selectedMarkerId());
    });
    connect(m_actMergeAllAdjacent, &QAction::triggered, this, &MainWindow::onMergeAllAdjacentSegments);
    connect(m_actMergeRenderReload, &QAction::triggered, this, &MainWindow::onRenderMergeAndReload);
    connect(m_actMergeExport, &QAction::triggered, this, [this]() {
        if (!m_activeAsset) return;
        const ExportMode targetMode = (m_activeAsset->kind == MediaKind::Video)
                                          ? ExportMode::ConcatKeepVideo
                                          : ExportMode::ConcatKeepAudio;
        m_exportPanel->setExportMode(targetMode);
        onExportCurrentRequested();
    });

    connect(m_actSegDup, &QAction::triggered, this, [this]() {
        onTimelineDuplicateSegment(m_waveformWidget->selectedMarkerId());
    });
    connect(m_actSegMute, &QAction::triggered, this, [this]() {
        onTimelineToggleMuteSegment(m_waveformWidget->selectedMarkerId());
    });
    connect(m_actSegMoveUp, &QAction::triggered, this, [this]() {
        onTimelineMoveSegment(m_waveformWidget->selectedMarkerId(), -1);
    });
    connect(m_actSegMoveDown, &QAction::triggered, this, [this]() {
        onTimelineMoveSegment(m_waveformWidget->selectedMarkerId(), +1);
    });
    connect(m_actSegExportOne, &QAction::triggered, this, [this]() {
        onExportSingleSegment(m_waveformWidget->selectedMarkerId());
    });

    connect(actSilenceDetect, &QAction::triggered, this, &MainWindow::onRunSilenceDetection);
    connect(actInitBaseline, &QAction::triggered, this, &MainWindow::onTimelineInitializeBaseline);
    connect(actCropGlobal, &QAction::triggered, this, &MainWindow::onTimelineCropGlobalSelection);
    connect(actClearAll, &QAction::triggered, this, &MainWindow::onTimelineReset);
    connect(m_actZeroSnapToggle, &QAction::toggled, this, [this](bool checked) {
        AppConfig cfg = AppSettings::instance().config();
        if (cfg.zeroCrossingSnap != checked) {
            cfg.zeroCrossingSnap = checked;
            AppSettings::instance().updateConfig(cfg);
        }
        m_waveformWidget->setZeroCrossingSnap(checked);
        statusBar()->showMessage(
            checked ? QStringLiteral("已开启过零点自动吸附边界（防止剪辑爆音）")
                    : QStringLiteral("已关闭过零点自动吸附"),
            3000);
    });

    connect(m_btnTimelineUndo, &QPushButton::clicked, this, &MainWindow::onTimelineUndo);
    connect(m_btnTimelineRedo, &QPushButton::clicked, this, &MainWindow::onTimelineRedo);
    connect(m_btnTimelinePreview, &QPushButton::toggled, this, [this](bool enabled) {
        if (!enabled) {
            m_mpvWidget->setMuted(m_muted);
            statusBar()->showMessage(QStringLiteral("已关闭跳删连播预览"), 3000);
            return;
        }
        const auto& segs = m_waveformWidget->segmentMarkers();
        if (segs.empty()) {
            statusBar()->showMessage(QStringLiteral("当前尚无分段，开启后可先切分/静音分段即可跳删连播"), 4000);
            return;
        }
        m_auditionSegIndex = 0;
        m_auditionSeekGuard.restart();
        m_mpvWidget->setMuted(m_muted || segs.front().muted);
        m_mpvWidget->seekAbsolute(segs.front().startSec);
        statusBar()->showMessage(QStringLiteral("已开启时间轴跳删连播预览：播放时将按保留分段顺序跳过已删区间及静音段"), 5000);
    });
    connect(m_btnTimelineQuickConcat, &QPushButton::clicked, this, [this]() {
        if (!m_activeAsset) return;
        const ExportMode targetMode = (m_activeAsset->kind == MediaKind::Video)
                                          ? ExportMode::ConcatKeepVideo
                                          : ExportMode::ConcatKeepAudio;
        m_exportPanel->setExportMode(targetMode);
        onExportCurrentRequested();
    });
    connect(btnSetIn, &QPushButton::clicked, this, [this]() {
        if (!m_activeAsset.has_value() || !m_activeAsset->hasAudio) return;
        ClipRegion clip = m_waveformWidget->clipRegion();
        clip.enabled = true;
        clip.startSec = m_positionSec;
        if (clip.endSec <= clip.startSec) {
            clip.endSec = m_activeAsset->durationSec;
        }
        m_waveformWidget->setClipRegion(clip);
        onClipRegionChanged(clip);
    });
    connect(btnSetOut, &QPushButton::clicked, this, [this]() {
        if (!m_activeAsset.has_value() || !m_activeAsset->hasAudio) return;
        ClipRegion clip = m_waveformWidget->clipRegion();
        clip.enabled = true;
        clip.endSec = std::max(m_positionSec, clip.startSec + 0.05);
        m_waveformWidget->setClipRegion(clip);
        onClipRegionChanged(clip);
    });
}

void MainWindow::setupShortcuts() {
    auto addKey = [this](const QKeySequence& seq, auto&& fn) {
        auto* sc = new QShortcut(seq, this);
        connect(sc, &QShortcut::activated, this, std::forward<decltype(fn)>(fn));
    };

    addKey(QKeySequence(Qt::Key_Space), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        m_mpvWidget->togglePlayPause();
    });
    addKey(QKeySequence(Qt::Key_Left), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        m_mpvWidget->seekRelative(-1.0);
    });
    addKey(QKeySequence(Qt::Key_Right), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        m_mpvWidget->seekRelative(1.0);
    });
    addKey(QKeySequence(Qt::SHIFT | Qt::Key_Left), [this]() {
        m_mpvWidget->seekRelative(-static_cast<double>(m_seekStepSec));
    });
    addKey(QKeySequence(Qt::SHIFT | Qt::Key_Right), [this]() {
        m_mpvWidget->seekRelative(static_cast<double>(m_seekStepSec));
    });
    addKey(QKeySequence(Qt::Key_Comma), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        m_mpvWidget->stepFrame(false);
    });
    addKey(QKeySequence(Qt::Key_Period), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        m_mpvWidget->stepFrame(true);
    });
    addKey(QKeySequence(Qt::Key_I), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        if (!m_activeAsset.has_value() || !m_activeAsset->hasAudio) return;
        ClipRegion clip = m_waveformWidget->clipRegion();
        clip.enabled = true;
        clip.startSec = m_positionSec;
        if (clip.endSec <= clip.startSec) clip.endSec = m_activeAsset->durationSec;
        m_waveformWidget->setClipRegion(clip);
        onClipRegionChanged(clip);
    });
    addKey(QKeySequence(Qt::Key_O), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        if (!m_activeAsset.has_value() || !m_activeAsset->hasAudio) return;
        ClipRegion clip = m_waveformWidget->clipRegion();
        clip.enabled = true;
        clip.endSec = std::max(m_positionSec, clip.startSec + 0.05);
        m_waveformWidget->setClipRegion(clip);
        onClipRegionChanged(clip);
    });
    addKey(QKeySequence(Qt::Key_L), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        m_btnLoopRegion->toggle();
    });
    addKey(QKeySequence(Qt::Key_S), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineSplitAt(m_positionSec);
    });
    addKey(QKeySequence(Qt::Key_X), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineSplitSelection();
    });
    addKey(QKeySequence(Qt::Key_C), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineCropSelection();
    });
    addKey(QKeySequence(Qt::Key_Delete), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineDeleteSelection();
    });
    addKey(QKeySequence(Qt::Key_D), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineDuplicateSegment(m_waveformWidget->selectedMarkerId());
    });
    addKey(QKeySequence(Qt::Key_M), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineToggleMuteSegment(m_waveformWidget->selectedMarkerId());
    });
    addKey(QKeySequence(Qt::Key_BracketLeft), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineTrimSegmentEdge(m_waveformWidget->selectedMarkerId(), true, m_positionSec);
    });
    addKey(QKeySequence(Qt::Key_BracketRight), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineTrimSegmentEdge(m_waveformWidget->selectedMarkerId(), false, m_positionSec);
    });
    addKey(QKeySequence(Qt::Key_J), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onMergeSegmentWithNext(m_waveformWidget->selectedMarkerId());
    });
    addKey(QKeySequence(Qt::CTRL | Qt::Key_M), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onRenderMergeAndReload();
    });
    addKey(QKeySequence(Qt::CTRL | Qt::Key_Z), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineUndo();
    });
    addKey(QKeySequence(Qt::CTRL | Qt::Key_Y), [this]() {
        if (qobject_cast<QLineEdit*>(focusWidget())) return;
        onTimelineRedo();
    });
}

void MainWindow::connectSignals() {
    // Player -> UI & Visualizers
    connect(m_mpvWidget, &MpvVideoWidget::positionChanged, this, [this](double sec) {
        m_positionSec = sec;
        m_waveformWidget->setPlayheadSec(sec);
        m_pcmProvider.updatePlayhead(sec);
        updateTransportLabels();

        if (!m_isPaused && m_btnTimelinePreview && m_btnTimelinePreview->isChecked()) {
            const auto& segs = m_waveformWidget->segmentMarkers();
            if (!segs.empty() && (!m_auditionSeekGuard.isValid() || m_auditionSeekGuard.elapsed() >= 180)) {
                const int n = static_cast<int>(segs.size());
                if (m_auditionSegIndex < 0 || m_auditionSegIndex >= n) {
                    m_auditionSegIndex = 0;
                }
                const auto& curSeg = segs[static_cast<std::size_t>(m_auditionSegIndex)];
                m_mpvWidget->setMuted(m_muted || curSeg.muted);
                if (sec < curSeg.startSec - 0.04) {
                    m_auditionSeekGuard.restart();
                    m_mpvWidget->seekAbsolute(curSeg.startSec);
                } else if (sec >= curSeg.endSec - 0.03) {
                    if (m_auditionSegIndex + 1 < n) {
                        ++m_auditionSegIndex;
                        m_auditionSeekGuard.restart();
                        m_mpvWidget->setMuted(m_muted || segs[static_cast<std::size_t>(m_auditionSegIndex)].muted);
                        m_mpvWidget->seekAbsolute(segs[static_cast<std::size_t>(m_auditionSegIndex)].startSec);
                    } else {
                        m_auditionSegIndex = 0;
                        m_mpvWidget->pause();
                        m_mpvWidget->setMuted(m_muted);
                        m_auditionSeekGuard.restart();
                        m_mpvWidget->seekAbsolute(segs.front().startSec);
                        statusBar()->showMessage(QStringLiteral("时间轴删剪顺序连播试听完成"), 3500);
                    }
                }
            }
        }
    });
    connect(m_mpvWidget, &MpvVideoWidget::durationChanged, this, [this](double dur) {
        m_durationSec = dur;
        updateTransportLabels();
        updatePlaybackButtonsState();
    });
    connect(m_mpvWidget, &MpvVideoWidget::pauseStateChanged, this, [this](bool paused) {
        m_isPaused = paused;
        m_spectrumWidget->setPlaying(!paused);
        updatePlaybackButtonsState();
    });
    connect(m_mpvWidget, &MpvVideoWidget::endReached, this, [this]() {
        m_isPaused = true;
        m_spectrumWidget->setPlaying(false);
        updatePlaybackButtonsState();
    });
    connect(m_mpvWidget, &MpvVideoWidget::mpvError, this, [this](const QString& msg) {
        MM_LOG_ERR("MPV", msg);
        statusBar()->showMessage(msg, 6000);
    });

    // Waveform -> Player & ExportPanel
    connect(m_waveformWidget, &WaveformWidget::seekRequested, this, [this](double sec) {
        m_mpvWidget->seekAbsolute(sec);
        m_positionSec = sec;
        m_waveformWidget->setPlayheadSec(sec);
        m_pcmProvider.updatePlayhead(sec);
        updateTransportLabels();
    });
    connect(m_waveformWidget, &WaveformWidget::clipRegionChanged,
            this, &MainWindow::onClipRegionChanged);
    connect(m_waveformWidget, &WaveformWidget::markersChanged, this,
            [this](const std::vector<SegmentMarker>& segs) {
                m_exportPanel->setKeepSegments(segs);
                updateTimelineSelectionInfo();
            });
    connect(m_waveformWidget, &WaveformWidget::markerSelected, this,
            [this](const QString& segmentId) {
                m_exportPanel->setSelectedSegmentId(segmentId);
                updateTimelineSelectionInfo();
            });
    connect(m_waveformWidget, &WaveformWidget::markersEditedFromDrag,
            this, [this](const std::vector<SegmentMarker>& before, const std::vector<SegmentMarker>& after) {
                m_timelineUndoStack.push_back({before, m_workbenchSubtitles, m_waveformWidget->selectedMarkerId()});
                if (m_timelineUndoStack.size() > 30) {
                    m_timelineUndoStack.erase(m_timelineUndoStack.begin());
                }
                m_timelineRedoStack.clear();
                m_waveformWidget->setSegmentMarkers(after);
                updateTimelineHistoryButtons();
                updateTimelineSelectionInfo();
                statusBar()->showMessage(QStringLiteral("已调整时间轴分段边界 (可 Ctrl+Z 撤销)"), 3500);
            });
    connect(m_waveformWidget, &WaveformWidget::splitRequestedAt,
            this, &MainWindow::onTimelineSplitAt);
    connect(m_waveformWidget, &WaveformWidget::splitSelectionRequested,
            this, &MainWindow::onTimelineSplitSelection);
    connect(m_waveformWidget, &WaveformWidget::cropSelectionRequested,
            this, &MainWindow::onTimelineCropSelection);
    connect(m_waveformWidget, &WaveformWidget::cropGlobalSelectionRequested,
            this, &MainWindow::onTimelineCropGlobalSelection);
    connect(m_waveformWidget, &WaveformWidget::deleteSelectionRequested,
            this, &MainWindow::onTimelineDeleteSelection);
    connect(m_waveformWidget, &WaveformWidget::deleteMarkerRequested,
            this, &MainWindow::onTimelineDeleteSegment);
    connect(m_waveformWidget, &WaveformWidget::moveMarkerRequested,
            this, &MainWindow::onTimelineMoveSegment);
    connect(m_waveformWidget, &WaveformWidget::mergeWithNextRequested,
            this, &MainWindow::onMergeSegmentWithNext);
    connect(m_waveformWidget, &WaveformWidget::mergeTimelineRequested,
            this, &MainWindow::onRenderMergeAndReload);
    connect(m_waveformWidget, &WaveformWidget::trimSegmentEdgeRequested,
            this, &MainWindow::onTimelineTrimSegmentEdge);
    connect(m_waveformWidget, &WaveformWidget::duplicateMarkerRequested,
            this, &MainWindow::onTimelineDuplicateSegment);
    connect(m_waveformWidget, &WaveformWidget::toggleMuteMarkerRequested,
            this, &MainWindow::onTimelineToggleMuteSegment);
    connect(m_waveformWidget, &WaveformWidget::exportSingleMarkerRequested,
            this, &MainWindow::onExportSingleSegment);
    connect(m_waveformWidget, &WaveformWidget::zoomChanged, this, [this](double) {
        updateTimelineZoomHud();
    });

    // Primary WaveformExtractor
    connect(&m_waveExtractor, &WaveformExtractor::cacheHit, this,
            [this](const QString& assetId, int audioIdx, int channels, const std::vector<PeakSample>& full) {
                if (m_activeAsset && m_activeAsset->id == assetId && m_activeAudioIndex == audioIdx) {
                    m_waveformWidget->setFullWaveform(channels, full);
                }
            });
    connect(&m_waveExtractor, &WaveformExtractor::chunkReady, this,
            [this](const QString& assetId, int audioIdx, int channels, int offset, const std::vector<PeakSample>& chunk) {
                if (m_activeAsset && m_activeAsset->id == assetId && m_activeAudioIndex == audioIdx) {
                    m_waveformWidget->appendPeakChunk(channels, offset, chunk);
                }
            });
    connect(&m_waveExtractor, &WaveformExtractor::finished, this,
            [this](const QString& assetId, int audioIdx, bool ok, const QString& err) {
                if (m_activeAsset && m_activeAsset->id == assetId && m_activeAudioIndex == audioIdx) {
                    m_waveformWidget->markExtractionFinished(ok, err);
                }
            });

    // Reference Comparison WaveformExtractor
    connect(&m_refWaveExtractor, &WaveformExtractor::cacheHit, this,
            [this](const QString& assetId, int, int, const std::vector<PeakSample>& full) {
                if (assetId == m_refAssetId) {
                    m_waveformWidget->setReferenceWaveform(m_refAssetName, m_refDurationSec, full);
                }
            });
    connect(&m_refWaveExtractor, &WaveformExtractor::finished, this,
            [this](const QString& assetId, int, bool ok, const QString&) {
                if (ok && assetId == m_refAssetId) {
                    // Load from cache immediately after extraction finishes
                    if (m_assetMap.contains(assetId)) {
                        const auto cached = m_refWaveExtractor.cache().load(m_assetMap.value(assetId), 0);
                        if (cached.has_value()) {
                            m_waveformWidget->setReferenceWaveform(m_refAssetName, m_refDurationSec, cached->samples);
                        }
                    }
                }
            });

    // SilenceDetector -> WaveformWidget markers
    connect(&m_silenceDetector, &SilenceDetector::finished, this,
            [this](bool ok, const std::vector<SegmentMarker>& segs, const QString& err) {
                if (!ok) {
                    statusBar()->showMessage(err, 5000);
                    QMessageBox::warning(this, QStringLiteral("静音检测失败"), err);
                    return;
                }
                if (segs.empty()) {
                    statusBar()->showMessage(QStringLiteral("未检测到有效语音分段（可尝试调低静音阈值）"), 5000);
                    return;
                }
                commitTimelineEdit(
                    segs,
                    m_workbenchSubtitles,
                    false,
                    segs.empty() ? QString() : segs.front().id,
                    QStringLiteral("静音自动分段完成：共识别 %1 个分段（支持 Ctrl+Z 撤销、裁剪/删除/重排后拼合导出）")
                        .arg(segs.size()));
            });

    // Left panel
    connect(m_leftPanel, &MediaQueuePanel::assetSelected, this, &MainWindow::onAssetSelected);
    connect(m_leftPanel, &MediaQueuePanel::assetRemoved, this, &MainWindow::onAssetRemoved);
    connect(m_leftPanel, &MediaQueuePanel::compareAudioRequested,
            this, &MainWindow::onCompareAudioRequested);
    connect(m_leftPanel, &MediaQueuePanel::addAssetToSpliceRequested,
            this, [this](const MediaAsset& asset) {
                m_exportPanel->appendSpliceSource(asset);
                m_exportPanel->setExportMode(asset.kind == MediaKind::Video
                                                 ? ExportMode::SpliceFilesVideo
                                                 : ExportMode::SpliceFilesAudio);
                statusBar()->showMessage(QStringLiteral("已将「%1」加入多文件拼接列表").arg(asset.fileName), 4000);
            });
    connect(m_leftPanel, &MediaQueuePanel::batchEnqueueRequested,
            this, &MainWindow::onBatchEnqueueRequested);
    connect(m_leftPanel, &MediaQueuePanel::cancelTaskRequested,
            &m_queueMgr, &TranscodeQueueManager::cancelTask);
    connect(m_leftPanel, &MediaQueuePanel::retryTaskRequested,
            &m_queueMgr, &TranscodeQueueManager::retryTask);
    connect(m_leftPanel, &MediaQueuePanel::removeTaskRequested,
            this, [this](const QString& taskId) {
                m_singleImmediateTaskIds.remove(taskId);
                m_queueMgr.removeTask(taskId);
            });
    connect(m_leftPanel, &MediaQueuePanel::clearCompletedRequested,
            &m_queueMgr, &TranscodeQueueManager::clearCompleted);
    connect(m_leftPanel, &MediaQueuePanel::openOutputFolderRequested,
            this, &MainWindow::onShowInFolder);
    connect(m_leftPanel, &MediaQueuePanel::loadOutputToLibraryRequested,
            this, [this](const QString& filePath) {
                if (!QFileInfo::exists(filePath)) {
                    QMessageBox::warning(this, QStringLiteral("文件不存在"),
                                         QStringLiteral("未找到输出文件，可能已被移动或删除：\n%1").arg(filePath));
                    return;
                }
                loadOutputFileIntoLibrary(filePath, true, true, QStringLiteral("已载入媒体库"));
            });

    // Export panel
    connect(m_exportPanel, &ExportPanel::audioTrackChanged,
            this, &MainWindow::onAudioTrackChanged);
    connect(m_exportPanel, &ExportPanel::clipRegionEdited, this, [this](const ClipRegion& clip) {
        m_waveformWidget->setClipRegion(clip);
        updateLoopPlayback();
    });
    connect(m_exportPanel, &ExportPanel::addMarkerRequested,
            m_waveformWidget, &WaveformWidget::addCurrentClipAsMarker);
    connect(m_exportPanel, &ExportPanel::exportAllMarkersRequested,
            this, &MainWindow::onExportAllMarkersRequested);
    connect(m_exportPanel, &ExportPanel::captureFrameCoverRequested,
            this, &MainWindow::onCaptureFrameToCover);
    connect(m_exportPanel, &ExportPanel::previewMuxAudioRequested,
            this, [this](const QString& audioPath) {
                if (m_activeAsset && QFileInfo::exists(audioPath)) {
                    m_mpvWidget->addExternalAudioAndSelect(audioPath);
                    statusBar()->showMessage(QStringLiteral("已切换试听外部音轨：%1").arg(QFileInfo(audioPath).fileName()), 5000);
                }
            });
    connect(m_exportPanel, &ExportPanel::liveFilterChanged,
            this, [this](const QString& lavfiChain) {
                m_mpvWidget->setLiveAudioFilter(lavfiChain);
                if (lavfiChain.isEmpty()) {
                    statusBar()->showMessage(QStringLiteral("已恢复原始音色播放（未启用实时滤镜）"), 3500);
                } else {
                    statusBar()->showMessage(QStringLiteral("实时音频滤镜试听中：%1").arg(lavfiChain), 5000);
                }
            });
    connect(m_exportPanel, &ExportPanel::subtitleFileSelected,
            this, [this](const QString& subPath) {
                const auto segs = SpeechTranscriber::parseSubtitleFile(subPath);
                applyWorkbenchSubtitles(segs, subPath);
                statusBar()->showMessage(QStringLiteral("已同步字幕到视频预览与时间轴：%1").arg(QFileInfo(subPath).fileName()), 5000);
            });
    connect(m_exportPanel, &ExportPanel::useWorkbenchSubtitlesRequested,
            this, [this]() {
                if (!m_workbenchSubtitleSrtPath.isEmpty() && QFileInfo::exists(m_workbenchSubtitleSrtPath)) {
                    m_exportPanel->setSubtitleFilePath(m_workbenchSubtitleSrtPath);
                    statusBar()->showMessage(QStringLiteral("已填入当前工作台生成的字幕路径"), 4000);
                } else {
                    const auto ans = QMessageBox::question(
                        this,
                        QStringLiteral("暂无工作台字幕"),
                        QStringLiteral("当前尚未生成或导入时间轴字幕。\n是否立即打开「AI 语音转字幕」窗口？"),
                        QMessageBox::Yes | QMessageBox::No,
                        QMessageBox::Yes);
                    if (ans == QMessageBox::Yes) {
                        onOpenSubtitleDialog();
                    }
                }
            });
    connect(m_exportPanel, &ExportPanel::autoDetectSilenceRequested,
            this, &MainWindow::onRunSilenceDetection);
    connect(m_exportPanel, &ExportPanel::timelineSegmentSelected,
            this, [this](const QString& segmentId) {
                m_waveformWidget->setSelectedMarkerId(segmentId);
                updateTimelineSelectionInfo();
                for (const auto& s : m_waveformWidget->segmentMarkers()) {
                    if (s.id == segmentId) {
                        const ClipRegion region{true, s.startSec, s.endSec};
                        m_waveformWidget->setClipRegion(region);
                        onClipRegionChanged(region);
                        m_mpvWidget->seekAbsolute(s.startSec);
                        m_positionSec = s.startSec;
                        m_waveformWidget->setPlayheadSec(s.startSec);
                        updateTransportLabels();
                        break;
                    }
                }
            });
    connect(m_exportPanel, &ExportPanel::timelineSegmentMoveRequested,
            this, &MainWindow::onTimelineMoveSegment);
    connect(m_exportPanel, &ExportPanel::timelineSegmentDeleteRequested,
            this, &MainWindow::onTimelineDeleteSegment);
    connect(m_exportPanel, &ExportPanel::timelineSegmentRenameRequested,
            this, &MainWindow::onTimelineRenameSegment);
    connect(m_exportPanel, &ExportPanel::timelineSegmentDuplicateRequested,
            this, &MainWindow::onTimelineDuplicateSegment);
    connect(m_exportPanel, &ExportPanel::timelineSegmentToggleMuteRequested,
            this, &MainWindow::onTimelineToggleMuteSegment);
    connect(m_exportPanel, &ExportPanel::timelineSegmentExportSingleRequested,
            this, &MainWindow::onExportSingleSegment);
    connect(m_exportPanel, &ExportPanel::timelineSegmentMergeNextRequested,
            this, &MainWindow::onMergeSegmentWithNext);
    connect(m_exportPanel, &ExportPanel::timelineMergeReloadRequested,
            this, &MainWindow::onRenderMergeAndReload);
    connect(m_exportPanel, &ExportPanel::timelineResetRequested,
            this, &MainWindow::onTimelineReset);
    connect(m_exportPanel, &ExportPanel::importLibraryToSpliceRequested,
            this, [this]() {
                const auto& libAssets = m_leftPanel->assets();
                if (libAssets.empty()) {
                    statusBar()->showMessage(QStringLiteral("媒体库为空，请先导入音视频文件"), 3500);
                    return;
                }
                m_exportPanel->setSpliceSourcesFromAssets(libAssets);
                statusBar()->showMessage(QStringLiteral("已将媒体库 %1 个文件全部导入拼接列表").arg(libAssets.size()), 4000);
            });
    connect(m_exportPanel, &ExportPanel::openDeliverySettingsRequested, this, [this]() {
        openSettingsAtTab(2);
    });
    connect(m_exportPanel, &ExportPanel::subtitleStylePreviewChanged, this, [this](const SubtitleBurnStyle& style) {
        AppConfig cfg = AppSettings::instance().config();
        cfg.defaultBurnStyle = style;
        AppSettings::instance().updateConfig(cfg);
        scheduleLiveVideoSubtitleOverlay(style);
        const QString bgNote = style.backgroundEnabled
                                   ? QStringLiteral(" · 底框 %1(%2%)")
                                         .arg(normalizeHexRgb(style.backgroundColorHex, QStringLiteral("#0F172A")))
                                         .arg(std::clamp(style.backgroundOpacityPct, 10, 100))
                                   : QString();
        statusBar()->showMessage(
            QStringLiteral("视频字幕样式已实时同步：%1 %2px · %3 · 边距 %4px%5")
                .arg(style.fontName)
                .arg(style.fontSize)
                .arg(subtitleAlignmentDisplayName(style.alignment))
                .arg(style.marginV)
                .arg(bgNote),
            3500);
    });
    connect(m_exportPanel, &ExportPanel::exportCurrentRequested,
            this, &MainWindow::onExportCurrentRequested);
    connect(m_exportPanel, &ExportPanel::enqueueCurrentRequested,
            this, &MainWindow::onEnqueueCurrentRequested);

    // Queue manager -> Left panel
    connect(&m_queueMgr, &TranscodeQueueManager::queueChanged, this, [this]() {
        m_leftPanel->refreshQueue(m_queueMgr.tasks());
    });
    connect(&m_queueMgr, &TranscodeQueueManager::taskUpdated,
            m_leftPanel, &MediaQueuePanel::updateSingleTask);
    connect(&m_queueMgr, &TranscodeQueueManager::taskFinished, this, [this](const ConvertTask& task) {
        if (m_pendingMergeReloads.contains(task.taskId)) {
            const PendingMergeReload info = m_pendingMergeReloads.take(task.taskId);
            if (task.status == TaskStatus::Completed && QFileInfo::exists(task.outputPath)) {
                QPointer<MainWindow> self(this);
                const QString mergedPath = task.outputPath;
                const PendingMergeReload capturedInfo = info;
                QThreadPool::globalInstance()->start([self, mergedPath, capturedInfo]() {
                    ProbeResult res = MediaProbe::probeFile(mergedPath);
                    QMetaObject::invokeMethod(qApp, [self, res = std::move(res), mergedPath, capturedInfo]() mutable {
                        if (!self) return;
                        if (!res.success) {
                            self->statusBar()->showMessage(res.errorMessage, 5000);
                            return;
                        }
                        self->m_assetMap.insert(res.asset.id, res.asset);
                        if (!res.coverArt.isNull()) {
                            self->m_coverMap.insert(res.asset.id, res.coverArt);
                        }
                        if (capturedInfo.hasSubtitles && !capturedInfo.remappedSubtitles.empty()) {
                            const QFileInfo fi(mergedPath);
                            const QString srtPath = QDir(fi.absolutePath())
                                                        .filePath(fi.completeBaseName() + QStringLiteral(".srt"));
                            QFile sf(srtPath);
                            if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                                sf.write(SpeechTranscriber::formatAsSrt(capturedInfo.remappedSubtitles).toUtf8());
                            }
                            self->m_pendingInitialSubPath = srtPath;
                        }
                        self->m_leftPanel->addOrSelectAsset(res.asset);
                        self->statusBar()->showMessage(
                            QStringLiteral("已合并并载入全新完整时间轴：%1（可继续分割、裁剪或加字幕）")
                                .arg(res.asset.fileName),
                            6000);
                    }, Qt::QueuedConnection);
                });
                return;
            }
        }
        const bool wasSingleImmediate = m_singleImmediateTaskIds.contains(task.taskId);
        if (task.status == TaskStatus::Completed || task.status == TaskStatus::Cancelled) {
            m_singleImmediateTaskIds.remove(task.taskId);
        }
        if (task.status == TaskStatus::Completed) {
            const AppConfig& cfg = AppSettings::instance().config();
            if (cfg.autoAddExportedToLibrary && QFileInfo::exists(task.outputPath)) {
                const bool selectAndLoad = wasSingleImmediate && cfg.autoSelectSingleExportedInLibrary;
                loadOutputFileIntoLibrary(
                    task.outputPath,
                    selectAndLoad,
                    selectAndLoad,
                    selectAndLoad ? QStringLiteral("导出完成并已载入")
                                  : QStringLiteral("导出完成并已静默加入媒体库"));
            } else {
                statusBar()->showMessage(QStringLiteral("导出完成：%1").arg(task.outputPath), 6000);
            }
        } else if (task.status == TaskStatus::Failed) {
            statusBar()->showMessage(QStringLiteral("导出失败：%1 (%2)").arg(task.sourceName, task.errorMessage), 8000);
        }
    });
}

void MainWindow::applyAppSettings() {
    const AppConfig& cfg = AppSettings::instance().config();
    m_queueMgr.setMaxConcurrency(cfg.maxConcurrency);
    m_seekStepSec = std::clamp(cfg.seekStepSec, 1, 30);
    if (m_btnBack5) {
        m_btnBack5->setText(QStringLiteral("%1s").arg(m_seekStepSec));
        m_btnBack5->setToolTip(QStringLiteral("快退 %1 秒 (Shift+←)").arg(m_seekStepSec));
    }
    if (m_btnFwd5) {
        m_btnFwd5->setText(QStringLiteral("%1s").arg(m_seekStepSec));
        m_btnFwd5->setToolTip(QStringLiteral("快进 %1 秒 (Shift+→)").arg(m_seekStepSec));
    }
    m_mpvWidget->setHardwareDecoding(cfg.hwdecEnabled);
    m_waveExtractor.setCacheLimitMb(cfg.waveformCacheLimitMb);
    m_refWaveExtractor.setCacheLimitMb(cfg.waveformCacheLimitMb);
    m_waveformWidget->setStereoMode(cfg.stereoWaveformEnabled);
    m_waveformWidget->setZeroCrossingSnap(cfg.zeroCrossingSnap);
    if (m_actZeroSnapToggle) {
        QSignalBlocker blk(m_actZeroSnapToggle);
        m_actZeroSnapToggle->setChecked(cfg.zeroCrossingSnap);
    }
    m_exportPanel->applyDeliveryDefaults(cfg);
    if (!m_workbenchSubtitles.empty()) {
        refreshLiveVideoSubtitleOverlay(cfg.defaultBurnStyle);
    }
}

void MainWindow::openInitialPaths(const QStringList& paths) {
    QStringList mediaPaths;
    QStringList subPaths;
    for (const QString& p : paths) {
        const QString suf = QFileInfo(p).suffix().toLower();
        if (isSupportedSubtitleExtension(suf)) {
            subPaths << p;
        } else {
            mediaPaths << p;
        }
    }
    if (!mediaPaths.isEmpty()) {
        importPaths(mediaPaths);
    }
    if (!subPaths.isEmpty()) {
        if (mediaPaths.isEmpty() && m_activeAsset.has_value()) {
            const auto segs = SpeechTranscriber::parseSubtitleFile(subPaths.front());
            applyWorkbenchSubtitles(segs, subPaths.front());
        } else {
            m_pendingInitialSubPath = subPaths.front();
        }
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    QStringList subPaths;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        const QString local = url.toLocalFile();
        const QFileInfo fi(local);
        if (fi.isDir()) {
            QDirIterator it(local, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString f = it.next();
                if (isSupportedMediaExtension(QFileInfo(f).suffix().toLower())) {
                    paths << f;
                }
            }
        } else if (fi.isFile()) {
            const QString suf = fi.suffix().toLower();
            if (isSupportedSubtitleExtension(suf)) {
                subPaths << local;
            } else {
                paths << local;
            }
        }
    }
    if (!paths.isEmpty()) {
        importPaths(paths);
    }
    if (!subPaths.isEmpty()) {
        const auto segs = SpeechTranscriber::parseSubtitleFile(subPaths.front());
        applyWorkbenchSubtitles(segs, subPaths.front());
    }
}

void MainWindow::onImportFiles() {
    const QString filter = QStringLiteral(
        "音视频文件 (*.mp4 *.mkv *.mov *.avi *.webm *.flv *.ts *.m4v *.wmv *.mp3 *.wav *.aac *.m4a *.flac *.ogg *.opus *.wma);;"
        "所有文件 (*.*)");
    const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("选择视频或音频文件"), {}, filter);
    if (!files.isEmpty()) {
        importPaths(files);
    }
}

void MainWindow::onImportFolder() {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择包含音视频的文件夹"));
    if (dir.isEmpty()) return;
    QStringList files;
    QDirIterator it(dir, QDir::Files);
    while (it.hasNext()) {
        const QString path = it.next();
        if (isSupportedMediaExtension(QFileInfo(path).suffix().toLower())) {
            files << path;
        }
    }
    if (files.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("所选文件夹中未发现常见音视频文件"), 4000);
        return;
    }
    importPaths(files);
}

void MainWindow::importPaths(const QStringList& paths) {
    statusBar()->showMessage(QStringLiteral("正在探测 %1 个媒体文件...").arg(paths.size()));
    QPointer<MainWindow> self(this);

    QThreadPool::globalInstance()->start([self, paths]() {
        for (const QString& p : paths) {
            ProbeResult res = MediaProbe::probeFile(p);
            QMetaObject::invokeMethod(qApp, [self, res = std::move(res)]() mutable {
                if (!self) return;
                if (!res.success) {
                    MM_LOG_WARN("Probe", res.errorMessage);
                    self->statusBar()->showMessage(res.errorMessage, 6000);
                    return;
                }
                const MediaAsset asset = res.asset;
                self->m_assetMap.insert(asset.id, asset);
                if (!res.coverArt.isNull()) {
                    self->m_coverMap.insert(asset.id, res.coverArt);
                }
                AppSettings::instance().addRecentFile(asset.filePath);
                self->rebuildRecentMenu();
                self->m_leftPanel->addOrSelectAsset(asset);
                self->statusBar()->showMessage(QStringLiteral("已导入：%1").arg(asset.fileName), 4000);
            }, Qt::QueuedConnection);
        }
    });
}

void MainWindow::loadOutputFileIntoLibrary(const QString& filePath,
                                           bool selectAndActivate,
                                           bool switchToMediaTab,
                                           const QString& statusPrefix) {
    QPointer<MainWindow> self(this);
    QThreadPool::globalInstance()->start([self, filePath, selectAndActivate, switchToMediaTab, statusPrefix]() {
        ProbeResult res = MediaProbe::probeFile(filePath);
        QMetaObject::invokeMethod(qApp, [self, res = std::move(res), filePath, selectAndActivate, switchToMediaTab, statusPrefix]() mutable {
            if (!self) return;
            if (!res.success) {
                MM_LOG_WARN("Probe", res.errorMessage);
                self->statusBar()->showMessage(
                    res.errorMessage.isEmpty() ? QStringLiteral("载入导出文件失败：%1").arg(filePath) : res.errorMessage,
                    6000);
                return;
            }
            const MediaAsset asset = res.asset;
            self->m_assetMap.insert(asset.id, asset);
            if (!res.coverArt.isNull()) {
                self->m_coverMap.insert(asset.id, res.coverArt);
            }
            if (selectAndActivate) {
                AppSettings::instance().addRecentFile(asset.filePath);
                self->rebuildRecentMenu();
            }
            self->m_leftPanel->addOrSelectAsset(asset, selectAndActivate);
            if (switchToMediaTab) {
                self->m_leftPanel->switchToMediaTab();
            }
            if (selectAndActivate && (!self->m_activeAsset || self->m_activeAsset->id != asset.id)) {
                self->activateAsset(asset);
            }
            const QString prefix = statusPrefix.isEmpty() ? QStringLiteral("已加入媒体库") : statusPrefix;
            self->statusBar()->showMessage(QStringLiteral("%1：%2").arg(prefix, asset.fileName), 5000);
        }, Qt::QueuedConnection);
    });
}

void MainWindow::onAssetSelected(const QString& assetId) {
    if (!m_assetMap.contains(assetId)) return;
    activateAsset(m_assetMap.value(assetId));
}

void MainWindow::onAssetRemoved(const QString& assetId) {
    m_assetMap.remove(assetId);
    m_coverMap.remove(assetId);
    if (m_refAssetId == assetId) {
        m_refAssetId.clear();
        m_waveformWidget->clearReferenceWaveform();
    }
    if (m_activeAsset && m_activeAsset->id == assetId) {
        m_activeAsset.reset();
        m_silenceDetector.cancel();
        m_waveExtractor.cancel();
        m_pcmProvider.close();
        clearWorkbenchSubtitles();
        m_mpvWidget->stop();
        m_audioStage->clear();
        m_waveformWidget->clear();
        m_spectrumWidget->setHasAudio(false);
        m_exportPanel->setActiveAsset(std::nullopt);
        m_lblHeaderInfo->setText(QStringLiteral("未加载媒体文件"));
        m_isPaused = true;
        m_positionSec = 0.0;
        m_durationSec = 0.0;
        updateTransportLabels();
        updatePlaybackButtonsState();
    }
}

void MainWindow::activateAsset(const MediaAsset& asset) {
    m_silenceDetector.cancel();
    m_activeAsset = asset;
    m_activeAudioIndex = 0;
    m_positionSec = 0.0;
    m_durationSec = asset.durationSec;

    QStringList info;
    info << asset.fileName << formatTimeShort(asset.durationSec);
    if (asset.videoTrack) {
        info << QStringLiteral("%1 %2x%3")
                    .arg(asset.videoTrack->codecName.toUpper())
                    .arg(asset.videoTrack->width)
                    .arg(asset.videoTrack->height);
    }
    if (!asset.audioTracks.empty()) {
        info << asset.audioTracks.front().codecName.toUpper();
    } else {
        info << QStringLiteral("无音轨");
    }
    m_lblHeaderInfo->setText(info.join(QStringLiteral("  |  ")));

    const bool isVideo = (asset.kind == MediaKind::Video);
    m_stageStack->setCurrentIndex(isVideo ? 0 : 1);
    if (!isVideo) {
        m_audioStage->setAsset(asset, m_coverMap.value(asset.id));
    }
    if (!m_userAdjustedCenterSplit && !m_layoutRestored) {
        const int totalH = std::max(260, m_centerSplit->height());
        if (isVideo) {
            m_centerSplit->setSizes({static_cast<int>(totalH * 0.74), static_cast<int>(totalH * 0.26)});
        } else {
            m_centerSplit->setSizes({static_cast<int>(totalH * 0.52), static_cast<int>(totalH * 0.48)});
        }
    }

    m_exportPanel->setActiveAsset(asset);
    clearWorkbenchSubtitles();
    const int initChannels = asset.hasAudio
        ? std::clamp(asset.audioTracks.front().channels == 1 ? 1 : 2, 1, 2)
        : 1;
    m_waveformWidget->configureMedia(asset.durationSec, asset.hasAudio, initChannels, 100);
    resetTimelineHistory();
    m_auditionSegIndex = 0;
    if (m_btnTimelinePreview) m_btnTimelinePreview->setChecked(false);
    m_spectrumWidget->setHasAudio(asset.hasAudio);

    m_mpvWidget->loadFile(asset.filePath, isVideo);
    m_mpvWidget->setPlaybackRate(m_comboSpeed->currentData().toDouble());
    m_mpvWidget->setVolume(m_sliderVolume->value());
    m_mpvWidget->setMuted(m_muted);
    m_mpvWidget->setLoopRegion(false, 0.0, 0.0);
    m_mpvWidget->setLiveAudioFilter(m_exportPanel->liveAudioFilterChain());

    if (!m_pendingInitialSubPath.isEmpty()) {
        const QString sub = m_pendingInitialSubPath;
        m_pendingInitialSubPath.clear();
        const auto segs = SpeechTranscriber::parseSubtitleFile(sub);
        applyWorkbenchSubtitles(segs, sub);
    }

    if (asset.hasAudio) {
        m_mpvWidget->setAudioTrackIndex(0);
        m_pcmProvider.openTrack(asset.filePath, asset.audioTracks.front().streamIndex);
        m_waveExtractor.startExtraction(asset, 0);
    } else {
        m_waveExtractor.cancel();
        m_pcmProvider.close();
    }

    updateTransportLabels();
    updatePlaybackButtonsState();
}

void MainWindow::onAudioTrackChanged(int audioIndex) {
    if (!m_activeAsset || !m_activeAsset->hasAudio) return;
    if (audioIndex < 0 || audioIndex >= static_cast<int>(m_activeAsset->audioTracks.size())) return;

    m_activeAudioIndex = audioIndex;
    m_mpvWidget->setAudioTrackIndex(audioIndex);
    const auto& tr = m_activeAsset->audioTracks[static_cast<std::size_t>(audioIndex)];
    m_pcmProvider.openTrack(m_activeAsset->filePath, tr.streamIndex);
    m_pcmProvider.updatePlayhead(m_positionSec);

    const int ch = (tr.channels == 1) ? 1 : 2;
    m_waveformWidget->configureMedia(m_activeAsset->durationSec, true, ch, 100);
    m_waveExtractor.startExtraction(*m_activeAsset, audioIndex);
}

void MainWindow::onClipRegionChanged(const ClipRegion& region) {
    m_exportPanel->setClipRegion(region);
    updateLoopPlayback();
}

void MainWindow::onToggleLoop(bool checked) {
    m_loopEnabled = checked;
    updateLoopPlayback();
}

void MainWindow::updateLoopPlayback() {
    const ClipRegion clip = m_waveformWidget->clipRegion();
    const bool active = m_loopEnabled && clip.enabled && (clip.endSec > clip.startSec + 0.05);
    m_mpvWidget->setLoopRegion(active, clip.startSec, clip.endSec);
}

void MainWindow::onExportCurrentRequested() {
    const TranscodePreset basePreset = m_exportPanel->buildPreset();
    if (basePreset.exportMode == ExportMode::SpliceFilesAudio ||
        basePreset.exportMode == ExportMode::SpliceFilesVideo) {
        enqueueAssets({}, true, true);
        return;
    }
    if (!m_activeAsset) return;
    enqueueAssets({*m_activeAsset}, true, true);
}

void MainWindow::onQuickVideoToAudio() {
    if (!m_activeAsset.has_value()) {
        const QString filter = QStringLiteral(
            "视频文件 (*.mp4 *.mkv *.mov *.avi *.webm *.flv *.ts *.m4v *.wmv);;所有文件 (*.*)");
        const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("选择要转为音频的视频文件"), {}, filter);
        if (file.isEmpty()) return;

        const ProbeResult res = MediaProbe::probeFile(file);
        if (!res.success) {
            QMessageBox::warning(this, QStringLiteral("读取失败"), res.errorMessage);
            return;
        }
        m_assetMap.insert(res.asset.id, res.asset);
        if (!res.coverArt.isNull()) m_coverMap.insert(res.asset.id, res.coverArt);
        AppSettings::instance().addRecentFile(res.asset.filePath);
        rebuildRecentMenu();
        m_leftPanel->addOrSelectAsset(res.asset);
        activateAsset(res.asset);
    }

    if (!m_activeAsset.has_value()) return;
    if (!m_activeAsset->hasAudio) {
        QMessageBox::warning(this, QStringLiteral("无法转换"),
                             QStringLiteral("当前视频不包含音频轨道，无法执行视频转音频。"));
        return;
    }

    TranscodePreset preset = m_exportPanel->buildPreset();
    preset.exportMode = ExportMode::AudioOnly;
    const QString defaultExt = formatExtension(preset.format);
    const QFileInfo srcInfo(m_activeAsset->filePath);
    const QString outDir = preset.outputDir.isEmpty() ? srcInfo.absolutePath() : preset.outputDir;
    QDir().mkpath(outDir);

    const QString suggestedName = (preset.clip.enabled && preset.clip.endSec > preset.clip.startSec)
        ? QStringLiteral("%1_clip.%2").arg(srcInfo.completeBaseName(), defaultExt)
        : QStringLiteral("%1.%2").arg(srcInfo.completeBaseName(), defaultExt);

    const QString saveFilter = QStringLiteral(
        "MP3 音频 (*.mp3);;WAV 无损音频 (*.wav);;M4A / AAC 音频 (*.m4a);;FLAC 无损压缩 (*.flac);;OGG Vorbis (*.ogg);;OPUS 音频 (*.opus)");
    const QString savePath = QFileDialog::getSaveFileName(
        this, QStringLiteral("视频转音频 - 选择保存路径与格式"),
        QDir(outDir).filePath(suggestedName), saveFilter);
    if (savePath.isEmpty()) return;

    const QString ext = QFileInfo(savePath).suffix().toLower();
    if (ext == QStringLiteral("mp3")) preset.format = AudioOutputFormat::MP3;
    else if (ext == QStringLiteral("wav")) preset.format = AudioOutputFormat::WAV;
    else if (ext == QStringLiteral("m4a") || ext == QStringLiteral("aac")) preset.format = AudioOutputFormat::AAC;
    else if (ext == QStringLiteral("flac")) preset.format = AudioOutputFormat::FLAC;
    else if (ext == QStringLiteral("ogg")) preset.format = AudioOutputFormat::OGG;
    else if (ext == QStringLiteral("opus")) preset.format = AudioOutputFormat::OPUS;

    if (preset.format == AudioOutputFormat::WAV || preset.format == AudioOutputFormat::FLAC) {
        preset.bitrateKbps.reset();
    } else if (!preset.bitrateKbps.has_value()) {
        preset.bitrateKbps = 192;
    }
    preset.outputDir = QFileInfo(savePath).absolutePath();
    preset.conflictStrategy = ConflictStrategy::Overwrite;

    ConvertTask task;
    task.assetId = m_activeAsset->id;
    task.sourcePath = m_activeAsset->filePath;
    task.sourceName = m_activeAsset->fileName;
    task.preset = preset;
    task.outputPath = savePath;
    task.expectedDurationSec = (preset.clip.enabled && preset.clip.endSec > preset.clip.startSec)
        ? (preset.clip.endSec - preset.clip.startSec)
        : m_activeAsset->durationSec;

    m_singleImmediateTaskIds.insert(task.taskId);
    m_queueMgr.enqueueTasks({task});
    m_leftPanel->switchToQueueTab();
    statusBar()->showMessage(QStringLiteral("已开始视频转音频：%1").arg(savePath), 6000);
}

void MainWindow::onEnqueueCurrentRequested() {
    const TranscodePreset basePreset = m_exportPanel->buildPreset();
    if (basePreset.exportMode == ExportMode::SpliceFilesAudio ||
        basePreset.exportMode == ExportMode::SpliceFilesVideo) {
        enqueueAssets({}, false);
        return;
    }
    if (!m_activeAsset) return;
    enqueueAssets({*m_activeAsset}, false);
}

void MainWindow::onBatchEnqueueRequested(const std::vector<MediaAsset>& assets) {
    enqueueAssets(assets, true);
}

void MainWindow::enqueueAssets(const std::vector<MediaAsset>& assets, bool switchToQueue, bool isSingleImmediate) {
    const TranscodePreset basePreset = m_exportPanel->buildPreset();
    if (basePreset.exportMode == ExportMode::VideoMuxAudio &&
        !QFileInfo::exists(basePreset.externalAudioPath)) {
        QMessageBox::warning(this, QStringLiteral("缺少外部音频"),
                             QStringLiteral("请先在右侧「音视频配音 / 混音设置」中选择有效的外部音频文件。"));
        return;
    }
    if (basePreset.exportMode == ExportMode::VideoBurnSubtitles &&
        !QFileInfo::exists(basePreset.subtitleFilePath)) {
        QMessageBox::warning(this, QStringLiteral("缺少字幕文件"),
                             QStringLiteral("请先在右侧「字幕硬烧录设置」中选择有效的字幕文件，或先执行 AI 转字幕并应用到工作台。"));
        return;
    }
    if ((basePreset.exportMode == ExportMode::ConcatKeepAudio ||
         basePreset.exportMode == ExportMode::ConcatKeepVideo) &&
        basePreset.keepSegments.empty()) {
        QMessageBox::warning(this, QStringLiteral("缺少保留分段"),
                             QStringLiteral("请先在时间轴上方点击「分割 / 裁剪保留 / 静音分段」生成有效保留片段，再执行拼合导出。"));
        return;
    }
    if (basePreset.exportMode == ExportMode::SpliceFilesAudio ||
        basePreset.exportMode == ExportMode::SpliceFilesVideo) {
        if (basePreset.spliceSources.size() < 2) {
            QMessageBox::warning(this, QStringLiteral("待拼接文件不足"),
                                 QStringLiteral("请先在右侧「多文件顺序拼接工作台」中添加至少 2 个待拼接文件。"));
            return;
        }
        MediaAsset synthAsset;
        synthAsset.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        synthAsset.filePath = basePreset.spliceSources.front().filePath;
        synthAsset.fileName = QFileInfo(synthAsset.filePath).fileName();
        synthAsset.kind = (basePreset.exportMode == ExportMode::SpliceFilesVideo)
                              ? MediaKind::Video
                              : MediaKind::Audio;
        synthAsset.hasAudio = true;

        QSet<QString> reservedPaths;
        for (const auto& existing : m_queueMgr.tasks()) {
            if (existing.status == TaskStatus::Queued || existing.status == TaskStatus::Running) {
                reservedPaths.insert(QDir::cleanPath(existing.outputPath));
            }
        }

        ConvertTask spliceTask;
        spliceTask.assetId = synthAsset.id;
        spliceTask.sourcePath = synthAsset.filePath;
        spliceTask.sourceName = QStringLiteral("%1 等 %2 个文件拼接")
                                    .arg(synthAsset.fileName)
                                    .arg(basePreset.spliceSources.size());
        spliceTask.preset = basePreset;
        spliceTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(synthAsset, basePreset, reservedPaths);
        double totalDur = 0.0;
        for (const auto& sp : basePreset.spliceSources) {
            totalDur += std::max(0.0, sp.durationSec);
        }
        spliceTask.expectedDurationSec = totalDur;
        if (isSingleImmediate) {
            m_singleImmediateTaskIds.insert(spliceTask.taskId);
        }
        m_queueMgr.enqueueTasks({spliceTask});
        if (switchToQueue) m_leftPanel->switchToQueueTab();
        statusBar()->showMessage(QStringLiteral("已开始多文件拼接导出：%1").arg(spliceTask.outputPath), 6000);
        return;
    }

    std::vector<ConvertTask> newTasks;
    int skippedCount = 0;

    QSet<QString> reservedPaths;
    for (const auto& existing : m_queueMgr.tasks()) {
        if (existing.status == TaskStatus::Queued || existing.status == TaskStatus::Running) {
            reservedPaths.insert(QDir::cleanPath(existing.outputPath));
        }
    }

    for (const MediaAsset& asset : assets) {
        const bool isAudioTarget = (basePreset.exportMode == ExportMode::AudioOnly ||
                                    basePreset.exportMode == ExportMode::ConcatKeepAudio);
        const bool isValidForMode = isAudioTarget ? asset.hasAudio : (asset.kind == MediaKind::Video);
        if (!isValidForMode) {
            ++skippedCount;
            continue;
        }

        TranscodePreset taskPreset = basePreset;
        if (!m_activeAsset || m_activeAsset->id != asset.id) {
            taskPreset.audioIndex = 0;
            taskPreset.clip = {};
        }

        ConvertTask task;
        task.assetId = asset.id;
        task.sourcePath = asset.filePath;
        task.sourceName = asset.fileName;
        task.preset = taskPreset;
        task.outputPath = TranscodeQueueManager::resolveFinalOutputPath(asset, taskPreset, reservedPaths);
        reservedPaths.insert(QDir::cleanPath(task.outputPath));

        if (taskPreset.exportMode == ExportMode::ConcatKeepAudio ||
            taskPreset.exportMode == ExportMode::ConcatKeepVideo) {
            double kept = 0.0;
            for (const auto& seg : taskPreset.keepSegments) {
                kept += std::max(0.0, seg.endSec - seg.startSec);
            }
            task.expectedDurationSec = kept;
            if (m_btnTimelineSyncSub && m_btnTimelineSyncSub->isChecked() && !m_workbenchSubtitles.empty()) {
                const auto remappedSubs =
                    timeline::remapSubtitlesToTimelineSegments(taskPreset.keepSegments, m_workbenchSubtitles);
                if (!remappedSubs.empty()) {
                    const QFileInfo outFi(task.outputPath);
                    const QString srtOutPath = QDir(outFi.absolutePath())
                                                   .filePath(outFi.completeBaseName() + QStringLiteral(".srt"));
                    QFile sf(srtOutPath);
                    if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                        sf.write(SpeechTranscriber::formatAsSrt(remappedSubs).toUtf8());
                        MM_LOG_INFO("Timeline", QStringLiteral("Exported remapped timeline subtitles -> %1").arg(srtOutPath));
                    }
                }
            }
        } else {
            task.expectedDurationSec = (taskPreset.clip.enabled && taskPreset.clip.endSec > taskPreset.clip.startSec)
                ? (taskPreset.clip.endSec - taskPreset.clip.startSec)
                : asset.durationSec;
        }
        newTasks.push_back(std::move(task));
    }

    if (newTasks.empty()) {
        QMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("没有符合当前导出模式的有效媒体文件（例如视频文件不含音轨，或纯音频无法执行视频剪辑）。"));
        return;
    }

    if (isSingleImmediate) {
        for (const auto& t : newTasks) {
            m_singleImmediateTaskIds.insert(t.taskId);
        }
    }
    m_queueMgr.enqueueTasks(newTasks);
    if (switchToQueue) m_leftPanel->switchToQueueTab();

    QString msg = QStringLiteral("已加入 %1 个转换任务").arg(newTasks.size());
    if (skippedCount > 0) msg += QStringLiteral("（跳过 %1 个不适用文件）").arg(skippedCount);
    statusBar()->showMessage(msg, 5000);
}

void MainWindow::onExportAllMarkersRequested() {
    if (!m_activeAsset) return;
    const auto markers = m_waveformWidget->segmentMarkers();
    if (markers.empty()) return;

    const TranscodePreset basePreset = m_exportPanel->buildPreset();
    std::vector<ConvertTask> tasks;
    QSet<QString> reservedPaths;
    for (const auto& existing : m_queueMgr.tasks()) {
        if (existing.status == TaskStatus::Queued || existing.status == TaskStatus::Running) {
            reservedPaths.insert(QDir::cleanPath(existing.outputPath));
        }
    }

    int segNo = 1;
    for (const auto& seg : markers) {
        if (seg.endSec <= seg.startSec + 0.05) continue;
        TranscodePreset p = basePreset;
        p.clip = {true, seg.startSec, seg.endSec};

        ConvertTask t;
        t.assetId = m_activeAsset->id;
        t.sourcePath = m_activeAsset->filePath;
        t.sourceName = QStringLiteral("%1 [%2]").arg(m_activeAsset->fileName, seg.label);
        t.preset = p;
        t.expectedDurationSec = seg.endSec - seg.startSec;

        // Build numbered output filename
        MediaAsset tmpAsset = *m_activeAsset;
        const QFileInfo fi(m_activeAsset->filePath);
        tmpAsset.filePath = QDir(fi.absolutePath()).filePath(
            QStringLiteral("%1_seg%2.%3").arg(fi.completeBaseName()).arg(segNo++).arg(fi.suffix()));
        t.outputPath = TranscodeQueueManager::resolveFinalOutputPath(tmpAsset, p, reservedPaths);
        reservedPaths.insert(QDir::cleanPath(t.outputPath));

        tasks.push_back(std::move(t));
    }

    if (!tasks.empty()) {
        m_queueMgr.enqueueTasks(tasks);
        m_leftPanel->switchToQueueTab();
        statusBar()->showMessage(QStringLiteral("已将 %1 个分段加入批量导出队列").arg(tasks.size()), 6000);
    }
}

void MainWindow::onRunSilenceDetection() {
    if (!m_activeAsset || !m_activeAsset->hasAudio) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先导入并选择一个含音轨的视频或音频文件。"));
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("静音自动分段检测"));
    auto* form = new QFormLayout(&dlg);

    const AppConfig& curCfg = AppSettings::instance().config();

    auto* spinDb = new QDoubleSpinBox(&dlg);
    spinDb->setRange(-70.0, -10.0);
    spinDb->setValue(curCfg.silenceThresholdDb);
    spinDb->setSuffix(QStringLiteral(" dB"));

    auto* spinDur = new QDoubleSpinBox(&dlg);
    spinDur->setRange(0.2, 5.0);
    spinDur->setSingleStep(0.1);
    spinDur->setValue(curCfg.silenceMinDurationSec);
    spinDur->setSuffix(QStringLiteral(" 秒"));

    form->addRow(QStringLiteral("静音阈值 (低于该电平视为静音):"), spinDb);
    form->addRow(QStringLiteral("最小静音持续时长:"), spinDur);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    box->button(QDialogButtonBox::Ok)->setText(QStringLiteral("开始检测"));
    box->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    form->addRow(box);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return;

    AppConfig updatedCfg = AppSettings::instance().config();
    updatedCfg.silenceThresholdDb = spinDb->value();
    updatedCfg.silenceMinDurationSec = spinDur->value();
    AppSettings::instance().updateConfig(updatedCfg);

    statusBar()->showMessage(QStringLiteral("正在分析音频静音分段..."));
    m_silenceDetector.detectSpeechSegments(*m_activeAsset, m_activeAudioIndex, spinDb->value(), spinDur->value());
}

void MainWindow::onOpenSubtitleDialog() {
    if (!m_activeAsset || !m_activeAsset->hasAudio) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先导入并选择一个含音轨的视频或音频文件。"));
        return;
    }
    SubtitleDialog dlg(*m_activeAsset,
                       m_activeAudioIndex,
                       m_workbenchSubtitles,
                       m_exportPanel ? m_exportPanel->activeBurnStyle() : AppSettings::instance().config().defaultBurnStyle,
                       this);
    connect(&dlg, &SubtitleDialog::seekRequested, this, [this](double sec) {
        m_mpvWidget->seekAbsolute(sec);
        m_mpvWidget->play();
    });
    connect(&dlg, &SubtitleDialog::subtitleStyleChanged, this, [this](const SubtitleBurnStyle& style) {
        if (m_exportPanel) {
            m_exportPanel->setSubtitleBurnStyle(style);
        }
        AppConfig cfg = AppSettings::instance().config();
        cfg.defaultBurnStyle = style;
        AppSettings::instance().updateConfig(cfg);
        scheduleLiveVideoSubtitleOverlay(style);
    });
    connect(&dlg, &SubtitleDialog::applySubtitlesToWorkbench, this, [this](const std::vector<SubtitleSegment>& subs) {
        applyWorkbenchSubtitles(subs);
        statusBar()->showMessage(QStringLiteral("已同步 %1 条字幕到视频对应位置与声波时间轴").arg(subs.size()), 6000);
    });
    connect(&dlg, &SubtitleDialog::applyAndPrepareBurnIn, this, [this](const std::vector<SubtitleSegment>& subs) {
        applyWorkbenchSubtitles(subs);
        if (m_activeAsset && m_activeAsset->kind == MediaKind::Video) {
            m_exportPanel->setExportMode(ExportMode::VideoBurnSubtitles);
        }
        statusBar()->showMessage(
            QStringLiteral("已挂入 %1 条字幕到视频，并在右侧切到「视频硬字幕烧录」（可微调字体/大小/画面位置后导出）")
                .arg(subs.size()),
            7000);
    });
    dlg.exec();
}

void MainWindow::applyWorkbenchSubtitles(const std::vector<SubtitleSegment>& subs, const QString& externalFilePath) {
    m_workbenchSubtitles = subs;
    m_waveformWidget->setSubtitles(subs);

    QString burnPath = externalFilePath;
    const QString suf = QFileInfo(externalFilePath).suffix().toLower();
    const bool isExternalAss = (!externalFilePath.isEmpty() &&
                                (suf == QStringLiteral("ass") || suf == QStringLiteral("ssa")));
    const bool needSrtMaterialize = !subs.empty() &&
                                    (burnPath.isEmpty() ||
                                     (suf != QStringLiteral("srt") && !isExternalAss));
    if (needSrtMaterialize) {
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        const QString subDir = QDir(appData).filePath(QStringLiteral("subtitles"));
        QDir().mkpath(subDir);
        const QString idPart = m_activeAsset.has_value() ? m_activeAsset->id : QStringLiteral("workbench");
        burnPath = QDir(subDir).filePath(QStringLiteral("sub_%1.srt").arg(idPart));

        QFile f(burnPath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            f.write(SpeechTranscriber::formatAsSrt(subs).toUtf8());
        }
    }

    m_workbenchSubtitleSrtPath = burnPath;
    if (subs.empty() && burnPath.isEmpty()) {
        m_mpvWidget->clearExternalSubtitles();
        return;
    }

    if (!burnPath.isEmpty()) {
        m_exportPanel->setSubtitleFilePath(burnPath);
    }

    if (isExternalAss) {
        m_mpvWidget->setExternalSubtitleFile(burnPath);
    } else if (!subs.empty()) {
        const SubtitleBurnStyle liveStyle = m_exportPanel
                                                ? m_exportPanel->activeBurnStyle()
                                                : AppSettings::instance().config().defaultBurnStyle;
        refreshLiveVideoSubtitleOverlay(liveStyle);
    } else if (!burnPath.isEmpty()) {
        m_mpvWidget->setExternalSubtitleFile(burnPath);
    }
}

void MainWindow::scheduleLiveVideoSubtitleOverlay(const SubtitleBurnStyle& style) {
    m_pendingOverlayStyle = style;
    m_subOverlayTimer.start();
}

void MainWindow::refreshLiveVideoSubtitleOverlay(const SubtitleBurnStyle& style) {
    if (!m_mpvWidget || m_workbenchSubtitles.empty()) {
        return;
    }
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString subDir = QDir(appData).filePath(QStringLiteral("subtitles"));
    const QString ext = QFileInfo(m_workbenchSubtitleSrtPath).suffix().toLower();
    const bool isCustomExternalAss = !m_workbenchSubtitleSrtPath.isEmpty() &&
                                     (ext == QStringLiteral("ass") || ext == QStringLiteral("ssa")) &&
                                     !QDir::cleanPath(m_workbenchSubtitleSrtPath).startsWith(QDir::cleanPath(subDir));
    if (isCustomExternalAss) {
        return;
    }

    QDir().mkpath(subDir);
    const QString idPart = m_activeAsset.has_value() ? m_activeAsset->id : QStringLiteral("workbench");
    const QString previewAssPath = QDir(subDir).filePath(QStringLiteral("preview_%1.ass").arg(idPart));
    QFile f(previewAssPath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(SpeechTranscriber::formatAsAss(m_workbenchSubtitles, style).toUtf8());
        f.close();
        m_mpvWidget->setExternalSubtitleFile(previewAssPath);
    }
}

void MainWindow::clearWorkbenchSubtitles() {
    m_subOverlayTimer.stop();
    m_workbenchSubtitles.clear();
    m_workbenchSubtitleSrtPath.clear();
    if (m_waveformWidget) {
        m_waveformWidget->clearSubtitles();
    }
    if (m_mpvWidget) {
        m_mpvWidget->clearExternalSubtitles();
    }
    if (m_exportPanel) {
        m_exportPanel->setSubtitleFilePath({});
    }
}

void MainWindow::onOpenSettingsDialog() {
    openSettingsAtTab(0);
}

void MainWindow::openSettingsAtTab(int initialTab) {
    SettingsDialog dlg(m_waveExtractor.cache(), this, initialTab);
    connect(&dlg, &SettingsDialog::cacheCleared, this, [this]() {
        statusBar()->showMessage(QStringLiteral("已清空声波缓存目录"), 4000);
    });
    if (dlg.exec() == QDialog::Accepted) {
        AppSettings::instance().updateConfig(dlg.resultConfig());
        applyAppSettings();
        statusBar()->showMessage(QStringLiteral("系统设置已保存并立即生效"), 4000);
    }
}

void MainWindow::onCaptureFrameToCover() {
    if (!m_activeAsset || m_activeAsset->kind != MediaKind::Video) return;
    const QImage img = m_mpvWidget->captureCurrentFrame();
    if (img.isNull()) {
        QMessageBox::warning(this, QStringLiteral("截图失败"), QStringLiteral("当前无法读取视频渲染帧。"));
        return;
    }

    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString coverDir = QDir(appData).filePath(QStringLiteral("covers"));
    QDir().mkpath(coverDir);
    const QString coverPath = QDir(coverDir).filePath(QStringLiteral("cover_%1.jpg").arg(m_activeAsset->id));
    if (img.save(coverPath, "JPEG", 92)) {
        m_exportPanel->setCoverImagePath(coverPath);
        statusBar()->showMessage(QStringLiteral("已截取当前视频帧作为音频导出封面"), 5000);
    }
}

void MainWindow::onCaptureFrameSnapshot() {
    if (!m_activeAsset || m_activeAsset->kind != MediaKind::Video) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("当前未播放视频文件。"));
        return;
    }
    const QImage img = m_mpvWidget->captureCurrentFrame();
    if (img.isNull()) return;

    const QFileInfo fi(m_activeAsset->filePath);
    const QString defaultImg = QDir(fi.absolutePath()).filePath(
        QStringLiteral("%1_frame.png").arg(fi.completeBaseName()));
    const QString savePath = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存视频截图"), defaultImg, QStringLiteral("PNG 图片 (*.png);;JPEG 图片 (*.jpg)"));
    if (!savePath.isEmpty() && img.save(savePath)) {
        statusBar()->showMessage(QStringLiteral("视频截图已保存：%1").arg(savePath), 5000);
    }
}

void MainWindow::onCompareAudioRequested(const MediaAsset& asset) {
    if (!asset.hasAudio) return;
    m_refAssetId = asset.id;
    m_refAssetName = asset.fileName;
    m_refDurationSec = asset.durationSec;

    m_exportPanel->setExternalAudioPath(asset.filePath);
    if (const auto cached = m_refWaveExtractor.cache().load(asset, 0); cached.has_value()) {
        m_waveformWidget->setReferenceWaveform(m_refAssetName, m_refDurationSec, cached->samples);
    } else {
        m_refWaveExtractor.startExtraction(asset, 0);
    }
    statusBar()->showMessage(QStringLiteral("已载入对比/配音音轨：%1").arg(asset.fileName), 5000);
}

void MainWindow::updateTransportLabels() {
    m_lblTimeCode->setText(QStringLiteral("%1 / %2")
                               .arg(formatTimeMs(m_positionSec), formatTimeMs(m_durationSec)));
    m_lblSeekCur->setText(formatTimeShort(m_positionSec));
    m_lblSeekTotal->setText(formatTimeShort(m_durationSec));
    if (!m_isScrubbingSeek && m_sliderSeek) {
        if (m_durationSec > 0.0) {
            const int sliderVal = std::clamp(
                static_cast<int>(std::llround((m_positionSec / m_durationSec) * kSeekSliderMax)),
                0, kSeekSliderMax);
            m_sliderSeek->setValue(sliderVal);
        } else {
            m_sliderSeek->setValue(0);
        }
    }
}

void MainWindow::updatePlaybackButtonsState() {
    const bool hasMedia = m_activeAsset.has_value();
    m_sliderSeek->setEnabled(hasMedia && m_durationSec > 0.0);
    m_btnBack5->setEnabled(hasMedia);
    m_btnFwd5->setEnabled(hasMedia);
    m_btnStop->setEnabled(hasMedia);
    m_btnTopStop->setEnabled(hasMedia);

    const bool canPlay = hasMedia && m_isPaused;
    const bool canPause = hasMedia && !m_isPaused;
    m_btnPlay->setEnabled(canPlay);
    m_btnTopPlay->setEnabled(canPlay);
    m_btnPause->setEnabled(canPause);
    m_btnTopPause->setEnabled(canPause);
}

void MainWindow::onShowInFolder(const QString& filePath) {
    const QString cleaned = QDir::cleanPath(filePath);
    const QFileInfo fi(cleaned);
    const QString absFile = QDir::toNativeSeparators(fi.absoluteFilePath());
    const QString absDir = QDir::toNativeSeparators(fi.absolutePath());

    if (!fi.exists()) {
        if (QDir(fi.absolutePath()).exists()) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
            statusBar()->showMessage(QStringLiteral("文件已不存在，已为您打开所在目录：%1").arg(absDir), 5000);
        } else {
            QMessageBox::warning(this, QStringLiteral("无法定位"),
                                 QStringLiteral("找不到目标文件及其所在文件夹：\n%1").arg(absFile));
        }
        return;
    }

    if (fi.isDir()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absoluteFilePath()));
        return;
    }

#ifdef Q_OS_WIN
    // Primary: Win32 Shell API guarantees selecting the exact file inside its folder
    // (handles spaces, Chinese paths, commas, and reusing open Explorer windows reliably).
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool revealed = false;
    const std::wstring wFile = absFile.toStdWString();
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(wFile.c_str());
    if (pidl) {
        revealed = SUCCEEDED(SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0));
        ILFree(pidl);
    }
    if (SUCCEEDED(hrCo)) {
        CoUninitialize();
    }
    if (revealed) {
        statusBar()->showMessage(QStringLiteral("已在资源管理器定位：%1").arg(absFile), 4000);
        return;
    }

    // Fallback 1: ShellExecuteW with unquoted /select, and quoted file path
    const std::wstring params = QStringLiteral("/select,\"%1\"").arg(absFile).toStdWString();
    const HINSTANCE shellRc = ShellExecuteW(
        nullptr, L"open", L"explorer.exe", params.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(shellRc) > 32) {
        statusBar()->showMessage(QStringLiteral("已在资源管理器定位：%1").arg(absFile), 4000);
        return;
    }

    // Fallback 2: open the containing folder directly
    QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absolutePath()));
#endif
}

void MainWindow::updateTimelineZoomHud() {
    if (!m_lblZoom || !m_waveformWidget) return;
    const double z = std::max(1.0, m_waveformWidget->zoomFactor());
    const double visSec = m_waveformWidget->visibleWindowSec();

    QString zText;
    if (z >= 1000.0) {
        zText = QStringLiteral("%1k×").arg(z / 1000.0, 0, 'f', 1);
    } else if (z >= 100.0) {
        zText = QStringLiteral("%1x").arg(static_cast<int>(std::round(z)));
    } else {
        zText = QStringLiteral("%1x").arg(z, 0, 'f', 1);
    }

    QString spanText;
    if (z <= 1.01) {
        spanText = QStringLiteral("全片");
    } else if (visSec < 10.0) {
        spanText = QStringLiteral("%1s").arg(visSec, 0, 'f', 2);
    } else if (visSec < 60.0) {
        spanText = QStringLiteral("%1s").arg(visSec, 0, 'f', 1);
    } else {
        spanText = formatTimeShort(visSec);
    }
    m_lblZoom->setText(QStringLiteral("%1 · %2").arg(zText, spanText));

    if (m_sliderZoom) {
        const double maxZ = std::max(1.01, m_waveformWidget->maxZoomFactor());
        const int sliderVal = (z <= 1.001)
            ? 0
            : std::clamp(static_cast<int>(std::round(1000.0 * std::log(z) / std::log(maxZ))), 0, 1000);
        QSignalBlocker blk(m_sliderZoom);
        m_sliderZoom->setValue(sliderVal);
    }
}

void MainWindow::applyWorkspacePreset(WorkspaceLayoutPreset preset, bool persist) {
    if (m_leftPanel) m_leftPanel->setVisible(true);
    if (m_exportPanel) m_exportPanel->setVisible(true);
    if (m_actToggleLeftPanel) m_actToggleLeftPanel->setChecked(true);
    if (m_actToggleRightPanel) m_actToggleRightPanel->setChecked(true);

    const int totalW = std::max(960, m_upperSplit->width());
    const int totalH = std::max(560, m_mainVerticalSplit->height());

    if (preset == WorkspaceLayoutPreset::VideoFocus) {
        const int leftW = 220;
        const int rightW = 280;
        m_upperSplit->setSizes({leftW, std::max(400, totalW - leftW - rightW), rightW});
        m_mainVerticalSplit->setSizes({static_cast<int>(totalH * 0.80), static_cast<int>(totalH * 0.20)});
        const int ch = std::max(280, m_centerSplit->height());
        m_centerSplit->setSizes({static_cast<int>(ch * 0.82), static_cast<int>(ch * 0.18)});
        statusBar()->showMessage(QStringLiteral("已切换布局：视频大图预览优先（各边框仍可自由拖放微调）"), 4500);
    } else if (preset == WorkspaceLayoutPreset::AudioFocus) {
        const int leftW = 250;
        const int rightW = 320;
        m_upperSplit->setSizes({leftW, std::max(340, totalW - leftW - rightW), rightW});
        m_mainVerticalSplit->setSizes({static_cast<int>(totalH * 0.62), static_cast<int>(totalH * 0.38)});
        const int ch = std::max(260, m_centerSplit->height());
        m_centerSplit->setSizes({static_cast<int>(ch * 0.42), static_cast<int>(ch * 0.58)});
        statusBar()->showMessage(QStringLiteral("已切换布局：音频分析与波形精修（各边框仍可自由拖放微调）"), 4500);
    } else {
        const int leftW = 270;
        const int rightW = 340;
        m_upperSplit->setSizes({leftW, std::max(320, totalW - leftW - rightW), rightW});
        m_mainVerticalSplit->setSizes({static_cast<int>(totalH * 0.74), static_cast<int>(totalH * 0.26)});
        const int ch = std::max(260, m_centerSplit->height());
        const bool isAudio = (m_activeAsset && m_activeAsset->kind == MediaKind::Audio);
        m_centerSplit->setSizes(isAudio
                                    ? QList<int>{static_cast<int>(ch * 0.52), static_cast<int>(ch * 0.48)}
                                    : QList<int>{static_cast<int>(ch * 0.74), static_cast<int>(ch * 0.26)});
        statusBar()->showMessage(QStringLiteral("已恢复标准均衡工作区布局"), 4000);
    }

    if (persist) {
        saveWorkspaceLayout();
    }
}

void MainWindow::restoreWorkspaceLayout() {
    const AppConfig& cfg = AppSettings::instance().config();
    if (!cfg.windowGeometryBase64.isEmpty()) {
        restoreGeometry(QByteArray::fromBase64(cfg.windowGeometryBase64.toLatin1()));
    }
    bool restoredAny = false;
    if (!cfg.mainSplitStateBase64.isEmpty()) {
        restoredAny |= m_mainVerticalSplit->restoreState(
            QByteArray::fromBase64(cfg.mainSplitStateBase64.toLatin1()));
    }
    if (!cfg.upperSplitStateBase64.isEmpty()) {
        restoredAny |= m_upperSplit->restoreState(
            QByteArray::fromBase64(cfg.upperSplitStateBase64.toLatin1()));
    }
    if (!cfg.centerSplitStateBase64.isEmpty()) {
        restoredAny |= m_centerSplit->restoreState(
            QByteArray::fromBase64(cfg.centerSplitStateBase64.toLatin1()));
        m_userAdjustedCenterSplit = true;
    }
    m_layoutRestored = restoredAny;
    if (m_actToggleLeftPanel && m_leftPanel) {
        const QSignalBlocker blocker(m_actToggleLeftPanel);
        m_actToggleLeftPanel->setChecked(!m_leftPanel->isHidden());
    }
    if (m_actToggleRightPanel && m_exportPanel) {
        const QSignalBlocker blocker(m_actToggleRightPanel);
        m_actToggleRightPanel->setChecked(!m_exportPanel->isHidden());
    }
}

void MainWindow::saveWorkspaceLayout() const {
    if (!m_mainVerticalSplit || !m_upperSplit || !m_centerSplit) {
        return;
    }
    AppSettings::instance().updateLayoutStates(
        QString::fromLatin1(saveGeometry().toBase64()),
        QString::fromLatin1(m_mainVerticalSplit->saveState().toBase64()),
        QString::fromLatin1(m_upperSplit->saveState().toBase64()),
        QString::fromLatin1(m_centerSplit->saveState().toBase64()));
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_queueMgr.activeCount() > 0) {
        const auto ans = QMessageBox::question(
            this,
            QStringLiteral("确认退出"),
            QStringLiteral("当前仍有 %1 个处理任务正在进行，确定中止并退出吗？（未完成任务将在下次启动时自动恢复）")
                .arg(m_queueMgr.activeCount()),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (ans != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }

    saveWorkspaceLayout();
    m_silenceDetector.cancel();
    m_waveExtractor.cancel();
    m_refWaveExtractor.cancel();
    m_pcmProvider.close();
    m_queueMgr.cancelAllAndWait();
    QThreadPool::globalInstance()->waitForDone(3000);
    if (m_mpvWidget) {
        m_mpvWidget->shutdown();
    }
    event->accept();
}

void MainWindow::resetTimelineHistory() {
    m_timelineUndoStack.clear();
    m_timelineRedoStack.clear();
    updateTimelineHistoryButtons();
    updateTimelineSelectionInfo();
}

void MainWindow::updateTimelineHistoryButtons() {
    if (m_btnTimelineUndo) m_btnTimelineUndo->setEnabled(!m_timelineUndoStack.empty());
    if (m_btnTimelineRedo) m_btnTimelineRedo->setEnabled(!m_timelineRedoStack.empty());
}

void MainWindow::updateTimelineSelectionInfo() {
    const auto& segs = m_waveformWidget->segmentMarkers();
    const QString selId = m_waveformWidget->selectedMarkerId();
    int selIdx = -1;
    for (int i = 0; i < static_cast<int>(segs.size()); ++i) {
        if (segs[static_cast<std::size_t>(i)].id == selId) {
            selIdx = i;
            break;
        }
    }
    const bool hasSel = (selIdx >= 0);
    const int nSegs = static_cast<int>(segs.size());
    const bool hasContiguousWithNext = hasSel && (selIdx + 1 < nSegs) &&
                                       timeline::areSegmentsContiguous(segs[static_cast<std::size_t>(selIdx)],
                                                                       segs[static_cast<std::size_t>(selIdx + 1)]);
    bool anyAdjacent = false;
    for (int i = 0; i + 1 < nSegs; ++i) {
        if (timeline::areSegmentsContiguous(segs[static_cast<std::size_t>(i)],
                                            segs[static_cast<std::size_t>(i + 1)])) {
            anyAdjacent = true;
            break;
        }
    }

    if (m_actSegDup) m_actSegDup->setEnabled(hasSel);
    if (m_actSegMute) m_actSegMute->setEnabled(hasSel);
    if (m_actSegMoveUp) m_actSegMoveUp->setEnabled(hasSel && selIdx > 0);
    if (m_actSegMoveDown) m_actSegMoveDown->setEnabled(hasSel && selIdx + 1 < nSegs);
    if (m_actSegExportOne) m_actSegExportOne->setEnabled(hasSel);
    if (m_btnTimelineTrimLeft) m_btnTimelineTrimLeft->setEnabled(hasSel);
    if (m_btnTimelineTrimRight) m_btnTimelineTrimRight->setEnabled(hasSel);
    if (m_actMergeNext) m_actMergeNext->setEnabled(hasContiguousWithNext);
    if (m_actMergeAllAdjacent) m_actMergeAllAdjacent->setEnabled(anyAdjacent);
    if (m_actMergeRenderReload) m_actMergeRenderReload->setEnabled(m_activeAsset.has_value() && !segs.empty());
    if (m_actMergeExport) m_actMergeExport->setEnabled(m_activeAsset.has_value() && !segs.empty());
    if (m_btnTimelineMerge) m_btnTimelineMerge->setEnabled(m_activeAsset.has_value() && (nSegs >= 1));

    const double totalKeptDur = timeline::computeTotalSegmentsDuration(segs);

    if (m_lblTimelineSelection) {
        if (hasSel) {
            const auto& seg = segs[static_cast<std::size_t>(selIdx)];
            const QString mTag = seg.muted ? QStringLiteral(" [静音]") : QString();
            m_lblTimelineSelection->setText(
                QStringLiteral("已选 #%1 %2%3 [%4 → %5 · %6s]  |  共 %7 段 (累计 %8s)")
                    .arg(selIdx + 1)
                    .arg(seg.label.isEmpty() ? QStringLiteral("片段") : seg.label,
                         mTag,
                         formatTimeShort(seg.startSec),
                         formatTimeShort(seg.endSec))
                    .arg(seg.endSec - seg.startSec, 0, 'f', 2)
                    .arg(nSegs)
                    .arg(totalKeptDur, 0, 'f', 2));
            m_lblTimelineSelection->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 11px; font-weight: 600;"));
        } else if (!segs.empty()) {
            m_lblTimelineSelection->setText(
                QStringLiteral("时间轴保留 %1 个片段（累计 %2s）：点击上方胶囊选中可继续剪辑，或点「合并分段」合并成整轨")
                    .arg(nSegs)
                    .arg(totalKeptDur, 0, 'f', 2));
            m_lblTimelineSelection->setStyleSheet(QStringLiteral("color: #2dd4bf; font-size: 11px; font-weight: 500;"));
        } else {
            m_lblTimelineSelection->setText(
                QStringLiteral("多轨时间轴：框选后「切分选区(X)」或红线处「分割(S)」拆段，再合并、裁剪或删段"));
            m_lblTimelineSelection->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px; font-weight: 500;"));
        }
    }
}

void MainWindow::commitTimelineEdit(std::vector<SegmentMarker> newMarkers,
                                    std::vector<SubtitleSegment> newSubs,
                                    bool subsChanged,
                                    const QString& selectedId,
                                    const QString& statusText) {
    TimelineEditSnapshot prev;
    prev.markers = m_waveformWidget->segmentMarkers();
    prev.subtitles = m_workbenchSubtitles;
    prev.selectedSegmentId = m_waveformWidget->selectedMarkerId();
    m_timelineUndoStack.push_back(std::move(prev));
    if (m_timelineUndoStack.size() > 30) {
        m_timelineUndoStack.erase(m_timelineUndoStack.begin());
    }
    m_timelineRedoStack.clear();

    m_waveformWidget->setSegmentMarkers(newMarkers);
    m_waveformWidget->setSelectedMarkerId(selectedId);
    m_exportPanel->setSelectedSegmentId(selectedId);
    if (subsChanged) {
        applyWorkbenchSubtitles(newSubs);
    }
    updateTimelineHistoryButtons();
    updateTimelineSelectionInfo();
    if (!statusText.isEmpty()) {
        statusBar()->showMessage(statusText, 5000);
    }
}

void MainWindow::onTimelineSplitAt(double splitSec) {
    if (!m_activeAsset || !m_activeAsset->hasAudio) return;
    auto segs = m_waveformWidget->segmentMarkers();
    if (!timeline::splitSegmentsAt(segs, splitSec, m_activeAsset->durationSec)) {
        statusBar()->showMessage(QStringLiteral("无法在边界外极近处分割（每段需至少 0.05 秒）"), 3500);
        return;
    }
    QString focusId;
    for (const auto& s : segs) {
        if (std::abs(s.startSec - splitSec) < 1e-4) {
            focusId = s.id;
            break;
        }
    }
    const int newCount = static_cast<int>(segs.size());
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, focusId,
                       QStringLiteral("已在 %1 分割时间轴片段 (当前共 %2 段)")
                           .arg(formatTimeShort(splitSec))
                           .arg(newCount));
}

void MainWindow::onTimelineSplitSelection() {
    if (!m_activeAsset || !m_activeAsset->hasAudio) return;
    const ClipRegion clip = m_waveformWidget->clipRegion();
    if (!clip.enabled || clip.endSec <= clip.startSec + timeline::kMinSegmentDurationSec) {
        statusBar()->showMessage(QStringLiteral("请先在声波上拖拽选中一段区域，再点「切分选区(X)」拆分为多段"), 4500);
        return;
    }
    auto segs = m_waveformWidget->segmentMarkers();
    QString focusId;
    if (!timeline::splitSegmentsByRange(segs, clip.startSec, clip.endSec, m_activeAsset->durationSec, &focusId)) {
        statusBar()->showMessage(QStringLiteral("选区起止点均已贴合现有分段边界，无需再切分"), 3500);
        return;
    }

    ClipRegion cleared = clip;
    cleared.enabled = false;
    m_waveformWidget->setClipRegion(cleared);
    onClipRegionChanged(cleared);

    const int newCount = static_cast<int>(segs.size());
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, focusId,
                       QStringLiteral("已按选区 [%1 → %2] 切分为 %3 个独立片段，可继续单击各段裁剪、分割、静音或删除")
                           .arg(formatTimeShort(clip.startSec), formatTimeShort(clip.endSec))
                           .arg(newCount));
}

void MainWindow::onTimelineCropSelection() {
    if (!m_activeAsset || !m_activeAsset->hasAudio) return;
    const ClipRegion clip = m_waveformWidget->clipRegion();
    if (!clip.enabled || clip.endSec <= clip.startSec + timeline::kMinSegmentDurationSec) {
        statusBar()->showMessage(QStringLiteral("请先在声波上拖拽选中需要保留的区间，或按 I / O 设定起终点"), 4000);
        return;
    }
    auto segs = m_waveformWidget->segmentMarkers();
    QString trimmedId;
    if (segs.size() >= 2) {
        // Prefer trimming only the containing segment so sibling parts stay preserved!
        const QString preferredId = m_waveformWidget->selectedMarkerId();
        for (const auto& s : segs) {
            if (s.id == preferredId &&
                clip.startSec >= s.startSec - 0.02 &&
                clip.endSec <= s.endSec + 0.02) {
                trimmedId = s.id;
                break;
            }
        }
        if (trimmedId.isEmpty()) {
            for (const auto& s : segs) {
                if (clip.startSec >= s.startSec - 0.02 && clip.endSec <= s.endSec + 0.02) {
                    trimmedId = s.id;
                    break;
                }
            }
        }
    }

    bool ok = false;
    QString selId;
    QString msg;
    if (!trimmedId.isEmpty()) {
        ok = timeline::trimSingleSegmentToRange(segs, trimmedId, clip.startSec, clip.endSec);
        selId = trimmedId;
        msg = QStringLiteral("已仅裁剪所在片段至 [%1 → %2]（其余分段均已保留）")
                  .arg(formatTimeShort(clip.startSec), formatTimeShort(clip.endSec));
    } else {
        ok = timeline::cropSegmentsToRange(segs, clip.startSec, clip.endSec, m_activeAsset->durationSec);
        selId = segs.empty() ? QString() : segs.front().id;
        msg = QStringLiteral("已裁剪仅保留选区 [%1 → %2]")
                  .arg(formatTimeShort(clip.startSec), formatTimeShort(clip.endSec));
    }
    if (!ok) {
        statusBar()->showMessage(QStringLiteral("选区与当前分段一致或过短，无需裁剪"), 3000);
        return;
    }

    ClipRegion cleared = clip;
    cleared.enabled = false;
    m_waveformWidget->setClipRegion(cleared);
    onClipRegionChanged(cleared);

    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, selId, msg);
}

void MainWindow::onTimelineCropGlobalSelection() {
    if (!m_activeAsset || !m_activeAsset->hasAudio) return;
    const ClipRegion clip = m_waveformWidget->clipRegion();
    if (!clip.enabled || clip.endSec <= clip.startSec + timeline::kMinSegmentDurationSec) {
        return;
    }
    auto segs = m_waveformWidget->segmentMarkers();
    if (!timeline::cropSegmentsToRange(segs, clip.startSec, clip.endSec, m_activeAsset->durationSec)) {
        return;
    }
    const QString selId = segs.empty() ? QString() : segs.front().id;
    ClipRegion cleared = clip;
    cleared.enabled = false;
    m_waveformWidget->setClipRegion(cleared);
    onClipRegionChanged(cleared);

    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, selId,
                       QStringLiteral("已全局裁剪仅保留选区 [%1 → %2]")
                           .arg(formatTimeShort(clip.startSec), formatTimeShort(clip.endSec)));
}

void MainWindow::onTimelineDeleteSelection() {
    if (!m_activeAsset || !m_activeAsset->hasAudio) return;
    const ClipRegion clip = m_waveformWidget->clipRegion();
    if (clip.enabled && clip.endSec > clip.startSec + timeline::kMinSegmentDurationSec) {
        auto segs = m_waveformWidget->segmentMarkers();
        if (!timeline::deleteRangeFromSegments(segs, clip.startSec, clip.endSec, m_activeAsset->durationSec)) {
            statusBar()->showMessage(QStringLiteral("选中区间内无有效保留片段可删"), 3500);
            return;
        }
        ClipRegion cleared = clip;
        cleared.enabled = false;
        m_waveformWidget->setClipRegion(cleared);
        onClipRegionChanged(cleared);

        const QString selId = segs.empty() ? QString() : segs.front().id;
        const int segCount = static_cast<int>(segs.size());
        commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, selId,
                           QStringLiteral("已删除区间 [%1 → %2]，当前保留 %3 个片段")
                               .arg(formatTimeShort(clip.startSec), formatTimeShort(clip.endSec))
                               .arg(segCount));
        return;
    }

    const QString selId = m_waveformWidget->selectedMarkerId();
    if (!selId.isEmpty()) {
        onTimelineDeleteSegment(selId);
    } else {
        statusBar()->showMessage(QStringLiteral("请先框选需要删除的声波区间，或单击选中要删除的时间轴分段"), 4000);
    }
}

void MainWindow::onTimelineDeleteSegment(const QString& segmentId) {
    if (!m_activeAsset || segmentId.isEmpty()) return;
    auto segs = m_waveformWidget->segmentMarkers();
    if (!timeline::removeSegmentById(segs, segmentId)) {
        return;
    }
    const QString nextId = segs.empty() ? QString() : segs.front().id;
    const int count = static_cast<int>(segs.size());
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, nextId,
                       QStringLiteral("已从时间轴删除选定分段，剩余 %1 段").arg(count));
}

void MainWindow::onTimelineMoveSegment(const QString& segmentId, int delta) {
    if (!m_activeAsset || segmentId.isEmpty()) return;
    auto segs = m_waveformWidget->segmentMarkers();
    int foundIdx = -1;
    for (int i = 0; i < static_cast<int>(segs.size()); ++i) {
        if (segs[static_cast<std::size_t>(i)].id == segmentId) {
            foundIdx = i;
            break;
        }
    }
    if (!timeline::moveSegmentOrder(segs, foundIdx, delta)) {
        return;
    }
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, segmentId,
                       delta < 0 ? QStringLiteral("已将该分段顺序上移")
                                 : QStringLiteral("已将该分段顺序下移"));
}

void MainWindow::onTimelineRenameSegment(const QString& segmentId, const QString& newLabel) {
    if (segmentId.isEmpty() || newLabel.trimmed().isEmpty()) return;
    auto segs = m_waveformWidget->segmentMarkers();
    bool modified = false;
    for (auto& s : segs) {
        if (s.id == segmentId) {
            s.label = newLabel.trimmed();
            modified = true;
            break;
        }
    }
    if (modified) {
        commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, segmentId,
                           QStringLiteral("已重命名时间轴分段为「%1」").arg(newLabel.trimmed()));
    }
}

void MainWindow::onTimelineReset() {
    if (m_waveformWidget->segmentMarkers().empty()) return;
    commitTimelineEdit({}, m_workbenchSubtitles, false, QString(),
                       QStringLiteral("已清除全部时间轴分段标记 (可 Ctrl+Z 恢复)"));
}

void MainWindow::onTimelineUndo() {
    if (m_timelineUndoStack.empty()) return;
    TimelineEditSnapshot redoSnap;
    redoSnap.markers = m_waveformWidget->segmentMarkers();
    redoSnap.subtitles = m_workbenchSubtitles;
    redoSnap.selectedSegmentId = m_waveformWidget->selectedMarkerId();
    m_timelineRedoStack.push_back(std::move(redoSnap));

    const TimelineEditSnapshot snap = m_timelineUndoStack.back();
    m_timelineUndoStack.pop_back();
    m_waveformWidget->setSegmentMarkers(snap.markers);
    m_waveformWidget->setSelectedMarkerId(snap.selectedSegmentId);
    m_exportPanel->setSelectedSegmentId(snap.selectedSegmentId);
    updateTimelineHistoryButtons();
    statusBar()->showMessage(QStringLiteral("已撤销上一步时间轴编辑"), 3000);
}

void MainWindow::onTimelineRedo() {
    if (m_timelineRedoStack.empty()) return;
    TimelineEditSnapshot undoSnap;
    undoSnap.markers = m_waveformWidget->segmentMarkers();
    undoSnap.subtitles = m_workbenchSubtitles;
    undoSnap.selectedSegmentId = m_waveformWidget->selectedMarkerId();
    m_timelineUndoStack.push_back(std::move(undoSnap));

    const TimelineEditSnapshot snap = m_timelineRedoStack.back();
    m_timelineRedoStack.pop_back();
    m_waveformWidget->setSegmentMarkers(snap.markers);
    m_waveformWidget->setSelectedMarkerId(snap.selectedSegmentId);
    m_exportPanel->setSelectedSegmentId(snap.selectedSegmentId);
    updateTimelineHistoryButtons();
    updateTimelineSelectionInfo();
    statusBar()->showMessage(QStringLiteral("已重做时间轴编辑"), 3000);
}

void MainWindow::onTimelineTrimSegmentEdge(const QString& segmentId, bool trimStart, double timeSec) {
    if (!m_activeAsset || segmentId.isEmpty()) return;
    auto segs = m_waveformWidget->segmentMarkers();
    if (!timeline::trimSegmentEdgeToTime(segs, segmentId, trimStart, timeSec)) {
        statusBar()->showMessage(QStringLiteral("红线需位于所选片段内部才可裁剪其边界"), 3500);
        return;
    }
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, segmentId,
                       trimStart
                           ? QStringLiteral("已将该分段起点裁剪至 %1").arg(formatTimeShort(timeSec))
                           : QStringLiteral("已将该分段终点裁剪至 %1").arg(formatTimeShort(timeSec)));
}

void MainWindow::onTimelineDuplicateSegment(const QString& segmentId) {
    if (!m_activeAsset || segmentId.isEmpty()) return;
    auto segs = m_waveformWidget->segmentMarkers();
    QString copyId;
    if (!timeline::duplicateSegmentById(segs, segmentId, &copyId)) {
        return;
    }
    const int newCount = static_cast<int>(segs.size());
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, copyId,
                       QStringLiteral("已复制分段至时间轴（当前共 %1 段）").arg(newCount));
}

void MainWindow::onTimelineToggleMuteSegment(const QString& segmentId) {
    if (!m_activeAsset || segmentId.isEmpty()) return;
    auto segs = m_waveformWidget->segmentMarkers();
    bool nowMuted = false;
    if (!timeline::toggleMuteSegmentById(segs, segmentId, &nowMuted)) {
        return;
    }
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, segmentId,
                       nowMuted ? QStringLiteral("已将该分段设为保留时长静音")
                                : QStringLiteral("已取消该分段静音"));
}

void MainWindow::onExportSingleSegment(const QString& segmentId) {
    if (!m_activeAsset || segmentId.isEmpty()) return;
    for (const auto& seg : m_waveformWidget->segmentMarkers()) {
        if (seg.id != segmentId) continue;
        if (seg.endSec <= seg.startSec + timeline::kMinSegmentDurationSec) return;

        TranscodePreset preset = m_exportPanel->buildPreset();
        const bool wantVideo = (m_activeAsset->kind == MediaKind::Video &&
                                preset.exportMode != ExportMode::AudioOnly &&
                                preset.exportMode != ExportMode::ConcatKeepAudio);
        preset.exportMode = wantVideo ? ExportMode::ConcatKeepVideo : ExportMode::ConcatKeepAudio;
        preset.keepSegments = {seg};
        preset.clip = {};
        preset.segmentCrossfadeSec = 0.0;

        ConvertTask task;
        task.assetId = m_activeAsset->id;
        task.sourcePath = m_activeAsset->filePath;
        task.sourceName = QStringLiteral("%1 [%2]").arg(m_activeAsset->fileName, seg.label);
        task.preset = preset;
        task.expectedDurationSec = seg.endSec - seg.startSec;

        QSet<QString> reserved;
        for (const auto& ex : m_queueMgr.tasks()) {
            if (ex.status == TaskStatus::Queued || ex.status == TaskStatus::Running) {
                reserved.insert(QDir::cleanPath(ex.outputPath));
            }
        }
        task.outputPath = TranscodeQueueManager::resolveFinalOutputPath(*m_activeAsset, preset, reserved);
        m_singleImmediateTaskIds.insert(task.taskId);
        m_queueMgr.enqueueTasks({task});
        m_leftPanel->switchToQueueTab();
        statusBar()->showMessage(
            QStringLiteral("已单独加入导出分段「%1」→ %2").arg(seg.label, task.outputPath), 5000);
        return;
    }
}

void MainWindow::onSmartMergeTimeline() {
    if (!m_activeAsset) return;
    const auto& segs = m_waveformWidget->segmentMarkers();
    if (segs.empty()) {
        statusBar()->showMessage(QStringLiteral("当前尚无分段，请先分割或切分选区后再执行合并"), 3500);
        return;
    }

    const QString selId = m_waveformWidget->selectedMarkerId();
    for (int i = 0; i + 1 < static_cast<int>(segs.size()); ++i) {
        if (segs[static_cast<std::size_t>(i)].id == selId &&
            timeline::areSegmentsContiguous(segs[static_cast<std::size_t>(i)],
                                            segs[static_cast<std::size_t>(i + 1)])) {
            onMergeSegmentWithNext(selId);
            return;
        }
    }

    QMessageBox msgBox(this);
    msgBox.setWindowTitle(QStringLiteral("合并保留的时间轴片段"));
    msgBox.setText(QStringLiteral("当前保留 %1 个非连续片段（总计 %2 秒，中间存在已删减间隔或自定义顺序）。\n请选择合并方式：")
                       .arg(segs.size())
                       .arg(timeline::computeTotalSegmentsDuration(segs), 0, 'f', 2));
    QPushButton* btnReload = msgBox.addButton(QStringLiteral("合并并载入当前工作台继续剪辑"), QMessageBox::AcceptRole);
    QPushButton* btnExportOnly = msgBox.addButton(QStringLiteral("直接拼合导出为成品"), QMessageBox::ActionRole);
    msgBox.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    msgBox.setDefaultButton(btnReload);
    msgBox.exec();

    if (msgBox.clickedButton() == btnReload) {
        onRenderMergeAndReload();
    } else if (msgBox.clickedButton() == btnExportOnly) {
        const ExportMode targetMode = (m_activeAsset->kind == MediaKind::Video)
                                          ? ExportMode::ConcatKeepVideo
                                          : ExportMode::ConcatKeepAudio;
        m_exportPanel->setExportMode(targetMode);
        onExportCurrentRequested();
    }
}

void MainWindow::onMergeSegmentWithNext(const QString& segmentId) {
    if (!m_activeAsset || segmentId.isEmpty()) return;
    auto segs = m_waveformWidget->segmentMarkers();
    if (!timeline::mergeSegmentWithNext(segs, segmentId)) {
        // Not contiguous -> guide user toward full render-merge!
        if (segs.size() >= 2) {
            onSmartMergeTimeline();
        } else {
            statusBar()->showMessage(QStringLiteral("请先选中一个与下一段紧密相邻的分段后再合并"), 3500);
        }
        return;
    }
    const int newCount = static_cast<int>(segs.size());
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, segmentId,
                       QStringLiteral("已消除切缝并与下一段合并为整段（当前共 %1 段）").arg(newCount));
}

void MainWindow::onMergeAllAdjacentSegments() {
    if (!m_activeAsset) return;
    auto segs = m_waveformWidget->segmentMarkers();
    const int merges = timeline::mergeAllAdjacentSegments(segs);
    if (merges <= 0) {
        statusBar()->showMessage(QStringLiteral("当前各分段之间均为已删除间隔或已合并，无需消缝"), 3500);
        return;
    }
    const QString selId = segs.empty() ? QString() : segs.front().id;
    commitTimelineEdit(std::move(segs), m_workbenchSubtitles, false, selId,
                       QStringLiteral("已合并 %1 处相邻切缝，当前共 %2 段（已删间隔保持不变）")
                           .arg(merges)
                           .arg(m_waveformWidget->segmentMarkers().size()));
}

void MainWindow::onRenderMergeAndReload() {
    if (!m_activeAsset) return;
    const auto segs = m_waveformWidget->segmentMarkers();
    if (segs.empty()) {
        statusBar()->showMessage(QStringLiteral("请先生成至少 1 个要合并的保留片段"), 3500);
        return;
    }

    TranscodePreset preset = m_exportPanel->buildPreset();
    const bool isVideo = (m_activeAsset->kind == MediaKind::Video &&
                          preset.exportMode != ExportMode::AudioOnly &&
                          preset.exportMode != ExportMode::ConcatKeepAudio);
    preset.exportMode = isVideo ? ExportMode::ConcatKeepVideo : ExportMode::ConcatKeepAudio;
    preset.keepSegments = segs;
    preset.clip = {};
    preset.conflictStrategy = ConflictStrategy::Rename;

    const QFileInfo srcInfo(m_activeAsset->filePath);
    const QString outDir = preset.outputDir.isEmpty() ? srcInfo.absolutePath() : preset.outputDir;
    QDir().mkpath(outDir);
    const QString ext = isVideo ? QStringLiteral("mp4") : formatExtension(preset.format);
    QSet<QString> reserved;
    for (const auto& ex : m_queueMgr.tasks()) {
        if (ex.status == TaskStatus::Queued || ex.status == TaskStatus::Running) {
            reserved.insert(QDir::cleanPath(ex.outputPath));
        }
    }
    QString outPath = QDir(outDir).filePath(QStringLiteral("%1_merged.%2").arg(srcInfo.completeBaseName(), ext));
    int seq = 1;
    while (QFileInfo::exists(outPath) || reserved.contains(QDir::cleanPath(outPath))) {
        outPath = QDir(outDir).filePath(QStringLiteral("%1_merged_(%2).%3").arg(srcInfo.completeBaseName()).arg(seq++).arg(ext));
    }

    ConvertTask task;
    task.assetId = m_activeAsset->id;
    task.sourcePath = m_activeAsset->filePath;
    task.sourceName = QStringLiteral("%1 [合并 %2 段]").arg(m_activeAsset->fileName).arg(segs.size());
    task.preset = preset;
    task.outputPath = outPath;
    task.expectedDurationSec = timeline::computeTotalSegmentsDuration(segs);

    PendingMergeReload pending;
    pending.sourceAssetId = m_activeAsset->id;
    if (m_btnTimelineSyncSub && m_btnTimelineSyncSub->isChecked() && !m_workbenchSubtitles.empty()) {
        pending.remappedSubtitles = timeline::remapSubtitlesToTimelineSegments(segs, m_workbenchSubtitles);
        pending.hasSubtitles = !pending.remappedSubtitles.empty();
    }
    m_pendingMergeReloads.insert(task.taskId, std::move(pending));
    m_queueMgr.enqueueTasks({task});
    statusBar()->showMessage(QStringLiteral("正在渲染合并 %1 个保留片段，完成后将自动载入新时间轴...").arg(segs.size()), 6000);
}

void MainWindow::onTimelineInitializeBaseline() {
    if (!m_activeAsset || m_activeAsset->durationSec <= timeline::kMinSegmentDurationSec) return;
    auto base = timeline::ensureBaselineTimeline({}, m_activeAsset->durationSec);
    const QString selId = base.empty() ? QString() : base.front().id;
    commitTimelineEdit(std::move(base), m_workbenchSubtitles, false, selId,
                       QStringLiteral("已初始化完整时间轴为单一段落 [00:00 → %1]")
                           .arg(formatTimeShort(m_activeAsset->durationSec)));
}

} // namespace mm
