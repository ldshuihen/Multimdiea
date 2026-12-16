#include "core/AppLogger.hpp"
#include "core/AppSettings.hpp"
#include "core/CrashReporter.hpp"
#include "core/MediaTypes.hpp"
#include "core/ProjectFile.hpp"
#include "ui/MainWindow.hpp"
#include "ui/SettingsDialog.hpp"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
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
    app.setApplicationVersion(QStringLiteral("3.4.0"));
    app.setApplicationDisplayName(QStringLiteral("本地多媒体工作台"));
    app.setOrganizationName(QStringLiteral("MultimediaWorkbench"));

    // libmpv strictly requires C numeric locale for floating-point parsing
    std::setlocale(LC_NUMERIC, "C");

    mm::AppLogger::instance().initialize();
    mm::CrashReporter::install();
    mm::AppSettings::instance().initialize();

    qRegisterMetaType<mm::MediaAsset>("mm::MediaAsset");
    qRegisterMetaType<mm::PeakSample>("mm::PeakSample");
    qRegisterMetaType<std::vector<mm::PeakSample>>("std::vector<mm::PeakSample>");
    qRegisterMetaType<mm::ConvertTask>("mm::ConvertTask");
    qRegisterMetaType<mm::SegmentMarker>("mm::SegmentMarker");
    qRegisterMetaType<std::vector<mm::SegmentMarker>>("std::vector<mm::SegmentMarker>");
    qRegisterMetaType<mm::SubtitleSegment>("mm::SubtitleSegment");
    qRegisterMetaType<std::vector<mm::SubtitleSegment>>("std::vector<mm::SubtitleSegment>");

    const QString initialStylePath =
        (mm::AppSettings::instance().config().uiTheme == mm::UiTheme::LightStudio)
            ? QStringLiteral(":/styles/light_studio.qss")
            : QStringLiteral(":/styles/dark_studio.qss");
    QFile styleFile(initialStylePath);
    if (styleFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        app.setStyleSheet(QString::fromUtf8(styleFile.readAll()));
    }

    bool smokeTest = false;
    int smokeSettingsTab = -1;
    int smokeThemeOverride = -1; // 0 = dark, 1 = light
    QString screenshotPath;
    QStringList initialPaths;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == QStringLiteral("--smoke-test")) {
            smokeTest = true;
        } else if (args[i] == QStringLiteral("--smoke-light")) {
            smokeThemeOverride = 1;
            smokeTest = true;
        } else if (args[i] == QStringLiteral("--smoke-dark")) {
            smokeThemeOverride = 0;
            smokeTest = true;
        } else if (args[i] == QStringLiteral("--smoke-settings") && i + 1 < args.size()) {
            smokeSettingsTab = args[++i].toInt();
            smokeTest = true;
        } else if (args[i] == QStringLiteral("--screenshot") && i + 1 < args.size()) {
            screenshotPath = args[++i];
        } else if (QFileInfo::exists(args[i])) {
            initialPaths << args[i];
        }
    }

    const mm::AppConfig savedSmokeCfg = mm::AppSettings::instance().config();
    if (smokeThemeOverride >= 0) {
        mm::AppConfig tmpCfg = savedSmokeCfg;
        tmpCfg.uiTheme = (smokeThemeOverride == 1) ? mm::UiTheme::LightStudio : mm::UiTheme::DarkObsidian;
        mm::AppSettings::instance().updateConfig(tmpCfg);
        const QString overrideQss = (tmpCfg.uiTheme == mm::UiTheme::LightStudio)
                                        ? QStringLiteral(":/styles/light_studio.qss")
                                        : QStringLiteral(":/styles/dark_studio.qss");
        QFile qssFile(overrideQss);
        if (qssFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            app.setStyleSheet(QString::fromUtf8(qssFile.readAll()));
        }
    }

    if (smokeSettingsTab >= 0) {
        mm::WaveformCache dummyCache;
        mm::SettingsDialog dlg(dummyCache, nullptr, smokeSettingsTab);
        dlg.show();
        if (!screenshotPath.isEmpty()) {
            QTimer::singleShot(350, &dlg, [&dlg, screenshotPath]() {
                dlg.grab().save(screenshotPath);
            });
        }
        QTimer::singleShot(screenshotPath.isEmpty() ? 450 : 650, &dlg, [&dlg]() {
            dlg.close();
        });
        const int rc = app.exec();
        if (smokeThemeOverride >= 0) {
            mm::AppSettings::instance().updateConfig(savedSmokeCfg);
        }
        return rc;
    }

    const QString instanceServerName = QStringLiteral("MultimediaWorkbench_SingleInstance_v3");
    if (!smokeTest) {
        QLocalSocket probeSocket;
        probeSocket.connectToServer(instanceServerName, QIODevice::WriteOnly);
        if (probeSocket.waitForConnected(200)) {
            const QByteArray payload = initialPaths.join(QLatin1Char('\n')).toUtf8();
            probeSocket.write(payload);
            probeSocket.flush();
            probeSocket.waitForBytesWritten(300);
            probeSocket.disconnectFromServer();
            return 0;
        }
    }

    mm::MainWindow window;
    QLocalServer instanceServer;
    if (!smokeTest) {
        QLocalServer::removeServer(instanceServerName);
        if (instanceServer.listen(instanceServerName)) {
            QObject::connect(&instanceServer, &QLocalServer::newConnection, &window, [&instanceServer, &window]() {
                while (QLocalSocket* client = instanceServer.nextPendingConnection()) {
                    QObject::connect(client, &QLocalSocket::readyRead, &window, [client, &window]() {
                        const QString text = QString::fromUtf8(client->readAll()).trimmed();
                        if (!text.isEmpty()) {
                            window.openInitialPaths(text.split(QLatin1Char('\n'), Qt::SkipEmptyParts));
                        }
                        if (window.isMinimized()) {
                            window.showNormal();
                        }
                        window.raise();
                        window.activateWindow();
                    });
                    QObject::connect(client, &QLocalSocket::disconnected, client, &QLocalSocket::deleteLater);
                    if (window.isMinimized()) {
                        window.showNormal();
                    }
                    window.raise();
                    window.activateWindow();
                }
            });
        }
    }

    window.show();
    if (!initialPaths.isEmpty()) {
        window.openInitialPaths(initialPaths);
    } else if (!smokeTest && mm::AppSettings::instance().config().autoRestoreLastProject) {
        const QString draftPath = mm::ProjectFile::defaultAutosavePath();
        if (QFileInfo::exists(draftPath)) {
            window.openInitialPaths({draftPath});
        }
    }
    if (!screenshotPath.isEmpty()) {
        QTimer::singleShot(1100, &window, [&window, screenshotPath]() {
            window.grab().save(screenshotPath);
        });
    }
    if (smokeTest) {
        QTimer::singleShot(screenshotPath.isEmpty() ? 800 : 1400, &window, &QWidget::close);
    }

    const int rc = app.exec();
    if (smokeThemeOverride >= 0) {
        mm::AppSettings::instance().updateConfig(savedSmokeCfg);
    }
    return rc;
}
