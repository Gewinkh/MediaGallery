import QtQuick

// Lange Listen (Tags, Kategorien in Menues und Einstellungen): zuerst nur so viele Zeilen, wie in eine Fensterhoehe
// passen, der Rest folgt in Haeppchen auf den naechsten Bildern. 403 Tags am Stueck hielten ein Menue rund 0,4 s auf.
QtObject {
    id: lazy

    property real viewHeight: 1080
    property real rowHeight: 28         // Vorgabe: Mindesthoehe einer MenuItem-Zeile im App-Stil
    property int  budget: 4             // ms je Bild fuers Anlegen; den Rest braucht das Menue zum Auslegen
    readonly property ListModel model: ListModel {}

    property var    _src: []
    property var    _map: null
    property string _key: ""
    property FrameAnimation _takt: FrameAnimation { onTriggered: lazy._nachlegen() }

    // Gleicher Schluessel = Zeilen bleiben stehen; liefert true, wenn neu gebaut wurde.
    function fill(list, key, map) {
        if (key === _key)
            return false
        _takt.stop()
        _key = key
        _src = list
        _map = map
        model.clear()
        _append(Math.ceil(Math.max(viewHeight, 600) / rowHeight) + 1)
        return true
    }

    function _append(n) {
        const end = Math.min(_src.length, model.count + n)
        const neu = []
        for (let i = model.count; i < end; i++)
            neu.push(_map(_src[i]))
        if (neu.length > 0)
            model.append(neu)
        if (model.count < _src.length) _takt.start()
        else _takt.stop()
    }
    function _nachlegen() {
        const ab = Date.now()
        do lazy._append(3)
        while (_takt.running && Date.now() - ab < lazy.budget)
    }
}
