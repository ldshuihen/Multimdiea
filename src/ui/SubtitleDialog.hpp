#pragma once

#include "core/AiSpeechService.hpp"
#include "core/MediaTypes.hpp"
#include "core/SpeechTranscriber.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <optional>
#include <vector>

namespace mm {

class SubtitleDialog : public QDialog {
    Q_OBJECT
public:
    explicit SubtitleDialog(const MediaAsset& asset,
                            int audioIndex,
                            const std::vector<SubtitleSegment>& initialSubtitles = {},
                            std::optional<SubtitleBurnStyle> initialStyle = std::nullopt,
                            QWidget* parent = nullptr);
    ~SubtitleDialog() override;

signals:
    void seekRequested(double seconds);
    void applySubtitlesToWorkbench(const std::vector<mm::SubtitleSegment>& segments);
    void applyAndPrepareBurnIn(const std::vector<mm::SubtitleSegment>& segments);
    void subtitleStyleChanged(const mm::SubtitleBurnStyle& style);

protected:
    void closeEvent(QCloseEvent* event) override;
    void reject() override;

private slots:
    void onStartOrCancel();
    void onImportSubtitleFile();
    void onManageModels();
    void onRunLlmTask(int taskKindInt);
    void onApplyToWorkbench();
    void onBatchExportFormats();
    void onAddSubtitleRow();
    void onDeleteSelectedRows();
    void onShiftAllTimestamps();
    void onMergeSelectedRows();
    void onSplitLongLine();
    void onFindNext();
    void onReplaceAll();

private:
    bool confirmCloseWithUnsavedTable();
    void refreshModelCombos();
    void populateTable(const std::vector<SubtitleSegment>& segs);
    void updateRowCharacterHint(int row);
    void applyStylePreset(int fontSize,
                          int alignment,
                          int marginV,
                          double outlineWidth,
                          const QString& primaryHex,
                          const QString& outlineHex,
                          bool bgEnabled,
                          const QString& bgHex,
                          int bgOpacityPct,
                          const QString& presetLabel);
    void setActionButtonsEnabled(bool hasRows, bool busy);
    void exportSubtitleFormat(SubtitleExportFormat fmt);
    void emitStyleChanged();
    std::vector<SubtitleSegment> currentSegmentsFromTable() const;

    MediaAsset m_asset;
    int m_audioIndex = 0;
    SubtitleBurnStyle m_subStyle;
    bool m_updatingStyleUi = false;
    bool m_updatingTable = false;
    bool m_tableDirty = false;
    bool m_forceClosing = false;
    AiSpeechService m_aiService;
    bool m_runningAsr = false;
    bool m_runningLlm = false;

    QComboBox* m_comboAsrProfile = nullptr;
    QComboBox* m_comboLanguage = nullptr;
    QPushButton* m_btnManageModels = nullptr;
    QPushButton* m_btnImportSub = nullptr;
    QPushButton* m_btnRun = nullptr;
    QProgressBar* m_progressBar = nullptr;
    QLabel* m_lblStatus = nullptr;
    QTableWidget* m_table = nullptr;
    QPushButton* m_btnAddRow = nullptr;
    QPushButton* m_btnDelRow = nullptr;
    QPushButton* m_btnMergeRows = nullptr;
    QPushButton* m_btnSplitLine = nullptr;
    QPushButton* m_btnShiftTime = nullptr;
    QLineEdit* m_editFind = nullptr;
    QLineEdit* m_editReplace = nullptr;
    QPushButton* m_btnFindNext = nullptr;
    QPushButton* m_btnReplaceAll = nullptr;
    int m_lastSearchRow = -1;

    QComboBox* m_comboLlmProfile = nullptr;
    QComboBox* m_comboTargetLang = nullptr;
    QPushButton* m_btnProofread = nullptr;
    QPushButton* m_btnTranslate = nullptr;
    QPushButton* m_btnSummarize = nullptr;

    QCheckBox* m_checkAutoApplyVideo = nullptr;
    QFontComboBox* m_comboSubFont = nullptr;
    QSpinBox* m_spinSubFontSize = nullptr;
    QComboBox* m_comboSubAlign = nullptr;
    QSpinBox* m_spinSubMarginV = nullptr;
    QDoubleSpinBox* m_spinSubOutline = nullptr;
    QCheckBox* m_checkSubBilingual = nullptr;
    QPushButton* m_btnSubPrimaryColor = nullptr;
    QPushButton* m_btnSubSecondaryColor = nullptr;
    QPushButton* m_btnSubOutlineColor = nullptr;
    QCheckBox* m_checkSubBgEnabled = nullptr;
    QPushButton* m_btnSubBgColor = nullptr;
    QSpinBox* m_spinSubBgOpacity = nullptr;
    QPushButton* m_btnApplyWorkbench = nullptr;
    QPushButton* m_btnApplyAndBurn = nullptr;
    QPushButton* m_btnSrt = nullptr;
    QPushButton* m_btnVtt = nullptr;
    QPushButton* m_btnAss = nullptr;
    QPushButton* m_btnMoreFormats = nullptr;
};

} // namespace mm
