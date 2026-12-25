import QtQuick

// Flat themed push button: 1px border, zero radius, readable caption on any
// theme accent, and solid state fills with no gradients or shadows.
Rectangle {
    id: control

    property var theme
    property string text: ""
    property bool primary: false
    property bool danger: false
    property bool compact: false
    property bool selected: false
    signal clicked()

    implicitWidth: Math.max(compact ? 44 : 64, label.implicitWidth + (compact ? 18 : 26))
    implicitHeight: compact ? 26 : 32
    readonly property bool accentFill: (primary || selected) && !danger
    color: !enabled ? theme.surfaceAlt
                    : mouse.pressed ? (accentFill ? theme.accentSoft : theme.border)
                    : danger ? theme.danger
                    : accentFill ? theme.accent
                    : mouse.containsMouse ? theme.surfaceAlt : theme.surface
    border.color: accentFill ? theme.accent : theme.border
    border.width: 1
    radius: 0

    Text {
        id: label
        anchors.centerIn: parent
        text: control.text
        color: !control.enabled ? theme.textMuted
               : (control.accentFill && !mouse.pressed) ? theme.accentForeground
               : theme.text
        font.pixelSize: control.compact ? 12 : 13
        font.bold: control.primary || control.selected || control.danger
        elide: Text.ElideNone
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        enabled: control.enabled
        cursorShape: Qt.PointingHandCursor
        onClicked: control.clicked()
    }
}
