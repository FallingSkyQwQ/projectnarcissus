// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Narcissus

ColumnLayout {
    id: form
    required property SettingsController settings
    spacing: 32
    enabled: !settings.storageBlocked

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Label {
            text: qsTr("Appearance")
            color: Theme.secondary
            font.pixelSize: 16
            Layout.preferredWidth: 128
        }
        ActionButton {
            text: qsTr("System")
            checked: form.settings.theme === "system"
            onClicked: form.settings.setTheme("system")
        }
        ActionButton {
            text: qsTr("Light")
            icon.source: "qrc:/icons/sun.svg"
            checked: form.settings.theme === "light"
            onClicked: form.settings.setTheme("light")
        }
        ActionButton {
            text: qsTr("Dark")
            icon.source: "qrc:/icons/moon.svg"
            checked: form.settings.theme === "dark"
            onClicked: form.settings.setTheme("dark")
        }
        Item { Layout.fillWidth: true }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Label {
            text: qsTr("Language")
            color: Theme.secondary
            font.pixelSize: 16
            Layout.preferredWidth: 128
        }
        ActionButton {
            objectName: "systemLanguageChoice"
            text: qsTr("System")
            checked: form.settings.language === "system"
            onClicked: form.settings.setLanguage("system")
        }
        ActionButton {
            objectName: "englishLanguageChoice"
            text: "English"
            checked: form.settings.language === "en"
            onClicked: form.settings.setLanguage("en")
        }
        ActionButton {
            objectName: "chineseLanguageChoice"
            text: "简体中文"
            checked: form.settings.language === "zh_CN"
            onClicked: form.settings.setLanguage("zh_CN")
        }
        Item { Layout.fillWidth: true }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Label {
            text: qsTr("Game directory")
            color: Theme.secondary
            font.pixelSize: 16
            Layout.preferredWidth: 128
        }
        Label {
            text: form.settings.gameDirectory
            color: Theme.foreground
            font.pixelSize: 15
            elide: Text.ElideMiddle
            Layout.fillWidth: true
        }
        ActionButton {
            text: qsTr("Choose")
            icon.source: "qrc:/icons/folder.svg"
            onClicked: folderDialog.open()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Label {
            text: qsTr("Sound")
            color: Theme.secondary
            font.pixelSize: 16
            Layout.preferredWidth: 128
        }
        ActionButton {
            objectName: "soundOffChoice"
            text: qsTr("Off")
            checked: form.settings.soundChoiceMade && !form.settings.soundEnabled
            onClicked: form.settings.setSoundEnabled(false)
        }
        ActionButton {
            objectName: "soundOnChoice"
            text: qsTr("On")
            icon.source: "qrc:/icons/volume.svg"
            checked: form.settings.soundChoiceMade && form.settings.soundEnabled
            onClicked: form.settings.setSoundEnabled(true)
        }
        Item { Layout.fillWidth: true }
    }
    FolderDialog {
        id: folderDialog
        title: qsTr("Game directory")
        currentFolder: form.settings.gameDirectoryUrl
        onAccepted: form.settings.setGameDirectory(folderDialog.selectedFolder)
    }
}
