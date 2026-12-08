pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MediaGallery 1.0
import "../common"

// Editierbarer Plain-Text-Editor; Lesen und atomares Schreiben über `Viewer`. Ungespeicherte Änderungen tragen
// "•" und werden beim Verlassen automatisch gesichert, damit keine Eingaben verloren gehen.
Item {
    id: root

    property string source: ""
    property real   topInset: 0
    property real   bottomInset: 0

    property string currentPath: ""
    property bool   dirty: false
    property bool   _loading: false
    // Datei größer als der Lesedeckel? Dann liegt nur ihr Anfang im Editor, und Schreiben löschte den Rest - der
    // Editor geht auf nur lesen, die C++-Seite sperrt zusätzlich.
    property bool   _readOnly: false
    //  Der Umschalter dazu sitzt in der Kopfleiste des Viewers, nicht hier.
    property bool   isStorage: false
    //  Beidatei der Editoren statt Ordner-Ablage - nur fuer den Hinweistext.
    property bool   isEditNotes: false
    property bool   rawView: false
    // Je Fläche: die Einstellung ist nur der Startwert, sonst schalteten im Splitscreen beide Hälften.
    property bool   showMap: false
    // Rechter Rand, den der Text der Übersicht freihält. Ein Wechsel legt die ganze Datei einmal neu aus wie das Ende
    // eines Teilerzugs; während des Ladens wartet er auf `onLoaded`, sonst passte das Fadenlayout nicht mehr.
    property real   _kartenRand: 0
    readonly property int _kartenBreite: 110
    function _randAngleichen(leer) {
        const soll = root.showMap ? root._kartenBreite : 0
        if (soll === root._kartenRand) return
        if (leer) { root._kartenRand = soll; return }
        if (syntax.loading) return
        root._obenHalten(function () { root._kartenRand = soll })
    }
    onShowMapChanged: root._randAngleichen(false)
    Component.onCompleted: {
        root.showMap = Editor.minimap
        root._randAngleichen(true)
    }
    property bool   _pdfBusy: false

    // Der Zähler treibt die Neuauswertung: die Farbe kommt aus einer Invokable, es gibt also kein Signal, an dem
    // eine Bindung hängen könnte. `App.textPdfColor` steht mit in der Bindung, damit eine Datei ohne eigene nachzieht.
    property int    _inkRev: 0
    readonly property color _pdfInk: {
        // Die globale Vorgabe wird IMMER gelesen, auch wenn sie gleich verworfen wird: eine Bindung hängt nur an dem,
        // was sie anfasst - im else-Zweig bliebe eine Datei ohne eigene Farbe auf dem alten Wert stehen.
        var vorgabe = App.textPdfColor
        if (!(root._inkRev, root.currentPath.length > 0)) return vorgabe
        var own = mediaModel.fileTextPdfColor(root.currentPath)
        return (own && own.a > 0) ? own : vorgabe
    }
    readonly property bool _pdfInkOwn:
        (root._inkRev, root.currentPath.length > 0)
        && mediaModel.hasFileTextPdfColor(root.currentPath)

    readonly property bool _isHtml: {
        var p = root.currentPath.toLowerCase()
        return p.endsWith(".html") || p.endsWith(".htm")
    }

    //  Bricht die Anzeige um? Der Schalter steht in den Einstellungen
    //  (`Editor.softWrap`); HTML-Quelltext bleibt davon ausgenommen und läuft
    //  weiter waagerecht, damit die Verschachtelung ablesbar bleibt.
    readonly property bool _wrap: Editor.softWrap && !root._isHtml

    //  Suchen und Ersetzen (Strg+F)
    //  Dieselbe Form wie im DOCX-Editor (`DocxSurface` ▸ findBar), damit die App
    //  einheitlich bleibt: Leiste oben rechts, Strg+F auf, Esc zu.
    property bool   _findOpen: false
    property bool   _findCase: false
    property bool   _findWords: false
    property bool   _findHighlight: true
    property string _findStatus: ""

    //  Strg+F ist ein SCHALTER, wie in der PDF-Ansicht.
    function _openFind() {
        if (root._findOpen) { root._closeFind(); return }
        if (editor.selectedText.length > 0 && editor.selectedText.indexOf("\n") < 0)
            findField.text = editor.selectedText
        root._findOpen = true
        findField.field.forceActiveFocus()
        findField.field.selectAll()
        root._findRefresh()
    }
    function _closeFind() {
        root._findOpen = false
        root._findStatus = ""
        decorations.setSearchTerm("", false)
        editor.forceActiveFocus()
    }
    function _findFrom(von, rueckwaerts) {
        if (findField.text.length === 0) { root._findStatus = ""; return }
        const r = syntax.findNext(findField.text, von, root._findCase,
                                  root._findWords, rueckwaerts)
        if (!r.found) {
            root._findStatus = App.uiText(App.language, "EditorFindNoMatch")
            return
        }
        // Liegt der Treffer in einem zugeklappten Bereich, wird dieser aufgeklappt und bleibt es: man springt den
        // Treffer an, also will man ihn sehen. Die übrigen bleiben verborgen, ihre Faltmarke wird hervorgehoben.
        foldBar.ensureVisible(r.start)
        editor.select(r.start, r.start + r.length)
        root._trefferNachOben()
        root._findStatus = App.uiText(App.language, "EditorFindCounter")
                              .arg(r.index).arg(r.total)
    }
    // Der Treffer kommt nach oben, damit das Folgende darunter zu lesen ist; `_cursorInsSichtfeld` ließe ihn auf
    // der letzten sichtbaren Zeile stehen. Drei Zeilen Luft darüber, sonst klebt er an der Kopfleiste; unter der
    // Suchleiste zählt deren Unterkante plus zwei Zeilen.
    function _trefferNachOben() {
        const a = editor.positionToRectangle(editor.selectionStart)
        if (a.height <= 0) return
        const e = editor.positionToRectangle(editor.selectionEnd)
        const verdeckt = Math.max(a.x, e.x) - flick.contentX > findBar.x - flick.x
        const frei = Math.max(3 * a.height, verdeckt ? findBar.y + findBar.height - flick.y + 2 * a.height : 0)
        scrollAnim.stop()
        flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, a.y - frei))
    }
    function _findNext(rueckwaerts) {
        root._findFrom(rueckwaerts ? editor.selectionStart : editor.selectionEnd,
                       rueckwaerts)
    }
    function _findRefresh() {
        root._findFrom(editor.selectionStart, false)
        highlightTimer.restart()
    }

    function _doReplace() {
        if (root._readOnly || findField.text.length === 0) return
        const r = syntax.replaceAndFind(findField.text, replaceField.text,
                                        editor.selectionStart,
                                        root._findCase, root._findWords)
        if (r.found) {
            editor.select(r.start, r.start + r.length)
            root._trefferNachOben()
            root._findStatus = App.uiText(App.language, "EditorFindCounter")
                                  .arg(r.index).arg(r.total)
        } else {
            root._findStatus = App.uiText(App.language, "EditorFindNoMatch")
        }
        highlightTimer.restart()
    }
    function _doReplaceAll() {
        if (root._readOnly || findField.text.length === 0) return
        const n = syntax.replaceAll(findField.text, replaceField.text,
                                    root._findCase, root._findWords)
        root._findStatus = n > 0
            ? App.uiText(App.language, "EditorFindReplaced").arg(n)
            : App.uiText(App.language, "EditorFindNoMatch")
        highlightTimer.restart()
    }

    function save() {
        if (root._readOnly || syntax.loading) return
        if (!root.dirty || root.currentPath.length === 0) return
        if (Viewer.writeTextFile(root.currentPath, editor.text))
            root.dirty = false
    }

    function release() {
        root.save()                       // beim Verlassen sichern (kein Datenverlust)
        Viewer.dropTextPdfPreview(root._pdfToken)
        root.pdfPreviewPath = ""
        syntax.cancelLoad()
        editor.text = ""
        root.currentPath = ""
        root.dirty = false
        root._readOnly = false
    }

    //  Nach dem Schreiben durch die Tabellenansicht derselben Datei. Die
    //  Rueckgaengig-Historie endet damit - sie beschriebe einen anderen Text.
    function reloadFromDisk() {
        if (root.currentPath.length === 0 || root.dirty) return
        syntax.cancelLoad()
        const pos = editor.cursorPosition
        root._loading = true
        editor.text = root._ablageText()
        editor.cursorPosition = Math.min(pos, editor.length)
        root.dirty = false
        root._loading = false
    }

    //  Ein Haken der gerenderten Markdown-Ansicht: nur dieses Zeichen, statt die Datei neu zu laden; die Historie bleibt,
    //  Strg+Z nimmt den Haken zurueck. Falsch, wenn dort etwas anderes steht - dann liest der Aufrufer neu.
    function setzeZeichen(line, column, text) {
        const pos = foldBar.positionOfLine(line)
        if (pos < 0 || root.dirty || syntax.loading) return false
        const alt = editor.getText(pos + column, pos + column + 1)
        if ((alt === " ") !== (text !== " ") || (alt !== " " && alt !== "x" && alt !== "X")) return false
        root._loading = true
        const ok = syntax.replaceAt(pos + column, alt, text)
        root._loading = false
        return ok
    }

    //  Leseposition als Zeile fuer die gerenderte Markdown-Ansicht derselben Datei und zurueck.
    function topSourceLine() {
        if (syntax.loading && root._haltZeile >= 0) return root._haltZeile
        return foldBar.lineOfPosition(editor.positionAt(editor.leftPadding + 1, flick.contentY + editor.topPadding + 8))
    }
    //  Ein frisch gebauter Rohtext bricht kurz danach noch einmal um (Randspalte); bis dahin bleibt die Zeile das Ziel.
    property int _haltZeile: -1
    //  Waehrend der Faden noch auslegt, gibt es die Zeile noch nicht: das Ziel bleibt bis nach dem Einhaengen.
    Timer {
        id: zeileHalten
        interval: 600
        onTriggered: { if (syntax.loading) restart(); else root._haltZeile = -1 }
    }
    //  Rollt der Mensch selbst, gilt seine Stelle: jede nachgetragene Hoehe zoege ihn sonst zurueck auf die Zielzeile.
    function _haltLoesen() {
        root._haltZeile = -1
        zeileHalten.stop()
    }
    function showSourceLine(line) {
        root._haltZeile = line
        zeileHalten.restart()
        root._zeigeZeile(line)
    }
    function _zeigeZeile(line) {
        const pos = line >= 0 ? foldBar.positionOfLine(line) : -1
        if (pos < 0) return
        foldBar.ensureVisible(pos)
        const r = editor.positionToRectangle(pos)
        flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height), r.y - editor.topPadding))
        //  Ein Cursor ausserhalb holte die Ansicht beim ersten Tastendruck zurueck an seine alte Stelle.
        const c = editor.positionToRectangle(editor.cursorPosition)
        if (c.y < flick.contentY || c.y + c.height > flick.contentY + flick.height) editor.cursorPosition = pos
    }

    //  Beide Sichten kommen frisch von der Platte, keine aus der anderen.
    function _ablageText() {
        if (root.source.length === 0) return ""
        return root.rawView ? Viewer.readStorageRaw(root.source)
                             : Viewer.readTextFile(root.source)
    }
    function toggleRaw() {
        if (!root.isStorage) return
        root.rawView = !root.rawView
        root._loading = true
        editor.text = root._ablageText()
        editor.cursorPosition = 0
        root.dirty = false
        root._loading = false
    }

    onSourceChanged: {
        root.save()                       // evtl. vorherige Datei sichern
        root._loading = true
        root.currentPath = source
        //  Eine gekuerzte Datei duerfte man beim Speichern abschneiden; die
        //  eigene Ablage ist binaer und wird hier nur lesbar dargestellt.
        root.isStorage = source.length > 0 && Viewer.isStorageFile(source)
        root.isEditNotes = root.isStorage && Viewer.isEditNotesFile(source)
        root.rawView = false
        root._readOnly = source.length > 0
                         && (Viewer.textFileTruncated(source) || root.isStorage)
        //  Gewoehnliche Dateien liest, faerbt und legt `syntax` im Faden aus; die eigenen Ablagen sind klein und binaer.
        if (source.length > 0 && !root.isStorage) {
            editor.text = ""
            root._randAngleichen(true)
            syntax.loadFile(source)
        } else {
            syntax.cancelLoad()
            editor.text = root._ablageText()
        }
        editor.cursorPosition = 0
        root.dirty = false
        root._loading = false
    }
    // Platzhalter erst nach kurzer Ladezeit: eine kleine Datei ist vorher fertig und soll nicht aufblitzen. Er geht im
    // selben Ereignis aus, in dem `onLoaded` den Text einhaengt, also im selben Bild.
    property bool _platzhalter: false
    //  Liegt eine andere Sicht darueber, bis der Text da ist: kein Platzhalter, kein Lauflicht, das niemand sieht.
    property bool verdeckt: false
    readonly property bool laedt: syntax.loading
    //  Nach dem Einhaengen des geladenen Texts, wenn Lage und Zielzeile stehen.
    signal eingehaengt()
    Timer {
        id: platzhalterUhr
        interval: 150
        onTriggered: root._platzhalter = syntax.loading && !root.verdeckt
    }
    Connections {
        target: syntax
        function onLoadingChanged() {
            if (syntax.loading) { platzhalterUhr.restart(); return }
            platzhalterUhr.stop()
            root._platzhalter = false
        }
        function onLoaded() {
            root._loading = true
            syntax.adoptLoaded()
            editor.cursorPosition = 0
            root.dirty = false
            root._loading = false
            root._randAngleichen(false)
            if (root._haltZeile >= 0) root._zeigeZeile(root._haltZeile)
            root.eingehaengt()
        }
    }

    Rectangle { anchors.fill: parent; color: Editor.background }

    CodeHighlighter {
        id: syntax
        document: editor.textDocument
        path: root.currentPath
        tabWidth: Editor.tabWidth
    }

    // KEINE eigene Werkzeugleiste mehr: Speichern passiert von selbst (Strg+S bleibt), "-> PDF" steht im Menü
    // "Dokument", Übersicht und Transliteration in der Leiste darüber. Damit bleibt EINE Leiste statt zweier.

    readonly property color pdfInk: root._pdfInk
    readonly property bool  pdfInkOwn: root._pdfInkOwn
    readonly property bool  pdfBusy: root._pdfBusy
    function pickPdfInk(c) {
        if (root.currentPath.length === 0) return
        mediaModel.setFileTextPdfColor(root.currentPath, c)
        root._inkRev++
    }
    function resetPdfInk() {
        if (root.currentPath.length === 0) return
        mediaModel.clearFileTextPdfColor(root.currentPath)
        root._inkRev++
    }
    //  PDF-Vertrag des Viewers, gleich fuer Text, Markdown und Tabelle: zaehlen, schreiben, Ergebnis melden.
    readonly property string pdfKind: "text"
    property int  pdfPages: -1
    property string pdfPreviewPath: ""
    property bool _pdfZaehlt: false
    readonly property string _pdfToken: "text-" + root
    Component.onDestruction: Viewer.dropTextPdfPreview(root._pdfToken)
    signal pdfFinished(bool ok, string target, string error)
    function pdfPreview(nativ, quer, alle) {
        if (root.currentPath.length === 0) return
        root.pdfPreviewPath = ""
        root.pdfPages = -1
        Viewer.previewTextPdf(root._pdfToken, root.currentPath, editor.text, Editor.tabWidth, nativ, quer)
    }
    function pdfCount(nativ, quer, alle) {
        if (root.currentPath.length === 0) return
        root.pdfPages = -1
        root._pdfZaehlt = true
        Viewer.countTextPdfPages(root.currentPath, editor.text, Editor.tabWidth, nativ, quer)
    }
    function pdfExport(nativ, quer, alle, von, bis, seiten) {
        if (root.currentPath.length === 0 || root._pdfBusy) return
        root._pdfBusy = true
        Viewer.exportTextToPdf(root.currentPath, editor.text, root._pdfInk, Editor.tabWidth,
                               nativ, quer, von, bis, seiten || [])
    }
    function exportPdf() { root.pdfExport(App.textPdfNative, App.pdfLandscape, false, 1, 0) }

    Timer {
        interval: Math.max(5, App.autoSaveInterval) * 1000
        repeat: true
        running: App.autoSaveEnabled && root.dirty && !root._readOnly
                 && root.currentPath.length > 0
        onTriggered: root.save()
    }

    TextGutter {
        id: gutter
        visible: Editor.lineNumbers
        anchors { left: parent.left; top: parent.top; topMargin: root.topInset
                  bottom: statusBar.top }
        //  Nicht `visible`: das ist auch falsch, solange die ganze Flaeche verdeckt ist - der Text wurde dann breiter
        //  und brach die Datei verdeckt und beim Zeigen noch einmal um.
        width: Editor.lineNumbers ? requiredWidth : 0
        z: 2

        document: editor.textDocument
        reservedLines: syntax.lineHint
        placeholderLines: root._platzhalter ? syntax.lineHint : 0
        problems: probleme
        problemColor: Qt.rgba(0.89, 0.38, 0.38, 1.0)
        contentY: flick.contentY
        topPadding: editor.topPadding
        cursorPosition: editor.cursorPosition
        font: editor.font
        backgroundColor: Editor.gutterBackground
        textColor: Editor.gutterText
        activeColor: Editor.gutterTextActive
        borderColor: Qt.rgba(Editor.gutterText.r, Editor.gutterText.g,
                             Editor.gutterText.b, 0.25)
    }

    // Ohne gestuftes Layout legt jede Breitenänderung das GANZE Dokument neu aus (Qt erzwingt es in `updateSize`). Kostet
    // das mehr als ein halbes Bild, behält der Text beim Ziehen seine Breite und bricht erst nach der Pause einmal um.
    // Geschätzt je Zeichen, damit schon der erste Schritt in einer großen Datei wartet (gemessen 0,35 ms je 1000 Zeichen).
    property real _umbruchBreite: 0
    property real _umbruchJeZeichen: 0.00035
    function _umbruchSetzen() {
        umbruchRuhe.stop()
        if (flick.width === root._umbruchBreite) return
        root._obenHalten(function () { root._umbruchBreite = flick.width })
    }
    // Die oberste sichtbare Stelle bleibt über das Neuauslegen oben stehen.
    function _obenHalten(aendern) {
        const oben = editor.positionAt(editor.leftPadding + 1, flick.contentY)
        const versatz = flick.contentY - editor.positionToRectangle(oben).y
        const t0 = Date.now()
        aendern()
        const ms = Date.now() - t0
        // `Date.now` zählt ganze Millisekunden: kleine Dateien sagen über den Satz nichts.
        if (root._wrap && ms >= 4 && editor.length > 0) root._umbruchJeZeichen = ms / editor.length
        if (flick.contentY > 0 && root._haltZeile < 0)
            flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height,
                                                  editor.positionToRectangle(oben).y + versatz))
    }
    Timer { id: umbruchRuhe; interval: 150; onTriggered: root._umbruchSetzen() }
    // Das gestufte Layout ersetzt Schaetzungen ueber der Sicht durch echte Hoehen: die oberste Zeile bleibt stehen.
    Connections {
        target: syntax
        function onLayoutShifted(ab, um) {
            //  Solange die Zielzeile gilt, setzt allein sie die Lage: Ruecken obendrauf zaehlte doppelt, sobald die
            //  Hoehenmeldung dazwischen schon neu gesetzt hatte (Zeile 1574 landete auf 1545).
            if (root._haltZeile >= 0) { root._zeigeZeile(root._haltZeile); return }
            const kante = ab - 0.5 + editor.y + editor.topPadding
            if (flick.contentY < kante) return
            //  Eine laufende Radanimation schriebe im naechsten Bild ihre alte Bahn: das Ziel wandert mit.
            if (scrollAnim.running) {
                const ziel = scrollAnim.to >= kante ? scrollAnim.to + um : scrollAnim.to
                flick.contentY += um
                scrollAnim.from = flick.contentY
                scrollAnim.to = ziel
                scrollAnim.restart()
                return
            }
            flick.contentY += um
        }
    }
    Connections {
        target: flick
        function onContentYChanged() { codeSicht._obenMelden() }
    }
    Connections {
        target: editor
        function onYChanged() { codeSicht._obenMelden() }
    }
    // Als verdeckter Rohtext bekam die Fläche keine Breite; beim Zeigen bricht sie gleich um statt nach der Pause.
    onVisibleChanged: if (visible) Qt.callLater(root._umbruchSetzen)

    readonly property real _textHoehe:
        foldBar.hasRegions && foldBar.documentHeight > 0
            ? foldBar.documentHeight + editor.topPadding + editor.bottomPadding
            : editor.paintedHeight
    readonly property real _inhaltHoehe: Math.max(_textHoehe, flick.height)
    // Das Textfeld wächst mit einem Achtel Vorrat und schrumpft erst in Ruhe: jede Höhenänderung zählt in Qts
    // `updateSize` alle Blöcke durch, beim Teilerzug sonst je Schritt ein zweites Mal.
    property real _feldHoehe: 0
    on_InhaltHoeheChanged: {
        if (_inhaltHoehe > _feldHoehe) { _feldHoehe = _inhaltHoehe * 1.125; feldRuhe.stop() }
        else if (_inhaltHoehe < _feldHoehe) feldRuhe.restart()
    }
    Timer { id: feldRuhe; interval: 300; onTriggered: root._feldHoehe = root._inhaltHoehe }

    // Gerechnet wird über die SZENEN-Position: `point.position` steht in Koordinaten des Textfeldes, und das
    // wandert beim Rollen unter dem stillstehenden Zeiger weg - der Abstand wäre nach dem ersten Schritt falsch.
    property real _ziehTick: 0

    readonly property real _ziehAbstand: {
        if (!zieher.active) return 0
        const y = flick.mapFromItem(null, zieher.point.scenePosition).y
        if (y < 0) return y
        if (y > flick.height) return y - flick.height
        return 0
    }

    function _blaettern(runter) {
        const schritt = flick.height * (runter ? 1 : -1)
        flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height,
                                              flick.contentY + schritt))
    }

    function _cursorInsSichtfeld() {
        const r = editor.positionToRectangle(editor.cursorPosition)
        if (r.height <= 0) return
        const max = Math.max(0, flick.contentHeight - flick.height)
        if (r.y < flick.contentY)
            flick.contentY = Math.min(max, Math.max(0, r.y))
        else if (r.y + r.height > flick.contentY + flick.height)
            flick.contentY = Math.min(max, r.y + r.height - flick.height)
        if (root._wrap) return
        //  Waagrecht mit etwas Luft; rechts deckt die Uebersicht `_kartenRand` der Flaeche zu.
        const luft = 24
        const sicht = flick.width - root._kartenRand
        const maxX = Math.max(0, flick.contentWidth - flick.width)
        if (r.x < flick.contentX)
            flick.contentX = Math.max(0, r.x - luft)
        else if (r.x + r.width > flick.contentX + sicht)
            flick.contentX = Math.min(maxX, r.x + r.width - sicht + luft)
    }

    //  Reihenfolge wie `mg::editor::ProblemKind`. `Format` traegt die Meldung
    //  des jeweiligen Lesers selbst - JSON und XML sagen genauer, was fehlt,
    //  als ein eigener Satz es koennte.
    readonly property var _problemKeys: [
        "ProblemUnmatchedOpen", "ProblemUnmatchedClose", "ProblemMismatchedClose",
        "ProblemUnterminatedComment", "ProblemUnterminatedString", "", "ProblemMixedIndent"]
    function _problemText(p) {
        if (!p) return ""
        const key = root._problemKeys[p.kind]
        return key === "" ? p.detail : App.uiText(App.language, key)
    }

    //  Die Struktur-Pruefung. EIN Halter je Flaeche: Unterstreichung und
    //  Uebersichtsstreifen lesen dieselbe Liste, ein Lauf je Zeichner waere ein
    //  zweiter voller Durchgang ueber das Dokument.
    TextProblems {
        id: probleme
        objectName: "textProblems"
        document: editor.textDocument
        path: root.currentPath
        enabled: Editor.showProblems
    }

    // Faltungsleiste rechts von den Nummern; sie erscheint nur, wenn die Datei überhaupt faltbare Blöcke hat
    // (`hasRegions`) - eine .txt bekommt sie nie zu sehen.
    TextFoldBar {
        id: foldBar
        objectName: "textFoldBar"
        readonly property bool gezeigt: Editor.folding && Editor.lineNumbers && (hasRegions || syntax.foldHint)
        visible: gezeigt
        anchors { left: gutter.right; top: parent.top; topMargin: root.topInset
                  bottom: statusBar.top }
        width: gezeigt ? requiredWidth : 0
        z: 2

        document: editor.textDocument
        textArea: editor
        flickable: flick
        path: root.currentPath
        contentY: flick.contentY
        topPadding: editor.topPadding
        font: editor.font
        tabWidth: Editor.tabWidth
        backgroundColor: Editor.gutterBackground
        markerColor: Editor.gutterText
    }

    Timer {
        id: ziehRoller
        interval: 16                       // rund ein Bild
        repeat: true
        running: zieher.active && root._ziehAbstand !== 0
        // Gerollt wird nach VERGANGENER ZEIT, nicht je Auslösung: ein Zeitgeber feuert je nach Last unterschiedlich
        // oft (gemessen: 38 Schritte in 0,60 s, Summe der Zeitschritte 0,608 s). KEIN Zurücksetzen bei `running` - die
        // Bedingung flackert während des Rollens, und jedes Flackern liess `dt` beim Ersatzwert (gemessen 0.016).
        onTriggered: {
            const jetzt = Date.now()
            const vorher = root._ziehTick
            const dt = vorher > 0 ? Math.min(0.05, (jetzt - vorher) / 1000) : 0.016
            root._ziehTick = jetzt

            const weg = root._ziehAbstand
            const proSekunde = Math.min(1800, 150 + Math.abs(weg) * 12)
            const tempo = proSekunde * dt * (weg < 0 ? -1 : 1)
            const ziel = Math.max(0, Math.min(flick.contentHeight - flick.height,
                                              flick.contentY + tempo))
            if (ziel === flick.contentY) return
            flick.contentY = ziel
            // Die Auswahl muss mitziehen, sonst rollt nur die Ansicht. Sie endet an der letzten SICHTBAREN Zeile, nicht
            // beim Zeiger: sonst rollt `_cursorInsSichtfeld` hinterher (gemessen 1500 px/s, wo 250 gewollt waren).
            const p = editor.mapFromItem(null, zieher.point.scenePosition)
            const yInnen = Math.max(flick.contentY + 1,
                                    Math.min(flick.contentY + flick.height - 1, p.y))
            editor.moveCursorSelection(editor.positionAt(p.x, yInnen),
                                       TextEdit.SelectCharacters)
            flick.contentY = ziel
        }
    }

    // Übersichtsspalte ("Minimap") zeigt die ganze Datei verkleinert und lässt sich darin scrollen. Sie liegt über
    // der Fläche, der Text hält ihr rechts `_kartenRand` frei; die Fläche selbst ändert ihre Breite nie.
    TextMinimap {
        id: minimap
        objectName: "textMinimap"
        visible: root.showMap
        anchors { right: parent.right; top: parent.top; topMargin: root.topInset
                  bottom: statusBar.top }
        width: root.showMap ? root._kartenBreite : 0
        z: 2

        document: editor.textDocument
        problems: probleme
        contentY: flick.contentY
        viewportHeight: flick.height
        contentHeight: flick.contentHeight
        topPadding: editor.topPadding
        backgroundColor: Editor.gutterBackground
        problemColor: Qt.rgba(0.89, 0.38, 0.38, 1.0)
        textColor: Editor.text
        viewportColor: Qt.rgba(Editor.text.r, Editor.text.g, Editor.text.b, 0.13)
        borderColor: Qt.rgba(Editor.gutterText.r, Editor.gutterText.g,
                             Editor.gutterText.b, 0.25)

        onScrollRequested: function (ziel) { root._haltLoesen(); flick.contentY = ziel }
    }

    // Lauflicht über den Platzhalterzeilen: es lädt, nichts hängt. Bewegt wird nur dieser Streifen, die Balken malen
    // dafür nicht neu (der Software-Zeichner erneuert nur alte und neue Lage).
    Item {
        objectName: "textLauflicht"
        anchors.fill: flick
        clip: true
        visible: root._platzhalter
        z: 1
        Rectangle {
            id: lauflicht
            readonly property color _farbe: Editor.selection
            width: parent.width
            height: 180
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(lauflicht._farbe.r, lauflicht._farbe.g, lauflicht._farbe.b, 0) }
                GradientStop { position: 0.5; color: Qt.rgba(lauflicht._farbe.r, lauflicht._farbe.g, lauflicht._farbe.b, 0.2) }
                GradientStop { position: 1.0; color: Qt.rgba(lauflicht._farbe.r, lauflicht._farbe.g, lauflicht._farbe.b, 0) }
            }
            NumberAnimation on y {
                running: root._platzhalter
                from: -lauflicht.height
                to: flick.height
                duration: 1600
                loops: Animation.Infinite
            }
        }
    }

    Flickable {
        id: flick
        anchors {
            left: foldBar.right; right: parent.right
            top: parent.top; topMargin: root.topInset; bottom: statusBar.top
        }
        clip: true
        // RANDLOS: der Text füllt die Kachel von Rand zu Rand wie in einer IDE - der frühere 12-px-Rand mit gerundetem
        // Rechteck war das "extra Feld", das weg sollte. Der weiche Umbruch ist rein optisch, die Datei merkt nichts.
        //  Ohne Umbruch die ganze Breite der TextArea samt Polsterung: nur die natuerliche Textbreite schnitt den Rand ab.
        contentWidth: root._wrap ? width : editor.width
        // Beim Falten weiß `paintedHeight` nichts von den verborgenen Zeilen (gemessen: Dokument 68017 px,
        // `paintedHeight` blieb bei 85017), und sie dazu zu bewegen kostete einen Sprung an den Dateianfang.
        contentHeight: root._inhaltHoehe
        onContentHeightChanged: {
            if (root._haltZeile >= 0) { root._zeigeZeile(root._haltZeile); return }
            const max = Math.max(0, contentHeight - height)
            if (contentY > max) contentY = max
        }
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.AutoFlickIfNeeded

        ScrollBar.vertical: senkrecht
        ScrollBar.horizontal: waagerecht

        // y und Höhe kommen aus `positionToRectangle`, das auch eine weich umgebrochene Zeile trifft. KEIN
        // `+ topPadding`: die Funktion rechnet die Polsterung schon ein (bei `padding: 10` liefert Position 0 y = 10),
        // ein zweites Addieren schob den Streifen um 10 px. Die Nummernspalte muss es addieren - `blockBoundingRect` beginnt bei 0.
        Rectangle {
            objectName: "textZeilenmarke"
            visible: Editor.highlightCurrentLine && !root._readOnly
                     && editor.activeFocus
            z: -1
            x: 0
            width: Math.max(flick.width, flick.contentWidth)
            //  `cursorRectangle` meldet sich auch, wenn ein Neuumbruch die Zeile verschiebt; die Position allein nicht.
            y: editor.cursorRectangle.y
            height: editor.cursorRectangle.height
            color: Editor.currentLine
        }

        TextDecorations {
            id: decorations
            objectName: "textDecorations"
            z: -1
            x: 0
            y: flick.contentY
            //  In 256-px-Stufen: jede Groessenaenderung legt Qts Zeichenflaeche neu an, im Teiler-Zug je Bild.
            width: Math.ceil(Math.max(flick.width, flick.contentWidth) / 256) * 256
            height: flick.height

            document: editor.textDocument
            path: root.currentPath
            foldBar: foldBar
            problems: probleme
            contentY: flick.contentY
            viewportHeight: flick.height
            cursorPosition: editor.cursorPosition
            leftPadding: editor.leftPadding
            topPadding: editor.topPadding
            font: editor.font
            tabWidth: Editor.tabWidth
            showGuides: Editor.indentGuides
            showBrackets: Editor.matchBrackets

            guideColor: Qt.rgba(Editor.gutterText.r, Editor.gutterText.g,
                                Editor.gutterText.b, 0.45)
            markerColor: Editor.gutterText
            bracketColor: Qt.rgba(Editor.text.r, Editor.text.g, Editor.text.b, 0.20)
            errorColor: Qt.rgba(0.86, 0.31, 0.31, 0.38)
            matchColor: Qt.rgba(Editor.selection.r, Editor.selection.g,
                                Editor.selection.b, 0.55)
            searchColor: Qt.rgba(Editor.selection.r, Editor.selection.g,
                                 Editor.selection.b, 0.47)
            showSearch: root._findHighlight
            placeholderLines: root._platzhalter ? syntax.lineHint : 0
            placeholderColor: Qt.rgba(Editor.gutterText.r, Editor.gutterText.g,
                                      Editor.gutterText.b, 0.22)
        }

        // BEWUSST ohne `TextArea.flickable`: diese Anbindung installiert Qts "Cursor ins Bild rollen", und das feuert
        // bei JEDER Layout-Neuberechnung - beim Zuklappen eines Blocks sprang die Ansicht an den Dateianfang (gemessen:
        // Scrollstand 4000 -> 17). Als gewöhnliches Kind folgt sie dem Cursor nur, wenn er sich wirklich bewegt.
        TextArea {
            id: editor
            objectName: "textEditorArea"
            readOnly: root._readOnly || syntax.loading
            selectByMouse: true
            width: root._wrap ? (root._umbruchBreite > 0 ? root._umbruchBreite : flick.width)
                              : Math.max(syntax.steppedLayout ? syntax.naturalWidth + leftPadding + rightPadding
                                                              : implicitWidth, flick.width)
            height: Math.max(root._feldHoehe, root._inhaltHoehe)
            onCursorPositionChanged: root._cursorInsSichtfeld()

            // Die drei Punkte SIND der Knopf, nicht nur eine Marke. Ein `TapHandler` nimmt den Zeiger nur passiv - das
            // Textfeld behält Markieren und Cursor setzen. Gerechnet wird in den Koordinaten der Zusatzzeichnung.
            TapHandler {
                acceptedButtons: Qt.LeftButton
                onTapped: function (punkt) {
                    const p = decorations.mapFromItem(editor, punkt.position)
                    const start = decorations.foldMarkerAt(p.x, p.y)
                    if (start >= 0) foldBar.toggleFold(start)
                }
            }

            // Zieht man aus dem Fenster heraus, bekommt das Textfeld keine Mausereignisse mehr und die Auswahl bliebe an
            // der letzten sichtbaren Zeile stehen. Der `PointHandler` verfolgt den Zeiger, ohne ihn zu greifen.
            PointHandler {
                id: zieher
                objectName: "textZieher"
                acceptedButtons: Qt.LeftButton
                target: null
            }

            // Zeichnet den Text im Software-Backend selbst; sonst bleibt es leer und Qt zeichnet.
            CodeViewport {
                id: codeSicht
                objectName: "codeViewport"
                anchors.fill: parent
                textItem: editor
                backgroundColor: Editor.background
                //  Gesetzt statt gebunden: das Melden der Sicht legt aus, das Ruecken schiebt contentY noch im Setzen weiter,
                //  und Qt verwarf diese zweite Auswertung als Schleife - die Sicht blieb um den Schub zurueck.
                function _obenMelden() { viewTop = flick.contentY - editor.y }
                Component.onCompleted: _obenMelden()
                viewHeight: flick.height
                viewLeft: flick.contentX - editor.x
                viewWidth: flick.width
                onBreiteFaellig: {
                    if (root._wrap && !syntax.steppedLayout && root._umbruchJeZeichen * editor.length > 8) umbruchRuhe.restart()
                    else root._umbruchSetzen()
                }
            }
            wrapMode: root._wrap ? TextEdit.Wrap : TextEdit.NoWrap
            color: Editor.text
            selectionColor: Editor.selection
            font: App.fallbackFont("monospace", 13)
            padding: 10
            rightPadding: 10 + root._kartenRand
            background: null
            // Live-Transliteration über gezieltes `remove()`/`insert()` statt Neuzuweisung von `text` - so bleiben
            // Undo-Stack und Tempo großer Dateien intakt. Pfeil-runter in der letzten Zeile springt ans Zeilenende.
            Keys.onDownPressed: (e) => {
                const yCur = editor.positionToRectangle(editor.cursorPosition).y
                const yEnd = editor.positionToRectangle(editor.length).y
                if (Math.abs(yCur - yEnd) < 0.5 && editor.cursorPosition < editor.length) {
                    if (e.modifiers & Qt.ShiftModifier)
                        editor.moveCursorSelection(editor.length)
                    else
                        editor.cursorPosition = editor.length
                    e.accepted = true
                } else {
                    e.accepted = false
                }
            }
            property bool _trGuard: false
            function _applyTranslit() {
                if (editor._trGuard || root._loading || !Translit.enabled)
                    return
                editor._trGuard = true
                const r = Translit.applyInDocument(editor.textDocument,
                                                   editor.cursorPosition)
                if (r.changed)
                    editor.cursorPosition = r.cursor
                editor._trGuard = false
            }

            // Strg+Z / Strg+Y: die Transliteration muss STILLHALTEN. Ein Undo stellt den lateinischen Stand her,
            // `onTextChanged` feuert, und sie schriebe ihn sofort um - Strg+Z pendelte endlos (`bench_translitundo`).
            function _guardedUndo() {
                editor._trGuard = true
                editor.undo()
                editor._trGuard = false
            }
            function _guardedRedo() {
                editor._trGuard = true
                editor.redo()
                editor._trGuard = false
            }
            onTextChanged: {
                if (!root._loading) root.dirty = true
                if (!root._loading && root._findOpen && root._findStatus !== "") findZaehlen.restart()
                editor._applyTranslit()
            }
            Keys.onPressed: function(e) {
                if (e.key === Qt.Key_PageDown || e.key === Qt.Key_PageUp) {
                    root._blaettern(e.key === Qt.Key_PageDown)
                    e.accepted = true
                    return
                }
                if (!(e.modifiers & Qt.ControlModifier))
                    return
                if (e.key === Qt.Key_S) {
                    root.save(); e.accepted = true; return
                }
                if (e.key === Qt.Key_Z) {
                    if (e.modifiers & Qt.ShiftModifier) editor._guardedRedo()
                    else                                editor._guardedUndo()
                    e.accepted = true; return
                }
                if (e.key === Qt.Key_Y) {
                    editor._guardedRedo(); e.accepted = true
                    return
                }
                if (e.key === Qt.Key_F) {
                    root._openFind(); e.accepted = true
                }
            }

            // Mit `Editor.tabSpaces` (Vorgabe AN, wie Kate) schreibt die Taste LEERZEICHEN statt eines Tabulators - Kate
            // legt gar keinen in die Datei. Aufgefüllt wird bis zum NÄCHSTEN Halt, sonst stünden die Spalten versetzt.
            Keys.onTabPressed: function(e) {
                if (root._readOnly) { e.accepted = true; return }
                if (!Editor.tabSpaces) { e.accepted = false; return }
                const spalte = syntax.columnAt(editor.cursorPosition)
                const rest = Editor.tabWidth - (spalte % Editor.tabWidth)
                editor.insert(editor.cursorPosition, " ".repeat(rest))
                e.accepted = true
            }
        }
    }

    // Neben der Übersicht statt unter ihr: als Geschwister der Fläche legt Qt sie nicht an deren Rand.
    ScrollBar {
        id: senkrecht
        objectName: "textScrollV"
        anchors { top: flick.top; bottom: flick.bottom; right: minimap.left }
        policy: ScrollBar.AsNeeded
        onPressedChanged: if (pressed) root._haltLoesen()
    }
    ScrollBar {
        id: waagerecht
        anchors { left: flick.left; right: minimap.left; bottom: flick.bottom }
        policy: root._wrap ? ScrollBar.AlwaysOff : ScrollBar.AsNeeded
    }

    Timer {
        id: highlightTimer
        interval: 180
        //  Die Treffer zeichnet `TextDecorations` (hinter dem Text, nur die
        //  sichtbaren Zeilen). Ein Zeichenformat je Block kostete bei 10 000
        //  Zeilen 10,3 s, weil Qt dann das Dokument neu vermisst.
        onTriggered: decorations.setSearchTerm(findField.text, root._findCase)
    }

    //  Getippt oder geloescht bei offener Suche: nur die Zahl "3 von 10" neu, Auswahl und Rollstand bleiben.
    Timer {
        id: findZaehlen
        interval: 250
        onTriggered: {
            if (!root._findOpen || findField.text.length === 0) return
            const r = syntax.findNext(findField.text, editor.selectionStart, root._findCase, root._findWords, false)
            root._findStatus = r.found ? App.uiText(App.language, "EditorFindCounter").arg(r.index).arg(r.total)
                                       : App.uiText(App.language, "EditorFindNoMatch")
        }
    }

    Rectangle {
        id: findBar
        visible: root._findOpen
        anchors { top: parent.top; topMargin: root.topInset + 8
                  right: parent.right; rightMargin: 18 }
        z: 6
        radius: 8
        color: App.themeMenuBarBg
        border.color: App.themeBorder
        width: findGrid.implicitWidth + 20
        height: findGrid.implicitHeight + 16

        component FField: Rectangle {
            id: ff
            property alias field: innerField
            property alias text: innerField.text
            property string ph: ""
            signal accepted()
            signal shiftAccepted()
            signal escaped()
            width: 200; height: 28; radius: 6
            color: App.themeCard
            border.color: innerField.activeFocus ? App.themeAccent : App.themeBorder
            TextField {
                id: innerField
                anchors.fill: parent
                anchors.leftMargin: 8; anchors.rightMargin: 8
                verticalAlignment: TextInput.AlignVCenter
                placeholderText: ff.ph
                color: App.themeTextPrimary
                placeholderTextColor: App.themeTextMuted
                font.pixelSize: 12
                background: null
                onTextChanged: translitHaken.pruefe()
                TranslitInput { id: translitHaken; feld: innerField }
                Keys.onPressed: function (e) {
                    if (e.key === Qt.Key_Escape) {
                        ff.escaped(); e.accepted = true
                    } else if (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) {
                        if (e.modifiers & Qt.ShiftModifier) ff.shiftAccepted()
                        else                                ff.accepted()
                        e.accepted = true
                    }
                }
            }
        }

        // ALLES über die eigene `id`, nie über `parent`: an der Wurzel einer Inline-Komponente zeigt `parent` auf das
        // umgebende Element, in einem `TapHandler` sogar auf die Wurzel der Datei - ohne id blieb jede Beschriftung leer.
        component FBtn: Rectangle {
            id: fb
            property string iconName: ""
            property string label: ""
            property string tip: ""
            property bool   an: false
            property bool   wide: false
            signal clicked()
            width: fb.wide ? (btnText.implicitWidth + 20) : 28
            height: 28; radius: 6
            color: fbHover.hovered ? App.themeCard : "transparent"
            border.color: fb.an ? App.themeAccent : App.themeBorder
            DrawnIcon {
                anchors.centerIn: parent
                visible: fb.iconName.length > 0
                name: fb.iconName
                size: 14
                color: fb.an ? App.themeAccent : App.themeTextPrimary
            }
            Text {
                id: btnText
                anchors.centerIn: parent
                visible: fb.iconName.length === 0
                text: fb.label
                color: fb.an ? App.themeAccent : App.themeTextPrimary
                font.pixelSize: 12
            }
            HoverHandler { id: fbHover }
            TapHandler { onTapped: fb.clicked() }
            ToolTip.visible: fbHover.hovered && fb.tip.length > 0
            ToolTip.delay: 500
            ToolTip.text: fb.tip
        }

        GridLayout {
            id: findGrid
            anchors.centerIn: parent
            columns: 2
            rowSpacing: 6
            columnSpacing: 8

            FField {
                id: findField
                ph: App.uiText(App.language, "EditorFindPlaceholder")
                onAccepted: root._findNext(false)
                onShiftAccepted: root._findNext(true)
                onEscaped: root._closeFind()
                field.onTextChanged: root._findRefresh()
            }
            RowLayout {
                spacing: 4
                FBtn { iconName: "chevron-up"
                       tip: App.uiText(App.language, "EditorFindPrev")
                       onClicked: root._findNext(true) }
                FBtn { iconName: "chevron-down"
                       tip: App.uiText(App.language, "EditorFindNext")
                       onClicked: root._findNext(false) }
                FBtn { label: "Aa"; tip: App.uiText(App.language, "EditorFindCase")
                       an: root._findCase
                       onClicked: { root._findCase = !root._findCase; root._findRefresh() } }
                FBtn { label: "W"; tip: App.uiText(App.language, "EditorFindWords")
                       an: root._findWords
                       onClicked: { root._findWords = !root._findWords; root._findRefresh() } }
                FBtn { iconName: "list"
                       tip: App.uiText(App.language, "EditorFindHighlight")
                       an: root._findHighlight
                       onClicked: { root._findHighlight = !root._findHighlight
                                    highlightTimer.restart() } }
                FBtn { iconName: "close"
                       tip: App.uiText(App.language, "EditorFindClose")
                       onClicked: root._closeFind() }
            }

            FField {
                id: replaceField
                enabled: !root._readOnly
                opacity: enabled ? 1.0 : 0.45
                ph: App.uiText(App.language, "EditorReplacePlaceholder")
                onAccepted: root._doReplace()
                onEscaped: root._closeFind()
            }
            RowLayout {
                spacing: 4
                enabled: !root._readOnly
                opacity: enabled ? 1.0 : 0.45
                FBtn { wide: true; label: App.uiText(App.language, "EditorFindReplaceOne")
                       onClicked: root._doReplace() }
                FBtn { wide: true; label: App.uiText(App.language, "EditorFindReplaceAll")
                       onClicked: root._doReplaceAll() }
                Item { Layout.fillWidth: true }
                Text {
                    text: root._findStatus
                    color: root._findStatus === App.uiText(App.language, "EditorFindNoMatch")
                           ? Qt.rgba(1, 0.55, 0.35, 1) : App.themeTextMuted
                    font.pixelSize: 11
                    Layout.alignment: Qt.AlignVCenter
                }
            }
        }
    }

    Rectangle {
        id: statusBar
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom
                  bottomMargin: root.bottomInset }
        height: 22
        color: Editor.gutterBackground
        z: 3
        Rectangle { anchors.top: parent.top; width: parent.width; height: 1
                    color: Qt.rgba(Editor.gutterText.r, Editor.gutterText.g,
                                   Editor.gutterText.b, 0.25) }

        Row {
            id: statusLinks
            anchors { left: parent.left; leftMargin: 10
                      verticalCenter: parent.verticalCenter }
            spacing: 14

            component Feld: Text {
                color: Editor.gutterText
                font.pixelSize: 11
                anchors.verticalCenter: parent.verticalCenter
            }

            Feld {
                text: App.uiText(App.language, "EditorStatusLineCol")
                          .arg(gutter.cursorLine).arg(gutter.cursorColumn)
            }
            Feld { text: gutter.lineCount + " " + App.uiText(App.language, "EditorStatusLines") }
            Feld { text: syntax.active ? syntax.languageLabel
                                       : App.uiText(App.language, "EditorStatusPlain") }
            Feld { text: "UTF-8" }
            Feld {
                text: App.uiText(App.language, "EditorStatusWrapOn")
                visible: root._wrap
            }
            //  Die Unterstreichung sagt WO, dieser Satz sagt WAS. Bei mehreren
            //  Fundstellen steht die Zahl DAVOR - der Satz der ersten bleibt
            //  trotzdem stehen, sonst weiss man nur, DASS etwas ist.
            Feld {
                visible: probleme.count > 0
                color: Qt.rgba(0.89, 0.38, 0.38, 1.0)
                text: {
                    const satz = root._problemText(probleme.list()[0])
                    return probleme.count === 1
                        ? satz
                        : App.uiText(App.language, "ProblemCount").arg(probleme.count)
                          + ": " + satz
                }
            }
        }

        Row {
            anchors { right: parent.right; rightMargin: root._readOnly ? 140 : 10
                      verticalCenter: parent.verticalCenter }
            visible: root.dirty && !root._readOnly
            spacing: 5
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 6; height: 6; radius: 3
                color: App.themeAccent
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: App.uiText(App.language, "EditorStatusModified")
                color: App.themeAccent
                font.pixelSize: 11
            }
        }

        Text {
            //  Links an den Feldern nur, solange sichtbar: verborgen wurde der lange Satz sonst bei jedem Teilerschritt neu
            //  gekuerzt. Eine Breite aus `implicitWidth` oder dem eigenen `visible` blieb 0 (Bindungsschleife).
            anchors { left: root._readOnly ? statusLinks.right : undefined; leftMargin: 24
                      right: parent.right; rightMargin: 10
                      verticalCenter: parent.verticalCenter }
            horizontalAlignment: Text.AlignRight
            visible: root._readOnly
            //  Die Ablage ist nicht zu gross - sie wird nur angezeigt.
            text: App.uiText(App.language,
                             root.isEditNotes ? "EditNotesReadOnlyTip"
                                              : (root.isStorage ? "StorageReadOnlyTip"
                                                                : "TextReadOnlyTip"))
            color: Qt.rgba(1, 0.72, 0.45, 1)
            font.pixelSize: 11
            elide: Text.ElideRight
        }
    }

    Connections {
        target: Viewer
        //  Das Signal geht an ALLE Textflaechen - geantwortet wird nur dort, wo der Auftrag herkam.
        function onTextPdfExportFinished(ok, target, error) {
            if (!root._pdfBusy) return
            root._pdfBusy = false
            root.pdfFinished(ok, target, error)
        }
        function onTextPdfPreviewReady(token, pfad, n) {
            if (token !== root._pdfToken) return
            root.pdfPreviewPath = pfad
            root.pdfPages = n
        }
        function onTextPdfPagesCounted(n) {
            if (!root._pdfZaehlt) return
            root._pdfZaehlt = false
            root.pdfPages = n
        }
    }

    function _toast(msg) {
        toastLabel.text = msg
        toast.visible = true
        toastTimer.restart()
    }
    Rectangle {
        id: toast
        anchors { horizontalCenter: parent.horizontalCenter; bottom: statusBar.top
                  bottomMargin: 18 }
        width: toastLabel.implicitWidth + 28
        height: 32
        radius: 16
        visible: false
        z: 8
        color: Qt.rgba(0, 0, 0, 0.78)
        border.color: App.themeBorder; border.width: 1
        Text {
            id: toastLabel
            anchors.centerIn: parent
            color: "#ffffff"; font.pixelSize: 12
            elide: Text.ElideMiddle
            width: Math.min(implicitWidth, root.width - 80)
            horizontalAlignment: Text.AlignHCenter
        }
        Timer { id: toastTimer; interval: 3500; onTriggered: toast.visible = false }
    }

    NumberAnimation {
        id: scrollAnim
        target: flick; property: "contentY"
        duration: 180; easing.type: Easing.OutCubic
    }
    NumberAnimation {
        id: scrollAnimX
        target: flick; property: "contentX"
        duration: 180; easing.type: Easing.OutCubic
    }
    MouseArea {
        anchors.fill: flick
        acceptedButtons: Qt.NoButton
        onWheel: (wheel) => {
            //  Umschalt+Rad und das seitliche Rad des Touchpads rollen waagrecht; mit Umschalt Rad runter = nach links (Nutzerwunsch).
            const quer = (wheel.modifiers & Qt.ShiftModifier)
                         || Math.abs(wheel.angleDelta.x) + Math.abs(wheel.pixelDelta.x)
                            > Math.abs(wheel.angleDelta.y) + Math.abs(wheel.pixelDelta.y)
            if (quer) {
                const maxX = Math.max(0, flick.contentWidth - flick.width)
                const dx = wheel.angleDelta.x !== 0 || wheel.pixelDelta.x !== 0
                const winkel = dx ? wheel.angleDelta.x : wheel.angleDelta.y
                const pixel = dx ? wheel.pixelDelta.x : wheel.pixelDelta.y
                const rawX = ((wheel.modifiers & Qt.ShiftModifier) ? -1 : 1)
                             * (winkel !== 0 ? (winkel / 120) * (flick.width * 0.25) : pixel * 1.6)
                const baseX = scrollAnimX.running ? scrollAnimX.to : flick.contentX
                scrollAnimX.from = flick.contentX
                scrollAnimX.to = Math.max(0, Math.min(baseX - rawX, maxX))
                if (maxX > 0) scrollAnimX.restart()
                wheel.accepted = true
                return
            }
            root._haltLoesen()
            var maxY = Math.max(0, flick.contentHeight - flick.height)
            if (maxY <= 0) { wheel.accepted = true; return }
            var raw = (wheel.angleDelta.y !== 0)
                      ? (wheel.angleDelta.y / 120) * (flick.height * 0.5)
                      : wheel.pixelDelta.y * 1.6
            var base = scrollAnim.running ? scrollAnim.to : flick.contentY
            var tgt = Math.max(0, Math.min(base - raw, maxY))
            scrollAnim.from = flick.contentY
            scrollAnim.to = tgt
            scrollAnim.restart()
            wheel.accepted = true
        }
    }
}
