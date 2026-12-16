#include "core/AppSettings.hpp"
#include "core/MediaTypes.hpp"
#include "ui/CollapsibleSection.hpp"
#include "ui/ExportPanel.hpp"
#include "ui/MediaQueuePanel.hpp"
#include "ui/SpectrumWidget.hpp"
#include "ui/SubtitleDialog.hpp"
#include "ui/ThemePalette.hpp"
#include "ui/ToastOverlay.hpp"
#include "ui/WaveformWidget.hpp"

#include <QApplication>
#include <QImage>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <cmath>

using namespace mm;

class MultimediaUiTest : public QObject {
    Q_OBJECT

private slots:
    void testWaveformSubtitleDragAndZoom() {
        WaveformWidget wf;
        wf.resize(800, 180);
        wf.show();
        QVERIFY(QTest::qWaitForWindowExposed(&wf));

        wf.configureMedia(10.0, true, 1, 10);
        std::vector<PeakSample> peaks(100, {-0.4f, 0.4f});
        wf.setFullWaveform(1, peaks);
        wf.setSubtitles({
            {1, 1.0, 3.0, QStringLiteral("First subtitle")},
            {2, 5.0, 7.0, QStringLiteral("Second subtitle")}
        });

        QSignalSpy dragSpy(&wf, &WaveformWidget::subtitlesEditedFromDrag);
        // Subtitle lane sits at y in [46, 70) (kMinimapH=24 + kRulerH=22 = 46, kSubtitleLaneH=24)
        // At 10s across 800px width (zoom=1.0), 3.0s is around x = 240px (right edge of first subtitle)
        const QPoint rightEdgePt(240, 58);
        const QPoint targetPt(320, 58); // Drag right edge to ~4.0s
        QTest::mousePress(&wf, Qt::LeftButton, Qt::NoModifier, rightEdgePt);
        QTest::mouseMove(&wf, targetPt);
        QTest::mouseRelease(&wf, Qt::LeftButton, Qt::NoModifier, targetPt);

        QCOMPARE(dragSpy.count(), 1);
        const auto editedSubs = wf.subtitles();
        QCOMPARE(editedSubs.size(), std::size_t(2));
        QVERIFY(editedSubs[0].endSec > 3.5);
        QVERIFY(editedSubs[0].endSec <= editedSubs[1].startSec);

        // Zoom in & reset
        wf.setZoomFactor(4.0);
        QVERIFY(std::abs(wf.zoomFactor() - 4.0) < 0.05);
        wf.resetZoom();
        QVERIFY(std::abs(wf.zoomFactor() - 1.0) < 0.05);
    }

    void testExportPanelLiveFilterModeSwitch() {
        ExportPanel panel;
        panel.resize(340, 700);
        panel.show();

        MediaAsset asset;
        asset.id = QStringLiteral("vid_1");
        asset.filePath = QStringLiteral("E:/demo/sample.mp4");
        asset.fileName = QStringLiteral("sample.mp4");
        asset.kind = MediaKind::Video;
        asset.hasAudio = true;
        asset.durationSec = 15.0;
        panel.setActiveAsset(asset);

        panel.setExportMode(ExportMode::AudioOnly);
        QVERIFY(panel.liveAudioFilterChain().isEmpty());

        // Switch to VideoBurnSubtitles ensures live filter chain remains empty when not enabled
        panel.setExportMode(ExportMode::VideoBurnSubtitles);
        QVERIFY(panel.liveAudioFilterChain().isEmpty());
        QCOMPARE(panel.buildPreset().exportMode, ExportMode::VideoBurnSubtitles);
    }

    void testMediaQueuePanelEmptyStateThumbnailAndFilter() {
        MediaQueuePanel panel;
        panel.resize(300, 600);
        panel.show();

        QCOMPARE(panel.assets().size(), std::size_t(0));

        MediaAsset asset;
        asset.id = QStringLiteral("a_1");
        asset.filePath = QStringLiteral("E:/demo/clip.mp4");
        asset.fileName = QStringLiteral("clip.mp4");
        asset.kind = MediaKind::Video;
        asset.hasAudio = true;
        asset.durationSec = 12.5;

        QImage thumb(128, 72, QImage::Format_RGB888);
        thumb.fill(QColor(30, 144, 255));
        panel.addOrSelectAsset(asset, true, thumb);
        QCOMPARE(panel.assets().size(), std::size_t(1));

        ConvertTask tDone;
        tDone.taskId = QStringLiteral("t_done");
        tDone.sourceName = QStringLiteral("2026年企业级多媒体工作台年度发布会主旨演讲完整版_双语硬字幕.mp4");
        tDone.outputPath = QStringLiteral("E:/demo/2026年企业级多媒体工作台年度发布会主旨演讲完整版_双语硬字幕.mp3");
        tDone.status = TaskStatus::Completed;
        tDone.progressPercent = 100.0;

        ConvertTask tRun;
        tRun.taskId = QStringLiteral("t_run");
        tRun.sourceName = QStringLiteral("超长中文课程录屏视频文件_第十二讲音视频剪辑与响度标准化.mp4");
        tRun.outputPath = QStringLiteral("E:/demo/out_sub.mp4");
        tRun.preset.exportMode = ExportMode::VideoBurnSubtitles;
        tRun.status = TaskStatus::Running;
        tRun.progressPercent = 64.0;
        tRun.speedText = QStringLiteral("3.2x");

        ConvertTask tFail;
        tFail.taskId = QStringLiteral("t_fail");
        tFail.sourceName = QStringLiteral("clip_err.mp4");
        tFail.outputPath = QStringLiteral("E:/demo/clip_err.mp3");
        tFail.status = TaskStatus::Failed;
        tFail.errorMessage = QStringLiteral("encoder error");

        panel.refreshQueue({tDone, tRun, tFail});
        panel.switchToQueueTab();
        QVERIFY(!panel.grab().isNull());
        panel.clearAssets();
        QCOMPARE(panel.assets().size(), std::size_t(0));
    }

    void testToastOverlayDisplay() {
        QWidget host;
        host.resize(640, 400);
        host.show();

        const AppConfig orig = AppSettings::instance().config();
        AppConfig lightCfg = orig;
        lightCfg.uiTheme = UiTheme::LightStudio;
        AppSettings::instance().updateConfig(lightCfg);
        QVERIFY(mm::theme::isLight());

        ToastOverlay toast(&host);
        toast.showToast(QStringLiteral("浅色主题通知渲染正常"), ToastLevel::Success, 1500);
        QCOMPARE(toast.currentMessage(), QStringLiteral("浅色主题通知渲染正常"));
        QVERIFY(toast.isVisible());

        WaveformWidget wf;
        wf.resize(400, 140);
        wf.configureMedia(8.0, true, 2, 10);
        wf.refreshTheme();
        QVERIFY(!wf.grab().isNull());

        MediaQueuePanel mq;
        mq.refreshThemeStyles();

        SpectrumWidget spec(nullptr);
        QVERIFY(spec.isAnalysisEnabled());
        spec.setHasAudio(true);
        spec.setPlaying(true);
        spec.setAnalysisEnabled(false);
        QVERIFY(!spec.isAnalysisEnabled());
        spec.setAnalysisEnabled(true);
        QVERIFY(spec.isAnalysisEnabled());

        AppSettings::instance().updateConfig(orig);
    }

    void testCollapsibleSectionAndV34ExportModes() {
        CollapsibleSection sec(QStringLiteral("DSP 链路"), false);
        sec.resize(320, 180);
        sec.setSummary(QStringLiteral("已开启降噪"));
        QVERIFY(!sec.isExpanded());
        sec.setExpanded(true);
        QVERIFY(sec.isExpanded());
        sec.setExpanded(false);
        QVERIFY(!sec.isExpanded());

        ExportPanel panel;
        panel.resize(360, 740);
        panel.show();

        MediaAsset asset;
        asset.id = QStringLiteral("vid_v34");
        asset.filePath = QStringLiteral("E:/demo/sample.mp4");
        asset.fileName = QStringLiteral("sample.mp4");
        asset.kind = MediaKind::Video;
        asset.hasAudio = true;
        asset.durationSec = 20.0;
        asset.subtitleTracks.push_back({2, 0, QStringLiteral("subrip"), QStringLiteral("chi"), QStringLiteral("中文")});
        panel.setActiveAsset(asset);

        panel.setExportMode(ExportMode::VideoTranscodeTransform);
        QCOMPARE(panel.buildPreset().exportMode, ExportMode::VideoTranscodeTransform);

        panel.setVideoRotateDegrees(270);
        QCOMPARE(panel.buildPreset().videoRotateDegrees, 270);

        panel.setExportMode(ExportMode::VideoSoftSubtitles);
        QCOMPARE(panel.buildPreset().exportMode, ExportMode::VideoSoftSubtitles);

        panel.setExportMode(ExportMode::VideoToGif);
        QCOMPARE(panel.buildPreset().exportMode, ExportMode::VideoToGif);
    }

    void testMediaQueuePanelSearchAndTypeFilter() {
        MediaQueuePanel panel;
        panel.resize(300, 620);
        panel.show();

        MediaAsset v1;
        v1.id = QStringLiteral("v_1");
        v1.filePath = QStringLiteral("E:/demo/alpha_talk.mp4");
        v1.fileName = QStringLiteral("alpha_talk.mp4");
        v1.kind = MediaKind::Video;
        v1.hasAudio = true;
        v1.durationSec = 30.0;

        MediaAsset a1;
        a1.id = QStringLiteral("a_1");
        a1.filePath = QStringLiteral("E:/demo/beta_podcast.mp3");
        a1.fileName = QStringLiteral("beta_podcast.mp3");
        a1.kind = MediaKind::Audio;
        a1.hasAudio = true;
        a1.durationSec = 120.0;

        MediaAsset v2;
        v2.id = QStringLiteral("v_2");
        v2.filePath = QStringLiteral("E:/demo/gamma_course.mkv");
        v2.fileName = QStringLiteral("gamma_course.mkv");
        v2.kind = MediaKind::Video;
        v2.hasAudio = true;
        v2.durationSec = 60.0;

        panel.addOrSelectAsset(v1, false);
        panel.addOrSelectAsset(a1, false);
        panel.addOrSelectAsset(v2, true);
        QCOMPARE(panel.visibleAssetCount(), 3);

        panel.setMediaSearchFilter(QString(), 1); // Videos only
        QCOMPARE(panel.visibleAssetCount(), 2);

        panel.setMediaSearchFilter(QString(), 2); // Audios only
        QCOMPARE(panel.visibleAssetCount(), 1);

        panel.setMediaSearchFilter(QStringLiteral("gamma"), 0); // Search "gamma" in all
        QCOMPARE(panel.visibleAssetCount(), 1);
        QCOMPARE(panel.currentAsset()->id, QStringLiteral("v_2"));

        panel.setMediaSearchFilter(QString(), 0);
        QCOMPARE(panel.visibleAssetCount(), 3);
    }

    void testSubtitleDialogSearchSplitMergeAndPreset() {
        MediaAsset asset;
        asset.id = QStringLiteral("sub_dlg_1");
        asset.filePath = QStringLiteral("E:/demo/talk.mp4");
        asset.fileName = QStringLiteral("talk.mp4");
        asset.kind = MediaKind::Video;
        asset.hasAudio = true;
        asset.durationSec = 15.0;

        const std::vector<SubtitleSegment> initSubs = {
            {1, 0.5, 2.5, QStringLiteral("欢迎使用测试工具")},
            {2, 3.0, 7.0, QStringLiteral("这是一条比较长的测试字幕文本，需要通过拆分长句功能按标点一分为二")},
            {3, 7.5, 9.5, QStringLiteral("测试结束")}
        };

        SubtitleDialog dlg(asset, 0, initSubs);
        dlg.resize(860, 620);
        dlg.show();

        auto* table = dlg.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        QCOMPARE(table->rowCount(), 3);

        // Find and replace "测试" -> "演示"
        const auto edits = dlg.findChildren<QLineEdit*>();
        QLineEdit* findEdit = nullptr;
        QLineEdit* replaceEdit = nullptr;
        for (QLineEdit* e : edits) {
            if (e->placeholderText().contains(QStringLiteral("查找"))) findEdit = e;
            else if (e->placeholderText().contains(QStringLiteral("替换"))) replaceEdit = e;
        }
        QVERIFY(findEdit && replaceEdit);
        findEdit->setText(QStringLiteral("测试"));
        replaceEdit->setText(QStringLiteral("演示"));

        QPushButton* btnReplaceAll = nullptr;
        QPushButton* btnSplit = nullptr;
        QPushButton* btnMerge = nullptr;
        QPushButton* btnShortYellow = nullptr;
        for (QPushButton* b : dlg.findChildren<QPushButton*>()) {
            if (b->text() == QStringLiteral("全部替换")) btnReplaceAll = b;
            else if (b->text() == QStringLiteral("拆分长句")) btnSplit = b;
            else if (b->text() == QStringLiteral("合并选中行")) btnMerge = b;
            else if (b->text() == QStringLiteral("短视频醒目黄")) btnShortYellow = b;
        }
        QVERIFY(btnReplaceAll && btnSplit && btnMerge && btnShortYellow);

        btnReplaceAll->click();
        QVERIFY(table->item(0, 3)->text().contains(QStringLiteral("演示工具")));

        // Select row 1 and split -> row count goes 3 -> 4
        table->selectRow(1);
        btnSplit->click();
        QCOMPARE(table->rowCount(), 4);

        // Select rows 1 & 2 and merge -> row count goes 4 -> 3
        table->clearSelection();
        table->setRangeSelected(QTableWidgetSelectionRange(1, 0, 2, 3), true);
        btnMerge->click();
        QCOMPARE(table->rowCount(), 3);

        // Apply quick style preset
        QSignalSpy styleSpy(&dlg, &SubtitleDialog::subtitleStyleChanged);
        btnShortYellow->click();
        QCOMPARE(styleSpy.count(), 1);
        const auto emittedStyle = qvariant_cast<mm::SubtitleBurnStyle>(styleSpy.takeFirst().at(0));
        QCOMPARE(emittedStyle.primaryColorHex, QStringLiteral("#FACC15"));
        QCOMPARE(emittedStyle.fontSize, 24);
    }
};

QTEST_MAIN(MultimediaUiTest)
#include "test_ui.moc"
