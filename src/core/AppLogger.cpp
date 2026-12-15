#include "AppLogger.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QTextStream>

namespace mm {

namespace {
constexpr qint64 kMaxLogBytes = 4 * 1024 * 1024;
constexpr int kMaxBackupFiles = 3;
} // namespace

AppLogger& AppLogger::instance() {
    static AppLogger inst;
    return inst;
}

void AppLogger::initialize(const QString& logDir) {
    QMutexLocker locker(&m_mutex);
    if (m_initialized) {
        return;
    }

    QString dirPath = logDir;
    if (dirPath.isEmpty()) {
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        dirPath = QDir(appData).filePath(QStringLiteral("logs"));
    }
    QDir().mkpath(dirPath);
    m_logFilePath = QDir(dirPath).filePath(QStringLiteral("workbench.log"));
    m_initialized = true;

    qInstallMessageHandler(&AppLogger::qtMessageHandler);
    locker.unlock();

    log(LogLevel::Info, QStringLiteral("App"), QStringLiteral("Logger initialized: %1").arg(m_logFilePath));
}

void AppLogger::qtMessageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    LogLevel lvl = LogLevel::Info;
    switch (type) {
    case QtDebugMsg:
    case QtInfoMsg:
        lvl = LogLevel::Info;
        break;
    case QtWarningMsg:
        lvl = LogLevel::Warning;
        break;
    case QtCriticalMsg:
    case QtFatalMsg:
        lvl = LogLevel::Error;
        break;
    }
    const QString cat = (ctx.category && ctx.category[0] != '\0')
        ? QString::fromUtf8(ctx.category)
        : QStringLiteral("Qt");
    AppLogger::instance().log(lvl, cat, msg);
}

void AppLogger::rotateIfNeeded() {
    const QFileInfo fi(m_logFilePath);
    if (!fi.exists() || fi.size() < kMaxLogBytes) {
        return;
    }

    for (int i = kMaxBackupFiles; i >= 1; --i) {
        const QString older = QStringLiteral("%1.%2").arg(m_logFilePath).arg(i);
        if (i == kMaxBackupFiles) {
            QFile::remove(older);
        } else {
            const QString newer = QStringLiteral("%1.%2").arg(m_logFilePath).arg(i + 1);
            if (QFile::exists(older)) {
                QFile::remove(newer);
                QFile::rename(older, newer);
            }
        }
    }
    QFile::rename(m_logFilePath, m_logFilePath + QStringLiteral(".1"));
}

void AppLogger::log(LogLevel level, const QString& category, const QString& message) {
    QMutexLocker locker(&m_mutex);
    if (m_logFilePath.isEmpty()) {
        return;
    }

    rotateIfNeeded();
    QFile file(m_logFilePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }

    const QString lvlStr = [&]() {
        switch (level) {
        case LogLevel::Info:    return QStringLiteral("INFO");
        case LogLevel::Warning: return QStringLiteral("WARN");
        case LogLevel::Error:   return QStringLiteral("ERROR");
        }
        return QStringLiteral("INFO");
    }();

    QTextStream out(&file);
    out << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"))
        << " [" << lvlStr << "] [" << category << "] " << message << "\n";
}

QString AppLogger::logFilePath() const {
    QMutexLocker locker(&m_mutex);
    return m_logFilePath;
}

QString AppLogger::readRecentLogs(int maxLines) const {
    QMutexLocker locker(&m_mutex);
    QFile file(m_logFilePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QStringLiteral("(暂无日志记录)");
    }

    QStringList lines;
    QTextStream in(&file);
    while (!in.atEnd()) {
        lines.append(in.readLine());
        if (lines.size() > maxLines) {
            lines.removeFirst();
        }
    }
    return lines.join(QLatin1Char('\n'));
}

void AppLogger::clearLogs() {
    QMutexLocker locker(&m_mutex);
    QFile file(m_logFilePath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.close();
    }
}

} // namespace mm
