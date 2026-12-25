pragma ComponentBehavior: Bound
import QtQuick

// The prototype's eight gradient layers, rendered once per size by Qt SVG.
// No network request and no dependency on a browser or graphics effects.
Item {
    id: art
    property bool laptop: false
    implicitWidth: 224; implicitHeight: 146
    Accessible.ignored: true
    function wallpaper(): string {
        const [a,b,c,d,e,f] = laptop ? ["#c0e5ff","#86a6ff","#615dc3","#314ca1","#9ce8dc","#839bff"]
                                      : ["#b4e4ff","#65b1ff","#194fd7","#0b2299","#42deff","#4270ff"]
        function grad(n, stops, angle) {
            const [x,y,u,v] = angle
            return `<linearGradient id="art${n}" x1="${x}" y1="${y}" x2="${u}" y2="${v}">` +
                stops.map((color,i) => `<stop offset="${i/(stops.length-1)}" stop-color="${color}"/>`).join("") + "</linearGradient>"
        }
        const fills = grad(1,[a,b,f],[0,.15,.85,1]) + grad(2,[e,b,c,d],[0,0,.55,1]) +
            grad(3,[e,b,c,d],[.3,.24,.78,.68]) + grad(4,[a,e,b,f,c],[.19,.05,.72,.67]) +
            grad(5,[a,b,f,c,d],[0,.2,1,.9]) + grad(6,[b,a,b,c,d],[1,0,0,.85]) +
            grad(7,[b,f,d,c,f],[.16,.05,.62,1]) + grad(8,[e,b,c,d],[.98,.22,.3,.83])
        const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 500 300" width="500" height="300"><defs>${fills}</defs>
            <path fill="url(#art1)" d="M0 0H500V300H0Z"/>
            <path fill="url(#art2)" d="M0 199C102 103 94 156 148 100S251 38 375 -9H500V224L0 320Z"/>
            <path fill="url(#art5)" d="M0 238C139 169 152 117 173 88C213 34 274 70 309 28C328 5 393 4 411 65C436 150 283 234 142 245L0 270Z"/>
            <path fill="url(#art3)" d="M0 287C109 254 144 201 151 147C161 73 260 129 317 60C353 15 396 56 375 132C330 243 206 281 0 320Z"/>
            <path fill="url(#art4)" d="M25 300C139 264 191 235 207 146C219 75 387 147 438 20C476 -59 520 2 525 78L494 280L300 321Z"/>
            <path fill="url(#art8)" d="M522 294L141 313C261 277 201 160 288 146C449 119 459 89 500 47Z"/>
            <path fill="url(#art6)" d="M180 310C304 256 261 200 344 180C419 162 469 151 507 115L507 320Z"/>
            <path fill="url(#art7)" d="M211 308C339 286 328 188 502 184V321Z"/>
            <path fill="url(#art4)" d="M333 300C393 264 403 224 502 235V303Z"/>
        </svg>`
        return "data:image/svg+xml;base64," + Qt.btoa(Array.from(svg, c => c.charCodeAt(0)))
    }
    Item {
        anchors.centerIn: parent; width: 338; height: 220
        scale: Math.min(art.width / width, art.height / height)
        Rectangle { x: 35; y: 192; width: 268; height: 12; radius: 6; color: "#130d3259" }
        Rectangle {
            x: 145; y: 160; width: 48; height: 38; visible: !art.laptop
            gradient: Gradient { GradientStop { position: 0; color: "#536b89" } GradientStop { position: 1; color: "#c5d5e8" } }
        }
        Rectangle {
            x: 32; y: art.laptop ? 12 : 6; width: 274; height: 166; radius: 12
            color: "#17243a"; border.width: 2; border.color: "#59718e"
            Image {
                anchors.fill: parent; anchors.margins: 7
                source: art.wallpaper()
                sourceSize.width: 520; sourceSize.height: 304
                fillMode: Image.Stretch; mipmap: true; smooth: true
            }
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            y: art.laptop ? 177 : 192; width: art.laptop ? 322 : 105; height: art.laptop ? 13 : 9; radius: 5
            gradient: Gradient {
                GradientStop { position: 0; color: "#c5d6ec" }
                GradientStop { position: .6; color: "#a0b3c9" }
                GradientStop { position: 1; color: "#536b89" }
            }
            Rectangle { anchors.horizontalCenter: parent.horizontalCenter; visible: art.laptop; width: 47; height: 4; radius: 2; color: "#6c829c" }
        }
    }
}
