pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.impl as ControlsImpl

Item {
    id: glyph
    required property string asset
    required property color tint
    implicitWidth: 32
    implicitHeight: 32
    Accessible.ignored: true

    ControlsImpl.ColorImage {
        anchors.centerIn: parent
        width: 24
        height: 24
        sourceSize.width: 24
        source: glyph.asset.length ? "qrc:/workspace/icons/" + glyph.asset + ".svg" : ""
        fillMode: Image.PreserveAspectFit
        color: glyph.tint
    }
}
