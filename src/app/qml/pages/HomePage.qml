// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property InstanceModel instances
    required property MinecraftService minecraft
    signal openLibrary
    spacing: 24
    PageHeading {
        text: qsTr("Home")
    }
    Label {
        objectName: "currentInstanceName"
        text: page.minecraft.currentName.length > 0 ? page.minecraft.currentName : qsTr("No instances")
        font.pixelSize: 30
        color: Theme.foreground
    }
    Label {
        visible: page.minecraft.currentVersion.length > 0
        text: page.minecraft.currentVersion
        color: Theme.secondary
    }
    RowLayout {
        spacing: 12
        ActionButton {
            objectName: "launchMinecraft"
            text: qsTr("Launch")
            prominent: true
            enabled: page.minecraft.canLaunch
            onClicked: page.minecraft.launch()
        }
        ActionButton {
            text: qsTr("Library")
            icon.source: "qrc:/icons/library.svg"
            onClicked: page.openLibrary()
        }
        ActionButton {
            objectName: "openGameLog"
            text: qsTr("Logs")
            enabled: page.minecraft.game.logFile.length > 0
            onClicked: gameLog.open()
        }
        ActionButton {
            text: qsTr("Stop")
            visible: page.minecraft.game.active
            onClicked: page.minecraft.game.stop()
        }
    }
    Label {
        objectName: "minecraftProcessState"
        visible: page.minecraft.game.state !== "idle"
        text: {
            switch (page.minecraft.game.state) {
            case "starting":
                return qsTr("Starting");
            case "running":
                return qsTr("Running");
            case "stopped":
                return qsTr("Stopped");
            case "exited":
                return qsTr("Exited") + " · " + page.minecraft.game.exitCode;
            case "crashed":
                return qsTr("Crashed") + " · " + page.minecraft.game.exitCode;
            case "connectionLost":
                return qsTr("Process connection lost");
            default:
                return qsTr("Could not start Minecraft");
            }
        }
        color: Theme.secondary
    }
    Label {
        visible: page.minecraft.error.length > 0
        text: page.minecraft.error
        color: Theme.error
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    Item {
        Layout.fillHeight: true
    }
    Item {
        Layout.preferredHeight: 0
        Layout.preferredWidth: 0
        Dialog {
            id: gameLog
            objectName: "gameLogDialog"
            parent: Overlay.overlay
            anchors.centerIn: parent
            width: Math.min(800, parent.width - 32)
            height: Math.min(500, parent.height - 32)
            modal: true
            title: qsTr("Logs")
            background: Rectangle {
                color: Theme.background
                radius: 8
            }
            contentItem: ColumnLayout {
                Label {
                    text: page.minecraft.game.logFile
                    color: Theme.secondary
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    TextArea {
                        objectName: "gameLogText"
                        readOnly: true
                        text: page.minecraft.game.output
                        color: Theme.foreground
                        wrapMode: TextEdit.Wrap
                        Accessible.name: qsTr("Game output")
                    }
                }
                ActionButton {
                    text: qsTr("Close")
                    onClicked: gameLog.close()
                }
            }
        }
    }
}
