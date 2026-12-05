// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property SettingsController settings
    required property JavaService java
    property bool storageReady: false
    property int selectedJavaMajor: 25
    spacing: 24
    PageHeading { text: qsTr("Settings") }
    SettingsForm {
        settings: page.settings
        Layout.fillWidth: true
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        Label {
            text: "Java"
            color: Theme.secondary
            font.pixelSize: 16
            Layout.preferredWidth: 128
        }
        ActionButton {
            text: qsTr("Scan")
            enabled: page.storageReady && !page.java.busy
            icon.source: "qrc:/icons/refresh.svg"
            onClicked: page.java.scan()
        }
        ActionButton {
            text: qsTr("Choose")
            enabled: page.storageReady && !page.java.busy
            icon.source: "qrc:/icons/folder.svg"
            onClicked: javaDialog.open()
        }
        Repeater {
            model: [8, 17, 21, 25]
            ActionButton {
                id: majorChoice
                required property int modelData
                text: String(majorChoice.modelData)
                checked: page.selectedJavaMajor === majorChoice.modelData
                enabled: !page.java.busy
                onClicked: page.selectedJavaMajor = majorChoice.modelData
            }
        }
        ActionButton {
            text: qsTr("Install")
            icon.source: "qrc:/icons/download.svg"
            enabled: page.storageReady && !page.java.busy
            onClicked: page.java.install(page.selectedJavaMajor)
        }
        Item { Layout.fillWidth: true }
    }
    Label {
        visible: page.java.error.length > 0
        text: page.java.error
        color: Theme.error
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    Label {
        visible: page.java.actualSource.length > 0
        text: page.java.actualSource
        color: Theme.secondary
        elide: Text.ElideMiddle
        Layout.fillWidth: true
    }
    Repeater {
        model: page.java.fallbackErrors
        Label {
            required property string modelData
            text: modelData
            color: Theme.error
            elide: Text.ElideMiddle
            Layout.fillWidth: true
        }
    }
    ListView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        model: page.java.model
        spacing: 8
        delegate: RowLayout {
            id: javaRow
            required property string executable
            required property string version
            required property string architecture
            width: ListView.view ? ListView.view.width : 0
            spacing: 16
            Label {
                text: javaRow.version
                color: Theme.foreground
                Layout.preferredWidth: 80
            }
            Label {
                text: javaRow.architecture
                color: Theme.secondary
                Layout.preferredWidth: 56
            }
            Label {
                text: javaRow.executable
                color: Theme.foreground
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }
            ActionButton {
                text: qsTr("Select")
                checked: page.java.selectedPath === javaRow.executable
                enabled: page.storageReady && !page.java.busy
                onClicked: page.java.select(javaRow.executable)
            }
        }
    }
    FileDialog {
        id: javaDialog
        title: "Java"
        nameFilters: ["Java (java.exe java)"]
        onAccepted: page.java.scan(javaDialog.selectedFile)
    }
}
