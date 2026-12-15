#include "core/AppLogger.hpp"
#include "core/AppSettings.hpp"
#include "core/MediaTypes.hpp"
#include "ui/MainWindow.hpp"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QSurfaceFormat>
#include <QTimer>
#include <clocale>

int main(int argc, char* argv[]) {
    QSurfaceFormat glFormat;
    glFormat.setRenderableType(QSurfaceFormat::OpenGL);
    glFormat.setVersion(3, 3);
    glFormat.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(glFormat);

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("MultimediaWorkbench"));
    app.setApplicationDisplayName(QStringLiteral("本地多媒体工作台"));
    app.setOrganizationName(QStringLiteral("MultimediaWorkbench"));

    // libmpv strictly requires C numeric locale for floating-point parsing
    std::setlocale(LC_NUMERIC, "C");

    mm::AppLogger::instance().initialize();
    mm::AppSettings::instance().initialize();

    qRegisterMetaType<mm::MediaAsset>("mm::MediaAsset");
    qRegisterMetaType<mm::PeakSample>("mm::PeakSample");
    qRegisterMetaType<std::vector<mm::PeakSample>>("std::vector<mm::PeakSample>");
    qRegisterMetaType<mm::ConvertTask>("mm::ConvertTask");
    qRegisterMetaType<mm::SegmentMarker>("mm::SegmentMarker");
    qRegisterMetaType<std::vector<mm::SegmentMarker>>("std::vector<mm::SegmentMarker>");
    qRegisterMetaType<mm::SubtitleSegment>("mm::SubtitleSegment");
    qRegisterMetaType<std::vector<mm::SubtitleSegment>>("std::vector<mm::SubtitleSegment>");

    QFile styleFile(QStringLiteral(":/styles/dark_studio.qss"));
    if (styleFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        app.setStyleSheet(QString::fromUtf8(styleFile.readAll()));
    }

    bool smokeTest = false;
    QString screenshotPath;
    QStringList initialPaths;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == QStringLiteral("--smoke-test")) {
            smokeTest = true;
        } else if (args[i] == QStringLiteral("--screenshot") && i + 1 < args.size()) {
            screenshotPath = args[++i];
        } else if (QFileInfo::exists(args[i])) {
            initialPaths << args[i];
        }
    }

    mm::MainWindow window;
    window.show();
    if (!initialPaths.isEmpty()) {
        window.openInitialPaths(initialPaths);
    }
    if (!screenshotPath.isEmpty()) {
        QTimer::singleShot(1100, &window, [&window, screenshotPath]() {
            window.grab().save(screenshotPath);
        });
    }
    if (smokeTest) {
        QTimer::singleShot(screenshotPath.isEmpty() ? 800 : 1400, &window, &QWidget::close);
    }

    return app.exec();
}
