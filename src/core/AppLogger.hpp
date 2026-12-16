#pragma once

#include <QMutex>
#include <QString>
#include <QStringList>

namespace mm {

enum class LogLevel { Info, Warning, Error };

class AppLogger {
public:
    static AppLogger& instance();

    void initialize(const QString& logDir = {});
    void log(LogLevel level, const QString& category, const QString& message);
    [[nodiscard]] static QString redactSensitiveText(const QString& text);
    [[nodiscard]] QString logFilePath() const;
    [[nodiscard]] QString readRecentLogs(int maxLines = 400) const;
    void clearLogs();

private:
    AppLogger() = default;
    static void qtMessageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg);
    void rotateIfNeeded();

    mutable QMutex m_mutex;
    QString m_logFilePath;
    bool m_initialized = false;
};

#define MM_LOG_INFO(cat, msg) ::mm::AppLogger::instance().log(::mm::LogLevel::Info, QStringLiteral(cat), (msg))
#define MM_LOG_WARN(cat, msg) ::mm::AppLogger::instance().log(::mm::LogLevel::Warning, QStringLiteral(cat), (msg))
#define MM_LOG_ERR(cat, msg)  ::mm::AppLogger::instance().log(::mm::LogLevel::Error, QStringLiteral(cat), (msg))

} // namespace mm
