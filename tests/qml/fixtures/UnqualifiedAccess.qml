// SPDX-License-Identifier: GPL-3.0-only
import QtQuick

Item {
    property int answer: 42
    Item {
        property int copiedValue: answer
    }
}
