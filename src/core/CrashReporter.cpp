#include "CrashReporter.hpp"
#include "AppLogger.hpp"
#include "AppSettings.hpp"
#include "TranscodeQueue.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QProcess>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QThread>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

namespace mm {

namespace {
QMutex g_crashMutex;
QString g_dumpDirPath;

#ifdef Q_OS_WIN
LONG WINAPI unhandledExceptionDumpFilter(EXCEPTION_POINTERS* excInfo) {
    QMutexLocker locker(&g_crashMutex);
    const QString dirPath = g_dumpDirPath.isEmpty() ? CrashReporter::crashDumpDirectory() : g_dumpDirPath;
    QDir().mkpath(dirPath);

    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString dumpPath = QDir(dirPath).filePath(QStringLiteral("crash_%1.dmp").arg(stamp));
    const std::wstring wDump = dumpPath.toStdWString();

    HANDLE hFile = CreateFileW(wDump.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = excInfo;
        mei.ClientPointers = FALSE;

        const BOOL ok = MiniDumpWriteDump(
            GetCurrentProcess(),
            GetCurrentProcessId(),
            hFile,
            static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory),
            excInfo ? &mei : nullptr,
            nullptr,
            nullptr);
        CloseHandle(hFile);
        if (ok) {
            AppLogger::instance().log(
                LogLevel::Error,
                QStringLiteral("Crash"),
                QStringLiteral("Unhandled fatal exception; minidump saved: %1").arg(dumpPath));
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

QString buildDiagnosticSummaryText() {
    QStringList lines;
    lines << QStringLiteral("==== MultimediaWorkbench Diagnostic Report ====");
    lines << QStringLiteral("Generated At : %1").arg(QDateTime::currentDateTime().toString(Qt::ISODate));
    lines << QStringLiteral("App Version  : %1").arg(
        QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("3.5.0") : QCoreApplication::applicationVersion());
    lines << QStringLiteral("Qt Runtime   : %1").arg(QString::fromLatin1(qVersion()));
    lines << QStringLiteral("OS / Arch    : %1 (%2)").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
    lines << QStringLiteral("CPU Threads  : %1").arg(QThread::idealThreadCount());
    lines << QStringLiteral("FFmpeg Path  : %1").arg(TranscodeQueueManager::findFfmpegExecutable());

    const auto encoders = TranscodeQueueManager::detectAvailableVideoEncoders();
    QStringList encNames;
    for (VideoEncoderBackend enc : encoders) {
        encNames << videoEncoderDisplayName(enc);
    }
    lines << QStringLiteral("Video Encs   : %1").arg(encNames.join(QStringLiteral(", ")));
    lines << QStringLiteral("Data Dir     : %1").arg(AppSettings::dataDirectory());

    const QString latestDmp = CrashReporter::latestCrashDumpPath();
    lines << QStringLiteral("Latest Dump  : %1").arg(latestDmp.isEmpty() ? QStringLiteral("(none)") : latestDmp);
    lines << QString();
    lines << QStringLiteral("==== Recent Logs (Redacted) ====");
    lines << AppLogger::instance().readRecentLogs(250);
    lines << QString();
    return lines.join(QLatin1Char('\n'));
}
} // namespace

void CrashReporter::install(const QString& dumpDir) {
    QString targetDir;
    {
        QMutexLocker locker(&g_crashMutex);
        g_dumpDirPath = dumpDir.isEmpty() ? crashDumpDirectory() : dumpDir;
        targetDir = g_dumpDirPath;
        QDir().mkpath(targetDir);
    }
    // Retain at most the 5 newest crash dumps to avoid unbounded disk growth
    QDir dir(targetDir);
    const QFileInfoList dumps = dir.entryInfoList(
        {QStringLiteral("crash_*.dmp")}, QDir::Files, QDir::Time);
    for (int i = 5; i < dumps.size(); ++i) {
        QFile::remove(dumps[i].absoluteFilePath());
    }
#ifdef Q_OS_WIN
    SetUnhandledExceptionFilter(&unhandledExceptionDumpFilter);
#endif
}

QString CrashReporter::crashDumpDirectory() {
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString dir = QDir(appData).filePath(QStringLiteral("crashes"));
    QDir().mkpath(dir);
    return dir;
}

QString CrashReporter::latestCrashDumpPath() {
    QMutexLocker locker(&g_crashMutex);
    const QString dirPath = g_dumpDirPath.isEmpty() ? crashDumpDirectory() : g_dumpDirPath;
    QDir dir(dirPath);
    const QFileInfoList entries = dir.entryInfoList(
        {QStringLiteral("crash_*.dmp")}, QDir::Files, QDir::Time);
    return entries.isEmpty() ? QString() : entries.first().absoluteFilePath();
}

bool CrashReporter::createDiagnosticBundle(const QString& outputPath, QString* errorOut) {
    if (outputPath.trimmed().isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("诊断包输出路径为空");
        return false;
    }

    const QString summary = buildDiagnosticSummaryText();
    QDir().mkpath(QFileInfo(outputPath).absolutePath());

    if (!outputPath.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive)) {
        QFile out(outputPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            if (errorOut) *errorOut = QStringLiteral("无法写入诊断文件：%1").arg(outputPath);
            return false;
        }
        out.write(summary.toUtf8());
        return true;
    }

    QTemporaryDir stageDir;
    if (!stageDir.isValid()) {
        if (errorOut) *errorOut = QStringLiteral("无法创建临时打包目录");
        return false;
    }

    {
        QFile f(stageDir.filePath(QStringLiteral("diagnostic_summary.txt")));
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            f.write(summary.toUtf8());
        }
    }
    (void)AppSettings::instance().exportConfigJson(
        stageDir.filePath(QStringLiteral("settings_redacted.json")), false);

    const QString logPath = AppLogger::instance().logFilePath();
    if (!logPath.isEmpty() && QFileInfo::exists(logPath)) {
        QFile::copy(logPath, stageDir.filePath(QStringLiteral("workbench.log")));
    }
    const QString dumpPath = latestCrashDumpPath();
    if (!dumpPath.isEmpty() && QFileInfo::exists(dumpPath)) {
        QFile::copy(dumpPath, stageDir.filePath(QFileInfo(dumpPath).fileName()));
    }

    QFile::remove(outputPath);
#ifdef Q_OS_WIN
    const QString tarExe = QStringLiteral("tar.exe");
#else
    const QString tarExe = QStringLiteral("tar");
#endif
    QProcess proc;
#ifdef Q_OS_WIN
    proc.start(tarExe, {QStringLiteral("-a"), QStringLiteral("-cf"), outputPath,
                        QStringLiteral("-C"), stageDir.path(), QStringLiteral(".")});
#else
    proc.setWorkingDirectory(stageDir.path());
    proc.start(QStringLiteral("zip"), {QStringLiteral("-qr"), outputPath, QStringLiteral(".")});
#endif
    if (proc.waitForFinished(15000) && proc.exitCode() == 0 && QFileInfo::exists(outputPath)) {
        return true;
    }

    if (errorOut) {
        *errorOut = QStringLiteral("创建诊断压缩包失败：%1")
                        .arg(QString::fromUtf8(proc.readAllStandardError()).trimmed());
    }
    return false;
}

} // namespace mm
