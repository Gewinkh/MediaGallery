pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import MediaGallery 1.0
import "../common"

// Gerenderte Markdown-Ansicht, nur lesen. Bearbeitet wird im Rohtext, zwischen beiden schaltet der Viewer um.
Item {
    id: root

    property string source: ""
    property real   topInset: 0
    property real   bottomInset: 0

    signal openFileRequested(string path)

    readonly property real _pad: 18
    // Lesbare Zeilenlaenge: breiter als rund 110 Zeichen wird Fliesstext muehsam.
    readonly property real _maxWidth: 980
    property real _keepY: -1
    // Code-Bloecke als Terminal: dunkler als die Seite, bei hellem Profil nur leicht abgesetzt.
    readonly property bool _hell: Editor.background.hslLightness > 0.5
    readonly property color _termBg: root._hell ? Qt.darker(Editor.background, 1.05)
                                                : Qt.darker(Editor.background, 1.5)
    readonly property color _termHead: Qt.tint(root._termBg, Qt.rgba(Editor.text.r, Editor.text.g, Editor.text.b, 0.07))
    readonly property color _termLine: Qt.rgba(Editor.text.r, Editor.text.g, Editor.text.b, 0.13)
    property string _shownSource: ""
    readonly property font _kopfSchrift: App.fallbackFont("monospace", 11)
    //  Kasten, dessen Knopf gerade den Haken zeigt; ein Zeitgeber fuer alle statt einer je Kasten.
    property int _kopiert: -1
    Timer { id: zurueck; interval: 1400; onTriggered: root._kopiert = -1 }

    //  `colorFor` ist ein Aufruf und bindet nicht; erst das Lesen von `profile` (NOTIFY paletteChanged) tut es.
    function _edColor(key) { void Editor.profile; return Editor.colorFor(key) }
    //  Ueber root, nicht view.source: die Zuweisung loeste die Bindung, die naechste Datei kam nie an.
    function release() { root.source = "" }

    //  PDF-Vertrag des Viewers (s. TextSurface).
    readonly property string pdfKind: "markdown"
    readonly property bool pdfBusy: view.exporting
    property int pdfPages: -1
    property string pdfPreviewPath: ""
    signal pdfFinished(bool ok, string target, string error)
    //  Ein Klick aufs Aufgaben-Kaestchen hat die Datei geschrieben: dieses eine Zeichen.
    signal sourceWritten(int line, int column, string text)
    function pdfCount(nativ, quer, alle) {
        root.pdfPages = -1
        view.countPdfPages(!nativ, quer)
    }
    function pdfPreview(nativ, quer, alle) {
        root.pdfPreviewPath = ""
        root.pdfPages = -1
        view.previewPdf(!nativ, quer)
    }
    function pdfExport(nativ, quer, alle, von, bis, seiten) {
        view.exportPdf(view.pdfTarget(), !nativ, quer, von, bis, seiten || [])
    }
    Connections {
        target: view
        function onPdfPagesCounted(n) { root.pdfPages = n }
        function onPdfPreviewReady(pfad, n) { root.pdfPreviewPath = pfad; root.pdfPages = n }
        function onPdfExportFinished(ok, target, error) { root.pdfFinished(ok, target, error) }
        function onSourceWritten(line, column, text) { root.sourceWritten(line, column, text) }
    }
    //  `line` = Quellzeile, die danach oben stehen soll; vor dem Laden gesetzt, weil die neue Fassung sofort kommen kann.
    function reload(line) {
        root._keepY = flick.contentY
        root._keepLine = line === undefined ? -1 : line
        view.reload()
    }
    //  Leseposition als Quellzeile fuer den Wechsel zum Rohtext und zurueck.
    property int _keepLine: -1
    function topSourceLine() {
        if (!view.ready) return -1
        return view.sourceLineAt(doc.positionAt(0, Math.max(0, flick.contentY - sicht.y + 12)))
    }
    function showSourceLine(line) {
        if (line < 0) return
        if (!view.ready) root._keepLine = line
        else root._scrollTo(view.positionOfSourceLine(line))
    }

    function _openLink(link) {
        const r = view.resolveLink(link)
        if (r.kind === "details") {
            root._keepY = flick.contentY
            view.toggleDetails(r.id)
        } else if (r.kind === "anchor") {
            root._scrollTo(r.position)
        } else if (r.kind === "file") {
            root.openFileRequested(r.path)
        } else if (r.kind === "url") {
            Qt.openUrlExternally(r.url)
        }
    }
    function _scrollTo(pos) {
        if (pos < 0) return
        const y = sicht.y + doc.positionToRectangle(pos).y - 8
        flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, y))
    }
    function _scrollBy(dy) {
        flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height),
                                              flick.contentY + dy))
    }

    // Jede Breitenänderung legt die ganze TextEdit neu aus. Kostet das mehr als ein halbes Bild, zeichnet die Ansicht
    // beim Ziehen nur das Sichtbare je Bild neu umbrochen (`MarkdownViewport`), ausgelegt wird im Arbeitsfaden, sobald
    // die Breite ruht; geschätzt je Zeichen.
    readonly property real _breiteOhne: Math.max(40, Math.min(flick.width - 2 * root._pad, root._maxWidth))
    //  Inhaltsverzeichnis rechts, nur wenn daneben noch eine volle Lesespalte bleibt; der Text rueckt dafuer nach links.
    readonly property real _tocBreite: 220
    //  Erst waechst die Lesespalte bei 48 Abstand auf volle Breite, danach erst der Abstand bis 96.
    readonly property real _tocRaum: flick.width - 2 * root._pad - root._tocBreite
    readonly property real _tocAbstand: root._abstandBei(root._tocRaum)
    function _abstandBei(raum) { return Math.max(48, Math.min(96, raum - root._maxWidth)) }
    readonly property real _breiteMit: Math.min(root._tocRaum - root._tocAbstand, root._maxWidth)
    readonly property bool _tocPlatz: root._breiteMit >= 700
    readonly property bool _tocDa: view.hasToc && root._tocPlatz
    readonly property real _sollBreite: root._tocDa ? root._breiteMit : root._breiteOhne
    property real _breiteJeZeichen: 0.0005
    readonly property bool _gross: root._breiteJeZeichen * doc.length > 8
    function _breiteSetzen() {
        if (view.layoutWidth === root._sollBreite) return
        const obenY = Math.max(0, flick.contentY - sicht.y)
        const oben = doc.positionAt(0, obenY)
        const versatz = obenY - doc.positionToRectangle(oben).y
        const t0 = Date.now()
        view.layoutWidth = root._sollBreite
        const ms = Date.now() - t0
        if (ms >= 4 && doc.length > 0) root._breiteJeZeichen = ms / doc.length
        if (flick.contentY > 0)
            flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height),
                                                  sicht.y + doc.positionToRectangle(oben).y + versatz))
    }
    function _breiteOffen() { return view.layoutWidth > 0 && view.ready && view.layoutWidth !== root._sollBreite }
    function _breiteFolgen() {
        if (!root._breiteOffen()) return
        if (root._gross) App.noteLayoutMotion()
        else root._breiteSetzen()
    }
    on_SollBreiteChanged: root._breiteFolgen()
    //  Beim zweiten Oeffnen kam die Quelle vor der Breite: gebaut wurde fuer 40 px (duenne Spalte), dann ein zweites Mal.
    property bool _breiteDa: false
    Component.onCompleted: if (flick.width > 0) root._breiteDa = true
    Connections {
        target: App
        function onLayoutMovingChanged() {
            if (!App.layoutMoving && root._gross && root._breiteOffen()) view.relayout()
        }
    }
    // Verdeckt (Rohtext vorn) kam keine Breite an; beim Zeigen gleich neu auslegen statt nach der Pause.
    onVisibleChanged: {
        if (!visible || view.layoutWidth <= 0 || view.layoutWidth === root._sollBreite) return
        if (root._gross) view.relayout()
        else Qt.callLater(root._breiteSetzen)
    }

    Rectangle { anchors.fill: parent; color: Editor.background }

    MarkdownView {
        id: view
        objectName: "markdownView"
        source: root._breiteDa ? root.source : ""
        document: doc.textDocument
        targetWidth: root._sollBreite
        tocTargetWidth: root._tocPlatz ? root._breiteMit : 0
        // Nach jedem neuen Dokument: bei derselben Datei die Stelle halten, bei einer anderen nach oben.
        //  `revision` meldet sich mit jedem Zustandswechsel, auch beim Start eines Neubaus; gezaehlt wird nur ein neues Dokument.
        property int _gesehen: 0
        //  Rollstand vor dem Tausch der Dokumente; waehrend des Tauschs rundet die Rolle ihn.
        property real _vorTausch: -1
        onHaltHoeheChanged: if (view.haltHoehe > 0) view._vorTausch = flick.contentY
        onRevisionChanged: {
            if (view.revision === view._gesehen) return
            view._gesehen = view.revision
            const gleich = root._shownSource === view.source
            root._shownSource = view.source
            //  Nach der Breitenvorschau steht die Zeile, die oben war, im neuen Layout um `versatz` tiefer.
            const versatz = sicht.ankerVersatz()
            if (!gleich) sicht.ankerVerwerfen()
            const stand = view._vorTausch >= 0 ? view._vorTausch : flick.contentY
            view._vorTausch = -1
            const ziel = gleich ? (root._keepY >= 0 ? root._keepY : stand + versatz) : 0
            const zeile = gleich ? root._keepLine : -1
            root._keepY = -1
            root._keepLine = -1
            if (view.layoutWidth !== root._sollBreite) Qt.callLater(root._breiteFolgen)
            //  Sofort, sonst stuende ein Bild lang die alte Rollhoehe auf dem neuen Layout.
            if (zeile < 0 && (versatz !== 0 || stand !== flick.contentY))
                flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height), ziel))
            Qt.callLater(function () {
                if (zeile >= 0) root._scrollTo(view.positionOfSourceLine(zeile))
                else flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height), ziel))
            })
        }
    }

    Flickable {
        id: flick
        objectName: "markdownFlick"
        onWidthChanged: if (width > 0) root._breiteDa = true
        anchors { fill: parent; topMargin: root.topInset; bottomMargin: root.bottomInset }
        clip: true
        contentWidth: width
        contentHeight: Math.max(doc.height, view.haltHoehe) + 2 * root._pad
        boundsBehavior: Flickable.StopAtBounds
        interactive: false
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        onContentYChanged: view.setViewport(flick.contentY - sicht.y, flick.height)
        onHeightChanged: view.setViewport(flick.contentY - sicht.y, flick.height)
        //  Rollt mit und deckt das Fenster: der Software-Zeichner meldet dem Compositor dann ein Rechteck statt eines je
        //  Tabellenzelle; an bis zu 1250 Rechtecken je Bild wartete KWin bis zu 100 ms mit dem naechsten.
        Rectangle { width: flick.width; height: flick.contentHeight; color: Editor.background }

        Repeater {
            model: view.codeBoxes
            delegate: Rectangle {
                id: kasten
                required property real boxX
                required property real boxY
                required property real boxWidth
                required property real boxHeight
                required property real boxHeader
                required property string boxLanguage
                x: sicht.x + kasten.boxX
                y: sicht.y + kasten.boxY
                width: kasten.boxWidth
                height: kasten.boxHeight
                radius: 8
                color: root._termBg
                border.width: 1
                border.color: root._termLine

                // Oben rund, unten gerade: das zweite Rechteck deckt die unteren Rundungen der Leiste ab.
                Rectangle {
                    id: kopf
                    x: 1; y: 1
                    width: kasten.width - 2
                    height: kasten.boxHeader - 1
                    radius: 7
                    color: root._termHead
                }
                Rectangle { x: 1; y: kopf.height - 7; width: kopf.width; height: 8; color: root._termHead }
                Rectangle { x: 1; y: kasten.boxHeader; width: kopf.width; height: 1; color: root._termLine }
                // Feste, auf ganze Pixel gerundete Lage: in einer `Row` liefen die Punkte oben buendig mit der
                // hoeheren Beschriftung. Einzeln statt per Repeater: beim Rollen entsteht das je Kasten neu.
                readonly property real _punktY: Math.round(kopf.y + (kopf.height - 10) / 2)
                Rectangle { x: 12; y: kasten._punktY; width: 10; height: 10; radius: 5; color: "#ff5f57"; opacity: 0.85 }
                Rectangle { x: 28; y: kasten._punktY; width: 10; height: 10; radius: 5; color: "#febc2e"; opacity: 0.85 }
                Rectangle { x: 44; y: kasten._punktY; width: 10; height: 10; radius: 5; color: "#28c840"; opacity: 0.85 }
                Text {
                    x: 12 + 3 * 16 + 6
                    y: Math.round(kopf.y + (kopf.height - implicitHeight) / 2)
                    text: kasten.boxLanguage
                    color: Editor.gutterText
                    font: root._kopfSchrift
                }
            }
        }

        //  Zeichnet den Text nahe dem Fenster; die TextEdit legt nur aus und markiert. Qt baute sonst beim Betreten einer
        //  grossen Tabelle alle ihre Zellen auf einmal.
        MarkdownViewport {
            id: sicht
            objectName: "markdownViewport"
            //  Allein aus flick.width, gleich der Mitte zwischen Rand und Verzeichnis: ueber `width` kam die Breite einen
            //  Schritt spaeter an, x sprang je Teilerschritt hin und zurueck, und Qts Software-Zeichner lief jedes Mal alle
            //  Textknoten darunter neu durch.
            x: {
                const raum = flick.width - 2 * root._pad - (root._tocDa ? root._tocBreite : 0)
                return root._pad + Math.max(0, raum - (root._tocDa ? root._abstandBei(raum) : 0) - root._maxWidth) / 2
            }
            y: root._pad
            width: root._sollBreite
            height: doc.height
            markdownView: view
            textItem: doc
            viewTop: flick.contentY - sicht.y
            viewHeight: flick.height
            onAnkerVerschoben: function (dy) {
                flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height), flick.contentY + dy))
            }

            TextEdit {
                id: doc
                objectName: "markdownText"
                //  Die Breite, fuer die das gezeigte Dokument ausgelegt ist; die Ansicht darum kann schon breiter sein.
                width: view.layoutWidth > 0 ? view.layoutWidth : root._sollBreite
                readOnly: true
                selectByMouse: true
                persistentSelection: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.RichText
                color: Editor.text
                selectionColor: Editor.selection
                onLinkActivated: function (link) { root._openLink(link) }

                HoverHandler {
                    cursorShape: doc.hoveredLink.length > 0 || sicht.taskBoxAt(point.position)
                                 ? Qt.PointingHandCursor
                                 : sicht.diagrammZiehbar(point.position) ? Qt.OpenHandCursor : Qt.IBeamCursor
                }

                // Pfeile links/rechts bleiben beim Viewer (Dateiwechsel); alles Senkrechte rollt die Ansicht.
                Keys.onPressed: function (e) {
                    const zeile = 40
                    switch (e.key) {
                    case Qt.Key_Down:     root._scrollBy(zeile); break
                    case Qt.Key_Up:       root._scrollBy(-zeile); break
                    case Qt.Key_PageDown: root._scrollBy(flick.height * 0.9); break
                    case Qt.Key_PageUp:   root._scrollBy(-flick.height * 0.9); break
                    case Qt.Key_Space:
                        root._scrollBy((e.modifiers & Qt.ShiftModifier ? -1 : 1) * flick.height * 0.9)
                        break
                    case Qt.Key_Home:     flick.contentY = 0; break
                    case Qt.Key_End:      root._scrollBy(flick.contentHeight); break
                    default:              return
                    }
                    e.accepted = true
                }
            }
        }

        //  Die Tabellenlinien, ueber dem Text wie Qts eigene: sonst laege die Toenung eines Zitats darueber. Qts eigene
        //  malte bei jedem Neuaufbau alle Zellen aller Tabellen.
        MarkdownGrid {
            objectName: "markdownGrid"
            x: sicht.x
            y: sicht.y
            width: doc.width
            height: doc.height
            markdownView: view
            viewTop: flick.contentY - sicht.y
            viewHeight: flick.height
        }

        //  Ueber der Textflaeche. Eine `MouseArea`, kein `TapHandler`: der liesse den Druck an die TextEdit durch,
        //  und die verwuerfe ihre Markierung.
        Repeater {
            model: view.codeBoxes
            delegate: Rectangle {
                id: knopf
                required property int boxIndex
                required property real boxX
                required property real boxY
                required property real boxWidth
                required property real boxHeader
                readonly property bool kopiert: root._kopiert === knopf.boxIndex
                objectName: "markdownCopy"
                //  Der Hinweis entsteht erst beim Zeigen: je Kasten kostete er beim Rollen, ohne dass ihn jemand sah.
                onKopiertChanged: if (knopfMaus.containsMouse) knopf.ToolTip.text = knopf._hinweis()
                function _hinweis() {
                    return App.uiText(App.language, knopf.kopiert ? "MarkdownCopied" : "MarkdownCopyCode")
                }
                x: sicht.x + knopf.boxX + knopf.boxWidth - width - 6
                y: sicht.y + knopf.boxY + (knopf.boxHeader - height) / 2
                width: 26; height: 22; radius: 5
                color: knopfMaus.containsMouse ? root._termLine : "transparent"

                DrawnIcon {
                    anchors.centerIn: parent
                    size: 15
                    name: knopf.kopiert ? "check" : "copy"
                    color: knopf.kopiert ? root._edColor("string") : Editor.gutterText
                }
                MouseArea {
                    id: knopfMaus
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onContainsMouseChanged: {
                        knopf.ToolTip.delay = 500
                        knopf.ToolTip.text = knopf._hinweis()
                        knopf.ToolTip.visible = knopfMaus.containsMouse
                    }
                    onClicked: {
                        if (view.copyCode(knopf.boxIndex)) {
                            root._kopiert = knopf.boxIndex
                            zurueck.restart()
                        }
                    }
                }
            }
        }
    }

    SmoothWheelArea { flickable: flick }

    //  Ueber der Radflaeche: Strg+Rad zoomt ein Diagramm, Umschalt- oder Querrad verschiebt es; sonst rollt die Seite.
    MouseArea {
        parent: flick
        anchors.fill: parent
        z: 3
        acceptedButtons: Qt.NoButton
        onWheel: function (w) {
            const p = mapToItem(sicht, w.x, w.y)
            const quer = w.angleDelta.x !== 0 ? w.angleDelta.x : w.angleDelta.y
            if (w.modifiers & Qt.ControlModifier)
                w.accepted = sicht.diagrammRad(p, w.angleDelta.y / 120, 0, 0)
            else if ((w.modifiers & Qt.ShiftModifier) || Math.abs(w.angleDelta.x) > Math.abs(w.angleDelta.y))
                w.accepted = sicht.diagrammRad(p, 0, w.pixelDelta.x !== 0 ? -w.pixelDelta.x : -quer / 120 * 80, 0)
            else
                w.accepted = false
        }
    }

    //  Ein Item fuer die ganze Spalte; ueber der Radflaeche, damit es selbst rollt, solange es laenger als sichtbar ist.
    MarkdownToc {
        id: toc
        objectName: "markdownToc"
        visible: root._tocDa
        markdownView: view
        x: flick.x + sicht.x + sicht.width + root._tocAbstand
        y: flick.y + root._pad
        width: root._tocBreite
        height: Math.max(0, flick.height - 2 * root._pad)
        viewTop: flick.contentY - sicht.y
        title: App.uiText(App.language, "MarkdownToc")
        textColor: Editor.text
        mutedColor: Editor.gutterText
        lineColor: root._termLine
        onActivated: function (position) { root._scrollTo(position) }
        onJumped: tocRad.motion.stop()
        SmoothWheelArea {
            id: tocRad
            flickable: toc
            enabled: toc.contentHeight > toc.height
            //  45 % der Liste unter dem Titel.
            stepFactor: toc.height > 0 ? 0.45 * (toc.height - toc.headHeight) / toc.height : 0
        }
    }

    BusyIndicator {
        anchors.centerIn: parent
        running: view.busy && !view.ready
        visible: running
    }

    Label {
        anchors.centerIn: parent
        visible: view.failed
        text: App.uiText(App.language, "MarkdownReadError")
        color: Editor.text
    }

    Rectangle {
        visible: view.truncated
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; bottomMargin: root.bottomInset }
        height: truncLabel.implicitHeight + 10
        color: Editor.gutterBackground
        Label {
            id: truncLabel
            anchors.centerIn: parent
            text: App.uiText(App.language, "MarkdownTruncated")
            color: Editor.gutterText
            font.pixelSize: 12
        }
    }
}
