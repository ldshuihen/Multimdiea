# 本地多媒体工作台 (Multimedia Workbench V3.0)

基于 **C++20 + Qt 6.8 + libmpv + FFmpeg 8.1 (`libav*` + CLI) + Whisper.cpp** 的跨本地/云端协同企业级桌面多媒体工作台。

## 核心功能矩阵

### 1. 媒体导入与硬解播放（所听即所得）
- **多方式导入**：支持弹窗多选、文件夹扫描、拖拽导入音视频或多种格式字幕（`.srt`/`.vtt`/`.ass`/`.ssa`/`.lrc`/`.sbv`/`.ttml`/`.xml`/`.bcc`/`.json`/`.csv`）、命令行打开与「最近打开」历史记录。
- **全格式支持**：基于 `libavformat` 探测音视频轨道、无音轨视频与内嵌封面；基于 `libmpv` + `QOpenGLWidget` (`mpv_render_context`) 零拷贝硬件解码播放。
- **完整播控**：独立的 **播放 / 暂停 / 停止** 按钮、可拖动全宽播放进度轴（`SeekSlider`）、波形红线直拖、倍速不变调（0.5x~2.0x）、单帧步进（`,`/`.`）、音轨切换与原生 `ab-loop` 选区循环试听。
- **音频滤镜实时试听**：右侧面板调节 **音量增益 / 80Hz 高通去嗡嗡声 / 3 段 EQ（120Hz / 1kHz / 8kHz）/ `afftdn` 人声降噪** 时，实时通过 `libmpv` `af=lavfi=[...]` 注入播放器听效果，试听参数与最终 FFmpeg 导出完全复用同一滤镜构建链路。

### 2. 专业声波、非线性时间轴剪辑与四模式分析
- **L/R 双声道分离声波与时长自适应时间轴缩放**：后台 `libavcodec` + `libswresample` 流式提取立体声峰谷包络与 RMS 能量，支持 `.peaks` v2 二进制 LRU 磁盘缓存（容量可配）；时间轴支持对数缩放滑块、选区一键聚焦及时长自适应动态缩放上限（无论是 2 秒短片还是数小时超长录像均可精细缩放至 0.25 秒视窗，刻度自适应 `0.05s ~ 2h`）。
- **非线性音频/视频时间轴剪辑（选区切分多段、局部裁剪、删除、静音、重排、单段导出、跳删试听）**：
  - 在声波上拖拽选中任意时间段后，支持点击 **「切分选区 (`X`)」** 直接拆分为多段独立片段（如选中片头 `[0..5s]` 即分为 Part 1 与 Part 2 两段），并在上方交互式**分段轨道胶囊栏**清晰呈现；
  - 单击选中任意分割片段，即可继续对其执行**分割 (`S`) / 局部裁剪仅修剪该段不伤其余片段 (`C`) / 拖拽边缘或按 `[` `]` 裁头裁尾至红线 / 波纹删除 (`Del`) / 复制副本 (`D`) / 保留时长静音 (`M`) / 相邻切缝合并 (`J`) / 渲染合并删后保留段并重新载入时间轴 (`Ctrl+M`) / 单独导出本段 / ↑↓ 调整顺序**，支持 **Ctrl+Z / Ctrl+Y 撤销重做**（最多 30 步）；
  - 支持**音频段间交叉淡化 (`acrossfade`)**、**跳删连播实时试听**，并可在「字幕联动」开启时自动随时间轴剪辑重构/顺移工作台字幕时间；
  - 保留原有**字幕上时间轴联动**、**双声波对比**与 **4 模式 60fps 频谱/示波/语谱瀑布/VU 电平分析**。

### 3. 视频转音频、多文件拼接、硬字幕烧录与批量队列
- **9 大导出模式**：
  - **视频转音频 / 音频转换**：MP3 / WAV (16/24-bit) / AAC (M4A) / FLAC / OGG / OPUS。
  - **视频无损区间快剪**：`-c copy` 快速裁剪视频选区。
  - **视频去原声**：保留画面无损去除音频流。
  - **音视频配音替换 / 混音合成**：外部音频替换原声或双轨混音（`amix`）。
  - **视频硬字幕烧录与画面样式实时定制**：支持导入 `.srt` / `.vtt` / `.ass` / `.ssa` / `.lrc` / `.sbv` / `.ttml` / `.xml` / `.bcc` / `.json` / `.csv` 或工作台当前识别/润色字幕；AI 转字幕默认完成后自动挂载至视频播放器（按 `.ass` 所见即所得样式实时呈现在视频对应时间与画面位置），并支持直接在 **AI 字幕窗口、右侧面板（视频带字幕时自动展开）及设置面板** 随时实时调节 **字体、文字大小 (`10~72 px`)、画面位置（底部/正中/顶部及左中右 `Alignment`）、垂直安全边距 (`MarginV`)、主/副行配色、描边与阴影**，实时预览与 FFmpeg 硬编码烧录完全一致。
  - **去静音 / 剪辑拼合（音频 / 视频）**：配合时间轴裁剪/分割/重排与静音检测结果，通过 `-filter_complex_script` 无缝拼合保留分段并可选音频交叉淡化。
  - **多文件音频 / 视频拼接工作台**：支持异构采样率/声道/分辨率文件自动归一化（`aresample` / `scale+pad+fps` + 无声视频自动补静音流）后跨文件顺序拼接导出，支持媒体库右键一键加入拼接。
- **音频增强、响度交付预设与标签封面**：80Hz 低切、3 段均衡器（EQ）、音量增益（±24 dB）、人声降噪（`afftdn`）、导出变速（`atempo`）、**一键切换交付响度标准**（播客/网络 `-16 LUFS`、抖音/B站短视频 `-14 LUFS`、广电 EBU R128 `-23 LUFS`）、首尾淡入淡出（`afade`）、ID3 标签编辑及「截取当前视频帧作封面」嵌入。
- **企业级持久化队列与成品回流**：有界并发（1~4 路可配）、`.part` 原子写入、断电/退出后未完成队列自动恢复；已完成任务卡片左侧支持一键 **「载入媒体库」** 查看声波与继续精修及 Windows Shell **「定位文件夹」**（精确打开目标音频所在目录并高亮选中文件），并在「设置 → 基础性能与缓存 → 媒体库与导出联动」支持配置「导出完成后自动将成品加入媒体库」（批量队列静默收录，单文件立即导出可选自动切换试听）。

### 4. 全厂商 & 离线多模型 AI 语音转字幕与智能校对/翻译/纪要
- **语音识别（ASR）全协议覆盖**：
  - **本地 Whisper.cpp v1.9.6**：全离线 CPU 推理 + **内置 GGML 模型一键下载器**（支持 HuggingFace / `hf-mirror.com` 下载 `tiny` / `base` / `small` 等）。
  - **阿里云百炼 / 通义千问**：支持 `qwen3.5-omni-flash`、`qwen3-omni-flash`（45s 自动切片 `data:audio/mp3;base64,...` `input_audio` 转录）。
  - **字节跳动 / 火山引擎豆包**：支持豆包录音文件识别极速版（`openspeech.bytedance.com` `/flash`，`X-Api-Key` / `X-Api-App-Key`+`Access-Key` 双模式，精确返回 `utterances` 毫秒时间戳）。
  - **腾讯云语音识别 ASR**：内置纯 C++/Qt `TC3-HMAC-SHA256` 签名器，直连 `asr.tencentcloudapi.com`（`CreateRecTask` + `DescribeTaskStatus` 异步轮询解析 `ResultDetail` 句级时间戳）。
  - **百度智能云语音识别**：支持 `oauth/2.0/token` 鉴权 + 50s 16kHz Mono WAV 自动分片提交 `vop.baidu.com/server_api`。
  - **OpenAI `/audio/transcriptions`**：兼容 SiliconFlow (`SenseVoiceSmall`)、OpenAI Whisper API、本地 Faster-Whisper-Server。
- **大模型文本校对 / 双语翻译 / 纪要（LLM）**：
  - 内置 **本地 Ollama**（`http://127.0.0.1:11434/v1` + **一键 `/api/tags` 本地离线模型列表探测**）、**百度千帆文心 V2**（`ernie-4.0-turbo-8k`）、**字节火山方舟豆包**（`doubao-1-5-pro-32k-250115`）、**腾讯混元**（`hunyuan-turbo`）及 **通义千问 `qwen-plus` / `qwen-omni-turbo`**，支持任意 OpenAI 兼容服务扩展。
- **多格式字幕导入 / 导出 / 一键批量导出（10+ 工业格式全互通）**：
  - 支持导入与导出 **SubRip (`.srt`)**、**WebVTT (`.vtt`)**、**Advanced SubStation Alpha (`.ass`/`.ssa`，继承全局字幕样式与双语分色行内标签)**、**LRC 同步歌词 (`.lrc`)**、**YouTube SBV (`.sbv`)**、**TTML / DFXP Timed Text (`.ttml`/`.xml`)**、**JSON / 哔哩哔哩 Bilibili `.bcc` (`.json`/`.bcc`)**、**CSV 表格 (`.csv`，UTF-8 BOM 兼容 Excel)**、**Markdown 文稿 (`.md`)** 及 **纯文本 (`.txt`)**；
  - 支持从任意支持格式导入（兼容 UTF-8 与 Windows ANSI/CP936 编码），并在字幕工作台提供快捷格式按钮、扩展格式下拉菜单及「批量多格式一键导出到目录」能力。
- **企业级基础设施与系统设置**：Windows 沉浸式深色标题栏、`.ico`/`.rc` 应用图标与版本信息、滚动运行日志（`workbench.log`）与查看器；支持默认音频编码/视频画质预设、导出到源文件同级目录、AI 请求超时与 HTTP/SOCKS5 代理配置、播控步长与静音参数记忆、临时预览缓存清理以及 JSON 配置备份（含脱敏导出）与恢复默认。

## 构建、测试与打包

```powershell
# 配置与编译（依赖已就位于 deps/）
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel

# 运行单元测试与 FFmpeg 端到端集成测试
ctest --test-dir build --output-on-failure

# 生成便携版发布目录与 ZIP 包
powershell -ExecutionPolicy Bypass -File packaging/package_portable.ps1
```

- 便携包脚本：[packaging/package_portable.ps1](packaging/package_portable.ps1)（输出至 `dist/portable/` 与 `dist/MultimediaWorkbench-Portable-3.0.0-win64.zip`）
- 安装包脚本：[packaging/installer.iss](packaging/installer.iss)（Inno Setup）
- 架构设计文档：[docs/design.md](docs/design.md)
