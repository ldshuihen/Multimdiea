#pragma once

#include "core/AiSpeechService.hpp"
#include "core/AppSettings.hpp"
#include "core/WaveformCache.hpp"
#include "core/WhisperModelDownloader.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <vector>

namespace mm {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(const WaveformCache& cache, QWidget* parent = nullptr, int initialTab = 0);
    ~SettingsDialog() override;

    [[nodiscard]] AppConfig resultConfig() const;

signals:
    void cacheCleared();

private slots:
    void onClearCache();
    void onClearTempFiles();
    void onExportBackup();
    void onImportBackup();
    void onResetAllDefaults();
    void onShowLogs();
    void onProfileSelected(int row);
    void onAddCustomProfile();
    void onRemoveSelectedProfile();
    void onRestoreDefaultProfiles();
    void onTestConnection();
    void onStartOrCancelDownload();

private:
    void applyConfigToUi(const AppConfig& cfg);
    void refreshCacheLabel();
    void populateProfileList(const QString& selectId = {});
    void loadProfileIntoEditor(int idx);
    void saveEditorToCurrentProfile();
    void refreshDefaultAsrLlmCombos();
    void applySubtitleStyleToUi(const SubtitleBurnStyle& style);
    [[nodiscard]] SubtitleBurnStyle collectSubtitleStyleFromUi() const;
    void refreshDeliveryPreview();

    const WaveformCache& m_cache;
    QTabWidget* m_tabs = nullptr;

    QSpinBox* m_spinConcurrency = nullptr;
    QSpinBox* m_spinSeekStepSec = nullptr;
    QDoubleSpinBox* m_spinSilenceDb = nullptr;
    QDoubleSpinBox* m_spinSilenceMinDur = nullptr;
    QCheckBox* m_checkHwdec = nullptr;
    QCheckBox* m_checkStereoWave = nullptr;
    QCheckBox* m_checkZeroSnap = nullptr;
    QCheckBox* m_checkAutoAddExported = nullptr;
    QCheckBox* m_checkAutoSelectSingleExported = nullptr;
    QSpinBox* m_spinCacheLimitMb = nullptr;
    QLabel* m_lblCacheUsage = nullptr;
    QLabel* m_lblTempUsage = nullptr;
    QLineEdit* m_editDefaultOutDir = nullptr;
    QCheckBox* m_checkExportToSourceDir = nullptr;

    // AI Model Profile Manager
    std::vector<AiModelProfile> m_profiles;
    int m_currentProfileIdx = -1;
    bool m_updatingProfileUi = false;

    QListWidget* m_listProfiles = nullptr;
    QComboBox* m_comboDefaultAsr = nullptr;
    QComboBox* m_comboDefaultLlm = nullptr;
    QSpinBox* m_spinAiTimeoutSec = nullptr;
    QComboBox* m_comboProxyMode = nullptr;
    QLineEdit* m_editProxyUrl = nullptr;
    QLineEdit* m_editProfName = nullptr;
    QComboBox* m_comboProfBackend = nullptr;
    QLineEdit* m_editProfBaseUrl = nullptr;
    QLineEdit* m_editProfApiKey = nullptr;
    QLineEdit* m_editProfSecretKey = nullptr;
    QCheckBox* m_checkShowKey = nullptr;
    QLineEdit* m_editProfModel = nullptr;
    QPushButton* m_btnProbeOllama = nullptr;
    QLineEdit* m_editProfLocalPath = nullptr;
    QPushButton* m_btnBrowseLocalModel = nullptr;
    QComboBox* m_comboProfLang = nullptr;
    QPushButton* m_btnRemoveProfile = nullptr;
    QPushButton* m_btnTestConn = nullptr;
    QLabel* m_lblTestStatus = nullptr;

    // Built-in Whisper downloader
    QComboBox* m_comboDownloadModel = nullptr;
    QCheckBox* m_checkChinaMirror = nullptr;
    QPushButton* m_btnDownloadModel = nullptr;
    QProgressBar* m_dlProgress = nullptr;
    QLabel* m_lblDlStatus = nullptr;

    // Delivery Standards & Subtitle Burn-in Tab (Tab 3)
    QComboBox* m_comboDefaultLoudness = nullptr;
    QComboBox* m_comboDefaultFormat = nullptr;
    QComboBox* m_comboDefaultBitrate = nullptr;
    QComboBox* m_comboDefaultVideoQuality = nullptr;
    QComboBox* m_comboDefaultConflict = nullptr;
    QLabel* m_lblLoudnessSpec = nullptr;
    QFontComboBox* m_comboSubFont = nullptr;
    QSpinBox* m_spinSubFontSize = nullptr;
    QCheckBox* m_checkBilingualSubColor = nullptr;
    QPushButton* m_btnPrimaryColor = nullptr;
    QPushButton* m_btnSecondaryColor = nullptr;
    QPushButton* m_btnOutlineColor = nullptr;
    QCheckBox* m_checkSubBgEnabled = nullptr;
    QPushButton* m_btnBgColor = nullptr;
    QSpinBox* m_spinSubBgOpacity = nullptr;
    QString m_primaryColorHex;
    QString m_secondaryColorHex;
    QString m_outlineColorHex;
    QString m_backgroundColorHex;
    QDoubleSpinBox* m_spinSubOutline = nullptr;
    QDoubleSpinBox* m_spinSubShadow = nullptr;
    QSpinBox* m_spinSubMarginV = nullptr;
    QComboBox* m_comboSubAlignment = nullptr;
    QWidget* m_subPreviewWidget = nullptr;

    AiSpeechService m_tester;
    WhisperModelDownloader m_downloader;
    bool m_downloading = false;
};

} // namespace mm
