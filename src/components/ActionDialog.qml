import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Flat modal dialog for confirmations, results and errors. All content is
// drawn with opaque pastel surfaces, 1px borders and zero radius.
Popup {
    id: popup

    property var theme
    property var backend

    readonly property string kind: backend ? backend.dialogKind : ""
    readonly property string dialogTitle: backend ? backend.dialogTitle : ""
    readonly property string dialogMessage: backend ? backend.dialogMessage : ""
    readonly property var dialogFields: backend ? backend.dialogFields : []
    readonly property var dialogWarnings: backend ? backend.dialogWarnings : []
    readonly property var dialogSteps: backend ? backend.dialogSteps : []
    readonly property string dialogLogText: backend ? backend.dialogLogText : ""
    readonly property string dialogErrorText: backend ? backend.dialogErrorText : ""
    readonly property string dialogConfirmLabel: backend ? backend.dialogConfirmLabel : "Confirm"
    readonly property bool dialogHasConfirm: backend ? backend.dialogHasConfirm : false
    readonly property string dialogArchivePath: backend ? backend.dialogArchivePath : ""

    parent: Overlay.overlay
    visible: backend ? backend.dialogOpen : false
    onClosed: {
        if (backend && backend.dialogOpen)
            backend.closeDialog()
    }
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    padding: 0
    width: Math.min(720, parent ? parent.width - 64 : 720)
    height: Math.min(640, parent ? parent.height - 48 : 640)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? Math.round((parent.height - height) / 2) : 0

    Overlay.modal: Rectangle {
        color: popup.theme.surfaceAlt
        radius: 0
    }

    background: Rectangle {
        color: popup.theme.surface
        radius: 0
    }

    contentItem: Rectangle {
        color: popup.theme.surface
        border.color: popup.theme.border
        border.width: 1
        radius: 0
        implicitWidth: 720
        implicitHeight: 640

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 20
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Text {
                    text: popup.dialogTitle
                    color: popup.theme.text
                    font.pixelSize: 18
                    font.bold: true
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Badge {
                    visible: popup.dialogErrorText !== ""
                    theme: popup.theme
                    text: popup.dialogErrorText
                    tone: "danger"
                    Layout.alignment: Qt.AlignVCenter
                }
            }

            Flickable {
                id: bodyFlick
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 120
                clip: true
                contentWidth: width
                contentHeight: bodyColumn.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: FlatScrollBar { theme: popup.theme }

                ColumnLayout {
                    id: bodyColumn
                    width: bodyFlick.width - 14
                    spacing: 10

                    Text {
                        visible: popup.dialogMessage !== ""
                        text: popup.dialogMessage
                        color: popup.theme.text
                        font.pixelSize: 13
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    Repeater {
                        model: popup.dialogFields
                        delegate: ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            Text {
                                text: modelData.label
                                color: popup.theme.textMuted
                                font.pixelSize: 10
                                font.bold: true
                                font.letterSpacing: 0.5
                            }
                            Text {
                                text: modelData.value
                                color: popup.theme.text
                                font.pixelSize: 12
                                font.family: modelData.mono ? "monospace" : Qt.application.font.family
                                wrapMode: Text.WrapAnywhere
                                Layout.fillWidth: true
                            }
                        }
                    }

                    Repeater {
                        model: popup.dialogSteps
                        delegate: Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: stepText.implicitHeight + 12
                            color: popup.theme.surfaceAlt
                            border.color: popup.theme.border
                            border.width: 1
                            radius: 0

                            Text {
                                id: stepText
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                anchors.topMargin: 6
                                text: (modelData.step || "step") + "  $  " + (modelData.command || "")
                                color: popup.theme.text
                                font.pixelSize: 11
                                font.family: "monospace"
                                wrapMode: Text.WrapAnywhere
                            }
                        }
                    }

                    Repeater {
                        model: popup.dialogWarnings
                        delegate: Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: warningText.implicitHeight + 12
                            color: popup.theme.warning
                            border.color: popup.theme.border
                            border.width: 1
                            radius: 0

                            Text {
                                id: warningText
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                anchors.topMargin: 6
                                text: modelData
                                color: popup.theme.text
                                font.pixelSize: 12
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Text {
                    text: "LOGS"
                    color: popup.theme.textMuted
                    font.pixelSize: 10
                    font.bold: true
                    font.letterSpacing: 1
                    Layout.fillWidth: true
                }
                FlatButton {
                    visible: popup.kind === "result" && popup.dialogArchivePath !== ""
                    text: "Open archive"
                    compact: true
                    theme: popup.theme
                    onClicked: popup.backend.openArchive(popup.dialogArchivePath)
                }
                FlatButton {
                    visible: popup.kind === "result" && popup.dialogArchivePath !== ""
                    text: "Open folder"
                    compact: true
                    theme: popup.theme
                    onClicked: popup.backend.openArchiveFolder(popup.dialogArchivePath)
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 120
                color: popup.theme.surfaceAlt
                border.color: popup.theme.border
                border.width: 1
                radius: 0

                Flickable {
                    id: logFlick
                    anchors.fill: parent
                    anchors.margins: 8
                    clip: true
                    contentWidth: width
                    contentHeight: dialogLogEdit.height
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: FlatScrollBar { theme: popup.theme }

                    TextEdit {
                        id: dialogLogEdit
                        width: logFlick.width - 12
                        height: implicitHeight
                        text: popup.dialogLogText
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.WrapAnywhere
                        textFormat: TextEdit.PlainText
                        color: popup.theme.text
                        selectionColor: popup.theme.accent
                        selectedTextColor: popup.theme.text
                        font.family: "monospace"
                        font.pixelSize: 11
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                FlatButton {
                    objectName: "dialogCancelButton"
                    visible: popup.dialogHasConfirm
                    text: popup.kind === "confirm" ? "Cancel" : "Close"
                    compact: false
                    theme: popup.theme
                    onClicked: popup.backend.closeDialog()
                }
                FlatButton {
                    objectName: "dialogConfirmButton"
                    visible: popup.dialogHasConfirm
                    text: popup.dialogConfirmLabel
                    primary: true
                    compact: false
                    theme: popup.theme
                    onClicked: popup.backend.confirmPending()
                }
                FlatButton {
                    objectName: "dialogCloseButton"
                    visible: !popup.dialogHasConfirm
                    text: "Close"
                    primary: true
                    compact: false
                    theme: popup.theme
                    onClicked: popup.backend.closeDialog()
                }
            }
        }
    }
}
