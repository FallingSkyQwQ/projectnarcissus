// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

ApplicationWindow {
    id: window
    required property ApplicationFacade app
    property int currentPage: 0
    width: 1120
    height: 760
    minimumWidth: 850
    minimumHeight: 640
    visible: true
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
        value: window.app.settings.theme
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 48
        spacing: 32
        RowLayout {
            Layout.fillWidth: true
            visible: !window.app.settings.firstRun
            spacing: 8
            Label {
                text: "narcissus"
                font.pixelSize: 24
                font.weight: Font.DemiBold
                color: Theme.foreground
                Layout.rightMargin: 24
            }
            ActionButton {
                objectName: "homeNavigation"
                text: qsTr("Home")
                icon.source: "qrc:/icons/home.svg"
                checked: window.currentPage === 0
                onClicked: window.currentPage = 0
            }
            ActionButton {
                objectName: "libraryNavigation"
                text: qsTr("Library")
                icon.source: "qrc:/icons/library.svg"
                checked: window.currentPage === 1
                onClicked: window.currentPage = 1
            }
            ActionButton {
                objectName: "tasksNavigation"
                text: qsTr("Tasks")
                icon.source: "qrc:/icons/download.svg"
                checked: window.currentPage === 2
                onClicked: window.currentPage = 2
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                objectName: "settingsNavigation"
                text: qsTr("Settings")
                icon.source: "qrc:/icons/settings.svg"
                checked: window.currentPage === 3
                onClicked: window.currentPage = 3
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: window.app.settings.error.length > 0
            Label {
                text: window.app.settings.error
                color: Theme.error
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            ActionButton {
                text: qsTr("Reset")
                visible: window.app.settings.storageBlocked
                onClicked: resetDialog.open()
            }
        }
        Label {
            visible: window.app.loading || window.app.error.length > 0
            text: window.app.loading ? qsTr("Loading") : window.app.error
            color: window.app.error.length > 0 ? Theme.error : Theme.secondary
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        FirstRunPage {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: window.app.settings.firstRun
            settings: window.app.settings
        }
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !window.app.settings.firstRun
            currentIndex: window.currentPage
            HomePage {
                instances: window.app.instances
                onOpenLibrary: window.currentPage = 1
            }
            LibraryPage { instances: window.app.instances }
            TaskPage {
                tasks: window.app.tasks
                onCancelTask: id => window.app.cancelTask(id)
                onRetryPersistence: id => window.app.retryTaskPersistence(id)
            }
            SettingsPage {
                settings: window.app.settings
                java: window.app.java
                storageReady: window.app.ready
            }
        }
    }
    Dialog {
        id: resetDialog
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
                    window.app.settings.resetPreferences()
                    resetDialog.close()
                }
            }
        }
    }
}
