# 本地多媒体工作台软件设计文档（C++ 原生架构版）

> **文档状态**：架构重构定稿（V2.0）  
> **技术栈**：`C++20 + Qt 6 (Widgets + OpenGL) + libmpv + FFmpeg (libav* C API + ffmpeg CLI)`  
> **核心定位**：基于全原生 C++ 桌面架构打造的高性能本地多媒体工作台，集全格式硬解播放、高精度声波可视化与进度联动、实时 FFT 频谱分析、声波区间裁剪及有界并发批量视频转音频于一体。

---

## 1. 项目概述与需求分析

### 1.1 背景与设计目标
针对本地大体积音视频预览、声波剖析与格式转换需求，采用全原生 C++ 桌面架构，彻底摆脱浏览器内核（HTML5 `<video>` / WebView）在编码格式支持、内存占用与跨进程媒体流上的限制，实现**毫秒级冷启动、4K 全格式硬件解码直出、低内存峰值与高精度音画波形同步**。

### 1.2 功能需求矩阵

| 优先级 | 模块 | 功能点 | 详细说明 |
| :--- | :--- | :--- | :--- |
| **P0** | **媒体导入** | 视频 / 音频导入 | 支持拖拽导入与原生系统文件弹窗多选；通吃几乎所有主流与冷门封装（MP4/MKV/MOV/AVI/WebM/FLV/TS）及音频格式（MP3/WAV/AAC/FLAC/OGG/M4A/OPUS/WMA） |
| **P0** | **媒体探测** | `libavformat` 秒级探测 | 进程内调用 FFmpeg C API 探测容器格式、时长、视频编码/分辨率/帧率及全部音频流元数据；精准识别纯无声视频（无音轨） |
| **P0** | **双态播放器** | `libmpv` 硬解播放 | 导入视频时通过 OpenGL 纹理零拷贝渲染画面并同步显示声波；导入纯音频时切换为音频信息舞台 + 大尺寸实时频谱；支持倍速（0.5x~2.0x）、音量/静音、多音轨实时切换 |
| **P0** | **静态声波可视化** | 全轨波形与进度联动 | 基于 `libavcodec` + `libswresample` 在后台线程池流式提取降采样 Peak 金字塔与磁盘缓存；支持 1x~50x 缩放、Minimap 缩略导航、点击/拖拽波形精确 Seek |
| **P0** | **视频转音频** | 格式转换与参数定制 | 支持导出 MP3、WAV、AAC(M4A)、FLAC、OGG/OPUS；支持音轨选择、采样率、比特率、声道数、响度标准化及元数据保留 |
| **P1** | **实时声波/频谱** | 动态 FFT 与示波器 | 基于 `libav*` 滑动 PCM 预读窗口 + `pocketfft` 实时计算 60fps 对数频谱柱状图与时域示波器波形，并与 `libmpv` 时钟严格锁定 |
| **P1** | **声波区间裁剪** | 选区框选与片段导出 | 在静态波形轨道上拖拽框选 `[Start, End]` 时间区间，支持 `I/O` 快捷键打点、`libmpv` 原生 A-B 循环试听及毫秒级区间音频导出 |
| **P1** | **批量处理** | 有界并发转码队列 | 基于 `QThreadPool` + `QProcess` 管理多文件批量转换队列，支持进度/速率/ETA 实时解析、单任务取消、重名冲突策略与失败重试 |

### 1.3 非功能性性能目标
- **内存占用**：空载常驻内存 **< 60 MB**；导入并预览 4GB+ 高清长视频时，应用整体内存控制在 **150~250 MB** 以内。
- **渲染帧率**：波形缩放拖拽与实时频谱绘制稳定 **60 FPS**（单帧绘制耗时 < 8 ms）。
- **离线安全与稳定性**：100% 本地运行；FFmpeg C 指针全量使用 C++20 RAII 智能指针封装防泄漏；批量转码运行于隔离子进程，异常崩溃不影响主界面。

---

## 2. 技术栈选型与总体架构

### 2.1 核心组件分工决策

| 层级 | 选用技术 | 选型理由与职责边界 |
| :--- | :--- | :--- |
| **UI 框架** | **Qt 6 (Widgets + OpenGLWidgets)** | 纯 C++20 开发零 QML 桥接成本；原生支持 Windows HiDPI、中文排版、文件拖拽、系统对话框与 QSS 暗色专业工作台样式；`QOpenGLWidget` 直接承载 `libmpv` 视频渲染 |
| **构建与包管理** | **CMake 3.24+ / vcpkg (Manifest)** | 统一管理 `qtbase`、`ffmpeg`、`mpv` 依赖与 MSVC/MinGW 工具链配置 |
| **播放内核** | **`libmpv` (`mpv_render_context`)** | 内置全格式解码与硬件加速（D3D11VA/DXVA2/NVDEC/VAAPI），支持精确 Seek、倍速不变调、多音轨切换与原生 A-B Loop |
| **进程内媒体引擎** | **FFmpeg C API (`libavformat/codec/swresample`)** | 负责**高速元数据探测**、**流式声波 Peak 提取**及**实时频谱用滑动 PCM 预读窗**，避免批量导入和波形提取时频繁启动外部进程 |
| **转码执行引擎** | **`ffmpeg` CLI (`QProcess`)** | 负责**视频转音频与区间裁剪导出**；子进程隔离保证即使遇到异常损坏文件也不会拖垮主界面，且直接复用丰富的 `-af` 滤镜与 `-progress pipe:1` |
| **FFT 算法库** | **`pocketfft`（或 `kissfft`）** | 轻量级、许可友好（BSD），无外部构建负担，单帧 2048 点实数 FFT 耗时微秒级 |

### 2.2 总体分层与线程架构

```mermaid
flowchart TD
    subgraph UIThread["GUI 主线程 (Qt Main Thread)"]
        MainWin["MainWindow (媒体库 / 播放控制 / 参数面板 / 队列视图)"]
        MpvWidget["MpvVideoWidget (QOpenGLWidget + mpv_render_context)"]
        WaveWidget["WaveformWidget (双缓冲 QPixmap + 选区交互)"]
        SpecWidget["SpectrumWidget (60fps 实时频谱 / 示波器)"]
    end

    subgraph PlaybackCore["libmpv 内部线程"]
        MpvEngine["libmpv 播放核心 (硬解直出 / 时钟同步 / 音频输出)"]
    end

    subgraph WorkerPool["后台工作线程与进程池"]
        ProbeWorker["MediaProbeWorker (libavformat 并发探测)"]
        PeakWorker["WaveformExtractor (libavcodec + libswresample 流式降采样)"]
        PcmReader["AudioPcmWindowProvider (滑动 10s PCM RingBuffer)"]
        QueueMgr["TranscodeQueueManager (QThreadPool + QProcess)"]
    end

    subgraph Storage["本地存储与外部二进制"]
        DiskCache["Peak 二进制磁盘缓存 (.peaks)"]
        FFmpegCLI["ffmpeg.exe 隔离转码子进程"]
        MediaFiles["本地音视频与导出目录"]
    end

    MainWin --> MpvWidget
    MainWin --> WaveWidget
    MainWin --> SpecWidget
    MpvWidget <-->|"Render API / Property Observe"| MpvEngine
    MpvEngine -->|"同步 time-pos 与播放状态"| PcmReader
    PcmReader -->|"按时间读取 2048 采样切片"| SpecWidget
    MainWin -->|"提交探测任务"| ProbeWorker
    MainWin -->|"请求波形提取"| PeakWorker
    PeakWorker -->|"渐进式 chunkReady 信号"| WaveWidget
    PeakWorker <--> DiskCache
    MainWin -->|"入队转换任务"| QueueMgr
    QueueMgr -->|"启动与监控 (-progress pipe:1)"| FFmpegCLI
    ProbeWorker --> MediaFiles
    PeakWorker --> MediaFiles
    PcmReader --> MediaFiles
    MpvEngine --> MediaFiles
    FFmpegCLI --> MediaFiles
```

---

## 3. 核心模块详细设计

### 3.1 媒体导入与 `libavformat` 秒级探测模块
1. **文件接入**：支持 `QDragEnterEvent`/`QDropEvent` 拖入文件或文件夹遍历，以及 `QFileDialog::getOpenFileNames` 多选导入。
2. **进程内极速探测（`MediaProbe`）**：
   - 在 `QThreadPool` 中调用 `avformat_open_input` + `avformat_find_stream_info`（使用 UTF-8 路径，Windows 下自动处理宽字符路径）。
   - 解析容器格式名称、总时长（`fmtCtx->duration / AV_TIME_BASE`）、比特率。
   - 遍历 `fmtCtx->streams`：
     - 提取首个有效非封面视频流（排除 `AV_DISPOSITION_ATTACHED_PIC` MP3 封面图被误判为视频流！）记录分辨率、FPS（`av_guess_frame_rate`）与编码器名。
     - 提取全部 `AVMEDIA_TYPE_AUDIO` 流为 `audioTracks[]`，记录全局 `streamIndex`、音频流序号 `audioIndex`（用于 `-map 0:a:<audioIndex>`）、采样率、声道数、编码及 `metadata["language"]`/`metadata["title"]`。
   - **无音轨兜底**：若 `audioTracks.empty()`，置 `hasAudio = false`，主界面正常支持视频播放，同时在声波轨道提示「当前视频无音轨」并禁止其加入音频转换队列。

### 3.2 `libmpv` 嵌入式硬解播放与双态舞台

#### 为什么采用 `QOpenGLWidget` + `mpv_render_context` 而非 `--wid` 句柄嵌入？
使用原生子窗口句柄（`--wid`）会导致视频窗口浮在所有 Qt 控件上方，无法在其上叠加半透明时间码 HUD、加载提示或圆角边框，且在 Windows 多屏不同 DPI 缩放下极易错位。采用 `mpv_render_context` 将视频直接渲染至 Qt 的 OpenGL FBO，完美融入 Qt 控件树。

1. **初始化与核心约束**：
   - 启动 `QApplication` 后、调用 `mpv_create()` 前，**必须强制执行 `std::setlocale(LC_NUMERIC, "C")`**（`libmpv` API 明确要求数字小数点区域为 `C`，否则解析配置与浮点数会失败）。
   - 启用硬件解码：`mpv_set_option_string(mpv, "hwdec", "auto-safe")`；保持音高倍速：`mpv_set_option_string(mpv, "audio-pitch-correction", "yes")`。
   - 设置精确跳转与无阻塞缓存：`hr-seek=yes`、`keep-open=yes`（播完停留在最后一帧而非黑屏重置）。
2. **线程安全的渲染触发链路**：
   - `mpv_render_context_set_update_callback` 会在 `libmpv` 内部线程触发，回调内**严禁直接调用 OpenGL API**，必须通过 `QMetaObject::invokeMethod(widget, &MpvVideoWidget::onMpvUpdate, Qt::QueuedConnection)` 投递至 Qt 主线程调用 `update()`，随后在 `paintGL()` 中执行 `mpv_render_context_render`。
   - 通过 `mpv_observe_property` 监听 `time-pos`、`pause`、`duration`、`aid`（当前音轨）属性变化，借助 `mpv_set_wakeup_callback` 唤醒事件泵驱动 UI 游标更新。
3. **双态舞台切换（`QStackedWidget`）**：
   - **视频资产**：Page 0 展示 `MpvVideoWidget` 视频画面 + 底部可折叠紧凑实时频谱条。
   - **纯音频资产**：Page 1 展示音频专辑信息卡片（采样率/编码/比特率徽标、封面图若有）+ 放大的主视觉实时频谱/示波器视图，底层仍由 `libmpv`（`vid=no`）统一控制播放与 A-B 循环。
4. **A-B 区间循环试听**：
   - 启用选区循环后，直接设置 `libmpv` 原生属性 `ab-loop-a` 与 `ab-loop-b` 为 `[clip.startSec, clip.endSec]`，由播放器底层时钟无缝循环，零 JS/UI 轮询延迟。

### 3.3 静态全览声波流式提取与双缓冲渲染引擎

1. **后端流式 Peak 提取管道（`WaveformExtractor`）**：
   - **为何不存完整 PCM**：2 小时立体声 48kHz 音频解码为 `float` 需约 2.6GB 内存。本方案按每 **10ms 窗口（100 peaks/sec）** 实时统计 `[min, max]` 与 `rms`，1 小时音频的完整声波数据仅约 **2.8MB**（2 个 `float` 峰谷 + 1 个 `float` RMS）。
   - **提取流程**：
     1. 优先查本地缓存 `<AppData>/waveform_cache/<sha256(path)>_t<audioIndex>.peaks`：比对文件头中的 `fileSize` 与 `mtimeMs`，命中则 **< 5ms** 直接加载全部数据。
     2. 未命中时，在后台线程打开 `AVFormatContext`，仅启用目标音频流（对其他流设 `AVDISCARD_ALL` 跳过视频解码开销！）。
     3. 初始化 `SwrContext` 将任意采样率/声道/格式统一重采样输出为 **`8000 Hz / 单声道 / AV_SAMPLE_FMT_FLT`**。
     4. 每累计 80 个采样点（10ms）归约出 `(min, max, rms)`；每积攒 200 个 Peak 点（即 2 秒进度）发送一次 `chunkReady(offset, peaksChunk, rmsChunk)` 信号给 UI 增量绘制，支持用户提前取消任务（`std::atomic_bool` 标志位）。
     5. 提取完成后落盘至 `.peaks` 缓存，并受 LRU 清理器（上限 300MB）管理。

2. **前端双缓冲 `WaveformWidget` 与高精度交互**：
   - **双层绘制分离（保证 60fps）**：
     - **静态缓存层（`QPixmap m_cachedWave`）**：按 `devicePixelRatioF()` 创建高清离屏图像。仅当新 Peak 块到达、水平缩放倍数变化、时间视口平移或窗口 Resize 时重绘背景网格、时间刻度与波形包络（外层浅色 `[min, max]` + 内层亮色 `[-rms, +rms]`）。
     - **动态前景层（`paintEvent` 每次播放帧刷新）**：直接 `painter.drawPixmap(0, 0, m_cachedWave)` 贴图背景，再在其上叠加半透明 A-B 裁剪选区矩形、左右拖拽手柄及红色播放游标（Playhead）。
   - **LOD 降采样渲染**：根据当前像素宽度与可见时间窗口 `[viewStartSec, viewEndSec]` 计算每像素涵盖的 Peak 索引步长 `step`，单次重绘循环严格等于逻辑像素宽（约 1000~2500 次），百万级 Peak 数据亦可瞬间渲染。
   - **交互特性**：
     - 鼠标左键点击/拖动播放头或时间标尺：实时调用 `libmpv` `seek(t, "absolute+exact")`。
     - `Ctrl + 滚轮`：以鼠标光标所在时间点为锚点进行 `1x ~ 100x` 无级水平缩放，并联动上方全局 Minimap 缩略图视口框。
     - 在声波主区拖选或按 `I` / `O` 快捷键：生成/更新 `ClipRegion`，并同步修改右侧微调输入框 `HH:MM:SS.mmm`。

### 3.4 实时动态频谱与示波器（`libmpv` 时钟同步方案）

> **核心工程问题解决**：`libmpv` 直接把音频送入系统声卡驱动（WASAPI/CoreAudio），未在公有 API 暴露输出端 PCM 回调。如何在不拦截系统声卡混音器、不破坏硬件音画同步的前提下，精准拿到播放时刻对应的实时频谱？

**解决方案：基于 `libav*` 的滑动 PCM 预读环形缓冲（`AudioPcmWindowProvider`）**

```text
libmpv 播放时钟 (mpvTimeSec) ──▶ AudioPcmWindowProvider (后台轻量线程)
                                 │ 维护当前播放点前后约 12 秒的 44.1kHz 单声道 float 环形窗
                                 │ 内存仅占用: 44100 * 12 * 4 bytes ≈ 2.1 MB
                                 ▼
60fps 定时器 / QOpenGL/QPainter ──▶ 按 mpvTimeSec 精准切片 2048 帧 (46.4ms)
                                 ├──▶ 时域模式：直接绘制平滑示波器曲线
                                 └──▶ 频域模式：Hann 窗加权 -> pocketfft 实数 FFT
                                      -> 64 个对数频段 (20Hz~20kHz) + Peak Hold 帽回落
```

- **同步机制**：
  - `SpectrumWidget` 以 60fps 读取 `libmpv` 当前平滑推算时间 $t = t_{\text{lastMpv}} + (\text{now} - t_{\text{obs}}) \times \text{speed}$（仅在 `playing` 态推进）。
  - 向 `AudioPcmWindowProvider` 请求以 $t$ 为中心的 2048 个连续采样点：若 $t$ 落在当前预读窗内，无锁/短锁拷贝瞬间返回；若用户拖拽 Seek 跳出当前窗口，预读线程立即调用 `av_seek_frame` 跳转至 `t - 0.5s` 重新填充缓冲（耗时约 5~15ms）。
  - 优点：**完全不受播放倍速（0.5x~2.0x）和操作系统差异影响**，无论 Windows/macOS/Linux 都能获得零声卡延迟且丝滑精准的实时频谱与示波器画面，内存仅 ~2MB。

### 3.5 视频转音频与区间裁剪（`ffmpeg` CLI 隔离引擎）

1. **格式与编码配置映射**：

| 目标格式 | 容器扩展名 | `-c:a` 编码器 | 比特率 / 质量选项 | 元数据与封面 |
| :--- | :--- | :--- | :--- | :--- |
| **MP3** | `.mp3` | `libmp3lame` | `-b:a 128k/192k/320k` 或 VBR `-q:a 2` | `-map_metadata 0` + `-id3v2_version 3` |
| **WAV** | `.wav` | `pcm_s16le` / `pcm_s24le` | 无损非压缩 | `-map_metadata 0` |
| **AAC (M4A)** | `.m4a` | `aac` | `-b:a 128k/192k/256k/320k` | `-map_metadata 0` |
| **FLAC** | `.flac` | `flac` | `-compression_level 5` | `-map_metadata 0` |
| **OGG / OPUS** | `.ogg` / `.opus` | `libvorbis` / `libopus` | `-b:a 96k/128k/192k` | `-map_metadata 0` |

2. **精确区间裁剪命令构建**：
   当启用声波裁剪选区 `[startSec, endSec]` 时，计算 `durationSec = endSec - startSec`：
   ```text
   ffmpeg -y -ss <startSec> -i "<input_path>" -t <durationSec>
     -map 0:a:<audioIndex> -vn
     -c:a <codec> [-b:a <bitrate>] [-ar <sampleRate>] [-ac <channels>]
     [-af "loudnorm=I=-16:TP=-1.5:LRA=11[,afade=...]"]
     -map_metadata 0 -progress pipe:1 -nostats "<temp_output_path>"
   ```
   - **防陷阱设计**：将 `-ss` 置于 `-i` 之前配合 `-t <durationSec>`（而非 `-to`），兼顾快速关键帧 Seek 与裁剪总时长 100% 精准。
   - **原子写入保障**：先写入临时文件名 `<name>.part.<ext>`，子进程返回码为 `0` 且输出字节 > 0 后再原子重命名为正式目标文件，杜绝失败/取消后在输出目录留下半截损坏音频。

### 3.6 批量转换队列与状态机（`TranscodeQueueManager`）

- **有界并发调度**：使用维护 `activeWorkers` 计数的队列调度器（默认并发数 `std::clamp(QThread::idealThreadCount() / 2, 1, 4)`），每个活跃任务绑定一个 `QProcess`。
- **结构化进度解析**：读取 `QProcess::readyReadStandardOutput`（`-progress pipe:1`），解析 `out_time_us` 与 `speed`，结合预期总时长计算百分比与 ETA，同时收集 `stderr` 尾部日志用于失败诊断。
- **优雅取消**：用户点击取消正在运行的任务时，优先向 `QProcess` 的 `stdin` 写入 `"q\n"`（触发 FFmpeg 正常收尾退出），若 1.5 秒未退出则调用 `kill()` 强制结束并清理 `.part` 临时文件。

```mermaid
stateDiagram-v2
    [*] --> Queued: "加入转换队列"
    Queued --> Running: "调度器分配空闲并发槽位"
    Queued --> Cancelled: "用户移除等待中任务"
    Running --> Completed: "退出码 0 且重命名正式文件成功"
    Running --> Failed: "退出码非 0 / 源文件丢失 / 磁盘写入异常"
    Running --> Cancelled: "用户中止并终止 FFmpeg 进程"
    Failed --> Queued: "用户点击重试"
    Cancelled --> Queued: "用户重新入队"
    Completed --> [*]
```

---

## 4. 核心数据模型与 C++20 架构规范

### 4.1 核心领域模型（`core/MediaTypes.hpp`）

```cpp
#pragma once
#include <QString>
#include <QUuid>
#include <vector>
#include <optional>
#include <cstdint>

namespace mm {

enum class MediaKind { Video, Audio };

struct AudioTrackInfo {
    int streamIndex = -1;       // 容器内全局流索引
    int audioIndex = 0;         // 0:a:<audioIndex>
    QString codecName;          // e.g., "aac", "mp3", "ac3", "flac"
    int sampleRate = 0;
    int channels = 0;
    QString channelLayout;      // e.g., "stereo", "5.1"
    int64_t bitrateBps = 0;
    QString language;
    QString title;
};

struct VideoTrackInfo {
    int streamIndex = -1;
    QString codecName;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    int64_t bitrateBps = 0;
};

struct MediaAsset {
    QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString filePath;
    QString fileName;
    int64_t fileSize = 0;
    int64_t mtimeMs = 0;
    MediaKind kind = MediaKind::Video;
    QString formatName;
    double durationSec = 0.0;
    bool hasAudio = false;
    std::optional<VideoTrackInfo> videoTrack;
    std::vector<AudioTrackInfo> audioTracks;
};

struct PeakSample {
    float minVal = 0.0f;        // 范围 [-1.0, 1.0]
    float maxVal = 0.0f;        // 范围 [-1.0, 1.0]
    float rms = 0.0f;           // 范围 [0.0, 1.0]
};

struct WaveformData {
    QString assetId;
    int audioIndex = 0;
    int peaksPerSecond = 100;
    std::vector<PeakSample> samples;
    bool isComplete = false;
};

struct ClipRegion {
    bool enabled = false;
    double startSec = 0.0;
    double endSec = 0.0;
};

enum class AudioOutputFormat { MP3, WAV, AAC, FLAC, OGG, OPUS };
enum class ConflictStrategy { Rename, Overwrite, Skip };

struct TranscodePreset {
    AudioOutputFormat format = AudioOutputFormat::MP3;
    int audioIndex = 0;
    std::optional<int> bitrateKbps = 320;
    std::optional<int> sampleRate;          // std::nullopt = 保持原采样率
    std::optional<int> channels;            // std::nullopt = 保持原声道
    int wavBitDepth = 16;                   // 16 或 24
    bool normalizeLoudness = false;
    ClipRegion clip;
    QString outputDir;
    ConflictStrategy conflictStrategy = ConflictStrategy::Rename;
};

enum class TaskStatus { Queued, Running, Completed, Failed, Cancelled };

struct ConvertTask {
    QString taskId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString assetId;
    QString sourcePath;
    QString sourceName;
    QString outputPath;
    double expectedDurationSec = 0.0;
    TranscodePreset preset;
    TaskStatus status = TaskStatus::Queued;
    double progressPercent = 0.0;
    QString speedText;                      // e.g., "18.4x"
    std::optional<int> etaSeconds;
    QString errorMessage;
};

} // namespace mm
```

### 4.2 FFmpeg 与 `libmpv` C 资源 RAII 封装规范（`core/FFmpegRAII.hpp`）

严格禁止在业务层手动调用 `avformat_close_input` 或 `av_frame_free`，统一使用基于 `std::unique_ptr` 的定制删除器：

```cpp
#pragma once
#include <memory>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
}

namespace mm::raii {

struct AVFormatInputDeleter {
    void operator()(AVFormatContext* ctx) const noexcept {
        if (ctx) avformat_close_input(&ctx);
    }
};
struct AVCodecContextDeleter {
    void operator()(AVCodecContext* ctx) const noexcept {
        if (ctx) avcodec_free_context(&ctx);
    }
};
struct AVFrameDeleter {
    void operator()(AVFrame* frame) const noexcept {
        if (frame) av_frame_free(&frame);
    }
};
struct AVPacketDeleter {
    void operator()(AVPacket* pkt) const noexcept {
        if (pkt) av_packet_free(&pkt);
    }
};
struct SwrContextDeleter {
    void operator()(SwrContext* swr) const noexcept {
        if (swr) swr_free(&swr);
    }
};

using FormatCtxPtr = std::unique_ptr<AVFormatContext, AVFormatInputDeleter>;
using CodecCtxPtr  = std::unique_ptr<AVCodecContext, AVCodecContextDeleter>;
using FramePtr     = std::unique_ptr<AVFrame, AVFrameDeleter>;
using PacketPtr    = std::unique_ptr<AVPacket, AVPacketDeleter>;
using SwrCtxPtr    = std::unique_ptr<SwrContext, SwrContextDeleter>;

} // namespace mm::raii
```

### 4.3 核心交互时序图

```mermaid
sequenceDiagram
    actor User as "用户"
    participant UI as "Qt 主线程 UI"
    participant Probe as "MediaProbe (libavformat)"
    participant MPV as "libmpv + MpvVideoWidget"
    participant Wave as "WaveformExtractor (libav*)"
    participant PCM as "AudioPcmWindowProvider"
    participant CLI as "TranscodeQueue (ffmpeg CLI)"

    User->>UI: "拖入视频文件 (demo.mkv)"
    UI->>Probe: "异步探测流元数据"
    Probe-->>UI: "返回 MediaAsset (视频流 + 音轨列表)"

    par "并行加载硬解播放、静态波形与频谱缓冲"
        UI->>MPV: "mpv_command(loadfile, demo.mkv)"
        MPV-->>UI: "OpenGL FBO 零拷贝渲染首帧画面"
        UI->>Wave: "启动后台流式 Peak 提取"
        loop "avcodec + swresample 8kHz 归约"
            Wave-->>UI: "signal chunkReady -> 递增重绘双缓冲 QPixmap"
        end
        UI->>PCM: "预读当前位置 12s 滑动 PCM 窗"
    end

    User->>UI: "点击播放 / 拖动声波 / 快捷键 I-O 框选区间"
    UI->>MPV: "seek / 设置 ab-loop-a & ab-loop-b"
    loop "60fps 时钟联动渲染"
        MPV-->>UI: "通知当前 time-pos"
        UI->>PCM: "读取 time-pos 对应 2048 帧 PCM"
        UI->>UI: "pocketfft 计算频谱 + 更新声波游标"
    end

    User->>UI: "配置 MP3 320k + 仅导出选区 -> 启动转换"
    UI->>CLI: "入队 ConvertTask -> 启动 ffmpeg.exe"
    loop "解析 -progress pipe:1"
        CLI-->>UI: "刷新任务进度条、速率与 ETA"
    end
    CLI-->>UI: "原子重命名完成 -> 提示定位文件夹"
```

---

## 5. UI/UX 界面布局与交互设计

### 5.1 Qt Widgets 主窗口布局规划（Dark Studio QSS）

```text
+-----------------------------------------------------------------------------------+
| 工具栏: [导入媒体] [批量添加]   demo_4k.mkv (00:12:34 | HEVC 4K | AAC/AC3) [设置] |
+-------------------+---------------------------------------------+-----------------+
| 左侧面板 (Tab)    |            中央主舞台区 (QSplitter)         | 右侧导出面板    |
| [媒体库] [队列(2)]|   +-------------------------------------+   | 格式: [MP3    ] |
|                   |   |  QStackedWidget:                    |   | 音轨: [轨1 AAC] |
| > demo_4k.mkv     |   |  - 视频态: MpvVideoWidget (OpenGL)  |   | 码率: [320kbps] |
|   00:12:34 | MKV  |   |  - 音频态: 音频详情卡 + 放大频谱    |   | 采样: [48000Hz] |
|                   |   +-------------------------------------+   | 声道: [立体声 ] |
|   song.flac       |   | 实时声波条 (SpectrumWidget):        |   | [x] 响度标准化  |
|   00:03:45 | FLAC |   | [频谱柱状图 | 示波器 切换]          |   |                 |
|                   |   +-------------------------------------+   | 导出范围:       |
|                   |   | 播控栏: [|<] [>] [>|]  01:23/12:34  |   | ( ) 完整文件    |
|                   |   | 倍速 [1.0x]  [A-B循环]   音量 [===] |   | (*) 声波选区    |
+-------------------+---------------------------------------------+  01:10 ~ 02:45  |
| 静态声波轨道 (WaveformWidget)              缩放: [-] [===o=] [+] |                 |
| 缩略全览条: [====|▓▓▓▓▓▓▓|=====================================] | 输出目录:       |
| 时间刻度:   01:00       01:30       02:00       02:30       03:00| [E:\AudioOut]   |
| 声波包络:   ▁▂▃▄▆█▆▄▁[▓▓▓▂▄▆██▆▄▃▓]▁▂▃▅▇█▇▄▂▁▂▃▄▅▃▂▁▂▃▄▆█▆▄▁   |                 |
|                      ^选区起点(I)  ^播放游标    ^选区终点(O)     | [导出当前音频]  |
|             起点: [00:01:10.000] 终点: [00:02:45.500] 时长: 95.5s| [加入批量队列]  |
+-----------------------------------------------------------------------------------+
```

### 5.2 快捷键与操作体验设计
- `Space`：播放 / 暂停
- `Left` / `Right`：快退 / 快进 1 秒（`Shift + Left/Right`：步进 5 秒；`,` / `.`：按帧单步前/后退）
- `I` / `O`：将当前播放头位置一键设为选区起点（In）/ 终点（Out）
- `L`：一键开启/关闭选区 A-B 循环试听
- `Ctrl + 滚轮`：以鼠标光标时间点为中心水平缩放波形
- 双击队列已完成项 / 点击文件夹图标：调用 Windows Explorer 高亮选中导出音频（`explorer /select,"<path>"`）

---

## 6. 异常处理、内存安全与跨平台打包

### 6.1 边界异常与容错设计

| 异常场景 | 检测环节 | 处理策略 |
| :--- | :--- | :--- |
| **视频文件无音轨** | `MediaProbe` 探测阶段 | 允许正常加载与视频播放；禁用「导出当前音频/加入队列」按钮，声波轨显示友好占位提示 |
| **包含封面图的 MP3 被误判为视频** | 流遍历过滤 | 检查 `stream->disposition & AV_DISPOSITION_ATTACHED_PIC`，将其作为专辑封面提取显示而非视频轨 |
| **源文件损坏或编码解码失败** | `avcodec_receive_frame` 返回错误 | 跳过单个坏帧（`AVERROR_INVALIDDATA`）继续向后容错扫描；连续错误超阈值则优雅终止并标注波形不完整 |
| **转码中源文件被移动/删除或磁盘满** | 启动前检查 & `ffmpeg` 非零退出 | `QProcess` 捕获 `stderr` 最后 20 行结构化错误信息展示；自动删除残留 `.part` 临时文件 |
| **应用关闭时仍有后台任务运行** | `MainWindow::closeEvent` | 先弹出确认（若存在运行中转码任务），确认后统一置位取消标志等待 `QThreadPool` 退出，向所有活跃 `QProcess` 发送终止信号，最后按序释放 `mpv_render_context` 与 `mpv_handle`（必须在 OpenGL 上下文销毁前释放 `mpv_render_context`！） |

### 6.2 Windows（MSVC + CMake + vcpkg）构建与打包注意事项
1. **依赖获取**：
   - `Qt 6.5+`（安装 `Desktop MSVC 2022 64-bit` 组件）
   - `vcpkg` 安装 `ffmpeg[avcodec,avformat,swresample,mp3lame,opus,vorbis]` 或链接官方 `ffmpeg` 共享库（含 GPL/LGPL 许可证对齐检查）
   - `libmpv`：Windows 下推荐直接下载官方构建 `mpv-dev-x86_64`（包含 `libmpv-2.dll`、`mpv.lib` 及 `include/mpv/*.h`），在 CMake 中作为 Imported Target 引入。
2. **打包发布**：
   - 运行 `windeployqt6` 收集 Qt 运行时 DLL 与平台插件；
   - 同级目录打包 `libmpv-2.dll`、FFmpeg 动态库及 `ffmpeg.exe`（可作为独立 CLI 进程或仅打包一份 `ffmpeg.exe` + 共享 DLL 减重体积）。

---

## 7. 推荐工程结构与演进路线

### 7.1 CMake + C++20 工程目录树

```text
multimedia-workbench/
├── CMakeLists.txt
├── vcpkg.json                      # 声明 qtbase, ffmpeg 等依赖 (可选)
├── third_party/
│   ├── pocketfft/                  # 单头文件 FFT 库 (BSD)
│   └── libmpv/                     # mpv-dev 头文件与导入库
├── resources/
│   ├── styles/dark_studio.qss      # 暗色工作台全局样式
│   └── icons/
├── src/
│   ├── main.cpp                    # setlocale(LC_NUMERIC, "C") 与 QApplication 启动
│   ├── core/
│   │   ├── MediaTypes.hpp          # 领域结构体与枚举
│   │   ├── FFmpegRAII.hpp          # avformat/avcodec/swr/frame 智能指针封装
│   │   ├── MediaProbe.hpp/.cpp     # libavformat 媒体探测与封面图过滤
│   │   ├── WaveformCache.hpp/.cpp  # 二进制 .peaks 读写与 LRU 磁盘清理
│   │   ├── WaveformExtractor.hpp/.cpp # 后台线程降采样 Peak 提取
│   │   ├── AudioPcmWindowProvider.hpp/.cpp # 滑动 12s 环形 PCM 窗 (供实时 FFT)
│   │   └── TranscodeQueue.hpp/.cpp # QProcess 调度器与 -progress pipe:1 解析
│   └── ui/
│       ├── MainWindow.hpp/.cpp
│       ├── MpvVideoWidget.hpp/.cpp # QOpenGLWidget + mpv_render_context 嵌入渲染
│       ├── AudioStageWidget.hpp/.cpp # 纯音频模式信息与视觉舞台
│       ├── SpectrumWidget.hpp/.cpp # 60fps 实时频谱柱状图与示波器
│       ├── WaveformWidget.hpp/.cpp # 双缓冲静态声波、缩放、定位与 A-B 裁剪
│       ├── MediaQueuePanel.hpp/.cpp# 左侧媒体清单与批量转换队列
│       └── ExportPanel.hpp/.cpp    # 右侧转码参数与导出配置面板
└── tests/
    ├── test_probe_and_peaks.cpp    # 探测与 Peak 降采样归约单元测试 (Catch2/GTest)
    └── test_ffmpeg_cmd_builder.cpp # 转码与区间裁剪命令行拼接单元测试
```

### 7.2 分阶段实施计划（Roadmap）

1. **阶段一：工程骨架与基础播放转码闭环（MVP）**
   - 搭建 CMake + Qt 6 + `libmpv` + FFmpeg 编译环境与 RAII 基础层。
   - 实现 `MediaProbe` 导入探测与 `MpvVideoWidget` 全格式硬解播放（含无音轨、纯音频双态切换）。
   - 完成 `TranscodeQueue` 单文件与基础格式（MP3/WAV/AAC/FLAC）转换导出与进度展示。
2. **阶段二：声波提取与双视觉引擎打通**
   - 开发 `WaveformExtractor` 与 `.peaks` 磁盘缓存，实现导入即渐进绘制静态声波。
   - 完善 `WaveformWidget` 双缓冲绘制、光标锚点缩放、Minimap 与播放游标拖拽联动。
   - 落地 `AudioPcmWindowProvider` + `pocketfft` + `SpectrumWidget`，打通 60fps 实时频谱与示波器切换。
3. **阶段三：区间裁剪、批量队列与稳定性打磨**
   - 实装波形区间拖拽框选、`I/O` 快捷键、`libmpv` 原生 A-B 循环试听与片段精确导出。
   - 完善有界并发队列、取消/重试、冲突策略与应用退出时的 OpenGL/线程/子进程优雅清理。
   - 使用 4K MKV、多音轨视频、无音轨视频、带封面 MP3 等样本完成回归测试并打包交付。
