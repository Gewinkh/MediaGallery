import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts
import MediaGallery 1.0
import "../common"

Item {
    id: root

    component ViewSubHead: ColumnLayout {
        property alias text: subLabel.text
        Layout.fillWidth: true
        Layout.topMargin: 14
        spacing: 0
        Text {
            id: subLabel
            Layout.fillWidth: true
            color: App.themeTextMuted
            font.pixelSize: 11
            font.capitalization: Font.AllUppercase
            font.letterSpacing: 1.2
        }
    }

    readonly property int winW: Window.window ? Window.window.width
                                : (App.initialWindowWidth  > 0 ? App.initialWindowWidth  : 1280)
    readonly property int winH: Window.window ? Window.window.height
                                : (App.initialWindowHeight > 0 ? App.initialWindowHeight : 800)

    // Obergrenze = Breite des Bildschirms, auf dem das FENSTER liegt; die Galerie klemmt die Zone ohnehin auf die
    // Fensterbreite, vorher ging der Regler bis 8000 px und der obere Teil seines Wegs tat nichts. Gemeldet von der
    // ApplicationShell - das angehängte `Screen` dieses Reiters sitzt im Popup und meldete den PRIMÄREN Schirm.
    readonly property int maxAreaW: App.screenWidth > 0 ? App.screenWidth : 3840

    ScrollView {
        id: viewScroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: root.width
            spacing: 14

            SettingsGroup {
                key: "view.scroll-speed"
                title: App.uiText(App.language, "SettingsViewScroll")
                Layout.fillWidth: true

                ColumnLayout {
                    id: scrollCol
                    Layout.fillWidth: true
                    spacing: 6
                    //  Faktor auf die Schrittweite; 1 ist die Vorgabe und heisst "2x".
                    readonly property var stops: [0.25, 0.375, 0.5, 1, 1.5]
                    readonly property var labels: ["0.5x", "0.75x", "1x", "2x", "3x"]
                    //  Naechste Stufe, falls die Datei einen Zwischenwert enthaelt.
                    readonly property int idx: {
                        let b = 0
                        for (let i = 1; i < stops.length; ++i)
                            if (Math.abs(stops[i] - App.scrollSpeed) < Math.abs(stops[b] - App.scrollSpeed)) b = i
                        return b
                    }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: App.uiText(App.language, "SettingsViewScrollHint")
                        color: App.themeTextMuted
                        font.pixelSize: 11
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Slider {
                            id: scrollSlider
                            objectName: "scrollSpeedSlider"
                            Layout.fillWidth: true
                            from: 0; to: scrollCol.stops.length - 1; stepSize: 1
                            snapMode: Slider.SnapAlways
                            value: scrollCol.idx
                            onMoved: App.scrollSpeed = scrollCol.stops[Math.round(value)]
                        }
                        Label {
                            text: scrollCol.labels[Math.round(scrollSlider.value)]
                            color: App.themeTextPrimary
                            Layout.preferredWidth: 40
                        }
                    }
                    Item {
                        Layout.fillWidth: true
                        Layout.rightMargin: 52
                        implicitHeight: 14
                        Repeater {
                            model: scrollCol.labels
                            delegate: Text {
                                required property int index
                                required property string modelData
                                text: modelData
                                color: App.themeTextMuted
                                font.pixelSize: 10
                                x: Math.max(0, scrollSlider.leftPadding + scrollSlider.handle.width / 2
                                               + (scrollSlider.availableWidth - scrollSlider.handle.width) * index
                                                 / (scrollCol.labels.length - 1) - width / 2)
                            }
                        }
                    }
                }
            }

            SettingsGroup {
                key: "view.files"
                title: App.uiText(App.language, "SettingsFilesGroup")
                Layout.fillWidth: true

                CheckBox {
                    text: App.uiText(App.language, "SettingsShowAllFiles")
                    checked: App.showAllFiles
                    onToggled: App.showAllFiles = checked
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsShowAllFilesHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                CheckBox {
                    text: App.uiText(App.language, "SettingsShowHidden")
                    checked: App.showHiddenFiles
                    onToggled: App.showHiddenFiles = checked
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsShowHiddenDesc")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                CheckBox {
                    text: App.uiText(App.language, "SettingsTableTxt")
                    checked: App.tableOpensTxt
                    onToggled: App.tableOpensTxt = checked
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsTableTxtTip")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                RowLayout {
                    spacing: 10
                    Text {
                        text: App.uiText(App.language, "SettingsTableDateOrder")
                        color: App.themeTextPrimary
                    }
                    ComboBox {
                        objectName: "tableDateOrder"
                        Layout.preferredWidth: 150
                        //  Die Formen selbst sind die Beschriftung - in beiden Sprachen gleich.
                        model: [ "DD/MM/YYYY", "MM/DD/YYYY" ]
                        currentIndex: App.tableDateMonthFirst ? 1 : 0
                        onActivated: App.tableDateMonthFirst = (currentIndex === 1)
                    }
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsTableDateOrderTip")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                CheckBox {
                    objectName: "tableGroupDigits"
                    text: App.uiText(App.language, "SettingsTableGroupDigits")
                    checked: App.tableGroupDigits
                    onToggled: App.tableGroupDigits = checked
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsTableGroupDigitsTip")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                CheckBox {
                    objectName: "tableGridLines"
                    text: App.uiText(App.language, "SettingsTableGridLines")
                    checked: App.tableGridLines
                    onToggled: App.tableGridLines = checked
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsTableGridLinesTip")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                SyntaxHint {
                    Layout.fillWidth: true
                    Layout.topMargin: 4
                    quelle: App.uiText(App.language, "SettingsTableFilterSyntax")
                }
            }

            SettingsGroup {
                key: "view.arrangement"
                title: App.uiText(App.language, "SettingsViewGalleryLayout")
                Layout.fillWidth: true

                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: App.uiText(App.language, "SettingsViewGalleryLayoutHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }

                // Eigene `ButtonGroup`, zwingend: `RadioButton` ist `autoExclusive` und gruppiert sonst über das ELTERNELEMENT
                // - `SettingsGroup` steckt alle Kinder in dieselbe innere ColumnLayout.
                ButtonGroup { id: galleryLayoutGroup }

                Repeater {
                    model: [
                        { label: App.uiText(App.language, "GalleryLayoutTiles"), value: false },
                        { label: App.uiText(App.language, "GalleryLayoutList"),  value: true }
                    ]
                    delegate: RadioButton {
                        required property var modelData
                        text: modelData.label
                        checked: App.galleryListLayout === modelData.value
                        ButtonGroup.group: galleryLayoutGroup
                        onToggled: if (checked) App.galleryListLayout = modelData.value
                        contentItem: Text {
                            text: parent.text; color: App.themeTextPrimary
                            leftPadding: parent.indicator.width + 6
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    visible: !App.galleryListLayout

                    ViewSubHead { text: App.uiText(App.language, "SettingsViewTileArrangement") }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: App.uiText(App.language, "SettingsViewArrangementHint")
                        color: App.themeTextMuted
                        font.pixelSize: 11
                    }

                    ButtonGroup { id: arrGroup }

                    Repeater {
                        model: [
                            { label: App.uiText(App.language, "SettingsViewAlignCenter"),               value: 0 },
                            { label: App.uiText(App.language, "SettingsViewAlignLeft"),             value: 1 },
                            { label: App.uiText(App.language, "SettingsViewAlignRight"),            value: 2 },
                            { label: App.uiText(App.language, "SettingsViewAlignManual"), value: 3 }
                        ]
                        delegate: RadioButton {
                            required property var modelData
                            text: modelData.label
                            checked: App.tileArrangement === modelData.value
                            ButtonGroup.group: arrGroup
                            onToggled: if (checked) App.setTileArrangement(modelData.value)
                            contentItem: Text {
                                text: parent.text; color: App.themeTextPrimary
                                leftPadding: parent.indicator.width + 6
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        spacing: 10
                        visible: App.tileArrangement === 3

                        // Vorschau originalgetreu zur Galerie: zentrierte Zone, an die Fensterbreite geklemmt (-2x12 px Rand), Zelle =
                        // Kachel + 8 px Abstand. Passt der Wunsch nicht ins Fenster, zeigt eine gestrichelte Kontur den geklemmten
                        // Wert - vorher wirkte der Breitenregler dadurch tot.
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 340
                            radius: 6
                            color: Qt.darker(App.themeBackground, 1.2)
                            border.color: App.themeBorder
                            clip: true

                            Item {
                                id: previewArea
                                anchors.fill: parent
                                anchors.margins: 10

                                readonly property real sf: Math.min(width / root.winW, height / root.winH)
                                readonly property real frameW: root.winW * previewArea.sf
                                readonly property real frameH: root.winH * previewArea.sf

                                Rectangle {
                                    id: winFrame
                                    anchors.centerIn: parent
                                    width: previewArea.frameW
                                    height: previewArea.frameH
                                    color: Qt.rgba(1, 1, 1, 0.03)
                                    border.color: App.themeBorder
                                    radius: 3

                                    readonly property int  gMargin: 12
                                    readonly property int  gSpacing: 8
                                    readonly property int  tW: tileW.value
                                    readonly property int  tH: tileH.value
                                    readonly property int  cellW: tW + gSpacing
                                    readonly property int  cellH: tH + gSpacing
                                    readonly property int  areaW: Math.min(App.manualAreaWidth,
                                                                           root.winW - 2 * gMargin)
                                    readonly property int  columns: Math.max(1, Math.floor(areaW / cellW))
                                    readonly property int  gridW: columns * cellW
                                    readonly property real gridX: Math.max(gMargin,
                                                                           (root.winW - gridW) / 2)
                                    readonly property int  zoneHpx: root.winH
                                    readonly property int  rows: Math.max(1, Math.floor(zoneHpx / cellH))

                                    Rectangle {
                                        visible: App.manualAreaWidth > winFrame.areaW
                                        x: Math.max(0, (winFrame.width
                                                        - App.manualAreaWidth * previewArea.sf) / 2)
                                        y: 0
                                        width: Math.min(winFrame.width,
                                                        App.manualAreaWidth * previewArea.sf)
                                        height: zoneRect.height
                                        color: "transparent"
                                        border.color: Qt.rgba(App.themeAccent.r, App.themeAccent.g,
                                                              App.themeAccent.b, 0.45)
                                        border.width: 1
                                        radius: 2
                                    }

                                    Rectangle {
                                        id: zoneRect
                                        readonly property real pad: 5
                                        x: winFrame.gridX * previewArea.sf - pad
                                        y: 0
                                        width: (winFrame.gridW - winFrame.gSpacing) * previewArea.sf
                                               + 2 * pad
                                        height: winFrame.zoneHpx * previewArea.sf
                                        color: Qt.rgba(App.themeAccent.r, App.themeAccent.g,
                                                       App.themeAccent.b, 0.14)
                                        border.color: App.themeAccent
                                        border.width: 1.5
                                        radius: 2

                                        Repeater {
                                            model: Math.min(400, winFrame.columns * winFrame.rows)
                                            delegate: Rectangle {
                                                required property int index
                                                readonly property int col: index % winFrame.columns
                                                readonly property int row: Math.floor(index / winFrame.columns)
                                                x: zoneRect.pad + col * winFrame.cellW * previewArea.sf
                                                y: zoneRect.pad + row * winFrame.cellH * previewArea.sf
                                                width: winFrame.tW * previewArea.sf
                                                height: winFrame.tH * previewArea.sf
                                                radius: 2
                                                color: App.themeBackground
                                                border.color: App.themeBorder
                                                opacity: 0.95
                                            }
                                        }

                                        Rectangle {
                                            id: zoneHandle
                                            width: 16; height: 16; radius: 8
                                            color: App.themeAccent
                                            border.color: "white"; border.width: 1.5
                                            anchors.right: parent.right
                                            anchors.verticalCenter: parent.verticalCenter
                                            anchors.rightMargin: -8

                                            DragHandler {
                                                id: zoneDrag
                                                target: null
                                                xAxis.enabled: true
                                                yAxis.enabled: false
                                                property int startW: 0
                                                onActiveChanged: if (active) startW = App.manualAreaWidth
                                                onActiveTranslationChanged: {
                                                    if (!active) return
                                                    var dx = activeTranslation.x / previewArea.sf
                                                    App.setManualAreaWidth(
                                                        Math.min(root.maxAreaW,
                                                                 Math.max(80, Math.round(startW + dx))))
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Label { text: App.uiText(App.language, "SettingsViewWidth"); color: App.themeTextPrimary; Layout.preferredWidth: 70 }
                            // `Math.min(..., maxAreaW)` ist Pflicht: fällt die Obergrenze unter den gespeicherten Wert, klemmt das
                            // Steuerelement seinen `value` SELBST und bricht damit die Bindung - steigt sie wieder, bliebe die Anzeige
                            // stehen. Ein eigenes `Binding`-Element tut es NICHT: es feuert, bevor `to` steht (beides gemessen).
                            Slider {
                                id: wSlider
                                objectName: "manualWidthSlider"   // Griff für Tests
                                Layout.fillWidth: true
                                from: 80; to: root.maxAreaW
                                value: Math.min(App.manualAreaWidth, root.maxAreaW)
                                onMoved: App.setManualAreaWidth(Math.round(value))
                            }
                            SpinBox {
                                from: 80; to: root.maxAreaW; stepSize: 10
                                value: Math.min(App.manualAreaWidth, root.maxAreaW)
                                editable: true
                                textFromValue: function(v){ return v + " px" }
                                valueFromText: function(t){ return parseInt(t) }
                                onValueModified: App.setManualAreaWidth(value)
                            }
                        }

                    }

                    ViewSubHead { text: App.uiText(App.language, "SettingsViewTileSize") }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label { text: App.uiText(App.language, "SettingsViewWidth"); color: App.themeTextPrimary }
                        SpinBox {
                            id: tileW
                            from: 40; to: App.maxTileWidth; stepSize: 8
                            // `Math.min` aus demselben Grund wie oben: schrumpft die Grenze unter den Wert, klemmt das Feld selbst und bricht
                            // die Bindung - ohne den Bezug auf die Grenze bliebe es stehen, auch wenn wieder Platz da ist.
                            value: Math.min(App.tileWidth, App.maxTileWidth)
                            editable: true
                            textFromValue: function(v){ return v + " px" }
                            valueFromText: function(t){ return parseInt(t) }
                            onValueModified: App.setTileSize(tileW.value, tileH.value)
                        }
                        Label { text: App.uiText(App.language, "SettingsViewHeight"); color: App.themeTextPrimary }
                        SpinBox {
                            id: tileH
                            from: 40; to: App.maxTileHeight; stepSize: 8
                            value: Math.min(App.tileHeight, App.maxTileHeight)
                            editable: true
                            textFromValue: function(v){ return v + " px" }
                            valueFromText: function(t){ return parseInt(t) }
                            onValueModified: App.setTileSize(tileW.value, tileH.value)
                        }
                        Item { Layout.fillWidth: true }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    visible: App.galleryListLayout

                    ViewSubHead { text: App.uiText(App.language, "SettingsViewListSize") }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: App.uiText(App.language, "SettingsViewListSizeHint")
                        color: App.themeTextMuted
                        font.pixelSize: 11
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label {
                            text: App.uiText(App.language, "SettingsViewListHeight")
                            color: App.themeTextPrimary
                        }
                        SpinBox {
                            id: listRowH
                            from: 28; to: 160; stepSize: 4
                            value: App.listRowHeight
                            editable: true
                            textFromValue: function(v){ return v + " px" }
                            valueFromText: function(t){ return parseInt(t) }
                            onValueModified: App.setListRowHeight(value)
                        }
                        Item { Layout.fillWidth: true }
                    }
                }
            }

            //  In der Listendarstellung zeigen Text und PDF immer ihren Typ - bei
            //  rund 30 px ist von fuenf Zeilen nichts zu erkennen. Ihre Schalter
            //  waeren dort wirkungslos und bleiben deshalb weg; der fuer Bilder
            //  gilt in BEIDEN Darstellungen.
            SettingsGroup {
                key: "view.text-preview"
                title: App.uiText(App.language, "SettingsViewPreviewGroup")
                Layout.fillWidth: true

                CheckBox {
                    visible: !App.galleryListLayout
                    text: App.uiText(App.language, "SettingsViewTextPreview")
                    checked: App.textPreviewContent
                    onToggled: App.textPreviewContent = checked
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Label {
                    visible: !App.galleryListLayout
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsViewTextPreviewHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                CheckBox {
                    visible: !App.galleryListLayout
                    Layout.topMargin: 6
                    text: App.uiText(App.language, "SettingsViewPdfPreview")
                    checked: App.pdfPreviewContent
                    onToggled: App.pdfPreviewContent = checked
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                CheckBox {
                    text: App.uiText(App.language, "SettingsViewImagePreview")
                    checked: App.imagePreviewContent
                    onToggled: App.imagePreviewContent = checked
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Label {
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: App.uiText(App.language, "SettingsViewKindPreviewHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }

            SettingsGroup {
                key: "view.markdown-tables"
                title: App.uiText(App.language, "SettingsViewMdTables")
                Layout.fillWidth: true

                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: App.uiText(App.language, "SettingsViewMdTablesHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }

                ButtonGroup { id: mdTablesGroup }

                Repeater {
                    model: [
                        { label: App.uiText(App.language, "MdTablesSlim"), full: false },
                        { label: App.uiText(App.language, "MdTablesFull"), full: true }
                    ]
                    delegate: RadioButton {
                        required property var modelData
                        text: modelData.label
                        checked: App.markdownTablesFull === modelData.full
                        ButtonGroup.group: mdTablesGroup
                        onToggled: if (checked) App.setMarkdownTablesFull(modelData.full)
                        contentItem: Text {
                            text: parent.text; color: App.themeTextPrimary
                            leftPadding: parent.indicator.width + 6
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            SettingsGroup {
                key: "view.markdown-diagrams"
                title: App.uiText(App.language, "SettingsViewMdDiagrams")
                Layout.fillWidth: true

                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: App.uiText(App.language, "SettingsViewMdDiagramsHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }

                ButtonGroup { id: mdDiagramsGroup }

                Repeater {
                    model: [
                        { label: App.uiText(App.language, "MdDiagramsClean"), curved: false },
                        { label: App.uiText(App.language, "MdDiagramsNatural"), curved: true }
                    ]
                    delegate: RadioButton {
                        required property var modelData
                        text: modelData.label
                        checked: App.markdownDiagramsCurved === modelData.curved
                        ButtonGroup.group: mdDiagramsGroup
                        onToggled: if (checked) App.setMarkdownDiagramsCurved(modelData.curved)
                        contentItem: Text {
                            text: parent.text; color: App.themeTextPrimary
                            leftPadding: parent.indicator.width + 6
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            SettingsGroup {
                key: "view.extract-style"
                title: App.uiText(App.language, "SettingsViewExtractStyle")
                Layout.fillWidth: true

                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: App.uiText(App.language, "SettingsViewExtractStyleHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }

                ButtonGroup { id: extractStyleGroup }

                Repeater {
                    model: [
                        { label: App.uiText(App.language, "ExtractStyleFrame"),   value: "frame" },
                        { label: App.uiText(App.language, "ExtractStyleOverlay"), value: "overlay" }
                    ]
                    delegate: RadioButton {
                        required property var modelData
                        text: modelData.label
                        checked: App.extractSelectStyle === modelData.value
                        ButtonGroup.group: extractStyleGroup
                        onToggled: if (checked) App.setExtractSelectStyle(modelData.value)
                        contentItem: Text {
                            text: parent.text; color: App.themeTextPrimary
                            leftPadding: parent.indicator.width + 6
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            SettingsGroup {
                key: "view.extract-layout"
                title: App.uiText(App.language, "SettingsViewExtractLayout")
                Layout.fillWidth: true

                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: App.uiText(App.language, "SettingsViewExtractLayoutHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                }

                ButtonGroup { id: extractLayoutGroup }

                Repeater {
                    model: [
                        { label: App.uiText(App.language, "ExtractLayoutWorkbench"), value: "workbench" },
                        { label: App.uiText(App.language, "ExtractLayoutCompact"),   value: "compact" }
                    ]
                    delegate: RadioButton {
                        required property var modelData
                        text: modelData.label
                        checked: App.extractLayout === modelData.value
                        ButtonGroup.group: extractLayoutGroup
                        onToggled: if (checked) App.setExtractLayout(modelData.value)
                        contentItem: Text {
                            text: parent.text; color: App.themeTextPrimary
                            leftPadding: parent.indicator.width + 6
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                textFormat: Text.RichText
                color: App.themeTextMuted
                font.pixelSize: 11
                text: App.uiText(App.language, "SettingsViewZoomHint")
            }

            Item { Layout.fillHeight: true }
        }
    }

    SmoothWheelArea { flickable: viewScroll.contentItem; backdrop: App.themeBackground }
}
