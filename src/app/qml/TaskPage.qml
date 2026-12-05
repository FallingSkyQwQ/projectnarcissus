// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Narcissus

ColumnLayout {
    id: page
    required property TaskModel tasks
    signal cancelTask(string id)
    signal retryPersistence(string id)
    spacing: 32
    function stateText(state: string, persisted: bool, finalizing: bool): string {
        if (finalizing || (state === "succeeded" && !persisted)) return qsTr("Saving")
        switch (state) {
        case "queued": return qsTr("Queued")
        case "running": return qsTr("Running")
        case "succeeded": return qsTr("Completed")
        case "failed": return qsTr("Failed")
        case "canceled": return qsTr("Canceled")
        case "interrupted": return qsTr("Interrupted")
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
            required property bool historyPersisted
            required property bool finalizing
            required property bool canRetryPersistence
            required property string taskId
            required property double completed
            required property double total
            required property bool progressKnown
            required property string errorMessage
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
                text: taskRow.errorMessage
                visible: taskRow.errorMessage.length > 0
                color: Theme.error
                elide: Text.ElideRight
                Layout.maximumWidth: 280
            }
            Label {
                text: taskRow.progressKnown ? taskRow.completed + " / " + taskRow.total : String(taskRow.completed)
                color: Theme.secondary
                Layout.preferredWidth: 140
            }
            ActionButton {
                text: qsTr("Cancel")
                visible: !taskRow.finalizing && (taskRow.taskState === "queued" || taskRow.taskState === "running")
                onClicked: page.cancelTask(taskRow.taskId)
            }
            ActionButton {
                text: qsTr("Retry")
                visible: taskRow.canRetryPersistence
                onClicked: page.retryPersistence(taskRow.taskId)
            }
            Label {
                text: page.stateText(taskRow.taskState, taskRow.historyPersisted, taskRow.finalizing)
                color: Theme.secondary
                Layout.preferredWidth: 120
            }
        }
    }
}
