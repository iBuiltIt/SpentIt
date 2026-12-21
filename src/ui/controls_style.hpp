#pragma once

#include <QQuickStyle>
#include <QString>

// Basic is the fallback for every control this style does not replace.
// Call this before loading any QML that imports Qt Quick Controls.
inline void applyISpentItControlsStyle() {
    QQuickStyle::setStyle(QStringLiteral("iSpentItControls"));
    QQuickStyle::setFallbackStyle(QStringLiteral("Basic"));
}
