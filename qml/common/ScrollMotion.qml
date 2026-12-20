import QtQuick
import MediaGallery 1.0

// Gleitbewegung einer Rollachse. Ein Takt laeuft ueber alle Rastungen durch; eine neue setzt nur das Ziel um und behaelt
// das Tempo. `FrameAnimation` taugt dafuer nicht: ihre `frameTime` ist die Wanduhr, nicht die Zeit der Bilduhr.
QtObject {
    id: motion

    //  Flickable oder ein eigenes Item mit `contentY`/`contentHeight` (DOCX-Flaeche).
    property Item flickable: null
    property bool horizontal: false
    readonly property real viewSize: !flickable ? 0 : horizontal ? flickable.width : flickable.height
    readonly property bool running: takt.running
    property real to: 0

    //  Gleichmaessiges Rollen (Randrollen beim Ziehen) in px/s, 0 = aus. Ein Gleiten geht vor, danach laeuft es weiter.
    property real speed: 0
    signal driven()
    onSpeedChanged: {
        if (motion.speed !== 0) motion._anlaufen()
        else if (!motion._gleitet) takt.stop()
    }

    //  Origin-bewusst: Listen verschieben ihren Anfang, wenn Zeilen dazukommen oder gehen.
    function minPos() { return (motion.horizontal ? motion.flickable.originX : motion.flickable.originY) ?? 0 }
    function maxPos() {
        const inhalt = motion.horizontal ? motion.flickable.contentWidth : motion.flickable.contentHeight
        return motion.minPos() + Math.max(0, inhalt - motion.viewSize)
    }
    //  Auf ganze Geraetepixel: OpenGL/Vulkan mischen Text an gebrochener Lage in jedem Bild neu, er flimmerte.
    function _raster(v) {
        if (v === motion.minPos() || v === motion.maxPos()) return v
        return motion.clamp(Math.round(v * motion._dichte) / motion._dichte)
    }
    function clamp(v) { return Math.max(motion.minPos(), Math.min(v, motion.maxPos())) }
    function pos() { return motion.horizontal ? motion.flickable.contentX : motion.flickable.contentY }
    function setPos(v) {
        if (motion.horizontal) motion.flickable.contentX = v
        else motion.flickable.contentY = v
    }

    //  Vom laufenden Ziel aus, damit sich schnelle Rastungen addieren statt sich zu verwerfen.
    function glideBy(delta, jetzt = Date.now()) {
        const dauer = motion._rastDauer(delta * motion._rastung > 0 ? jetzt - motion._rastZeit : Infinity)
        motion._rastung = delta
        motion._rastZeit = jetzt
        motion.glideTo((motion.running ? motion.to : motion.pos()) + delta, dauer)
    }
    //  Langsam gedreht kommt die naechste Rastung erst nach dem Ende der 180 ms: die Flaeche stand bei 300 ms Abstand die
    //  halbe Zeit. Das Gleiten reicht deshalb bis ueber die erwartete naechste; ab 400 ms laeuft das wieder aus, einzelne
    //  Rastungen bleiben kurz.
    function _rastDauer(abstand) {
        if (!(abstand < 650)) return 180
        const lang = Math.max(180, Math.min(480, 1.5 * abstand))
        return abstand <= 400 ? lang : lang - (lang - 180) * (abstand - 400) / 250
    }
    property real _rastung: 0
    property real _rastZeit: 0
    //  Touchpad: kurz genug fuer den Finger, lang genug fuer die Luecken zwischen seinen Ereignissen (7-35 ms). Ohne
    //  Gleiten stand ein Drittel der Bilder still.
    function pan(delta) { motion.glideTo((motion.running ? motion.to : motion.pos()) + delta, 60) }

    function glideTo(ziel, dauer = 180) {
        const von = motion.pos()
        const tempo = motion._gleitet ? motion._tempo() : 0
        motion.to = motion.clamp(ziel)
        const weg = motion.to - von
        if (weg === 0) { motion.stop(); return }
        motion._von = von
        motion._zeit = 0
        //  Aus der Ruhe und bei Umkehr OutCubic (Anfangstempo 3 * Weg / Dauer), sonst im laufenden Tempo weiter.
        motion._start = tempo * weg > 0 ? tempo : 3 * weg / dauer
        //  Schneller als OutCubic liefe ueber das Ziel hinaus: dann kuerzer statt weiter.
        motion._dauer = Math.min(dauer, 3 * weg / motion._start)
        motion._gleitet = true
        motion._anlaufen()
    }
    function _anlaufen() {
        if (takt.running) return
        motion._letzte = motion._uhr = 0
        motion._dichte = App.windowRatio(motion.flickable)
        takt.start()
    }

    //  Das Layout hat den Inhalt unter der Sicht verschoben: Bahn und Ziel wandern mit.
    function shift(um, zielMit) {
        motion.setPos(motion.pos() + um)
        if (!motion._gleitet) return
        motion._von += um
        if (zielMit) motion.to += um
        else motion.glideTo(motion.to)
    }

    function stop() {
        motion._gleitet = false
        if (motion.speed === 0) takt.stop()
    }

    property bool _gleitet: false
    property real _dichte: 1
    property real _von: 0
    property real _start: 0
    property real _dauer: 180
    property real _zeit: 0
    property real _uhr: 0
    property real _letzte: 0

    function _tempo() {
        const s = Math.min(1, motion._zeit / motion._dauer)
        return motion._start * (1 - 4 * s + 3 * s * s) + (motion.to - motion._von) / motion._dauer * 6 * (s - s * s)
    }
    //  `to` fuehrt die ungerundete Lage, sonst verschluckte das Runden langsame Schritte. Nach einem Haenger hoechstens
    //  50 ms auf einmal, kein Sprung.
    function _treiben(dt) {
        const ab = Math.abs(motion.pos() - motion.to) < 1 ? motion.to : motion.pos()
        motion.to = motion.clamp(ab + motion.speed * Math.min(50, dt) / 1000)
        motion.setPos(motion._raster(motion.to))
        motion.driven()
    }
    function _schritt(dt) {
        if (!motion._gleitet) { motion._treiben(dt); return }
        motion._zeit += dt
        const s = Math.min(1, motion._zeit / motion._dauer)
        if (s >= 1) motion.stop()
        motion.setPos(motion._raster(s >= 1 ? motion.to
                                            : motion._von + motion._start * motion._dauer * s * (1 - s) * (1 - s)
                                              + (motion.to - motion._von) * s * s * (3 - 2 * s)))
    }

    property NumberAnimation _takt: NumberAnimation {
        id: takt
        target: motion
        property: "_uhr"
        from: 0; to: 3600000
        duration: 3600000
    }
    on_UhrChanged: {
        const dt = motion._uhr - motion._letzte
        motion._letzte = motion._uhr
        if (dt > 0 && takt.running) motion._schritt(dt)
    }
}
