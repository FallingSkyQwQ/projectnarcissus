// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property InstanceModel instances
    spacing: 32
    PageHeading { text: qsTr("Library") }
    Label {
        visible: page.instances.count === 0
        text: qsTr("No instances")
        color: Theme.secondary
        font.pixelSize: 24
        Layout.topMargin: 48
    }
    ListView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        model: page.instances
        clip: true
        spacing: 12
        delegate: RowLayout {
            id: instanceRow
            required property string name
            required property string version
            width: ListView.view.width
            height: 56
            Label {
                text: instanceRow.name
                color: Theme.foreground
                font.pixelSize: 20
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Label {
                text: instanceRow.version
                color: Theme.secondary
                font.pixelSize: 16
                Layout.preferredWidth: 120
            }
        }
    }
}
