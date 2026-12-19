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
    function glideBy(delta) { motion.glideTo((motion.running ? motion.to : motion.pos()) + delta) }
    //  Touchpad: kurz genug fuer den Finger, lang genug fuer die Luecken zwischen seinen Ereignissen (7-35 ms). Ohne
    //  Gleiten stand ein Drittel der Bilder still.
    function pan(delta) { motion.glideTo((motion.running ? motion.to : motion.pos()) + delta, 60) }

    function glideTo(ziel, dauer = 180) {
        const von = motion.pos()
        const tempo = motion.running ? motion._tempo() : 0
        motion.to = motion.clamp(ziel)
        const weg = motion.to - von
        if (weg === 0) { motion.stop(); return }
        motion._von = von
        motion._zeit = 0
        motion._dichte = App.windowRatio(motion.flickable)
        //  Aus der Ruhe und bei Umkehr OutCubic (Anfangstempo 3 * Weg / Dauer), sonst im laufenden Tempo weiter.
        motion._start = tempo * weg > 0 ? tempo : 3 * weg / dauer
        //  Schneller als OutCubic liefe ueber das Ziel hinaus: dann kuerzer statt weiter.
        motion._dauer = Math.min(dauer, 3 * weg / motion._start)
        if (takt.running) return
        motion._letzte = motion._uhr = 0
        takt.start()
    }

    //  Das Layout hat den Inhalt unter der Sicht verschoben: Bahn und Ziel wandern mit.
    function shift(um, zielMit) {
        motion.setPos(motion.pos() + um)
        if (!motion.running) return
        motion._von += um
        if (zielMit) motion.to += um
        else motion.glideTo(motion.to)
    }

    function stop() { takt.stop() }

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
    function _schritt(dt) {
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
