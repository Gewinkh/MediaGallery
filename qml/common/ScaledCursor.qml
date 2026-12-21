import QtQuick

// Schreibmarke eines Textfelds, dessen Satz fest liegt und nur skaliert wird: die eingebaute Marke schrumpfte mit
// und verschwaende. Bezieht alles vom Textfeld, das Qt ihr als Elternteil gibt.
Rectangle {
    id: marke
    property bool an: true
    readonly property bool aktiv: parent !== null && parent.cursorVisible === true
    width: parent && parent.scale > 0 ? 1 / parent.scale : 1
    color: parent ? parent.color : "black"
    visible: aktiv && an
    //  Nach jeder Bewegung steht die Marke erst wieder sichtbar.
    onXChanged: neu()
    onYChanged: neu()
    onAktivChanged: neu()
    function neu() { an = true; if (takt.running) takt.restart() }
    Timer {
        id: takt
        interval: Math.max(1, Application.styleHints.cursorFlashTime / 2)
        repeat: true
        running: marke.aktiv && Application.styleHints.cursorFlashTime > 0
        onTriggered: marke.an = !marke.an
    }
}
