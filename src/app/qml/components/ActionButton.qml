// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls

Button {
    id: control
    property bool prominent: false
    implicitHeight: 44
    leftPadding: 16
    rightPadding: 16
    spacing: 10
    font.pixelSize: 15
    font.weight: Font.Medium
    icon.width: 18
    icon.height: 18
    icon.color: (prominent || checked) ? Theme.accentText : Theme.foreground
    palette.buttonText: (prominent || checked) ? Theme.accentText : Theme.foreground
    opacity: enabled ? 1.0 : 0.45
    background: Rectangle {
        radius: 7
        color: (control.prominent || control.checked) ? Theme.accent
            : control.hovered ? Theme.hover : "transparent"
        border.width: control.activeFocus ? 2 : 0
        border.color: Theme.secondary
    }
}
