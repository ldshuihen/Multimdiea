#pragma once

#include "MediaTypes.hpp"
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <vector>

namespace mm {

struct AppConfig {
    int maxConcurrency = 2;
    bool hwdecEnabled = true;
    int waveformCacheLimitMb = 300;
    bool stereoWaveformEnabled = true;
    bool zeroCrossingSnap = false;
    bool autoAddExportedToLibrary = false;
    bool autoSelectSingleExportedInLibrary = true;
    QString defaultOutputDir;
    QString whisperModelPath;
    QString whisperLanguage = QStringLiteral("auto");
    QStringList recentFiles;

    std::vector<AiModelProfile> aiProfiles;
    QString activeAsrProfileId;
    QString activeLlmProfileId;

    // Enterprise audio/video delivery & export defaults
    AudioOutputFormat defaultAudioFormat = AudioOutputFormat::MP3;
    int defaultAudioBitrateKbps = 320;
    ConflictStrategy defaultConflictStrategy = ConflictStrategy::Rename;
    bool exportToSourceDir = false;
    LoudnessStandard defaultLoudnessStandard = LoudnessStandard::PodcastOrWebMinus16;
    VideoQualityPreset defaultVideoQuality = VideoQualityPreset::Balanced;
    VideoEncoderBackend defaultVideoEncoder = VideoEncoderBackend::Auto;
    SubtitleBurnStyle defaultBurnStyle;

    // Playback, timeline, silence & subtitle UX defaults
    UiTheme uiTheme = UiTheme::DarkObsidian;
    bool realtimeSpectrumEnabled = true;
    int seekStepSec = 5;
    double silenceThresholdDb = -35.0;
    double silenceMinDurationSec = 0.6;
    bool autoApplySubtitlesToVideo = true;

    // AI service network & proxy settings
    int aiRequestTimeoutSec = 120;
    NetworkProxyMode networkProxyMode = NetworkProxyMode::System;
    QString customProxyUrl;

    // Tab 4: Shortcuts, project automation, naming & engine environment
    ShortcutPreset shortcutPreset = ShortcutPreset::DefaultWorkbench;
    int autosaveIntervalMin = 3; // 0 = disabled, 1..30 min
    bool autoRestoreLastProject = false;
    bool beepOnQueueFinished = true;
    bool openFolderOnQueueFinished = false;
    QString outputNameTemplate = QStringLiteral("{name}");
    bool organizeOutputByMediaKind = false;
    OutputArchiveMode outputArchiveMode = OutputArchiveMode::Flat;
    QString outputDirAudio;
    QString outputDirVideoEdit;
    QString outputDirSubtitleBurn;
    QString outputDirConcat;
    QString outputDirSplice;
    QString customFfmpegPath;
    int logRetentionDays = 14;

    QString windowGeometryBase64;
    QString mainSplitStateBase64;
    QString upperSplitStateBase64;
    QString centerSplitStateBase64;
};

class AppSettings {
public:
    static AppSettings& instance();
    static std::vector<AiModelProfile> createDefaultAiProfiles();
    static void applyLocalEnvironmentSecrets(
        AppConfig& cfg,
        const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment());
    [[nodiscard]] static QString protectSecretForLocalStorage(const QString& plainText);
    [[nodiscard]] static QString unprotectSecretFromLocalStorage(const QString& storedText);
    [[nodiscard]] static bool areSettingFieldsEqual(const AppConfig& a, const AppConfig& b);
    [[nodiscard]] static QString dataDirectory();
    [[nodiscard]] static qint64 tempWorkbenchBytes();
    static void clearTempWorkbenchFiles();

    void initialize(const QString& configPath = {});
    [[nodiscard]] const AppConfig& config() const { return m_config; }
    void updateConfig(const AppConfig& cfg);
    void resetToDefaults();
    bool exportConfigJson(const QString& filePath, bool includeSecrets) const;
    bool importConfigJson(const QString& filePath, QString* errorOut = nullptr);
    void applyNetworkProxy() const;
    void updateLayoutStates(const QString& windowGeometryBase64,
                            const QString& mainSplitStateBase64,
                            const QString& upperSplitStateBase64,
                            const QString& centerSplitStateBase64);
    void addRecentFile(const QString& filePath);
    void clearRecentFiles();

    [[nodiscard]] std::optional<AiModelProfile> findProfileById(const QString& id) const;

private:
    AppSettings();
    void ensureDefaultProfiles();
    bool load(bool* outFoundLegacyPlaintextSecrets = nullptr);
    void save() const;

    QString m_configPath;
    AppConfig m_config;
};

} // namespace mm
