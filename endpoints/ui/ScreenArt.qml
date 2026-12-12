pragma ComponentBehavior: Bound
import QtQuick

Item {
    id: art
    required property Design d
    implicitWidth: 184; implicitHeight: 123
    Accessible.ignored: true
    Rectangle {
        x: 93; y: 90; height: 15; width: 18; color: art.d.dark ? "#588495" : "#88b6dc"
        Rectangle { y: 14; x: -15; width: 48; height: 4; radius: 2; color: parent.color }
    }
    Rectangle {
        x: 31; y: 14; height: 80; width: 140; radius: 8
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: "#0842c4" }
            GradientStop { position: 1; color: "#37b6fb" }
        }
        border.width: 4; border.color: art.d.dark ? "#c1e6ff" : "white"
        Rectangle {
            x: 67; y: 15; width: 85; height: 56; radius: 7; color: "#33053889"
        }
        Rectangle {
            x: 71; y: 10; width: 81; height: 54; radius: 6; color: "#f7ffff"
            Rectangle { x: 7; y: 8; width: 15; height: 37; radius: 3; color: "#a0e8dc" }
            Rectangle { x: 28; y: 8; width: 45; height: 18; radius: 3; color: "#22c2ad" }
            Rectangle { x: 28; y: 31; width: 32; height: 4; radius: 2; color: "#b0cfeb" }
            Rectangle { x: 28; y: 40; width: 40; height: 4; radius: 2; color: "#b0cfeb" }
        }
    }
    Rectangle {
        x: 14; y: 58; width: 92; height: 54; radius: 6; color: "#132e61"
        Rectangle {
            anchors.fill: parent; anchors.margins: 3; radius: 3
            gradient: Gradient {
                GradientStop { position: 0; color: "#2ee1d5" }
                GradientStop { position: 1; color: "#0a6cea" }
            }
            Rectangle {
                x: 14; y: 8; width: 57; height: 33; radius: 4; color: "#eaffff"
                Rectangle { x: 7; y: 6; width: 43; height: 5; radius: 2; color: "#80c3ff" }
                Rectangle { x: 7; y: 16; width: 19; height: 11; radius: 2; color: "#9ae6d5" }
                Rectangle { x: 30; y: 16; width: 20; height: 11; radius: 2; color: "#1680ec" }
            }
        }
    }
    Rectangle { x: 6; y: 110; width: 108; height: 6; radius: 3; color: "#5780ad" }
    Rectangle {
        x: 71; y: 34; width: 31; height: 31; radius: 16; color: "#123b85"; border.color: "#77edee"; border.width: 1
        Glyph { anchors.centerIn: parent; name: "transfer"; ink: "white"; size: 17 }
    }
}
