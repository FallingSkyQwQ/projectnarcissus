// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property TaskModel tasks
    spacing: 32
    function stateText(state: string): string {
        switch (state) {
        case "queued": return qsTr("Queued")
        case "running": return qsTr("Running")
        case "succeeded": return qsTr("Completed")
        case "failed": return qsTr("Failed")
        case "canceled": return qsTr("Canceled")
        default: return ""
        }
    }
    PageHeading { text: qsTr("Tasks") }
    Label {
        visible: page.tasks.count === 0
        text: qsTr("No tasks")
        color: Theme.secondary
        font.pixelSize: 24
        Layout.topMargin: 48
    }
    ListView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        model: page.tasks
        clip: true
        spacing: 12
        delegate: RowLayout {
            id: taskRow
            required property string title
            required property string taskState
            width: ListView.view.width
            height: 56
            Label {
                text: taskRow.title
                color: Theme.foreground
                font.pixelSize: 18
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Label {
                text: page.stateText(taskRow.taskState)
                color: Theme.secondary
                Layout.preferredWidth: 120
            }
        }
    }
}
