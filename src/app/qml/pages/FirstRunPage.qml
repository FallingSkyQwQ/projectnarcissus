// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property SettingsController settings
    spacing: 40
    PageHeading { text: "narcissus" }
    Item { Layout.fillHeight: true }
    SettingsForm {
        settings: page.settings
        Layout.fillWidth: true
    }
    Item { Layout.fillHeight: true }
    ActionButton {
        objectName: "completeFirstRun"
        text: qsTr("Continue")
        prominent: true
        enabled: page.settings.soundChoiceMade && !page.settings.storageBlocked
        onClicked: page.settings.completeFirstRun()
    }
}
