import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// Popup for the Omarchy Plugin Manager bar widget. It checks whether the
// desktop app/CLI are installed, shows live plugin counts from the Omarchy
// shell, launches the app, or runs the bundled build-and-install script in a
// floating terminal when the app is still missing.
Panel {
  id: root
  moduleName: "io.github.itsme-lucas.omarchy-plugin-manager"
  manageIpc: false

  property var anchorItem: null
  property var hostWidget: null
  readonly property var barIdentity: hostWidget || root
  readonly property string contentFontFamily: bar ? bar.fontFamily : Style.font.family

  property bool appInstalled: false
  property string appPath: ""
  property bool checking: false
  property bool countsAvailable: false
  property int installedCount: 0
  property int enabledCount: 0

  readonly property string buildScript: decodeURIComponent(
    String(Qt.resolvedUrl("bin/build-app")).replace(/^file:\/\//, ""))

  function open() {
    refresh()
    root.controller.show()
  }

  function close() {
    root.controller.hide()
  }

  function toggle() {
    if (root.opened) root.close()
    else root.open()
  }

  function switchPanel(direction) {
    if (root.bar && typeof root.bar.switchPanelFrom === "function")
      return root.bar.switchPanelFrom(root.barIdentity, direction)
    return false
  }

  function refresh() {
    if (!probeProc.running) {
      root.checking = true
      probeProc.running = true
    }
    if (!listProc.running)
      listProc.running = true
  }

  function shellQuote(value) {
    return "'" + String(value).replace(/'/g, "'\\''") + "'"
  }

  function launchApp() {
    if (!root.appInstalled) return
    root.close()
    Quickshell.execDetached([root.appPath || "omarchy-plugin-manager"])
  }

  function buildApp() {
    root.close()
    Quickshell.execDetached([
      "omarchy-launch-floating-terminal-with-presentation",
      "bash " + root.shellQuote(root.buildScript)
    ])
  }

  function primaryAction() {
    if (root.appInstalled) root.launchApp()
    else root.buildApp()
  }

  Process {
    id: probeProc
    command: ["sh", "-c", "command -v omarchy-plugin-manager 2>/dev/null || [ ! -x \"$HOME/.local/bin/omarchy-plugin-manager\" ] || printf '%s\\n' \"$HOME/.local/bin/omarchy-plugin-manager\""]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        var found = String(text || "").trim().split("\n")[0]
        root.appPath = found
        root.appInstalled = found !== ""
        root.checking = false
      }
    }
  }

  Process {
    id: listProc
    command: ["omarchy", "plugin", "list", "--json"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        try {
          var list = JSON.parse(String(text || "[]"))
          if (!Array.isArray(list)) return
          root.installedCount = list.length
          root.enabledCount = list.filter(function(item) {
            return item && item.enabled === true
          }).length
          root.countsAvailable = true
        } catch (e) {
          root.countsAvailable = false
        }
      }
    }
  }

  KeyboardPanel {
    id: panel
    anchorItem: root.anchorItem
    owner: root.barIdentity
    bar: root.bar
    open: root.opened
    focusTarget: keyCatcher
    contentWidth: panel.fittedContentWidth(Style.space(340))
    contentHeight: panel.fittedContentHeight(content.implicitHeight)

    PanelKeyCatcher {
      id: keyCatcher
      anchors.fill: parent
      onCloseRequested: root.close()
      onReturnRequested: root.primaryAction()
      onTabRequested: function(direction) { root.switchPanel(direction) }

      Column {
        id: content
        width: parent.width
        spacing: Style.space(10)

        Row {
          width: parent.width
          spacing: Style.space(10)

          Text {
            textFormat: Text.PlainText
            text: "󰐱"
            color: Commons.Color.accent
            font.family: root.contentFontFamily
            font.pixelSize: Style.font.title
          }

          Column {
            width: parent.width - Style.space(40)
            spacing: Style.space(2)

            Text {
              width: parent.width
              textFormat: Text.PlainText
              text: "Omarchy Plugin Manager"
              color: root.barForeground
              font.family: root.contentFontFamily
              font.pixelSize: Style.font.subtitle
              font.bold: true
              elide: Text.ElideRight
            }

            Text {
              width: parent.width
              textFormat: Text.PlainText
              text: "Official and custom plugins, backups, history and CLI."
              color: root.barForeground
              opacity: 0.66
              font.family: root.contentFontFamily
              font.pixelSize: Style.font.caption
              wrapMode: Text.WordWrap
            }
          }
        }

        Rectangle {
          width: parent.width
          height: Style.space(1)
          color: root.barForeground
          opacity: 0.14
        }

        Text {
          width: parent.width
          textFormat: Text.PlainText
          text: root.countsAvailable
            ? root.installedCount + " installed · " + root.enabledCount + " enabled"
            : (root.checking ? "Reading plugin state…" : "Plugin state unavailable")
          color: root.barForeground
          opacity: 0.78
          font.family: root.contentFontFamily
          font.pixelSize: Style.font.caption
        }

        Text {
          width: parent.width
          textFormat: Text.PlainText
          text: root.appInstalled
            ? "Desktop app and omarchy-pm CLI are installed."
            : "The desktop app and omarchy-pm CLI are not installed yet."
          color: root.barForeground
          font.family: root.contentFontFamily
          font.pixelSize: Style.font.body
          wrapMode: Text.WordWrap
        }

        Text {
          width: parent.width
          visible: !root.appInstalled
          textFormat: Text.PlainText
          text: "Setup builds the app from this plugin's source into ~/.local in a terminal window. It needs CMake, a C++17 compiler and the Qt 6 development packages, takes about a minute, and needs no root access. Reopen this panel when it finishes."
          color: root.barForeground
          opacity: 0.66
          font.family: root.contentFontFamily
          font.pixelSize: Style.font.caption
          wrapMode: Text.WordWrap
        }

        Row {
          width: parent.width
          spacing: Style.space(6)

          Button {
            width: (parent.width - parent.spacing) / 2
            text: root.appInstalled ? "Open Plugin Manager" : "Set up app"
            iconText: root.appInstalled ? "󰐕" : "󰏗"
            foreground: root.barForeground
            fontFamily: root.contentFontFamily
            bordered: true
            active: true
            onClicked: root.primaryAction()
          }

          Button {
            width: (parent.width - parent.spacing) / 2
            text: "Check again"
            iconText: "󰑓"
            foreground: root.barForeground
            fontFamily: root.contentFontFamily
            bordered: true
            onClicked: root.refresh()
          }
        }

        Text {
          width: parent.width
          textFormat: Text.PlainText
          text: "Enter: " + (root.appInstalled ? "open" : "set up") + " · Esc: close"
          color: root.barForeground
          opacity: 0.5
          font.family: root.contentFontFamily
          font.pixelSize: Style.font.caption
        }
      }
    }
  }
}
