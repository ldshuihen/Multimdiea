#include "core/AiSpeechService.hpp"
#include "core/AppLogger.hpp"
#include "core/AppSettings.hpp"
#include "core/AudioPcmWindowProvider.hpp"
#include "core/CrashReporter.hpp"
#include "core/MediaProbe.hpp"
#include "core/MediaTypes.hpp"
#include "core/ProjectFile.hpp"
#include "core/QueuePersistence.hpp"
#include "core/SilenceDetector.hpp"
#include "core/SimpleFFT.hpp"
#include "core/SpeechTranscriber.hpp"
#include "core/TimelineOps.hpp"
#include "core/TranscodeQueue.hpp"
#include "core/WaveformCache.hpp"
#include "core/WaveformExtractor.hpp"
#include "core/WhisperModelDownloader.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <cmath>
#include <numbers>

using namespace mm;

class MultimediaCoreTest : public QObject {
    Q_OBJECT

private slots:
    void testTimeFormattingAndParsing() {
        QCOMPARE(formatTimeMs(0.0), QStringLiteral("00:00:00.000"));
        QCOMPARE(formatTimeMs(65.25), QStringLiteral("00:01:05.250"));
        QCOMPARE(formatSrtTime(65.25), QStringLiteral("00:01:05,250"));
        QCOMPARE(formatTimeShort(3661.0), QStringLiteral("01:01:01"));
        QCOMPARE(formatTimeShort(125.0), QStringLiteral("02:05"));

        bool ok = false;
        QVERIFY(std::abs(parseTimeText(QStringLiteral("00:01:05.250"), &ok) - 65.25) < 1e-4);
        QVERIFY(ok);
        QVERIFY(std::abs(parseTimeText(QStringLiteral("02:30.5"), &ok) - 150.5) < 1e-4);
        QVERIFY(ok);
        QCOMPARE(parseTimeText(QStringLiteral("invalid"), &ok), 0.0);
        QVERIFY(!ok);
    }

    void testSimpleFftAccuracy() {
        constexpr std::size_t kSize = 2048;
        constexpr int kSampleRate = 44100;
        constexpr double kFreqHz = 1000.0;

        std::vector<float> sine(kSize);
        for (std::size_t i = 0; i < kSize; ++i) {
            sine[i] = static_cast<float>(
                std::sin(2.0 * std::numbers::pi * kFreqHz * static_cast<double>(i) / kSampleRate));
        }

        dsp::SimpleFFT fft(kSize);
        std::vector<float> mags;
        fft.computeMagnitudeSpectrum(sine, mags);
        QCOMPARE(mags.size(), kSize / 2);

        const auto maxIt = std::max_element(mags.begin(), mags.end());
        const std::size_t peakBin = static_cast<std::size_t>(std::distance(mags.begin(), maxIt));
        const double detectedHz = static_cast<double>(peakBin) * kSampleRate / static_cast<double>(kSize);
        QVERIFY2(std::abs(detectedHz - kFreqHz) < 30.0,
                 qPrintable(QStringLiteral("Detected Hz=%1").arg(detectedHz)));
        QVERIFY(*maxIt > 0.75f);

        std::vector<float> bands;
        fft.mapToLogBands(mags, kSampleRate, 64, bands);
        QCOMPARE(bands.size(), std::size_t(64));
        const float maxBand = *std::max_element(bands.begin(), bands.end());
        QVERIFY(maxBand > 0.8f);
    }

    void testAppSettingsAndQueuePersistence() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        AppSettings::instance().initialize(tempDir.filePath(QStringLiteral("settings.json")));
        AppConfig cfg = AppSettings::instance().config();
        QCOMPARE(cfg.autoAddExportedToLibrary, false);
        QCOMPARE(cfg.autoSelectSingleExportedInLibrary, true);
        cfg.maxConcurrency = 3;
        cfg.hwdecEnabled = false;
        cfg.stereoWaveformEnabled = true;
        cfg.zeroCrossingSnap = true;
        cfg.autoAddExportedToLibrary = true;
        cfg.autoSelectSingleExportedInLibrary = false;
        cfg.waveformCacheLimitMb = 500;
        cfg.whisperLanguage = QStringLiteral("zh");
        AppSettings::instance().updateConfig(cfg);

        // Reload from disk to verify persistence
        AppSettings::instance().initialize(tempDir.filePath(QStringLiteral("settings.json")));
        const AppConfig reloaded = AppSettings::instance().config();
        QCOMPARE(reloaded.maxConcurrency, 3);
        QCOMPARE(reloaded.hwdecEnabled, false);
        QCOMPARE(reloaded.zeroCrossingSnap, true);
        QCOMPARE(reloaded.autoAddExportedToLibrary, true);
        QCOMPARE(reloaded.autoSelectSingleExportedInLibrary, false);
        QCOMPARE(reloaded.waveformCacheLimitMb, 500);
        QCOMPARE(reloaded.whisperLanguage, QStringLiteral("zh"));

        // Queue persistence: Running must recover as Queued
        ConvertTask t1;
        t1.sourcePath = QStringLiteral("C:/v/a.mp4");
        t1.sourceName = QStringLiteral("a.mp4");
        t1.outputPath = QStringLiteral("C:/out/a.mp3");
        t1.status = TaskStatus::Running;
        t1.progressPercent = 42.0;
        t1.preset.fadeInSec = 0.5;
        t1.preset.volumeDb = 3.0;
        t1.preset.metadata.artist = QStringLiteral("Tester");

        ConvertTask t2 = t1;
        t2.taskId = QStringLiteral("done-task");
        t2.status = TaskStatus::Completed;
        t2.progressPercent = 100.0;

        const QString qPath = tempDir.filePath(QStringLiteral("queue.json"));
        QVERIFY(QueuePersistence::saveTasks({t1, t2}, qPath));
        const auto restored = QueuePersistence::loadTasks(qPath);
        QCOMPARE(restored.size(), std::size_t(2));
        QCOMPARE(restored[0].status, TaskStatus::Queued);
        QCOMPARE(restored[0].progressPercent, 0.0);
        QCOMPARE(restored[0].preset.fadeInSec, 0.5);
        QCOMPARE(restored[0].preset.metadata.artist, QStringLiteral("Tester"));
        QCOMPARE(restored[1].status, TaskStatus::Completed);
    }

    void testWaveformCacheRoundTripAndLru() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        WaveformCache cache(tempDir.path(), 8500); // ~8.5KB cap to exercise LRU with 24-byte PeakSample

        MediaAsset a1;
        a1.id = QStringLiteral("asset-1");
        a1.filePath = QStringLiteral("C:/media/sample1.mp4");
        a1.fileSize = 123456;
        a1.mtimeMs = 987654321;

        WaveformData w1;
        w1.assetId = a1.id;
        w1.audioIndex = 0;
        w1.channels = 2;
        w1.peaksPerSecond = 100;
        w1.isComplete = true;
        w1.samples.resize(300); // 300 * 24 bytes = 7200 bytes
        for (int i = 0; i < 300; ++i) {
            w1.samples[static_cast<std::size_t>(i)] = {-0.5f, 0.75f, 0.3f, -0.4f, 0.65f, 0.25f};
        }

        QVERIFY(cache.save(a1, w1));
        const auto loaded = cache.load(a1, 0);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->channels, 2);
        QCOMPARE(loaded->samples.size(), std::size_t(300));
        QCOMPARE(loaded->samples[10].maxL, 0.75f);
        QCOMPARE(loaded->samples[10].maxR, 0.65f);

        MediaAsset modified = a1;
        modified.mtimeMs += 1000;
        QVERIFY(!cache.load(modified, 0).has_value());

        QTest::qWait(25);
        MediaAsset a2 = a1;
        a2.id = QStringLiteral("asset-2");
        a2.filePath = QStringLiteral("C:/media/sample2.mp4");
        WaveformData w2 = w1;
        w2.assetId = a2.id;
        QVERIFY(cache.save(a2, w2));

        QVERIFY(cache.load(a2, 0).has_value());
        QVERIFY(!cache.load(a1, 0).has_value());
    }

    void testSilenceParserAndSubtitleFormatting() {
        const QString stderrSample = QStringLiteral(
            "[silencedetect @ 0001] silence_start: 2.150\n"
            "[silencedetect @ 0001] silence_end: 3.400 | silence_duration: 1.250\n"
            "[silencedetect @ 0001] silence_start: 6.800\n"
            "[silencedetect @ 0001] silence_end: 8.000 | silence_duration: 1.200\n");

        const auto segs = SilenceDetector::parseSilenceOutput(stderrSample, 10.0, 0.35);
        QCOMPARE(segs.size(), std::size_t(3));
        QVERIFY(std::abs(segs[0].startSec - 0.0) < 1e-4);
        QVERIFY(std::abs(segs[0].endSec - 2.15) < 1e-4);
        QVERIFY(std::abs(segs[1].startSec - 3.4) < 1e-4);
        QVERIFY(std::abs(segs[1].endSec - 6.8) < 1e-4);
        QVERIFY(std::abs(segs[2].startSec - 8.0) < 1e-4);
        QVERIFY(std::abs(segs[2].endSec - 10.0) < 1e-4);

        const std::vector<SubtitleSegment> subs = {
            {1, 0.5, 2.25, QStringLiteral("第一句测试字幕")},
            {2, 2.5, 4.0,  QStringLiteral("Second subtitle")}
        };
        const QString srt = SpeechTranscriber::formatAsSrt(subs);
        QVERIFY(srt.contains(QStringLiteral("00:00:00,500 --> 00:00:02,250")));
        QVERIFY(srt.contains(QStringLiteral("第一句测试字幕")));

        const QString vtt = SpeechTranscriber::formatAsVtt(subs);
        QVERIFY(vtt.startsWith(QStringLiteral("WEBVTT")));
        QVERIFY(vtt.contains(QStringLiteral("00:00:02.500 --> 00:00:04.000")));
    }

    void testEnterpriseTranscodeCommandBuilder() {
        // 1. AudioOnly with filters, tempo, fade, metadata, cover art
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString coverImg = tempDir.filePath(QStringLiteral("cover.png"));
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(Qt::cyan);
        QVERIFY(img.save(coverImg, "PNG"));

        ConvertTask tAudio;
        tAudio.sourcePath = QStringLiteral("E:/videos/demo.mkv");
        tAudio.expectedDurationSec = 20.0;
        tAudio.preset.exportMode = ExportMode::AudioOnly;
        tAudio.preset.format = AudioOutputFormat::MP3;
        tAudio.preset.audioIndex = 1;
        tAudio.preset.bitrateKbps = 256;
        tAudio.preset.volumeDb = 4.0;
        tAudio.preset.denoiseAudio = true;
        tAudio.preset.tempo = 1.25;
        tAudio.preset.normalizeLoudness = true;
        tAudio.preset.fadeInSec = 0.5;
        tAudio.preset.fadeOutSec = 1.0;
        tAudio.preset.metadata = {QStringLiteral("MySong"), QStringLiteral("MyArtist"), QStringLiteral("MyAlbum"), coverImg};
        tAudio.preset.clip = {true, 5.0, 25.0};

        const QStringList argsAudio = TranscodeQueueManager::buildFfmpegArgs(tAudio, tempDir.filePath(QStringLiteral("out.part.mp3")));
        QVERIFY(argsAudio.contains(QStringLiteral("-ss")));
        QVERIFY(argsAudio.contains(coverImg));
        QVERIFY(argsAudio.contains(QStringLiteral("attached_pic")));
        const int afIdx = argsAudio.indexOf(QStringLiteral("-af"));
        QVERIFY(afIdx >= 0);
        const QString afVal = argsAudio[afIdx + 1];
        QVERIFY(afVal.contains(QStringLiteral("volume=4.0dB")));
        QVERIFY(afVal.contains(QStringLiteral("afftdn=nf=-25")));
        QVERIFY(afVal.contains(QStringLiteral("atempo=1.250")));
        QVERIFY(afVal.contains(QStringLiteral("loudnorm=")));
        QVERIFY(afVal.contains(QStringLiteral("afade=t=in:st=0:d=0.500")));
        QVERIFY(afVal.contains(QStringLiteral("afade=t=out:st=15.000:d=1.000")));

        // 2. VideoTrimCopy & VideoMute & VideoMuxAudio
        ConvertTask tTrim;
        tTrim.sourcePath = QStringLiteral("E:/videos/demo.mp4");
        tTrim.preset.exportMode = ExportMode::VideoTrimCopy;
        tTrim.preset.clip = {true, 1.0, 5.0};
        const QStringList argsTrim = TranscodeQueueManager::buildFfmpegArgs(tTrim, QStringLiteral("trim.part.mp4"));
        QVERIFY(argsTrim.contains(QStringLiteral("-c")) && argsTrim.contains(QStringLiteral("copy")));

        ConvertTask tMux;
        tMux.sourcePath = QStringLiteral("E:/videos/demo.mp4");
        tMux.preset.exportMode = ExportMode::VideoMuxAudio;
        tMux.preset.externalAudioPath = QStringLiteral("E:/audio/dub.mp3");
        tMux.preset.muxMode = MuxAudioMode::MixWithOriginal;
        const QStringList argsMux = TranscodeQueueManager::buildFfmpegArgs(tMux, QStringLiteral("mux.part.mp4"));
        QVERIFY(argsMux.contains(QStringLiteral("-filter_complex")));
        QVERIFY(argsMux.join(QLatin1Char(' ')).contains(QStringLiteral("amix=inputs=2")));
    }

    void testEndToEndStereoWaveCoverArtAndVideoMux() {
        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString videoWithAudio = tempDir.filePath(QStringLiteral("test_av.mp4"));
        const QString extAudio = tempDir.filePath(QStringLiteral("ext_dub.wav"));
        const QString coverPng = tempDir.filePath(QStringLiteral("cover.png"));

        QImage coverImg(64, 64, QImage::Format_RGB32);
        coverImg.fill(Qt::darkBlue);
        QVERIFY(coverImg.save(coverPng, "PNG"));

        // Generate 3s synthetic stereo MP4
        {
            QProcess p;
            p.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("testsrc=duration=3:size=320x240:rate=30"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=3"),
                QStringLiteral("-ac"), QStringLiteral("2"),
                QStringLiteral("-c:v"), QStringLiteral("mpeg4"),
                QStringLiteral("-c:a"), QStringLiteral("aac"),
                QStringLiteral("-shortest"),
                videoWithAudio
            });
            QVERIFY2(p.waitForFinished(15000), "ffmpeg AV gen timeout");
            QCOMPARE(p.exitCode(), 0);
        }

        // Generate 2s external WAV audio (880Hz)
        {
            QProcess p;
            p.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=880:sample_rate=44100:duration=2"),
                extAudio
            });
            QVERIFY2(p.waitForFinished(15000), "ffmpeg WAV gen timeout");
            QCOMPARE(p.exitCode(), 0);
        }

        const ProbeResult avProbe = MediaProbe::probeFile(videoWithAudio);
        QVERIFY(avProbe.success);
        QCOMPARE(avProbe.asset.audioTracks.front().channels, 2);

        // 1. Stereo waveform extraction
        WaveformExtractor extractor;
        extractor.setCacheLimitMb(100);
        std::vector<PeakSample> collected;
        int outChannels = 0;
        bool extractDone = false;
        connect(&extractor, &WaveformExtractor::cacheHit, this,
                [&](const QString&, int, int ch, const std::vector<PeakSample>& full) {
                    outChannels = ch;
                    collected = full;
                });
        connect(&extractor, &WaveformExtractor::chunkReady, this,
                [&](const QString&, int, int ch, int offset, const std::vector<PeakSample>& chunk) {
                    outChannels = ch;
                    if (collected.size() < static_cast<std::size_t>(offset) + chunk.size()) {
                        collected.resize(static_cast<std::size_t>(offset) + chunk.size());
                    }
                    std::copy(chunk.begin(), chunk.end(), collected.begin() + offset);
                });
        connect(&extractor, &WaveformExtractor::finished, this,
                [&](const QString&, int, bool ok, const QString&) {
                    QVERIFY(ok);
                    extractDone = true;
                });

        extractor.startExtraction(avProbe.asset, 0);
        QTRY_VERIFY_WITH_TIMEOUT(extractDone, 10000);
        QCOMPARE(outChannels, 2);
        QVERIFY(collected.size() >= 250);

        // 2. Stereo PCM levels & 440Hz FFT check
        AudioPcmWindowProvider pcm;
        pcm.openTrack(videoWithAudio, avProbe.asset.audioTracks.front().streamIndex);
        pcm.updatePlayhead(1.0);
        float pL = 0.0f, pR = 0.0f, rL = 0.0f, rR = 0.0f;
        QTRY_VERIFY_WITH_TIMEOUT(pcm.getStereoLevelsAt(1.0, 1024, pL, pR, rL, rR), 5000);
        // FFmpeg sine defaults to 0.125 (-18dBFS), upmixed to stereo (-3dB) -> ~0.088 peak per channel
        QVERIFY2(pL > 0.05f && pR > 0.05f && rL > 0.03f && rR > 0.03f,
                 qPrintable(QStringLiteral("pL=%1 pR=%2 rL=%3 rR=%4").arg(pL).arg(pR).arg(rL).arg(rR)));

        std::vector<float> slice;
        QVERIFY(pcm.getSliceCenteredAt(1.0, 2048, slice));
        dsp::SimpleFFT fft(2048);
        std::vector<float> mags;
        fft.computeMagnitudeSpectrum(slice, mags);
        const auto peakIt = std::max_element(mags.begin(), mags.end());
        const double peakHz = static_cast<double>(std::distance(mags.begin(), peakIt)) *
                              AudioPcmWindowProvider::kAnalysisSampleRate / 2048.0;
        QVERIFY2(std::abs(peakHz - 440.0) < 35.0,
                 qPrintable(QStringLiteral("Expected ~440Hz, got %1").arg(peakHz)));
        pcm.close();

        // 3. Export MP3 with fade, gain, metadata & embedded cover + VideoMute + VideoMuxAudio
        TranscodeQueueManager queue;

        ConvertTask mp3Task;
        mp3Task.assetId = avProbe.asset.id;
        mp3Task.sourcePath = avProbe.asset.filePath;
        mp3Task.sourceName = avProbe.asset.fileName;
        mp3Task.preset.exportMode = ExportMode::AudioOnly;
        mp3Task.preset.format = AudioOutputFormat::MP3;
        mp3Task.preset.outputDir = tempDir.path();
        mp3Task.preset.fadeInSec = 0.3;
        mp3Task.preset.fadeOutSec = 0.3;
        mp3Task.preset.volumeDb = -2.0;
        mp3Task.preset.metadata = {QStringLiteral("TitleTest"), QStringLiteral("ArtistTest"), QStringLiteral("AlbumTest"), coverPng};
        mp3Task.preset.clip = {true, 0.5, 2.0};
        mp3Task.expectedDurationSec = 1.5;
        mp3Task.outputPath = TranscodeQueueManager::resolveFinalOutputPath(avProbe.asset, mp3Task.preset);

        ConvertTask muteTask;
        muteTask.assetId = avProbe.asset.id;
        muteTask.sourcePath = avProbe.asset.filePath;
        muteTask.sourceName = avProbe.asset.fileName;
        muteTask.preset.exportMode = ExportMode::VideoMute;
        muteTask.preset.outputDir = tempDir.path();
        muteTask.expectedDurationSec = avProbe.asset.durationSec;
        muteTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(avProbe.asset, muteTask.preset);

        ConvertTask muxTask;
        muxTask.assetId = avProbe.asset.id;
        muxTask.sourcePath = avProbe.asset.filePath;
        muxTask.sourceName = avProbe.asset.fileName;
        muxTask.preset.exportMode = ExportMode::VideoMuxAudio;
        muxTask.preset.externalAudioPath = extAudio;
        muxTask.preset.muxMode = MuxAudioMode::ReplaceOriginal;
        muxTask.preset.outputDir = tempDir.path();
        muxTask.expectedDurationSec = 2.0;
        muxTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(avProbe.asset, muxTask.preset);

        int finishedCount = 0;
        connect(&queue, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            ++finishedCount;
        });

        queue.enqueueTasks({mp3Task, muteTask, muxTask});
        QTRY_VERIFY_WITH_TIMEOUT(finishedCount == 3, 20000);

        const ProbeResult mp3Out = MediaProbe::probeFile(mp3Task.outputPath);
        QVERIFY(mp3Out.success);
        QVERIFY(!mp3Out.coverArt.isNull()); // Embedded cover art verified!
        QCOMPARE(mp3Out.asset.metadata.title, QStringLiteral("TitleTest"));
        QCOMPARE(mp3Out.asset.metadata.artist, QStringLiteral("ArtistTest"));

        const ProbeResult muteOut = MediaProbe::probeFile(muteTask.outputPath);
        QVERIFY(muteOut.success);
        QCOMPARE(muteOut.asset.kind, MediaKind::Video);
        QVERIFY(!muteOut.asset.hasAudio);

        const ProbeResult muxOut = MediaProbe::probeFile(muxTask.outputPath);
        QVERIFY(muxOut.success);
        QCOMPARE(muxOut.asset.kind, MediaKind::Video);
        QVERIFY(muxOut.asset.hasAudio);
    }

    void testDspFilterChainAndV3Settings() {
        bool ok = false;
        QVERIFY(std::abs(parseTimeText(QStringLiteral("00:01:05,250"), &ok) - 65.25) < 1e-4);
        QVERIFY(ok);

        TranscodePreset p;
        p.highpassEnabled = true;
        p.eqLowDb = 3.0;
        p.eqMidDb = -2.0;
        p.eqHighDb = 4.5;
        p.volumeDb = 2.0;
        p.denoiseAudio = true;
        p.tempo = 1.25;
        p.normalizeLoudness = true;
        p.fadeInSec = 0.4;
        p.fadeOutSec = 0.5;

        const QString liveChain = buildAudioDspFilters(p, 10.0, false).join(QLatin1Char(','));
        QVERIFY(liveChain.contains(QStringLiteral("highpass=f=80")));
        QVERIFY(liveChain.contains(QStringLiteral("equalizer=f=120:t=q:w=1.0:g=3.0")));
        QVERIFY(liveChain.contains(QStringLiteral("equalizer=f=1000:t=q:w=1.0:g=-2.0")));
        QVERIFY(liveChain.contains(QStringLiteral("equalizer=f=8000:t=q:w=1.0:g=4.5")));
        QVERIFY(liveChain.contains(QStringLiteral("volume=2.0dB")));
        QVERIFY(liveChain.contains(QStringLiteral("afftdn=nf=-25")));
        QVERIFY(!liveChain.contains(QStringLiteral("atempo")));
        QVERIFY(!liveChain.contains(QStringLiteral("loudnorm")));
        QVERIFY(!liveChain.contains(QStringLiteral("afade")));

        const QString exportChain = buildAudioDspFilters(p, 10.0, true).join(QLatin1Char(','));
        QVERIFY(exportChain.contains(QStringLiteral("highpass=f=80")));
        QVERIFY(exportChain.contains(QStringLiteral("atempo=1.250")));
        QVERIFY(exportChain.contains(QStringLiteral("loudnorm=")));
        QVERIFY(exportChain.contains(QStringLiteral("afade=t=in:st=0:d=0.400")));
        QVERIFY(exportChain.contains(QStringLiteral("afade=t=out:")));

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        AppSettings::instance().initialize(tempDir.filePath(QStringLiteral("v3_settings.json")));
        AppConfig cfg = AppSettings::instance().config();
        QVERIFY(cfg.aiProfiles.size() >= 5);
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-omni")).has_value());
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("ollama-qwen25")).has_value());
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("bytedance-doubao-asr")).has_value());
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("bytedance-doubao-ark")).has_value());
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("tencent-cloud-asr")).has_value());
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("tencent-hunyuan")).has_value());
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("baidu-speech-asr")).has_value());
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("baidu-qianfan-ernie")).has_value());
        cfg.activeAsrProfileId = QStringLiteral("dashscope-qwen3-asr");
        cfg.activeLlmProfileId = QStringLiteral("ollama-qwen25");
        cfg.aiProfiles[1].apiKey = QStringLiteral("dummy-qwen-unit-test");
        cfg.aiProfiles[1].secretKey = QStringLiteral("sec-test-123");
        AppSettings::instance().updateConfig(cfg);
        AppSettings::instance().updateLayoutStates(
            QStringLiteral("d2luR2VvbQ=="),
            QStringLiteral("bWFpblNwbGl0"),
            QStringLiteral("dXBwZXJTcGxpdA=="),
            QStringLiteral("Y2VudGVyU3BsaXQ="));

        AppSettings::instance().initialize(tempDir.filePath(QStringLiteral("v3_settings.json")));
        const AppConfig reloaded = AppSettings::instance().config();
        QCOMPARE(reloaded.activeAsrProfileId, QStringLiteral("dashscope-qwen3-asr"));
        QCOMPARE(reloaded.activeLlmProfileId, QStringLiteral("ollama-qwen25"));
        QCOMPARE(reloaded.windowGeometryBase64, QStringLiteral("d2luR2VvbQ=="));
        QCOMPARE(reloaded.mainSplitStateBase64, QStringLiteral("bWFpblNwbGl0"));
        QCOMPARE(reloaded.upperSplitStateBase64, QStringLiteral("dXBwZXJTcGxpdA=="));
        QCOMPARE(reloaded.centerSplitStateBase64, QStringLiteral("Y2VudGVyU3BsaXQ="));
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-omni"))->apiKey == QStringLiteral("dummy-qwen-unit-test"));
        QVERIFY(AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-omni"))->secretKey == QStringLiteral("sec-test-123"));

        // Verify legacy backend=3 and retired Qwen model auto-migration
        {
            const QString migPath = tempDir.filePath(QStringLiteral("legacy_settings.json"));
            QFile lf(migPath);
            QVERIFY(lf.open(QIODevice::WriteOnly | QIODevice::Text));
            lf.write(
                "{\n"
                "  \"aiProfiles\": [\n"
                "    {\"id\":\"dashscope-qwen-omni\",\"name\":\"Old Qwen\",\"backend\":2,\"baseUrl\":\"https://dashscope.aliyuncs.com/compatible-mode/v1\",\"apiKey\":\"k1\",\"modelName\":\"qwen-omni-turbo\"},\n"
                "    {\"id\":\"dashscope-qwen-plus\",\"name\":\"Old Plus\",\"backend\":3,\"baseUrl\":\"https://dashscope.aliyuncs.com/compatible-mode/v1\",\"apiKey\":\"k2\",\"modelName\":\"qwen-plus\"},\n"
                "    {\"id\":\"ollama-qwen25\",\"name\":\"Old Ollama\",\"backend\":3,\"baseUrl\":\"http://127.0.0.1:11434/v1\",\"modelName\":\"qwen2.5:7b\"}\n"
                "  ]\n"
                "}\n");
            lf.close();
            AppSettings::instance().initialize(migPath);
            const auto pOmni = AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-omni"));
            const auto pPlus = AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-plus"));
            const auto pOll = AppSettings::instance().findProfileById(QStringLiteral("ollama-qwen25"));
            QVERIFY(pOmni.has_value() && pOmni->modelName == QStringLiteral("qwen3.5-omni-flash") && pOmni->apiKey == QStringLiteral("k1"));
            QVERIFY(pPlus.has_value() && pPlus->backend == AiBackendKind::LlmTextOnly && pPlus->apiKey == QStringLiteral("k2"));
            QVERIFY(pOll.has_value() && pOll->backend == AiBackendKind::LlmTextOnly);
        }

        QVERIFY(WhisperModelDownloader::catalog().size() >= std::size_t(3));
    }

    void testSubtitleParsingAndAiResponseParsers() {
        const QString srtInput = QStringLiteral(
            "1\n"
            "00:00:00,500 --> 00:00:02,250\n"
            "第一行字幕\n"
            "续行\n\n"
            "2\n"
            "00:00:03,000 --> 00:00:04,500\n"
            "Second line\n");
        const auto srtSegs = SpeechTranscriber::parseSubtitleText(srtInput);
        QCOMPARE(srtSegs.size(), std::size_t(2));
        QVERIFY(std::abs(srtSegs[0].startSec - 0.5) < 1e-3);
        QVERIFY(std::abs(srtSegs[0].endSec - 2.25) < 1e-3);
        QVERIFY(srtSegs[0].text.contains(QStringLiteral("第一行字幕")));

        const QString vttInput = QStringLiteral(
            "WEBVTT\n\n"
            "00:01.000 --> 00:02.500\n"
            "Hello WebVTT\n");
        const auto vttSegs = SpeechTranscriber::parseSubtitleText(vttInput);
        QCOMPARE(vttSegs.size(), std::size_t(1));
        QVERIFY(std::abs(vttSegs[0].startSec - 1.0) < 1e-3);
        QCOMPARE(vttSegs[0].text, QStringLiteral("Hello WebVTT"));

        const QByteArray openaiVerboseJson = R"({
            "text": "Hello world.",
            "segments": [
                {"id": 0, "start": 0.25, "end": 1.8, "text": " Hello"},
                {"id": 1, "start": 2.0, "end": 3.5, "text": " world."}
            ]
        })";
        const auto oaiSegs = AiSpeechService::parseOpenAiTranscriptionJson(openaiVerboseJson, 5.0);
        QCOMPARE(oaiSegs.size(), std::size_t(2));
        QCOMPARE(oaiSegs[0].text, QStringLiteral("Hello"));
        QVERIFY(std::abs(oaiSegs[1].startSec - 2.0) < 1e-3);

        const QString qwenFenced = QStringLiteral(
            "```json\n"
            "[{\"start\": 0.5, \"end\": 2.1, \"text\": \"通义千问测试字幕\"}, {\"start\": 2.5, \"end\": 4.0, \"text\": \"第二句\"}]\n"
            "```");
        const auto qwenSegs = AiSpeechService::parseQwenChatSubtitles(qwenFenced, 45.0, 45.0);
        QCOMPARE(qwenSegs.size(), std::size_t(2));
        QVERIFY(std::abs(qwenSegs[0].startSec - 45.5) < 1e-3);
        QVERIFY(std::abs(qwenSegs[1].endSec - 49.0) < 1e-3);
        QCOMPARE(qwenSegs[0].text, QStringLiteral("通义千问测试字幕"));

        const QByteArray chatJson = R"({"choices":[{"message":{"content":"[1] 校对后字幕一\n[2] 校对后字幕二"}}]})";
        const QString content = AiSpeechService::extractChatCompletionContent(chatJson);
        QVERIFY(content.contains(QStringLiteral("[1]")));
        const auto annotated = AiSpeechService::parseAnnotatedSubtitleLines(content, srtSegs);
        QCOMPARE(annotated.size(), std::size_t(2));
        QVERIFY(std::abs(annotated[0].startSec - 0.5) < 1e-3);
        QCOMPARE(annotated[0].text, QStringLiteral("校对后字幕一"));
        QCOMPARE(annotated[1].text, QStringLiteral("校对后字幕二"));
    }

    void testMultiVendorAsrProtocolsAndOllamaTags() {
        // 1. Ollama tags URL normalization & model enumeration parser
        QCOMPARE(AiSpeechService::buildOllamaTagsUrl(QStringLiteral("http://127.0.0.1:11434/v1/")),
                 QStringLiteral("http://127.0.0.1:11434/api/tags"));
        const QByteArray ollamaTags = R"({"models":[{"name":"qwen2.5:7b"},{"name":"llama3.1:latest"}]})";
        const QStringList ollamaModels = AiSpeechService::parseOllamaTagsJson(ollamaTags);
        QCOMPARE(ollamaModels, (QStringList{QStringLiteral("qwen2.5:7b"), QStringLiteral("llama3.1:latest")}));

        // 2. Baidu ASR parser (multi-sentence split & error handling)
        const QByteArray baiduOk = R"({"err_no":0,"err_msg":"success.","result":["你好百度智能云。这是第二句测试。"]})";
        QString baiduErr;
        const auto baiduSegs = AiSpeechService::parseBaiduAsrJson(baiduOk, 10.0, 20.0, &baiduErr);
        QVERIFY(baiduErr.isEmpty());
        QCOMPARE(baiduSegs.size(), std::size_t(2));
        QVERIFY(baiduSegs[0].startSec >= 10.0 && baiduSegs[1].endSec <= 30.01);
        QCOMPARE(baiduSegs[0].text, QStringLiteral("你好百度智能云。"));
        QCOMPARE(baiduSegs[1].text, QStringLiteral("这是第二句测试。"));

        const QByteArray baiduFail = R"({"err_no":3301,"err_msg":"speech quality error"})";
        QVERIFY(AiSpeechService::parseBaiduAsrJson(baiduFail, 0.0, 10.0, &baiduErr).empty());
        QVERIFY(baiduErr.contains(QStringLiteral("3301")));

        // 3. ByteDance Doubao Flash ASR parser (utterances with ms timestamps)
        const QByteArray doubaoJson = R"({
            "audio_info": {"duration": 3500},
            "result": {
                "text": "字节豆包测试。第二段话。",
                "utterances": [
                    {"start_time": 200, "end_time": 1600, "text": "字节豆包测试。"},
                    {"start_time": 1800, "end_time": 3200, "text": "第二段话。"}
                ]
            }
        })";
        QString doubaoErr;
        const auto doubaoSegs = AiSpeechService::parseByteDanceFlashJson(doubaoJson, 60.0, 60.0, &doubaoErr);
        QVERIFY(doubaoErr.isEmpty());
        QCOMPARE(doubaoSegs.size(), std::size_t(2));
        QVERIFY(std::abs(doubaoSegs[0].startSec - 60.2) < 1e-3);
        QVERIFY(std::abs(doubaoSegs[1].endSec - 63.2) < 1e-3);
        QCOMPARE(doubaoSegs[0].text, QStringLiteral("字节豆包测试。"));

        // 4. Tencent Cloud TC3-HMAC-SHA256 deterministic signature & DescribeTaskStatus parser
        QString sigHex;
        const QByteArray payloadBytes = R"({"TaskId":123})";
        const QByteArray authHeader = AiSpeechService::buildTencentTc3Authorization(
            QStringLiteral("DUMMY_TC_ID_LOCAL_UNIT_TEST"),
            QStringLiteral("DUMMY_TC_KEY_LOCAL_UNIT_TEST"),
            QStringLiteral("asr"),
            QStringLiteral("asr.tencentcloudapi.com"),
            payloadBytes,
            1551113033,
            &sigHex);
        QCOMPARE(sigHex.length(), 64);
        QVERIFY(authHeader.startsWith("TC3-HMAC-SHA256 Credential=DUMMY_TC_ID_LOCAL_UNIT_TEST/2019-02-25/asr/tc3_request, SignedHeaders=content-type;host, Signature="));

        // Ensure deterministic across identical calls
        QString sigHex2;
        (void)AiSpeechService::buildTencentTc3Authorization(
            QStringLiteral("DUMMY_TC_ID_LOCAL_UNIT_TEST"),
            QStringLiteral("DUMMY_TC_KEY_LOCAL_UNIT_TEST"),
            QStringLiteral("asr"),
            QStringLiteral("asr.tencentcloudapi.com"),
            payloadBytes,
            1551113033,
            &sigHex2);
        QCOMPARE(sigHex, sigHex2);

        const QByteArray tcResp = R"({
            "Response": {
                "Data": {
                    "TaskId": 123,
                    "Status": 2,
                    "StatusStr": "success",
                    "ResultDetail": [
                        {"FinalSentence": "腾讯云语音识别成功。", "StartMs": 150, "EndMs": 2400},
                        {"FinalSentence": "第二句时间戳。", "StartMs": 2600, "EndMs": 4100}
                    ]
                }
            }
        })";
        int tcStatus = -1;
        QString tcErr;
        const auto tcSegs = AiSpeechService::parseTencentTaskStatusJson(tcResp, 120.0, &tcStatus, &tcErr);
        QCOMPARE(tcStatus, 2);
        QVERIFY(tcErr.isEmpty());
        QCOMPARE(tcSegs.size(), std::size_t(2));
        QVERIFY(std::abs(tcSegs[0].startSec - 120.15) < 1e-3);
        QVERIFY(std::abs(tcSegs[1].endSec - 124.10) < 1e-3);
        QCOMPARE(tcSegs[0].text, QStringLiteral("腾讯云语音识别成功。"));
    }

    void testSubtitleBurnInAndConcatEndToEnd() {
        QCOMPARE(TranscodeQueueManager::escapeSubtitleFilterPath(QStringLiteral("E:\\dir\\sub:1.srt")),
                 QStringLiteral("E\\:/dir/sub\\:1.srt"));

        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString srcVideo = tempDir.filePath(QStringLiteral("src_v3.mp4"));
        const QString subFile = tempDir.filePath(QStringLiteral("test_sub.srt"));

        {
            QProcess p;
            p.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("testsrc=duration=4:size=320x240:rate=30"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=523:sample_rate=44100:duration=4"),
                QStringLiteral("-ac"), QStringLiteral("2"),
                QStringLiteral("-c:v"), QStringLiteral("mpeg4"),
                QStringLiteral("-c:a"), QStringLiteral("aac"),
                QStringLiteral("-shortest"),
                srcVideo
            });
            QVERIFY2(p.waitForFinished(15000), "src_v3 generation timeout");
            QCOMPARE(p.exitCode(), 0);
        }

        {
            QFile sf(subFile);
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
            sf.write("1\n00:00:00,200 --> 00:00:03,500\nHello V3 Burn Test\n");
        }

        const ProbeResult probe = MediaProbe::probeFile(srcVideo);
        QVERIFY(probe.success);

        const std::vector<SegmentMarker> keepSegs = {
            {QStringLiteral("s1"), QStringLiteral("Seg1"), 0.2, 1.2},
            {QStringLiteral("s2"), QStringLiteral("Seg2"), 2.0, 3.5}
        };

        TranscodeQueueManager queue;

        ConvertTask burnTask;
        burnTask.assetId = probe.asset.id;
        burnTask.sourcePath = srcVideo;
        burnTask.sourceName = probe.asset.fileName;
        burnTask.preset.exportMode = ExportMode::VideoBurnSubtitles;
        burnTask.preset.subtitleFilePath = subFile;
        burnTask.preset.outputDir = tempDir.path();
        burnTask.expectedDurationSec = 4.0;
        burnTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(probe.asset, burnTask.preset);

        ConvertTask concatAudioTask;
        concatAudioTask.assetId = probe.asset.id;
        concatAudioTask.sourcePath = srcVideo;
        concatAudioTask.sourceName = probe.asset.fileName;
        concatAudioTask.preset.exportMode = ExportMode::ConcatKeepAudio;
        concatAudioTask.preset.format = AudioOutputFormat::MP3;
        concatAudioTask.preset.keepSegments = keepSegs;
        concatAudioTask.preset.highpassEnabled = true;
        concatAudioTask.preset.eqLowDb = 2.0;
        concatAudioTask.preset.outputDir = tempDir.path();
        concatAudioTask.expectedDurationSec = 2.5;
        concatAudioTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(probe.asset, concatAudioTask.preset);

        ConvertTask concatVideoTask;
        concatVideoTask.assetId = probe.asset.id;
        concatVideoTask.sourcePath = srcVideo;
        concatVideoTask.sourceName = probe.asset.fileName;
        concatVideoTask.preset.exportMode = ExportMode::ConcatKeepVideo;
        concatVideoTask.preset.keepSegments = keepSegs;
        concatVideoTask.preset.outputDir = tempDir.path();
        concatVideoTask.expectedDurationSec = 2.5;
        concatVideoTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(probe.asset, concatVideoTask.preset);

        int finishedCount = 0;
        connect(&queue, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            ++finishedCount;
        });

        queue.enqueueTasks({burnTask, concatAudioTask, concatVideoTask});
        QTRY_VERIFY_WITH_TIMEOUT(finishedCount == 3, 25000);

        const ProbeResult burnOut = MediaProbe::probeFile(burnTask.outputPath);
        QVERIFY(burnOut.success);
        QCOMPARE(burnOut.asset.kind, MediaKind::Video);
        QVERIFY(burnOut.asset.hasAudio);

        const ProbeResult caOut = MediaProbe::probeFile(concatAudioTask.outputPath);
        QVERIFY(caOut.success);
        QCOMPARE(caOut.asset.kind, MediaKind::Audio);
        QVERIFY2(caOut.asset.durationSec >= 2.1 && caOut.asset.durationSec <= 2.9,
                 qPrintable(QStringLiteral("concatAudio dur=%1").arg(caOut.asset.durationSec)));

        const ProbeResult cvOut = MediaProbe::probeFile(concatVideoTask.outputPath);
        QVERIFY(cvOut.success);
        QCOMPARE(cvOut.asset.kind, MediaKind::Video);
        QVERIFY(cvOut.asset.hasAudio);
        QVERIFY2(cvOut.asset.durationSec >= 2.1 && cvOut.asset.durationSec <= 2.9,
                 qPrintable(QStringLiteral("concatVideo dur=%1").arg(cvOut.asset.durationSec)));
    }

    void testDeliveryStandardsAndStyledSubtitles() {
        // 1. Loudness standard filter specs & DSP chain integration
        QCOMPARE(loudnormFilterSpec(LoudnessStandard::PodcastOrWebMinus16),
                 QStringLiteral("loudnorm=I=-16:TP=-1.5:LRA=11"));
        QCOMPARE(loudnormFilterSpec(LoudnessStandard::ShortVideoMinus14),
                 QStringLiteral("loudnorm=I=-14:TP=-1.0:LRA=9"));
        QCOMPARE(loudnormFilterSpec(LoudnessStandard::BroadcastMinus23),
                 QStringLiteral("loudnorm=I=-23:TP=-1.0:LRA=7"));

        TranscodePreset audioPreset;
        audioPreset.exportMode = ExportMode::AudioOnly;
        audioPreset.normalizeLoudness = true;
        audioPreset.loudnessStandard = LoudnessStandard::BroadcastMinus23;
        const QStringList dspArgs = buildAudioDspFilters(audioPreset, 10.0, true);
        QVERIFY(dspArgs.contains(QStringLiteral("loudnorm=I=-23:TP=-1.0:LRA=7")));

        // 2. Subtitle color conversion (RGB -> ASS &H00BBGGRR) & force_style builder
        QCOMPARE(normalizeHexRgb(QStringLiteral("facc15"), QStringLiteral("#FFFFFF")), QStringLiteral("#FACC15"));
        QCOMPARE(rgbHexToAssColor(QStringLiteral("#FACC15")), QStringLiteral("&H0015CCFA"));
        QCOMPARE(rgbHexToAssColor(QStringLiteral("#38BDF8")), QStringLiteral("&H00F8BD38"));

        SubtitleBurnStyle style;
        style.fontName = QStringLiteral("Microsoft YaHei");
        style.fontSize = 26;
        style.primaryColorHex = QStringLiteral("#FFFFFF");
        style.secondaryColorHex = QStringLiteral("#FACC15");
        style.outlineColorHex = QStringLiteral("#0B0F17");
        style.outlineWidth = 2.5;
        style.shadowDepth = 1.5;
        style.marginV = 40;
        style.applyBilingualSecondaryColor = true;

        const QString forceStyle = buildSubtitleForceStyle(style);
        QVERIFY(forceStyle.contains(QStringLiteral("FontName=Microsoft YaHei")));
        QVERIFY(forceStyle.contains(QStringLiteral("FontSize=26")));
        QVERIFY(forceStyle.contains(QStringLiteral("PrimaryColour=&H00FFFFFF")));
        QVERIFY(forceStyle.contains(QStringLiteral("OutlineColour=&H00170F0B")));
        QVERIFY(forceStyle.contains(QStringLiteral("Outline=2.5")));
        QVERIFY(forceStyle.contains(QStringLiteral("Shadow=1.5")));
        QVERIFY(forceStyle.contains(QStringLiteral("MarginV=40")));

        // 3. Bilingual & VTT subtitle styling preparation
        const QString vttInput = QStringLiteral(
            "WEBVTT\n\n"
            "00:00:00.200 --> 00:00:01.800\n"
            "First English Line | 中文双语第二行\n\n"
            "00:00:02.000 --> 00:00:03.500\n"
            "<font color=\"#00FF00\">Already Styled</font>\n");
        const QString styledSrt = TranscodeQueueManager::prepareStyledSubtitleContent(vttInput, style);
        QVERIFY(styledSrt.contains(QStringLiteral("First English Line\n<font color=\"#FACC15\">中文双语第二行</font>")));
        QVERIFY(styledSrt.contains(QStringLiteral("<font color=\"#00FF00\">Already Styled</font>")));
        QVERIFY(!styledSrt.contains(QStringLiteral("WEBVTT")));

        SubtitleBurnStyle monoStyle = style;
        monoStyle.applyBilingualSecondaryColor = false;
        const QString monoSrt = TranscodeQueueManager::prepareStyledSubtitleContent(vttInput, monoStyle);
        QVERIFY(monoSrt.contains(QStringLiteral("First English Line | 中文双语第二行")));

        // 4. Settings & QueuePersistence isolated round-trip
        QStandardPaths::setTestModeEnabled(true);
        AppSettings::instance().initialize();
        AppConfig savedCfg = AppSettings::instance().config();
        savedCfg.defaultLoudnessStandard = LoudnessStandard::ShortVideoMinus14;
        savedCfg.defaultBurnStyle = style;
        AppSettings::instance().updateConfig(savedCfg);
        AppSettings::instance().initialize();
        const AppConfig reloadedCfg = AppSettings::instance().config();
        QCOMPARE(reloadedCfg.defaultLoudnessStandard, LoudnessStandard::ShortVideoMinus14);
        QCOMPARE(reloadedCfg.defaultBurnStyle.fontSize, 26);
        QCOMPARE(reloadedCfg.defaultBurnStyle.secondaryColorHex, QStringLiteral("#FACC15"));
        QCOMPARE(reloadedCfg.defaultBurnStyle.marginV, 40);

        ConvertTask qTask;
        qTask.taskId = QStringLiteral("delivery-task-1");
        qTask.sourcePath = QStringLiteral("E:/demo.mp4");
        qTask.outputPath = QStringLiteral("E:/demo_sub.mp4");
        qTask.preset.exportMode = ExportMode::VideoBurnSubtitles;
        qTask.preset.loudnessStandard = LoudnessStandard::BroadcastMinus23;
        qTask.preset.subtitleStyle = style;
        QVERIFY(QueuePersistence::saveTasks({qTask}));
        const auto loadedTasks = QueuePersistence::loadTasks();
        QCOMPARE(loadedTasks.size(), std::size_t(1));
        QCOMPARE(loadedTasks[0].preset.loudnessStandard, LoudnessStandard::BroadcastMinus23);
        QCOMPARE(loadedTasks[0].preset.subtitleStyle.marginV, 40);
        QCOMPARE(loadedTasks[0].preset.subtitleStyle.secondaryColorHex, QStringLiteral("#FACC15"));
        QStandardPaths::setTestModeEnabled(false);

        // 5. Real FFmpeg end-to-end delivery export (-14 LUFS loudnorm + styled bilingual burn-in)
        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString srcVideo = tempDir.filePath(QStringLiteral("src_delivery.mp4"));
        const QString subVtt = tempDir.filePath(QStringLiteral("bilingual.vtt"));

        {
            QProcess p;
            p.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("color=c=#101826:s=480x270:d=3:r=25"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=3"),
                QStringLiteral("-ac"), QStringLiteral("2"),
                QStringLiteral("-c:v"), QStringLiteral("mpeg4"),
                QStringLiteral("-c:a"), QStringLiteral("aac"),
                QStringLiteral("-shortest"),
                srcVideo
            });
            QVERIFY2(p.waitForFinished(15000), "src_delivery gen timeout");
            QCOMPARE(p.exitCode(), 0);
        }
        {
            QFile sf(subVtt);
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
            sf.write(vttInput.toUtf8());
        }

        const ProbeResult probe = MediaProbe::probeFile(srcVideo);
        QVERIFY(probe.success);

        TranscodeQueueManager queue;
        ConvertTask loudTask;
        loudTask.assetId = probe.asset.id;
        loudTask.sourcePath = srcVideo;
        loudTask.sourceName = probe.asset.fileName;
        loudTask.preset.exportMode = ExportMode::AudioOnly;
        loudTask.preset.format = AudioOutputFormat::MP3;
        loudTask.preset.normalizeLoudness = true;
        loudTask.preset.loudnessStandard = LoudnessStandard::ShortVideoMinus14;
        loudTask.preset.outputDir = tempDir.path();
        loudTask.expectedDurationSec = 3.0;
        loudTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(probe.asset, loudTask.preset);

        ConvertTask burnStyledTask;
        burnStyledTask.assetId = probe.asset.id;
        burnStyledTask.sourcePath = srcVideo;
        burnStyledTask.sourceName = probe.asset.fileName;
        burnStyledTask.preset.exportMode = ExportMode::VideoBurnSubtitles;
        burnStyledTask.preset.subtitleFilePath = subVtt;
        burnStyledTask.preset.subtitleStyle = style;
        burnStyledTask.preset.outputDir = tempDir.path();
        burnStyledTask.expectedDurationSec = 3.0;
        burnStyledTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(probe.asset, burnStyledTask.preset);

        int finishedCount = 0;
        connect(&queue, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            ++finishedCount;
        });

        queue.enqueueTasks({loudTask, burnStyledTask});
        QTRY_VERIFY_WITH_TIMEOUT(finishedCount == 2, 25000);

        const ProbeResult loudProbe = MediaProbe::probeFile(loudTask.outputPath);
        QVERIFY(loudProbe.success);
        QCOMPARE(loudProbe.asset.kind, MediaKind::Audio);

        const ProbeResult burnProbe = MediaProbe::probeFile(burnStyledTask.outputPath);
        QVERIFY(burnProbe.success);
        QCOMPARE(burnProbe.asset.kind, MediaKind::Video);
        QVERIFY(burnProbe.asset.hasAudio);
    }

    void testTimelineEditingAndMultiFileSplice() {
        // 1. TimelineOps split, delete-range, crop, reorder, playback jump
        auto segs = timeline::ensureBaselineTimeline({}, 20.0);
        QCOMPARE(segs.size(), std::size_t(1));
        QCOMPARE(segs[0].startSec, 0.0);
        QCOMPARE(segs[0].endSec, 20.0);

        QVERIFY(timeline::splitSegmentsAt(segs, 5.0, 20.0));
        QVERIFY(timeline::splitSegmentsAt(segs, 12.0, 20.0));
        QCOMPARE(segs.size(), std::size_t(3));
        QVERIFY(std::abs(segs[1].startSec - 5.0) < 1e-4 && std::abs(segs[1].endSec - 12.0) < 1e-4);

        // Delete straddling range [3.0 .. 7.0]
        QVERIFY(timeline::deleteRangeFromSegments(segs, 3.0, 7.0, 20.0));
        QCOMPARE(segs.size(), std::size_t(3));
        QVERIFY(std::abs(segs[0].endSec - 3.0) < 1e-4);
        QVERIFY(std::abs(segs[1].startSec - 7.0) < 1e-4 && std::abs(segs[1].endSec - 12.0) < 1e-4);

        // Delete interior range [8.0 .. 10.0]
        QVERIFY(timeline::deleteRangeFromSegments(segs, 8.0, 10.0, 20.0));
        QCOMPARE(segs.size(), std::size_t(4));
        QVERIFY(std::abs(segs[1].startSec - 7.0) < 1e-4 && std::abs(segs[1].endSec - 8.0) < 1e-4);
        QVERIFY(std::abs(segs[2].startSec - 10.0) < 1e-4 && std::abs(segs[2].endSec - 12.0) < 1e-4);

        // Crop outer bounds to [1.0 .. 15.0]
        QVERIFY(timeline::cropSegmentsToRange(segs, 1.0, 15.0, 20.0));
        QCOMPARE(segs.size(), std::size_t(4));
        QVERIFY(std::abs(segs.front().startSec - 1.0) < 1e-4);
        QVERIFY(std::abs(segs.back().endSec - 15.0) < 1e-4);
        // Kept duration: (3-1) + (8-7) + (12-10) + (15-12) = 2 + 1 + 2 + 3 = 8s
        QVERIFY(std::abs(timeline::computeTotalSegmentsDuration(segs) - 8.0) < 1e-4);

        // Playback jump across deleted gaps
        bool reachedEnd = false;
        QVERIFY(!timeline::findNextPlaybackJump(segs, 2.0, &reachedEnd).has_value());
        QVERIFY(!reachedEnd);
        const auto gapJump = timeline::findNextPlaybackJump(segs, 4.5, &reachedEnd);
        QVERIFY(gapJump.has_value());
        QVERIFY(std::abs(*gapJump - 7.0) < 1e-4);
        QVERIFY(!timeline::findNextPlaybackJump(segs, 18.0, &reachedEnd).has_value());
        QVERIFY(reachedEnd);

        // Reorder and remap subtitles onto edited output timeline
        QVERIFY(timeline::moveSegmentOrder(segs, 3, -3)); // Move [12..15] to position 0
        QVERIFY(std::abs(segs[0].startSec - 12.0) < 1e-4);

        const std::vector<SubtitleSegment> subs = {
            {1, 1.5, 2.5, QStringLiteral("Early Cue")},
            {2, 4.0, 6.0, QStringLiteral("Deleted Gap Cue")},
            {3, 12.5, 14.0, QStringLiteral("Moved Last Cue")}
        };
        const auto remapped = timeline::remapSubtitlesToTimelineSegments(segs, subs);
        QCOMPARE(remapped.size(), std::size_t(2));
        // [12..15] became output [0..3], so 12.5..14.0 -> 0.5..2.0
        QCOMPARE(remapped[0].text, QStringLiteral("Moved Last Cue"));
        QVERIFY(std::abs(remapped[0].startSec - 0.5) < 1e-4);
        QVERIFY(std::abs(remapped[0].endSec - 2.0) < 1e-4);
        // [1..3] became output [3..5], so 1.5..2.5 -> 3.5..4.5
        QCOMPARE(remapped[1].text, QStringLiteral("Early Cue"));
        QVERIFY(std::abs(remapped[1].startSec - 3.5) < 1e-4);
        QVERIFY(std::abs(remapped[1].endSec - 4.5) < 1e-4);

        const auto rippled = timeline::rippleShiftSubtitlesAfterDelete(subs, 3.0, 7.0);
        QCOMPARE(rippled.size(), std::size_t(2));
        QCOMPARE(rippled[1].text, QStringLiteral("Moved Last Cue"));
        QVERIFY(std::abs(rippled[1].startSec - 8.5) < 1e-4);

        // Slice selection [0..6] -> 2 parts; then [8..12] inside Part 2 -> trim only Part 2, duplicate, mute
        auto sliced = timeline::ensureBaselineTimeline({}, 20.0);
        QString slicedFocus;
        QVERIFY(timeline::splitSegmentsByRange(sliced, 0.0, 6.0, 20.0, &slicedFocus));
        QCOMPARE(sliced.size(), std::size_t(2));
        QVERIFY(std::abs(sliced[0].startSec - 0.0) < 1e-4 && std::abs(sliced[0].endSec - 6.0) < 1e-4);
        QVERIFY(std::abs(sliced[1].startSec - 6.0) < 1e-4 && std::abs(sliced[1].endSec - 20.0) < 1e-4);

        // Trim only Part 2 to [8..14] while keeping Part 1 [0..6] untouched
        QVERIFY(timeline::trimSingleSegmentToRange(sliced, sliced[1].id, 8.0, 14.0));
        QCOMPARE(sliced.size(), std::size_t(2));
        QVERIFY(std::abs(sliced[0].endSec - 6.0) < 1e-4);
        QVERIFY(std::abs(sliced[1].startSec - 8.0) < 1e-4 && std::abs(sliced[1].endSec - 14.0) < 1e-4);

        // Duplicate Part 1 & toggle Mute on Part 2
        QString dupId;
        QVERIFY(timeline::duplicateSegmentById(sliced, sliced[0].id, &dupId));
        QCOMPARE(sliced.size(), std::size_t(3));
        bool isMuted = false;
        QVERIFY(timeline::toggleMuteSegmentById(sliced, sliced[2].id, &isMuted));
        QVERIFY(isMuted);
        QVERIFY(sliced[2].muted);
        QVERIFY(timeline::trimSegmentEdgeToTime(sliced, sliced[0].id, false, 4.5));
        QVERIFY(std::abs(sliced[0].endSec - 4.5) < 1e-4);

        // Two-split -> delete middle -> merge check (contiguity vs gap + seam dissolve)
        auto tri = timeline::ensureBaselineTimeline({}, 20.0);
        QVERIFY(timeline::splitSegmentsAt(tri, 5.0, 20.0));
        QVERIFY(timeline::splitSegmentsAt(tri, 12.0, 20.0));
        QCOMPARE(tri.size(), std::size_t(3));
        // Dissolve first seam seamlessly
        QVERIFY(timeline::mergeSegmentWithNext(tri, tri[0].id));
        QCOMPARE(tri.size(), std::size_t(2));
        QVERIFY(std::abs(tri[0].endSec - 12.0) < 1e-4);
        // Re-split -> delete middle [5..12] -> confirm non-contiguous fails direct seam merge
        QVERIFY(timeline::splitSegmentsAt(tri, 5.0, 20.0));
        QCOMPARE(tri.size(), std::size_t(3));
        QVERIFY(timeline::removeSegmentById(tri, tri[1].id));
        QCOMPARE(tri.size(), std::size_t(2));
        QVERIFY(!timeline::areSegmentsContiguous(tri[0], tri[1]));
        QVERIFY(!timeline::mergeSegmentWithNext(tri, tri[0].id));
        QCOMPARE(timeline::mergeAllAdjacentSegments(tri), 0);

        const QString sliceFilterCheck = TranscodeQueueManager::buildConcatFilterScript(
            [&]() {
                ConvertTask t;
                t.preset.exportMode = ExportMode::ConcatKeepAudio;
                t.preset.keepSegments = sliced;
                return t;
            }(),
            true);
        QVERIFY(sliceFilterCheck.contains(QStringLiteral(",volume=0")));

        // 2. Real FFmpeg end-to-end: reordered audio crossfade concat + heterogeneous multi-file audio & video splice
        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString audioMonoWav = tempDir.filePath(QStringLiteral("a1_mono.wav"));
        const QString audioStereoMp3 = tempDir.filePath(QStringLiteral("a2_stereo.mp3"));
        const QString videoSilent = tempDir.filePath(QStringLiteral("v1_silent.mp4"));
        const QString videoWithAudio = tempDir.filePath(QStringLiteral("v2_av.mp4"));

        auto runGen = [&](const QStringList& fArgs, const char* msg) {
            QProcess p;
            p.start(ffmpegExe, fArgs);
            QVERIFY2(p.waitForFinished(15000), msg);
            QCOMPARE(p.exitCode(), 0);
        };
        runGen({QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=2.5"),
                QStringLiteral("-ac"), QStringLiteral("1"), audioMonoWav}, "gen a1");
        runGen({QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=660:sample_rate=48000:duration=1.5"),
                QStringLiteral("-ac"), QStringLiteral("2"), audioStereoMp3}, "gen a2");
        runGen({QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("color=c=#1e293b:s=320x240:d=1.5:r=24"),
                QStringLiteral("-c:v"), QStringLiteral("mpeg4"), videoSilent}, "gen v1");
        runGen({QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("testsrc=duration=1.5:size=480x360:rate=30"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=523:sample_rate=44100:duration=1.5"),
                QStringLiteral("-ac"), QStringLiteral("2"), QStringLiteral("-c:v"), QStringLiteral("mpeg4"),
                QStringLiteral("-c:a"), QStringLiteral("aac"), QStringLiteral("-shortest"), videoWithAudio}, "gen v2");

        const ProbeResult pA1 = MediaProbe::probeFile(audioMonoWav);
        const ProbeResult pA2 = MediaProbe::probeFile(audioStereoMp3);
        const ProbeResult pV1 = MediaProbe::probeFile(videoSilent);
        const ProbeResult pV2 = MediaProbe::probeFile(videoWithAudio);
        QVERIFY(pA1.success && pA2.success && pV1.success && pV2.success);

        TranscodeQueueManager queue;

        // Task A: In-timeline reordered audio concat with crossfade
        ConvertTask xfadeConcatTask;
        xfadeConcatTask.assetId = pA1.asset.id;
        xfadeConcatTask.sourcePath = audioMonoWav;
        xfadeConcatTask.sourceName = pA1.asset.fileName;
        xfadeConcatTask.preset.exportMode = ExportMode::ConcatKeepAudio;
        xfadeConcatTask.preset.format = AudioOutputFormat::MP3;
        xfadeConcatTask.preset.segmentCrossfadeSec = 0.20;
        xfadeConcatTask.preset.keepSegments = {
            {QStringLiteral("id2"), QStringLiteral("Tail"), 1.5, 2.5},
            {QStringLiteral("id1"), QStringLiteral("Head"), 0.0, 1.0}
        };
        xfadeConcatTask.preset.outputDir = tempDir.path();
        xfadeConcatTask.expectedDurationSec = 1.8;
        xfadeConcatTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(pA1.asset, xfadeConcatTask.preset);

        // Task B: Heterogeneous Multi-file Audio Splice (44.1kHz Mono WAV + 48kHz Stereo MP3 -> MP3)
        ConvertTask spliceAudioTask;
        spliceAudioTask.assetId = QStringLiteral("splice-a");
        spliceAudioTask.sourcePath = audioMonoWav;
        spliceAudioTask.sourceName = QStringLiteral("splice_audio");
        spliceAudioTask.preset.exportMode = ExportMode::SpliceFilesAudio;
        spliceAudioTask.preset.format = AudioOutputFormat::MP3;
        spliceAudioTask.preset.normalizeLoudness = true;
        spliceAudioTask.preset.loudnessStandard = LoudnessStandard::ShortVideoMinus14;
        spliceAudioTask.preset.segmentCrossfadeSec = 0.25;
        spliceAudioTask.preset.spliceSources = {
            {audioMonoWav, QStringLiteral("a1"), 0, pA1.asset.durationSec, false, true, 0, 0},
            {audioStereoMp3, QStringLiteral("a2"), 0, pA2.asset.durationSec, false, true, 0, 0}
        };
        spliceAudioTask.preset.outputDir = tempDir.path();
        spliceAudioTask.expectedDurationSec = 3.75;
        spliceAudioTask.outputPath = tempDir.filePath(QStringLiteral("spliced_audio_out.mp3"));

        // Task C: Heterogeneous Multi-file Video Splice (320x240 silent + 480x360 with audio -> MP4)
        ConvertTask spliceVideoTask;
        spliceVideoTask.assetId = QStringLiteral("splice-v");
        spliceVideoTask.sourcePath = videoSilent;
        spliceVideoTask.sourceName = QStringLiteral("splice_video");
        spliceVideoTask.preset.exportMode = ExportMode::SpliceFilesVideo;
        spliceVideoTask.preset.spliceSources = {
            {videoSilent, QStringLiteral("v1"), 0, pV1.asset.durationSec, true, false, 320, 240},
            {videoWithAudio, QStringLiteral("v2"), 0, pV2.asset.durationSec, true, true, 480, 360}
        };
        spliceVideoTask.preset.outputDir = tempDir.path();
        spliceVideoTask.expectedDurationSec = 3.0;
        spliceVideoTask.outputPath = tempDir.filePath(QStringLiteral("spliced_video_out.mp4"));

        // Verify persistence preserves crossfade & spliceSources
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(QueuePersistence::saveTasks({spliceAudioTask, spliceVideoTask}));
        const auto savedQ = QueuePersistence::loadTasks();
        QCOMPARE(savedQ.size(), std::size_t(2));
        QVERIFY(std::abs(savedQ[0].preset.segmentCrossfadeSec - 0.25) < 1e-4);
        QCOMPARE(savedQ[1].preset.spliceSources.size(), std::size_t(2));
        QCOMPARE(savedQ[1].preset.spliceSources[0].hasAudio, false);
        QStandardPaths::setTestModeEnabled(false);

        int finishedCount = 0;
        connect(&queue, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            ++finishedCount;
        });

        queue.enqueueTasks({xfadeConcatTask, spliceAudioTask, spliceVideoTask});
        QTRY_VERIFY_WITH_TIMEOUT(finishedCount == 3, 25000);

        const ProbeResult outXfade = MediaProbe::probeFile(xfadeConcatTask.outputPath);
        QVERIFY(outXfade.success);
        QCOMPARE(outXfade.asset.kind, MediaKind::Audio);
        QVERIFY(outXfade.asset.durationSec >= 1.5 && outXfade.asset.durationSec <= 2.2);

        const ProbeResult outSpA = MediaProbe::probeFile(spliceAudioTask.outputPath);
        QVERIFY(outSpA.success);
        QCOMPARE(outSpA.asset.kind, MediaKind::Audio);
        QVERIFY(outSpA.asset.durationSec >= 3.4 && outSpA.asset.durationSec <= 4.3);

        const ProbeResult outSpV = MediaProbe::probeFile(spliceVideoTask.outputPath);
        QVERIFY(outSpV.success);
        QCOMPARE(outSpV.asset.kind, MediaKind::Video);
        QVERIFY(outSpV.asset.hasAudio);
        QVERIFY(outSpV.asset.durationSec >= 2.6 && outSpV.asset.durationSec <= 3.4);
    }

    void testMultiFormatSubtitleRoundTripAndBurnIn() {
        // 1. Extension & format metadata checks
        const QStringList supportedExts = {
            QStringLiteral("srt"), QStringLiteral("vtt"), QStringLiteral("ass"),
            QStringLiteral("ssa"), QStringLiteral("lrc"), QStringLiteral("sbv"),
            QStringLiteral("ttml"), QStringLiteral("dfxp"), QStringLiteral("xml"),
            QStringLiteral("bcc"), QStringLiteral("json"), QStringLiteral("csv"),
            QStringLiteral("ASS"), QStringLiteral("SRT")
        };
        for (const QString& ext : supportedExts) {
            QVERIFY2(isSupportedSubtitleExtension(ext), qPrintable(ext));
        }
        QVERIFY(!isSupportedSubtitleExtension(QStringLiteral("txt")));
        QVERIFY(!isSupportedSubtitleExtension(QStringLiteral("mp4")));
        QCOMPARE(subtitleFormatExtension(SubtitleExportFormat::Ass), QStringLiteral("ass"));
        QCOMPARE(subtitleFormatExtension(SubtitleExportFormat::Ttml), QStringLiteral("ttml"));
        QVERIFY(subtitleFileDialogFilter().contains(QStringLiteral("*.ass")));
        QVERIFY(subtitleFileDialogFilter().contains(QStringLiteral("*.bcc")));

        const std::vector<SubtitleSegment> subs = {
            {1, 0.50, 2.75, QStringLiteral("Hello World | 你好世界")},
            {2, 3.20, 6.40, QStringLiteral("Line \"quoted\", with comma\nSecond line & more")}
        };

        SubtitleBurnStyle style;
        style.fontName = QStringLiteral("Microsoft YaHei");
        style.fontSize = 24;
        style.primaryColorHex = QStringLiteral("#FFFFFF");
        style.secondaryColorHex = QStringLiteral("#FACC15");
        style.outlineColorHex = QStringLiteral("#111827");
        style.applyBilingualSecondaryColor = true;

        // 2. SRT & VTT
        const QString srtOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Srt);
        const auto srtParsed = SpeechTranscriber::parseSubtitleText(srtOut);
        QCOMPARE(srtParsed.size(), std::size_t(2));
        QVERIFY(std::abs(srtParsed[0].startSec - 0.50) < 0.01);
        QCOMPARE(srtParsed[1].text, subs[1].text);

        const QString vttOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Vtt);
        QVERIFY(vttOut.startsWith(QStringLiteral("WEBVTT")));
        const auto vttParsed = SpeechTranscriber::parseSubtitleText(vttOut);
        QCOMPARE(vttParsed.size(), std::size_t(2));
        QCOMPARE(vttParsed[0].text, subs[0].text);

        // 3. ASS with style header + bilingual inline color tag
        const QString assOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Ass, style);
        QVERIFY(assOut.contains(QStringLiteral("[V4+ Styles]")));
        QVERIFY(assOut.contains(QStringLiteral("{\\c&H0015CCFA&}")));
        QVERIFY(assOut.contains(QStringLiteral("\\N")));
        const auto assParsed = SpeechTranscriber::parseSubtitleText(assOut);
        QCOMPARE(assParsed.size(), std::size_t(2));
        QCOMPARE(assParsed[0].text, QStringLiteral("Hello World\n你好世界"));
        QCOMPARE(assParsed[1].text, subs[1].text);
        QVERIFY(std::abs(assParsed[1].endSec - 6.40) < 0.02);

        // 4. LRC synced lyrics
        const QString lrcOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Lrc);
        QVERIFY(lrcOut.contains(QStringLiteral("[re:MultimediaWorkbench]")));
        QVERIFY(lrcOut.contains(QStringLiteral("[00:00.50]Hello World | 你好世界")));
        const auto lrcParsed = SpeechTranscriber::parseSubtitleText(lrcOut);
        QCOMPARE(lrcParsed.size(), std::size_t(2));
        QVERIFY(std::abs(lrcParsed[0].startSec - 0.50) < 0.02);
        QVERIFY(std::abs(lrcParsed[0].endSec - 2.75) < 0.02);

        // 5. YouTube SBV
        const QString sbvOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Sbv);
        QVERIFY(sbvOut.contains(QStringLiteral("0:00:00.500,0:00:02.750")));
        const auto sbvParsed = SpeechTranscriber::parseSubtitleText(sbvOut);
        QCOMPARE(sbvParsed.size(), std::size_t(2));
        QCOMPARE(sbvParsed[1].text, subs[1].text);

        // 6. TTML XML (entities + <br/>)
        const QString ttmlOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Ttml);
        QVERIFY(ttmlOut.contains(QStringLiteral("<tt")));
        QVERIFY(ttmlOut.contains(QStringLiteral("begin=\"00:00:00.500\"")));
        QVERIFY(ttmlOut.contains(QStringLiteral("<br/>")));
        const auto ttmlParsed = SpeechTranscriber::parseSubtitleText(ttmlOut);
        QCOMPARE(ttmlParsed.size(), std::size_t(2));
        QCOMPARE(ttmlParsed[1].text, subs[1].text);

        // 7. JSON (standard + Bilibili .bcc)
        const QString jsonOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Json);
        const auto jsonParsed = SpeechTranscriber::parseSubtitleText(jsonOut);
        QCOMPARE(jsonParsed.size(), std::size_t(2));
        QCOMPARE(jsonParsed[1].text, subs[1].text);

        const QString bccJson = QStringLiteral(
            "{\"font_size\":0.4,\"body\":["
            "{\"from\":1.0,\"to\":2.5,\"location\":2,\"content\":\"B站首行字幕\"},"
            "{\"from\":2.8,\"to\":4.2,\"location\":2,\"content\":\"B站第二条字幕\"}"
            "]}");
        const auto bccParsed = SpeechTranscriber::parseSubtitleText(bccJson);
        QCOMPARE(bccParsed.size(), std::size_t(2));
        QCOMPARE(bccParsed[0].text, QStringLiteral("B站首行字幕"));
        QVERIFY(std::abs(bccParsed[1].endSec - 4.2) < 0.01);

        // 8. CSV (UTF-8 BOM, escaped quotes, embedded comma & newline)
        const QString csvOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Csv);
        QVERIFY(!csvOut.isEmpty() && csvOut.at(0) == QChar(0xFEFF));
        const auto csvParsed = SpeechTranscriber::parseSubtitleText(csvOut);
        QCOMPARE(csvParsed.size(), std::size_t(2));
        QCOMPARE(csvParsed[1].text, subs[1].text);

        // 9. Markdown & Plain Text formatting sanity check
        const QString mdOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Markdown);
        QVERIFY(mdOut.contains(QStringLiteral("# 语音转录时间轴文稿")));
        QVERIFY(mdOut.contains(QStringLiteral("00:00:00.500")));
        const QString txtOut = SpeechTranscriber::formatSubtitles(subs, SubtitleExportFormat::Txt);
        QVERIFY(txtOut.contains(QStringLiteral("Hello World | 你好世界")));

        // 10. File parse round-trip + real FFmpeg VideoBurnSubtitles from .lrc and .ass
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString srcVideo = tempDir.filePath(QStringLiteral("sub_fmt_src.mp4"));
        const QString subLrc = tempDir.filePath(QStringLiteral("test_sub.lrc"));
        const QString subAss = tempDir.filePath(QStringLiteral("test_sub.ass"));

        const std::vector<SubtitleSegment> shortSubs = {
            {1, 0.20, 1.40, QStringLiteral("LRC First Cue | 歌词首句")},
            {2, 1.60, 2.70, QStringLiteral("Second Bilingual Line")}
        };
        {
            QFile fl(subLrc);
            QVERIFY(fl.open(QIODevice::WriteOnly));
            fl.write(SpeechTranscriber::formatAsLrc(shortSubs).toUtf8());
        }
        {
            QFile fa(subAss);
            QVERIFY(fa.open(QIODevice::WriteOnly));
            fa.write(SpeechTranscriber::formatAsAss(shortSubs, style).toUtf8());
        }
        QCOMPARE(SpeechTranscriber::parseSubtitleFile(subLrc).size(), std::size_t(2));
        QCOMPARE(SpeechTranscriber::parseSubtitleFile(subAss).size(), std::size_t(2));

        const QString ffmpegPath = QCoreApplication::applicationDirPath() + QStringLiteral("/../ffmpeg.exe");
        QVERIFY2(QFile::exists(ffmpegPath), qPrintable(ffmpegPath));
        {
            QProcess p;
            p.start(ffmpegPath, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("testsrc=size=320x240:rate=25:duration=3.0"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=3.0"),
                QStringLiteral("-c:v"), QStringLiteral("libx264"),
                QStringLiteral("-preset"), QStringLiteral("ultrafast"),
                QStringLiteral("-c:a"), QStringLiteral("aac"),
                srcVideo
            });
            QVERIFY(p.waitForFinished(15000));
            QCOMPARE(p.exitCode(), 0);
        }

        const ProbeResult probe = MediaProbe::probeFile(srcVideo);
        QVERIFY(probe.success);

        TranscodeQueueManager queue;
        ConvertTask burnLrcTask;
        burnLrcTask.assetId = probe.asset.id;
        burnLrcTask.sourcePath = srcVideo;
        burnLrcTask.sourceName = QStringLiteral("burn_lrc");
        burnLrcTask.preset.exportMode = ExportMode::VideoBurnSubtitles;
        burnLrcTask.preset.subtitleFilePath = subLrc;
        burnLrcTask.preset.subtitleStyle = style;
        burnLrcTask.preset.outputDir = tempDir.path();
        burnLrcTask.expectedDurationSec = 3.0;
        burnLrcTask.outputPath = tempDir.filePath(QStringLiteral("burned_from_lrc.mp4"));

        ConvertTask burnAssTask;
        burnAssTask.assetId = probe.asset.id;
        burnAssTask.sourcePath = srcVideo;
        burnAssTask.sourceName = QStringLiteral("burn_ass");
        burnAssTask.preset = burnLrcTask.preset;
        burnAssTask.preset.subtitleFilePath = subAss;
        burnAssTask.expectedDurationSec = 3.0;
        burnAssTask.outputPath = tempDir.filePath(QStringLiteral("burned_from_ass.mp4"));

        int finishedCount = 0;
        QStringList errors;
        connect(&queue, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            if (t.status != TaskStatus::Completed) {
                errors << t.errorMessage;
            }
            ++finishedCount;
        });

        queue.enqueueTasks({burnLrcTask, burnAssTask});
        QTRY_VERIFY_WITH_TIMEOUT(finishedCount == 2, 25000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral(" | "))));

        QVERIFY(MediaProbe::probeFile(burnLrcTask.outputPath).success);
        QVERIFY(MediaProbe::probeFile(burnAssTask.outputPath).success);
    }

    void testAdaptiveZoomAndSubtitlePositioning() {
        // 1. Duration-adaptive waveform max zoom across seconds vs hours
        QCOMPARE(timeline::computeWaveformMaxZoom(0.4), 4.0);
        QCOMPARE(timeline::computeWaveformMaxZoom(2.0), 8.0);
        QCOMPARE(timeline::computeWaveformMaxZoom(180.0), 720.0);
        QCOMPARE(timeline::computeWaveformMaxZoom(10800.0), 43200.0);
        QCOMPARE(timeline::computeWaveformMaxZoom(36000.0), 50000.0);

        // Ruler tick steps across sub-second zoom vs multi-hour overview
        const double subSecStep = timeline::chooseTimelineTickInterval(0.4, 1000);
        QVERIFY(subSecStep > 0.0 && subSecStep <= 0.1);
        const double multiHourStep = timeline::chooseTimelineTickInterval(14400.0, 1000);
        QVERIFY(multiHourStep >= 1800.0);

        // 2. Subtitle alignment helpers, ASS generation & force_style
        QCOMPARE(clampSubtitleAlignment(8), 8);
        QCOMPARE(clampSubtitleAlignment(0), 2);
        QCOMPARE(clampSubtitleAlignment(99), 2);
        QCOMPARE(subtitleAlignmentDisplayName(5), QStringLiteral("画面正中 (居中大字)"));
        QCOMPARE(subtitleAlignmentDisplayName(8), QStringLiteral("顶部居中"));

        SubtitleBurnStyle topStyle;
        topStyle.fontName = QStringLiteral("Microsoft YaHei");
        topStyle.fontSize = 24;
        topStyle.alignment = 8;
        topStyle.marginV = 36;
        const QString forceTop = buildSubtitleForceStyle(topStyle);
        QVERIFY(forceTop.contains(QStringLiteral("Alignment=8")));
        QVERIFY(forceTop.contains(QStringLiteral("MarginV=36")));

        const std::vector<SubtitleSegment> subs = {
            {1, 0.25, 1.50, QStringLiteral("Top Subtitle | 顶部双语字幕")}
        };
        const QString assTop = SpeechTranscriber::formatAsAss(subs, topStyle);
        QVERIFY(assTop.contains(QStringLiteral(",8,10,10,36,1")));

        // 3. Settings & QueuePersistence round-trip for alignment
        QStandardPaths::setTestModeEnabled(true);
        AppSettings::instance().initialize();
        AppConfig cfg = AppSettings::instance().config();
        cfg.defaultBurnStyle = topStyle;
        AppSettings::instance().updateConfig(cfg);
        AppSettings::instance().initialize();
        QCOMPARE(AppSettings::instance().config().defaultBurnStyle.alignment, 8);
        QCOMPARE(AppSettings::instance().config().defaultBurnStyle.marginV, 36);

        ConvertTask t;
        t.taskId = QStringLiteral("align-task-1");
        t.sourcePath = QStringLiteral("E:/clip.mp4");
        t.outputPath = QStringLiteral("E:/clip_top.mp4");
        t.preset.exportMode = ExportMode::VideoBurnSubtitles;
        t.preset.subtitleFilePath = QStringLiteral("E:/clip.srt");
        t.preset.subtitleStyle = topStyle;
        QVERIFY(QueuePersistence::saveTasks({t}));
        const auto loaded = QueuePersistence::loadTasks();
        QCOMPARE(loaded.size(), std::size_t(1));
        QCOMPARE(loaded[0].preset.subtitleStyle.alignment, 8);
        QCOMPARE(loaded[0].preset.subtitleStyle.marginV, 36);
        QStandardPaths::setTestModeEnabled(false);

        // 4. TranscodeQueue command builder handles native ASS vs styled SRT
        const QString srtCmd = TranscodeQueueManager::buildFfmpegArgs(t, QStringLiteral("E:/out.mp4"), QString(), QStringLiteral("E:/styled.srt")).join(QLatin1Char(' '));
        QVERIFY(srtCmd.contains(QStringLiteral("force_style=")));
        QVERIFY(srtCmd.contains(QStringLiteral("Alignment=8")));

        t.preset.subtitleFilePath = QStringLiteral("E:/clip.ass");
        const QString assCmd = TranscodeQueueManager::buildFfmpegArgs(t, QStringLiteral("E:/out.mp4")).join(QLatin1Char(' '));
        QVERIFY(assCmd.contains(QStringLiteral("subtitles='E\\:/clip.ass'")));
        QVERIFY(!assCmd.contains(QStringLiteral("force_style=")));
    }

    void testEnterpriseSettingsBackupAndVideoPresets() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QStandardPaths::setTestModeEnabled(true);

        AppSettings::instance().initialize(tempDir.filePath(QStringLiteral("ent_settings.json")));
        AppConfig cfg = AppSettings::instance().config();
        cfg.defaultAudioFormat = AudioOutputFormat::FLAC;
        cfg.defaultAudioBitrateKbps = 256;
        cfg.defaultConflictStrategy = ConflictStrategy::Overwrite;
        cfg.exportToSourceDir = true;
        cfg.defaultVideoQuality = VideoQualityPreset::HighQuality;
        cfg.seekStepSec = 10;
        cfg.silenceThresholdDb = -42.5;
        cfg.silenceMinDurationSec = 0.9;
        cfg.autoApplySubtitlesToVideo = false;
        cfg.aiRequestTimeoutSec = 240;
        cfg.networkProxyMode = NetworkProxyMode::Direct;
        cfg.customProxyUrl = QStringLiteral("http://127.0.0.1:7890");
        for (auto& prof : cfg.aiProfiles) {
            if (prof.id == QStringLiteral("dashscope-qwen-omni")) {
                prof.apiKey = QStringLiteral("dummy-test-key-123");
            }
        }
        AppSettings::instance().updateConfig(cfg);

        // Reload and verify all new settings persisted accurately
        AppSettings::instance().initialize(tempDir.filePath(QStringLiteral("ent_settings.json")));
        const AppConfig r = AppSettings::instance().config();
        QCOMPARE(r.defaultAudioFormat, AudioOutputFormat::FLAC);
        QCOMPARE(r.defaultAudioBitrateKbps, 256);
        QCOMPARE(r.defaultConflictStrategy, ConflictStrategy::Overwrite);
        QCOMPARE(r.exportToSourceDir, true);
        QCOMPARE(r.defaultVideoQuality, VideoQualityPreset::HighQuality);
        QCOMPARE(r.seekStepSec, 10);
        QVERIFY(std::abs(r.silenceThresholdDb - (-42.5)) < 1e-4);
        QVERIFY(std::abs(r.silenceMinDurationSec - 0.9) < 1e-4);
        QCOMPARE(r.autoApplySubtitlesToVideo, false);
        QCOMPARE(r.aiRequestTimeoutSec, 240);
        QCOMPARE(r.networkProxyMode, NetworkProxyMode::Direct);
        QCOMPARE(r.customProxyUrl, QStringLiteral("http://127.0.0.1:7890"));

        // Backup export: scrubbed vs with secrets + import round-trip
        const QString scrubbedPath = tempDir.filePath(QStringLiteral("backup_scrubbed.json"));
        const QString fullPath = tempDir.filePath(QStringLiteral("backup_full.json"));
        QVERIFY(AppSettings::instance().exportConfigJson(scrubbedPath, false));
        QVERIFY(AppSettings::instance().exportConfigJson(fullPath, true));

        AppSettings::instance().resetToDefaults();
        QCOMPARE(AppSettings::instance().config().seekStepSec, 5);
        QCOMPARE(AppSettings::instance().config().defaultVideoQuality, VideoQualityPreset::Balanced);

        QString err;
        QVERIFY2(AppSettings::instance().importConfigJson(scrubbedPath, &err), qPrintable(err));
        const auto scrubbedProf = AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-omni"));
        QVERIFY(scrubbedProf.has_value());
        QVERIFY(scrubbedProf->apiKey.isEmpty());

        QVERIFY2(AppSettings::instance().importConfigJson(fullPath, &err), qPrintable(err));
        const auto fullProf = AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-omni"));
        QVERIFY(fullProf.has_value());
        QCOMPARE(fullProf->apiKey, QStringLiteral("dummy-test-key-123"));
        QCOMPARE(AppSettings::instance().config().defaultAudioFormat, AudioOutputFormat::FLAC);

        // Temp workbench cleanup helpers inside test-mode AppData
        const QString subDir = QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("subtitles"));
        QDir().mkpath(subDir);
        {
            QFile tf(QDir(subDir).filePath(QStringLiteral("preview_dummy.ass")));
            QVERIFY(tf.open(QIODevice::WriteOnly));
            tf.write(QByteArray(1024, 'x'));
        }
        QVERIFY(AppSettings::tempWorkbenchBytes() >= 1024);
        AppSettings::clearTempWorkbenchFiles();
        QCOMPARE(AppSettings::tempWorkbenchBytes(), qint64(0));

        // VideoQualityPreset FFmpeg arguments + QueuePersistence
        ConvertTask vt;
        vt.taskId = QStringLiteral("vq-task-1");
        vt.sourcePath = QStringLiteral("E:/v.mp4");
        vt.outputPath = QStringLiteral("E:/v_sub.mp4");
        vt.preset.exportMode = ExportMode::VideoBurnSubtitles;
        vt.preset.subtitleFilePath = QStringLiteral("E:/v.srt");
        vt.preset.videoQuality = VideoQualityPreset::HighQuality;

        const QString hqCmd = TranscodeQueueManager::buildFfmpegArgs(vt, QStringLiteral("E:/tmp.mp4")).join(QLatin1Char(' '));
        QVERIFY(hqCmd.contains(QStringLiteral("-preset slow -crf 17")));

        vt.preset.videoQuality = VideoQualityPreset::FastSmall;
        const QString fsCmd = TranscodeQueueManager::buildFfmpegArgs(vt, QStringLiteral("E:/tmp.mp4")).join(QLatin1Char(' '));
        QVERIFY(fsCmd.contains(QStringLiteral("-preset veryfast -crf 23")));

        QVERIFY(QueuePersistence::saveTasks({vt}));
        const auto qLoaded = QueuePersistence::loadTasks();
        QCOMPARE(qLoaded.size(), std::size_t(1));
        QCOMPARE(qLoaded[0].preset.videoQuality, VideoQualityPreset::FastSmall);

        AppSettings::instance().resetToDefaults();
        QStandardPaths::setTestModeEnabled(false);
    }

    void testQwenAcousticChunkingAndTimestampAlignment() {
        // 1. Conversational prose + fenced JSON object wrapper + key aliases + string/ms timestamps
        const QString proseObject = QStringLiteral(
            "好的，下面是识别结果：\n"
            "```json\n"
            "{\"segments\": ["
            "{\"start_time\": \"00:02.500\", \"end_time\": \"00:06.250\", \"content\": \"第一句字符串时间\"},"
            "{\"from\": \"12.5\", \"to\": \"15.8s\", \"sentence\": \"第二句浮点带单位\"},"
            "{\"start\": \"16000ms\", \"end\": \"17800ms\", \"text\": \"第三句毫秒后缀\"}"
            "]}\n"
            "```\n"
            "请核对。");
        const auto objSegs = AiSpeechService::parseQwenChatSubtitles(proseObject, 30.0, 18.0);
        QCOMPARE(objSegs.size(), std::size_t(3));
        QCOMPARE(objSegs[0].text, QStringLiteral("第一句字符串时间"));
        QVERIFY(std::abs(objSegs[0].startSec - 32.5) < 1e-3);
        QVERIFY(std::abs(objSegs[0].endSec - 36.25) < 1e-3);
        QVERIFY(std::abs(objSegs[1].startSec - 42.5) < 1e-3);
        QVERIFY(std::abs(objSegs[1].endSec - 45.8) < 1e-3);
        QVERIFY(std::abs(objSegs[2].startSec - 46.0) < 1e-3);
        QVERIFY(std::abs(objSegs[2].endSec - 47.8) < 1e-3);

        // 2. Unlabeled millisecond integer auto-scaling
        const QString msInts = QStringLiteral(
            "[{\"start\": 2500, \"end\": 6800, \"text\": \"毫秒整数识别\"}]");
        const auto msSegs = AiSpeechService::parseQwenChatSubtitles(msInts, 40.0, 15.0);
        QCOMPARE(msSegs.size(), std::size_t(1));
        QVERIFY(std::abs(msSegs[0].startSec - 42.5) < 1e-3);
        QVERIFY(std::abs(msSegs[0].endSec - 46.8) < 1e-3);

        // 3. Overlapping + backward cues + chunk boundary clamping
        const QString messyCues = QStringLiteral(
            "["
            "{\"start\": 4.0, \"end\": 7.0, \"text\": \"A\"},"
            "{\"start\": 2.0, \"end\": 6.5, \"text\": \"B\"},"
            "{\"start\": 6.0, \"end\": 22.0, \"text\": \"C\"}"
            "]");
        const auto cleanCues = AiSpeechService::parseQwenChatSubtitles(messyCues, 10.0, 12.0);
        QCOMPARE(cleanCues.size(), std::size_t(3));
        for (std::size_t i = 0; i < cleanCues.size(); ++i) {
            QVERIFY(cleanCues[i].startSec >= 10.0);
            QVERIFY(cleanCues[i].endSec <= 22.0 + 1e-6);
            QVERIFY(cleanCues[i].endSec > cleanCues[i].startSec);
            if (i > 0) {
                QVERIFY(cleanCues[i].startSec >= cleanCues[i - 1].endSec - 1e-6);
            }
        }

        // 4. Flat-zero collapsed cues distributed across acoustic speech windows
        const std::vector<std::pair<double, double>> windows = {{1.0, 4.0}, {6.0, 10.0}};
        const QString flatZero = QStringLiteral(
            "[{\"start\": 0, \"end\": 0, \"text\": \"第一句无时间戳\"},"
            "{\"start\": 0, \"end\": 0, \"text\": \"第二句无时间戳\"}]");
        const auto distSegs = AiSpeechService::parseQwenChatSubtitles(flatZero, 20.0, 12.0, windows);
        QCOMPARE(distSegs.size(), std::size_t(2));
        QVERIFY(std::abs(distSegs[0].startSec - 21.0) < 1e-3);
        QVERIFY(std::abs(distSegs[0].endSec - 24.0) < 1e-3);
        QVERIFY(std::abs(distSegs[1].startSec - 26.0) < 1e-3);
        QVERIFY(std::abs(distSegs[1].endSec - 30.0) < 1e-3);

        // 5. Acoustic onset trimming (moves cue starting at 0.0 into detected speech window onset 1.2s)
        const std::vector<std::pair<double, double>> singleWin = {{1.2, 5.0}};
        const QString earlyDrift = QStringLiteral(
            "[{\"start\": 0.0, \"end\": 8.5, \"text\": \"人声区间裁剪\"}]");
        const auto snappedSegs = AiSpeechService::parseQwenChatSubtitles(earlyDrift, 10.0, 8.0, singleWin);
        QCOMPARE(snappedSegs.size(), std::size_t(1));
        QVERIFY(snappedSegs[0].startSec >= 11.19);
        QVERIFY(snappedSegs[0].endSec <= 15.2);

        // 6. Bracket range lines & Qwen audio timestamp tokens
        const QString textLines = QStringLiteral(
            "[00:01.200 --> 00:04.500] 文本行一\n"
            "<|5.00|>文本行二<|8.20|>\n");
        const auto lineSegs = AiSpeechService::parseQwenChatSubtitles(textLines, 5.0, 12.0);
        QCOMPARE(lineSegs.size(), std::size_t(2));
        QCOMPARE(lineSegs[0].text, QStringLiteral("文本行一"));
        QVERIFY(std::abs(lineSegs[0].startSec - 6.2) < 1e-3);
        QVERIFY(std::abs(lineSegs[1].startSec - 10.0) < 1e-3);
        QVERIFY(std::abs(lineSegs[1].endSec - 13.2) < 1e-3);

        // 7. Acoustic VAD chunking: skip leading silence [0..5s], skip long gap [12..18s], split >18s monologue
        auto makeSeg = [](const QString& lbl, double s, double e) {
            SegmentMarker m;
            m.label = lbl;
            m.startSec = s;
            m.endSec = e;
            return m;
        };
        std::vector<SegmentMarker> speechSegs;
        speechSegs.push_back(makeSeg(QStringLiteral("S1"), 5.0, 12.0));
        speechSegs.push_back(makeSeg(QStringLiteral("S2"), 18.0, 22.0));
        speechSegs.push_back(makeSeg(QStringLiteral("S3"), 23.0, 44.0));
        const auto vadChunks = AiSpeechService::buildAcousticQwenChunks(speechSegs, 45.0, 18.0);
        QVERIFY(vadChunks.size() >= 4);
        QVERIFY(vadChunks[0].startSec >= 4.8 && vadChunks[0].startSec <= 5.0);
        QVERIFY(vadChunks[1].startSec >= 17.8 && vadChunks[1].startSec <= 18.0);
        for (std::size_t i = 0; i < vadChunks.size(); ++i) {
            QVERIFY(vadChunks[i].durationSec > 0.1 && vadChunks[i].durationSec <= 18.0 + 1e-6);
            QVERIFY(!vadChunks[i].speechWindows.empty());
            if (i > 0) {
                const double prevEnd = vadChunks[i - 1].startSec + vadChunks[i - 1].durationSec;
                QVERIFY(vadChunks[i].startSec >= prevEnd - 1e-6);
            }
        }

        // 8. Empty speechSegments fallback -> uniform chunks <= maxChunkSec
        const auto fallbackChunks = AiSpeechService::buildAcousticQwenChunks({}, 40.0, 18.0);
        QCOMPARE(fallbackChunks.size(), std::size_t(3));
        QVERIFY(std::abs(fallbackChunks[0].startSec - 0.0) < 1e-6);
        QVERIFY(std::abs(fallbackChunks[0].durationSec - 18.0) < 1e-6);
        QVERIFY(std::abs(fallbackChunks[2].durationSec - 4.0) < 1e-6);
    }

    void testSubtitleBackgroundColorAndOpacity() {
        QCOMPARE(rgbaHexToAssColor(QStringLiteral("#FF0000"), 100), QStringLiteral("&H000000FF"));
        QCOMPARE(rgbaHexToAssColor(QStringLiteral("#FF0000"), 60), QStringLiteral("&H660000FF"));
        QCOMPARE(rgbaHexToAssColor(QStringLiteral("#0F172A"), 0), QStringLiteral("&HFF2A170F"));

        SubtitleBurnStyle bgStyle;
        bgStyle.fontName = QStringLiteral("Microsoft YaHei");
        bgStyle.fontSize = 24;
        bgStyle.primaryColorHex = QStringLiteral("#FFFFFF");
        bgStyle.secondaryColorHex = QStringLiteral("#FACC15");
        bgStyle.outlineColorHex = QStringLiteral("#000000");
        bgStyle.backgroundEnabled = true;
        bgStyle.backgroundColorHex = QStringLiteral("#FF0000");
        bgStyle.backgroundOpacityPct = 60;
        bgStyle.outlineWidth = 2.0;
        bgStyle.shadowDepth = 1.5;
        bgStyle.alignment = 5;
        bgStyle.marginV = 24;

        const QString forceBg = buildSubtitleForceStyle(bgStyle);
        QVERIFY(forceBg.contains(QStringLiteral("BorderStyle=3")));
        QVERIFY(forceBg.contains(QStringLiteral("OutlineColour=&H660000FF")));
        QVERIFY(forceBg.contains(QStringLiteral("BackColour=&H660000FF")));
        QVERIFY(forceBg.contains(QStringLiteral("Outline=6.0")));
        QVERIFY(forceBg.contains(QStringLiteral("Shadow=0.0")));

        const std::vector<SubtitleSegment> segs = {
            {1, 0.0, 2.0, QStringLiteral("Background Box Check")}
        };
        const QString assText = SpeechTranscriber::formatAsAss(segs, bgStyle);
        QVERIFY(assText.contains(QStringLiteral("&H660000FF,&H660000FF,0,0,0,0,100,100,0,0,3,6.0,0.0,5,10,10,24,1")));

        // Settings & QueuePersistence round-trip
        QStandardPaths::setTestModeEnabled(true);
        AppSettings::instance().initialize();
        AppConfig cfg = AppSettings::instance().config();
        cfg.defaultBurnStyle = bgStyle;
        AppSettings::instance().updateConfig(cfg);
        AppSettings::instance().initialize();
        const AppConfig reloaded = AppSettings::instance().config();
        QCOMPARE(reloaded.defaultBurnStyle.backgroundEnabled, true);
        QCOMPARE(reloaded.defaultBurnStyle.backgroundColorHex, QStringLiteral("#FF0000"));
        QCOMPARE(reloaded.defaultBurnStyle.backgroundOpacityPct, 60);

        ConvertTask t;
        t.taskId = QStringLiteral("bg-task-1");
        t.sourcePath = QStringLiteral("E:/demo.mp4");
        t.outputPath = QStringLiteral("E:/demo_bg.mp4");
        t.preset.exportMode = ExportMode::VideoBurnSubtitles;
        t.preset.subtitleStyle = bgStyle;
        QVERIFY(QueuePersistence::saveTasks({t}));
        const auto loaded = QueuePersistence::loadTasks();
        QCOMPARE(loaded.size(), std::size_t(1));
        QCOMPARE(loaded[0].preset.subtitleStyle.backgroundEnabled, true);
        QCOMPARE(loaded[0].preset.subtitleStyle.backgroundColorHex, QStringLiteral("#FF0000"));
        QCOMPARE(loaded[0].preset.subtitleStyle.backgroundOpacityPct, 60);

        AppSettings::instance().resetToDefaults();
        QStandardPaths::setTestModeEnabled(false);

        // End-to-end FFmpeg burn-in with BorderStyle=3 colored box onto generated frame
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString assPath = tempDir.filePath(QStringLiteral("bg_test.ass"));
        const QString outPng = tempDir.filePath(QStringLiteral("bg_rendered.png"));
        QFile assFile(assPath);
        QVERIFY(assFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
        assFile.write(assText.toUtf8());
        assFile.close();

        QString escAss = QDir::fromNativeSeparators(assPath);
        escAss.replace(QStringLiteral(":"), QStringLiteral("\\:"));
        escAss.replace(QStringLiteral("'"), QStringLiteral("\\'"));
        QProcess proc;
        proc.start(TranscodeQueueManager::findFfmpegExecutable(), {
            QStringLiteral("-y"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("color=c=0x16A34A:s=320x180:d=1"),
            QStringLiteral("-vf"), QStringLiteral("ass='%1'").arg(escAss),
            QStringLiteral("-frames:v"), QStringLiteral("1"),
            outPng
        });
        QVERIFY(proc.waitForFinished(15000));
        QCOMPARE(proc.exitCode(), 0);
        QImage rendered(outPng);
        QVERIFY(!rendered.isNull());
        bool sawBoxTint = false;
        for (int y = 0; y < rendered.height() && !sawBoxTint; ++y) {
            for (int x = 0; x < rendered.width(); ++x) {
                const QColor px = rendered.pixelColor(x, y);
                if (px.red() > 120 && px.green() < 120) {
                    sawBoxTint = true;
                    break;
                }
            }
        }
        QVERIFY(sawBoxTint);

        // Verify local environment secret injection populates empty profile keys without storing secrets in code
        AppConfig envCfg;
        envCfg.aiProfiles = AppSettings::createDefaultAiProfiles();
        QProcessEnvironment fakeEnv;
        fakeEnv.insert(QStringLiteral("DASHSCOPE_API_KEY"), QStringLiteral("local-env-qwen-placeholder"));
        fakeEnv.insert(QStringLiteral("TENCENT_SECRET_ID"), QStringLiteral("local-env-tc-id-placeholder"));
        fakeEnv.insert(QStringLiteral("TENCENT_SECRET_KEY"), QStringLiteral("local-env-tc-key-placeholder"));
        AppSettings::applyLocalEnvironmentSecrets(envCfg, fakeEnv);

        QString qwenResolved;
        QString tcIdResolved;
        QString tcSecResolved;
        for (const auto& p : envCfg.aiProfiles) {
            if (p.id == QStringLiteral("dashscope-qwen-omni")) qwenResolved = p.apiKey;
            if (p.id == QStringLiteral("tencent-cloud-asr")) {
                tcIdResolved = p.apiKey;
                tcSecResolved = p.secretKey;
            }
        }
        QCOMPARE(qwenResolved, QStringLiteral("local-env-qwen-placeholder"));
        QCOMPARE(tcIdResolved, QStringLiteral("local-env-tc-id-placeholder"));
        QCOMPARE(tcSecResolved, QStringLiteral("local-env-tc-key-placeholder"));
    }

    void testEnterpriseSecurityHardwareAndDiagnostics() {
        // 1. DPAPI secret protection at rest + legacy plaintext migration compatibility
        const QString plainSecret = QStringLiteral("enterprise-secret-value-2026");
        const QString protectedVal = AppSettings::protectSecretForLocalStorage(plainSecret);
        QVERIFY(protectedVal.startsWith(QStringLiteral("dpapi:v1:")));
        QVERIFY(protectedVal != plainSecret);
        QCOMPARE(AppSettings::unprotectSecretFromLocalStorage(protectedVal), plainSecret);
        QCOMPARE(AppSettings::unprotectSecretFromLocalStorage(QStringLiteral("legacy-plain-456")),
                 QStringLiteral("legacy-plain-456"));

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString cfgPath = tempDir.filePath(QStringLiteral("dpapi_settings.json"));
        AppSettings::instance().initialize(cfgPath);
        AppConfig cfg = AppSettings::instance().config();
        cfg.defaultVideoEncoder = VideoEncoderBackend::NvencH264;
        for (auto& prof : cfg.aiProfiles) {
            if (prof.id == QStringLiteral("dashscope-qwen-omni")) {
                prof.apiKey = plainSecret;
            }
        }
        AppSettings::instance().updateConfig(cfg);

        QFile diskFile(cfgPath);
        QVERIFY(diskFile.open(QIODevice::ReadOnly));
        const QByteArray rawDiskBytes = diskFile.readAll();
        QVERIFY(!rawDiskBytes.contains("enterprise-secret-value-2026"));
        QVERIFY(rawDiskBytes.contains("dpapi:v1:"));

        AppSettings::instance().initialize(cfgPath);
        QCOMPARE(AppSettings::instance().config().defaultVideoEncoder, VideoEncoderBackend::NvencH264);
        QCOMPARE(AppSettings::instance().findProfileById(QStringLiteral("dashscope-qwen-omni"))->apiKey, plainSecret);

        // 2. Log secret redaction
        const QString fakeAkid = QStringLiteral("AK") + QStringLiteral("IDLOCALTEST99887766");
        const QString fakeSk = QStringLiteral("sk") + QStringLiteral("-localunittesttoken998877");
        const QString rawLog = QStringLiteral(
            "HTTP fail Authorization: Bearer secret_token_999111 {\"apiKey\":\"my-secret-abc\"} %1 %2 path=C:/a/b.mp4")
            .arg(fakeAkid, fakeSk);
        const QString redacted = AppLogger::redactSensitiveText(rawLog);
        QVERIFY(!redacted.contains(QStringLiteral("secret_token_999111")));
        QVERIFY(!redacted.contains(QStringLiteral("my-secret-abc")));
        QVERIFY(!redacted.contains(fakeAkid));
        QVERIFY(!redacted.contains(fakeSk));
        QVERIFY(redacted.contains(QStringLiteral("***REDACTED***")));
        QVERIFY(redacted.contains(QStringLiteral("C:/a/b.mp4")));

        // 3. Hardware video encoder parser & FFmpeg command generation + MP4 audio compat
        const auto parsedEncs = TranscodeQueueManager::parseAvailableVideoEncoders(
            QStringLiteral("V..... libx264\nV....D h264_nvenc\nV..... h264_qsv\nV..... h264_amf\n"));
        QCOMPARE(parsedEncs.size(), std::size_t(4));
        QVERIFY(std::find(parsedEncs.begin(), parsedEncs.end(), VideoEncoderBackend::NvencH264) != parsedEncs.end());
        QVERIFY(std::find(parsedEncs.begin(), parsedEncs.end(), VideoEncoderBackend::QsvH264) != parsedEncs.end());
        QVERIFY(std::find(parsedEncs.begin(), parsedEncs.end(), VideoEncoderBackend::AmfH264) != parsedEncs.end());

        QVERIFY(!TranscodeQueueManager::isMp4CopyCompatibleAudioCodec(QStringLiteral("opus"), QStringLiteral("webm")));
        QVERIFY(!TranscodeQueueManager::isMp4CopyCompatibleAudioCodec(QStringLiteral("pcm_s16le"), QStringLiteral("avi")));
        QVERIFY(TranscodeQueueManager::isMp4CopyCompatibleAudioCodec(QStringLiteral("aac"), QStringLiteral("mp4")));

        ConvertTask nvTask;
        nvTask.taskId = QStringLiteral("hw-nv-1");
        nvTask.sourcePath = QStringLiteral("E:/demo.webm");
        nvTask.outputPath = QStringLiteral("E:/demo_sub.mp4");
        nvTask.preset.exportMode = ExportMode::VideoBurnSubtitles;
        nvTask.preset.subtitleFilePath = QStringLiteral("E:/demo.srt");
        nvTask.preset.videoEncoder = VideoEncoderBackend::NvencH264;
        nvTask.preset.videoQuality = VideoQualityPreset::HighQuality;
        nvTask.preset.sourceAudioCodec = QStringLiteral("opus");

        const QString nvCmd = TranscodeQueueManager::buildFfmpegArgs(nvTask, QStringLiteral("E:/tmp_out.mp4")).join(QLatin1Char(' '));
        QVERIFY(nvCmd.contains(QStringLiteral("-c:v h264_nvenc")));
        QVERIFY(nvCmd.contains(QStringLiteral("-pix_fmt yuv420p")));
        QVERIFY(nvCmd.contains(QStringLiteral("-movflags +faststart")));
        QVERIFY(nvCmd.contains(QStringLiteral("-c:a aac")));
        QVERIFY(nvCmd.contains(QStringLiteral("pad=ceil(iw/2)*2:ceil(ih/2)*2")));

        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(QueuePersistence::saveTasks({nvTask}));
        const auto loadedTasks = QueuePersistence::loadTasks();
        QCOMPARE(loadedTasks.size(), std::size_t(1));
        QCOMPARE(loadedTasks[0].preset.videoEncoder, VideoEncoderBackend::NvencH264);
        QCOMPARE(loadedTasks[0].preset.sourceAudioCodec, QStringLiteral("opus"));
        QStandardPaths::setTestModeEnabled(false);

        // 4. End-to-end FFmpeg VideoBurnSubtitles on odd-dimension (321x181) AVI + PCM audio -> valid MP4
        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();
        const QString oddAvi = tempDir.filePath(QStringLiteral("odd_pcm.avi"));
        const QString subSrt = tempDir.filePath(QStringLiteral("odd.srt"));
        {
            QProcess gen;
            gen.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("color=c=0x1E293B:s=321x181:d=2:r=24"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=f=440:r=44100:d=2"),
                QStringLiteral("-c:v"), QStringLiteral("mpeg4"),
                QStringLiteral("-c:a"), QStringLiteral("pcm_s16le"),
                QStringLiteral("-shortest"),
                oddAvi
            });
            QVERIFY(gen.waitForFinished(15000));
            QCOMPARE(gen.exitCode(), 0);
        }
        {
            QFile sf(subSrt);
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
            sf.write("1\n00:00:00,100 --> 00:00:01,500\nOdd Dim MP4 OK\n");
        }
        const ProbeResult oddProbe = MediaProbe::probeFile(oddAvi);
        QVERIFY(oddProbe.success);
        ConvertTask oddBurnTask;
        oddBurnTask.assetId = oddProbe.asset.id;
        oddBurnTask.sourcePath = oddAvi;
        oddBurnTask.sourceName = oddProbe.asset.fileName;
        oddBurnTask.preset.exportMode = ExportMode::VideoBurnSubtitles;
        oddBurnTask.preset.videoEncoder = VideoEncoderBackend::SoftwareX264;
        oddBurnTask.preset.subtitleFilePath = subSrt;
        oddBurnTask.preset.sourceAudioCodec = oddProbe.asset.audioTracks.empty()
                                                  ? QString()
                                                  : oddProbe.asset.audioTracks[0].codecName;
        oddBurnTask.preset.outputDir = tempDir.path();
        oddBurnTask.outputPath = TranscodeQueueManager::resolveFinalOutputPath(oddProbe.asset, oddBurnTask.preset);
        QVERIFY(oddBurnTask.outputPath.endsWith(QStringLiteral("_sub.mp4")));

        TranscodeQueueManager qMgr;
        bool oddDone = false;
        connect(&qMgr, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            oddDone = true;
        });
        qMgr.enqueueTasks({oddBurnTask});
        QTRY_VERIFY_WITH_TIMEOUT(oddDone, 25000);
        const ProbeResult mp4Out = MediaProbe::probeFile(oddBurnTask.outputPath);
        QVERIFY(mp4Out.success);
        QVERIFY(mp4Out.asset.videoTrack.has_value());
        QCOMPARE(mp4Out.asset.videoTrack->width % 2, 0);
        QCOMPARE(mp4Out.asset.videoTrack->height % 2, 0);
        QVERIFY(mp4Out.asset.hasAudio);

        // 5. CrashReporter diagnostic bundle (.txt and .zip)
        CrashReporter::install(tempDir.filePath(QStringLiteral("crashes")));
        const QString diagTxt = tempDir.filePath(QStringLiteral("diag.txt"));
        const QString diagZip = tempDir.filePath(QStringLiteral("diag.zip"));
        QString diagErr;
        QVERIFY2(CrashReporter::createDiagnosticBundle(diagTxt, &diagErr), qPrintable(diagErr));
        QVERIFY(QFileInfo(diagTxt).size() > 100);
        QVERIFY2(CrashReporter::createDiagnosticBundle(diagZip, &diagErr), qPrintable(diagErr));
        QVERIFY(QFileInfo(diagZip).size() > 100);

        // 6. Settings dirty diff helper (areSettingFieldsEqual)
        AppConfig baseCfg = AppSettings::instance().config();
        AppConfig sameCfg = baseCfg;
        sameCfg.windowGeometryBase64 = QStringLiteral("layout_diff_ignored");
        QVERIFY(AppSettings::areSettingFieldsEqual(baseCfg, sameCfg));

        AppConfig modCfg = baseCfg;
        modCfg.seekStepSec = (baseCfg.seekStepSec == 5) ? 10 : 5;
        QVERIFY(!AppSettings::areSettingFieldsEqual(baseCfg, modCfg));

        AppConfig modStyleCfg = baseCfg;
        modStyleCfg.defaultBurnStyle.backgroundColorHex = QStringLiteral("#123456");
        QVERIFY(!AppSettings::areSettingFieldsEqual(baseCfg, modStyleCfg));
    }

    void testV31StabilityAiBatchingAndVideoFilters() {
        // 1. Transient HTTP/network retry classifier
        QVERIFY(AiSpeechService::isTransientHttpFailure(429, QNetworkReply::UnknownNetworkError));
        QVERIFY(AiSpeechService::isTransientHttpFailure(502, QNetworkReply::InternalServerError));
        QVERIFY(AiSpeechService::isTransientHttpFailure(503, QNetworkReply::ServiceUnavailableError));
        QVERIFY(AiSpeechService::isTransientHttpFailure(0, QNetworkReply::TimeoutError));
        QVERIFY(!AiSpeechService::isTransientHttpFailure(400, QNetworkReply::ProtocolInvalidOperationError));
        QVERIFY(!AiSpeechService::isTransientHttpFailure(401, QNetworkReply::AuthenticationRequiredError));
        QVERIFY(!AiSpeechService::isTransientHttpFailure(403, QNetworkReply::ContentAccessDenied));

        // 2. LLM subtitle batching
        std::vector<SubtitleSegment> manySubs;
        for (int i = 0; i < 125; ++i) {
            SubtitleSegment s;
            s.index = i + 1;
            s.startSec = i * 2.0;
            s.endSec = i * 2.0 + 1.5;
            s.text = QStringLiteral("Line %1 content").arg(i + 1);
            manySubs.push_back(std::move(s));
        }
        const auto batches = AiSpeechService::splitSubtitleBatches(manySubs, 50, 50000);
        QCOMPARE(batches.size(), std::size_t(3));
        QCOMPARE(batches[0].size(), std::size_t(50));
        QCOMPARE(batches[1].size(), std::size_t(50));
        QCOMPARE(batches[2].size(), std::size_t(25));
        QCOMPARE(batches[2].back().text, QStringLiteral("Line 125 content"));

        // 3. ConcatKeepVideo applies aresample=48000, DSP filters, and even-dimension pad
        ConvertTask concatVid;
        concatVid.sourcePath = QStringLiteral("E:/clip.mp4");
        concatVid.expectedDurationSec = 10.0;
        concatVid.preset.exportMode = ExportMode::ConcatKeepVideo;
        concatVid.preset.highpassEnabled = true;
        concatVid.preset.denoiseAudio = true;
        concatVid.preset.keepSegments = {
            {QStringLiteral("s1"), QStringLiteral("A"), 0.0, 4.0, false},
            {QStringLiteral("s2"), QStringLiteral("B"), 6.0, 12.0, false}
        };
        const QString concatScript = TranscodeQueueManager::buildConcatFilterScript(concatVid, true);
        QVERIFY(concatScript.contains(QStringLiteral("aresample=48000:async=1")));
        QVERIFY(concatScript.contains(QStringLiteral("highpass=f=80")));
        QVERIFY(concatScript.contains(QStringLiteral("afftdn=nf=-25")));
        QVERIFY(concatScript.contains(QStringLiteral("pad=ceil(iw/2)*2:ceil(ih/2)*2[outv]")));

        // 4. SpliceFilesVideo preserves source FPS and uses 48kHz audio + QueuePersistence round-trip
        ConvertTask spliceVid;
        spliceVid.taskId = QStringLiteral("splice-60fps");
        spliceVid.sourcePath = QStringLiteral("E:/a.mp4");
        spliceVid.outputPath = QStringLiteral("E:/a_splice.mp4");
        spliceVid.preset.exportMode = ExportMode::SpliceFilesVideo;
        spliceVid.preset.spliceSources = {
            {QStringLiteral("E:/a.mp4"), QStringLiteral("a.mp4"), 0, 5.0, true, true, 1920, 1080, 60.0},
            {QStringLiteral("E:/b.mp4"), QStringLiteral("b.mp4"), 0, 4.0, true, true, 1920, 1080, 60.0}
        };
        const QString spliceScript = TranscodeQueueManager::buildSpliceFilterScript(spliceVid);
        QVERIFY(spliceScript.contains(QStringLiteral("fps=60")));
        QVERIFY(spliceScript.contains(QStringLiteral("aresample=48000:async=1")));

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString qPath = tempDir.filePath(QStringLiteral("atomic_q.json"));
        QVERIFY(QueuePersistence::saveTasks({spliceVid}, qPath));
        QVERIFY(!QFileInfo::exists(qPath + QStringLiteral(".tmp")));
        const auto loadedSplice = QueuePersistence::loadTasks(qPath);
        QCOMPARE(loadedSplice.size(), std::size_t(1));
        QCOMPARE(loadedSplice[0].preset.spliceSources.size(), std::size_t(2));
        QCOMPARE(loadedSplice[0].preset.spliceSources[0].videoFps, 60.0);

        // 5. WhisperModelDownloader catalog includes medium and large-v3-turbo
        const auto catalog = WhisperModelDownloader::catalog();
        bool hasMedium = false;
        bool hasTurbo = false;
        for (const auto& entry : catalog) {
            if (entry.id == QStringLiteral("medium")) hasMedium = true;
            if (entry.id == QStringLiteral("large-v3-turbo")) hasTurbo = true;
        }
        QVERIFY(hasMedium);
        QVERIFY(hasTurbo);

        // 6. CrashReporter dump retention cap (max 5 dumps kept)
        const QString crashDir = tempDir.filePath(QStringLiteral("crash_cap"));
        QDir().mkpath(crashDir);
        for (int i = 0; i < 7; ++i) {
            QFile df(QDir(crashDir).filePath(QStringLiteral("crash_20260101_00000%1.dmp").arg(i)));
            QVERIFY(df.open(QIODevice::WriteOnly));
            df.write("dmp");
            df.close();
            QTest::qWait(15);
        }
        CrashReporter::install(crashDir);
        const QFileInfoList remaining = QDir(crashDir).entryInfoList({QStringLiteral("crash_*.dmp")}, QDir::Files);
        QVERIFY(remaining.size() <= 5);
    }

    void testV32ProjectHevcLoudnormAndThumbnails() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        // 1. ProjectFile (.mwb) atomic save & load round-trip
        ProjectDocument doc;
        doc.mediaPaths = {QStringLiteral("E:/demo/a.mp4"), QStringLiteral("E:/demo/b.wav")};
        doc.activeFilePath = QStringLiteral("E:/demo/a.mp4");
        doc.activeAudioIndex = 1;
        doc.clipRegion = {true, 1.25, 9.75};
        SegmentMarker s1;
        s1.id = QStringLiteral("seg_1");
        s1.startSec = 0.5;
        s1.endSec = 4.0;
        s1.label = QStringLiteral("Intro");
        s1.muted = false;
        SegmentMarker s2;
        s2.id = QStringLiteral("seg_2");
        s2.startSec = 6.0;
        s2.endSec = 9.5;
        s2.label = QStringLiteral("Main");
        s2.muted = true;
        doc.segments = {s1, s2};
        doc.subtitles = {
            {1, 0.8, 2.4, QStringLiteral("Hello V3.2")},
            {2, 6.2, 8.9, QStringLiteral("Project Saved")}
        };
        doc.subtitleStyle.fontName = QStringLiteral("Microsoft YaHei");
        doc.subtitleStyle.fontSize = 26;
        doc.subtitleStyle.alignment = 8;
        doc.playbackRate = 1.5;

        const QString projPath = tempDir.filePath(QStringLiteral("session.mwb"));
        QString err;
        QVERIFY2(ProjectFile::save(projPath, doc, &err), qPrintable(err));
        QVERIFY(!QFileInfo::exists(projPath + QStringLiteral(".tmp")));

        const auto loadedOpt = ProjectFile::load(projPath, &err);
        QVERIFY2(loadedOpt.has_value(), qPrintable(err));
        QCOMPARE(loadedOpt->mediaPaths, doc.mediaPaths);
        QCOMPARE(loadedOpt->activeFilePath, doc.activeFilePath);
        QCOMPARE(loadedOpt->activeAudioIndex, 1);
        QVERIFY(loadedOpt->clipRegion.enabled);
        QVERIFY(std::abs(loadedOpt->clipRegion.startSec - 1.25) < 1e-4);
        QCOMPARE(loadedOpt->segments.size(), std::size_t(2));
        QCOMPARE(loadedOpt->segments[1].muted, true);
        QCOMPARE(loadedOpt->subtitles.size(), std::size_t(2));
        QCOMPARE(loadedOpt->subtitles[0].text, QStringLiteral("Hello V3.2"));
        QCOMPARE(loadedOpt->subtitleStyle.fontSize, 26);
        QCOMPARE(loadedOpt->subtitleStyle.alignment, 8);
        QVERIFY(std::abs(loadedOpt->playbackRate - 1.5) < 1e-4);

        // 2. H.265 / HEVC encoder args & MP4 hvc1 tag
        ConvertTask hevcTask;
        hevcTask.sourcePath = tempDir.filePath(QStringLiteral("in.mp4"));
        hevcTask.outputPath = tempDir.filePath(QStringLiteral("out_hevc.mp4"));
        hevcTask.preset.exportMode = ExportMode::VideoBurnSubtitles;
        hevcTask.preset.subtitleFilePath = tempDir.filePath(QStringLiteral("sub.srt"));
        hevcTask.preset.videoEncoder = VideoEncoderBackend::SoftwareX265;
        const QStringList x265Args = TranscodeQueueManager::buildFfmpegArgs(hevcTask, hevcTask.outputPath);
        QVERIFY(x265Args.contains(QStringLiteral("libx265")));
        QVERIFY(x265Args.contains(QStringLiteral("-tag:v")));
        QVERIFY(x265Args.contains(QStringLiteral("hvc1")));

        hevcTask.preset.videoEncoder = VideoEncoderBackend::NvencHevc;
        const QStringList nvHevcArgs = TranscodeQueueManager::buildFfmpegArgs(hevcTask, hevcTask.outputPath);
        QVERIFY(nvHevcArgs.contains(QStringLiteral("hevc_nvenc")));
        QVERIFY(nvHevcArgs.contains(QStringLiteral("hvc1")));

        // 3. Two-pass broadcast loudnorm JSON parser
        const QString fakeStderr = QStringLiteral(
            "[Parsed_loudnorm_0 @ 000001] {\n"
            "  \"input_i\" : \"-21.34\",\n"
            "  \"input_tp\" : \"-2.15\",\n"
            "  \"input_lra\" : \"5.80\",\n"
            "  \"input_thresh\" : \"-31.90\",\n"
            "  \"target_offset\" : \"0.42\"\n"
            "}\n");
        const QString pass2Filter = TranscodeQueueManager::parseLoudnormTwoPassFilter(fakeStderr, LoudnessStandard::BroadcastMinus23);
        QVERIFY(pass2Filter.contains(QStringLiteral("loudnorm=I=-23:TP=-1.0:LRA=7")));
        QVERIFY(pass2Filter.contains(QStringLiteral("measured_I=-21.34")));
        QVERIFY(pass2Filter.contains(QStringLiteral("measured_TP=-2.15")));
        QVERIFY(pass2Filter.contains(QStringLiteral("linear=true")));

        // 4. Video thumbnail extraction via libswscale in MediaProbe
        const QString mp4Path = tempDir.filePath(QStringLiteral("thumb_test.mp4"));
        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();
        QProcess gen;
        gen.start(ffmpegExe, {
            QStringLiteral("-y"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("testsrc=duration=1.5:size=320x180:rate=25"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("sine=frequency=440:duration=1.5"),
            QStringLiteral("-c:v"), QStringLiteral("libx264"),
            QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
            QStringLiteral("-c:a"), QStringLiteral("aac"),
            QStringLiteral("-shortest"),
            mp4Path
        });
        QVERIFY(gen.waitForFinished(15000));
        QCOMPARE(gen.exitCode(), 0);

        const ProbeResult probed = MediaProbe::probeFile(mp4Path);
        QVERIFY2(probed.success, qPrintable(probed.errorMessage));
        QCOMPARE(probed.asset.kind, MediaKind::Video);
        QVERIFY(!probed.coverArt.isNull());
        QCOMPARE(probed.coverArt.width(), 128);
        QCOMPARE(probed.coverArt.height(), 72);

        // 5. UiTheme persistence round-trip
        AppSettings::instance().initialize();
        const AppConfig origCfg = AppSettings::instance().config();
        AppConfig toggled = origCfg;
        toggled.uiTheme = UiTheme::LightStudio;
        AppSettings::instance().updateConfig(toggled);
        QCOMPARE(AppSettings::instance().config().uiTheme, UiTheme::LightStudio);
        AppSettings::instance().updateConfig(origCfg);
    }

    void testTab4SettingsNamingAndArchiving() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        // 1. Output naming template formatting & illegal character sanitization
        QCOMPARE(TranscodeQueueManager::formatOutputBaseName(
                     QStringLiteral("演讲录音"), QStringLiteral("_clip"), QStringLiteral("mp3"), QStringLiteral("{name}")),
                 QStringLiteral("演讲录音_clip"));

        const QString formatted = TranscodeQueueManager::formatOutputBaseName(
            QStringLiteral("产品发布会"), QStringLiteral("_sub"), QStringLiteral("mp4"),
            QStringLiteral("{name}_{mode}_{format}"));
        QCOMPARE(formatted, QStringLiteral("产品发布会_sub_mp4"));

        const QString sanitized = TranscodeQueueManager::formatOutputBaseName(
            QStringLiteral("test"), QString(), QStringLiteral("mp3"),
            QStringLiteral("{name}:bad*char?"));
        QVERIFY(!sanitized.contains(QLatin1Char(':')));
        QVERIFY(!sanitized.contains(QLatin1Char('*')));
        QVERIFY(!sanitized.contains(QLatin1Char('?')));

        // 2. Settings persistence + Audio/Video subfolder archiving
        AppSettings::instance().initialize();
        const AppConfig orig = AppSettings::instance().config();

        AppConfig cfg = orig;
        cfg.shortcutPreset = ShortcutPreset::CapCutStyle;
        cfg.autosaveIntervalMin = 5;
        cfg.autoRestoreLastProject = true;
        cfg.beepOnQueueFinished = false;
        cfg.openFolderOnQueueFinished = true;
        cfg.outputNameTemplate = QStringLiteral("{name}_{format}");
        cfg.organizeOutputByMediaKind = true;
        cfg.logRetentionDays = 30;
        AppSettings::instance().updateConfig(cfg);

        QCOMPARE(AppSettings::instance().config().shortcutPreset, ShortcutPreset::CapCutStyle);
        QCOMPARE(AppSettings::instance().config().autosaveIntervalMin, 5);
        QCOMPARE(AppSettings::instance().config().organizeOutputByMediaKind, true);

        MediaAsset asset;
        asset.filePath = tempDir.filePath(QStringLiteral("demo.mp4"));
        TranscodePreset audioPreset;
        audioPreset.exportMode = ExportMode::AudioOnly;
        audioPreset.format = AudioOutputFormat::MP3;
        audioPreset.outputDir = tempDir.path();
        const QString audioOut = TranscodeQueueManager::resolveFinalOutputPath(asset, audioPreset);
        QVERIFY(QDir::fromNativeSeparators(audioOut).endsWith(QStringLiteral("/Audio/demo_mp3.mp3")));

        TranscodePreset videoPreset;
        videoPreset.exportMode = ExportMode::VideoBurnSubtitles;
        videoPreset.outputDir = tempDir.path();
        const QString videoOut = TranscodeQueueManager::resolveFinalOutputPath(asset, videoPreset);
        QVERIFY(QDir::fromNativeSeparators(videoOut).endsWith(QStringLiteral("/Video/demo_mp4.mp4")));

        // 3. ByExportType automatic subfolder routing
        cfg.outputArchiveMode = OutputArchiveMode::ByExportType;
        cfg.outputNameTemplate = QStringLiteral("{name}");
        AppSettings::instance().updateConfig(cfg);
        const QString byTypeAudio = TranscodeQueueManager::resolveFinalOutputPath(asset, audioPreset);
        const QString byTypeSub = TranscodeQueueManager::resolveFinalOutputPath(asset, videoPreset);
        QVERIFY(QDir::fromNativeSeparators(byTypeAudio).endsWith(QStringLiteral("/音频导出/demo.mp3")));
        QVERIFY(QDir::fromNativeSeparators(byTypeSub).endsWith(QStringLiteral("/字幕烧录/demo_sub.mp4")));

        // 4. CustomPerExportType independent directories per export type
        cfg.outputArchiveMode = OutputArchiveMode::CustomPerExportType;
        cfg.outputDirAudio = tempDir.filePath(QStringLiteral("MyAudios"));
        cfg.outputDirSubtitleBurn = tempDir.filePath(QStringLiteral("MyBurnedSubs"));
        AppSettings::instance().updateConfig(cfg);
        const QString customAudio = TranscodeQueueManager::resolveFinalOutputPath(asset, audioPreset);
        const QString customSub = TranscodeQueueManager::resolveFinalOutputPath(asset, videoPreset);
        QVERIFY(QDir::fromNativeSeparators(customAudio).endsWith(QStringLiteral("/MyAudios/demo.mp3")));
        QVERIFY(QDir::fromNativeSeparators(customSub).endsWith(QStringLiteral("/MyBurnedSubs/demo_sub.mp4")));

        AppSettings::instance().updateConfig(orig);
    }

    void testV34VideoTransformsSoftSubsGifAndTwoPassLoudnorm() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();

        // 1. Parse FFmpeg EBU R128 JSON report & build Two-Pass linear loudnorm filter
        const QString sampleStderr = QStringLiteral(
            "[Parsed_loudnorm_0 @ 000001] \n{\n"
            "  \"input_i\" : \"-18.42\",\n"
            "  \"input_tp\" : \"-2.10\",\n"
            "  \"input_lra\" : \"6.30\",\n"
            "  \"input_thresh\" : \"-29.10\",\n"
            "  \"output_i\" : \"-16.01\",\n"
            "  \"output_tp\" : \"-1.50\",\n"
            "  \"output_lra\" : \"5.90\",\n"
            "  \"output_thresh\" : \"-26.50\",\n"
            "  \"normalization_type\" : \"dynamic\",\n"
            "  \"target_offset\" : \"2.42\"\n"
            "}\n");
        const LoudnessReport parsed = TranscodeQueueManager::parseLoudnormReport(sampleStderr);
        QVERIFY(parsed.success);
        QVERIFY(std::abs(parsed.integratedLufs - (-18.42)) < 1e-3);
        QVERIFY(std::abs(parsed.truePeakDbtp - (-2.10)) < 1e-3);
        QVERIFY(std::abs(parsed.loudnessRangeLu - 6.30) < 1e-3);
        QVERIFY(std::abs(parsed.thresholdLufs - (-29.10)) < 1e-3);

        const QString twoPassFilter = TranscodeQueueManager::parseLoudnormTwoPassFilter(
            sampleStderr, LoudnessStandard::PodcastOrWebMinus16);
        TranscodePreset twoPassPreset;
        twoPassPreset.normalizeLoudness = true;
        twoPassPreset.twoPassLoudnorm = true;
        twoPassPreset.loudnessStandard = LoudnessStandard::PodcastOrWebMinus16;
        const QString linearFilter =
            buildAudioDspFilters(twoPassPreset, 10.0, true, twoPassFilter).join(QLatin1Char(','));
        QVERIFY(linearFilter.contains(QStringLiteral("measured_I=-18.42")));
        QVERIFY(linearFilter.contains(QStringLiteral("measured_TP=-2.10")));
        QVERIFY(linearFilter.contains(QStringLiteral("offset=2.42")));
        QVERIFY(linearFilter.contains(QStringLiteral("linear=true")));

        // 2. FFmpeg args verification for VideoTranscodeTransform, VideoToGif, VideoSoftSubtitles
        const QString pngPath = tempDir.filePath(QStringLiteral("wm.png"));
        QImage wm(24, 24, QImage::Format_ARGB32);
        wm.fill(QColor(255, 255, 255, 220));
        QVERIFY(wm.save(pngPath));

        ConvertTask xfTask;
        xfTask.sourcePath = QStringLiteral("E:/in.mp4");
        xfTask.outputPath = tempDir.filePath(QStringLiteral("out_xf.mp4"));
        xfTask.preset.exportMode = ExportMode::VideoTranscodeTransform;
        xfTask.preset.targetVideoWidth = 1280;
        xfTask.preset.targetVideoHeight = 720;
        xfTask.preset.targetVideoFps = 30.0;
        xfTask.preset.videoRotateDegrees = 90;
        xfTask.preset.watermarkImagePath = pngPath;
        xfTask.preset.watermarkCorner = 3;
        xfTask.preset.watermarkOpacity = 0.7;
        const QStringList xfArgs = TranscodeQueueManager::buildFfmpegArgs(xfTask, xfTask.outputPath);
        const QString xfJoined = xfArgs.join(QLatin1Char(' '));
        QVERIFY(xfArgs.contains(QStringLiteral("-filter_complex")));
        QVERIFY(xfJoined.contains(QStringLiteral("transpose=1")));
        QVERIFY(xfJoined.contains(QStringLiteral("scale=1280:720")));
        QVERIFY(xfJoined.contains(QStringLiteral("fps=30")));
        QVERIFY(xfJoined.contains(QStringLiteral("overlay=W-w-20:H-h-20")));

        ConvertTask gifTask;
        gifTask.sourcePath = QStringLiteral("E:/in.mp4");
        gifTask.outputPath = tempDir.filePath(QStringLiteral("out.gif"));
        gifTask.preset.exportMode = ExportMode::VideoToGif;
        gifTask.preset.targetVideoWidth = 480;
        gifTask.preset.targetVideoFps = 12.0;
        const QStringList gifArgs = TranscodeQueueManager::buildFfmpegArgs(gifTask, gifTask.outputPath);
        const QString gifJoined = gifArgs.join(QLatin1Char(' '));
        QVERIFY(gifArgs.contains(QStringLiteral("-an")));
        QVERIFY(gifJoined.contains(QStringLiteral("palettegen")));
        QVERIFY(gifJoined.contains(QStringLiteral("paletteuse")));

        ConvertTask softSubTask;
        softSubTask.sourcePath = QStringLiteral("E:/in.mp4");
        softSubTask.outputPath = tempDir.filePath(QStringLiteral("out_softsub.mp4"));
        softSubTask.preset.exportMode = ExportMode::VideoSoftSubtitles;
        softSubTask.preset.subtitleFilePath = tempDir.filePath(QStringLiteral("sub.srt"));
        const QStringList softArgs = TranscodeQueueManager::buildFfmpegArgs(softSubTask, softSubTask.outputPath);
        QVERIFY(softArgs.contains(QStringLiteral("-c:v")));
        QVERIFY(softArgs.contains(QStringLiteral("copy")));
        QVERIFY(softArgs.contains(QStringLiteral("mov_text")));

        // 3. QueuePersistence round-trip for V3.4 preset fields
        QStandardPaths::setTestModeEnabled(true);
        xfTask.taskId = QStringLiteral("v34-persist-1");
        xfTask.preset.twoPassLoudnorm = true;
        xfTask.preset.softSubPreferMkv = true;
        QVERIFY(QueuePersistence::saveTasks({xfTask}));
        const auto reloaded = QueuePersistence::loadTasks();
        QCOMPARE(reloaded.size(), std::size_t(1));
        QCOMPARE(reloaded[0].preset.exportMode, ExportMode::VideoTranscodeTransform);
        QCOMPARE(reloaded[0].preset.targetVideoWidth, 1280);
        QCOMPARE(reloaded[0].preset.targetVideoHeight, 720);
        QCOMPARE(reloaded[0].preset.videoRotateDegrees, 90);
        QCOMPARE(reloaded[0].preset.twoPassLoudnorm, true);
        QCOMPARE(reloaded[0].preset.softSubPreferMkv, true);
        QStandardPaths::setTestModeEnabled(false);

        // 4. Real FFmpeg E2E: build MKV with embedded SRT, probe track, extract SRT, measure loudness, run GIF & 2-pass loudnorm
        const QString srcMp4 = tempDir.filePath(QStringLiteral("src_v34.mp4"));
        const QString srcSrt = tempDir.filePath(QStringLiteral("src_v34.srt"));
        const QString srcMkv = tempDir.filePath(QStringLiteral("src_v34_sub.mkv"));
        {
            QFile sf(srcSrt);
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
            sf.write("1\n00:00:00,200 --> 00:00:01,600\nHello V34 Soft Sub\n\n");
        }
        {
            QProcess p;
            p.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("color=c=#1e293b:s=320x180:d=2:r=20"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=2"),
                QStringLiteral("-c:v"), QStringLiteral("mpeg4"),
                QStringLiteral("-c:a"), QStringLiteral("aac"),
                QStringLiteral("-shortest"),
                srcMp4
            });
            QVERIFY(p.waitForFinished(15000));
            QCOMPARE(p.exitCode(), 0);
        }
        {
            QProcess p;
            p.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-i"), srcMp4,
                QStringLiteral("-i"), srcSrt,
                QStringLiteral("-c:v"), QStringLiteral("copy"),
                QStringLiteral("-c:a"), QStringLiteral("copy"),
                QStringLiteral("-c:s"), QStringLiteral("srt"),
                srcMkv
            });
            QVERIFY(p.waitForFinished(15000));
            QCOMPARE(p.exitCode(), 0);
        }

        const ProbeResult mkvProbe = MediaProbe::probeFile(srcMkv);
        QVERIFY2(mkvProbe.success, qPrintable(mkvProbe.errorMessage));
        QCOMPARE(mkvProbe.asset.subtitleTracks.size(), std::size_t(1));

        QString extractedSrt;
        QString extractErr;
        QVERIFY2(TranscodeQueueManager::extractEmbeddedSubtitleToSrt(srcMkv, 0, extractedSrt, &extractErr),
                 qPrintable(extractErr));
        QVERIFY(extractedSrt.contains(QStringLiteral("Hello V34 Soft Sub")));

        const LoudnessReport measured = TranscodeQueueManager::measureAudioLoudness(srcMp4, 0);
        QVERIFY2(measured.success, qPrintable(measured.errorMessage));
        QVERIFY(measured.integratedLufs < 0.0);

        TranscodeQueueManager q;
        ConvertTask realGif;
        realGif.assetId = mkvProbe.asset.id;
        realGif.sourcePath = srcMp4;
        realGif.sourceName = QStringLiteral("src_v34.mp4");
        realGif.preset.exportMode = ExportMode::VideoToGif;
        realGif.preset.targetVideoWidth = 160;
        realGif.preset.targetVideoFps = 8.0;
        realGif.preset.outputDir = tempDir.path();
        realGif.expectedDurationSec = 2.0;
        realGif.outputPath = tempDir.filePath(QStringLiteral("e2e.gif"));

        ConvertTask realTwoPass;
        realTwoPass.assetId = mkvProbe.asset.id;
        realTwoPass.sourcePath = srcMp4;
        realTwoPass.sourceName = QStringLiteral("src_v34.mp4");
        realTwoPass.preset.exportMode = ExportMode::AudioOnly;
        realTwoPass.preset.format = AudioOutputFormat::MP3;
        realTwoPass.preset.normalizeLoudness = true;
        realTwoPass.preset.twoPassLoudnorm = true;
        realTwoPass.preset.loudnessStandard = LoudnessStandard::PodcastOrWebMinus16;
        realTwoPass.preset.outputDir = tempDir.path();
        realTwoPass.expectedDurationSec = 2.0;
        realTwoPass.outputPath = tempDir.filePath(QStringLiteral("e2e_2pass.mp3"));

        ConvertTask realSoftSub;
        realSoftSub.assetId = mkvProbe.asset.id;
        realSoftSub.sourcePath = srcMp4;
        realSoftSub.sourceName = QStringLiteral("src_v34.mp4");
        realSoftSub.preset.exportMode = ExportMode::VideoSoftSubtitles;
        realSoftSub.preset.subtitleFilePath = srcSrt;
        realSoftSub.preset.softSubPreferMkv = true;
        realSoftSub.preset.outputDir = tempDir.path();
        realSoftSub.expectedDurationSec = 2.0;
        realSoftSub.outputPath = tempDir.filePath(QStringLiteral("e2e_soft.mkv"));

        int doneCnt = 0;
        connect(&q, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            ++doneCnt;
        });
        q.enqueueTasks({realGif, realTwoPass, realSoftSub});
        QTRY_VERIFY_WITH_TIMEOUT(doneCnt == 3, 30000);

        QFile gifF(realGif.outputPath);
        QVERIFY(gifF.open(QIODevice::ReadOnly));
        QVERIFY(gifF.read(4).startsWith("GIF8"));

        const ProbeResult twoPassProbe = MediaProbe::probeFile(realTwoPass.outputPath);
        QVERIFY(twoPassProbe.success);
        QCOMPARE(twoPassProbe.asset.kind, MediaKind::Audio);

        const ProbeResult softProbe = MediaProbe::probeFile(realSoftSub.outputPath);
        QVERIFY(softProbe.success);
        QCOMPARE(softProbe.asset.subtitleTracks.size(), std::size_t(1));
    }

    void testMultiVideoSpliceTargetResolutionAndFps() {
        ConvertTask spliceTarget;
        spliceTarget.sourcePath = QStringLiteral("E:/clip1.mp4");
        spliceTarget.outputPath = QStringLiteral("E:/merged.mp4");
        spliceTarget.preset.exportMode = ExportMode::SpliceFilesVideo;
        spliceTarget.preset.targetVideoWidth = 1920;
        spliceTarget.preset.targetVideoHeight = 1080;
        spliceTarget.preset.targetVideoFps = 60;
        spliceTarget.preset.spliceSources = {
            {QStringLiteral("E:/clip1.mp4"), QStringLiteral("clip1.mp4"), 0, 4.0, true, true, 1280, 720, 30.0},
            {QStringLiteral("E:/clip2.mp4"), QStringLiteral("clip2.mp4"), 0, 3.0, false, true, 0, 0, 0.0}
        };
        const QString script = TranscodeQueueManager::buildSpliceFilterScript(spliceTarget);
        QVERIFY(script.contains(QStringLiteral("scale=1920:1080:force_original_aspect_ratio=decrease")));
        QVERIFY(script.contains(QStringLiteral("fps=60")));
        QVERIFY(script.contains(QStringLiteral("color=c=black:s=1920x1080:r=60")));

        // Real FFmpeg E2E: merge two differently-sized videos (320x180 + 480x270) into unified 640x360@24fps
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString ffmpegExe = TranscodeQueueManager::findFfmpegExecutable();
        const QString v1 = tempDir.filePath(QStringLiteral("part1.mp4"));
        const QString v2 = tempDir.filePath(QStringLiteral("part2.mp4"));

        for (const auto& pair : QList<QPair<QString, QString>>{
                 {v1, QStringLiteral("color=c=#0ea5e9:s=320x180:d=1.2:r=20")},
                 {v2, QStringLiteral("color=c=#10b981:s=480x270:d=1.4:r=25")}}) {
            QProcess p;
            p.start(ffmpegExe, {
                QStringLiteral("-y"),
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), pair.second,
                QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=1.4"),
                QStringLiteral("-c:v"), QStringLiteral("mpeg4"),
                QStringLiteral("-c:a"), QStringLiteral("aac"),
                QStringLiteral("-shortest"),
                pair.first
            });
            QVERIFY(p.waitForFinished(15000));
            QCOMPARE(p.exitCode(), 0);
        }

        const ProbeResult p1 = MediaProbe::probeFile(v1);
        const ProbeResult p2 = MediaProbe::probeFile(v2);
        QVERIFY(p1.success && p2.success);

        ConvertTask mergeTask;
        mergeTask.sourcePath = v1;
        mergeTask.sourceName = QStringLiteral("multi_merge");
        mergeTask.preset.exportMode = ExportMode::SpliceFilesVideo;
        mergeTask.preset.targetVideoWidth = 640;
        mergeTask.preset.targetVideoHeight = 360;
        mergeTask.preset.targetVideoFps = 24;
        mergeTask.preset.spliceSources = {
            {v1, p1.asset.fileName, 0, p1.asset.durationSec, true, true, 320, 180, 20.0},
            {v2, p2.asset.fileName, 0, p2.asset.durationSec, true, true, 480, 270, 25.0}
        };
        mergeTask.preset.outputDir = tempDir.path();
        mergeTask.expectedDurationSec = p1.asset.durationSec + p2.asset.durationSec;
        mergeTask.outputPath = tempDir.filePath(QStringLiteral("merged_unified.mp4"));

        TranscodeQueueManager q;
        bool mergeDone = false;
        connect(&q, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            mergeDone = true;
        });
        q.enqueueTasks({mergeTask});
        QTRY_VERIFY_WITH_TIMEOUT(mergeDone, 25000);

        const ProbeResult mergedProbe = MediaProbe::probeFile(mergeTask.outputPath);
        QVERIFY(mergedProbe.success);
        QCOMPARE(mergedProbe.asset.kind, MediaKind::Video);
        QVERIFY(mergedProbe.asset.videoTrack.has_value());
        QCOMPARE(mergedProbe.asset.videoTrack->width, 640);
        QCOMPARE(mergedProbe.asset.videoTrack->height, 360);
        QVERIFY(mergedProbe.asset.durationSec >= 2.1);
    }

    void testEnterpriseExtendedSettingsAndPolicies() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const AppConfig origCfg = AppSettings::instance().config();

        // 1. JSON export/import round-trip for all extended settings fields + dirty equality check
        AppConfig mod = origCfg;
        mod.playbackPitchCorrection = false;
        mod.autoPlayOnLoad = false;
        mod.realtimeSpectrumEnabled = false;
        mod.autoLoadCompanionSubtitle = false;
        mod.snapshotFormat = QStringLiteral("jpg");
        mod.snapshotSilentSave = true;
        mod.snapshotDir = tempDir.path();
        mod.aiTranslateTargetLang = QStringLiteral("日文");
        mod.asrChunkDurationSec = 28;
        mod.subtitleMaxLineChars = 16;
        mod.subtitleMaxSegDurationSec = 5.5;
        mod.aiGlossaryPrompt = QStringLiteral("Antigravity, FFmpeg");
        mod.defaultTwoPassLoudnorm = false;
        mod.customVideoCrf = 19;
        mod.ffmpegMaxThreads = 6;
        mod.exportCompanionSrt = true;
        mod.confirmDeleteSegment = true;
        mod.keepSelectionAfterExport = false;
        mod.recentFilesLimit = 7;
        QVERIFY(!AppSettings::areSettingFieldsEqual(origCfg, mod));

        AppSettings::instance().updateConfig(mod);
        const QString jsonFile = tempDir.filePath(QStringLiteral("ext_settings.json"));
        QVERIFY(AppSettings::instance().exportConfigJson(jsonFile, false));

        AppSettings::instance().updateConfig(origCfg);
        QVERIFY(AppSettings::instance().importConfigJson(jsonFile));
        const AppConfig imported = AppSettings::instance().config();
        QCOMPARE(imported.playbackPitchCorrection, false);
        QCOMPARE(imported.autoPlayOnLoad, false);
        QCOMPARE(imported.realtimeSpectrumEnabled, false);
        QCOMPARE(imported.autoLoadCompanionSubtitle, false);
        QCOMPARE(imported.snapshotFormat, QStringLiteral("jpg"));
        QCOMPARE(imported.snapshotSilentSave, true);
        QCOMPARE(imported.snapshotDir, tempDir.path());
        QCOMPARE(imported.aiTranslateTargetLang, QStringLiteral("日文"));
        QCOMPARE(imported.asrChunkDurationSec, 28);
        QCOMPARE(imported.subtitleMaxLineChars, 16);
        QCOMPARE(imported.subtitleMaxSegDurationSec, 5.5);
        QCOMPARE(imported.aiGlossaryPrompt, QStringLiteral("Antigravity, FFmpeg"));
        QCOMPARE(imported.defaultTwoPassLoudnorm, false);
        QCOMPARE(imported.customVideoCrf, 19);
        QCOMPARE(imported.ffmpegMaxThreads, 6);
        QCOMPARE(imported.exportCompanionSrt, true);
        QCOMPARE(imported.confirmDeleteSegment, true);
        QCOMPARE(imported.keepSelectionAfterExport, false);
        QCOMPARE(imported.recentFilesLimit, 7);

        // 2. recentFilesLimit enforcement + clearRecentFiles
        for (int i = 0; i < 10; ++i) {
            const QString f = tempDir.filePath(QStringLiteral("clip_%1.mp4").arg(i));
            QFile fp(f);
            QVERIFY(fp.open(QIODevice::WriteOnly));
            fp.write("0");
            fp.close();
            AppSettings::instance().addRecentFile(f);
        }
        QCOMPARE(AppSettings::instance().config().recentFiles.size(), 7);
        AppSettings::instance().clearRecentFiles();
        QVERIFY(AppSettings::instance().config().recentFiles.isEmpty());
        AppSettings::instance().updateConfig(origCfg);

        // 3. AiSpeechService::applySubtitleFormattingPolicy splits long duration & wraps lines
        std::vector<SubtitleSegment> rawCues;
        SubtitleSegment longCue;
        longCue.index = 1;
        longCue.startSec = 0.0;
        longCue.endSec = 10.0;
        longCue.text = QStringLiteral("第一段话用于测试超长字幕分段，第二段话确保能够按标点进行自然切分，第三段话用来验证多行自动换行效果。");
        rawCues.push_back(longCue);

        const auto formatted = AiSpeechService::applySubtitleFormattingPolicy(rawCues, 14, 4.0);
        QVERIFY(formatted.size() >= 3);
        for (std::size_t i = 0; i < formatted.size(); ++i) {
            QCOMPARE(formatted[i].index, static_cast<int>(i) + 1);
            QVERIFY(formatted[i].endSec > formatted[i].startSec);
        }

        // 4. Custom CRF & FFmpeg max threads propagate to FFmpeg command builder
        ConvertTask encTask;
        encTask.sourcePath = QStringLiteral("E:/in.mp4");
        encTask.outputPath = QStringLiteral("E:/out.mp4");
        encTask.preset.exportMode = ExportMode::VideoTranscodeTransform;
        encTask.preset.videoEncoder = VideoEncoderBackend::SoftwareX264;
        encTask.preset.customVideoCrf = 18;
        encTask.preset.ffmpegMaxThreads = 4;
        const QString cmdStr = TranscodeQueueManager::buildFfmpegArgs(encTask, QStringLiteral("E:/tmp_enc.mp4")).join(QLatin1Char(' '));
        QVERIFY(cmdStr.contains(QStringLiteral("-crf 18")));
        QVERIFY(cmdStr.contains(QStringLiteral("-threads 4")));
    }

    void testMultiAudioSpliceMixedSampleRatesEndToEnd() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString ff = TranscodeQueueManager::findFfmpegExecutable();
        const QString a1 = tempDir.filePath(QStringLiteral("track1_44k.wav"));
        const QString a2 = tempDir.filePath(QStringLiteral("track2_48k.wav"));

        {
            QProcess p;
            p.start(ff, {
                QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=f=440:r=44100:d=1.4"),
                QStringLiteral("-ac"), QStringLiteral("1"), a1
            });
            QVERIFY(p.waitForFinished(15000));
            QCOMPARE(p.exitCode(), 0);
        }
        {
            QProcess p;
            p.start(ff, {
                QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
                QStringLiteral("-i"), QStringLiteral("sine=f=523.25:r=48000:d=1.4"),
                QStringLiteral("-ac"), QStringLiteral("2"), a2
            });
            QVERIFY(p.waitForFinished(15000));
            QCOMPARE(p.exitCode(), 0);
        }

        const ProbeResult p1 = MediaProbe::probeFile(a1);
        const ProbeResult p2 = MediaProbe::probeFile(a2);
        QVERIFY(p1.success && p2.success);

        ConvertTask mergeTask;
        mergeTask.sourcePath = a1;
        mergeTask.sourceName = QStringLiteral("audio_merge");
        mergeTask.preset.exportMode = ExportMode::SpliceFilesAudio;
        mergeTask.preset.format = AudioOutputFormat::WAV;
        mergeTask.preset.sampleRate = 48000;
        mergeTask.preset.segmentCrossfadeSec = 0.2;
        mergeTask.preset.spliceSources = {
            {a1, p1.asset.fileName, 0, p1.asset.durationSec, false, true, 0, 0, 0.0},
            {a2, p2.asset.fileName, 0, p2.asset.durationSec, false, true, 0, 0, 0.0}
        };
        mergeTask.preset.outputDir = tempDir.path();
        mergeTask.expectedDurationSec = p1.asset.durationSec + p2.asset.durationSec - 0.2;
        mergeTask.outputPath = tempDir.filePath(QStringLiteral("merged_audio_48k.wav"));

        TranscodeQueueManager q;
        bool done = false;
        connect(&q, &TranscodeQueueManager::taskFinished, this, [&](const ConvertTask& t) {
            QVERIFY2(t.status == TaskStatus::Completed, qPrintable(t.errorMessage));
            done = true;
        });
        q.enqueueTasks({mergeTask});
        QTRY_VERIFY_WITH_TIMEOUT(done, 25000);

        const ProbeResult outProbe = MediaProbe::probeFile(mergeTask.outputPath);
        QVERIFY(outProbe.success);
        QCOMPARE(outProbe.asset.kind, MediaKind::Audio);
        QVERIFY(outProbe.asset.hasAudio);
        QCOMPARE(outProbe.asset.audioTracks.front().sampleRate, 48000);
        QVERIFY(outProbe.asset.durationSec >= 2.3);
    }
};

QTEST_MAIN(MultimediaCoreTest)
#include "test_core.moc"
