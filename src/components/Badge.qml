import QtQuick

// Flat rectangular status/origin badge with a 1px border and zero radius.
Rectangle {
    id: badge

    property var theme
    property string text: ""
    property string tone: "neutral"

    function toneColor() {
        if (tone === "success")
            return theme.success
        if (tone === "warning")
            return theme.warning
        if (tone === "danger")
            return theme.danger
        if (tone === "info")
            return theme.info
        if (tone === "lavender")
            return theme.lavender
        if (tone === "peach")
            return theme.peach
        if (tone === "accent")
            return theme.accentSoft
        return theme.surfaceAlt
    }

    implicitWidth: badgeText.implicitWidth + 14
    implicitHeight: 20
    color: toneColor()
    border.color: theme.border
    border.width: 1
    radius: 0

    Text {
        id: badgeText
        anchors.centerIn: parent
        text: badge.text
        color: badge.theme.text
        font.pixelSize: 10
        font.bold: true
        font.letterSpacing: 0.2
    }
}
