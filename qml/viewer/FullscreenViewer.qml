pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import MediaGallery 1.0
import "../common"
import "../docx"
import "../image"
import "../pdf"
import "../tags"

// Vollbild-Anzeige-Verbund: Dispatch nach Medientyp über EINEN Loader, also ist nur das aktive Medium
// dekodiert. Navigation ausschließlich über die Proxy-Reihenfolge - keine eigene Liste.
FocusScope {
    id: root
    focus: true

    signal backRequested()
    signal addFileRequested()

    signal paneDragStarted()
    signal paneDragMoved(real x, real y)
    signal paneDragEnded(real x, real y)
    signal paneDragCanceled()

    // `splitActive` = mehr als eine Datei offen: die Kopfleiste wird zur Ziehfläche fürs Docking, das immersive
    // Vollbild (F) entfällt. `canAddMore` steuert die Sichtbarkeit des "+"-Knopfes.
    property bool splitActive: false
    property bool canAddMore: true

    // Immersives Vollbild (F): keine Kachel-Chrome mehr, übrig bleibt allein die Steuerleiste der Surface. Der
    // Preis ist gewollt - die Kopfleiste ist zugleich die Ziehfläche fürs Docking, ohne sie lässt sich eine Kachel
    // nicht umsortieren; F/Esc holt sie zurück. `optionsVisible` gilt je HÄLFTE, nicht appweit.
    property bool optionsVisible: App.optionsVisible

    property bool immersive: false
    readonly property bool immersiveCapable: root.path.length > 0
    readonly property bool immersiveActive: root.immersive
    signal immersiveToggleRequested()

    function mediaPositionMs() {
        return (surface.item && surface.item.playbackPositionMs !== undefined)
               ? surface.item.playbackPositionMs : -1
    }
    function mediaRunning() {
        return !!(surface.item && surface.item.playbackRunning === true)
    }
    function pauseMedia() {
        if (surface.item && typeof surface.item.pausePlayback === "function")
            surface.item.pausePlayback()
    }

    // Alle fensterweiten Kürzel dieser Kachel hängen an `paneActive`: ohne die Bindung definieren bei 2-4 offenen
    // Kacheln ALLE dieselben `Qt.WindowShortcut`-Sequenzen - Qt meldet Mehrdeutigkeit und feuert KEINES.
    property bool paneActive: true
    signal paneActivated()

    property string startPath: ""

    property int    currentRow: -1
    property string path: ""
    //  Typtabelle wie `MediaItem.h` ▸ `MediaType`. Der frühere Kommentar
    //  nannte 5 „Unknown" - das stimmte seit dem DOCX-Editor nicht mehr
    //  und hätte beim nächsten Lesen in die Irre geführt.
    property int    type: 5          // 0 Image,1 Video,2 Audio,3 Pdf,4 Text/HTML,5 Docx
    property string displayName: ""
    property var    tags: []
    property var    dateTime
    property bool   randomNext: false
    // Weiterspielen: Wiederholung je Kachel (0 aus, 1 eine, 2 alle), umgeschaltet in der Steuerleiste.
    property int    autoRepeat: 0

    property bool _htmlPreview: true
    function _isHtmlPath(p) {
        var dot = p.lastIndexOf(".")
        if (dot < 0) return false
        var ext = p.substring(dot + 1).toLowerCase()
        return ext === "html" || ext === "htm"
    }
    readonly property bool _isWebRenderable: root.type === 4 && root._isHtmlPath(root.path)

    //  Markdown: gerendert zuerst, der Rohtext ueber denselben Schalter wie bei Tabellen (`_datevTable`).
    property bool _isMarkdown: false
    function _isMarkdownPath(p) {
        var dot = p.lastIndexOf(".")
        if (dot < 0) return false
        var ext = p.substring(dot + 1).toLowerCase()
        return ext === "md" || ext === "markdown" || ext === "mmd"
    }
    readonly property bool _hatRohtext: root._isDatev || root._isTable || root._isMarkdown

    //  DATEV-Buchungsstapel: erkannt am INHALT, nicht an der Endung - dieselbe
    //  Datei kommt als .csv UND als .txt. Einmal je Pfad gelesen, nicht je Bild.
    property bool _isDatev: false
    property bool _datevTable: true
    readonly property bool _showDatevTable: root._isDatev && root._datevTable

    //  Gewoehnliche Tabellendatei (.csv/.tsv). Dieselbe Mechanik, aber eine
    //  andere Flaeche: die DATEV-Ansicht DEUTET (Dateikopf, Summen, nie
    //  schreiben), die Tabellenansicht zeigt nur, was dasteht.
    property bool _isTable: false
    //  Zeilen- und Spaltennummern in der Tabelle. Gehoert dem Viewer, nicht der
    //  Flaeche: der Schalter sitzt in der oberen Leiste und muss den Wechsel
    //  DATEV <-> Tabelle ueberdauern.
    property bool _tableNumbers: false

    //  Eine Tabellendatei zeigt BEIDES: die Tabelle im `surface`-Loader und den
    //  Rohtext in einem eigenen daneben. Der Rohtext entsteht erst beim ersten
    //  Hinschauen und BLEIBT dann stehen - wuerde er beim Umschalten zerstoert,
    //  waere mit ihm die Undo-Historie weg (Strg+Z nach einem Blick in die
    //  Tabelle tat nichts mehr).
    property bool _rohtextGesehen: false
    //  Hat der Rohtext seit dem letzten Umschalten geschrieben? `dirty` allein reicht nicht: das Auto-Speichern
    //  setzt es zurueck, und die andere Flaeche zeigte dann den alten Stand.
    property bool _rohtextGeaendert: false
    //  Ein Haken in der gerenderten Markdown-Ansicht, den der verdeckte Rohtext nicht selbst nachtragen konnte: er liest
    //  beim Zeigen neu.
    property bool _gerendertGeschrieben: false
    //  Erster Wechsel zum Rohtext einer Markdown-Datei: die gerenderte Sicht bleibt stehen, bis der Text eingehaengt ist.
    //  Sonst kamen leere Seite, Platzhalter ab Zeile 1 und dann die Zielzeile nacheinander - ein Flackern.
    property bool _rohtextDeckt: false
    function _rohtextAufdecken() {
        if (!root._rohtextDeckt) return
        root._rohtextDeckt = false
        //  Was das Rad waehrenddessen in der gerenderten Sicht gerollt hat, gilt auch im Rohtext.
        const g = surface.item && surface.item.topSourceLine ? surface.item : null
        if (g && rohtext.item && root._rohtextAktiv) rohtext.item.showSourceLine(g.topSourceLine())
    }
    //  An der Eigenschaft selbst, nicht in den Knopf-Handlern: `_datevTable`
    //  wird auch aus dem Menue und aus Pruefstaenden gesetzt.
    //  Tabelle und Rohtext bearbeiten dieselbe Datei. Beim Umschalten schreibt
    //  die Seite, die man verlaesst, zuerst - die andere liest nur dann neu,
    //  wenn wirklich geschrieben wurde; sonst behielte sie ihren Verlauf nicht.
    on_DatevTableChanged: {
        const tabelle = surface.item && surface.item.controller !== undefined
                        ? surface.item.controller : null
        //  Markdown: dieselbe Quellzeile oben in beiden Ansichten, sonst stand man nach jedem Wechsel am Anfang.
        const gerendert = root._isMarkdown && surface.item && surface.item.topSourceLine ? surface.item : null
        if (!root._datevTable) {
            const zeile = gerendert ? gerendert.topSourceLine() : -1
            if (root._isTable && surface.item && surface.item.uebernehme) surface.item.uebernehme()
            const geschrieben = root._isTable && tabelle !== null && tabelle.modified === true
            if (geschrieben) tabelle.flush()
            if ((geschrieben || root._gerendertGeschrieben) && rohtext.item) rohtext.item.reloadFromDisk()
            root._gerendertGeschrieben = false
            root._rohtextGesehen = true
            root._rohtextDeckt = gerendert !== null && rohtext.item !== null && rohtext.item.laedt === true
            if (zeile >= 0 && rohtext.item) Qt.callLater(rohtext.item.showSourceLine, zeile)
        } else if (rohtext.item) {
            root._rohtextDeckt = false
            const zeileRoh = gerendert ? rohtext.item.topSourceLine() : -1
            const geaendert = rohtext.item.dirty === true || root._rohtextGeaendert
            rohtext.item.save()
            root._rohtextGeaendert = false
            if (geaendert && tabelle) tabelle.reload()
            if (geaendert && gerendert && gerendert.reload) gerendert.reload(zeileRoh)
            else if (gerendert) gerendert.showSourceLine(zeileRoh)
        }
    }
    readonly property bool _rohtextAktiv: root._hatRohtext && !root._datevTable
    readonly property bool _gerendertZeigen: !root._rohtextAktiv || root._rohtextDeckt
    readonly property bool _showTable: root._isTable && !root._isDatev && root._datevTable
    readonly property bool _showWebPreview:  root._isWebRenderable && root._htmlPreview

    // Lade-Gating: Die schwere Medien-/PDF-Last erst NACH dem StackView-Übergang
    // anstoßen (Status Active) -> die Öffnen-Animation läuft flüssig über einen
    // leichten Platzhalter statt gegen das synchrone PDF-Laden/Erstrendern.
    property bool   _loaded: false
    property int    _startType: -1   // Medientyp des Einstiegspfads (schon VOR _loaded bekannt)

    // PDF (3) und Bild (0) tragen beide einen Editor mit derselben Track-Changes-API - der Knopf ist deshalb für
    // beide derselbe.
    readonly property var _trackCtl: ((root.type === 3 || root.type === 0) && surface.item
                                      && surface.item.editCtl !== undefined)
                                     ? surface.item.editCtl : null
    //  Der Controller der gezeigten Tabelle (CSV oder DATEV) - fuer den Filter.
    readonly property var _tabCtl: ((root._showTable || root._showDatevTable) && surface.item
                                    && surface.item.controller !== undefined)
                                   ? surface.item.controller : null
    function _spaltenName(idx) {
        if (!root._tabCtl || idx < 0) return App.uiText(App.language, "TableFilterAll")
        const liste = root._tabCtl.columns
        for (var i = 0; i < liste.length; ++i)
            if (liste[i].index === idx && liste[i].title.length > 0) return liste[i].title
        return App.uiText(App.language, "TableColumnN").arg(idx + 1)
    }
    readonly property var _pdfCtl: (root.type === 3 && surface.item
                                    && surface.item.editCtl !== undefined)
                                   ? surface.item.editCtl : null
    readonly property bool _pdfReady: root._loaded && surface.item !== null && surface.item.docReady === true
    readonly property bool pdfLoading: (root._loaded ? root.type : root._startType) === 3 && !root._pdfReady

    property bool _skelVisible: false
    Timer { id: skelDelay; interval: 300; repeat: false
            onTriggered: root._skelVisible = root.pdfLoading }
    onPdfLoadingChanged: {
        if (root.pdfLoading) { root._skelVisible = false; skelDelay.restart() }   // (neu) am Laden -> 300ms warten
        else { skelDelay.stop(); root._skelVisible = false }                       // fertig / kein PDF -> weg
    }

    function _maybeLoad() {
        if (root._loaded) return
        if (StackView.status === StackView.Active || StackView.view === null) {
            loadPath(startPath)       // setzt type/path …; surface noch inaktiv
            root._loaded = true       // aktiviert den Surface-Loader (onItemChanged setzt source)
            root.forceActiveFocus()
        }
    }

    Component.onCompleted: {
        var r = galleryModel.rowForPath(startPath)
        root._startType = (r >= 0) ? galleryModel.mediaTypeAt(r) : -1
        root.forceActiveFocus(); _maybeLoad()
        Viewer.viewOpened()
    }
    Component.onDestruction: { releaseCurrent(); Viewer.viewClosed() }
    StackView.onStatusChanged: _maybeLoad()

    function loadPath(p) {
        var r = galleryModel.rowForPath(p)
        if (r < 0) r = galleryModel.count > 0 ? 0 : -1
        loadRow(r)
    }

    function loadRow(r) {
        if (r < 0 || r >= galleryModel.count) { root.backRequested(); return }
        //  Dieselbe Datei nicht freigeben: `source` aendert sich nicht, die Flaeche bliebe leer stehen.
        if (surface.item && galleryModel.filePathAt(r) === root.path) { currentRow = r; return }
        releaseCurrent()
        root._wechselt = true
        currentRow  = r
        path        = galleryModel.filePathAt(r)
        type        = galleryModel.mediaTypeAt(r)
        displayName = galleryModel.displayNameAt(r)
        tags        = galleryModel.tagsAt(r)
        dateTime    = galleryModel.dateTimeAt(r)
        //  NACH `type`, nicht in `onPathChanged`: `path` wird oben zuerst
        //  gesetzt, dort staende noch der Typ der vorigen Datei.
        root._isDatev = (type === 4) && Viewer.isDatevFile(path)
        root._isTable = (type === 4) && !root._isDatev && Viewer.isTableFile(path)
        root._isMarkdown = (type === 4) && !root._isDatev && !root._isTable && root._isMarkdownPath(path)
        //  Neue Datei, neue Historie: der Rohtext wird erst wieder erzeugt,
        //  wenn jemand hinschaut.
        root._rohtextGesehen = false
        root._rohtextDeckt = false
        root._rohtextGeaendert = false
        root._gerendertGeschrieben = false

        //  Vor dem Aufbau der Flaeche, nicht darin: die Meldungen entstehen
        //  schon beim Einlesen der Quelle.
        if (type === 1 || type === 2) Viewer.quietMediaLogs()

        if (type === 1 && App.videoPlayback === "external") {
            Viewer.openExternally(path)
        }

        root._wechselt = false

        // Inhalt explizit nachziehen: bei Navigation zwischen Medien GLEICHEN Typs bleibt das Loader-Item dasselbe
        // (`onItemChanged` feuert nicht), der alte Inhalt bliebe sonst stehen.
        if (surface.item && surface.item.hasOwnProperty("source"))
            surface.item.source = path
        if (rohtext.item) rohtext.item.source = path
    }

    readonly property var _textCtl: {
        if (rohtext.item && rohtext.visible) return rohtext.item
        return (surface.item && surface.item.exportPdf !== undefined) ? surface.item : null
    }

    //  Vor dem Verschieben der Datei geht die Kachel zu; offen schriebe sie spaeter an den alten Ort. Video und Audio
    //  schreiben nie und duerfen weiterlaufen.
    OpenDocument {
        id: offen
        path: root._loaded && root.type !== 1 && root.type !== 2 ? root.path : ""
        exporting: [surface.item, rohtext.item].some((f) => !!f && f.pdfBusy === true)
        onCloseRequested: root._loslassen()
    }
    function _loslassen() {
        root.releaseCurrent()
        for (const flaeche of [surface.item, rohtext.item])
            if (flaeche && flaeche.hasOwnProperty("source")) flaeche.source = ""
        if (root._benennt) { root.path = ""; return }
        offen.path = ""
        root.backRequested()
    }

    //  Was in dieser Kachel zuletzt den Fokus hatte, bevor ihn das Namensfeld nahm.
    property Item _fokusVorher: null
    readonly property Item _fokus: root.activeFocus ? root.Window.activeFocusItem : null
    on_FokusChanged: if (root._fokus && root._fokus !== nameEdit) root._fokusVorher = root._fokus

    //  Aus dem eigenen Namensfeld: die Flaechen bleiben stehen und zeigen danach auf den neuen Pfad. false = der Name
    //  blieb der alte, den Grund nennt die Statuszeile.
    property bool _benennt: false
    function _umbenennen(name) {
        const alt = root.path
        const flaechen = [surface.item, rohtext.item].filter((f) => !!f)
        if (!offen.renamesWhileOpen || !flaechen.every((f) => !!f.startRename && f.startRename())) {
            for (const f of flaechen) if (f.endRename) f.endRename("")
            return root._umbenennenNeuOeffnen(name)
        }
        offen.setStays(true)
        const neu = mediaModel.renameItem(alt, name)
        offen.setStays(false)
        const da = neu.length > 0 && neu !== alt
        for (const f of flaechen) f.endRename(da ? neu : "")
        if (!da) return neu.length > 0
        root.path = neu
        //  Der Filter kann die Datei unter dem neuen Namen ausblenden; offen bleibt sie trotzdem.
        root.currentRow = galleryModel.rowForPath(neu)
        root.displayName = name
        return true
    }
    //  Der Ausweg (Windows, oder die Flaeche liest gerade): die Kachel gibt die Datei her wie beim Schliessen, bleibt aber
    //  stehen und oeffnet sie unter dem neuen Namen, wo es geht an derselben Stelle.
    function _umbenennenNeuOeffnen(name) {
        const alt = root.path
        const f = surface.item
        const text = root._rohtextAktiv && rohtext.item ? rohtext.item : f
        const zeile = text && text.topSourceLine ? text.topSourceLine() : -1
        const film = !!f && !!f.letGoForRename
        root._benennt = true
        if (film) f.letGoForRename()
        const neu = mediaModel.renameItem(alt, name)
        root._benennt = false
        if (!film && root.path === alt && (neu.length === 0 || neu === alt)) return neu.length > 0
        root.path = neu.length > 0 ? neu : alt
        //  Der Filter kann die Datei unter dem neuen Namen ausblenden; offen bleibt sie trotzdem.
        root.currentRow = galleryModel.rowForPath(root.path)
        if (neu.length > 0) root.displayName = name
        root._rohtextGeaendert = false
        root._gerendertGeschrieben = false
        for (const flaeche of [f, rohtext.item]) {
            if (flaeche && flaeche.moveTo) { flaeche.moveTo(root.path, zeile); continue }
            if (!flaeche || !flaeche.hasOwnProperty("source")) continue
            flaeche.source = root.path
            if (zeile > 0 && flaeche.showSourceLine) flaeche.showSourceLine(zeile)
        }
        return neu.length > 0
    }

    function releaseCurrent() {
        if (surface.item && surface.item.release)
            surface.item.release()
        if (rohtext.item && rohtext.item.release)
            rohtext.item.release()
        Viewer.releaseLater()
    }

    // Geblättert wird INNERHALB des Ordners, aus dem die offene Datei stammt: seit aufgeklappte Unterordner in
    // derselben Liste stehen, wäre "nächste Zeile" sonst ein Sprung über die Ordnergrenze. -1 = nichts anzusteuern.
    function nextRow() {
        if (galleryModel.count === 0) return
        if (randomNext) {
            var rnd = galleryModel.randomRow(currentRow)
            if (rnd >= 0) loadRow(rnd)
            return
        }
        var n = galleryModel.stepRow(currentRow, 1)
        if (n >= 0) loadRow(n)
    }
    //  Am Ende einer Video-/Audiodatei: die naechste gleicher Art im selben Ordner. `startAt` nur bei einem
    //  Sprung von Hand - es mischt neu, und dann kaeme eine Datei vor Rundenende ein zweites Mal.
    PlayQueue {
        id: autoQueue
        shuffle: root.randomNext
        repeat: root.autoRepeat
    }
    function _playNext() {
        if (!App.autoPlay || (root.type !== 1 && root.type !== 2) || !surface.item) return
        autoQueue.setItems(galleryModel.sameKindPaths(root.currentRow))
        if (autoQueue.currentPath !== root.path && !autoQueue.startAt(root.path)) return
        const next = autoQueue.advance(true)
        if (next.length === 0) return
        //  Dieselbe Datei aendert `source` nicht - sie muss von vorn gestartet werden.
        if (next === root.path) surface.item.restart()
        else root.loadPath(next)
    }

    function prevRow() {
        if (galleryModel.count === 0) return
        var p = galleryModel.stepRow(currentRow, -1)
        if (p >= 0) loadRow(p)
    }

    Rectangle { anchors.fill: parent; color: "#0a0a0a" }

    //  Ueber allem und laesst jedes Druecken durch. Ein TapHandler sah keines, das der Inhalt annahm (Text, Seite):
    //  ein Klick in den Text liess die Kachel inaktiv, Strg+A traf die andere. Den Fokus holt der Druck nur von
    //  aussen: eine Seite nimmt ihn nicht selbst, und die TextArea der anderen Kachel schluckte sonst Strg+C.
    MouseArea {
        anchors.fill: parent
        z: 1000
        acceptedButtons: Qt.AllButtons
        onPressed: (mouse) => {
            root.paneActivated()
            if (!root.activeFocus) root.forceActiveFocus()
            mouse.accepted = false
        }
    }

    BusyIndicator {
        anchors.centerIn: parent
        running: !root._loaded && root._startType !== 3
        visible: running
        z: 50
    }

    // Sofort eine leere weiße Seite statt Blackscreen; dauert das Laden länger als 300 ms, blenden Balken und
    // Shimmer darüber ein. Größe, Position und Seitenweiß spiegeln die spätere PDF-Seite.
    Item {
        id: pdfSkeleton
        anchors.fill: parent
        z: 50
        visible: opacity > 0.01
        opacity: root.pdfLoading ? 1 : 0          // leere Seite SOFORT beim Laden; weg, sobald fertig

        readonly property real _vpTop:    (topBar.visible ? topBar.height : 0) + 40
        readonly property real _vpBottom: root.height
        readonly property real _vpW:      root.width
        readonly property real _vpH:      Math.max(0, _vpBottom - _vpTop)
        readonly property real _fit:      Math.max(0, Math.min((_vpW - 24) / 595, (_vpH - 24) / 842))

        Rectangle {
            id: skelPage
            width:  595 * pdfSkeleton._fit
            height: 842 * pdfSkeleton._fit
            x: (parent.width - width) / 2
            y: pdfSkeleton._vpTop
            color: "#fbfbfa"
            clip: true

            Item {
                id: skelContent
                anchors.fill: parent
                opacity: root._skelVisible ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 220; easing.type: Easing.OutQuad } }

                Column {
                    id: skelLines
                    anchors {
                        left: parent.left;  leftMargin:  skelPage.width * 0.11
                        right: parent.right; rightMargin: skelPage.width * 0.11
                        top: parent.top;     topMargin:   skelPage.height * 0.11
                    }
                    spacing: skelPage.height * 0.0265

                    Rectangle { width: parent.width * 0.58; height: skelPage.height * 0.040
                                radius: 4; color: "#d9d9d4" }
                    Item { width: 1; height: skelPage.height * 0.028 }   // Absatzabstand

                    Repeater {
                        model: [0.99, 0.95, 0.98, 0.72,
                                0.97, 0.93, 0.99, 0.90, 0.58,
                                0.96, 0.99, 0.91, 0.66,
                                0.98, 0.94, 0.80]
                        Rectangle {
                            //  `pragma ComponentBehavior: Bound` (Zeile 1) verlangt die
                            //  ausdrückliche Deklaration - ohne sie blieb `modelData`
                            //  undefiniert (ReferenceError, Balkenbreite NaN).
                            required property real modelData
                            width: parent.width * modelData
                            height: skelPage.height * 0.0215
                            radius: 3
                            color: "#e5e5e1"
                        }
                    }
                }

                Rectangle {
                    id: skelSheen
                    height: skelPage.height * 1.5
                    width:  skelPage.width * 0.42
                    y: -skelPage.height * 0.25
                    rotation: 14
                    opacity: 0.9
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: "transparent" }
                        GradientStop { position: 0.5; color: Qt.rgba(1, 1, 1, 0.55) }
                        GradientStop { position: 1.0; color: "transparent" }
                    }
                    SequentialAnimation on x {
                        running: root._skelVisible
                        loops: Animation.Infinite
                        NumberAnimation { from: -skelPage.width * 0.6; to: skelPage.width * 1.15
                                          duration: 1150; easing.type: Easing.InOutQuad }
                        PauseAnimation { duration: 360 }
                    }
                }
            }
        }
    }

    //  Waehrend loadRow Pfad, Typ und Art setzt: jeder Zwischenstand baute sonst eine Flaeche (von HTML zu PDF las
    //  ein TextSurface die PDF eine Sekunde lang als Text).
    property bool _wechselt: false
    //  Die verdeckte Seite (Rohtext oder gerendert) behält ihre Größe: sonst legte sie bei jedem Teilerschritt unsichtbar
    //  das ganze Dokument neu aus (840-KB-Markdown im Splitscreen: 7 Bilder/s). Ohne Anker bleibt die letzte Größe stehen.
    Loader {
        id: surface
        anchors.fill: root._gerendertZeigen ? parent : undefined
        active: root._loaded
        visible: root._gerendertZeigen
        onItemChanged: {
            if (!item) return
            if (item.hasOwnProperty("kind"))
                item.kind = (root.type === 1) ? "external" : "unsupported"
            if (item.hasOwnProperty("source")) item.source = root.path
        }
    }
    Binding {
        target: surface
        property: "source"
        when: !root._wechselt
        restoreMode: Binding.RestoreNone
        // URL statt Typname - der entscheidende Unterschied für den Start: ein Typname (`PdfSurface {}`) zwingt QML,
        // alle Flächen samt Kindern schon beim Übersetzen zu laden (gemessen rund 100 ms je Start).
        value: {
            switch (root.type) {
            case 0:  return "qrc:/qml/image/ImageSurface.qml"
            case 1:  return (App.videoPlayback === "external")
                            ? "qrc:/qml/viewer/ViewerNote.qml"
                            : "qrc:/qml/viewer/VideoSurface.qml"
            case 2:  return "qrc:/qml/viewer/VideoSurface.qml"   // Audio: VideoSurface mit Audio-Out
            case 3:  return "qrc:/qml/pdf/PdfSurface.qml"
            case 4:  return root._isDatev          ? "qrc:/qml/datev/DatevSurface.qml"
                     : root._isTable         ? "qrc:/qml/table/TableSurface.qml"
                     : root._isMarkdown      ? "qrc:/qml/viewer/MarkdownSurface.qml"
                     : root._showWebPreview  ? "qrc:/qml/viewer/HtmlOwnSurface.qml"
                                             : "qrc:/qml/viewer/TextSurface.qml"
            case 5:  return "qrc:/qml/docx/DocxSurface.qml"      // Word-Dokumente (DOCX-Editor)
            default: return "qrc:/qml/viewer/ViewerNote.qml"
            }
        }
    }

    //  Der Rohtext einer Tabellendatei. Lazy erzeugt (erst beim ersten
    //  Umschalten), danach dauerhaft - genau das haelt die Undo-Historie.
    Loader {
        id: rohtext
        anchors.fill: root._rohtextAktiv ? parent : undefined
        active: root._hatRohtext && root._rohtextGesehen
        visible: root._rohtextAktiv
        //  Verdeckt legt der Rohtext wie sichtbar aus, zeichnet aber nicht; das Rad geht an die gerenderte Sicht.
        opacity: root._rohtextDeckt ? 0 : 1
        enabled: !root._rohtextDeckt
        source: "qrc:/qml/viewer/TextSurface.qml"
        onItemChanged: { if (item) item.source = root.path }
    }
    Connections {
        target: rohtext.item
        ignoreUnknownSignals: true
        function onDirtyChanged() { if (rohtext.item.dirty) root._rohtextGeaendert = true }
        function onEingehaengt() { root._rohtextAufdecken() }
        //  Abgebrochenes Laden haengt nichts ein; nach einem fertigen ist `_rohtextDeckt` schon zurueck.
        function onLaedtChanged() { if (!rohtext.item.laedt) Qt.callLater(root._rohtextAufdecken) }
    }
    //  Verweis aus einer Markdown-Datei auf eine andere Datei: liegt sie in der Galerie, blaettert der Viewer hin,
    //  sonst oeffnet sie das System.
    Connections {
        target: surface.item
        ignoreUnknownSignals: true
        function onOpenFileRequested(p) {
            if (galleryModel.rowForPath(p) >= 0) root.loadPath(p)
            else Viewer.openExternally(p)
        }
        function onSourceWritten(line, column, text) {
            if (rohtext.item && !rohtext.item.setzeZeichen(line, column, text)) root._gerendertGeschrieben = true
        }
        function onPlaybackFinished() { root._playNext() }
        function onRepeatClicked() { root.autoRepeat = (root.autoRepeat + 1) % 3 }
    }

    Binding {
        target: surface.item
        property: "repeatMode"
        value: App.autoPlay ? root.autoRepeat : -1
        when: surface.item !== null && surface.item.repeatMode !== undefined
        restoreMode: Binding.RestoreNone
    }

    // Reserviert die Höhe der oberen Leiste in der Surface, damit deren eigene Toolbar nicht mit der globalen
    // Chrome überlappt. Nur noch `topInset`; `bottomInset` bleibt Teil des Surface-Vertrags (0).
    Binding {
        target: surface.item
        property: "topInset"
        value: (topBar.visible && !root.immersiveActive) ? topBar.height : 0
        when: surface.item !== null && (root.type === 0 || root.type === 3 || root.type === 4
                                         || root.type === 5)
        restoreMode: Binding.RestoreNone
    }
    Binding {
        target: rohtext.item
        property: "verdeckt"
        value: root._rohtextDeckt
        when: rohtext.item !== null
        restoreMode: Binding.RestoreNone
    }
    Binding {
        target: rohtext.item
        property: "topInset"
        value: (topBar.visible && !root.immersiveActive) ? topBar.height : 0
        when: rohtext.item !== null
        restoreMode: Binding.RestoreNone
    }

    //  Nur die beiden Tabellen-Flaechen kennen `showNumbers`; waehrend `_wechselt` traegt der Loader noch die alte
    //  Flaeche, die Art schon die neue - daher auch die Frage nach der Eigenschaft.
    Binding {
        target: surface.item
        property: "showNumbers"
        value: root._tableNumbers
        when: surface.item !== null && surface.item.showNumbers !== undefined
              && (root._showDatevTable || root._showTable)
        restoreMode: Binding.RestoreNone
    }
    Binding {
        target: surface.item
        property: "paneActive"
        value: root.paneActive
        when: surface.item !== null && surface.item.paneActive !== undefined
              && (root.type === 0 || root.type === 3 || root.type === 5
                                        || root._showDatevTable || root._showTable
                                        || root._showWebPreview)
        restoreMode: Binding.RestoreNone
    }


    Rectangle {
        id: topBar
        anchors { left: parent.left; right: parent.right; top: parent.top }
        //  Mit so vielen Zeilen Tags, wie es braucht; der Inhalt darunter rueckt ueber `topInset` nach.
        height: root.optionsVisible ? kopfZeilen.height + 7 : 36
        color: Qt.rgba(0, 0, 0, 0.55)
        opacity: root.barOpacity
        visible: opacity > 0.01 && (!root.immersiveActive || root._barPeek)
        Behavior on opacity { NumberAnimation { duration: 180 } }

        // Erstes Kind der Leiste, also UNTER den Bedienelementen: Knöpfe und das aktive Namensfeld behalten ihre
        // Klicks, freie Bereiche starten den Kachel-Zug - erst nach einer Bewegungsschwelle, ein Klick bleibt folgenlos.
        MouseArea {
            id: paneDragArea
            anchors.fill: parent
            enabled: root.splitActive
            preventStealing: true
            cursorShape: dragging ? Qt.ClosedHandCursor
                       : (root.splitActive ? Qt.OpenHandCursor : Qt.ArrowCursor)
            property bool  dragging: false
            property point pressPos: Qt.point(0, 0)
            onPressed: (m) => { pressPos = Qt.point(m.x, m.y); dragging = false }
            onPositionChanged: (m) => {
                if (!pressed) return
                if (!dragging
                        && Math.abs(m.x - pressPos.x) + Math.abs(m.y - pressPos.y) > 10) {
                    dragging = true
                    root.paneDragStarted()
                }
                if (dragging) {
                    var p = mapToItem(root, m.x, m.y)
                    root.paneDragMoved(p.x, p.y)
                }
            }
            onReleased: (m) => {
                if (dragging) {
                    var p = mapToItem(root, m.x, m.y)
                    root.paneDragEnded(p.x, p.y)
                }
                dragging = false
            }
            onCanceled: { if (dragging) root.paneDragCanceled(); dragging = false }
        }

        Column {
            id: kopfZeilen
            anchors { left: parent.left; right: parent.right; top: parent.top }
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            anchors.topMargin: 3
            spacing: 6

            Item {
                width: parent.width
                height: 30

                ScrollableBar {
                    id: headRightBar
                    objectName: "headRight"     // Griff fuer Tests
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    height: 30
                    width: Math.min(contentWidth, parent.width * 0.5)
                    spacing: 6

                ChromeBtn {
                    id: addBtn
                    visible: root.canAddMore
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "addfile"
                    tip: App.uiText(App.language, "SplitAddFile")
                    onActivated: root.addFileRequested()
                }

                TranslitButton {
                    id: translitBtn
                    //  Nicht bei der eigenen Ablage: dort laesst sich nichts
                    //  schreiben, der Knopf staende nur herum.
                    erlaubt: root._textCtl !== null
                             && root._textCtl.isStorage !== true
                    anchors.verticalCenter: parent.verticalCenter
                }

                //  Feste Reihenfolge: erst die DATEI, dann der Tabellen-Umschalter,
                //  die Uebersichtsspalte, ganz rechts der Vorschau-UMSCHALTER - er
                //  bleibt so in Quelle und Vorschau am selben Platz.
                ChromeBtn {
                    id: diceBtn
                    anchors.verticalCenter: parent.verticalCenter
                    visible: root.type !== 4 && root.type !== 5
                    kind: "dice"
                    tip: App.uiText(App.language, "ViewerRandom")
                    active: root.randomNext
                    onActivated: root.randomNext = !root.randomNext
                }
                //  Nur bei der eigenen Ablage: lesbar oder die Bytes.
                ChromeBtn {
                    id: rohBtn
                    visible: root._textCtl !== null
                             && root._textCtl.isStorage === true
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "raw"
                    active: root._textCtl ? root._textCtl.rawView === true : false
                    tip: App.uiText(App.language, "StorageViewTip")
                    onActivated: if (root._textCtl) root._textCtl.toggleRaw()
                }

                ChromeBtn {
                    id: datevBtn
                    visible: root._isDatev || root._isTable
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "table"
                    active: root._datevTable
                    tip: root._datevTable ? App.uiText(App.language, "DatevShowSource")
                                          : App.uiText(App.language, "DatevShowTable")
                    //  KEIN `releaseCurrent()`: hier wird nichts ersetzt, beide
                    //  Flaechen bleiben stehen. Ein Release loeschte den Text und
                    //  mit ihm die Undo-Historie.
                    onActivated: root._datevTable = !root._datevTable
                }
                ChromeBtn {
                    id: mapBtn
                    objectName: "textMapBtn"
                    visible: root._textCtl !== null
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "toc"
                    active: root._textCtl ? root._textCtl.showMap === true : false
                    tip: active ? App.uiText(App.language, "EditorMinimapClose")
                                : App.uiText(App.language, "EditorMinimapShow")
                    onActivated: if (root._textCtl) root._textCtl.showMap = !root._textCtl.showMap
                }
                ChromeBtn {
                    id: previewBtn
                    visible: root._isWebRenderable
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "html"
                    active: root._htmlPreview
                    tip: root._htmlPreview ? App.uiText(App.language, "ViewerShowSource")
                                           : App.uiText(App.language, "ViewerShowPreview")
                    onActivated: {
                        root.releaseCurrent()
                        root._htmlPreview = !root._htmlPreview
                    }
                }
                ChromeBtn {
                    id: markdownBtn
                    visible: root._isMarkdown
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "html"
                    active: root._datevTable
                    tip: root._datevTable ? App.uiText(App.language, "ViewerShowSource")
                                          : App.uiText(App.language, "ViewerShowPreview")
                    onActivated: root._datevTable = !root._datevTable
                }
                ChromeBtn {
                    id: numbersBtn
                    //  Nur, solange wirklich eine Tabelle dasteht - im Rohtext
                    //  gaebe es nichts zu nummerieren.
                    visible: root._showDatevTable || root._showTable
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "gridhead"
                    active: root._tableNumbers
                    tip: App.uiText(App.language, "TableNumbersTip")
                    onActivated: root._tableNumbers = !root._tableNumbers
                }
                }   // Ende headRightBar

                // Alles Linke steht in EINER blätterbaren Leiste (Strg + Rad): sie endet vor der rechten Knopfgruppe und kann
                // nie darüber laufen. Vorher hingen die Knöpfe in einer Kette und das Namensfeld spannte bis zur rechten
                // Gruppe - im schmalen Fenster wurde seine Breite negativ und die Gruppen überlappten.
                ScrollableBar {
                    id: headLeftBar
                    anchors.left: parent.left
                    anchors.right: headRightBar.left
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    height: 30
                    spacing: 6

                ToolButton {
                    id: backBtn
                    anchors.verticalCenter: parent.verticalCenter
                    implicitWidth: 32; implicitHeight: 26
                    padding: 0
                    onClicked: root.backRequested()
                    contentItem: Item {
                        DrawnIcon {
                            anchors.centerIn: parent
                            name: "chevron-left"
                            size: 16
                            color: "white"
                        }
                    }
                }

                Rectangle {
                    id: viewBtn
                    anchors.verticalCenter: parent.verticalCenter
                    width: viewLbl.implicitWidth + 22; height: 26; radius: 6
                    color: viewMenu.opened ? Qt.rgba(1, 1, 1, 0.18)
                         : (viewMenuHover.hovered ? Qt.rgba(1, 1, 1, 0.12) : "transparent")
                    border.width: 1
                    border.color: viewMenu.opened ? Qt.rgba(1, 1, 1, 0.35)
                                                  : Qt.rgba(1, 1, 1, 0.18)

                    Row {
                        id: viewLbl
                        anchors.centerIn: parent
                        spacing: 5
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: App.uiText(App.language, "MenuDocument")
                            color: "white"; font.pixelSize: 12
                        }
                        DrawnIcon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "chevron-down"; size: 10; color: "white"
                        }
                    }
                    HoverHandler { id: viewMenuHover }
                    TapHandler {
                        onTapped: viewMenu.popup(viewBtn, 0, viewBtn.height + 2)
                    }

                    ThemedMenu {
                        id: viewMenu
                        objectName: "documentMenu"

                        MenuItem {
                            text: App.uiText(App.language, "MetaTitle")
                            onTriggered: dateEditor.openWith(root.dateTime)
                        }
                        MenuItem {
                            visible: root._isWebRenderable
                            height: visible ? implicitHeight : 0
                            text: root._htmlPreview
                                  ? App.uiText(App.language, "ViewerShowSource")
                                  : App.uiText(App.language, "ViewerShowPreview")
                            onTriggered: {
                                root.releaseCurrent()
                                root._htmlPreview = !root._htmlPreview
                            }
                        }
                        MenuItem {
                            visible: root._isMarkdown
                            height: visible ? implicitHeight : 0
                            text: root._datevTable
                                  ? App.uiText(App.language, "ViewerShowSource")
                                  : App.uiText(App.language, "ViewerShowPreview")
                            onTriggered: root._datevTable = !root._datevTable
                        }
                        MenuItem {
                            visible: root._isDatev || root._isTable
                            height: visible ? implicitHeight : 0
                            text: root._datevTable
                                  ? App.uiText(App.language, "DatevShowSource")
                                  : App.uiText(App.language, "DatevShowTable")
                            onTriggered: root._datevTable = !root._datevTable
                        }
                        MenuItem {
                            visible: root.type === 1 && Audio.canExtractAudio(root.path)
                            height: visible ? implicitHeight : 0
                            enabled: !Audio.extractBusy
                            text: App.uiText(App.language, "AudioExtractMenu")
                            onTriggered: Audio.extractAudio(root.path)
                        }
                        // KEINE `MenuItem`s: die schließen ihr Menü beim Klick von selbst, hier soll es stehen bleiben, während das
                        // kleine Fenster daneben aufgeht. Der frühere Weg (schließen und sofort wieder öffnen) flackerte sichtbar.
                        DocMenuRow {
                            visible: root.type === 5
                            label: App.uiText(App.language, "DocxPdfNumberMenu")
                            onActivated: root._openDocPopup(pageNumPopup, this)
                        }
                        DocMenuRow {
                            visible: root.type === 5
                            label: App.uiText(App.language, "DocxPdfNumberStyleHead")
                            onActivated: root._openDocPopup(pageStylePopup, this)
                        }

                        DocMenuRow {
                            visible: root._pdfQuelle !== null
                            label: App.uiText(App.language, "TextPdfMenu")
                            onActivated: root._openDocPopup(textPdfPopup, this)
                        }

                        MenuItem {
                            visible: root._pdfCtl !== null && root._pdfCtl.ocrAvailable
                            height: visible ? implicitHeight : 0
                            enabled: root._pdfCtl !== null
                                     && !root._pdfCtl.searchableBusy
                                     && !root._pdfCtl.alreadySearchable
                            text: App.uiText(App.language, "PdfSearchableMenu")
                            onTriggered: root._pdfCtl.makeSearchable()
                        }

                        MenuSeparator { }
                        MenuItem {
                            visible: root._trackCtl !== null
                            height: visible ? implicitHeight : 0
                            text: App.uiText(App.language, "CtxRemoveEdits")
                            enabled: root._trackCtl
                                     && ((root._trackCtl.boxCount !== undefined
                                          ? root._trackCtl.boxCount
                                          : root._trackCtl.annCount) > 0)
                            onTriggered: root._trackCtl.discardAllAnnotations()
                        }
                    }
                }

                //  Filter der Tabelle, gleich neben „Dokument".
                component KopfMenueKnopf: Rectangle {
                    id: kmk
                    property string beschriftung: ""
                    property bool offen: false
                    property bool aktiv: false
                    signal geklickt()
                    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                    width: kmkZeile.implicitWidth + 22; height: 26; radius: 6
                    color: kmk.offen ? Qt.rgba(1, 1, 1, 0.18)
                         : (kmkHover.hovered ? Qt.rgba(1, 1, 1, 0.12) : "transparent")
                    border.width: 1
                    border.color: kmk.aktiv ? App.themeAccent
                                            : (kmk.offen ? Qt.rgba(1, 1, 1, 0.35) : Qt.rgba(1, 1, 1, 0.18))
                    Row {
                        id: kmkZeile
                        anchors.centerIn: parent
                        spacing: 5
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: kmk.beschriftung
                            color: "white"; font.pixelSize: 12
                        }
                        DrawnIcon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "chevron-down"; size: 10; color: "white"
                        }
                    }
                    HoverHandler { id: kmkHover }
                    TapHandler { onTapped: kmk.geklickt() }
                }

                KopfMenueKnopf {
                    id: filterBtn
                    objectName: "tableFilterButton"
                    visible: root._tabCtl !== null
                    offen: filterPopup.opened
                    aktiv: root._tabCtl !== null && root._tabCtl.filterActive
                    beschriftung: aktiv
                        ? App.uiText(App.language, "TableFilter") + ": "
                          + root._tabCtl.rowCount + "/" + root._tabCtl.totalRows
                        : App.uiText(App.language, "TableFilter")
                    onGeklickt: filterPopup.oeffne(filterBtn)
                }
                Rectangle {
                    id: trackBtn
                    visible: root._trackCtl !== null && root._trackCtl.editMode
                    anchors.verticalCenter: parent.verticalCenter
                    width: trackLbl.implicitWidth + 22; height: 26; radius: 6
                    color: trackMenu.opened ? Qt.rgba(1, 1, 1, 0.18)
                         : (trackHover.hovered ? Qt.rgba(1, 1, 1, 0.12) : "transparent")
                    border.width: 1
                    border.color: (root._trackCtl && root._trackCtl.recording)
                                  ? App.themeAccent
                                  : (trackMenu.opened ? Qt.rgba(1, 1, 1, 0.35)
                                                      : Qt.rgba(1, 1, 1, 0.18))

                    Row {
                        id: trackLbl
                        anchors.centerIn: parent
                        spacing: 5
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            visible: root._trackCtl && root._trackCtl.recording
                            width: 7; height: 7; radius: 3.5
                            color: App.themeAccent
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: App.uiText(App.language, "TrackMenuTitle")
                            color: "white"; font.pixelSize: 12
                        }
                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            visible: root._trackCtl && root._trackCtl.trackedCount > 0
                            width: cntLbl.implicitWidth + 10; height: 16; radius: 8
                            color: Qt.rgba(App.themeAccent.r, App.themeAccent.g,
                                           App.themeAccent.b, 0.35)
                            Text {
                                id: cntLbl
                                anchors.centerIn: parent
                                text: root._trackCtl ? root._trackCtl.trackedCount : 0
                                color: "white"; font.pixelSize: 10
                            }
                        }
                        DrawnIcon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "chevron-down"; size: 10; color: "white"
                        }
                    }
                    HoverHandler { id: trackHover }
                    TapHandler {
                        onTapped: trackMenu.popup(trackBtn, 0, trackBtn.height + 2)
                    }

                    ThemedMenu {
                        id: trackMenu

                        MenuItem {
                            text: App.uiText(App.language, "TrackRecord")
                            checkable: true
                            checked: root._trackCtl ? root._trackCtl.recording : false
                            onTriggered: if (root._trackCtl)
                                             root._trackCtl.recording = !root._trackCtl.recording
                        }
                        MenuSeparator { }
                        MenuItem {
                            enabled: false
                            visible: root._trackCtl && root._trackCtl.trackedCount > 0
                            height: visible ? implicitHeight : 0
                            text: App.uiText(App.language, "TrackOpenCount")
                                      .arg(root._trackCtl ? root._trackCtl.trackedCount : 0)
                        }
                        MenuItem {
                            text: App.uiText(App.language, "TrackAcceptAll")
                            enabled: root._trackCtl && root._trackCtl.trackedCount > 0
                            onTriggered: root._trackCtl.acceptAllChanges()
                        }
                        MenuItem {
                            text: App.uiText(App.language, "TrackRejectAll")
                            enabled: root._trackCtl && root._trackCtl.trackedCount > 0
                            onTriggered: root._trackCtl.rejectAllChanges()
                        }
                    }
                }

                TextField {
                    id: nameEdit
                    objectName: "fileTitle"      // Griff fuer Tests
                    visible: root.optionsVisible
                    width: Math.min(320, Math.max(140, headLeftBar.width - 260))
                    //  Fest und mit wenig Innenrand: aus der Schrift gerechnet war es hoeher als die Leiste und unten gekappt.
                    height: 26
                    topPadding: 2; bottomPadding: 2
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.displayName
                    color: "white"
                    font.pixelSize: 14; font.bold: true
                    readOnly: !root.optionsVisible
                    enabled: root.optionsVisible
                    background: Rectangle {
                        color: "transparent"
                        border.color: nameEdit.activeFocus ? App.themeAccent : "transparent"
                        border.width: 1; radius: 3
                    }
                    //  Verweigert (belegt, ungespeichert): das Feld bleibt zum Verbessern offen, Esc verwirft.
                    onAccepted: {
                        const t = text.trim()
                        if (t.length === 0 || t === root.displayName || root._umbenennen(t)) fertig()
                    }
                    onFocusChanged: if (!focus) zuruecksetzen()
                    Keys.onEscapePressed: fertig()
                    function zuruecksetzen() {
                        nameEdit.text = Qt.binding(() => root.displayName)
                        nameEdit.deselect()
                    }
                    //  Der Fokus geht dorthin zurueck, wo er vor dem Namensfeld war, sonst an die Kachel.
                    function fertig() {
                        const ziel = root._fokusVorher
                        nameEdit.focus = false
                        nameEdit.zuruecksetzen()
                        barTimer.restart()
                        if (ziel && ziel.visible && ziel.enabled) ziel.forceActiveFocus()
                        else root.forceActiveFocus()
                    }
                }
                }   // ScrollableBar (linke Gruppe der Kopfleiste)
            }

            Row {
                visible: root.optionsVisible
                width: parent.width
                spacing: 12

                Text {
                    //  Neben der ersten Zeile Tags, auch wenn es mehrere sind.
                    height: kopfTags.zeile
                    verticalAlignment: Text.AlignVCenter
                    text: root.dateTime ? Qt.formatDateTime(root.dateTime, "yyyy-MM-dd hh:mm") : ""
                    color: Qt.rgba(1, 1, 1, 0.8); font.pixelSize: 11
                }

                TagBar {
                    id: kopfTags
                    width: parent.width - 200
                    filePath: root.path
                }
            }
        }
    }

    // Zwei verschiedene Grenzen, und das ist der Kern: im Vollbild beginnt die WERKZEUGleiste des Editors bei
    // y = 0, ein breiter Auslösestreifen läge komplett über ihr. AUSLÖSEN deshalb nur an der äussersten Kante
    // (`kPeekEdge`), HALTEN dagegen, solange der Zeiger über der eingeblendeten Leiste steht.
    readonly property int kPeekEdge: 3
    property bool _barPeek: false
    property real barOpacity: 1.0
    HoverHandler {
        id: viewHover
        onPointChanged: {
            root.barOpacity = 1.0
            barTimer.restart()
            if (!root.immersiveActive) { root._barPeek = false; return }
            const y = viewHover.point.position.y
            if (y <= root.kPeekEdge)                 root._barPeek = true
            else if (y > topBar.height + 8)          root._barPeek = false
        }
    }
    onImmersiveActiveChanged: if (!root.immersiveActive) root._barPeek = false
    Timer {
        id: barTimer
        interval: 2800
        running: true
        //  Nicht waehrend des Tippens: die Leiste verschwaende samt Namensfeld.
        onTriggered: root.barOpacity = (root.type === 0 && !nameEdit.activeFocus) ? 0.0 : 1.0
    }

    MetadataDateEditor {
        id: dateEditor
        onAccepted: function(dt) {
            mediaModel.setCustomDate(root.path, dt)
            root.dateTime = dt
        }
        onCleared: mediaModel.clearCustomDate(root.path)
    }

    component DocMenuRow: Rectangle {
        id: docRow
        property string label: ""
        signal activated()

        implicitWidth: 200
        implicitHeight: visible ? 26 : 0
        height: implicitHeight
        width: docRow.ListView.view ? docRow.ListView.view.width : implicitWidth
        radius: 4
        color: docRowHover.hovered
               ? Qt.rgba(App.themeAccent.r, App.themeAccent.g, App.themeAccent.b, 0.20)
               : "transparent"

        Text {
            anchors { left: parent.left; leftMargin: 10; right: chevron.left
                      rightMargin: 6; verticalCenter: parent.verticalCenter }
            text: docRow.label
            color: App.themeTextPrimary
            font.pixelSize: 13
            elide: Text.ElideRight
        }
        DrawnIcon {
            id: chevron
            anchors { right: parent.right; rightMargin: 8
                      verticalCenter: parent.verticalCenter }
            name: "chevron-right"; size: 10
            color: App.themeTextMuted
        }
        HoverHandler { id: docRowHover }
        TapHandler { onTapped: docRow.activated() }
    }

    component ChoicePopup: Popup {
        id: choice
        property var options: []
        property int current: -1
        signal picked(int value)

        modal: false
        dim: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 4
        background: Rectangle {
            color: App.themeMenuBarBg
            border.color: App.themeBorder
            radius: 8
        }
        contentItem: Column {
            spacing: 2
            Repeater {
                model: choice.options
                delegate: Rectangle {
                    id: optRow
                    required property var modelData
                    readonly property bool sel: choice.current === modelData.value
                    width: 176
                    height: 28
                    radius: 5
                    color: optRow.sel ? App.themeAccent
                                      : (optHover.hovered ? App.themeCard : "transparent")
                    Text {
                        anchors { left: parent.left; leftMargin: 10
                                  verticalCenter: parent.verticalCenter }
                        text: optRow.modelData.text
                        color: optRow.sel ? "#ffffff" : App.themeTextPrimary
                        font.pixelSize: 12
                    }
                    HoverHandler { id: optHover }
                    TapHandler {
                        onTapped: { choice.picked(optRow.modelData.value); choice.close() }
                    }
                }
            }
        }
    }

    //  Filter der gezeigten Tabelle: Spalte, Text, Gross/Klein und ganze Zelle.
    //  Getippt wird entprellt - ein Lauf ueber eine grosse Datei kostet Zeit.
    Popup {
        id: filterPopup
        objectName: "tableFilterPopup"
        modal: false
        dim: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 10
        background: Rectangle {
            color: App.themeMenuBarBg
            border.color: App.themeBorder
            radius: 8
        }
        property bool gross: false
        property bool ganz: false
        //  „Alle" plus je eine gezeigte Spalte; ohne Namen ihre Nummer.
        function _spaltenListe() {
            const liste = [App.uiText(App.language, "TableFilterAll")]
            const spalten = root._tabCtl ? root._tabCtl.columns : []
            for (var i = 0; i < spalten.length; ++i)
                liste.push(spalten[i].title.length > 0
                           ? spalten[i].title
                           : App.uiText(App.language, "TableColumnN").arg(spalten[i].index + 1))
            return liste
        }
        function oeffne(knopf) {
            const p = knopf.mapToItem(root, 0, knopf.height + 4)
            filterPopup.x = p.x
            filterPopup.y = p.y
            const c = root._tabCtl
            //  Erst oeffnen: vorher hat das Auswahlfeld noch keine Eintraege,
            //  und eine Spalte liesse sich nicht vorwaehlen.
            filterPopup.open()
            filterSpalte.currentIndex = 0
            if (c && c.filterColumn >= 0) {
                const spalten = c.columns
                for (var i = 0; i < spalten.length; ++i)
                    if (spalten[i].index === c.filterColumn) filterSpalte.currentIndex = i + 1
            }
            filterText.text = c ? c.filterText : ""
            filterText.forceActiveFocus()
        }
        function anwenden() {
            const c = root._tabCtl
            if (!c) return
            const idx = filterSpalte.currentIndex <= 0 ? -1
                        : c.columns[filterSpalte.currentIndex - 1].index
            if (filterText.text.length === 0) c.clearFilter()
            else c.setFilter(idx, filterText.text, filterPopup.gross, filterPopup.ganz)
        }
        Timer { id: filterEntprellung; interval: 150; onTriggered: filterPopup.anwenden() }

        Row {
            spacing: 8
            ComboBox {
                id: filterSpalte
                objectName: "tableFilterColumn"
                width: 170
                //  Die Liste entsteht ERST mit dem Oeffnen. Ein Auswahlfeld
                //  baut fuer seine Hoehe jeden Eintrag als Element - an 125
                //  Spalten waren das 37 ms im GUI-Faden, und zwar bei JEDER
                //  Aenderung der Spalten, nicht erst beim Filtern.
                model: filterPopup.visible ? filterPopup._spaltenListe() : []
                onActivated: filterPopup.anwenden()
            }
            TextField {
                id: filterText
                objectName: "tableFilterText"
                width: 200
                placeholderText: App.uiText(App.language, "TableFilterPlaceholder")
                onTextEdited: filterEntprellung.restart()
                onAccepted: { filterEntprellung.stop(); filterPopup.anwenden() }
            }
            Button {
                text: "Aa"
                checkable: true
                checked: filterPopup.gross
                onClicked: { filterPopup.gross = checked; filterPopup.anwenden() }
                ToolTip.visible: hovered
                ToolTip.text: App.uiText(App.language, "EditorFindCase")
            }
            Button {
                text: App.uiText(App.language, "TableFindCellLabel")
                checkable: true
                checked: filterPopup.ganz
                onClicked: { filterPopup.ganz = checked; filterPopup.anwenden() }
                ToolTip.visible: hovered
                ToolTip.text: App.uiText(App.language, "TableFindWholeCell")
            }
            Button {
                id: filterAufheben
                implicitWidth: 32
                enabled: root._tabCtl !== null && root._tabCtl.filterActive
                contentItem: Item {
                    DrawnIcon {
                        anchors.centerIn: parent
                        name: "close"
                        size: 14
                        color: App.themeTextPrimary
                        opacity: filterAufheben.enabled ? 1.0 : 0.4
                    }
                }
                onClicked: { filterText.text = ""; if (root._tabCtl) root._tabCtl.clearFilter() }
                ToolTip.visible: hovered
                ToolTip.text: App.uiText(App.language, "TableFilterClear")
            }
        }
    }

    function _openDocPopup(pop, item) {
        const at = viewBtn.mapToItem(root, 0, viewBtn.height + 2)
        const itemY = item ? item.mapToItem(root, 0, 0).y : at.y
        pop.x = Math.max(8, Math.min(at.x + viewMenu.width, root.width - pop.width - 8))
        pop.y = Math.max(8, Math.min(itemY, root.height - pop.height - 8))
        pop.open()
    }

    //  Wer gerade ein PDF schreiben kann: die Rohtext-Flaeche, wenn sie sichtbar ist, sonst die Flaeche selbst.
    //  Den Vertrag (`pdfKind`, `pdfCount`, `pdfExport`, `pdfPages`, `pdfBusy`, `pdfFinished`) erfuellen
    //  TextSurface, MarkdownSurface, TableSurface und HtmlOwnSurface; DATEV hat ihn nicht.
    readonly property var _pdfQuelle: {
        const k = (rohtext.item && rohtext.visible) ? rohtext.item : surface.item
        return (k && k.pdfKind !== undefined) ? k : null
    }
    property bool _pdfAlle: false
    //  Seiten: 0 alle, 1 Bereich von-bis, 2 einzeln gewaehlt an der Vorschau.
    property int  _pdfModus: 0
    //  Gewaehlte Seiten (1-basiert) in Ausgabereihenfolge - wie in der Seitenauswahl der Extraktion.
    //  Jede neue Vorschau leert sie: Stil und Blatt verschieben die Seiten.
    property var  _pdfAuswahl: []
    property bool _seitenGrossOffen: false
    function _pdfZaehle() {
        if (!root._pdfQuelle || !textPdfPopup.opened) return
        if (root._pdfModus === 2) {
            root._pdfAuswahl = []
            root._pdfQuelle.pdfPreview(App.textPdfNative, App.pdfLandscape, root._pdfAlle)
        } else {
            root._pdfQuelle.pdfCount(App.textPdfNative, App.pdfLandscape, root._pdfAlle)
        }
    }
    on_PdfAlleChanged: root._pdfZaehle()
    on_PdfModusChanged: root._pdfZaehle()
    function _pdfUmschalten(seite) {
        const a = root._pdfAuswahl.slice()
        const i = a.indexOf(seite)
        if (i >= 0) a.splice(i, 1)
        else        a.push(seite)
        root._pdfAuswahl = a
    }
    function _seitenGrossOeffnen() {
        const q = root._pdfQuelle
        if (!q || q.pdfPreviewPath.length === 0 || q.pdfPages <= 0) return
        root._seitenGrossOffen = true
        seitenGrossLader.active = true
        seitenGrossLader.item.openWith([{ path: q.pdfPreviewPath, pageCount: q.pdfPages, name: root.displayName }], 0,
                             root._pdfAuswahl.map(function (s) { return s - 1 }))
    }
    Connections {
        target: App
        function onTextPdfNativeChanged() { root._pdfZaehle() }
        function onPdfLandscapeChanged() { root._pdfZaehle() }
    }
    Connections {
        target: root._pdfQuelle
        ignoreUnknownSignals: true
        function onPdfFinished(ok, target, error) {
            pdfToast.zeige(ok ? App.uiText(App.language, "TextExportPdfOk").arg(target.split("/").pop())
                              : App.uiText(App.language, "TextExportPdfFail").arg(error.length > 0 ? error : "?"))
        }
    }

    Popup {
        id: textPdfPopup
        objectName: "textPdfPopup"
        modal: false
        dim: false
        //  Solange das grosse Auswahlfenster offen ist, gilt ein Klick dort nicht als Klick daneben.
        closePolicy: root._seitenGrossOffen ? Popup.NoAutoClose
                                            : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
        padding: 10
        onOpened: root._pdfZaehle()
        background: Rectangle {
            color: App.themeMenuBarBg
            border.color: App.themeBorder
            radius: 8
        }

        readonly property int _seiten: root._pdfQuelle ? root._pdfQuelle.pdfPages : -1

        contentItem: Column {
            spacing: 10

            Text {
                text: App.uiText(App.language, "PdfTitle")
                color: App.themeTextPrimary
                font.pixelSize: 12
                font.bold: true
            }

            PdfExportOptions { tipWidth: 270 }

            //  Nur Text im Druckstil hat EINE Schriftfarbe; die Originalfarben bringt das Profil mit.
            Row {
                spacing: 8
                visible: root._pdfQuelle !== null && root._pdfQuelle.pdfKind === "text" && !App.textPdfNative
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: App.uiText(App.language, "TextPdfColorTitle")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }
                ColorPicker {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 34; height: 20
                    showAlpha: false
                    title: App.uiText(App.language, "TextPdfColorTitle")
                    selectedColor: root._textCtl ? root._textCtl.pdfInk : "black"
                    onColorPicked: function (c) {
                        if (root._textCtl) root._textCtl.pickPdfInk(c)
                    }
                }
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: root._textCtl !== null && root._textCtl.pdfInkOwn
                    width: 22; height: 22; radius: 4
                    color: inkResetHover.hovered ? App.themeCard : "transparent"
                    border.color: App.themeBorder; border.width: 1
                    DrawnIcon {
                        anchors.centerIn: parent
                        name: "undo"; size: 12
                        color: App.themeTextPrimary
                    }
                    HoverHandler { id: inkResetHover }
                    TapHandler { onTapped: { if (root._textCtl) root._textCtl.resetPdfInk() } }
                    ToolTip.visible: inkResetHover.hovered
                    ToolTip.delay: 600
                    ToolTip.text: App.uiText(App.language, "TextPdfColorResetTip")
                }
            }

            ChoiceChips {
                visible: root._pdfQuelle !== null && root._pdfQuelle.pdfKind === "table"
                         && root._pdfQuelle.pdfBlocks > 1
                labels: [App.uiText(App.language, "PdfTableThis"), App.uiText(App.language, "PdfTableAll")]
                current: root._pdfAlle ? 1 : 0
                onPicked: function (i) { root._pdfAlle = i === 1 }
            }

            Row {
                spacing: 8
                ChoiceChips {
                    anchors.verticalCenter: parent.verticalCenter
                    labels: [App.uiText(App.language, "PdfPagesAll"), App.uiText(App.language, "PdfPagesRange"),
                             App.uiText(App.language, "PdfPagesPick")]
                    current: root._pdfModus
                    onPicked: function (i) { root._pdfModus = i }
                }
                SpinBox {
                    id: seiteVon
                    objectName: "pdfPageFrom"
                    visible: root._pdfModus === 1
                    anchors.verticalCenter: parent.verticalCenter
                    width: 84
                    from: 1; to: Math.max(1, textPdfPopup._seiten)
                    editable: true
                    onValueModified: if (seiteBis.value < value) seiteBis.value = value
                }
                SpinBox {
                    id: seiteBis
                    objectName: "pdfPageTo"
                    visible: root._pdfModus === 1
                    anchors.verticalCenter: parent.verticalCenter
                    width: 84
                    from: 1; to: Math.max(1, textPdfPopup._seiten)
                    value: Math.max(1, textPdfPopup._seiten)
                    editable: true
                    onValueModified: if (seiteVon.value > value) seiteVon.value = value
                }
                Text {
                    visible: root._pdfModus !== 2
                    anchors.verticalCenter: parent.verticalCenter
                    text: textPdfPopup._seiten < 0 ? App.uiText(App.language, "PdfPagesCounting")
                                                   : App.uiText(App.language, "PdfPagesOf").arg(textPdfPopup._seiten)
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }
            }

            //  Einzelne Seiten: kleine Leiste aus der Vorschau-Datei; der Knopf oben rechts zeigt sie gross.
            Rectangle {
                id: seitenLeiste
                objectName: "pdfPageStrip"
                visible: root._pdfModus === 2
                readonly property string pfad: root._pdfQuelle ? root._pdfQuelle.pdfPreviewPath : ""
                readonly property int doc: seitenLeiste.pfad.length > 0
                                           ? PdfThumbs.ensureDocument(seitenLeiste.pfad, 0) : 0
                //  Vier ganze Vorschauen (je 64 + 6 Abstand) neben dem Knopf.
                width: 312
                height: 128
                radius: 6
                color: Qt.rgba(App.themeTextPrimary.r, App.themeTextPrimary.g, App.themeTextPrimary.b, 0.04)
                border.color: App.themeBorder
                clip: true

                Text {
                    anchors.centerIn: parent
                    visible: seitenLeiste.doc === 0
                    text: App.uiText(App.language, "PdfPagesPreparing")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }
                ListView {
                    id: seitenListe
                    anchors { fill: parent; margins: 6; rightMargin: 32 }
                    clip: true
                    orientation: ListView.Horizontal
                    spacing: 6
                    model: seitenLeiste.doc > 0 ? Math.max(0, textPdfPopup._seiten) : 0
                    delegate: Item {
                        id: miniSeite
                        required property int index
                        readonly property int stelle: root._pdfAuswahl.indexOf(miniSeite.index + 1)
                        readonly property bool gewaehlt: miniSeite.stelle >= 0
                        property int rev: 0
                        width: 64
                        height: seitenListe.height
                        Connections {
                            target: PdfThumbs
                            function onPageReady(d, p) {
                                if (d === seitenLeiste.doc && p === miniSeite.index) miniSeite.rev++
                            }
                        }
                        Rectangle {
                            id: miniBlatt
                            width: parent.width
                            height: parent.height - 16
                            color: "white"
                            border.width: miniSeite.gewaehlt ? 2 : 1
                            border.color: miniSeite.gewaehlt ? App.themeAccent : App.themeBorder
                            Image {
                                anchors { fill: parent; margins: 2 }
                                asynchronous: true; cache: false
                                fillMode: Image.PreserveAspectFit
                                source: "image://pdfthumb/" + seitenLeiste.doc + "/" + miniSeite.index
                                        + "?r=" + miniSeite.rev
                            }
                            //  Die Stelle im PDF, nicht nur ein Haken: die Reihenfolge der Auswahl ist die Ausgabe.
                            Rectangle {
                                visible: miniSeite.gewaehlt
                                anchors { right: parent.right; top: parent.top; margins: 3 }
                                width: Math.max(16, stelleText.implicitWidth + 8); height: 16; radius: 8
                                color: App.themeAccent
                                Text {
                                    id: stelleText
                                    anchors.centerIn: parent
                                    text: miniSeite.stelle + 1
                                    color: "white"
                                    font.pixelSize: 10
                                    font.bold: true
                                }
                            }
                        }
                        Text {
                            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom }
                            text: miniSeite.index + 1
                            color: miniSeite.gewaehlt ? App.themeAccent : App.themeTextMuted
                            font.pixelSize: 10
                        }
                        TapHandler { onTapped: root._pdfUmschalten(miniSeite.index + 1) }
                    }
                }
                //  Gross zeigen: je ein Pfeil in die obere rechte und die untere linke Ecke.
                Rectangle {
                    id: grossKnopf
                    objectName: "pdfPagesExpand"
                    anchors { right: parent.right; top: parent.top; margins: 4 }
                    width: 24; height: 24; radius: 5
                    enabled: seitenLeiste.doc > 0
                    opacity: enabled ? 1.0 : 0.4
                    color: grossHover.hovered ? App.themeCard : "transparent"
                    border.color: App.themeBorder
                    DrawnIcon { anchors.centerIn: parent; name: "expand"; size: 16; color: App.themeTextPrimary }
                    HoverHandler { id: grossHover }
                    TapHandler { onTapped: root._seitenGrossOeffnen() }
                    ToolTip.visible: grossHover.hovered
                    ToolTip.delay: 500
                    ToolTip.text: App.uiText(App.language, "PdfPagesBig")
                }
            }
            Text {
                visible: root._pdfModus === 2 && textPdfPopup._seiten > 0
                text: App.uiText(App.language, "PdfPagesPicked").arg(root._pdfAuswahl.length).arg(textPdfPopup._seiten)
                color: App.themeTextMuted
                font.pixelSize: 11
            }

            Rectangle {
                id: konvKnopf
                readonly property bool bereit: root._pdfQuelle !== null && !root._pdfQuelle.pdfBusy
                                               && (root._pdfModus !== 2 || root._pdfAuswahl.length > 0)
                width: Math.max(140, konvRow.implicitWidth + 24); height: 28; radius: 6
                opacity: konvKnopf.bereit ? 1.0 : 0.45
                color: konvHover.hovered ? Qt.rgba(App.themeAccent.r, App.themeAccent.g,
                                                   App.themeAccent.b, 0.30)
                                         : Qt.rgba(App.themeAccent.r, App.themeAccent.g,
                                                   App.themeAccent.b, 0.16)
                border.color: App.themeAccent; border.width: 1
                Row {
                    id: konvRow
                    anchors.centerIn: parent
                    spacing: 6
                    DrawnIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "arrow-right"; size: 13; color: App.themeAccent
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: App.uiText(App.language, "TextPdfConvert")
                        color: App.themeAccent; font.pixelSize: 12
                    }
                }
                HoverHandler { id: konvHover }
                TapHandler {
                    enabled: konvKnopf.bereit
                    onTapped: {
                        root._pdfQuelle.pdfExport(App.textPdfNative, App.pdfLandscape, root._pdfAlle,
                                                  root._pdfModus === 1 ? seiteVon.value : 1,
                                                  root._pdfModus === 1 ? seiteBis.value : 0,
                                                  root._pdfModus === 2 ? root._pdfAuswahl : [])
                        textPdfPopup.close()
                        viewMenu.close()
                    }
                }
            }
        }
    }

    //  Das grosse Auswahlfenster ist die Seitenauswahl der PDF-Extraktion, hier auf die Vorschau-Datei gerichtet.
    //  Erst beim ersten Gebrauch geladen - sonst baute jede geoeffnete Datei sie mit auf.
    Loader {
        id: seitenGrossLader
        anchors.fill: parent
        active: false
        sourceComponent: seitenGrossVorlage
    }
    Component {
        id: seitenGrossVorlage
        PdfPageSelectDialog {
            objectName: "pdfPagesLarge"
            askName: false
            titleText: App.uiText(App.language, "PdfPagesTitle")
            confirmText: App.uiText(App.language, "PdfPagesTake")
            onExtractRequested: (items, name) => {
                const a = []
                for (var i = 0; i < items.length; i++)
                    if (a.indexOf(items[i].page + 1) < 0) a.push(items[i].page + 1)
                root._pdfAuswahl = a
            }
            onDismissed: root._seitenGrossOffen = false
        }
    }

    //  Ergebnis eines PDF-Exports, fuer alle Flaechen an derselben Stelle.
    Rectangle {
        id: pdfToast
        objectName: "pdfToast"
        function zeige(t) {
            pdfToastText.text = t
            pdfToast.visible = true
            pdfToastTimer.restart()
        }
        visible: false
        z: 60
        //  Oben: unten steht schon die Ordner-Meldung der Galerie.
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top
                  topMargin: (topBar.visible ? topBar.height : 0) + 12 }
        width: pdfToastText.implicitWidth + 28
        height: 32
        radius: 8
        color: App.themeMenuBarBg
        border.color: App.themeBorder
        Text {
            id: pdfToastText
            anchors.centerIn: parent
            color: App.themeTextPrimary
            font.pixelSize: 12
        }
        Timer { id: pdfToastTimer; interval: 3500; onTriggered: pdfToast.visible = false }
    }

    ChoicePopup {
        id: pageNumPopup
        objectName: "docxPageNumberPopup"
        current: Docx.pdfPageNumberPos
        options: [
            { text: App.uiText(App.language, "DocxPdfNumberOff"),    value: 0 },
            { text: App.uiText(App.language, "DocxPdfNumberLeft"),   value: 1 },
            { text: App.uiText(App.language, "DocxPdfNumberCenter"), value: 2 },
            { text: App.uiText(App.language, "DocxPdfNumberRight"),  value: 3 },
        ]
        onPicked: function(v) { Docx.pdfPageNumberPos = v; viewMenu.close() }
    }

    ChoicePopup {
        id: pageStylePopup
        objectName: "docxPageStylePopup"
        current: Docx.pdfPageNumberStyle
        options: [
            { text: App.uiText(App.language, "DocxPdfNumberStylePlain"), value: 0 },
            { text: App.uiText(App.language, "DocxPdfNumberStyleTotal"), value: 1 },
        ]
        onPicked: function(v) { Docx.pdfPageNumberStyle = v; viewMenu.close() }
    }

    // Pfeiltasten-Guard: liegt der Fokus in einem editierbaren Textfeld, gehören <-/-> der Cursor-Bewegung, nicht
    // dem Dateiwechsel. Erkannt über die gemeinsame API der Text-Items (`cursorPosition` und nicht `readOnly`).
    function _editableTextFocused() {
        var f = root.Window.activeFocusItem
        if (!f) return false
        return (f.cursorPosition !== undefined) && (f.readOnly !== true)
    }
    function _seekSurface(sec) {
        if (root.type !== 1 && root.type !== 2) return false
        if (!surface.item || !surface.item.seekBy) return false
        surface.item.seekBy(sec * 1000)
        return true
    }

    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Escape) {
            if (root.immersiveActive) root.immersiveToggleRequested()
            else                root.backRequested()
            event.accepted = true
        }
        else if (event.key === Qt.Key_F && event.modifiers === Qt.NoModifier) {
            if (root._editableTextFocused()) return
            if (root.immersiveCapable || root.immersiveActive) {
                root.immersiveToggleRequested()
                event.accepted = true
            }
        }
        else if (event.key === Qt.Key_Left) {
            if (root._editableTextFocused()) return       // Pfeil bleibt im Textfeld
            if (root.immersiveActive && root._seekSurface(-App.videoSeekStep)) { event.accepted = true; return }
            root.prevRow(); event.accepted = true
        }
        else if (event.key === Qt.Key_Right) {
            if (root._editableTextFocused()) return       // Pfeil bleibt im Textfeld
            if (root.immersiveActive && root._seekSurface(App.videoSeekStep)) { event.accepted = true; return }
            root.nextRow(); event.accepted = true
        }
    }

    Shortcut {
        sequence: "Alt+S"
        enabled: root.paneActive
        onActivated: {
            App.toggleOptions()
            root.barOpacity = 1.0
            barTimer.restart()
        }
    }
    Shortcut {
        sequence: "Alt+Left"
        enabled: root.paneActive
        onActivated: root.backRequested()
    }
    //  Dieselbe Umschaltung wie die Vorschau-Knoepfe der Kopfleiste.
    Shortcut {
        sequence: "Ctrl+R"
        enabled: root.paneActive
                 && (root._isWebRenderable || root._hatRohtext)
        onActivated: {
            if (root._hatRohtext) {
                root._datevTable = !root._datevTable
            } else {
                root.releaseCurrent()
                root._htmlPreview = !root._htmlPreview
            }
        }
    }
    Shortcut {
        sequence: "D"
        enabled: root.paneActive && root.path.length > 0 && root.optionsVisible
        onActivated: dateEditor.openWith(root.dateTime)
    }

    component ChromeBtn: Rectangle {
        id: cb
        property string kind: ""
        property bool active: false
        property string tip: ""
        signal activated()
        width: 32; height: 30; radius: 6
        color: active ? Qt.rgba(App.themeAccent.r, App.themeAccent.g, App.themeAccent.b, 0.28)
             : (cbHover.hovered ? Qt.rgba(1, 1, 1, 0.14) : "transparent")
        border.width: 1
        border.color: active ? App.themeAccent : Qt.rgba(1, 1, 1, 0.18)

        Item {
            anchors.centerIn: parent
            width: 18; height: 18

            Item {
                anchors.fill: parent
                visible: cb.kind === "dice"
                Rectangle { anchors.fill: parent; radius: 4; color: "transparent"
                            border.color: "#e8efed"; border.width: 1.4 }
                Rectangle { x: 3;   y: 3;   width: 3; height: 3; radius: 1.5; color: "#e8efed" }
                Rectangle { x: 12;  y: 3;   width: 3; height: 3; radius: 1.5; color: "#e8efed" }
                Rectangle { x: 7.5; y: 7.5; width: 3; height: 3; radius: 1.5; color: "#e8efed" }
                Rectangle { x: 3;   y: 12;  width: 3; height: 3; radius: 1.5; color: "#e8efed" }
                Rectangle { x: 12;  y: 12;  width: 3; height: 3; radius: 1.5; color: "#e8efed" }
            }

            //  Zwei Reihen Kaestchen: die Bytes der Datei.
            Item {
                anchors.fill: parent
                visible: cb.kind === "raw"
                Rectangle { anchors.fill: parent; radius: 2; color: "transparent"
                            border.color: "#e8efed"; border.width: 1.4 }
                Rectangle { x: 3;    y: 5; width: 2.6; height: 2.6; color: "#e8efed" }
                Rectangle { x: 7.7;  y: 5; width: 2.6; height: 2.6; color: "#e8efed" }
                Rectangle { x: 12.4; y: 5; width: 2.6; height: 2.6; color: "#e8efed" }
                Rectangle { x: 3;    y: 10.4; width: 2.6; height: 2.6; color: "#e8efed" }
                Rectangle { x: 7.7;  y: 10.4; width: 2.6; height: 2.6; color: "#e8efed" }
                Rectangle { x: 12.4; y: 10.4; width: 2.6; height: 2.6; color: "#e8efed" }
            }

            Item {
                anchors.fill: parent
                visible: cb.kind === "html"
                Rectangle { anchors.fill: parent; radius: 2; color: "transparent"
                            border.color: "#e8efed"; border.width: 1.4 }
                Rectangle { anchors.top: parent.top; anchors.left: parent.left
                            anchors.right: parent.right; height: 5; radius: 1; color: "#e8efed" }
                Rectangle { x: 3; y: 9;  width: 12; height: 1.6; radius: 0.8; color: "#e8efed" }
                Rectangle { x: 3; y: 12; width: 8;  height: 1.6; radius: 0.8; color: "#e8efed" }
            }

            Item {
                anchors.fill: parent
                visible: cb.kind === "table"
                Rectangle { anchors.fill: parent; radius: 2; color: "transparent"
                            border.color: "#e8efed"; border.width: 1.4 }
                Rectangle { x: 0; y: 5.5;  width: 18; height: 1.3; color: "#e8efed" }
                Rectangle { x: 0; y: 11.5; width: 18; height: 1.3; color: "#e8efed" }
                Rectangle { x: 6;   y: 0; width: 1.3; height: 18; color: "#e8efed" }
                Rectangle { x: 12;  y: 0; width: 1.3; height: 18; color: "#e8efed" }
            }

            Item {
                anchors.fill: parent
                visible: cb.kind === "gridhead"
                //  Ein Raster, dessen erste Zeile und erste Spalte gefuellt
                //  sind - die Kopfleisten einer Tabellenkalkulation.
                Rectangle { anchors.fill: parent; radius: 2; color: "transparent"
                            border.color: "#e8efed"; border.width: 1.4 }
                Rectangle { x: 1.4; y: 1.4; width: 15.2; height: 4; color: "#e8efed" }
                Rectangle { x: 1.4; y: 1.4; width: 4;  height: 15.2; color: "#e8efed" }
                Rectangle { x: 10.5; y: 5.4;  width: 1.2; height: 11.2; color: "#e8efed" }
                Rectangle { x: 5.4;  y: 10.5; width: 11.2; height: 1.2; color: "#e8efed" }
            }

            Item {
                anchors.fill: parent
                visible: cb.kind === "toc"
                Rectangle { x: 0; y: 2;  width: 11; height: 1.6; radius: 0.8; color: "#e8efed" }
                Rectangle { x: 0; y: 8;  width: 11; height: 1.6; radius: 0.8; color: "#e8efed" }
                Rectangle { x: 0; y: 14; width: 11; height: 1.6; radius: 0.8; color: "#e8efed" }
                Rectangle { x: 13.5; y: 1; width: 4.5; height: 16; radius: 1.5
                            color: "transparent"; border.color: "#e8efed"; border.width: 1.3 }
            }

            Item {
                anchors.fill: parent
                visible: cb.kind === "addfile"
                Rectangle { x: 0; y: 1.5; width: 10; height: 14; radius: 1.5; color: "transparent"
                            border.color: "#e8efed"; border.width: 1.4 }
                Rectangle { x: 2.5; y: 5;    width: 5;   height: 1.3; radius: 0.6; color: "#e8efed" }
                Rectangle { x: 2.5; y: 8;    width: 5;   height: 1.3; radius: 0.6; color: "#e8efed" }
                Rectangle { x: 2.5; y: 11;   width: 3.4; height: 1.3; radius: 0.6; color: "#e8efed" }
                Rectangle { x: 10.5;  y: 7.25; width: 6.5; height: 1.8; radius: 0.9; color: "#e8efed" }
                Rectangle { x: 12.85; y: 4.9;  width: 1.8; height: 6.5; radius: 0.9; color: "#e8efed" }
            }
        }

        HoverHandler { id: cbHover }
        TapHandler { onTapped: cb.activated() }
        ToolTip.text: cb.tip
        ToolTip.visible: cbHover.hovered && cb.tip.length > 0
    }
}
