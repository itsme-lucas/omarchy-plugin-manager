import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "components"

ApplicationWindow {
    id: root

    property var backend: null
    // Injected by main.cpp from the live Omarchy theme. The fallback keeps
    // Main.qml loadable on its own (for tests/previews outside Omarchy).
    property var appTheme: null
    readonly property var fallbackTheme: ({
        background: "#F4EFE4",
        surface: "#FCFAF4",
        surfaceAlt: "#EAE3D4",
        border: "#C7BDA9",
        text: "#1E2430",
        textMuted: "#565E6E",
        accent: "#81A1C1",
        accentForeground: "#101418",
        accentSoft: "#DCE4EC",
        success: "#CDE5CE",
        warning: "#F3E3AE",
        danger: "#F2C9C4",
        info: "#CFE0EC",
        lavender: "#E1D5EE",
        peach: "#F5D8C4"
    })
    readonly property var theme: root.appTheme && root.appTheme.palette ? root.appTheme.palette : root.fallbackTheme
    readonly property var counts: root.backend ? root.backend.counts : ({})
    readonly property var selected: root.backend ? root.backend.selectedPlugin : ({})
    property int currentView: 0
    property bool helpOpen: false
    readonly property bool modalOpen: (root.backend ? root.backend.dialogOpen : false) || root.helpOpen

    width: 1280
    height: 820
    minimumWidth: 960
    minimumHeight: 620
    visible: true
    title: "Omarchy Plugin Manager"
    color: root.theme.background

    function detailRows() {
        const p = root.selected
        if (!p || !p.id)
            return []
        const rows = []
        function add(label, value, mono) {
            if (value === undefined || value === null)
                return
            const text = String(value)
            if (text === "")
                return
            rows.push({ label: label, value: text, mono: !!mono })
        }
        function yesNo(value) {
            return value ? "yes" : "no"
        }
        add("Origin", (p.origin || "") + (p.originReason ? " (" + p.originReason + ")" : ""))
        add("State", p.state)
        add("Installed", yesNo(p.installed))
        add("Enabled", yesNo(p.enabled))
        add("Active", yesNo(p.active))
        add("Version", p.version || p.catalogVersion)
        add("Catalog version", p.catalogVersion && p.catalogVersion !== p.version ? p.catalogVersion : "")
        add("Catalog listed", yesNo(p.catalogListed))
        add("Author", p.author)
        add("Kind", p.kind)
        add("Kinds", (p.kinds || []).join(", "))
        add("Category", p.category)
        add("License", p.license)
        add("Tags", (p.tags || []).join(", "))
        add("Stars", p.stars ? String(p.stars) : "")
        add("Repo", p.repo, true)
        add("Path", p.path, true)
        add("Symlink", p.isSymlink ? "yes -> " + (p.symlinkTarget || "") : "", true)
        add("Git remote", p.gitRemote, true)
        add("Manifest", p.manifestPath, true)
        add("Built-in", yesNo(p.builtin))
        add("Protected", yesNo(p.protected))
        add("Can disable", yesNo(p.canDisable))
        add("Web install available", yesNo(p.installAvailable))
        add("Install URL", p.installUrl, true)
        add("Install command", p.installCommand, true)
        add("Source type", p.sourceType)
        add("Discovered", yesNo(p.discovered))
        add("Cloned from", p.clonedFrom)
        add("Updated", p.updatedAt)
        add("Description", p.description)
        return rows
    }

    function shortcutRows() {
        return [
            { keys: "Ctrl+R", action: "Refresh the catalog and local plugins (refresh from network)" },
            { keys: "1", action: "Show the Catalog view" },
            { keys: "2", action: "Show the History view" },
            { keys: "/", action: "Focus the search field (Catalog view)" },
            { keys: "?  or  F1", action: "Show this keyboard shortcuts panel" },
            { keys: "Esc", action: "Close the dialog or this shortcuts panel" },
            { keys: "Ctrl+Q", action: "Quit Omarchy Plugin Manager" }
        ]
    }

    Shortcut {
        sequence: "Ctrl+R"
        enabled: !root.modalOpen && root.backend !== null && !root.backend.refreshing && !root.backend.actionBusy
        onActivated: root.backend.refresh()
    }
    Shortcut {
        sequence: "1"
        enabled: !root.modalOpen && !searchInput.activeFocus
        onActivated: root.currentView = 0
    }
    Shortcut {
        sequence: "2"
        enabled: !root.modalOpen && !searchInput.activeFocus
        onActivated: root.currentView = 1
    }
    Shortcut {
        sequence: "/"
        enabled: !root.modalOpen && !searchInput.activeFocus
        onActivated: {
            root.currentView = 0
            searchInput.forceActiveFocus()
            searchInput.selectAll()
        }
    }
    Shortcut {
        sequence: "Escape"
        enabled: root.backend !== null && (root.backend.dialogOpen || root.helpOpen)
        onActivated: {
            if (root.backend.dialogOpen)
                root.backend.closeDialog()
            else
                root.helpOpen = false
        }
    }
    Shortcut {
        sequence: "?"
        enabled: !root.modalOpen && !searchInput.activeFocus
        onActivated: root.helpOpen = true
    }
    Shortcut {
        sequence: "F1"
        enabled: !root.modalOpen
        onActivated: root.helpOpen = true
    }
    Shortcut {
        sequence: "Ctrl+Q"
        onActivated: Qt.quit()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header -------------------------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 64
            color: root.theme.surface
            radius: 0

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: root.theme.border
                radius: 0
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                spacing: 12

                Image {
                    source: "qrc:/omarchy-plugin-manager.svg"
                    sourceSize.width: 36
                    sourceSize.height: 36
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 36
                    Layout.alignment: Qt.AlignVCenter
                }
                ColumnLayout {
                    spacing: 1
                    Layout.alignment: Qt.AlignVCenter
                    Text {
                        text: "Omarchy Plugin Manager"
                        color: root.theme.text
                        font.pixelSize: 19
                        font.bold: true
                    }
                    Text {
                        text: "Official catalog, custom local plugins, origins and backups"
                        color: root.theme.textMuted
                        font.pixelSize: 12
                    }
                }
                Item { Layout.fillWidth: true }
                Text {
                    visible: root.width >= 1140
                    text: (root.counts.total || 0) + " plugins · "
                          + (root.counts.installed || 0) + " installed · "
                          + (root.counts.enabled || 0) + " enabled · "
                          + (root.counts.custom || 0) + " custom"
                    color: root.theme.text
                    font.pixelSize: 12
                    Layout.alignment: Qt.AlignVCenter
                }
                Badge {
                    visible: root.backend !== null && (root.backend.loading || root.backend.refreshing || root.backend.actionBusy)
                    theme: root.theme
                    text: root.backend === null ? ""
                          : root.backend.actionBusy ? "Working…"
                          : root.backend.loading ? "Loading…" : "Refreshing…"
                    tone: "info"
                    Layout.alignment: Qt.AlignVCenter
                }
                FlatButton {
                    objectName: "refreshButton"
                    text: "Refresh"
                    theme: root.theme
                    enabled: root.backend !== null && !root.backend.refreshing && !root.backend.actionBusy
                    Layout.alignment: Qt.AlignVCenter
                    onClicked: root.backend.refresh()
                }
            }
        }

        // Tabs ---------------------------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: root.theme.surfaceAlt
            radius: 0

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: root.theme.border
                radius: 0
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                spacing: 8

                FlatButton {
                    objectName: "catalogTab"
                    text: "Catalog (" + (root.counts.total || 0) + ")"
                    selected: root.currentView === 0
                    theme: root.theme
                    Layout.alignment: Qt.AlignVCenter
                    onClicked: root.currentView = 0
                }
                FlatButton {
                    objectName: "historyTab"
                    text: "History (" + (root.backend ? root.backend.history.length : 0) + ")"
                    selected: root.currentView === 1
                    theme: root.theme
                    Layout.alignment: Qt.AlignVCenter
                    onClicked: root.currentView = 1
                }
                Item { Layout.fillWidth: true }
                Text {
                    visible: root.width >= 1050
                    text: "Ctrl+R Refresh  ·  1/2 Views  ·  / Search  ·  ? Shortcuts"
                    color: root.theme.textMuted
                    font.pixelSize: 11
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        }

        // Main content -------------------------------------------------------
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: root.currentView

            // Catalog view ---------------------------------------------------
            RowLayout {
                spacing: 0
                Layout.fillWidth: true
                Layout.fillHeight: true

                ColumnLayout {
                    spacing: 0
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    // Filters
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: filterColumn.implicitHeight + 20
                        color: root.theme.surface
                        radius: 0

                        Rectangle {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: 1
                            color: root.theme.border
                            radius: 0
                        }

                        ColumnLayout {
                            id: filterColumn
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.leftMargin: 16
                            anchors.rightMargin: 16
                            anchors.topMargin: 10
                            spacing: 8

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Rectangle {
                                    Layout.preferredWidth: 280
                                    Layout.maximumWidth: 360
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 32
                                    color: root.theme.surfaceAlt
                                    border.color: searchInput.activeFocus ? root.theme.text : root.theme.border
                                    border.width: 1
                                    radius: 0

                                    TextInput {
                                        id: searchInput
                                        objectName: "searchField"
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        verticalAlignment: TextInput.AlignVCenter
                                        color: root.theme.text
                                        selectionColor: root.theme.accent
                                        selectedTextColor: root.theme.accentForeground
                                        font.pixelSize: 13
                                        clip: true
                                        selectByMouse: true
                                        text: root.backend ? root.backend.searchText : ""
                                        onTextChanged: {
                                            if (root.backend && text !== root.backend.searchText)
                                                root.backend.setSearchText(text)
                                        }
                                        Text {
                                            anchors.fill: parent
                                            visible: searchInput.text.length === 0
                                            text: "Search plugins…  (/)"
                                            color: root.theme.textMuted
                                            font.pixelSize: 13
                                            verticalAlignment: Text.AlignVCenter
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                FlatButton {
                                    objectName: "originAll"
                                    text: "All origins"
                                    compact: true
                                    selected: root.backend !== null && root.backend.originFilter === "all"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.originFilter = "all"
                                }
                                FlatButton {
                                    objectName: "originOfficial"
                                    text: "Official (Web) " + (root.counts.official || 0)
                                    compact: true
                                    selected: root.backend !== null && root.backend.originFilter === "official"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.originFilter = "official"
                                }
                                FlatButton {
                                    objectName: "originCustom"
                                    text: "Custom (Local) " + (root.counts.custom || 0)
                                    compact: true
                                    selected: root.backend !== null && root.backend.originFilter === "custom"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.originFilter = "custom"
                                }
                                Item { Layout.fillWidth: true }
                                FlatButton {
                                    objectName: "clearFiltersButton"
                                    visible: root.backend !== null
                                             && (root.backend.searchText !== ""
                                                 || root.backend.originFilter !== "all"
                                                 || root.backend.stateFilter !== "all")
                                    text: "Clear filters"
                                    compact: true
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.clearFilters()
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Text {
                                    text: "State:"
                                    color: root.theme.textMuted
                                    font.pixelSize: 12
                                    Layout.alignment: Qt.AlignVCenter
                                }
                                FlatButton {
                                    objectName: "stateAll"
                                    text: "All"
                                    compact: true
                                    selected: root.backend !== null && root.backend.stateFilter === "all"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.stateFilter = "all"
                                }
                                FlatButton {
                                    objectName: "stateEnabled"
                                    text: "Enabled " + (root.counts.enabled || 0)
                                    compact: true
                                    selected: root.backend !== null && root.backend.stateFilter === "enabled"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.stateFilter = "enabled"
                                }
                                FlatButton {
                                    objectName: "stateDisabled"
                                    text: "Disabled " + (root.counts.disabled || 0)
                                    compact: true
                                    selected: root.backend !== null && root.backend.stateFilter === "disabled"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.stateFilter = "disabled"
                                }
                                FlatButton {
                                    objectName: "stateNotInstalled"
                                    text: "Not Installed " + (root.counts.notInstalled || 0)
                                    compact: true
                                    selected: root.backend !== null && root.backend.stateFilter === "not_installed"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.stateFilter = "not_installed"
                                }
                                FlatButton {
                                    objectName: "stateCustom"
                                    text: "Custom Local " + (root.counts.customLocal || 0)
                                    compact: true
                                    selected: root.backend !== null && root.backend.stateFilter === "custom"
                                    theme: root.theme
                                    Layout.alignment: Qt.AlignVCenter
                                    onClicked: root.backend.stateFilter = "custom"
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    objectName: "visibleCount"
                                    text: "Showing " + (root.backend ? root.backend.visibleCount : 0)
                                          + " of " + (root.counts.total || 0)
                                    color: root.theme.textMuted
                                    font.pixelSize: 12
                                    Layout.alignment: Qt.AlignVCenter
                                }
                            }
                        }
                    }

                    // Load error banner
                    Rectangle {
                        visible: root.backend !== null && root.backend.errorText !== ""
                        Layout.fillWidth: true
                        implicitHeight: errorRow.implicitHeight + 16
                        color: root.theme.danger
                        radius: 0

                        RowLayout {
                            id: errorRow
                            anchors.fill: parent
                            anchors.leftMargin: 16
                            anchors.rightMargin: 16
                            anchors.topMargin: 8
                            anchors.bottomMargin: 8
                            spacing: 8

                            Text {
                                text: root.backend ? root.backend.errorText : ""
                                color: root.theme.text
                                font.pixelSize: 13
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter
                            }
                            FlatButton {
                                objectName: "retryButton"
                                text: "Retry"
                                compact: true
                                theme: root.theme
                                enabled: root.backend !== null && !root.backend.refreshing
                                Layout.alignment: Qt.AlignVCenter
                                onClicked: root.backend.refresh()
                            }
                        }
                    }

                    // Catalog warning / offline notice banner
                    Rectangle {
                        visible: root.backend !== null && root.backend.errorText === ""
                                 && root.backend.noticeText !== ""
                        Layout.fillWidth: true
                        implicitHeight: noticeText.implicitHeight + 16
                        color: root.theme.warning
                        radius: 0

                        Text {
                            id: noticeText
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.leftMargin: 16
                            anchors.rightMargin: 16
                            anchors.topMargin: 8
                            text: root.backend ? root.backend.noticeText : ""
                            color: root.theme.text
                            font.pixelSize: 12
                            wrapMode: Text.WordWrap
                            maximumLineCount: 4
                            elide: Text.ElideRight
                        }
                    }

                    // Plugin list + empty state
                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: pluginList
                            objectName: "pluginList"
                            anchors.fill: parent
                            clip: true
                            model: root.backend ? root.backend.pluginModel : null
                            spacing: 0
                            cacheBuffer: 600
                            boundsBehavior: Flickable.StopAtBounds
                            ScrollBar.vertical: FlatScrollBar { theme: root.theme }

                            delegate: PluginRow {
                                width: pluginList.width
                                theme: root.theme
                                actionsEnabled: root.backend !== null && !root.backend.actionBusy && !root.backend.loading
                                pluginId: model.id || ""
                                pluginName: model.name || ""
                                pluginVersion: model.version || ""
                                pluginDescription: model.description || ""
                                pluginRepo: model.repo || ""
                                pluginAuthor: model.author || ""
                                pluginOrigin: model.origin || "official"
                                pluginOriginReason: model.originReason || ""
                                pluginState: model.state || "not_installed"
                                pluginInstalled: model.installed || false
                                pluginEnabled: model.enabled || false
                                pluginBuiltin: model.builtin || false
                                pluginKind: model.kind || ""
                                pluginCategory: model.category || ""
                                isSelected: root.selected.id === model.id
                                onDetailsRequested: root.backend.selectPlugin(model.id)
                                onEnableRequested: root.backend.requestEnable(model.id)
                                onDisableRequested: root.backend.requestDisable(model.id)
                                onDeleteRequested: root.backend.requestDelete(model.id)
                                onBackupRequested: root.backend.requestBackup(model.id)
                            }
                        }

                        ColumnLayout {
                            visible: root.backend !== null && root.backend.visibleCount === 0
                            anchors.centerIn: parent
                            spacing: 10
                            width: Math.min(460, parent.width - 48)

                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: root.backend === null ? ""
                                      : root.backend.loading ? "Loading plugins…"
                                      : root.backend.errorText !== "" ? "Could not load plugins"
                                      : "No plugins match the current filters."
                                color: root.theme.text
                                font.pixelSize: 15
                                font.bold: true
                                horizontalAlignment: Text.AlignHCenter
                            }
                            Text {
                                visible: root.backend !== null && !root.backend.loading && root.backend.errorText === ""
                                Layout.fillWidth: true
                                text: "Try clearing the search or choosing a different origin or state filter."
                                color: root.theme.textMuted
                                font.pixelSize: 12
                                wrapMode: Text.WordWrap
                                horizontalAlignment: Text.AlignHCenter
                            }
                            FlatButton {
                                Layout.alignment: Qt.AlignHCenter
                                visible: root.backend !== null && !root.backend.loading
                                         && (root.backend.searchText !== ""
                                             || root.backend.originFilter !== "all"
                                             || root.backend.stateFilter !== "all")
                                text: "Clear filters"
                                compact: true
                                theme: root.theme
                                onClicked: root.backend.clearFilters()
                            }
                        }
                    }
                }

                // Sidebar: details + logs/errors
                Rectangle {
                    Layout.preferredWidth: 360
                    Layout.fillHeight: true
                    color: root.theme.surface
                    border.color: root.theme.border
                    border.width: 0
                    radius: 0

                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 1
                        color: root.theme.border
                        radius: 0
                    }

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10

                        Text {
                            text: "PLUGIN DETAILS"
                            color: root.theme.textMuted
                            font.pixelSize: 11
                            font.bold: true
                            font.letterSpacing: 1
                        }

                        Rectangle {
                            visible: root.selected.id !== undefined && root.selected.id !== ""
                            Layout.fillWidth: true
                            Layout.preferredHeight: 280
                            color: root.theme.surfaceAlt
                            border.color: root.theme.border
                            border.width: 1
                            radius: 0

                            Flickable {
                                id: detailFlick
                                anchors.fill: parent
                                anchors.margins: 10
                                clip: true
                                contentWidth: width
                                contentHeight: detailColumn.implicitHeight
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: FlatScrollBar { theme: root.theme }

                                ColumnLayout {
                                    id: detailColumn
                                    width: detailFlick.width - 14
                                    spacing: 4

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        Text {
                                            text: root.selected.name || root.selected.id || ""
                                            color: root.theme.text
                                            font.pixelSize: 15
                                            font.bold: true
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }
                                        Badge {
                                            theme: root.theme
                                            text: root.selected.origin === "official" ? "Official" : "Custom"
                                            tone: root.selected.origin === "official" ? "info" : "peach"
                                        }
                                    }
                                    Text {
                                        text: root.selected.id || ""
                                        color: root.theme.textMuted
                                        font.pixelSize: 11
                                        font.family: "monospace"
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }

                                    Repeater {
                                        model: root.detailRows()
                                        delegate: RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Text {
                                                text: modelData.label
                                                color: root.theme.textMuted
                                                font.pixelSize: 11
                                                Layout.preferredWidth: 92
                                                Layout.alignment: Qt.AlignTop
                                            }
                                            Text {
                                                text: modelData.value
                                                color: root.theme.text
                                                font.pixelSize: 11
                                                font.family: modelData.mono ? "monospace" : Qt.application.font.family
                                                wrapMode: Text.WrapAnywhere
                                                Layout.fillWidth: true
                                                Layout.alignment: Qt.AlignTop
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Text {
                            visible: root.selected.id === undefined || root.selected.id === ""
                            text: "Select a plugin row to inspect its origin, state, paths, repository and metadata."
                            color: root.theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                text: "LOGS & ERRORS"
                                color: root.theme.textMuted
                                font.pixelSize: 11
                                font.bold: true
                                font.letterSpacing: 1
                                Layout.fillWidth: true
                            }
                            Text {
                                text: "last operation"
                                color: root.theme.textMuted
                                font.pixelSize: 10
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: 120
                            color: root.theme.background
                            border.color: root.theme.border
                            border.width: 1
                            radius: 0

                            Flickable {
                                id: logFlickable
                                anchors.fill: parent
                                anchors.margins: 8
                                clip: true
                                contentWidth: width
                                contentHeight: logEdit.height
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: FlatScrollBar { theme: root.theme }

                                TextEdit {
                                    id: logEdit
                                    objectName: "logPanel"
                                    width: logFlickable.width - 12
                                    height: implicitHeight
                                    text: root.backend ? root.backend.logText : ""
                                    readOnly: true
                                    selectByMouse: true
                                    wrapMode: TextEdit.WrapAnywhere
                                    textFormat: TextEdit.PlainText
                                    color: root.theme.text
                                    selectionColor: root.theme.accent
                                    selectedTextColor: root.theme.accentForeground
                                    font.family: "monospace"
                                    font.pixelSize: 11
                                }
                            }
                        }
                    }
                }
            }

            // History view ---------------------------------------------------
            ColumnLayout {
                spacing: 0
                Layout.fillWidth: true
                Layout.fillHeight: true

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 50
                    color: root.theme.surface
                    radius: 0

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: 1
                        color: root.theme.border
                        radius: 0
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 16
                        anchors.rightMargin: 16
                        spacing: 10

                        Text {
                            text: "Activity history"
                            color: root.theme.text
                            font.pixelSize: 15
                            font.bold: true
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Text {
                            text: "newest first · " + (root.backend ? root.backend.history.length : 0) + " events"
                            color: root.theme.textMuted
                            font.pixelSize: 12
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Item { Layout.fillWidth: true }
                        FlatButton {
                            objectName: "openBackupsButton"
                            text: "Open backups folder"
                            compact: true
                            theme: root.theme
                            Layout.alignment: Qt.AlignVCenter
                            onClicked: root.backend.openBackupsFolder()
                        }
                    }
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ListView {
                        id: historyList
                        objectName: "historyList"
                        anchors.fill: parent
                        clip: true
                        model: root.backend ? root.backend.history : []
                        spacing: 0
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: FlatScrollBar { theme: root.theme }

                        delegate: HistoryRow {
                            width: historyList.width
                            theme: root.theme
                            actionsEnabled: root.backend !== null && !root.backend.actionBusy
                            eventTimestamp: modelData.timestamp || ""
                            pluginId: modelData.pluginId || ""
                            pluginName: modelData.pluginName || ""
                            eventOrigin: modelData.origin || ""
                            eventAction: modelData.action || ""
                            eventStatus: modelData.status || ""
                            eventVersion: modelData.version || ""
                            archivePath: modelData.backupArchive || ""
                            eventError: modelData.error || ""
                            eventDetail: modelData.detail || ""
                            onOpenBackupRequested: root.backend.openArchive(archivePath)
                            onOpenFolderRequested: root.backend.openArchiveFolder(archivePath)
                            onReenableRequested: root.backend.requestReenable(pluginId)
                        }
                    }

                    ColumnLayout {
                        visible: root.backend !== null && root.backend.history.length === 0
                        anchors.centerIn: parent
                        spacing: 8
                        width: Math.min(460, parent.width - 48)

                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: "No history yet"
                            color: root.theme.text
                            font.pixelSize: 15
                            font.bold: true
                        }
                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            text: "Enable, disable, back up, delete or restore a plugin and the event will appear here."
                            color: root.theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }
        }

        // Footer -------------------------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 28
            color: root.theme.surfaceAlt
            radius: 0

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: root.theme.border
                radius: 0
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                spacing: 12

                Text {
                    text: "Ctrl+R Refresh  ·  1 Catalog  ·  2 History  ·  / Search  ·  ? Shortcuts  ·  Ctrl+Q Quit"
                    color: root.theme.textMuted
                    font.pixelSize: 11
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                }
                Text {
                    objectName: "statusText"
                    text: root.backend ? root.backend.statusText : ""
                    color: root.theme.text
                    font.pixelSize: 11
                    elide: Text.ElideLeft
                    horizontalAlignment: Text.AlignRight
                    Layout.maximumWidth: 460
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        }
    }

    ActionDialog {
        id: actionDialog
        objectName: "actionDialog"
        theme: root.theme
        backend: root.backend
    }

    // Keyboard shortcuts overlay ---------------------------------------------
    Popup {
        id: helpPopup
        objectName: "shortcutsOverlay"
        parent: Overlay.overlay
        property var theme: root.theme
        visible: root.helpOpen
        onClosed: root.helpOpen = false
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        padding: 0
        width: Math.min(560, parent ? parent.width - 64 : 560)
        height: Math.min(480, parent ? parent.height - 48 : 480)
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? Math.round((parent.height - height) / 2) : 0

        Overlay.modal: Rectangle {
            color: root.theme.surfaceAlt
            radius: 0
        }

        background: Rectangle {
            color: root.theme.surface
            radius: 0
        }

        contentItem: Rectangle {
            color: root.theme.surface
            border.color: root.theme.border
            border.width: 1
            radius: 0

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 20
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Text {
                        text: "Keyboard shortcuts"
                        color: root.theme.text
                        font.pixelSize: 18
                        font.bold: true
                        Layout.fillWidth: true
                    }
                    FlatButton {
                        objectName: "shortcutsCloseButton"
                        text: "Close"
                        compact: true
                        theme: root.theme
                        onClicked: root.helpOpen = false
                    }
                }

                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: width
                    contentHeight: shortcutColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: FlatScrollBar { theme: root.theme }

                    ColumnLayout {
                        id: shortcutColumn
                        width: parent.width - 14
                        spacing: 8

                        Repeater {
                            model: root.shortcutRows()
                            delegate: RowLayout {
                                Layout.fillWidth: true
                                spacing: 12

                                Text {
                                    text: modelData.keys
                                    color: root.theme.text
                                    font.pixelSize: 12
                                    font.bold: true
                                    font.family: "monospace"
                                    Layout.preferredWidth: 120
                                    Layout.alignment: Qt.AlignTop
                                }
                                Text {
                                    text: modelData.action
                                    color: root.theme.textMuted
                                    font.pixelSize: 12
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                    Layout.alignment: Qt.AlignTop
                                }
                            }
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: "Single-key shortcuts are disabled while typing in search or while a dialog is open. Escape closes dialogs and this panel."
                    color: root.theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
