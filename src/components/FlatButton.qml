import QtQuick
import QtQuick.Controls.Basic

// Flat pastel push button: 1px border, zero radius, dark text, no hover effects
// beyond a solid pastel fill change.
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
    color: !enabled ? theme.surfaceAlt
                    : mouse.pressed ? theme.border
                    : danger ? theme.danger
                    : (primary || selected) ? theme.accent
                    : mouse.containsMouse ? theme.surfaceAlt : theme.surface
    border.color: theme.border
    border.width: 1
    radius: 0

    Text {
        id: label
        anchors.centerIn: parent
        text: control.text
        color: control.enabled ? theme.text : theme.textMuted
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
