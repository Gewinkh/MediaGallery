#include "editor/SteppedLayout.h"

#include <QAbstractEventDispatcher>
#include <QCoreApplication>
#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QPalette>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextLayout>
#include <QThread>
#include <QTimerEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace mg::editor {

namespace {
constexpr qint64 kRuheMs = 50;      // solange laeuft ein Zug noch: Schritte waeren beim naechsten Bild verworfen
constexpr double kBudgetMs = 4;
constexpr int kTaktMs = 10;
constexpr qreal kVorlauf = 0.3;     // Fenster ueber und unter der Sicht, in Sichthoehen
constexpr int kKleinZeichen = 16384;  // so viel geaenderter Text wird sofort ausgelegt, auch ausserhalb der Sicht
constexpr int kAuffangSuche = 4096;
constexpr qreal kUnendlich = 1e9;
//  MG_EDITOR_NEUFORMEN=1 formt bei jedem Umbruch neu wie vorher (Vergleichslaeufe).
bool neuFormen() {
    static const bool v = qEnvironmentVariableIntValue("MG_EDITOR_NEUFORMEN") != 0;
    return v;
}

// Wie Qts QFixed::fromReal: abgeschnitten, nicht gerundet.
int32_t fest(qreal r) { return int32_t(std::clamp<qreal>(r * 64, -2147483647.0, 2147483647.0)); }

// Wie Qts visualAlignment: links und rechts tauschen bei Rechts-nach-links und werden absolut.
Qt::Alignment sichtbareAusrichtung(Qt::LayoutDirection richtung, Qt::Alignment a) {
    if (!(a & Qt::AlignHorizontal_Mask)) a |= Qt::AlignLeft;
    if (!(a & Qt::AlignAbsolute) && (a & (Qt::AlignLeft | Qt::AlignRight))) {
        if (richtung == Qt::RightToLeft) a ^= (Qt::AlignLeft | Qt::AlignRight);
        a |= Qt::AlignAbsolute;
    }
    return a;
}

bool optionGleich(const QTextOption& a, const QTextOption& b) {
    return a.wrapMode() == b.wrapMode() && a.alignment() == b.alignment() && a.flags() == b.flags()
           && a.tabStopDistance() == b.tabStopDistance() && a.tabs() == b.tabs()
           && a.textDirection() == b.textDirection() && a.useDesignMetrics() == b.useDesignMetrics();
}
}  // namespace

void HoehenSumme::assign(std::vector<int32_t> hoehen) {
    m_h = std::move(hoehen);
    aufbauen();
}

void HoehenSumme::aufbauen() {
    const int n = size();
    m_baum.assign(size_t(n) + 1, 0);
    m_gesamt = 0;
    for (int i = 1; i <= n; ++i) {
        m_baum[size_t(i)] += m_h[size_t(i - 1)];
        m_gesamt += m_h[size_t(i - 1)];
        const int j = i + (i & -i);
        if (j <= n) m_baum[size_t(j)] += m_baum[size_t(i)];
    }
    m_stufe = 0;
    if (n > 0) {
        m_stufe = 1;
        while (m_stufe <= n / 2) m_stufe *= 2;
    }
}

void HoehenSumme::setzen(int i, int32_t h) {
    Q_ASSERT(h >= 0);
    const int64_t d = int64_t(h) - m_h[size_t(i)];
    if (!d) return;
    m_h[size_t(i)] = h;
    m_gesamt += d;
    for (int j = i + 1; j <= size(); j += j & -j) m_baum[size_t(j)] += d;
}

void HoehenSumme::ersetzen(int pos, int alt, int neu) {
    m_h.erase(m_h.begin() + pos, m_h.begin() + pos + alt);
    m_h.insert(m_h.begin() + pos, size_t(neu), 0);
    aufbauen();
}

int64_t HoehenSumme::summeBis(int i) const {
    int64_t s = 0;
    for (; i > 0; i -= i & -i) s += m_baum[size_t(i)];
    return s;
}

int HoehenSumme::blockBei(int64_t y) const {
    if (y < 0) return 0;
    int pos = 0;
    int64_t rest = y;
    for (int st = m_stufe; st > 0; st >>= 1) {
        const int j = pos + st;
        if (j <= size() && m_baum[size_t(j)] <= rest) {
            pos = j;
            rest -= m_baum[size_t(j)];
        }
    }
    return pos;
}

bool SteppedLayout::Vorgabe::gleichBisAufBreite(const Vorgabe& o) const {
    return ohneBreite == o.ohneBreite && rand == o.rand && schrift == o.schrift && optionGleich(option, o.option);
}

SteppedLayout::SteppedLayout(QTextDocument* doc) : QAbstractTextDocumentLayout(doc), m_doc(doc) {
    m_vorgabe = vorgabeJetzt();
    //  Kommt direkt vor jedem `documentChanged` einer Textaenderung, nie vor Breite, Schrift oder `markContentsDirty`.
    connect(doc, &QTextDocument::contentsChange, this, [this] { m_inhaltKommt = true; });
    allesNeu();
}

SteppedLayout::~SteppedLayout() = default;

SteppedLayout::Vorgabe SteppedLayout::vorgabeJetzt() const {
    Vorgabe v;
    const qreal breite = m_doc->textWidth();
    v.ohneBreite = breite < 0;
    v.breite = v.ohneBreite ? 0 : fest(breite);
    v.rand = (fest(m_doc->documentMargin()) + 32) & ~63;
    v.schrift = m_doc->defaultFont();
    v.option = m_doc->defaultTextOption();
    return v;
}

void SteppedLayout::zaehlen(uint8_t art, int richtung) {
    if (art & Abgeben) m_abgeben += richtung;
    if (!(art & Sichtbar)) return;
    if (!(art & Genau)) m_offen += richtung;
    if (!(art & Geometrie)) m_ungeom += richtung;
}

void SteppedLayout::setzeArt(int k, uint8_t art) {
    zaehlen(m_e[size_t(k)].art, -1);
    zaehlen(art, 1);
    m_e[size_t(k)].art = art;
    if ((art & Sichtbar) && !(art & Genau)) m_suchAb = std::min(m_suchAb, k);
}

void SteppedLayout::setzeNatur(int k, int32_t natur) {
    const int32_t alt = m_e[size_t(k)].natur;
    m_e[size_t(k)].natur = natur;
    if (m_maxNaturAlt) return;
    if (natur >= m_maxNatur) m_maxNatur = natur;
    else if (alt == m_maxNatur) m_maxNaturAlt = true;
}

int32_t SteppedLayout::maxNatur() const {
    if (m_maxNaturAlt) {
        m_maxNatur = 0;
        for (const Eintrag& e : m_e) m_maxNatur = std::max(m_maxNatur, e.natur);
        m_maxNaturAlt = false;
    }
    return m_maxNatur;
}

qreal SteppedLayout::natuerlicheBreite() const { return (maxNatur() + 2 * m_vorgabe.rand) / 64.0; }

QSizeF SteppedLayout::documentSize() const {
    const qreal ideal = natuerlicheBreite();
    const qreal breite = m_vorgabe.ohneBreite ? ideal : std::max(m_vorgabe.breite / 64.0, ideal);
    return {breite, (2 * int64_t(m_vorgabe.rand) + m_hoehen.gesamt()) / 64.0};
}

QRectF SteppedLayout::frameBoundingRect(QTextFrame* frame) const {
    if (frame != m_doc->rootFrame()) return {};
    return {QPointF(0, 0), documentSize()};
}

//  Wie Qts Dokumentlayout einen schlichten Block auslegt; `tst_steppedlayout` vergleicht Zeile fuer Zeile.
int32_t SteppedLayout::auslegen(const QTextBlock& b, int k, bool puffer) {
    QTextLayout* tl = b.layout();
    const QTextBlockFormat format = b.blockFormat();
    QTextOption opt = m_vorgabe.option;
    const Qt::LayoutDirection richtung = b.textDirection();
    opt.setTextDirection(richtung);
    opt.setTabs(format.tabPositions());
    const Qt::Alignment a = format.hasProperty(QTextFormat::BlockAlignment) ? format.alignment() : opt.alignment();
    opt.setAlignment(sichtbareAusrichtung(richtung, a));
    if (format.nonBreakableLines() || m_vorgabe.ohneBreite) opt.setWrapMode(QTextOption::ManualWrap);
    tl->setTextOption(opt);
    //  Ohne Puffer wirft Qt die Glyphen nach dem Auslegen weg und die Zeichnung formte jede Zeile noch einmal.
    tl->setCacheEnabled(puffer);
    const int32_t breite = zeilenBreite();
    const qreal breiteR = breite / 64.0;
    int32_t y = 0, natur = 0;
    //  beginLayout formt alles neu (6-9x teurer), clearLayout bricht mit Qts Formung gleich um. Jedes Verwerfen
    //  durch Qt (Text, Formate, Vorschreibtext, Rueckgaengig) setzt maximumWidth auf 0: dann doch neu formen.
    const bool geformt = (m_e[size_t(k)].art & Geformt) && tl->maximumWidth() > 0 && !(opt.alignment() & Qt::AlignJustify)
                         && !neuFormen();
    if (geformt) {
        tl->clearLayout();
        ++m_ohneFormen;
    } else {
        tl->beginLayout();
    }
    for (;;) {
        QTextLine z = tl->createLine();
        if (!z.isValid()) break;
        z.setLeadingIncluded(true);
        z.setLineWidth(breiteR);
        //  Was nicht in die Zeile passt, macht Qts Dokumentlayout so breit wie sich selbst; QTextLine allein nicht.
        if (fest(z.naturalTextWidth()) > breite) z.setLineWidth(std::max(z.naturalTextWidth(), breiteR));
        z.setPosition(QPointF(0, y / 64.0));
        y += fest(z.height());
        natur = std::max(natur, fest(z.naturalTextWidth()));
    }
    tl->endLayout();
    tl->setPosition(QPointF(m_vorgabe.rand / 64.0, yVon(k)));
    setzeNatur(k, natur);
    setzeArt(k, uint8_t((m_e[size_t(k)].art & ~(Puffer | Abgeben | Geformt)) | Genau | Geometrie | Belegt
                        | (puffer ? Puffer | Geformt : 0)));
    return y;
}

//  Zeilenzahl aus der Textbreite in Festbreite: grob, aber ohne Formen; die Schritte ersetzen es durch echte Hoehen.
int32_t SteppedLayout::schaetzen(const QTextBlock& b, int k) {
    Eintrag& e = m_e[size_t(k)];
    if (e.textBreite < 0) {
        const QFontMetricsF fm(m_vorgabe.schrift);
        const qreal zeichen = fm.horizontalAdvance(u'0');
        const qreal tab = m_vorgabe.option.tabStopDistance();
        qreal x = 0;
        const QString s = b.text();
        for (const QChar c : s) {
            const char16_t u = c.unicode();
            if (u == u'\t') {
                x = tab > 0 ? (std::floor(x / tab) + 1) * tab : x + 8 * zeichen;
            } else if (u >= 0x300 && (c.isLowSurrogate() || c.category() == QChar::Mark_NonSpacing)) {
            } else {
                //  Ostasiatische Zeichen und Emoji nehmen in der Festbreite zwei Spalten ein.
                x += (u >= 0x2E80 && u < 0xD800) || c.isHighSurrogate() ? 2 * zeichen : zeichen;
            }
        }
        e.textBreite = float(x);
    }
    return schaetzung()(e.textBreite);
}

SteppedLayout::Schaetzung SteppedLayout::schaetzung() const {
    const bool umbruch = !m_vorgabe.ohneBreite && m_vorgabe.option.wrapMode() != QTextOption::NoWrap
                         && m_vorgabe.option.wrapMode() != QTextOption::ManualWrap;
    return {std::max<qreal>(zeilenBreite() / 64.0, 1), m_zeilenHoehe, umbruch};
}

int32_t SteppedLayout::Schaetzung::operator()(float textBreite) const {
    const qreal zeilen = umbruch ? std::max<qreal>(1, std::ceil(textBreite / breite)) : 1;
    return int32_t(std::min<qreal>(zeilen * zeilenHoehe, 2147483647.0 / 4));
}

QRectF SteppedLayout::schaetzRechteck(int k) const {
    const Eintrag& e = m_e[size_t(k)];
    const qreal natur = (e.art & Geometrie) ? e.natur / 64.0 : 0;
    const qreal breite = m_vorgabe.ohneBreite ? ((e.art & Geometrie) ? natur : std::max<float>(e.textBreite, 0))
                                              : std::max<qreal>(std::max(zeilenBreite() / 64.0, natur), 0);
    return {m_vorgabe.rand / 64.0, yVon(k), breite, m_hoehen.hoehe(k) / 64.0};
}

void SteppedLayout::sichern(const QTextBlock& b, int k, bool puffer, bool auffangen_) {
    const uint8_t art = m_e[size_t(k)].art;
    if (!(art & Sichtbar)) return;
    if ((art & Genau) && (!puffer || (art & Puffer))) {
        if (puffer && (art & Abgeben)) setzeArt(k, uint8_t(art & ~Abgeben));
        return;
    }
    const int32_t alt = m_hoehen.hoehe(k);
    const int32_t neu = auslegen(b, k, puffer);
    if (neu == alt) return;
    hoeheSetzen(k, neu);
    if (auffangen_) auffangen(k, int64_t(neu) - alt);
}

void SteppedLayout::hoeheSetzen(int k, int32_t h) {
    const int32_t alt = m_hoehen.hoehe(k);
    if (alt == h) return;
    m_hoehen.setzen(k, h);
    if (!m_verfolgen) return;
    const int64_t d = int64_t(h) - alt;
    //  Ein Lauf reicht nie ueber einen Anker: dessen Oberkante haengt nur an den Bloecken darueber.
    if (!m_laeufe.empty() && abschnitt(m_laeufe.back().von) == abschnitt(k)) {
        Lauf& l = m_laeufe.back();
        if (k == l.bis + 1 || k == l.von - 1 || (k >= l.von && k <= l.bis)) {
            l.von = std::min(l.von, k);
            l.bis = std::max(l.bis, k);
            l.um += d;
            return;
        }
    }
    m_laeufe.push_back({k, k, d});
}

//  Je zusammenhaengender Lauf geaenderter Bloecke eine Meldung, von oben nach unten: jede gilt fuer alles unter dem
//  Lauf, in den Koordinaten nach den Meldungen davor. So zieht jede Stelle richtig nach, die an einem exakten Block
//  haengt, auch wenn die Sicht ihr nicht gefolgt ist.
void SteppedLayout::laeufeMelden(std::vector<std::pair<int64_t, int64_t>>* ziel) {
    if (m_laeufe.empty()) return;
    std::sort(m_laeufe.begin(), m_laeufe.end(), [](const Lauf& a, const Lauf& b) { return a.von < b.von; });
    std::vector<Lauf> l;
    for (const Lauf& x : m_laeufe) {
        if (!l.empty() && x.von <= l.back().bis + 1 && abschnitt(x.von) == abschnitt(l.back().von)
            && abschnitt(x.bis) == abschnitt(l.back().von)) {
            l.back().bis = std::max(l.back().bis, x.bis);
            l.back().um += x.um;
        } else {
            l.push_back(x);
        }
    }
    m_laeufe.clear();
    for (const Lauf& x : l) {
        //  Unter dem untersten Anker haengt keine Stelle der Ansicht: nichts zu melden.
        if (!x.um || (m_verfolgB >= 0 && x.von >= m_verfolgB)) continue;
        const int64_t ab = m_hoehen.summeBis(x.bis + 1) - x.um;
        ziel->emplace_back(m_vorgabe.rand + ab, x.um);
    }
}

void SteppedLayout::verfolgen(int a, int b) {
    m_verfolgen = a >= 0 || b >= 0;
    m_verfolgA = std::min(a, b) >= 0 ? std::min(a, b) : std::max(a, b);
    m_verfolgB = std::max(a, b);
    m_laeufe.clear();
}

int SteppedLayout::abschnitt(int k) const {
    return (m_verfolgA >= 0 && k >= m_verfolgA) + (m_verfolgB >= 0 && k >= m_verfolgB);
}

bool SteppedLayout::pufferFuer(int k) const { return m_sichtUnten >= m_sichtOben && imFensterbereich(k); }

//  Ein Block ueber dem Anker wurde exakt: geschaetzte Bloecke darueber nehmen den Unterschied auf, damit die oberste
//  Zeile stehen bleibt. Der Rest verschiebt den Anker und wird gemeldet.
int64_t SteppedLayout::auffangen(int k, int64_t delta) {
    for (int j = k - 1, n = 0; j >= 0 && delta != 0 && n < kAuffangSuche; --j, ++n) {
        const uint8_t art = m_e[size_t(j)].art;
        if (!(art & Sichtbar) || (art & Geometrie)) continue;
        const int32_t h = m_hoehen.hoehe(j);
        const int64_t neu = std::clamp<int64_t>(h - delta, 0, 2147483647 / 4);
        delta -= h - neu;
        hoeheSetzen(j, int32_t(neu));
    }
    return delta;
}

//  Schritte von oben: was ein Block ueber dem Anker anders ist, nehmen geschaetzte Bloecke zwischen ihm und dem Anker
//  auf. So stehen Sicht und Groesse still, bis die Schritte das Fenster erreichen; sonst rueckte die Ansicht jeden Takt.
int64_t SteppedLayout::auffangenUnten(int k, int64_t delta, int anker) {
    for (int j = k + 1, n = 0; j < anker && delta != 0 && n < kAuffangSuche; ++j, ++n) {
        const uint8_t art = m_e[size_t(j)].art;
        if (!(art & Sichtbar) || (art & Geometrie)) continue;
        const int32_t h = m_hoehen.hoehe(j);
        const int64_t neu = std::clamp<int64_t>(h - delta, 0, 2147483647 / 4);
        delta -= h - neu;
        hoeheSetzen(j, int32_t(neu));
    }
    return delta;
}

//  Auslegen aus einer Abfrage heraus (Treffertest, Rechteck): Signale erst danach, nicht mitten in Qts Aufruf.
void SteppedLayout::abrufen(const QTextBlock& b, int k) {
    const int anker = ankerBlock();
    const int32_t vorher = m_hoehen.hoehe(k);
    verfolgen(anker, anker);
    sichern(b, k, pufferFuer(k), anker >= 0 && k < anker);
    m_verfolgen = false;
    laeufeMelden(&m_offenMeldungen);
    if (m_hoehen.hoehe(k) == vorher && m_offenMeldungen.empty()) return;
    if (m_nachreichenGeplant) return;
    m_nachreichenGeplant = true;
    QMetaObject::invokeMethod(this, [this] { nachreichen(); }, Qt::QueuedConnection);
}

void SteppedLayout::nachreichen() {
    m_nachreichenGeplant = false;
    const auto meldungen = std::exchange(m_offenMeldungen, {});
    verschiebungenMelden(meldungen);
    emit update(QRectF(0, 0, kUnendlich, kUnendlich));
    sichtNachholen();
    melden();
}

int SteppedLayout::ankerBlock() const {
    const int n = int(m_e.size());
    if (m_sichtUnten < m_sichtOben || n == 0) return -1;
    int k = m_hoehen.blockBei(std::max<int64_t>(0, int64_t(fest(m_sichtOben)) - m_vorgabe.rand));
    if (k >= n) {
        k = n - 1;
        while (k > 0 && !(m_e[size_t(k)].art & Sichtbar)) --k;
    }
    return k;
}

//  Haengt am Zustand, nicht an der Uhr: sonst legte eine Abfrage im Vorlauf ihn mitten im Zug doch aus.
bool SteppedLayout::imFensterbereich(int k) const {
    if (m_sichtUnten < m_sichtOben) return true;
    const qreal vor = m_vorlaufOffen ? 0 : (m_sichtUnten - m_sichtOben) * kVorlauf;
    const int64_t oben = int64_t(fest(m_sichtOben - vor)) - m_vorgabe.rand;
    const int64_t unten = int64_t(fest(m_sichtUnten + vor)) - m_vorgabe.rand;
    const int64_t y = m_hoehen.summeBis(k);
    return y <= unten && y + m_hoehen.hoehe(k) > oben;
}

//  Waehrend einer Breitenaenderung nur die Sicht: der Vorlauf waere beim naechsten Schritt schon wieder verworfen. Ihn
//  holt der erste Takt nach der Ruhe nach.
void SteppedLayout::fensterSichern(int anker) {
    const int n = int(m_e.size());
    if (anker < 0 || anker >= n) return;
    const bool imZug = m_letzteBreite.isValid() && m_letzteBreite.elapsed() < kRuheMs;
    m_vorlaufOffen = imZug;
    if (imZug) taktStarten();
    const qreal vor = imZug ? 0 : (m_sichtUnten - m_sichtOben) * kVorlauf;
    const int64_t oben = int64_t(fest(m_sichtOben - vor)) - m_vorgabe.rand;
    const int64_t unten = int64_t(fest(m_sichtUnten + vor)) - m_vorgabe.rand;
    const QTextBlock ab = m_doc->findBlockByNumber(anker);
    int k = anker;
    int64_t y = m_hoehen.summeBis(anker);
    for (QTextBlock b = ab; b.isValid() && k < n && y <= unten; b = b.next(), ++k) {
        sichern(b, k, true, false);
        y += m_hoehen.hoehe(k);
    }
    const int w1 = k - 1;
    k = anker - 1;
    for (QTextBlock b = ab.previous(); b.isValid() && k >= 0 && m_hoehen.summeBis(k + 1) > oben; b = b.previous(), --k)
        sichern(b, k, true, true);
    fensterAbgeben(k + 1, w1);
}

//  Gepufferte Glyphen nur im Fenster: was es verlaesst, legen die Schritte ohne Puffer neu aus (gleiche Zeilen).
//  Sonst wuechse der Speicher mit allem, was einmal zu sehen war.
void SteppedLayout::fensterAbgeben(int w0, int w1) {
    const int a0 = m_w0, a1 = std::min(m_w1, int(m_e.size()) - 1);
    m_w0 = w0;
    m_w1 = w1;
    if (a0 < 0 || a0 > a1) return;
    QTextBlock b = m_doc->findBlockByNumber(a0);
    for (int k = a0; k <= a1 && b.isValid(); ++k, b = b.next()) {
        const uint8_t art = m_e[size_t(k)].art;
        if ((k >= w0 && k <= w1) || !(art & Puffer)) continue;
        setzeArt(k, uint8_t(art | Abgeben));
    }
}

void SteppedLayout::allesNeu() {
    const int n = m_doc->blockCount();
    m_e.assign(size_t(n), Eintrag{});
    std::vector<int32_t> h(size_t(n), 0);
    m_offen = m_ungeom = m_abgeben = 0;
    m_maxNatur = 0;
    m_maxNaturAlt = false;
    const QFontMetricsF fm(m_vorgabe.schrift);
    m_zeilenHoehe = (fest(fm.ascent()) + fest(fm.descent()) + std::max(0, fest(fm.leading())) + 63) & ~63;
    int k = 0;
    for (QTextBlock b = m_doc->begin(); b.isValid() && k < n; b = b.next(), ++k) {
        if (b.layout()->lineCount() > 0) b.layout()->clearLayout();
        const uint8_t art = b.isVisible() ? Sichtbar : 0;
        m_e[size_t(k)].art = art;
        zaehlen(art, 1);
        if (art) h[size_t(k)] = schaetzen(b, k);
    }
    m_hoehen.assign(std::move(h));
    m_suchAb = 0;
    m_w0 = m_w1 = -1;
}

//  Textaenderung: die Eintraege des geaenderten Bereichs werden ersetzt, bevor irgendetwas nach Blocknummern fragt.
//  Der Block an `from` bleibt derselbe QTextBlock (Qt teilt und verbindet hinter ihm), sein Eintrag bleibt.
int SteppedLayout::inhaltGeaendert(int from, int length, bool auslegenErlaubt) {
    const int nNeu = m_doc->blockCount(), nAlt = int(m_e.size());
    const QTextBlock b0 = m_doc->findBlock(from);
    const QTextBlock b1 = m_doc->findBlock(std::min(from + length, m_doc->characterCount() - 1));
    if (!b0.isValid() || !b1.isValid()) {
        allesNeu();
        return 0;
    }
    const int erster = b0.blockNumber();
    const int letzter = std::max(erster, b1.blockNumber());
    const int altAnzahl = letzter - erster + 1 - (nNeu - nAlt);
    if (altAnzahl < 1 || erster + altAnzahl > nAlt) {
        allesNeu();
        return 0;
    }
    for (int k = erster + 1; k < erster + altAnzahl; ++k) {
        zaehlen(m_e[size_t(k)].art, -1);
        if (m_e[size_t(k)].natur == m_maxNatur && m_maxNatur > 0) m_maxNaturAlt = true;
    }
    m_e.erase(m_e.begin() + erster + 1, m_e.begin() + erster + altAnzahl);
    m_e.insert(m_e.begin() + erster + 1, size_t(letzter - erster), Eintrag{});
    for (int k = erster + 1; k <= letzter; ++k) m_e[size_t(k)].art = 0;
    m_hoehen.ersetzen(erster + 1, altAnzahl - 1, letzter - erster);
    m_suchAb = std::min(m_suchAb, erster);
    if (m_w1 >= erster) m_w0 = m_w1 = -1;
    int zeichen = 0;
    QTextBlock b = b0;
    for (int k = erster; k <= letzter && b.isValid(); ++k, b = b.next()) {
        //  Auch Bloecke mitten im Bereich koennen alte Zeilen tragen (zwei Aenderungen in einem Bearbeitungsblock).
        if (b.layout()->lineCount() > 0) b.layout()->clearLayout();
        const uint8_t art = b.isVisible() ? Sichtbar : 0;
        setzeArt(k, art);
        setzeNatur(k, 0);
        m_e[size_t(k)].textBreite = -1;
        m_hoehen.setzen(k, art ? schaetzen(b, k) : 0);
        zeichen += b.length();
    }
    if (auslegenErlaubt && zeichen <= kKleinZeichen) bereichAuslegen(erster, letzter);
    m_bereichBis = letzter;
    return erster;
}

//  `markContentsDirty`: Formate oder Sichtbarkeit; die alte Hoehe bleibt die Schaetzung.
int SteppedLayout::bereichGeaendert(int from, int length) {
    if (m_doc->blockCount() != int(m_e.size())) {
        allesNeu();
        return 0;
    }
    const QTextBlock b0 = m_doc->findBlock(from);
    const QTextBlock b1 = m_doc->findBlock(std::min(from + length, m_doc->characterCount() - 1));
    if (!b0.isValid() || !b1.isValid()) return -1;
    const int erster = b0.blockNumber(), letzter = std::max(erster, b1.blockNumber());
    int zeichen = 0;
    QTextBlock b = b0;
    for (int k = erster; k <= letzter && b.isValid(); ++k, b = b.next()) {
        const uint8_t art = m_e[size_t(k)].art;
        if (!b.isVisible()) {
            if (art & (Sichtbar | Belegt)) b.layout()->clearLayout();
            setzeArt(k, 0);
            setzeNatur(k, 0);
            m_hoehen.setzen(k, 0);
        } else {
            if (art & Belegt) b.layout()->clearLayout();
            setzeArt(k, Sichtbar);
            setzeNatur(k, 0);
            if (!(art & Sichtbar)) m_hoehen.setzen(k, schaetzen(b, k));
        }
        zeichen += b.length();
    }
    if (zeichen <= kKleinZeichen) bereichAuslegen(erster, letzter);
    m_bereichBis = letzter;
    return erster;
}

void SteppedLayout::bereichAuslegen(int von, int bis) {
    QTextBlock b = m_doc->findBlockByNumber(von);
    for (int k = von; k <= bis && b.isValid(); ++k, b = b.next()) {
        if ((m_e[size_t(k)].art & (Sichtbar | Genau)) != Sichtbar) continue;
        hoeheSetzen(k, auslegen(b, k, pufferFuer(k)));
    }
}

//  Breite, Schrift, Tabulator, Umbruch: keine Zeile gilt mehr. Ueber dem Anker bleiben die alten Hoehen als Schaetzung
//  stehen, so ruht die oberste Zeile; darunter wird aus der Textbreite geschaetzt. Ohne Umbruch aendert die Breite
//  weder Hoehen noch Zeilenbreiten der Texte: die bleiben exakt, nur die Zeilen gehen.
int SteppedLayout::vorgabeGeaendert(const Vorgabe& neu) {
    const Vorgabe alt = m_vorgabe;
    const bool nurBreite = alt.gleichBisAufBreite(neu);
    const bool geometrieBleibt = nurBreite && neu.option.wrapMode() == QTextOption::NoWrap;
    const bool textBreiteNeu = !(alt.schrift == neu.schrift)
                               || alt.option.tabStopDistance() != neu.option.tabStopDistance();
    if (alt.breite != neu.breite || alt.ohneBreite != neu.ohneBreite) m_letzteBreite.start();
    //  Mehrere Aenderungen ohne Bewegung dazwischen (ein Zug, -1 und zurueck) halten denselben Block.
    const bool halten = m_halteAnker >= 0 && m_halteAnker < int(m_e.size()) && (m_e[size_t(m_halteAnker)].art & Sichtbar);
    const int oben = ankerBlock();
    const int anker = halten ? m_halteAnker : oben;
    const int bewahren = std::max(anker, oben);
    m_obenVorher = oben;
    m_vorgabe = neu;
    const QFontMetricsF fm(neu.schrift);
    m_zeilenHoehe = (fest(fm.ascent()) + fest(fm.descent()) + std::max(0, fest(fm.leading())) + 63) & ~63;

    const int n = int(m_e.size());
    int belegt = 0;
    for (const Eintrag& e : m_e) belegt += (e.art & Belegt) != 0;
    const bool durchlaufen = textBreiteNeu || belegt > n / 16;
    if (!durchlaufen) {
        for (int k = 0; k < n; ++k)
            if (m_e[size_t(k)].art & Belegt) m_doc->findBlockByNumber(k).layout()->clearLayout();
    }
    std::vector<int32_t> h(size_t(n), 0);
    const Schaetzung s = schaetzung();
    m_offen = m_ungeom = m_abgeben = 0;
    QTextBlock b = durchlaufen ? m_doc->begin() : QTextBlock();
    for (int k = 0; k < n; ++k) {
        Eintrag& e = m_e[size_t(k)];
        if (durchlaufen) {
            if (e.art & Belegt) b.layout()->clearLayout();
            if (textBreiteNeu) e.textBreite = -1;
        }
        uint8_t art = e.art & Sichtbar;
        if (art && nurBreite) art |= e.art & Geformt;
        if (art) {
            if (geometrieBleibt && (e.art & Geometrie)) {
                art |= Geometrie;
                h[size_t(k)] = m_hoehen.hoehe(k);
            } else {
                e.natur = 0;
                if (k < bewahren) h[size_t(k)] = m_hoehen.hoehe(k);
                else if (e.textBreite >= 0) h[size_t(k)] = s(e.textBreite);
                else h[size_t(k)] = schaetzen(durchlaufen ? b : m_doc->findBlockByNumber(k), k);
            }
        } else {
            e.natur = 0;
        }
        e.art = art;
        zaehlen(art, 1);
        if (durchlaufen) b = b.next();
    }
    m_hoehen.assign(std::move(h));
    m_maxNaturAlt = true;
    m_suchAb = 0;
    m_w0 = m_w1 = -1;
    return anker;
}

void SteppedLayout::alleAuslegen(const std::atomic<bool>* abbruch) {
    const int n = int(m_e.size());
    int k = m_suchAb;
    QTextBlock b = m_doc->findBlockByNumber(k);
    for (int i = 0; k < n && b.isValid(); ++k, b = b.next(), ++i) {
        if (abbruch && (i & 255) == 255 && abbruch->load(std::memory_order_relaxed)) {
            m_suchAb = k;
            return;
        }
        if ((m_e[size_t(k)].art & (Sichtbar | Genau)) != Sichtbar) continue;
        hoeheSetzen(k, auslegen(b, k, false));
    }
    m_suchAb = fertig() ? n : 0;
}

void SteppedLayout::documentChanged(int from, int oldLength, int length) {
    //  Qt legt den Wurzelrahmen erst auf Anfrage an, sein eigenes Layout hier. Fehlt er, baut ihn der Render-Faden
    //  (OpenGL) beim Zeichnen ohne Elternteil und stuerzt in `QTextFrame::begin`.
    (void)m_doc->rootFrame();
    //  Faerbt der Highlighter waehrend `contentsChange` um, vereinigt Qt beide Bereiche: dann zaehlt der hier gemeldete.
    const bool vollMuster = from == 0 && oldLength == 0 && length == m_doc->characterCount();
    const bool inhalt = m_inhaltKommt || (!vollMuster && oldLength != length);
    m_inhaltKommt = false;
    const int64_t gesamtVorher = m_hoehen.gesamt();
    m_bereichBis = -1;
    const Vorgabe neu = vorgabeJetzt();
    const bool vorgabeNeu = !(neu.gleichBisAufBreite(m_vorgabe) && neu.breite == m_vorgabe.breite);
    m_inArbeit = true;
    int erster = -1, gehalten = -1;
    if (inhalt) erster = inhaltGeaendert(from, length, !vorgabeNeu);
    if (vorgabeNeu) {
        //  Gehalten wird der Block, der vor der Aenderung oben stand, auch wenn die Sicht jetzt in einem anderen beginnt.
        gehalten = vorgabeGeaendert(neu);
        erster = 0;
    } else if (!inhalt) {
        if (oldLength == length) {
            erster = bereichGeaendert(from, length);
        } else if (m_doc->blockCount() != int(m_e.size())) {
            allesNeu();
            erster = 0;
        } else {
            Q_ASSERT(vollMuster);
            //  Dieselbe Vorgabe noch einmal gesetzt (Qt meldet dann das ganze Dokument): nichts zu tun.
            m_inArbeit = false;
            return;
        }
    }
    const int anker = gehalten >= 0 ? gehalten : ankerBlock();
    const int64_t ankerY = anker >= 0 ? m_hoehen.summeBis(anker) : 0;
    verfolgen(anker, gehalten >= 0 ? m_obenVorher : anker);
    //  Ohne Umbruch braucht die Ansicht die breiteste Zeile des ganzen Dokuments.
    if (m_vorgabe.option.wrapMode() == QTextOption::NoWrap && m_ungeom > 0) alleAuslegen(nullptr);
    fensterSichern(anker);
    m_halteAnker = gehalten;
    //  Blieb die Hoehe gleich, rueckt nichts darunter: wie Qt nur den geaenderten Bereich neu zeichnen lassen.
    const int bis = !vorgabeNeu && m_hoehen.gesamt() == gesamtVorher ? m_bereichBis : -1;
    abschliessen(anker, ankerY, std::max(erster, 0), true, bis);
    if (!vollMuster) emit formatsChanged();
}

void SteppedLayout::abschliessen(int anker, int64_t ankerY, int erster, bool immerMelden, int bis) {
    //  Rueckte der Anker, liegen in der Sicht jetzt andere Bloecke; eine Ansicht, die nicht nachzieht, saehe sonst
    //  Schaetzungen, und deren spaetere Auslegung wuerde erst nach der Abfrage gemeldet.
    for (int i = 0; i < 3 && anker >= 0 && anker < int(m_e.size()); ++i) {
        const int64_t vorher = m_hoehen.summeBis(anker);
        if (vorher == ankerY && i == 0) break;
        fensterSichern(ankerBlock());
        if (m_hoehen.summeBis(anker) == vorher) break;
    }
    m_inArbeit = false;
    m_verfolgen = false;
    std::vector<std::pair<int64_t, int64_t>> meldungen;
    laeufeMelden(&meldungen);
    const int64_t um = anker >= 0 && anker < int(m_e.size()) ? m_hoehen.summeBis(anker) - ankerY : 0;
    if (um) m_halteAnker = -1;
    verschiebungenMelden(meldungen);
    if (um) {
        emit update(QRectF(0, 0, kUnendlich, kUnendlich));
    } else if (erster >= 0 && erster < int(m_e.size())) {
        //  Schritte unter der Sicht aendern nichts Sichtbares; die Groesse meldet `melden`.
        const qreal y = yVon(erster);
        const qreal sichtEnde = m_sichtUnten + (m_sichtUnten - m_sichtOben) * kVorlauf;
        const qreal hoehe = bis >= erster && bis < int(m_e.size()) ? yVon(bis) + m_hoehen.hoehe(bis) / 64.0 - y : kUnendlich;
        if (immerMelden || m_sichtUnten < m_sichtOben || y <= sichtEnde) emit update(QRectF(0, y, kUnendlich, hoehe));
    }
    melden();
    taktStarten();
    sichtNachholen();
}

void SteppedLayout::verschiebungenMelden(const std::vector<std::pair<int64_t, int64_t>>& meldungen) {
    m_meldet = true;
    for (const auto& [ab, d] : meldungen) emit verschoben(ab / 64.0, d / 64.0);
    m_meldet = false;
}

void SteppedLayout::sichtNachholen() {
    if (std::exchange(m_sichtOffen, false)) setSicht(m_sichtOben, m_sichtUnten);
}

void SteppedLayout::vollenden(const std::atomic<bool>* abbruch) {
    if (fertig()) return;
    m_inArbeit = true;
    const int anker = ankerBlock();
    const int64_t ankerY = anker >= 0 ? m_hoehen.summeBis(anker) : 0;
    verfolgen(anker, anker);
    alleAuslegen(abbruch);
    fensterSichern(ankerBlock());
    abschliessen(anker, ankerY, 0, false);
}

bool SteppedLayout::schritt(double budgetMs) {
    if (fertig() && m_abgeben == 0) {
        m_takt.stop();
        return false;
    }
    QElapsedTimer t;
    t.start();
    m_inArbeit = true;
    const int anker = ankerBlock();
    const int64_t ankerY = anker >= 0 ? m_hoehen.summeBis(anker) : 0;
    verfolgen(anker, anker);
    const int n = int(m_e.size());
    int erster = -1;
    int k = m_suchAb, bNr = k;
    QTextBlock b = m_doc->findBlockByNumber(k);
    while (k < n) {
        while (k < n && (m_e[size_t(k)].art & (Sichtbar | Genau)) != Sichtbar) ++k;
        if (k >= n) break;
        if (k - bNr < 64) {
            for (; bNr < k; ++bNr) b = b.next();
        } else {
            b = m_doc->findBlockByNumber(k);
            bNr = k;
        }
        const int32_t alt = m_hoehen.hoehe(k);
        const int32_t neu = auslegen(b, k, false);
        if (neu != alt) {
            hoeheSetzen(k, neu);
            if (anker >= 0 && k < anker) auffangenUnten(k, int64_t(neu) - alt, anker);
            if (erster < 0) erster = k;
        }
        ++k;
        if (t.nsecsElapsed() >= budgetMs * 1e6) break;
    }
    //  Am Ende ohne Fund, aber Bloecke offen: die Suchmarke ging verloren, naechster Schritt sucht von vorn.
    m_suchAb = k >= n && !fertig() ? 0 : k;
    if (fertig() && m_abgeben > 0) {
        QTextBlock a = m_doc->begin();
        for (int j = 0; j < n && a.isValid() && m_abgeben > 0 && t.nsecsElapsed() < budgetMs * 1e6; ++j, a = a.next())
            if (m_e[size_t(j)].art & Abgeben) auslegen(a, j, false);
    }
    abschliessen(anker, ankerY, erster, false);
    if (fertig() && m_abgeben == 0) m_takt.stop();
    return !fertig();
}

void SteppedLayout::setSicht(qreal oben, qreal unten) {
    m_halteAnker = -1;
    m_sichtOben = oben;
    m_sichtUnten = unten;
    if (m_inArbeit) return;
    //  Mitten in den Meldungen legte ein Auslegen die Hoehen um, und die restlichen Meldungen stimmten nicht mehr.
    if (m_meldet) {
        m_sichtOffen = true;
        return;
    }
    m_inArbeit = true;
    const int anker = ankerBlock();
    const int64_t ankerY = anker >= 0 ? m_hoehen.summeBis(anker) : 0;
    verfolgen(anker, anker);
    fensterSichern(ankerBlock());
    abschliessen(anker, ankerY, -1, false);
}

void SteppedLayout::setAnzeige(QObject* textItem) { m_anzeige = textItem; }

void SteppedLayout::taktStarten() {
    //  Nur im Hauptfaden: Pool-Faeden haben einen Verteiler, aber keine Schleife. Der Ladefaden reicht das Layout
    //  begonnen weiter, die Schritte starten nach dem Umzug (`ThreadChange`).
    const QCoreApplication* app = QCoreApplication::instance();
    if ((fertig() && m_abgeben == 0 && !m_vorlaufOffen) || m_takt.isActive() || !app || thread() != app->thread()
        || thread() != QThread::currentThread() || !QAbstractEventDispatcher::instance())
        return;
    m_takt.start(kTaktMs, this);
}

//  Jede ausgelegte Zeile haelt die zuletzt benutzte Schrift; die eines Ladefadens stirbt mit dessen Schriftzwischenspeicher
//  und das naechste Formen im GUI-Faden stuerzte ab. `setFont` leert nur diesen Griff, die Zeilen bleiben.
bool SteppedLayout::event(QEvent* e) {
    if (e->type() == QEvent::ThreadChange) {
        //  Kommt noch im alten Faden; der Aufruf zieht mit dem Objekt um und startet die Schritte im neuen.
        m_takt.stop();
        QMetaObject::invokeMethod(this, [this] { taktStarten(); }, Qt::QueuedConnection);
        QTextBlock b = m_doc->begin();
        for (size_t k = 0; k < m_e.size() && b.isValid(); ++k, b = b.next()) {
            if (m_e[k].art & Belegt) b.layout()->setFont(b.layout()->font());
            m_e[k].art &= uint8_t(~Geformt);
        }
    }
    return QAbstractTextDocumentLayout::event(e);
}

void SteppedLayout::timerEvent(QTimerEvent* e) {
    if (e->timerId() != m_takt.timerId()) {
        QAbstractTextDocumentLayout::timerEvent(e);
        return;
    }
    if (fertig() && m_abgeben == 0 && !m_vorlaufOffen) m_takt.stop();
    else if (!m_letzteBreite.isValid() || m_letzteBreite.elapsed() >= kRuheMs) {
        if (m_vorlaufOffen) vorlaufNachholen();
        else schritt(kBudgetMs);
    }
}

void SteppedLayout::vorlaufNachholen() {
    if (m_inArbeit) return;
    m_inArbeit = true;
    const int anker = ankerBlock();
    const int64_t ankerY = anker >= 0 ? m_hoehen.summeBis(anker) : 0;
    verfolgen(anker, anker);
    fensterSichern(anker);
    abschliessen(anker, ankerY, -1, false);
}

void SteppedLayout::melden() {
    const QSizeF s = documentSize();
    if (s == m_gemeldet) return;
    m_gemeldet = s;
    emit documentSizeChanged(s);
    //  Spaeter: die Meldung kommt oft aus `updateSize` selbst (Breite gesetzt), dann misst sie ohnehin.
    if (m_anzeige) QMetaObject::invokeMethod(m_anzeige, "updateSize", Qt::QueuedConnection);
}

QRectF SteppedLayout::blockBoundingRect(const QTextBlock& block) const {
    if (!block.isValid() || block.document() != m_doc || !block.isVisible()) return {};
    const int k = block.blockNumber();
    if (k < 0 || k >= int(m_e.size())) return {};
    //  Qts TextEdit fragt beim Rollen jeden Block vom Anfang bis zur Sicht ab: ausserhalb des Fensters nur schaetzen.
    if (!(m_e[size_t(k)].art & Genau) && imFensterbereich(k)) const_cast<SteppedLayout*>(this)->abrufen(block, k);
    if (!(m_e[size_t(k)].art & Genau)) return schaetzRechteck(k);
    QTextLayout* tl = block.layout();
    const QPointF lage(m_vorgabe.rand / 64.0, yVon(k));
    if (tl->position() != lage) tl->setPosition(lage);
    return tl->boundingRect().translated(lage);
}

//  Wie Qts Treffertest, nur trifft er nie einen verborgenen Block: Qt trifft ihn an seiner letzten Lage, die bei
//  Schritten nur geschaetzt war; so haengt das Ergebnis allein an den sichtbaren Bloecken, nicht am Auslegeverlauf.
int SteppedLayout::hitTest(const QPointF& punkt, Qt::HitTestAccuracy genauigkeit) const {
    auto* self = const_cast<SteppedLayout*>(this);
    const int n = int(m_e.size());
    const int32_t py = fest(punkt.y());
    const QPointF p(fest(punkt.x()) / 64.0, py / 64.0);
    const int64_t t = int64_t(py) - m_vorgabe.rand;
    int innen = -1, k = n;
    for (int runde = 0; runde < 4; ++runde) {
        k = m_hoehen.blockBei(t - 1);
        while (k < n && !(m_e[size_t(k)].art & Sichtbar)) ++k;
        if (k < n && m_hoehen.summeBis(k) <= t) {
            if (!(m_e[size_t(k)].art & Genau) && runde < 3) {
                self->abrufen(m_doc->findBlockByNumber(k), k);
                continue;
            }
            innen = k;
        }
        break;
    }
    const int letzte = m_doc->characterCount() - 1;
    if (innen < 0) {
        if (genauigkeit == Qt::ExactHit) return -1;
        //  Unter dem Text: Ende des letzten sichtbaren Blocks, darueber: Anfang des ersten; gefaltete Enden zaehlen nicht.
        int j = k >= n ? n - 1 : 0;
        const int schritt = k >= n ? -1 : 1;
        while (j >= 0 && j < n && !(m_e[size_t(j)].art & Sichtbar)) j += schritt;
        if (j < 0 || j >= n) return 0;
        const QTextBlock b = m_doc->findBlockByNumber(j);
        return std::clamp(k >= n ? b.position() + b.length() - 1 : b.position(), 0, letzte);
    }
    const QTextBlock b = m_doc->findBlockByNumber(innen);
    QTextLayout* tl = b.layout();
    bool exakt = false;
    int off = 0;
    if (m_e[size_t(innen)].art & Genau) {
        const QPointF lage(m_vorgabe.rand / 64.0, yVon(innen));
        if (tl->position() != lage) tl->setPosition(lage);
        const QPointF q = p - lage;
        for (int i = 0; i < tl->lineCount(); ++i) {
            const QTextLine z = tl->lineAt(i);
            const QRectF r = z.naturalTextRect();
            if (r.top() > q.y()) {
                off = std::min(off, z.textStart());
            } else if (r.bottom() <= q.y()) {
                off = std::max(off, z.textStart() + z.textLength());
            } else {
                exakt = r.left() <= q.x() && r.right() >= q.x();
                off = z.xToCursor(q.x(), genauigkeit == Qt::ExactHit ? QTextLine::CursorOnCharacter
                                                                      : QTextLine::CursorBetweenCharacters);
                break;
            }
        }
    }
    if (genauigkeit == Qt::ExactHit && !exakt) return -1;
    return std::clamp(b.position() + off, 0, letzte + int(tl->preeditAreaText().size()));
}

void SteppedLayout::draw(QPainter* painter, const PaintContext& context) {
    const QRectF clip = context.clip.isValid() ? context.clip : QRectF(0, 0, kUnendlich, kUnendlich);
    int k = m_hoehen.blockBei(std::max<int64_t>(0, int64_t(fest(clip.top())) - m_vorgabe.rand));
    painter->setPen(context.palette.color(QPalette::Text));
    for (QTextBlock b = m_doc->findBlockByNumber(k); b.isValid(); b = b.next(), ++k) {
        if (!b.isVisible()) continue;
        if (!(m_e[size_t(k)].art & Genau)) abrufen(b, k);
        const QRectF r = blockBoundingRect(b);
        if (r.top() > clip.bottom()) break;
        QList<QTextLayout::FormatRange> auswahl;
        for (const Selection& s : context.selections) {
            const int a = std::max(0, s.cursor.selectionStart() - b.position());
            const int e = std::min(b.length(), s.cursor.selectionEnd() - b.position());
            if (e > a) auswahl.append({a, e - a, s.format});
        }
        b.layout()->draw(painter, QPointF(), auswahl, clip);
        if (context.cursorPosition >= b.position() && context.cursorPosition < b.position() + b.length())
            b.layout()->drawCursor(painter, QPointF(), context.cursorPosition - b.position());
    }
}

}  // namespace mg::editor
