// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

ApplicationWindow {
    id: rootWindow
    required property ApplicationFacade app
    property int currentPage: 0
    property bool effectsPaused: false
    property bool gameWindowSaved: false
    property int previousVisibility: Window.Windowed
    Connections {
        target: rootWindow.app.minecraft.game
        function onGameStarted() {
            rootWindow.previousVisibility = rootWindow.visibility
            rootWindow.gameWindowSaved = true
            rootWindow.effectsPaused = true
            rootWindow.showMinimized()
        }
        function onGameEnded() {
            rootWindow.effectsPaused = false
            if (rootWindow.gameWindowSaved) {
                rootWindow.visibility = rootWindow.previousVisibility
                rootWindow.gameWindowSaved = false
            }
        }
    }
    Binding {
        target: Theme
        property: "effectsPaused"
        value: rootWindow.effectsPaused
    }
    width: 1120
    height: 760
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowSystemMenuHint
        | Qt.WindowMinimizeButtonHint | Qt.WindowMaximizeButtonHint | Qt.WindowCloseButtonHint
    minimumWidth: windowController.minimumSize.width
    minimumHeight: windowController.minimumSize.height
    visible: false
    Component.onCompleted: {
        windowController.fitInitialGeometry()
        rootWindow.visible = true
    }
    title: "narcissus"
    color: Theme.background
    palette.window: Theme.background
    palette.windowText: Theme.foreground
    palette.text: Theme.foreground
    palette.buttonText: Theme.foreground
    palette.highlight: Theme.accent
    palette.highlightedText: Theme.accentText

    Binding {
        target: Theme
        property: "mode"
        value: rootWindow.app.settings.theme
    }

    WindowController {
        id: windowController
        objectName: "windowController"
        window: rootWindow
        overlay: rootWindow.Overlay.overlay
        titleBar: chrome
        minimizeControl: chrome.minimizeControl
        maximizeControl: chrome.maximizeControl
        closeControl: chrome.closeControl
        dark: Theme.dark
    }
    header: TitleBar {
        id: chrome
        controller: windowController
    }
    Shortcut {
        sequence: "Alt+F4"
        onActivated: windowController.close()
    }
    Shortcut {
        sequence: "Alt+Space"
        onActivated: windowController.showSystemMenu()
    }

    // On small/high-DPI screens keep every setup control reachable; only the
    // content scrolls, never the titlebar. Normal-sized pages keep their layout.
    ScrollView {
        id: contentScroll
        objectName: "contentScroll"
        // The viewport is window-sized, not sized from its own scroll extent.
        implicitWidth: 0
        implicitHeight: 0
        anchors.fill: parent
        clip: true
        readonly property int pageMargin: rootWindow.width < 900 || rootWindow.height < 650 ? 24 : 48
        contentWidth: availableWidth
        contentHeight: Math.max(availableHeight, body.implicitHeight + 2 * pageMargin)
        Item {
            width: contentScroll.availableWidth
            height: Math.max(contentScroll.availableHeight, body.implicitHeight + 2 * contentScroll.pageMargin)
            ColumnLayout {
                id: body
                anchors.fill: parent
                anchors.margins: contentScroll.pageMargin
                spacing: rootWindow.height < 650 ? 16 : 32
                GridLayout {
                    id: pageNavigation
                    objectName: "pageNavigation"
                    // Measure translated buttons against the actual viewport,
                    // not the pages' potentially wider implicit minimum size.
                    readonly property real viewportWidth: Math.max(0, contentScroll.availableWidth - 2 * contentScroll.pageMargin)
                    readonly property real singleRowMinimumWidth: homeButton.implicitWidth + libraryButton.implicitWidth
                        + tasksButton.implicitWidth + settingsButton.implicitWidth + 4 * columnSpacing
                    readonly property real twoColumnMinimumWidth: Math.max(homeButton.implicitWidth, tasksButton.implicitWidth)
                        + Math.max(libraryButton.implicitWidth, settingsButton.implicitWidth) + columnSpacing
                    readonly property bool singleRow: viewportWidth >= singleRowMinimumWidth
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: pageNavigation.viewportWidth
                    visible: !rootWindow.app.settings.firstRun
                    columns: singleRow ? 5 : viewportWidth >= twoColumnMinimumWidth ? 2 : 1
                    columnSpacing: 8
                    rowSpacing: 8
                    ActionButton {
                        id: homeButton
                        objectName: "homeNavigation"
                        Layout.fillWidth: !pageNavigation.singleRow
                        text: qsTr("Home")
                        icon.source: "qrc:/icons/home.svg"
                        checked: rootWindow.currentPage === 0
                        onClicked: rootWindow.currentPage = 0
                    }
                    ActionButton {
                        id: libraryButton
                        objectName: "libraryNavigation"
                        Layout.fillWidth: !pageNavigation.singleRow
                        text: qsTr("Library")
                        icon.source: "qrc:/icons/library.svg"
                        checked: rootWindow.currentPage === 1
                        onClicked: rootWindow.currentPage = 1
                    }
                    ActionButton {
                        id: tasksButton
                        objectName: "tasksNavigation"
                        Layout.fillWidth: !pageNavigation.singleRow
                        text: qsTr("Tasks")
                        icon.source: "qrc:/icons/download.svg"
                        checked: rootWindow.currentPage === 2
                        onClicked: rootWindow.currentPage = 2
                    }
                    Item {
                        Layout.fillWidth: true
                        visible: pageNavigation.singleRow
                    }
                    ActionButton {
                        id: settingsButton
                        objectName: "settingsNavigation"
                        Layout.fillWidth: !pageNavigation.singleRow
                        text: qsTr("Settings")
                        icon.source: "qrc:/icons/settings.svg"
                        checked: rootWindow.currentPage === 3
                        onClicked: rootWindow.currentPage = 3
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: rootWindow.app.settings.error.length > 0
                    Label {
                        text: rootWindow.app.settings.error
                        color: Theme.error
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    ActionButton {
                        text: qsTr("Reset")
                        visible: rootWindow.app.settings.storageBlocked
                        onClicked: resetDialog.open()
                    }
                }
                Label {
                    visible: rootWindow.app.loading || rootWindow.app.error.length > 0
                    text: rootWindow.app.loading ? qsTr("Loading") : rootWindow.app.error
                    color: rootWindow.app.error.length > 0 ? Theme.error : Theme.secondary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                FirstRunPage {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: rootWindow.app.settings.firstRun
                    settings: rootWindow.app.settings
                }
                StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: !rootWindow.app.settings.firstRun
                    currentIndex: rootWindow.currentPage
                    HomePage {
                        instances: rootWindow.app.instances
                        minecraft: rootWindow.app.minecraft
                        onOpenLibrary: rootWindow.currentPage = 1
                    }
                    LibraryPage {
                        instances: rootWindow.app.instances
                        minecraft: rootWindow.app.minecraft
                        java: rootWindow.app.java
                    }
                    TaskPage {
                        tasks: rootWindow.app.tasks
                        onCancelTask: id => rootWindow.app.cancelTask(id)
                        onRetryPersistence: id => rootWindow.app.retryTaskPersistence(id)
                    }
                    SettingsPage {
                        settings: rootWindow.app.settings
                        java: rootWindow.app.java
                        storageReady: rootWindow.app.ready
                    }
                }
            }
        }
    }

    // A thin input-only fallback on platforms without native NC hit testing.
    // The Windows handler uses the same six-logical-pixel border geometry.
    Item {
        parent: rootWindow.contentItem.parent
        anchors.fill: parent
        z: 20
        Repeater {
            model: [Qt.LeftEdge | Qt.TopEdge, Qt.TopEdge, Qt.RightEdge | Qt.TopEdge,
                    Qt.LeftEdge, Qt.RightEdge, Qt.LeftEdge | Qt.BottomEdge,
                    Qt.BottomEdge, Qt.RightEdge | Qt.BottomEdge]
            MouseArea {
                required property int modelData
                readonly property bool leftEdge: (modelData & Qt.LeftEdge) !== 0
                readonly property bool rightEdge: (modelData & Qt.RightEdge) !== 0
                readonly property bool topEdge: (modelData & Qt.TopEdge) !== 0
                readonly property bool bottomEdge: (modelData & Qt.BottomEdge) !== 0
                enabled: windowController.resizable
                x: leftEdge ? 0 : rightEdge ? rootWindow.width - 6 : 6
                y: topEdge ? 0 : bottomEdge ? rootWindow.height - 6 : 6
                width: leftEdge || rightEdge ? 6 : rootWindow.width - 12
                height: topEdge || bottomEdge ? 6 : rootWindow.height - 12
                hoverEnabled: true
                cursorShape: leftEdge && topEdge || rightEdge && bottomEdge ? Qt.SizeFDiagCursor
                    : rightEdge && topEdge || leftEdge && bottomEdge ? Qt.SizeBDiagCursor
                    : leftEdge || rightEdge ? Qt.SizeHorCursor : Qt.SizeVerCursor
                onPressed: windowController.startResize(modelData)
            }
        }
    }
    Dialog {
        id: resetDialog
        objectName: "resetDialog"
        anchors.centerIn: parent
        modal: true
        title: qsTr("Reset settings?")
        palette.window: Theme.background
        palette.windowText: Theme.foreground
        footer: RowLayout {
            spacing: 12
            ActionButton {
                text: qsTr("Cancel")
                onClicked: resetDialog.close()
            }
            ActionButton {
                text: qsTr("Reset")
                prominent: true
                onClicked: {
                    rootWindow.app.settings.resetPreferences()
                    resetDialog.close()
                }
            }
        }
    }
}
