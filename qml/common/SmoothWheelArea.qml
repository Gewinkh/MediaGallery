import QtQuick
import MediaGallery 1.0

// Der eine Weg fuer Rad und Touchpad in jeder rollbaren Flaeche; bei ScrollView dessen `contentItem` angeben. MouseArea,
// weil ein interaktives Flickable Radereignisse vor jedem WheelHandler selbst verarbeitet.
MouseArea {
    id: wheelArea

    property Item flickable: null

    property real stepFactor: 0.45
    //  Feste Strecke je Rastung statt eines Anteils der Sicht; das Touchpad rollt dann 1:1.
    property real stepPixels: 0
    property bool smallSteps: false   // nur das Rad: die Strecke bestimmt den Schritt je Bild, nicht die Dauer
    readonly property real wheelShare: wheelArea.smallSteps ? 0.25 : 1

    //  Anteil der Sichtbreite fuer die zweite Achse (Umschalt, Querrad, Touchpad seitlich); 0 = keine.
    property real crossFactor: 0
    property Item crossFlickable: flickable
    property int crossModifiers: Qt.ShiftModifier

    //  Zuerst gefragt (Strg+Rad zoomt); `true` = verbraucht.
    property var intercept: null
    signal scrolled(real target)

    readonly property ScrollMotion motion: ScrollMotion {
        id: hauptachse
        flickable: wheelArea.flickable
        horizontal: wheelArea.horizontal
        onDriven: wheelArea.edgeMoved()
    }
    //  Randrollen: solange ein Zug am Rand steht, rollt die Flaeche mit `edgeSpeed` px/s (negativ = zurueck).
    property alias edgeSpeed: hauptachse.speed
    signal edgeMoved()
    readonly property ScrollMotion crossMotion: ScrollMotion {
        flickable: wheelArea.crossFlickable
        horizontal: true
    }

    //  Horizontal gilt „Rad hoch = nach rechts", wie in Browsern und Editoren.
    property bool horizontal: false

    property int requiredModifier: Qt.NoModifier   // gesetzt: ohne ihn läuft das Rad nach unten durch

    //  Deckende Flaeche, die mitrollt: der Software-Zeichner meldet KWin dann ein Rechteck je Bild statt ~300.
    //  Neben dem Inhalt: ein zweites Kind darin nimmt `ScrollView` die eigene Inhaltshoehe.
    property color backdrop: "transparent"
    Loader {
        active: wheelArea.backdrop.a > 0 && wheelArea.flickable !== null
        parent: wheelArea.flickable ? wheelArea.flickable : wheelArea
        z: -1
        sourceComponent: Rectangle {
            readonly property Item fl: wheelArea.flickable
            x: -fl.contentX
            y: -fl.contentY
            width: Math.max(fl.contentWidth, fl.width)
            height: Math.max(fl.contentHeight, fl.height)
            color: wheelArea.backdrop
        }
    }

    //  Direktes Kind des Flickable, nicht von `contentItem`: bleibt beim Scrollen stehen.
    parent: flickable
    anchors.fill: parent
    acceptedButtons: Qt.NoButton
    z: 2

    //  Strecke eines Ereignisses (`winkel` 120 = eine Rastung), hier allein wirkt die eingestellte Geschwindigkeit.
    function distance(winkel, pixel, rastung) {
        const roh = wheelArea.stepPixels > 0 && pixel !== 0 ? pixel
                  : winkel !== 0 ? winkel / 120 * rastung : pixel * 1.6
        return roh * App.scrollSpeed
    }
    function notchSize() {
        return wheelArea.stepPixels > 0 ? wheelArea.stepPixels : wheelArea.motion.viewSize * wheelArea.stepFactor
    }
    //  Nur die Phase trennt Finger und Rad: ein feines Rad liefert auch `pixelDelta`.
    function _rolle(achse, wheel, weg) {
        if (weg === 0 || achse.maxPos() <= achse.minPos()) return false
        if (wheel.phase !== Qt.NoScrollPhase) achse.pan(weg)
        else achse.glideBy(weg * wheelArea.wheelShare)
        return true
    }

    onWheel: function(wheel) {
        if (!wheelArea.flickable
            || (wheelArea.requiredModifier !== Qt.NoModifier && !(wheel.modifiers & wheelArea.requiredModifier))) {
            wheel.accepted = false
            return
        }
        wheel.accepted = true
        if (wheelArea.intercept && wheelArea.intercept(wheel)) return

        if (wheelArea.crossFactor > 0) {
            const taste = (wheel.modifiers & wheelArea.crossModifiers) !== 0
            if (taste || Math.abs(wheel.angleDelta.x) + Math.abs(wheel.pixelDelta.x)
                         > Math.abs(wheel.angleDelta.y) + Math.abs(wheel.pixelDelta.y)) {
                const dx = wheel.angleDelta.x !== 0 || wheel.pixelDelta.x !== 0
                const weg = wheelArea.distance(dx ? wheel.angleDelta.x : wheel.angleDelta.y,
                                               dx ? wheel.pixelDelta.x : wheel.pixelDelta.y,
                                               wheelArea.crossMotion.viewSize * wheelArea.crossFactor)
                //  Mit Taste: Rad runter = nach links (Nutzerwunsch).
                wheelArea._rolle(wheelArea.crossMotion, wheel, taste ? weg : -weg)
                return
            }
        }

        //  Rad hoch = Inhalt nach oben; waagerechte Leisten nach RECHTS, das holt abgeschnittene Bedienelemente herein.
        const weg = wheelArea.distance(wheel.angleDelta.y, wheel.pixelDelta.y, wheelArea.notchSize())
        if (wheelArea._rolle(wheelArea.motion, wheel, wheelArea.horizontal ? weg : -weg))
            wheelArea.scrolled(wheelArea.motion.to)
    }
}
