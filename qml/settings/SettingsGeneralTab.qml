import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import MediaGallery 1.0
import "../common"

// Allgemein: Sprache + Video-Wiedergabe + Render-Backend
Item {
    id: root

    //  Zwischenüberschrift INNERHALB einer gebündelten Gruppe - dieselbe Form
    //  wie in `SettingsViewTab`.
    component GenSubHead: ColumnLayout {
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

    // Signal nach oben: Backend gespeichert -> Dialog schließen
    signal rhiSwitchSucceeded()

    readonly property var backendOptions: {
        const p = Qt.platform.os
        if (p === "windows") return ["d3d11", "vulkan", "opengl", "software"]
        if (p === "osx")     return ["metal",  "opengl", "software"]
        return                        ["vulkan", "opengl", "software"]
    }

    function backendLabel(b) {
        switch (b) {
            case "vulkan":   return "Vulkan"
            case "d3d11":    return "Direct3D 11"
            case "metal":    return "Metal"
            case "opengl":   return "OpenGL"
            case "software": return App.uiText(App.language, "SettingsGenBackendSoftware")
            default:         return b !== "" ? b : "OpenGL"
        }
    }

    ScrollView {
        id: genScroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: root.width
            spacing: 16

            SettingsGroup {
                key: "general.menu-language"
                title: App.uiText(App.language, "MenuLanguage")
                Layout.fillWidth: true

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    Label {
                        text: App.uiText(App.language, "SettingsLanguageLabel")
                        color: App.themeTextPrimary
                    }
                    ComboBox {
                        id: langBox
                        Layout.preferredWidth: 180
                        model: ["Deutsch", "English"]
                        currentIndex: App.language === "en" ? 1 : 0
                        onActivated: App.setLanguage(currentIndex === 1 ? "en" : "de")
                    }
                    Item { Layout.fillWidth: true }
                }
            }

            SettingsGroup {
                key: "general.menu-video-playback"
                title: App.uiText(App.language, "MenuVideoPlayback")
                Layout.fillWidth: true

                RadioButton {
                    text: App.uiText(App.language, "SettingsGenVideoInternal")
                    checked: App.videoPlayback === "native"
                    onToggled: if (checked) App.setVideoPlayback("native")
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                RadioButton {
                    text: App.uiText(App.language, "SettingsGenVideoExternal")
                    checked: App.videoPlayback === "external"
                    onToggled: if (checked) App.setVideoPlayback("external")
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            SettingsGroup {
                key: "general.fullscreen-anim"
                title: App.uiText(App.language, "SettingsGenFullscreenAnim")
                Layout.fillWidth: true

                RadioButton {
                    text: App.uiText(App.language, "SettingsGenAnimSlide")
                    checked: App.pageTransition === "slide"
                    onToggled: if (checked) App.setPageTransition("slide")
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                RadioButton {
                    text: App.uiText(App.language, "SettingsGenAnimFade")
                    checked: App.pageTransition === "fade"
                    onToggled: if (checked) App.setPageTransition("fade")
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            SettingsGroup {
                key: "general.audio-player"
                title: App.uiText(App.language, "SettingsGenAudioPlayer")
                Layout.fillWidth: true

                RadioButton {
                    text: App.uiText(App.language, "SettingsGenAudioAccentTheme")
                    checked: !App.audioAccentApple
                    onToggled: if (checked) App.setAudioAccentApple(false)
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                RadioButton {
                    text: App.uiText(App.language, "SettingsGenAudioAccentApple")
                    checked: App.audioAccentApple
                    onToggled: if (checked) App.setAudioAccentApple(true)
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            // Mono-Play und Spulschritt in EINER Gruppe: beides betrifft dieselbe Sache - wie sich Ton und Video beim
            // Abspielen verhalten. Die früheren Gruppentitel leben als Zwischenüberschriften weiter.
            SettingsGroup {
                key: "general.playback"
                title: App.uiText(App.language, "SettingsGenMonoPlay")
                Layout.fillWidth: true

                CheckBox {
                    checked: App.monoPlay
                    onToggled: App.setMonoPlay(checked)
                    text: App.uiText(App.language, "SettingsGenMonoPlayLabel")
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Label {
                    text: App.uiText(App.language, "SettingsGenMonoPlayHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                GenSubHead { text: App.uiText(App.language, "SettingsGenSeekStep") }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Label {
                        text: App.uiText(App.language, "SettingsGenSeekStepLabel")
                        color: App.themeTextPrimary
                    }
                    SpinBox {
                        id: seekStepSpin
                        from: 1; to: 600; stepSize: 5
                        value: App.videoSeekStep
                        editable: true
                        textFromValue: function(v) { return v + " s" }
                        valueFromText: function(t) { return parseInt(t) }
                        onValueModified: App.setVideoSeekStep(value)
                    }
                    Item { Layout.fillWidth: true }
                }
                Label {
                    text: App.uiText(App.language, "SettingsGenSeekStepHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                GenSubHead { text: App.uiText(App.language, "SettingsGenAutoPlay") }

                CheckBox {
                    checked: App.autoPlay
                    onToggled: App.setAutoPlay(checked)
                    text: App.uiText(App.language, "SettingsGenAutoPlayLabel")
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Label {
                    text: App.uiText(App.language, "SettingsGenAutoPlayHint")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // Ziehen auf einen Ordner: verschieben oder kopieren
            SettingsGroup {
                key: "general.drop-move"
                title: App.uiText(App.language, "SettingsDropMoveLabel")
                Layout.fillWidth: true

                CheckBox {
                    checked: App.fileDropMove
                    onToggled: App.fileDropMove = checked
                    text: App.uiText(App.language, "SettingsDropMoveLabel")
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                Label {
                    text: App.uiText(App.language, "SettingsDropMoveDesc")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // Rechtschreibung ist PRÜFUNG, nicht Korrektur: markiert wird, ersetzt wird nur auf ausdrückliche Wahl im
            // Kontextmenü.
            SettingsGroup {
                key: "general.spell"
                title: App.uiText(App.language, "SettingsGenSpell")
                Layout.fillWidth: true

                CheckBox {
                    id: spellSwitch
                    checked: App.spellCheck
                    enabled: App.spellLanguages().length > 0
                    text: App.uiText(App.language, "SettingsGenSpellLabel")
                    onToggled: App.setSpellCheck(checked)
                    contentItem: Text {
                        text: parent.text; color: App.themeTextPrimary
                        opacity: parent.enabled ? 1 : 0.5
                        leftPadding: parent.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    visible: App.spellLanguages().length > 0
                    Label {
                        text: App.uiText(App.language, "SettingsGenSpellLang")
                        color: App.themeTextPrimary
                    }
                    ComboBox {
                        id: spellLangBox
                        model: App.spellLanguages()
                        enabled: App.spellCheck
                        Component.onCompleted: {
                            const i = model.indexOf(App.spellLanguage)
                            currentIndex = i >= 0 ? i : 0
                        }
                        onActivated: App.setSpellLanguage(currentText)
                    }
                    Item { Layout.fillWidth: true }
                }
                Label {
                    //  Ohne Wörterbuch ist der Schalter wirkungslos - dann steht
                    //  hier, warum (dasselbe Muster wie bei fehlendem ZLIB).
                    text: App.spellLanguages().length > 0
                          ? App.uiText(App.language, "SettingsGenSpellHint")
                          : App.uiText(App.language, "SettingsGenSpellNone")
                    color: App.themeTextMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // Steht im ALLGEMEINEN Reiter, weil die Regel für JEDE Suche der App gilt, nicht nur für den Editor. Der
            // Abschnitt erklärt nur, er schaltet nichts - einen Regex-Schalter gibt es bewusst nicht.
            SettingsGroup {
                key: "general.search-regex"
                title: App.uiText(App.language, "SettingsSearchGroup")
                Layout.fillWidth: true

                PatternTable {
                    Layout.topMargin: 4
                    quelle: App.uiText(App.language, "SettingsSearchTable")
                }
                PatternTable {
                    Layout.topMargin: 6
                    quelle: App.uiText(App.language, "SettingsSearchExamples")
                    textFarbe: App.themeTextMuted
                }

                //  Dieselbe Tabelle, anderer Inhalt: wie die Ablage eines
                //  Ordners aufgebaut ist. Sie erklaert nur - geschaltet wird
                //  hier nichts, das Format ist nicht waehlbar.
                Label {
                    Layout.fillWidth: true
                    Layout.topMargin: 14
                    text: App.uiText(App.language, "SettingsStorageGroup")
                    color: App.themeTextPrimary
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    text: App.uiText(App.language, "SettingsStorageIntro")
                    color: App.themeTextMuted
                    wrapMode: Text.WordWrap
                }
                PatternTable {
                    Layout.topMargin: 4
                    quelle: App.uiText(App.language, "SettingsStorageTable")
                }
                PatternTable {
                    Layout.topMargin: 6
                    quelle: App.uiText(App.language, "SettingsStorageEffect")
                    textFarbe: App.themeTextMuted
                }
            }

            SettingsGroup {
                key: "general.render-backend"
                title: App.uiText(App.language, "SettingsGenRenderBackend")
                Layout.fillWidth: true

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Label {
                            text: App.uiText(App.language, "SettingsGenBackendLabel")
                            color: App.themeTextPrimary
                        }

                        ComboBox {
                            id: rhiCombo
                            Layout.preferredWidth: 200
                            model: root.backendOptions.map(b => root.backendLabel(b))

                            Component.onCompleted: {
                                const active = Settings.rhiBackend.toLowerCase()
                                const idx = root.backendOptions.indexOf(active)
                                currentIndex = (idx >= 0) ? idx : 0
                            }
                        }

                        Button {
                            text: App.uiText(App.language, "SettingsGenSaveClose")
                            enabled: root.backendOptions[rhiCombo.currentIndex]
                                     !== Settings.rhiBackend.toLowerCase()

                            onClicked: {
                                const chosen = root.backendOptions[rhiCombo.currentIndex]
                                App.trySetRhiBackend(chosen)
                                root.rhiSwitchSucceeded()
                            }
                        }

                        Item { Layout.fillWidth: true }
                    }

                    Label {
                        text: App.uiText(App.language, "SettingsGenActiveBackend")
                              .arg(root.backendLabel(Settings.rhiBackend))
                        color: App.themeTextMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }

                    // Ein Rückfall sagt, welches Backend ausfiel; eine eigene Wahl von Software nur, was sie kostet.
                    Label {
                        visible: Settings.rhiFallbackFrom !== "" || Settings.rhiBackend === "software"
                        text: Settings.rhiFallbackFrom !== ""
                              ? App.uiText(App.language, "SettingsGenSoftwareWarning")
                                    .arg(root.backendLabel(Settings.rhiFallbackFrom))
                                    .arg(root.backendLabel(Settings.rhiBackend))
                              : App.uiText(App.language, "SettingsGenSoftwareHint")
                        color: Settings.rhiFallbackFrom !== "" ? "#e8a000" : App.themeTextMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }

            SettingsGroup {
                key: "general.frame-rate"
                title: App.uiText(App.language, "SettingsGenFrameRate")
                Layout.fillWidth: true

                ColumnLayout {
                    id: rateCol
                    Layout.fillWidth: true
                    spacing: 6
                    readonly property var stops: App.frameRateStops
                    //  Ein gemerkter Wert ueber dem Schirm (anderer Monitor) steht auf der hoechsten Stufe.
                    readonly property int idx: {
                        const v = App.frameRate > 0 ? App.frameRateEffective : App.frameRateScreen
                        const i = stops.indexOf(v)
                        return i >= 0 ? i : stops.length - 1
                    }
                    function label(hz) {
                        return hz + " Hz" + (hz === App.frameRateScreen ? " " + App.uiText(App.language, "SettingsGenFrameRateMax") : "")
                    }

                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: App.uiText(App.language, "SettingsGenFrameRateHint")
                        color: App.themeTextMuted
                        font.pixelSize: 11
                    }

                    Switch {
                        id: rateAuto
                        text: App.uiText(App.language, "SettingsGenFrameRateAuto").arg(App.frameRateScreen)
                        checked: App.frameRate === 0
                        onToggled: App.setFrameRate(checked ? 0 : rateCol.stops[rateSlider.value])
                        contentItem: Text {
                            text: parent.text; color: App.themeTextPrimary
                            leftPadding: parent.indicator.width + 6
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Slider {
                            id: rateSlider
                            objectName: "frameRateSlider"
                            Layout.fillWidth: true
                            enabled: !rateAuto.checked
                            from: 0; to: Math.max(1, rateCol.stops.length - 1); stepSize: 1
                            snapMode: Slider.SnapAlways
                            value: rateCol.idx
                            onMoved: App.setFrameRate(rateCol.stops[Math.round(value)])
                        }
                        Label {
                            text: rateCol.label(rateCol.stops[Math.round(rateSlider.value)] ?? App.frameRateEffective)
                            color: App.themeTextPrimary
                            Layout.preferredWidth: 90
                        }
                    }

                    //  Stufen unter den Rastpunkten des Reglers, nicht gleichmaessig ueber die Breite.
                    Item {
                        Layout.fillWidth: true
                        Layout.rightMargin: 102
                        implicitHeight: 14
                        Repeater {
                            model: rateCol.stops
                            delegate: Text {
                                required property int index
                                required property int modelData
                                text: modelData
                                color: App.themeTextMuted
                                font.pixelSize: 10
                                x: rateSlider.leftPadding + rateSlider.availableWidth * index
                                   / Math.max(1, rateCol.stops.length - 1) - width / 2
                            }
                        }
                    }

                    Label {
                        text: App.frameRateApplies
                              ? App.uiText(App.language, "SettingsGenFrameRateNow").arg(App.frameRateEffective)
                              : App.uiText(App.language, "SettingsGenFrameRateGpu")
                        color: App.themeTextMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }

            //  Die Schreibweise zum Nachsehen - eine Formel tippt man selten
            //  genug, um sie nicht auswendig zu koennen.
            SettingsGroup {
                key: "general.formulas"
                title: App.uiText(App.language, "SettingsGenFormulas")
                Layout.fillWidth: true

                //  Beispiele statt einer Beschreibung: die kleine Tabelle, und
                //  darunter je Formel ihr Ergebnis AUF DIESER Tabelle.
                FormulaHelp {
                    demo:   App.uiText(App.language, "SettingsGenFormulaDemo")
                    zeilen: App.uiText(App.language, "SettingsGenFormulaSyntax")
                }
            }

            SettingsGroup {
                key: "general.shortcuts"
                title: App.uiText(App.language, "SettingsGenShortcuts")
                Layout.fillWidth: true

                //  Kein zusätzliches `width:` - die Breite kommt allein von der
                //  ColumnLayout (Layout.fillWidth); eine eigene Bindung würde mit
                //  ihr um dieselbe Eigenschaft konkurrieren.
                SettingsShortcutsView {
                    Layout.fillWidth: true
                }
            }

            Item { Layout.fillHeight: true }
        }
    }

    //  Weiches, schnelles Mausrad-Scrollen (Galerie-Muster) statt der festen
    //  60 px je Rastung von `Flickable`.
    SmoothWheelArea { flickable: genScroll.contentItem; backdrop: App.themeBackground }
}
