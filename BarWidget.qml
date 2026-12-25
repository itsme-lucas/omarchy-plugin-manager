import QtQuick
import Quickshell
import qs.Ui

// Bar entry point for Omarchy Plugin Manager. The puzzle icon opens a small
// panel that launches the desktop app and offers to build/install it from
// this plugin folder when it is not installed yet.
BarWidget {
  id: root
  moduleName: "io.github.itsme-lucas.omarchy-plugin-manager"

  readonly property bool opened: panelLoader.item ? panelLoader.item.opened === true : false
  readonly property bool popoutSwitchClosing: panelLoader.item ? panelLoader.item.popoutSwitchClosing === true : false

  function open() {
    if (panelLoader.item) panelLoader.item.open()
  }

  function close() {
    if (panelLoader.item) panelLoader.item.close()
  }

  function toggle() {
    if (panelLoader.item) panelLoader.item.toggle()
  }

  function closeForPopoutSwitch() {
    if (panelLoader.item) panelLoader.item.closeForPopoutSwitch()
  }

  function injectPanel() {
    if (!panelLoader.item) return
    panelLoader.item.bar = root.bar
    panelLoader.item.anchorItem = button
    panelLoader.item.hostWidget = root
  }

  // WidgetButton sizes itself for both horizontal and vertical bars.
  readonly property bool verticalBar: root.vertical

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  onBarChanged: injectPanel()

  Loader {
    id: panelLoader
    active: true
    source: Qt.resolvedUrl("Panel.qml")
    visible: false
    onLoaded: {
      root.injectPanel()
      Qt.callLater(root.injectPanel)
    }
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: "󰐱"
    tooltipText: "Omarchy Plugin Manager"
    onPressed: function(buttonCode) {
      if (buttonCode === Qt.RightButton && panelLoader.item && panelLoader.item.appInstalled) {
        panelLoader.item.launchApp()
      } else {
        root.toggle()
      }
    }
  }
}
