pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.impl as ControlsImpl

ControlsImpl.ColorImage {
    id: chevron

    property bool expanded: false
    width: 16
    height: 16
    source: expanded ? "qrc:/workspace/icons/chevron-up.svg" : "qrc:/workspace/icons/chevron-down.svg"
    // The original 15 × 8 asset needs a shallow raster inside the square slot.
    sourceSize: Qt.size(width, Math.round(width / 2))
    fillMode: Image.PreserveAspectFit
    Accessible.ignored: true
}
