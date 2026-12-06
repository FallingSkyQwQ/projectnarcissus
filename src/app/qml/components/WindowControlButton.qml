// SPDX-License-Identifier: GPL-3.0-only
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls

Button {
    id: control
    required property string accessibleName
    property bool closeAction: false
    property bool nativeHovered: false
    property bool nativePressed: false
    readonly property bool hoverFeedback: hovered || nativeHovered
    readonly property bool held: down || nativePressed

    implicitWidth: 44
    implicitHeight: 32
    padding: 8
    text: ""
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    icon.width: 18
    icon.height: 18
    icon.color: closeAction && (hoverFeedback || held) ? "white" : Theme.foreground
    Accessible.role: Accessible.Button
    Accessible.name: accessibleName
    Accessible.onPressAction: {
        if (control.enabled && control.visible)
            control.click()
    }
    ToolTip.text: accessibleName
    ToolTip.visible: enabled && hoverFeedback && !held
    ToolTip.delay: 650
    ToolTip.timeout: 3500
    opacity: enabled ? 1 : 0.4

    background: Rectangle {
        radius: 5
        color: control.closeAction && (control.hoverFeedback || control.held)
            ? (control.held ? "#b72d32" : "#ce3840")
            : (control.hoverFeedback || control.held) ? Theme.hover : "transparent"
        opacity: control.held ? 0.8 : 1
        // A keyboard focus ring is necessary feedback, not a layout divider.
        border.width: control.activeFocus ? 1 : 0
        border.color: Theme.secondary
        Behavior on color { ColorAnimation { duration: 90 } }
        Behavior on opacity { NumberAnimation { duration: 90 } }
    }
}
