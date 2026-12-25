import QtQuick
import QtQuick.Layouts

// One catalog/local plugin row. Contextual actions are shown based on origin
// and state; Backend still validates every request.
Rectangle {
    id: row

    property var theme
    property string pluginId: ""
    property string pluginName: ""
    property string pluginVersion: ""
    property string pluginDescription: ""
    property string pluginRepo: ""
    property string pluginAuthor: ""
    property string pluginOrigin: "official"
    property string pluginOriginReason: ""
    property string pluginState: "not_installed"
    property bool pluginInstalled: false
    property bool pluginEnabled: false
    property bool pluginBuiltin: false
    property string pluginKind: ""
    property string pluginCategory: ""
    property bool isSelected: false
    property bool actionsEnabled: true

    signal enableRequested()
    signal disableRequested()
    signal deleteRequested()
    signal backupRequested()
    signal detailsRequested()

    readonly property string metaLine: {
        const parts = []
        if (pluginRepo !== "")
            parts.push(pluginRepo)
        if (pluginAuthor !== "")
            parts.push(pluginAuthor)
        if (pluginKind !== "")
            parts.push(pluginKind)
        if (pluginCategory !== "")
            parts.push(pluginCategory)
        if (pluginOriginReason !== "")
            parts.push(pluginOriginReason)
        return parts.join(" · ")
    }

    width: ListView.view ? ListView.view.width : 0
    height: rowContent.implicitHeight + 24
    color: isSelected ? theme.accentSoft : (rowMouse.containsMouse ? theme.surfaceAlt : theme.surface)
    radius: 0

    Rectangle {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 1
        color: row.isSelected ? row.theme.accent : row.theme.border
        radius: 0
    }

    MouseArea {
        id: rowMouse
        anchors.fill: parent
        hoverEnabled: true
        onClicked: row.detailsRequested()
    }

    ColumnLayout {
        id: rowContent
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        anchors.topMargin: 12
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Text {
                text: row.pluginName !== "" ? row.pluginName : row.pluginId
                color: row.theme.text
                font.pixelSize: 15
                font.bold: true
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
            }
            Text {
                visible: row.pluginVersion !== ""
                text: row.pluginVersion !== "" ? "v" + row.pluginVersion : ""
                color: row.theme.textMuted
                font.pixelSize: 12
                Layout.alignment: Qt.AlignVCenter
            }
            Badge {
                theme: row.theme
                text: row.pluginOrigin === "official" ? "Official" : "Custom"
                tone: row.pluginOrigin === "official" ? "info" : "peach"
                Layout.alignment: Qt.AlignVCenter
            }
            Badge {
                visible: row.pluginBuiltin
                theme: row.theme
                text: row.pluginBuiltin ? "Built-in" : ""
                tone: "lavender"
                Layout.alignment: Qt.AlignVCenter
            }
            Badge {
                theme: row.theme
                text: row.pluginState === "enabled" ? "Enabled"
                      : row.pluginState === "disabled" ? "Disabled" : "Not installed"
                tone: row.pluginState === "enabled" ? "success"
                      : row.pluginState === "disabled" ? "warning" : "neutral"
                Layout.alignment: Qt.AlignVCenter
            }
        }

        Text {
            visible: row.pluginDescription !== ""
            text: row.pluginDescription
            color: row.theme.textMuted
            font.pixelSize: 12
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        Text {
            visible: row.metaLine !== ""
            text: row.metaLine
            color: row.theme.textMuted
            font.pixelSize: 11
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        Flow {
            Layout.fillWidth: true
            spacing: 6

            FlatButton {
                objectName: "details_" + row.pluginId
                text: "Details"
                compact: true
                theme: row.theme
                onClicked: row.detailsRequested()
            }
            FlatButton {
                objectName: "enable_" + row.pluginId
                visible: !row.pluginEnabled
                text: row.pluginOrigin === "official" && !row.pluginInstalled ? "Install & enable" : "Enable"
                compact: true
                primary: true
                enabled: row.actionsEnabled
                theme: row.theme
                onClicked: row.enableRequested()
            }
            FlatButton {
                objectName: "disable_" + row.pluginId
                visible: row.pluginEnabled
                text: "Disable"
                compact: true
                enabled: row.actionsEnabled
                theme: row.theme
                onClicked: row.disableRequested()
            }
            FlatButton {
                objectName: "backup_" + row.pluginId
                visible: row.pluginInstalled && !row.pluginBuiltin
                text: "Back up"
                compact: true
                enabled: row.actionsEnabled
                theme: row.theme
                onClicked: row.backupRequested()
            }
            FlatButton {
                objectName: "delete_" + row.pluginId
                visible: row.pluginOrigin === "custom" && row.pluginInstalled && !row.pluginBuiltin
                text: "Delete"
                compact: true
                danger: true
                enabled: row.actionsEnabled
                theme: row.theme
                onClicked: row.deleteRequested()
            }
        }
    }
}
