import QtQuick
import QtQuick.Controls.Basic

// Custom flat scrollbar: solid pastel track/thumb, 1px look, zero radius.
ScrollBar {
    id: bar

    property var theme

    padding: 0
    minimumSize: 0.06

    contentItem: Rectangle {
        implicitWidth: 10
        implicitHeight: 10
        color: bar.pressed ? bar.theme.text : bar.theme.border
        radius: 0
    }

    background: Rectangle {
        implicitWidth: 10
        implicitHeight: 10
        color: bar.theme.surfaceAlt
        radius: 0
    }
}
