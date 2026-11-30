pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls

ComboBox {
    id: control

    required property var colors
    property int indicatorInset: 8

    indicator: NativeDisclosureChevron {
        x: control.mirrored ? control.indicatorInset : control.width - width - control.indicatorInset
        y: (control.height - height) / 2
        color: control.colors["text-muted"]
        opacity: control.enabled ? 1 : 0.5
        rotation: control.popup.visible ? 180 : 0
        Behavior on rotation { NumberAnimation { duration: 100 } }
    }
}
