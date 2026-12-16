#pragma once

#include <QString>

namespace mm {

class CrashReporter {
public:
    /**
     * @brief Installs OS unhandled-exception minidump handler on Windows.
     */
    static void install(const QString& dumpDir = {});

    [[nodiscard]] static QString crashDumpDirectory();
    [[nodiscard]] static QString latestCrashDumpPath();

    /**
     * @brief Exports redacted configuration, logs, environment details, and any recent crash dump
     *        into a single diagnostic .zip (or plain-text summary if .txt is requested).
     */
    static bool createDiagnosticBundle(const QString& outputPath, QString* errorOut = nullptr);
};

} // namespace mm
