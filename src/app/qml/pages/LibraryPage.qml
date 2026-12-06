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
    required property JavaService java
    property string renameId: ""
    spacing: 24
    RowLayout {
        Layout.fillWidth: true
        PageHeading {
            text: qsTr("Library")
            Layout.fillWidth: true
        }
        ActionButton {
            objectName: "recoverMinecraft"
            text: qsTr("Recover")
            enabled: !page.minecraft.busy
            onClicked: page.minecraft.recover()
        }
        ActionButton {
            objectName: "createMinecraftVersion"
            text: qsTr("Create version")
            prominent: true
            onClicked: createDialog.open()
        }
    }
    Label {
        visible: page.instances.count === 0
        text: qsTr("No instances")
        color: Theme.secondary
        font.pixelSize: 24
        Layout.topMargin: 32
    }
    Label {
        visible: page.minecraft.error.length > 0
        text: page.minecraft.error
        color: Theme.error
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    ListView {
        id: library
        Layout.fillWidth: true
        Layout.fillHeight: true
        model: page.instances
        clip: true
        spacing: 12
        delegate: RowLayout {
            id: instanceRow
            required property string instanceId
            required property string name
            required property string version
            required property bool launchable
            width: library.width
            height: launchable ? 56 : 0
            visible: launchable
            ActionButton {
                text: instanceRow.name
                checked: page.minecraft.currentId === instanceRow.instanceId
                enabled: !page.minecraft.game.active
                Layout.fillWidth: true
                onClicked: page.minecraft.choose(instanceRow.instanceId)
            }
            Label {
                text: instanceRow.version
                color: Theme.secondary
                Layout.preferredWidth: 100
            }
            ActionButton {
                text: qsTr("Rename")
                enabled: !page.minecraft.busy && !page.minecraft.game.active
                onClicked: {
                    page.renameId = instanceRow.instanceId;
                    renameName.text = instanceRow.name;
                    renameDialog.open();
                }
            }
        }
    }
    CreateVersionDialog {
        id: createDialog
        minecraft: page.minecraft
        java: page.java
    }
    Item {
        Layout.preferredHeight: 0
        Layout.preferredWidth: 0
        Dialog {
            id: renameDialog
            parent: Overlay.overlay
            anchors.centerIn: parent
            modal: true
            title: qsTr("Rename")
            background: Rectangle {
                color: Theme.background
                radius: 8
            }
            contentItem: ColumnLayout {
                TextField {
                    id: renameName
                    maximumLength: 64
                    Accessible.name: qsTr("Instance name")
                }
                RowLayout {
                    ActionButton {
                        text: qsTr("Cancel")
                        onClicked: renameDialog.close()
                    }
                    ActionButton {
                        text: qsTr("Save")
                        enabled: renameName.text.trim().length > 0
                        onClicked: {
                            page.minecraft.rename(page.renameId, renameName.text.trim());
                            renameDialog.close();
                        }
                    }
                }
            }
        }
    }
}
