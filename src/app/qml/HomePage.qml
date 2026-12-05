// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property InstanceModel instances
    signal openLibrary()
    spacing: 32
    PageHeading { text: qsTr("Home") }
    Item { Layout.fillHeight: true }
    Label {
        visible: page.instances.count === 0
        text: qsTr("No instances")
        font.pixelSize: 30
        color: Theme.secondary
    }
    ActionButton {
        text: qsTr("Library")
        icon.source: "qrc:/icons/library.svg"
        prominent: true
        onClicked: page.openLibrary()
    }
    Item { Layout.fillHeight: true }
}
