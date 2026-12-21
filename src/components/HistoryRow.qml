import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// One activity-history event, newest first. Offers opening the backup archive
// or its folder and a one-click "Use again" plan that always asks for
// confirmation before changing anything.
Rectangle {
    id: row

    property var theme
    property string eventTimestamp: ""
    property string pluginId: ""
    property string pluginName: ""
    property string eventOrigin: ""
    property string eventAction: ""
    property string eventStatus: ""
    property string eventVersion: ""
    property string archivePath: ""
    property string eventError: ""
    property string eventDetail: ""
    property bool actionsEnabled: true

    signal openBackupRequested()
    signal openFolderRequested()
    signal reenableRequested()

    function actionLabel(action) {
        if (action === "installed")
            return "Installed"
        if (action === "enabled")
            return "Enabled"
        if (action === "disabled_and_uninstalled")
            return "Disabled & uninstalled"
        if (action === "disabled_local")
            return "Disabled (files kept)"
        if (action === "disabled_builtin")
            return "Disabled (built-in)"
        if (action === "backed_up_and_deleted")
            return "Backed up & deleted"
        if (action === "backed_up")
            return "Backed up"
        if (action === "restored")
            return "Restored"
        return action
    }

    width: ListView.view ? ListView.view.width : 0
    height: rowContent.implicitHeight + 24
    color: rowMouse.containsMouse ? theme.surfaceAlt : theme.surface
    radius: 0

    Rectangle {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: 1
        color: row.theme.border
        radius: 0
    }

    MouseArea {
        id: rowMouse
        anchors.fill: parent
        hoverEnabled: true
        propagateComposedEvents: true
        onClicked: function(mouse) { mouse.accepted = false }
    }

    ColumnLayout {
        id: rowContent
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        anchors.topMargin: 12
        spacing: 5

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Badge {
                theme: row.theme
                text: row.actionLabel(row.eventAction)
                tone: row.eventAction === "backed_up_and_deleted" ? "warning"
                      : row.eventAction === "restored" || row.eventAction === "enabled"
                        || row.eventAction === "installed" ? "success" : "info"
                Layout.alignment: Qt.AlignVCenter
            }
            Badge {
                theme: row.theme
                text: row.eventStatus === "failed" ? "Failed" : "Success"
                tone: row.eventStatus === "failed" ? "danger" : "success"
                Layout.alignment: Qt.AlignVCenter
            }
            Badge {
                theme: row.theme
                text: row.eventOrigin === "official" ? "Official" : "Custom"
                tone: row.eventOrigin === "official" ? "info" : "peach"
                Layout.alignment: Qt.AlignVCenter
            }
            Text {
                text: row.pluginName !== "" ? row.pluginName : row.pluginId
                color: row.theme.text
                font.pixelSize: 14
                font.bold: true
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
            }
            Text {
                visible: row.eventVersion !== ""
                text: row.eventVersion !== "" ? "v" + row.eventVersion : ""
                color: row.theme.textMuted
                font.pixelSize: 12
                Layout.alignment: Qt.AlignVCenter
            }
        }

        Text {
            text: "Plugin: " + (row.pluginName !== "" ? row.pluginName : row.pluginId)
                  + "  ·  ID: " + row.pluginId
            color: row.theme.textMuted
            font.pixelSize: 11
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        Text {
            text: "Time: " + row.eventTimestamp
            color: row.theme.textMuted
            font.pixelSize: 11
            font.family: "monospace"
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        Text {
            visible: row.eventDetail !== ""
            text: row.eventDetail
            color: row.theme.textMuted
            font.pixelSize: 12
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        Rectangle {
            visible: row.eventError !== ""
            Layout.fillWidth: true
            implicitHeight: errorText.implicitHeight + 14
            color: row.theme.danger
            border.color: row.theme.border
            border.width: 1
            radius: 0

            Text {
                id: errorText
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                anchors.topMargin: 7
                text: "Error: " + row.eventError
                color: row.theme.text
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }
        }

        Text {
            visible: row.archivePath !== ""
            text: "Backup archive: " + row.archivePath
            color: row.theme.text
            font.pixelSize: 11
            font.family: "monospace"
            wrapMode: Text.WrapAnywhere
            Layout.fillWidth: true
        }

        Flow {
            Layout.fillWidth: true
            spacing: 6

            FlatButton {
                objectName: "openBackup_" + row.pluginId + "_" + row.eventAction
                visible: row.archivePath !== ""
                text: "Open backup file"
                compact: true
                enabled: row.actionsEnabled
                theme: row.theme
                onClicked: row.openBackupRequested()
            }
            FlatButton {
                objectName: "openBackupFolder_" + row.pluginId + "_" + row.eventAction
                visible: row.archivePath !== ""
                text: "Open backup folder"
                compact: true
                enabled: row.actionsEnabled
                theme: row.theme
                onClicked: row.openFolderRequested()
            }
            FlatButton {
                objectName: "useAgain_" + row.pluginId + "_" + row.eventAction
                text: "Use again / Re-enable"
                compact: true
                primary: true
                enabled: row.actionsEnabled
                theme: row.theme
                onClicked: row.reenableRequested()
            }
        }
    }
}
