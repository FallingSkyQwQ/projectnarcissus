// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import Narcissus

Item {
    id: bar
    required property WindowController controller
    readonly property Item minimizeControl: minimizeButton
    readonly property Item maximizeControl: maximizeButton
    readonly property Item closeControl: closeButton
    implicitHeight: 44
    height: 44
    objectName: "titleBar"
    enabled: !controller.modalBlocked

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onPressed: mouse => {
            if (mouse.button === Qt.LeftButton)
                bar.controller.startMove()
        }
        onReleased: mouse => {
            if (mouse.button === Qt.RightButton) {
                const point = bar.mapToItem(null, mouse.x, mouse.y)
                bar.controller.showSystemMenuAt(point.x, point.y)
            }
        }
        onDoubleClicked: mouse => {
            if (mouse.button === Qt.LeftButton)
                bar.controller.toggleMaximize()
        }
    }
    Label {
        objectName: "captionWordmark"
        anchors.left: parent.left
        anchors.leftMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        text: "narcissus"
        font: BrandTypography.captionFont
        visible: BrandTypography.ready
        color: Theme.foreground
        opacity: bar.controller.active ? 1 : 0.7
    }
    Row {
        anchors.right: parent.right
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2
        WindowControlButton {
            id: minimizeButton
            objectName: "minimizeWindow"
            accessibleName: qsTr("Minimize")
            icon.source: "qrc:/icons/window-minimize.svg"
            onClicked: bar.controller.minimize()
        }
        WindowControlButton {
            id: maximizeButton
            objectName: "maximizeWindow"
            accessibleName: bar.controller.maximized ? qsTr("Restore") : qsTr("Maximize")
            enabled: bar.controller.canMaximize
            icon.source: bar.controller.maximized ? "qrc:/icons/window-restore.svg" : "qrc:/icons/maximize.svg"
            nativeHovered: bar.controller.maximizeHovered
            nativePressed: bar.controller.maximizePressed
            onClicked: bar.controller.toggleMaximize()
        }
        WindowControlButton {
            id: closeButton
            objectName: "closeWindow"
            accessibleName: qsTr("Close")
            icon.source: "qrc:/icons/window-close.svg"
            closeAction: true
            onClicked: bar.controller.close()
        }
    }
}
