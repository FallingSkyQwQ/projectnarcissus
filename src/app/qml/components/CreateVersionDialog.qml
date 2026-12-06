// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

Dialog {
    id: dialog
    objectName: "createVersionDialog"
    required property MinecraftService minecraft
    required property JavaService java
    property string selectedVersion: ""
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(640, parent.width - 32)
    height: Math.min(660, parent.height - 32)
    modal: true
    title: qsTr("Create version")
    background: Rectangle {
        color: Theme.background
        radius: 8
    }
    onOpened: searchField.forceActiveFocus()
    contentItem: ScrollView {
        contentWidth: availableWidth
        clip: true
        ColumnLayout {
            width: dialog.availableWidth
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                TextField {
                    id: searchField
                    objectName: "catalogueSearch"
                    Layout.fillWidth: true
                    Accessible.name: qsTr("Search versions")
                    maximumLength: 128
                    onTextChanged: dialog.minecraft.catalogue.search = text
                }
                ComboBox {
                    id: filter
                    objectName: "catalogueFilter"
                    textRole: "label"
                    valueRole: "key"
                    model: [
                        {
                            label: qsTr("Release"),
                            key: "release"
                        },
                        {
                            label: qsTr("All"),
                            key: "all"
                        },
                        {
                            label: qsTr("Snapshot"),
                            key: "snapshot"
                        },
                        {
                            label: qsTr("Old alpha"),
                            key: "old_alpha"
                        },
                        {
                            label: qsTr("Old beta"),
                            key: "old_beta"
                        }
                    ]
                    Accessible.name: qsTr("Version type")
                    onActivated: dialog.minecraft.catalogue.filter = currentValue
                }
                ActionButton {
                    objectName: "refreshCatalogue"
                    text: qsTr("Refresh")
                    enabled: !dialog.minecraft.busy
                    onClicked: dialog.minecraft.refresh()
                }
            }
            ListView {
                id: versions
                objectName: "versionCatalogueList"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(80, Math.min(220, dialog.height - 350))
                Layout.minimumHeight: 80
                model: dialog.minecraft.catalogue
                clip: true
                spacing: 2
                delegate: ActionButton {
                    id: versionRow
                    required property string versionId
                    required property string versionType
                    required property int index
                    width: versions.width
                    text: versionId + "  ·  " + versionType
                    checked: dialog.selectedVersion === versionId
                    onClicked: dialog.selectedVersion = versionId
                }
            }
            GridLayout {
                columns: 2
                Layout.fillWidth: true
                Label {
                    text: qsTr("Name")
                    color: Theme.foreground
                }
                TextField {
                    id: instanceName
                    objectName: "newInstanceName"
                    Layout.fillWidth: true
                    maximumLength: 64
                    Accessible.name: qsTr("Instance name")
                }
                Label {
                    text: qsTr("Offline player")
                    color: Theme.foreground
                }
                TextField {
                    id: playerName
                    objectName: "offlinePlayerName"
                    Layout.fillWidth: true
                    text: "Player"
                    maximumLength: 16
                    validator: RegularExpressionValidator {
                        regularExpression: /[A-Za-z0-9_]{1,16}/
                    }
                    Accessible.name: qsTr("Offline player")
                }
                Label {
                    text: qsTr("Source")
                    color: Theme.foreground
                }
                ComboBox {
                    id: source
                    objectName: "minecraftSource"
                    Layout.fillWidth: true
                    textRole: "label"
                    valueRole: "key"
                    model: [
                        {
                            label: qsTr("Automatic"),
                            key: "automatic"
                        },
                        {
                            label: qsTr("Official"),
                            key: "official"
                        },
                        {
                            label: qsTr("Mirror"),
                            key: "mirror"
                        }
                    ]
                    Accessible.name: qsTr("Source")
                }
            }
            Label {
                text: dialog.minecraft.status === "registering" ? qsTr("Registering") : dialog.minecraft.status === "finalizing" ? qsTr("Finalizing") : dialog.minecraft.busy ? qsTr("Received") + " " + dialog.minecraft.received + " B" : dialog.minecraft.status === "paused" ? qsTr("Paused") : ""
                visible: text.length > 0
                color: Theme.secondary
            }
            Label {
                text: dialog.minecraft.actualSource
                visible: text.length > 0
                color: Theme.secondary
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }
            Label {
                text: dialog.minecraft.error
                visible: text.length > 0
                color: Theme.error
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }
    footer: RowLayout {
        Layout.fillWidth: true
        ActionButton {
            text: qsTr("Close")
            onClicked: dialog.close()
        }
        Item {
            Layout.fillWidth: true
        }
        ActionButton {
            text: qsTr("Pause")
            enabled: dialog.minecraft.status === "working"
            visible: dialog.minecraft.busy
            onClicked: dialog.minecraft.pause()
        }
        ActionButton {
            objectName: "cancelMinecraftInstall"
            text: qsTr("Cancel")
            enabled: dialog.minecraft.status === "working"
            visible: dialog.minecraft.busy
            onClicked: dialog.minecraft.cancel()
        }
        ActionButton {
            objectName: "retryMinecraftInstall"
            text: qsTr("Retry")
            visible: dialog.minecraft.error.length > 0 || dialog.minecraft.status === "paused"
            onClicked: dialog.minecraft.retry()
        }
        ActionButton {
            objectName: "installMinecraftVersion"
            text: qsTr("Install")
            prominent: true
            enabled: !dialog.minecraft.busy && dialog.selectedVersion.length > 0 && instanceName.text.trim().length > 0 && playerName.acceptableInput
            onClicked: dialog.minecraft.install(dialog.selectedVersion, instanceName.text.trim(), playerName.text, source.currentValue, dialog.java.selectedPath)
        }
    }
}
