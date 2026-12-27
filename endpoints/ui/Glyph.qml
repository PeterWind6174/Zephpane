pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes

Item {
    id: g
    property string name: ""
    property color ink: "#556680"
    property int size: 18
    property real weight: 1.75
    implicitWidth: size
    implicitHeight: size
    readonly property bool software: GraphicsInfo.api === GraphicsInfo.Software
    visible: name.length > 0
    readonly property var paths: ({
        "sort":"M3 6H15M3 12H12M3 18H9M18 5V19M14 15L18 19L22 15",
        "palette":"M12 3C6.7 3 2 7 2 12.2 2 17.1 6.2 21 11.1 21 13.1 21 14 19.9 13.2 18.2L12.7 17.2C11.9 15.6 13.2 14.2 15.1 14.2H18C20.4 14.2 22 12.6 22 10.4 22 6.5 17.5 3 12 3ZM6.5 12H6.6M9 8H9.1M13.5 7H13.6M17.5 9H17.6",
        "edit":"M14 6L18 10M4 16L16 4Q17 3 18 4L20 6Q21 7 20 8L8 20L3 21Z",
        "assist":"M3 4L1.5 12 5 16M21 4L22.5 12 20 15M3 4L9 5 12 4 16 5 21 4M12 4L7 10Q8 13 11 11L14 9 20 15Q21 17 18.5 18L16 16M18.5 18Q18 20.5 16 20L14 18M16 20Q15 22 12 21L5 16",
        "user":"M16 8A4 4 0 1 1 8 8A4 4 0 1 1 16 8M4 21V19C4 12 20 12 20 19V21",
        "group":"M2 7H10V15H2ZM14 4H22V12H14ZM14 16H22V20H14ZM2 19H10",
        "speaker":"M3 8H7L13 3V21L7 16H3ZM16 8Q20 12 16 16M19 5Q25 12 19 19",
        "eyeOff":"M3 3L21 21M9 5Q10.5 4.5 12 4.5Q18 4.5 22 12Q21 14 19 16M15 19Q13.5 19.5 12 19.5Q6 19.5 2 12Q3.5 9 5.5 7.5M9 10A3.5 3.5 0 0 0 14 15",
        "view":"M2 12Q6 4.5 12 4.5Q18 4.5 22 12Q18 19.5 12 19.5Q6 19.5 2 12ZM15.2 12A3.2 3.2 0 1 1 8.8 12A3.2 3.2 0 1 1 15.2 12Z",
        "pc":"M4 4H20Q22 4 22 6V15Q22 17 20 17H4Q2 17 2 15V6Q2 4 4 4ZM12 17V21M7 21H17",
        "devices":"M12 16H4Q2 16 2 14V5Q2 3 4 3H18Q20 3 20 5V7M8 16V20M4 20H12M16 9H21Q22 9 22 10V20Q22 21 21 21H16Q15 21 15 20V10Q15 9 16 9ZM18 18H19",
        "list":"M3 5H5M9 5H21M3 12H5M9 12H21M3 19H5M9 19H21",
        "grid":"M4 3H9Q10 3 10 4V9Q10 10 9 10H4Q3 10 3 9V4Q3 3 4 3ZM15 3H20Q21 3 21 4V9Q21 10 20 10H15Q14 10 14 9V4Q14 3 15 3ZM4 14H9Q10 14 10 15V20Q10 21 9 21H4Q3 21 3 20V15Q3 14 4 14ZM15 14H20Q21 14 21 15V20Q21 21 20 21H15Q14 21 14 20V15Q14 14 15 14Z",
        "fusion":"M10 15H4Q2 15 2 13V5Q2 3 4 3H14Q16 3 16 5V8M10 9H20Q22 9 22 11V19Q22 21 20 21H10Q8 21 8 19V11Q8 9 10 9ZM8 13H22",
        "agent":"M12 3V7M5 7H19Q21 7 21 9V17Q21 20 18 20H6Q3 20 3 17V9Q3 7 5 7ZM8 12V15M16 12V15M1 12V15M23 12V15",
        "search":"M17.5 10.5A7 7 0 1 1 3.5 10.5A7 7 0 1 1 17.5 10.5ZM16 16L21 21",
        "prefs":"M4 5H8M12 5H20M4 12H14M18 12H20M4 19H6M10 19H20M12 5A2 2 0 1 1 8 5A2 2 0 1 1 12 5ZM18 12A2 2 0 1 1 14 12A2 2 0 1 1 18 12ZM10 19A2 2 0 1 1 6 19A2 2 0 1 1 10 19Z",
        "link":"M9 15L15 9M13 6L15 4A4 4 0 1 1 21 10L17 14Q15 16 13 15M11 18L9 20A4 4 0 1 1 3 14L7 10Q9 8 11 9",
        "off":"M12 2V11M6 5A9 9 0 1 0 18 5",
        "folder":"M3 5H10L12 7H21V19H3ZM3 10H21",
        "doc":"M5 3H14L19 8V21H5ZM14 3V8H19M9 12H15M9 16H14",
        "refresh":"M20 8A9 9 0 1 0 20 16M20 3V8H15",
        "up":"M4 12L12 4L20 12M12 4V21",
        "transfer":"M3 7H20L15 2M21 17H4L9 22",
        "chevron":"M9 5L16 12L9 19",
        "arrow":"M5 12H19M13 6L19 12L13 18",
        "caretUp":"M6 15L12 9L18 15",
        "down":"M6 9L12 15L18 9",
        "back":"M8 5L3 10L8 15M3 10H15A6 6 0 1 1 15 22H13",
        "plus":"M4 12H20M12 4V20",
        "exit":"M10 3H5Q3 3 3 5V19Q3 21 5 21H10M9 12H22M17 7L22 12 17 17",
        "tick":"M4 12L9 17L20 6",
        "close":"M5 5L19 19M5 19L19 5",
        "star":"M12 2L15.1 8.4L22 9.4L17 14.2L18.2 21.2L12 18L5.8 21.2L7 14.2L2 9.4L8.9 8.4Z",
        "time":"M21 12A9 9 0 1 1 3 12A9 9 0 1 1 21 12ZM12 7V12L16 14",
        "panel":"M4 4H20Q22 4 22 6V18Q22 20 20 20H4Q2 20 2 18V6Q2 4 4 4ZM9 4V20M5 8H6M5 12H6",
        "pause":"M7 5V19M17 5V19",
        "play":"M6 3L21 12L6 21Z",
        "paste":"M9 5H6Q4 5 4 7V19Q4 21 6 21H18Q20 21 20 19V7Q20 5 18 5H15M9 3H15V7H9ZM8 12H16M8 16H13",
        "copy":"M8 10Q8 8 10 8H19Q21 8 21 10V19Q21 21 19 21H10Q8 21 8 19ZM16 5V4Q16 3 15 3H5Q3 3 3 5V15Q3 16 5 16",
        "pulse":"M2 12H6L9 4L14 20L17 12H22",
        "shield":"M12 2L21 6V11Q21 18 12 22Q3 18 3 11V6ZM8 12L11 15L16 9",
        "expand":"M4 9V4H9M15 4H20V9M20 15V20H15M9 20H4V15",
        "miniWindow":"M8 19H4Q2 19 2 17V6Q2 4 4 4H19Q21 4 21 6V9M6 8L10 12M6 12H10V8M14 12H21Q22 12 22 13V19Q22 20 21 20H14Q13 20 13 19V13Q13 12 14 12Z",
        "more":"M4 12H4.7M11.7 12H12.3M19.3 12H20",
        "pin":"M14 3L21 10L17 11L13 16V19L5 11H8L13 7ZM9 15L3 21",
        "trash":"M4 6H20M9 6V3H15V6M6 6L7 21H17L18 6M10 10V17M14 10V17",
        "keyboard":"M3 5H21Q22 5 22 6V18Q22 19 21 19H3Q2 19 2 18V6Q2 5 3 5ZM6 9H7M11 9H12M16 9H17M6 12H7M11 12H12M16 12H17M8 15H16",
        "info":"M21 12A9 9 0 1 1 3 12A9 9 0 1 1 21 12ZM12 8V8.2M12 11V16"
    })
    // The software Shape renderer can paint fully clipped paths outside
    // the viewport. Rasterize the same built-in SVG only on that backend.
    Image {
        id: icon
        visible: g.software
        anchors.centerIn: parent
        width: g.size; height: g.size
        sourceSize: Qt.size(Math.ceil(width * Screen.devicePixelRatio),
                            Math.ceil(height * Screen.devicePixelRatio))
        source: {
            const path = g.paths[g.name]
            if (!g.software || !path) return ""
            const color = Qt.rgba(g.ink.r, g.ink.g, g.ink.b, 1)
            return "data:image/svg+xml," + encodeURIComponent(
                '<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24">' +
                '<path fill="none" stroke="' + color + '" stroke-opacity="' + g.ink.a +
                '" stroke-width="' + g.weight + '" stroke-linejoin="round" stroke-linecap="round" d="' + path + '"/></svg>')
        }
    }
    Shape {
        visible: !g.software || icon.status === Image.Error
        anchors.centerIn: parent
        width: 24; height: 24
        scale: g.size / 24
        ShapePath {
            strokeWidth: g.weight
            strokeColor: g.ink
            fillColor: "transparent"
            joinStyle: ShapePath.RoundJoin
            capStyle: ShapePath.RoundCap
            PathSvg {path: g.paths[g.name] || ""}
        }
    }
}
