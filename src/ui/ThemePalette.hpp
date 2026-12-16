#pragma once

#include "core/AppSettings.hpp"
#include "core/MediaTypes.hpp"
#include <QColor>
#include <QString>

namespace mm::theme {

[[nodiscard]] inline bool isLight() {
    return AppSettings::instance().config().uiTheme == UiTheme::LightStudio;
}

[[nodiscard]] inline QColor iconNormalColor(bool light = isLight()) {
    return light ? QColor(QStringLiteral("#334155")) : QColor(QStringLiteral("#e2e8f0"));
}

[[nodiscard]] inline QColor iconOnAccentColor() {
    return QColor(QStringLiteral("#ffffff"));
}

[[nodiscard]] inline QString textPrimaryHex(bool light = isLight()) {
    return light ? QStringLiteral("#0f172a") : QStringLiteral("#e2e8f0");
}

[[nodiscard]] inline QString textSecondaryHex(bool light = isLight()) {
    return light ? QStringLiteral("#475569") : QStringLiteral("#94a3b8");
}

[[nodiscard]] inline QString textMutedHex(bool light = isLight()) {
    return light ? QStringLiteral("#64748b") : QStringLiteral("#7c8aa0");
}

[[nodiscard]] inline QString accentSkyHex(bool light = isLight()) {
    return light ? QStringLiteral("#0284c7") : QStringLiteral("#38bdf8");
}

[[nodiscard]] inline QString accentTealHex(bool light = isLight()) {
    return light ? QStringLiteral("#0d9488") : QStringLiteral("#2dd4bf");
}

[[nodiscard]] inline QString accentAmberHex(bool light = isLight()) {
    return light ? QStringLiteral("#d97706") : QStringLiteral("#f59e0b");
}

[[nodiscard]] inline QString accentDangerHex(bool light = isLight()) {
    return light ? QStringLiteral("#dc2626") : QStringLiteral("#f87171");
}

} // namespace mm::theme
