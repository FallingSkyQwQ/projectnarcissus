// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property SettingsController settings
    spacing: 48
    PageHeading { text: qsTr("Settings") }
    SettingsForm {
        settings: page.settings
        Layout.fillWidth: true
    }
    Item { Layout.fillHeight: true }
}
