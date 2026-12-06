// SPDX-License-Identifier: GPL-3.0-only
pragma Singleton
import QtQuick

QtObject {
    property bool effectsPaused: false
    property string mode: "system"
    readonly property bool dark: mode === "dark"
        || (mode === "system" && Application.styleHints.colorScheme === Qt.Dark)
    readonly property color background: dark ? "#111719" : "#f7f8f5"
    readonly property color foreground: dark ? "#e9eeea" : "#1c2928"
    readonly property color secondary: dark ? "#aab8b3" : "#5c6c66"
    readonly property color accent: dark ? "#c4dfd1" : "#274a3e"
    readonly property color accentText: dark ? "#14251d" : "#f6faf7"
    readonly property color hover: dark ? "#25302d" : "#e7ece7"
    readonly property color error: dark ? "#ffafa5" : "#a02c26"
    readonly property int spacing: 24
}
