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
    return light ? QColor(QStringLiteral("#373D47")) : QColor(QStringLiteral("#D7DCE4"));
}

[[nodiscard]] inline QColor iconOnAccentColor() {
    return QColor(QStringLiteral("#ffffff"));
}

[[nodiscard]] inline QString textPrimaryHex(bool light = isLight()) {
    return light ? QStringLiteral("#17191E") : QStringLiteral("#EDEFF3");
}

[[nodiscard]] inline QString textSecondaryHex(bool light = isLight()) {
    return light ? QStringLiteral("#4E5460") : QStringLiteral("#9AA3B2");
}

[[nodiscard]] inline QString textMutedHex(bool light = isLight()) {
    return light ? QStringLiteral("#7B818E") : QStringLiteral("#687282");
}

[[nodiscard]] inline QString accentSkyHex(bool light = isLight()) {
    return light ? QStringLiteral("#1E5FAF") : QStringLiteral("#4D93F8");
}

[[nodiscard]] inline QString accentTealHex(bool light = isLight()) {
    return light ? QStringLiteral("#157A6E") : QStringLiteral("#25B58B");
}

[[nodiscard]] inline QString accentAmberHex(bool light = isLight()) {
    return light ? QStringLiteral("#B4690E") : QStringLiteral("#E2A236");
}

[[nodiscard]] inline QString accentDangerHex(bool light = isLight()) {
    return light ? QStringLiteral("#C53030") : QStringLiteral("#EF6464");
}

} // namespace mm::theme
