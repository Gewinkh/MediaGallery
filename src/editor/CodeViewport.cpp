#include "editor/CodeViewport.h"

#include "editor/SteppedLayout.h"
#include "core/LayoutMotion.h"
#include "core/MemoryUtils.h"

#include <QAbstractTextDocumentLayout>
#include <QGuiApplication>
#include <QGlyphRun>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QQuickTextDocument>
#include <QRawFont>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGRectangleNode>
#include <QSGTransformNode>
#include <QStyleHints>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QVarLengthArray>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace mg::editor {

namespace {

//  Vorlauf ober- und unterhalb als Anteil der Sichthoehe: 0,25 hielt 52-55 Bilder/s bei 10 MB Bildern, 1 kostete das Doppelte.
constexpr qreal kVorlauf = 0.25;

//  Ein gerastertes Stueck eines Blocks und alles, woraus es entstand; weicht eines davon ab, wird neu gerastert.
struct Teil {
    QSGImageNode* knoten = nullptr;
    int revision = -1;
    QList<QTextLayout::FormatRange> formate;
    QString preedit;
    int preeditPos = -1;
    int zeilen = 0;
    qreal hoehe = 0;
    int selVon = -1, selBis = -1;
    int erste = 0, anzahl = -1;
    qreal x0 = 0, x1 = 0;
    QPointF rest;                       // Bruchteil eines Geraetepixels, um den der Text im Bild versetzt liegt
    int stand = -1;
    qint64 bytes = 0;
    bool gesehen = false;
    bool roh = false;                   // im Zug ohne Grund gerastert, nicht pixelgleich: in Ruhe neu
    QList<qreal> lage;
};

inline uint byteMul(uint x, uint a) {
    quint64 t = ((quint64(x) | (quint64(x) << 24)) & 0x00ff00ff00ff00ffULL) * a;
    t = (t + ((t >> 8) & 0x00ff00ff00ff00ffULL) + 0x0080008000800080ULL) >> 8;
    t &= 0x00ff00ff00ff00ffULL;
    return uint(t) | uint(t >> 24);
}

//  Glyphen fuer das Rastern im Zug: Qts drawGlyphRun mischt jedes Pixel einzeln (alphaPenBlt, 15 % eines Zugs). Hier
//  liegen Qts eigene Masken je Glyphe und Teilstelle bereit und werden wie bei Qt auf durchsichtigen Grund gemischt.
class GlyphMasken {
public:
    //  false: diese Schrift oder Glyphe zeichnet Qt (Probe ungleich, etwa LCD-Glyphen oder ein anderer Rasterer).
    bool zeichne(QImage& img, QPointF ursprung, const QGlyphRun& run, const QColor& farbe) {
        const QList<quint32> gi = run.glyphIndexes();
        if (gi.isEmpty()) return true;
        const qreal dpr = img.devicePixelRatio();
        if (dpr != m_dpr || m_masken.size() > 8192) {
            m_masken.clear();
            if (dpr != m_dpr) m_schriften.clear();
            m_dpr = dpr;
        }
        const QRawFont f = run.rawFont();
        int nr = -1;
        for (qsizetype i = 0; i < m_schriften.size() && nr < 0; ++i)
            if (m_schriften[i].f == f) nr = int(i);
        if (nr < 0) {
            nr = int(m_schriften.size());
            m_schriften.append({f, Probe::offen});
        }
        //  Geprueft wird an der ersten Glyphe mit Tinte; ein Lauf aus Leerzeichen zeichnet ohnehin nichts.
        for (qsizetype k = 0; k < gi.size() && m_schriften[nr].probe == Probe::offen; ++k)
            if (maske(nr, gi[k], 0).w > 0) m_schriften[nr].probe = probe(nr, gi[k]) ? Probe::gut : Probe::qt;
        if (m_schriften[nr].probe == Probe::qt) return false;
        return mische(img, ursprung, nr, gi, run.positions(), qPremultiply(farbe.rgba()));
    }
    int glyphen = 0;

private:
    struct Maske {
        int dx = 0, dy = 0, w = 0, h = 0;
        bool ganz = true;               // Tinte reicht nicht an den Rand der Probe
        std::vector<uchar> a;
    };
    enum class Probe { offen, gut, qt };
    struct Schrift {
        QRawFont f;
        Probe probe = Probe::offen;
    };
    QList<Schrift> m_schriften;
    std::unordered_map<quint64, Maske> m_masken;   // Knoten bleiben beim Wachsen, Zeiger darauf gelten
    QHash<uint, std::array<uint, 256>> m_farben;
    qreal m_dpr = 0;

    int rand(int nr) const { return qCeil(m_schriften[nr].f.pixelSize() * m_dpr * 1.5) + 8; }

    //  Wie Qts Rasterer: Lage auf 1/64 abgeschnitten, waagrecht fuenf Teilstellen ((Bruchteil + 1) / 16, Teil 4 ist eine
    //  eigene Maske), senkrecht gerundet.
    const Maske& maske(int nr, quint32 glyphe, int teil) {
        const quint64 key = (quint64(nr) << 40) | (quint64(teil) << 32) | glyphe;
        if (auto it = m_masken.find(key); it != m_masken.end()) return it->second;
        baue(nr, glyphe);
        return m_masken.find(key)->second;
    }

    //  Alle fuenf Teilstellen einer Glyphe in einem Streifen mit einem Painter: einzeln kostete der Aufbau im ersten
    //  Zug mehr, als das Mischen sparte.
    void baue(int nr, quint32 glyphe) {
        const QRectF box = m_schriften[nr].f.boundingRect(glyphe);
        const int ox = 4 - qFloor(box.left() * m_dpr), oy = 4 - qFloor(box.top() * m_dpr);
        const int bw = qCeil(box.width() * m_dpr) + 10, bh = qCeil(box.height() * m_dpr) + 9;
        QImage img(5 * bw, bh, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        img.setDevicePixelRatio(m_dpr);
        {
            QPainter p(&img);
            p.setPen(Qt::white);
            QGlyphRun g;
            g.setRawFont(m_schriften[nr].f);
            g.setGlyphIndexes({glyphe, glyphe, glyphe, glyphe, glyphe});
            QList<QPointF> lage;
            for (int t = 0; t < 5; ++t) lage << QPointF((t * bw + ox + (t ? 16 * t - 1 : 0) / 64.0) / m_dpr, oy / m_dpr);
            g.setPositions(lage);
            p.drawGlyphRun(QPointF(), g);
        }
        for (int t = 0; t < 5; ++t) {
            int x0 = bw, y0 = bh, x1 = -1, y1 = -1;
            for (int y = 0; y < bh; ++y) {
                const QRgb* z = reinterpret_cast<const QRgb*>(img.constScanLine(y)) + t * bw;
                for (int x = 0; x < bw; ++x)
                    if (qAlpha(z[x])) x0 = qMin(x0, x), x1 = qMax(x1, x), y0 = qMin(y0, y), y1 = qMax(y1, y);
            }
            Maske m;
            if (x1 >= 0) {
                //  Tinte am Zellrand: die Glyphe ragt ueber ihre Box, also koennte sie in die Nachbarzelle reichen.
                m.ganz = x0 > 0 && y0 > 0 && x1 < bw - 1 && y1 < bh - 1;
                m.dx = x0 - ox, m.dy = y0 - oy, m.w = x1 - x0 + 1, m.h = y1 - y0 + 1;
                m.a.resize(size_t(m.w) * m.h);
                for (int y = 0; y < m.h; ++y) {
                    const QRgb* z = reinterpret_cast<const QRgb*>(img.constScanLine(y0 + y)) + t * bw;
                    for (int x = 0; x < m.w; ++x) m.a[size_t(y) * m.w + x] = uchar(qAlpha(z[x0 + x]));
                }
            }
            m_masken.emplace((quint64(nr) << 40) | (quint64(t) << 32) | glyphe, std::move(m));
        }
    }

    bool mische(QImage& img, QPointF ursprung, int nr, const QList<quint32>& gi, const QList<QPointF>& po, uint c) {
        struct Stueck { const Maske* m; int x, y; };
        QVarLengthArray<Stueck, 256> st;
        for (qsizetype k = 0; k < gi.size(); ++k) {
            const qreal xd = (ursprung.x() + po[k].x()) * m_dpr, yd = (ursprung.y() + po[k].y()) * m_dpr;
            const int X = int(std::floor(xd * 64));
            const Maske& m = maske(nr, gi[k], ((X & 63) + 1) >> 4);
            if (!m.ganz) return false;
            st.append({&m, (X >> 6) + m.dx, ((int(std::floor(yd * 64)) + 32) >> 6) + m.dy});
        }
        auto& lut = m_farben[c];
        if (lut[255] != c) {
            if (m_farben.size() > 64) {
                m_farben.clear();
                return mische(img, ursprung, nr, gi, po, c);
            }
            for (uint a = 0; a < 256; ++a) lut[a] = byteMul(c, a);
        }
        uchar* bits = img.bits();
        const qsizetype stride = img.bytesPerLine();
        const int bw = img.width(), bh = img.height();
        for (const Stueck& s : st) {
            const Maske& m = *s.m;
            const int mx0 = qMax(0, -s.x), my0 = qMax(0, -s.y);
            const int mx1 = qMin(m.w, bw - s.x), my1 = qMin(m.h, bh - s.y);
            for (int my = my0; my < my1; ++my) {
                uint* d = reinterpret_cast<uint*>(bits + (s.y + my) * stride) + s.x;
                const uchar* a = m.a.data() + size_t(my) * m.w;
                //  Qts blend_pixel; auf leerem Grund (fast ueberall) bleibt nur die Tafel.
                for (int mx = mx0; mx < mx1; ++mx) {
                    if (!a[mx]) continue;
                    const uint q = lut[a[mx]];
                    d[mx] = d[mx] ? q + byteMul(d[mx], 255 - qAlpha(q)) : q;
                }
            }
        }
        glyphen += int(gi.size());
        return true;
    }

    //  Einmal je Schrift: dieselbe Glyphe an allen Teilstellen und ueberlappend, mit Qt und selbst; ungleich -> Qt.
    bool probe(int nr, quint32 glyphe) {
        const int r = rand(nr);
        //  Halbe Tintenbreite: die Kopien ueberlappen, so wird auch auf schon bemalten Grund gemischt.
        const qreal schritt = qMax(1, maske(nr, glyphe, 0).w / 2) / m_dpr;
        const int n = 10;
        QImage a(2 * r + qCeil(n * schritt * m_dpr), 2 * r, QImage::Format_ARGB32_Premultiplied);
        a.setDevicePixelRatio(m_dpr);
        a.fill(Qt::transparent);
        QImage b = a.copy();
        const QColor farbe(200, 120, 40);
        QGlyphRun g;
        g.setRawFont(m_schriften[nr].f);
        g.setGlyphIndexes({glyphe});
        g.setPositions({QPointF(0, 0)});
        QPainter p(&a);
        p.setPen(farbe);
        const int vorher = glyphen;
        bool gleich = true;
        for (int i = 0; i < n && gleich; ++i) {
            const QPointF o(r / m_dpr + i * schritt + i * 7 / 64.0, r / m_dpr + i * 0.13);
            p.drawGlyphRun(o, g);
            gleich = mische(b, o, nr, {glyphe}, {QPointF(0, 0)}, qPremultiply(farbe.rgba()));
        }
        p.end();
        glyphen = vorher;
        return gleich && a == b;
    }
};

//  Transformknoten als Wurzel: neue Kinder eines schlichten Knotens zeichnete der Software-Renderer ohne die Lage.
class CodeZeichnung : public QSGTransformNode {
public:
    CodeZeichnung() { appendChildNode(bilder); }
    QSGTransformNode* bilder = new QSGTransformNode;
    QSGRectangleNode* cursor = nullptr;
    QSGRectangleNode* deckel = nullptr;
    QHash<const QTextLayout*, Teil> teile;
    int stand = -1;
    GlyphMasken masken;

    void weg(Teil& t) {
        if (!t.knoten) return;
        bilder->removeChildNode(t.knoten);
        delete t.knoten;
        t.knoten = nullptr;
    }
};

qreal textBreite(const QTextLayout* tl, int erste, int letzte) {
    qreal b = 0;
    for (int i = erste; i <= letzte; ++i) {
        const QTextLine z = tl->lineAt(i);
        b = qMax(b, z.x() + z.naturalTextWidth());
    }
    //  Rand fuer Ueberhang kursiver Zeichen und Akzente.
    return b > 0 ? b + 2 : 0;
}

//  Lage der gerasterten Zeilen: nach einer neuen Umbruchbreite gilt ein Bild weiter, solange sie gleich bleibt. Der
//  Versatz von cursorToX traegt die Ausrichtung (rechtslaeufige Zeilen ruecken mit der Breite).
QList<qreal> zeilenLage(const QTextLayout* tl, int erste, int letzte) {
    QList<qreal> l;
    l.reserve(6 * (letzte - erste + 1));
    for (int i = erste; i <= letzte; ++i) {
        const QTextLine z = tl->lineAt(i);
        l << z.textStart() << z.textLength() << z.y() << z.height() << z.naturalTextWidth() << z.cursorToX(z.textStart());
    }
    return l;
}

//  Wie Qts Software-Textknoten ueber drawGlyphRun: QTextLayout::draw rastert dieselben Glyphen bis 0,5 px versetzt.
QList<QRectF> zeichne(QPainter& p, const QTextLayout* tl, int erste, int letzte, QPointF ab, QPointF ecke, int selVon,
                      int selBis, const QColor& text, const QColor& selFarbe, const QColor& selText,
                      GlyphMasken* masken = nullptr) {
    QList<QRectF> markiert;
    const QPointF ursprung = ab + tl->position();
    const QList<QTextLayout::FormatRange> formate = tl->formats();
    //  Der Vorschlag der Eingabemethode steht im Layout, aber nicht in den Dokumentstellen der Auswahl.
    const int vorPos = tl->preeditAreaPosition();
    const int vorLaenge = tl->preeditAreaText().size();
    auto inLayout = [&](int pos) { return vorLaenge > 0 && pos >= vorPos ? pos + vorLaenge : pos; };
    if (selVon >= 0) {
        selVon = inLayout(selVon);
        selBis = inLayout(selBis);
    }
    QList<int> grenzen;
    for (int i = erste; i <= letzte; ++i) {
        const QTextLine z = tl->lineAt(i);
        const int a = z.textStart();
        const int e = a + z.textLength();
        if (selVon >= 0 && selVon < e && selBis > a) {
            const qreal x1 = z.cursorToX(qMax(selVon, a));
            const qreal x2 = z.cursorToX(qMin(selBis, e));
            //  Qt fuellt die Markierung wie den Cursor: auf ganze Einheiten der TextArea erweitert, ohne Kantenglaettung.
            const QRectF r(ursprung.x() + qMin(x1, x2), ursprung.y() + z.y(), qAbs(x2 - x1), z.height());
            markiert << QRectF(r.translated(ecke).toAlignedRect()).translated(-ecke);
            p.fillRect(markiert.last(), selFarbe);
        }
        grenzen = {a, e};
        for (const auto& f : formate)
            for (int g : {f.start, f.start + f.length})
                if (g > a && g < e) grenzen << g;
        for (int g : {selVon, selBis})
            if (g > a && g < e) grenzen << g;
        std::sort(grenzen.begin(), grenzen.end());
        grenzen.erase(std::unique(grenzen.begin(), grenzen.end()), grenzen.end());
        for (qsizetype k = 0; k + 1 < grenzen.size(); ++k) {
            const int s0 = grenzen[k];
            QColor farbe = text;
            for (const auto& f : formate)
                if (s0 >= f.start && s0 < f.start + f.length && f.format.hasProperty(QTextFormat::ForegroundBrush))
                    farbe = f.format.foreground().color();
            if (selVon >= 0 && s0 >= selVon && s0 < selBis && selText.isValid()) farbe = selText;
            p.setPen(farbe);
            QList<QGlyphRun> laeufe = z.glyphRuns(s0, grenzen[k + 1] - s0);
            //  Linien zieht wie bei Qt allein das Format: ein Lauf vor dem Eingabevorschlag trug dessen Unterstreichung mit.
            for (QGlyphRun& run : laeufe) {
                run.setUnderline(false);
                run.setOverline(false);
                run.setStrikeOut(false);
                if (!masken || !masken->zeichne(*static_cast<QImage*>(p.device()), ursprung, run, farbe))
                    p.drawGlyphRun(ursprung, run);
            }
            const QTextLayout::FormatRange* unter = nullptr;
            for (const auto& f : formate)
                if (s0 >= f.start && s0 < f.start + f.length && f.format.fontUnderline()) unter = &f;
            if (unter && !laeufe.isEmpty()) {
                const QRawFont schrift = laeufe.first().rawFont();
                const qreal xa = z.cursorToX(s0);
                const qreal xb = z.cursorToX(grenzen[k + 1]);
                const QColor linie = unter->format.underlineColor().isValid() ? unter->format.underlineColor() : farbe;
                const QRectF r(ursprung.x() + qMin(xa, xb), ursprung.y() + z.y() + z.ascent() + schrift.underlinePosition(),
                               qAbs(xb - xa), qMax<qreal>(1, schrift.lineThickness()));
                //  Waagrecht auf ganze Einheiten erweitert wie Qts Linien, senkrecht unveraendert (sonst zwei Pixel dick).
                const qreal links = qFloor(r.left() + ecke.x()) - ecke.x();
                p.fillRect(QRectF(links, r.top(), qCeil(r.right() + ecke.x()) - ecke.x() - links, r.height()), linie);
            }
        }
    }
    return markiert;
}

//  Qt mischt Glyphenkanten nur auf deckendem Grund mit Gammakorrektur (auf durchsichtigem bis 18/255 heller). Darum
//  wird auf dem echten Hintergrund gerastert und danach je Pixel das durchsichtigste Bild gesucht, das ueber diesem
//  Grund dieselbe Farbe ergibt: dort pixelgleich, darunterliegende Zeilenmarke und Fuehrungslinien bleiben sichtbar.
void entmische(QImage& img, QRgb grund, const QList<QRect>& deckend) {
    const int g[3] = {qRed(grund), qGreen(grund), qBlue(grund)};
    uchar alpha[3][256];
    uchar abzug[3][256];  // Anteil des Grunds bei Deckkraft a, je Kanal
    for (int c = 0; c < 3; ++c)
        for (int v = 0; v < 256; ++v) {
            alpha[c][v] = uchar(v < g[c]   ? (255 * (g[c] - v) + g[c] - 1) / g[c]
                                : v > g[c] ? (255 * (v - g[c]) + 254 - g[c]) / (255 - g[c])
                                           : 0);
            abzug[c][v] = uchar(((255 - v) * g[c] + 127) / 255);
        }
    const QRgb voll = grund | 0xff000000u;
    const int breite = img.width();
    const int hoehe = img.height();
    for (int y = 0; y < hoehe; ++y) {
        QRgb* z = reinterpret_cast<QRgb*>(img.scanLine(y));
        bool zeileDeckend = false;
        for (const QRect& r : deckend) zeileDeckend |= y >= r.top() && y <= r.bottom();
        for (int x = 0; x < breite; ++x) {
            const QRgb p = z[x];
            if (p == voll) {
                z[x] = 0;
                continue;
            }
            if (zeileDeckend) {
                bool bleibt = false;
                for (const QRect& r : deckend) bleibt |= r.contains(x, y);
                if (bleibt) continue;
            }
            const int v0 = qRed(p), v1 = qGreen(p), v2 = qBlue(p);
            const int a = std::max({alpha[0][v0], alpha[1][v1], alpha[2][v2]});
            z[x] = qRgba(std::clamp(v0 - abzug[0][a], 0, a), std::clamp(v1 - abzug[1][a], 0, a),
                         std::clamp(v2 - abzug[2][a], 0, a), a);
        }
    }
}

//  Im Zug holt der Zeichner je Bild Megabytes neu; die festen Heap-Schwellen trimmten sie jedes Mal zurueck an den Kern
//  (~2000 Seitenfehler je Bild). Gezaehlt, weil zwei Haelften zugleich ziehen.
void heapBewegung(bool an) {
#ifdef Q_OS_LINUX
    static int laufend = 0;
    if (an ? laufend++ > 0 : --laufend > 0) return;
    if (an) {
        mallopt(M_MMAP_THRESHOLD, 32 << 20);
        mallopt(M_TRIM_THRESHOLD, 64 << 20);
    } else {
        mg::festeHeapSchwellen();
        mg::trimHeap();
    }
#else
    Q_UNUSED(an);
#endif
}

}  // namespace

CodeViewport::CodeViewport(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    m_masken = qEnvironmentVariable("MG_EDITOR_MASKEN") != QLatin1String("0");
    connect(&LayoutMotion::instance(), &LayoutMotion::movingChanged, this, [this](bool bewegt) {
        if (bewegt || !m_imZug) return;
        m_imZug = false;
        heapBewegung(false);
        follow(true);
    });
    connect(&m_blink, &QTimer::timeout, this, [this] {
        m_cursorAn = !m_cursorAn;
        update();
    });
}

CodeViewport::~CodeViewport() {
    if (m_imZug) heapBewegung(false);
    gibTextZurueck();
}

void CodeViewport::setTextItem(QQuickItem* t) {
    if (t == m_text) return;
    for (const auto& c : std::as_const(m_conns)) disconnect(c);
    m_conns.clear();
    gibTextZurueck();
    m_aktiv = false;
    m_doc = nullptr;
    m_text = t;
    disconnect(m_sichtConn);
    if (auto* qd = t ? t->property("textDocument").value<QQuickTextDocument*>() : nullptr)
        m_sichtConn = connect(qd, &QQuickTextDocument::textDocumentChanged, this, &CodeViewport::sichtMelden);
    emit textItemChanged();
    pruefeAktiv();
    sichtMelden();
}

//  Auch inaktiv (GPU, `MG_EDITOR_BILDER=0`): das gestufte Layout legt nach einer Breitenaenderung nur um die Sicht aus,
//  auch fuer Qts eigene Zeichnung.
void CodeViewport::sichtMelden() {
    if (!m_text || m_height <= 0) return;
    const auto* qd = m_text->property("textDocument").value<QQuickTextDocument*>();
    const QTextDocument* d = qd ? qd->textDocument() : nullptr;
    if (auto* stufen = d ? qobject_cast<SteppedLayout*>(d->documentLayout()) : nullptr) {
        const qreal pad = m_text->property("topPadding").toReal();
        stufen->setSicht(m_top - pad, m_top + m_height - pad);
    }
}

void CodeViewport::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange) pruefeAktiv();
}

//  Nur im Software-Backend; auf der GPU zeichnet Qts TextEdit. MG_EDITOR_BILDER=0 laesst Qt zeichnen (Vergleichslaeufe).
void CodeViewport::pruefeAktiv() {
    static const bool gewuenscht = qgetenv("MG_EDITOR_BILDER") != "0";
    if (!gewuenscht) return;
    QTextDocument* doc = nullptr;
    QQuickTextDocument* qd = m_text ? m_text->property("textDocument").value<QQuickTextDocument*>() : nullptr;
    if (qd) doc = qd->textDocument();
    //  Erst das Fenster kennt das wirklich gewaehlte Backend; die statische Abfrage nannte im Software-Lauf OpenGL.
    const bool soll = gewuenscht && doc && window()
                      && window()->rendererInterface()->graphicsApi() == QSGRendererInterface::Software;
    if (soll == m_aktiv && doc == m_doc) return;
    for (const auto& c : std::as_const(m_conns)) disconnect(c);
    m_conns.clear();
    //  Das Laden tauscht das Dokument der TextArea aus.
    if (qd) m_conns << connect(qd, &QQuickTextDocument::textDocumentChanged, this, &CodeViewport::pruefeAktiv);
    gibTextZurueck();
    m_aktiv = soll;
    m_doc = soll ? doc : nullptr;
    if (soll) {
        m_text->setFlag(ItemHasContents, false);
        nimmSichtfenster();
        m_conns << connect(doc, &QTextDocument::contentsChange, this, &CodeViewport::dokumentGeaendert);
        QAbstractTextDocumentLayout* lay = doc->documentLayout();
        m_conns << connect(lay, &QAbstractTextDocumentLayout::update, this, &CodeViewport::dokumentGeaendert)
                << connect(lay, &QAbstractTextDocumentLayout::updateBlock, this, &CodeViewport::dokumentGeaendert)
                << connect(lay, &QAbstractTextDocumentLayout::documentSizeChanged, this,
                           &CodeViewport::dokumentGeaendert);
        const QMetaObject* mo = m_text->metaObject();
        auto an = [&](const char* name, const char* slot) {
            const QMetaProperty p = mo->property(mo->indexOfProperty(name));
            const QMetaMethod ziel = metaObject()->method(metaObject()->indexOfSlot(slot));
            if (p.hasNotifySignal()) m_conns << connect(m_text, p.notifySignal(), this, ziel);
        };
        for (const char* name : {"selectionStart", "selectionEnd", "color", "selectionColor", "selectedTextColor"})
            an(name, "readText()");
        for (const char* name : {"cursorRectangle", "cursorVisible", "cursorDelegate"}) an(name, "readCursor()");
        //  Eine neue Breite bricht nur einen Teil der Bloecke anders um; die uebrigen Bilder prueft die Zeilenlage.
        m_conns << connect(m_text, &QQuickItem::widthChanged, this, [this] {
            //  Im Zug rastert nur die Sicht: der naechste Schritt verwirft jedes Bild.
            if (!m_imZug && LayoutMotion::instance().moving()) {
                heapBewegung(true);
                m_imZug = true;
            }
            m_schmutz = true;
            follow(true);
            update();
        });
        //  Die Schrift aendert die Glyphen, ohne dass sich Text oder Formate eines Blocks aendern.
        const int schrift = mo->indexOfProperty("font");
        if (schrift >= 0 && mo->property(schrift).hasNotifySignal())
            m_conns << connect(m_text, mo->property(schrift).notifySignal(), this,
                               metaObject()->method(metaObject()->indexOfSlot("neuerStand()")));
        readText();
        readCursor();
    } else {
        m_blink.stop();
    }
    neuerStand();
    emit activeChanged();
}

//  Die TextArea zeichnet nicht mehr, ihr gezeichneter Bereich bleibt also stehen: beobachtete sie das Sichtfenster
//  weiter, riefe jeder Bildlaufschritt updateWholeDocument und damit einen Gang ueber alle Bloecke (invalidateFontCaches).
void CodeViewport::nimmSichtfenster() {
    if (!m_aktiv || !m_text || !(m_text->flags() & ItemObservesViewport)) return;
    m_text->setFlag(ItemObservesViewport, false);
    m_sichtGenommen = true;
}

void CodeViewport::gibTextZurueck() {
    if (m_aktiv && m_text) {
        if (m_sichtGenommen) m_text->setFlag(ItemObservesViewport, true);
        m_text->setFlag(ItemHasContents, true);
    }
    m_sichtGenommen = false;
}

void CodeViewport::neuerStand() {
    ++m_stand;
    m_schmutz = true;
    follow(true);
    update();
}

void CodeViewport::dokumentGeaendert() {
    m_schmutz = true;
    update();
}

void CodeViewport::readText() {
    if (!m_text) return;
    m_selVon = m_text->property("selectionStart").toInt();
    m_selBis = m_text->property("selectionEnd").toInt();
    const QColor text = m_text->property("color").value<QColor>();
    const QColor sel = m_text->property("selectionColor").value<QColor>();
    const QColor selText = m_text->property("selectedTextColor").value<QColor>();
    if (text != m_textFarbe || sel != m_selFarbe || selText != m_selTextFarbe) ++m_stand;
    m_textFarbe = text;
    m_selFarbe = sel;
    m_selTextFarbe = selText;
    update();
}

//  Qts Blinken ist privat; nach jeder Bewegung steht der Cursor wie bei Qt erst eine halbe Periode sichtbar.
void CodeViewport::readCursor() {
    if (!m_text) return;
    m_cursorRect = m_text->property("cursorRectangle").toRectF();
    m_cursorSichtbar = m_text->property("cursorVisible").toBool();
    m_eigenerCursor = !m_text->property("cursorDelegate").value<QObject*>();
    m_cursorAn = true;
    const int periode = QGuiApplication::styleHints()->cursorFlashTime();
    if (m_aktiv && m_cursorSichtbar && periode > 0) m_blink.start(periode / 2);
    else m_blink.stop();
    update();
}

void CodeViewport::setBackgroundColor(const QColor& c) {
    const QColor deckend = c.isValid() ? QColor(c.rgb()) : QColor(Qt::black);
    if (deckend == m_grund) return;
    m_grund = deckend;
    emit backgroundColorChanged();
    neuerStand();
}

void CodeViewport::setViewTop(qreal v) {
    if (qFuzzyCompare(v, m_top)) return;
    m_top = v;
    emit viewportChanged();
    sichtMelden();
    follow(false);
}

void CodeViewport::setViewHeight(qreal v) {
    if (qFuzzyCompare(v, m_height)) return;
    m_height = v;
    emit viewportChanged();
    sichtMelden();
    follow(false);
}

void CodeViewport::setViewLeft(qreal v) {
    if (qFuzzyCompare(v, m_left)) return;
    m_left = v;
    emit viewportChanged();
    follow(false);
}

void CodeViewport::setViewWidth(qreal v) {
    if (qFuzzyCompare(v, m_width)) return;
    m_width = v;
    emit viewportChanged();
    follow(false);
    //  Ein Zug liefert mehrere Schritte je Bild; jedes Neuauslegen dazwischen saehe niemand.
    m_breiteFaellig = true;
    polish();
}

void CodeViewport::updatePolish() {
    if (!m_breiteFaellig) return;
    m_breiteFaellig = false;
    emit breiteFaellig();
}

//  Der Bereich rueckt erst nach, wenn die Sicht naeher als der halbe Vorlauf an seinen Rand kommt.
void CodeViewport::follow(bool erzwungen) {
    if (!m_aktiv || m_height <= 0) return;
    //  Das Laden setzt das Flag nach dem Dokumenttausch, `setText` setzt es Qt selbst.
    nimmSichtfenster();
    const qreal vor = m_imZug ? 0 : m_height * kVorlauf;
    const bool senkrecht = m_top - vor / 2 >= m_von && m_top + m_height + vor / 2 <= m_bis;
    const bool waagrecht = m_left - m_width / 2 >= m_hVon && m_left + m_width * 1.5 <= m_hBis;
    if (!erzwungen && senkrecht && waagrecht) return;
    if (erzwungen || !senkrecht) {
        m_von = m_top - vor;
        m_bis = m_top + m_height + vor;
    }
    if (erzwungen || !waagrecht) {
        m_hVon = m_left - m_width;
        m_hBis = m_left + 2 * qMax<qreal>(m_width, 1);
    }
    update();
}

QVariantMap CodeViewport::stats() const {
    return {{QStringLiteral("active"), m_aktiv},
            {QStringLiteral("built"), m_gebaut.load()},
            {QStringLiteral("liveBytes"), m_lebend.load()},
            {QStringLiteral("rawLive"), m_rohe.load()},
            {QStringLiteral("maskGlyphs"), m_maskenGlyphen.load()},
            {QStringLiteral("drawnWidth"), m_gezeichnetBreite.load()}};
}

QSGNode* CodeViewport::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    QTextDocument* doc = m_doc;
    if (!m_aktiv || !doc || !m_text || !window() || m_bis < m_von) {
        delete old;
        m_lebend = 0;
        return nullptr;
    }
    auto* w = old ? static_cast<CodeZeichnung*>(old) : new CodeZeichnung;
    if (w->stand != m_stand) {
        for (Teil& t : w->teile) w->weg(t);
        w->teile.clear();
        w->stand = m_stand;
    }
    const bool pruefen = m_schmutz;
    m_schmutz = false;
    //  Im Zug lebt ein Bild nur einen Schritt: Grund und entmische kosteten zwei Drittel des Rasterns, ohne sie sind
    //  nur die Glyphenkanten ohne Gammamischung, bis 28/255 heller.
    const bool roh = m_imZug;
    const qreal dpr = window()->effectiveDevicePixelRatio();
    //  Qt rastert Glyphen auf Bruchteile eines Pixels genau in der Szene; liegt die Ansicht waagrecht krumm (Breite der
    //  Faltleiste), sass jedes Bild sonst bis 0,5 px neben Qts Text. Senkrecht rundet Qt die Grundlinie ohnehin.
    const qreal sx = mapToScene(QPointF(0, 0)).x() * dpr;
    const qreal fx = sx - qFloor(sx);
    const QPointF pad(m_text->property("leftPadding").toReal(), m_text->property("topPadding").toReal());
    QAbstractTextDocumentLayout* lay = doc->documentLayout();

    //  Start beim ersten Block des letzten Bilds; ein weiter Sprung fragt das Layout statt Block fuer Block zu laufen.
    QTextBlock b = doc->findBlockByNumber(qBound(0, m_erster, doc->blockCount() - 1));
    if (!b.isValid()) b = doc->begin();
    if (qAbs(lay->blockBoundingRect(b).top() + pad.y() - m_von) > 20 * qMax<qreal>(m_height, 1)) {
        const int pos = lay->hitTest(QPointF(0, qMax<qreal>(0, m_von - pad.y())), Qt::FuzzyHit);
        if (pos >= 0) b = doc->findBlock(pos);
    }
    while (b.previous().isValid() && lay->blockBoundingRect(b.previous()).bottom() + pad.y() > m_von) b = b.previous();
    while (b.next().isValid() && lay->blockBoundingRect(b).bottom() + pad.y() < m_von) b = b.next();
    m_erster = b.blockNumber();

    for (Teil& t : w->teile) t.gesehen = false;
    int bewegt = 0;
    const qreal bereich = m_bis - m_von;
    for (; b.isValid(); b = b.next()) {
        if (!b.isVisible()) continue;
        //  Erst die Lage: unter der Sicht sind die Bloecke noch nicht ausgelegt, sonst liefe die Schleife bis zum Ende.
        const QRectF r = lay->blockBoundingRect(b);
        if (r.top() + pad.y() > m_bis) break;
        QTextLayout* tl = b.layout();
        if (!tl || tl->lineCount() == 0) continue;
        if (r.bottom() + pad.y() < m_von) continue;
        const QPointF lp = tl->position();
        //  Ein riesiger umbrochener Absatz rastert nur seine Zeilen im Bereich, im Zug jeder Block (das Bild lebt nur ein
        //  Bild lang).
        const int n = tl->lineCount();
        int erste = 0;
        int anzahl = -1;
        if (r.height() > bereich || (m_imZug && (r.top() + pad.y() < m_von || r.bottom() + pad.y() > m_bis))) {
            const qreal y0 = pad.y() + lp.y();
            while (erste < n && y0 + tl->lineAt(erste).rect().bottom() < m_von) ++erste;
            int letzte = erste;
            while (letzte < n && y0 + tl->lineAt(letzte).y() <= m_bis) ++letzte;
            anzahl = letzte - erste;
            if (anzahl <= 0) continue;
        }
        const int letzte = anzahl < 0 ? n - 1 : erste + anzahl - 1;
        //  Eine Zeile breiter als der waagrechte Bereich rastert nur den Teil darin.
        qreal x0 = 0;
        qreal x1 = textBreite(tl, erste, letzte);
        const qreal bx = pad.x() + lp.x();
        if (bx + x1 > m_hBis || bx < m_hVon) {
            x0 = qMax<qreal>(0, m_hVon - bx);
            x1 = qMin(x1, m_hBis - bx);
        }
        if (x1 - x0 < 0.5) continue;
        const int pos = b.position();
        int von = qMax(m_selVon, pos) - pos;
        int bis = qMin(m_selBis, pos + b.length()) - pos;
        if (bis <= von) von = bis = -1;

        const qreal yA = tl->lineAt(erste).y();
        const qreal yB = tl->lineAt(letzte).y() + tl->lineAt(letzte).height();
        const QRectF logisch(bx + x0, pad.y() + lp.y() + yA, x1 - x0, yB - yA);
        const QPoint d0(qFloor(logisch.left() * dpr + fx), qFloor(logisch.top() * dpr));
        const QPoint d1(qCeil(logisch.right() * dpr + fx), qCeil(logisch.bottom() * dpr));
        const QPointF rest(logisch.left() * dpr + fx - d0.x(), logisch.top() * dpr - d0.y());
        const QPointF ecke((d0.x() - fx) / dpr, d0.y() / dpr);

        Teil& t = w->teile[tl];
        bool neu = !t.knoten || (t.roh && !roh) || t.selVon != von || t.selBis != bis || t.erste != erste || t.anzahl != anzahl
                   || !qFuzzyCompare(1 + t.x0, 1 + x0) || !qFuzzyCompare(1 + t.x1, 1 + x1)
                   || qAbs(t.rest.x() - rest.x()) > 1e-3 || qAbs(t.rest.y() - rest.y()) > 1e-3;
        if (!neu && pruefen)
            neu = t.revision != b.revision() || t.zeilen != n || !qFuzzyCompare(1 + t.hoehe, 1 + r.height())
                  || t.preeditPos != tl->preeditAreaPosition() || t.preedit != tl->preeditAreaText()
                  || t.formate != tl->formats() || t.lage != zeilenLage(tl, erste, letzte);
        t.gesehen = true;
        const QRectF ziel(ecke, QSizeF(QSize(d1.x() - d0.x(), d1.y() - d0.y())) / dpr);
        if (!neu) {
            if (t.knoten->rect() != ziel) {
                t.knoten->setRect(ziel);
                ++bewegt;
            }
            continue;
        }
        ++bewegt;
        w->weg(t);
        QImage img(qMax(1, d1.x() - d0.x()), qMax(1, d1.y() - d0.y()), QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(dpr);
        img.fill(roh ? QColor(Qt::transparent) : m_grund);
        QList<QRectF> markiert;
        {
            QPainter p(&img);
            //  Eigene Masken nur ohne Auswahl: auf deckendem Grund mischt Qt mit Gammakorrektur.
            markiert = zeichne(p, tl, erste, letzte, pad - ecke, ecke, von, bis, m_textFarbe, m_selFarbe, m_selTextFarbe,
                               roh && m_masken && von < 0 ? &w->masken : nullptr);
        }
        //  Eine deckende Auswahl verdeckt wie bei Qt, was darunter liegt.
        QList<QRect> deckend;
        if (!roh && m_selFarbe.alpha() == 255)
            for (const QRectF& r : std::as_const(markiert))
                deckend << QRectF(r.topLeft() * dpr, r.size() * dpr).toAlignedRect();
        if (!roh) entmische(img, m_grund.rgb(), deckend);
        auto* k = window()->createImageNode();
        k->setTexture(window()->createTextureFromImage(img));
        k->setOwnsTexture(true);
        k->setFiltering(QSGTexture::Nearest);
        k->setRect(ziel);
        w->bilder->appendChildNode(k);
        t.knoten = k;
        t.revision = b.revision();
        t.formate = tl->formats();
        t.preedit = tl->preeditAreaText();
        t.preeditPos = tl->preeditAreaPosition();
        t.zeilen = n;
        t.hoehe = r.height();
        t.selVon = von;
        t.selBis = bis;
        t.erste = erste;
        t.anzahl = anzahl;
        t.x0 = x0;
        t.x1 = x1;
        t.rest = rest;
        t.roh = roh;
        t.lage = zeilenLage(tl, erste, letzte);
        t.bytes = img.sizeInBytes();
        ++m_gebaut;
    }
    qint64 lebend = 0;
    int rohe = 0;
    for (auto it = w->teile.begin(); it != w->teile.end();) {
        if (it->gesehen) {
            lebend += it->bytes;
            rohe += it->roh;
            ++it;
            continue;
        }
        w->weg(*it);
        it = w->teile.erase(it);
        ++bewegt;
    }
    m_lebend = lebend;
    m_rohe = rohe;
    m_maskenGlyphen = w->masken.glyphen;
    m_gezeichnetBreite = doc->textWidth();

    //  Durchsichtig und zuoberst: ist er neu, vereint der Software-Renderer den Schaden aller Stuecke darunter zu einem
    //  Rechteck statt zwei je bewegtem Stueck. Nur wenn viele wandern (Zug, Rollen); Tippen und Blinken bleiben klein.
    if (bewegt >= 8) {
        if (!w->deckel) {
            w->deckel = window()->createRectangleNode();
            w->deckel->setColor(Qt::transparent);
            w->appendChildNode(w->deckel);
        }
        w->deckel->setRect(QRectF(m_left, m_top, m_width, m_height));
        w->deckel->markDirty(QSGNode::DirtyMaterial);
    }

    //  Qt zeichnet den Cursor in der Textfarbe.
    const bool cursor = m_eigenerCursor && m_cursorSichtbar && m_cursorAn && m_cursorRect.height() > 0;
    if (cursor) {
        if (!w->cursor) {
            w->cursor = window()->createRectangleNode();
            w->appendChildNode(w->cursor);
        }
        //  Qt fuellt das auf ganze Einheiten erweiterte Rechteck ohne Kantenglaettung: deckt die Pixel, deren Mitte darin
        //  liegt (bei 1 px Breite an krummer Stelle zwei). Hier ebenso, auf das Pixelraster der Szene gelegt.
        const QRectF c(m_cursorRect.toAlignedRect());
        const QPointF sz = mapToScene(QPointF(0, 0)) * dpr;
        auto px = [](qreal v) { return qCeil(v - 0.5); };
        const int x0 = px(sz.x() + c.left() * dpr), x1 = px(sz.x() + c.right() * dpr);
        const int y0 = px(sz.y() + c.top() * dpr), y1 = px(sz.y() + c.bottom() * dpr);
        w->cursor->setRect(QRectF((x0 - sz.x()) / dpr, (y0 - sz.y()) / dpr, qMax(1, x1 - x0) / dpr,
                                  qMax(1, y1 - y0) / dpr));
        w->cursor->setColor(m_textFarbe);
    } else if (w->cursor) {
        w->removeChildNode(w->cursor);
        delete w->cursor;
        w->cursor = nullptr;
    }
    return w;
}

//  Raender eine knappe halbe Einheit neben ganzen Pixeln: Zeilengrenzen liegen meist auf ganzen, Qt prueft streng.
constexpr qreal kVersatz = 0.4375;

ViewportReserve::ViewportReserve(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemIsViewport);
}

void ViewportReserve::setFlickable(QQuickItem* f) {
    if (m_flick == f) return;
    m_flick = f;
    m_oben = m_unten = 0;
    emit settingsChanged();
}

void ViewportReserve::setReserve(qreal v) {
    if (m_vorrat == v) return;
    m_vorrat = v;
    emit settingsChanged();
}

void ViewportReserve::setLineHeight(qreal v) {
    if (m_zeile == v) return;
    m_zeile = v;
    emit settingsChanged();
}

void ViewportReserve::setTextTop(qreal v) {
    if (m_textOben == v) return;
    m_textOben = v;
    emit settingsChanged();
}

void ViewportReserve::setTextBottom(qreal v) {
    if (m_textUnten == v) return;
    m_textUnten = v;
    emit settingsChanged();
}

QRectF ViewportReserve::clipRect() const {
    if (!m_flick) return QQuickItem::clipRect();
    const QRectF sicht = mapRectFromItem(m_flick, m_flick->clipRect());
    if (m_vorrat <= 0 || sicht.height() <= 0) return sicht;
    //  Ein Schritt je Bild ueber den Vorrat hinaus baut ohnehin jedes Bild neu: dann reicht eine Zeile Rand.
    if (sicht.top() != m_sichtOben) {
        m_schritt = std::abs(sicht.top() - m_sichtOben);
        m_sichtOben = sicht.top();
    }
    //  Am Textanfang und -ende bleibt der Rand die Sicht selbst, wie ohne Vorrat.
    const qreal oben = m_textOben + kVersatz;
    const qreal unten = m_textUnten - kVersatz;
    //  Eine Zeile ueber die Sicht hinaus gehoert dazu, am Textrand endet sie dort.
    const qreal brauchtOben = std::min(sicht.top(), std::max(oben, sicht.top() - m_zeile));
    const qreal brauchtUnten = std::max(sicht.bottom(), std::min(unten, sicht.bottom() + m_zeile));
    const bool haelt = m_oben <= brauchtOben && brauchtUnten <= m_unten
                       && m_oben >= std::min(oben, sicht.top()) && m_unten <= std::max(unten, sicht.bottom());
    if (!haelt) {
        //  Wenig Vorrat hinter der Sicht: ein kurzes Zurueckrollen baut nicht gleich neu.
        const qreal ganz = m_vorrat * sicht.height();
        const qreal vor = m_zeile + (m_schritt > ganz ? 0 : ganz);
        const qreal zurueck = m_zeile + (m_schritt > ganz ? 0 : ganz / 4);
        const bool runter = brauchtUnten > m_unten || m_unten <= m_oben;
        const qreal a = std::floor(sicht.top() - (runter ? zurueck : vor) - kVersatz) + kVersatz;
        const qreal b = std::ceil(sicht.bottom() + (runter ? vor : zurueck) + kVersatz) - kVersatz;
        m_oben = std::min(sicht.top(), std::max(oben, a));
        m_unten = std::max(sicht.bottom(), std::min(unten, b));
    }
    return QRectF(sicht.left(), m_oben, sicht.width(), m_unten - m_oben);
}

}  // namespace mg::editor
