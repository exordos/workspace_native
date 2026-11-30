import QtQuick
import QtQuick.Shapes

Rectangle {
    id: frame

    required property color accentColor
    radius: 6

    Shape {
        id: accentEdge

        readonly property real corner: Math.min(frame.radius, frame.width / 2, frame.height / 2)
        readonly property real thickness: 2
        width: corner
        height: frame.height
        visible: corner > thickness
        preferredRendererType: Shape.CurveRenderer

        // Match a rounded left border: the inner arc has the same height as
        // the outer arc, so the accent tapers into the top and bottom edges.
        ShapePath {
            fillColor: frame.accentColor
            strokeColor: "transparent"
            startX: accentEdge.corner
            startY: 0
            PathArc {
                x: 0; y: accentEdge.corner
                radiusX: accentEdge.corner; radiusY: accentEdge.corner
                direction: PathArc.Counterclockwise
            }
            PathLine { x: 0; y: accentEdge.height - accentEdge.corner }
            PathArc {
                x: accentEdge.corner; y: accentEdge.height
                radiusX: accentEdge.corner; radiusY: accentEdge.corner
                direction: PathArc.Counterclockwise
            }
            PathArc {
                x: accentEdge.thickness; y: accentEdge.height - accentEdge.corner
                radiusX: accentEdge.corner - accentEdge.thickness; radiusY: accentEdge.corner
            }
            PathLine { x: accentEdge.thickness; y: accentEdge.corner }
            PathArc {
                x: accentEdge.corner; y: 0
                radiusX: accentEdge.corner - accentEdge.thickness; radiusY: accentEdge.corner
            }
        }
    }
}
