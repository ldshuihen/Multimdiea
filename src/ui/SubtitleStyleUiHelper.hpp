#pragma once

#include "core/MediaTypes.hpp"
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QPushButton>
#include <QWidget>

namespace mm::ui {

inline void fillSubtitleAlignmentCombo(QComboBox* combo) {
    if (!combo) return;
    combo->clear();
    for (int alignCode : {2, 1, 3, 5, 8, 7, 9}) {
        combo->addItem(subtitleAlignmentDisplayName(alignCode), alignCode);
    }
}

inline void updateColorSwatchButton(QPushButton* btn, const QString& hexColor, const QString& prefix = {}) {
    if (!btn) return;
    const QString norm = normalizeHexRgb(hexColor, QStringLiteral("#FFFFFF"));
    const QColor c(norm);
    const int lum = (c.red() * 299 + c.green() * 587 + c.blue() * 114) / 1000;
    const QString fg = lum >= 140 ? QStringLiteral("#0f172a") : QStringLiteral("#f8fafc");
    btn->setText(prefix.isEmpty() ? norm : QStringLiteral("%1 %2").arg(prefix, norm));
    btn->setStyleSheet(QStringLiteral(
                           "QPushButton { background-color: %1; color: %2; border: 1px solid #475569; "
                           "border-radius: 4px; padding: 3px 8px; font-family: Consolas, monospace; font-size: 11px; font-weight: 600; }"
                           "QPushButton:disabled { opacity: 0.45; border-color: #334155; }")
                           .arg(norm, fg));
}

inline bool pickSubtitleColorButton(QWidget* parent,
                                    QPushButton* btn,
                                    QString* hexStorage,
                                    const QString& dialogTitle,
                                    const QString& prefix = {}) {
    if (!hexStorage) return false;
    const QColor initial(normalizeHexRgb(*hexStorage, QStringLiteral("#FFFFFF")));
    const QColor chosen = QColorDialog::getColor(initial, parent, dialogTitle);
    if (!chosen.isValid()) {
        return false;
    }
    *hexStorage = chosen.name(QColor::HexRgb).toUpper();
    updateColorSwatchButton(btn, *hexStorage, prefix);
    return true;
}

} // namespace mm::ui
