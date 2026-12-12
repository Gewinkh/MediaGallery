#include "editor/MermaidDiagramm.h"

#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QTextLayout>
#include <algorithm>
#include <climits>
#include <limits>
#include <cmath>
#include <numeric>
#include <string>

namespace mg::editor::mmd {

namespace {

// ---------------------------------------------------------------- Zerleger

bool istIdZeichen(QChar c) { return c.isLetterOrNumber() || c == u'_'; }

void leerUeberspringen(QStringView s, qsizetype& i) {
    while (i < s.size() && s[i].isSpace()) ++i;
}

// `<b>`/`<i>` als Nichtzeichen U+FDD0..FDD3 (fett an/aus, kursiv an/aus): stehen in keinem Text, setzeText macht
// daraus Formatbereiche.
constexpr char16_t kFettAn = 0xFDD0, kFettAus = 0xFDD1, kKursivAn = 0xFDD2, kKursivAus = 0xFDD3;
bool istMarke(QChar c) { return c.unicode() >= kFettAn && c.unicode() <= kKursivAus; }

char16_t marke(QStringView tag) {
    const bool zu = tag.startsWith(u'/');
    if (zu) tag = tag.mid(1);
    const auto ist = [&](QStringView n) { return tag.compare(n, Qt::CaseInsensitive) == 0; };
    if (ist(u"b") || ist(u"strong")) return zu ? kFettAus : kFettAn;
    if (ist(u"i") || ist(u"em")) return zu ? kKursivAus : kKursivAn;
    return 0;
}

// Beschriftung: Anfuehrungszeichen weg, `<br>` als Zeilenwechsel, `<b>`/`<i>` als Marken, Mermaids `#quot;`-Entitaeten.
QString beschriftung(QStringView roh) {
    QStringView t = roh.trimmed();
    if (t.size() >= 2 && t.front() == u'"' && t.back() == u'"') t = t.mid(1, t.size() - 2);
    QString r;
    r.reserve(t.size());
    for (qsizetype i = 0; i < t.size(); ++i) {
        if (t[i] == u'<' && t.mid(i, 3).compare(u"<br", Qt::CaseInsensitive) == 0) {
            const qsizetype zu = t.indexOf(u'>', i);
            if (zu > 0 && t.mid(i + 3, zu - i - 3).trimmed().toString().remove(u'/').isEmpty()) {
                r += QChar::LineSeparator;
                i = zu;
                continue;
            }
        }
        if (t[i] == u'<') {
            const qsizetype zu = t.indexOf(u'>', i);
            if (zu > i && zu - i <= 9) {
                if (const char16_t m = marke(t.mid(i + 1, zu - i - 1).trimmed())) {
                    r += QChar(m);
                    i = zu;
                    continue;
                }
            }
        }
        if (t[i] == u'#') {
            const qsizetype zu = t.indexOf(u';', i);
            if (zu > i + 1 && zu - i <= 8) {
                const QStringView name = t.mid(i + 1, zu - i - 1);
                char32_t z = 0;
                bool ok = false;
                if (name == u"quot") z = u'"', ok = true;
                else if (name == u"amp") z = u'&', ok = true;
                else if (name == u"lt") z = u'<', ok = true;
                else if (name == u"gt") z = u'>', ok = true;
                else z = name.toUInt(&ok);
                if (ok && z > 0 && z <= 0x10FFFF && !(z >= 0xD800 && z <= 0xDFFF) && !(z >= 0xFDD0 && z <= 0xFDEF)) {
                    r += QString::fromUcs4(&z, 1);
                    i = zu;
                    continue;
                }
            }
        }
        if (istMarke(t[i])) continue;
        r += t[i] == u'\n' ? QChar(QChar::LineSeparator) : t[i];
    }
    r = r.trimmed();
    //  `<b></b>` allein ist keine Beschriftung: sonst bekaeme die Kante eine leere Unterlage.
    if (std::all_of(r.cbegin(), r.cend(), [](QChar c) { return istMarke(c) || c.isSpace(); })) return {};
    return r;
}

// Text ohne Marken; formate (falls gegeben) bekommt je Lauf gleicher Auszeichnung einen Bereich.
QString ohneMarken(const QString& roh, QList<QTextLayout::FormatRange>* formate = nullptr) {
    if (std::none_of(roh.cbegin(), roh.cend(), istMarke)) return roh;
    QString t;
    t.reserve(roh.size());
    int fett = 0, kursiv = 0, laufStil = 0;
    qsizetype laufAnfang = 0;
    const auto schliesse = [&] {
        if (!formate || laufStil == 0 || t.size() == laufAnfang) return;
        QTextLayout::FormatRange b;
        b.start = int(laufAnfang);
        b.length = int(t.size() - laufAnfang);
        if (laufStil & 1) b.format.setFontWeight(QFont::Bold);
        if (laufStil & 2) b.format.setFontItalic(true);
        formate->append(b);
    };
    for (const QChar c : roh) {
        switch (c.unicode()) {
        case kFettAn: ++fett; break;
        case kFettAus: fett = std::max(0, fett - 1); break;
        case kKursivAn: ++kursiv; break;
        case kKursivAus: kursiv = std::max(0, kursiv - 1); break;
        default: {
            const int stil = (fett > 0 ? 1 : 0) | (kursiv > 0 ? 2 : 0);
            if (stil != laufStil) {
                schliesse();
                laufStil = stil;
                laufAnfang = t.size();
            }
            t += c;
        }
        }
    }
    schliesse();
    return t;
}

struct FormMuster {
    const char16_t* auf;
    const char16_t* zu;
    Form form;
};
// Laengste Oeffner zuerst: `((` vor `(`, `[(` vor `[`.
constexpr FormMuster kFormen[] = {
    {u"(((", u")))", Form::Kreis},  {u"((", u"))", Form::Kreis},         {u"([", u"])", Form::Stadion},
    {u"[[", u"]]", Form::Unterprogramm}, {u"[(", u")]", Form::Zylinder}, {u"{{", u"}}", Form::Sechseck},
    {u"[/", u"/]", Form::SchiefRechts},  {u"[\\", u"\\]", Form::SchiefLinks},
    {u"[", u"]", Form::Rechteck},   {u"(", u")", Form::Rund},            {u"{", u"}", Form::Raute},
    {u">", u"]", Form::Fahne},
};

class Zerleger {
public:
    explicit Zerleger(Diagramm& d) : m_d(d) {}
    bool anweisung(QStringView s);
    bool abschliessen();

private:
    int knoten(QStringView id);
    bool leseKnoten(QStringView s, qsizetype& i, int& k);
    bool leseGruppe(QStringView s, qsizetype& i, std::vector<int>& g);
    bool leseVerbindung(QStringView s, qsizetype& i, Kante& k);
    bool leseUntergruppe(QStringView rest);

    Diagramm& m_d;
    QHash<QString, int> m_knoten;
    std::vector<bool> m_definiert;
    std::vector<int> m_stapel;
    int m_anonym = 0;
};

int Zerleger::knoten(QStringView id) {
    const QString name = id.toString();
    const auto it = m_knoten.constFind(name);
    if (it != m_knoten.constEnd()) return *it;
    if (int(m_d.knoten.size()) >= kMaxKnoten) return -1;
    m_d.knoten.push_back({name, name, {}, -1, Form::Rechteck});
    m_definiert.push_back(false);
    m_knoten.insert(name, int(m_d.knoten.size()) - 1);
    return int(m_d.knoten.size()) - 1;
}

bool Zerleger::leseKnoten(QStringView s, qsizetype& i, int& k) {
    const qsizetype start = i;
    while (i < s.size()) {
        if (istIdZeichen(s[i])) ++i;
        //  Bindestrich nur zwischen Namenszeichen: `a-b` ist ein Name, `a-->b` eine Kante.
        else if (s[i] == u'-' && i > start && i + 1 < s.size() && istIdZeichen(s[i + 1])) ++i;
        else break;
    }
    if (i == start) return false;
    k = knoten(s.mid(start, i - start));
    if (k < 0) return false;
    bool definiertHier = false;
    for (const FormMuster& f : kFormen) {
        const QStringView auf(f.auf);
        if (!s.mid(i).startsWith(auf)) continue;
        qsizetype j = i + auf.size();
        qsizetype ende = -1;
        Form form = f.form;
        const auto schliesser = [&](qsizetype ab) -> qsizetype {
            if (form == Form::SchiefRechts || form == Form::SchiefLinks) {
                //  `[/ \]` und `[\ /]` sind Trapeze: der Schliesser entscheidet die Form.
                const qsizetype a = s.indexOf(u"/]", ab), b = s.indexOf(u"\\]", ab);
                if (a < 0 && b < 0) return -1;
                const bool schraeg = b < 0 || (a >= 0 && a < b);
                if (form == Form::SchiefRechts) form = schraeg ? Form::SchiefRechts : Form::Trapez;
                else form = schraeg ? Form::TrapezKopf : Form::SchiefLinks;
                return schraeg ? a : b;
            }
            return s.indexOf(QStringView(f.zu), ab);
        };
        qsizetype t = j;
        leerUeberspringen(s, t);
        QStringView roh;
        if (t < s.size() && s[t] == u'"') {
            const qsizetype q = s.indexOf(u'"', t + 1);
            if (q < 0) return false;
            roh = s.mid(t, q - t + 1);
            qsizetype n = q + 1;
            leerUeberspringen(s, n);
            ende = schliesser(n);
            if (ende != n) return false;
        } else {
            ende = schliesser(j);
            if (ende < 0) return false;
            roh = s.mid(j, ende - j);
        }
        m_d.knoten[k].text = beschriftung(roh);
        m_d.knoten[k].form = form;
        m_definiert[k] = true;
        definiertHier = true;
        i = ende + QStringView(f.zu).size();
        break;
    }
    if (s.mid(i).startsWith(u":::")) {
        i += 3;
        while (i < s.size() && (istIdZeichen(s[i]) || s[i] == u'-')) ++i;
    }
    //  Die Gruppe, in der ein Knoten seine Beschriftung bekommt, behaelt ihn; ein blosses Nennen nur ohne Gruppe.
    if (!m_stapel.empty() && (m_d.knoten[k].gruppe < 0 || definiertHier)) m_d.knoten[k].gruppe = m_stapel.back();
    return true;
}

bool Zerleger::leseGruppe(QStringView s, qsizetype& i, std::vector<int>& g) {
    int k = 0;
    if (!leseKnoten(s, i, k)) return false;
    g.push_back(k);
    for (;;) {
        qsizetype j = i;
        leerUeberspringen(s, j);
        if (j >= s.size() || s[j] != u'&') return true;
        ++j;
        leerUeberspringen(s, j);
        if (!leseKnoten(s, j, k)) return false;
        g.push_back(k);
        i = j;
    }
}

bool Zerleger::leseVerbindung(QStringView s, qsizetype& i, Kante& k) {
    const auto an = [&](qsizetype j) { return j < s.size() ? s[j] : QChar(); };
    const auto lauf = [&](qsizetype j, QChar c) {
        qsizetype n = 0;
        while (an(j + n) == c) ++n;
        return n;
    };
    qsizetype j = i;
    const auto spitze = [&]() {
        if (an(j) == u'>') { ++j; return Spitze::Pfeil; }
        if ((an(j) == u'x' || an(j) == u'o') && (j + 1 >= s.size() || s[j + 1].isSpace())) {
            const Spitze sp = an(j) == u'x' ? Spitze::Kreuz : Spitze::Kreis;
            ++j;
            return sp;
        }
        return Spitze::Keine;
    };
    k = Kante{};
    k.ende = Spitze::Keine;
    if (an(j) == u'<') {
        k.anfang = Spitze::Pfeil;
        ++j;
    } else if ((an(j) == u'x' || an(j) == u'o') && (an(j + 1) == u'-' || an(j + 1) == u'=')) {
        k.anfang = an(j) == u'x' ? Spitze::Kreuz : Spitze::Kreis;
        ++j;
    }
    const QChar c = an(j);
    if (c == u'~') {
        const qsizetype n = lauf(j, c);
        if (n < 3) return false;
        k.strich = Strich::Unsichtbar;
        k.laenge = quint8(std::min<qsizetype>(n - 2, 8));
        i = j + n;
        return true;
    }
    if (c != u'-' && c != u'=') return false;
    const bool dick = c == u'=';
    qsizetype n = lauf(j, c);
    j += n;
    qsizetype laenge = 1;
    if (!dick && an(j) == u'.') {
        k.strich = Strich::Punkte;
        const qsizetype punkte = lauf(j, u'.');
        j += punkte;
        if (n == 1 && punkte == 1 && an(j).isSpace()) {
            const qsizetype zu = s.indexOf(u".-", j);
            if (zu < 0) return false;
            k.text = beschriftung(s.mid(j, zu - j));
            j = zu + 1;
        } else {
            laenge = punkte;
        }
        const qsizetype striche = lauf(j, u'-');
        if (n != 1 || striche < 1) return false;
        j += striche;
        k.ende = spitze();
    } else {
        k.strich = dick ? Strich::Dick : Strich::Voll;
        if (n == 2 && an(j).isSpace()) {
            //  `-- text -->`: der Text endet am naechsten Doppelstrich.
            qsizetype zu = j;
            while (zu + 1 < s.size() && !(s[zu] == c && s[zu + 1] == c)) ++zu;
            if (zu + 1 >= s.size()) return false;
            k.text = beschriftung(s.mid(j, zu - j));
            j = zu;
            n = lauf(j, c);
            j += n;
        }
        k.ende = spitze();
        if (n < 2 || (k.ende == Spitze::Keine && n < 3)) return false;
        laenge = n - (k.ende == Spitze::Keine ? 3 : 2) + 1;
    }
    k.laenge = quint8(std::clamp<qsizetype>(laenge, 1, 8));
    qsizetype p = j;
    leerUeberspringen(s, p);
    if (an(p) == u'|') {
        const qsizetype zu = s.indexOf(u'|', p + 1);
        if (zu < 0) return false;
        k.text = beschriftung(s.mid(p + 1, zu - p - 1));
        j = zu + 1;
    }
    i = j;
    return true;
}

bool Zerleger::leseUntergruppe(QStringView rest) {
    Gruppe g;
    g.eltern = m_stapel.empty() ? -1 : m_stapel.back();
    rest = rest.trimmed();
    if (rest.isEmpty() || rest.front() == u'"') {
        g.id = QStringLiteral("\x01subgraph%1").arg(m_anonym++);
        g.titel = beschriftung(rest);
    } else {
        qsizetype i = 0;
        while (i < rest.size() && !rest[i].isSpace() && rest[i] != u'[') ++i;
        if (i < rest.size() && rest[i] == u'[') {
            const qsizetype zu = rest.lastIndexOf(u']');
            if (zu < i) return false;
            g.id = rest.left(i).toString();
            g.titel = beschriftung(rest.mid(i + 1, zu - i - 1));
        } else {
            g.id = rest.toString();
            g.titel = beschriftung(rest);
        }
    }
    if (int(m_d.gruppen.size()) >= kMaxKnoten) return false;
    m_d.gruppen.push_back(std::move(g));
    m_stapel.push_back(int(m_d.gruppen.size()) - 1);
    return true;
}

bool istWort(QStringView s, QStringView wort) {
    return s.startsWith(wort) && (s.size() == wort.size() || s[wort.size()].isSpace());
}

bool Zerleger::anweisung(QStringView s) {
    s = s.trimmed();
    if (s.isEmpty() || s.startsWith(u"%%")) return true;
    if (istWort(s, u"subgraph")) return leseUntergruppe(s.mid(8));
    if (s == u"end") {
        if (m_stapel.empty()) return false;
        m_stapel.pop_back();
        return true;
    }
    for (const char16_t* w : {u"direction", u"classDef", u"class", u"style", u"linkStyle", u"click", u"accTitle",
                              u"accDescr"})
        if (istWort(s, w) || (s.startsWith(w) && s.size() > qsizetype(std::char_traits<char16_t>::length(w))
                              && s[std::char_traits<char16_t>::length(w)] == u':'))
            return true;
    qsizetype i = 0;
    std::vector<int> links, rechts;
    if (!leseGruppe(s, i, links)) return false;
    leerUeberspringen(s, i);
    while (i < s.size()) {
        Kante k;
        if (!leseVerbindung(s, i, k)) return false;
        leerUeberspringen(s, i);
        if (!leseGruppe(s, i, rechts)) return false;
        leerUeberspringen(s, i);
        for (const int a : links)
            for (const int b : rechts) {
                if (int(m_d.kanten.size()) >= kMaxKanten) return false;
                k.von = a;
                k.nach = b;
                m_d.kanten.push_back(k);
            }
        links.swap(rechts);
        rechts.clear();
    }
    return true;
}

// Ein Name, der eine Untergruppe meint, ist kein Knoten: Kanten dorthin enden am Kasten. `alsGruppe(k, g)` entscheidet.
template <typename F>
void namenAlsGruppen(Diagramm& d, F&& alsGruppe) {
    QHash<QString, int> gruppe;
    for (int g = 0; g < int(d.gruppen.size()); ++g) gruppe.insert(d.gruppen[g].id, g);
    std::vector<int> neu(d.knoten.size());
    std::vector<Knoten> bleiben;
    bleiben.reserve(d.knoten.size());
    for (size_t k = 0; k < d.knoten.size(); ++k) {
        const auto it = gruppe.constFind(d.knoten[k].id);
        if (it != gruppe.constEnd() && alsGruppe(k, *it)) {
            neu[k] = -(*it + 1);
        } else {
            neu[k] = int(bleiben.size());
            bleiben.push_back(std::move(d.knoten[k]));
        }
    }
    d.knoten = std::move(bleiben);
    for (Kante& k : d.kanten) {
        k.von = k.von >= 0 ? neu[size_t(k.von)] : k.von;
        k.nach = k.nach >= 0 ? neu[size_t(k.nach)] : k.nach;
    }
}

bool Zerleger::abschliessen() {
    if (!m_stapel.empty()) return false;
    namenAlsGruppen(m_d, [&](size_t k, int) { return !m_definiert[k]; });
    return !m_d.knoten.empty() || !m_d.gruppen.empty();
}

// Anweisungen trennt die Zeile oder ein `;` ausserhalb von Anfuehrungszeichen und Klammern.
template <typename F>
bool jedeAnweisung(QStringView zeile, F&& f) {
    int tiefe = 0;
    bool zitat = false;
    qsizetype anfang = 0;
    for (qsizetype i = 0; i < zeile.size(); ++i) {
        const QChar c = zeile[i];
        if (c == u'"') zitat = !zitat;
        else if (zitat) continue;
        else if (c == u'[' || c == u'(' || c == u'{') ++tiefe;
        else if ((c == u']' || c == u')' || c == u'}') && tiefe > 0) --tiefe;
        else if (c == u';' && tiefe == 0) {
            if (!f(zeile.mid(anfang, i - anfang))) return false;
            anfang = i + 1;
        }
    }
    return f(zeile.mid(anfang));
}

// ---------------------------------------------------------------- Text

constexpr qreal kTextBreite = 200;

// Umbruch wie Mermaid bei 200 px; ein laengeres Wort weitet die Zeile bis 400 px, erst darueber bricht es mitten
// im Wort. Auslegen und Zeichnen teilen ihn.
QSizeF setzeText(QTextLayout& tl, const QString& roh, const QFont& f) {
    QList<QTextLayout::FormatRange> formate;
    const QString text = ohneMarken(roh, &formate);
    QFont fettF = f;
    fettF.setBold(true);
    const QFontMetricsF fm(formate.isEmpty() ? f : fettF);
    qreal wort = 0;
    for (const QStringView w : QStringView(text).split(u' ', Qt::SkipEmptyParts))
        wort = std::max(wort, fm.horizontalAdvance(w.toString()));
    const qreal zeile = std::clamp(std::ceil(wort), kTextBreite, 2 * kTextBreite);
    tl.setText(text);
    tl.setFont(f);
    tl.setFormats(formate);
    QTextOption o;
    o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    tl.setTextOption(o);
    tl.setCacheEnabled(true);
    qreal y = 0, breite = 0;
    tl.beginLayout();
    for (QTextLine z = tl.createLine(); z.isValid(); z = tl.createLine()) {
        z.setLineWidth(zeile);
        z.setPosition(QPointF(0, y));
        y += z.height();
        breite = std::max(breite, z.naturalTextWidth());
    }
    tl.endLayout();
    return {std::ceil(breite), std::ceil(y)};
}

QSizeF textGroesse(const QString& text, const QFont& f) {
    QTextLayout tl;
    return setzeText(tl, text, f);
}

// Liegt `r` (Diagrammeinheiten) im Zielbild? Gezoomt oder in Kacheln liegt das meiste ausserhalb; dort spart es das
// Setzen, Formen und Strichzerlegen.
bool sichtbar(const QPainter& p, const QRectF& r) {
    const QPaintDevice* g = p.device();
    return !g || p.worldTransform().mapRect(r).intersects(QRectF(0, 0, g->width(), g->height()));
}

// Gestrichelt selbst zerlegt und durchgezogen gezeichnet: Qts Strichzerleger beginnt das Muster am Rand des Zielbilds
// anders, in Kacheln sassen die Striche versetzt. Abgeflacht nur mit dem Massstab, nicht der Verschiebung der Kachel.
// Ein Strich ist mindestens Muster x 1 Geraetepixel lang wie bei Qt (sonst zehntausende Subpixel-Striche, kaum
// sichtbar); Striche ausserhalb des Ziels entfallen, gezeichnet als Linien (Qts schneller Linienweg statt Pfad).
void ziehe(QPainter& p, const QPainterPath& weg) {
    const QPen stift = p.pen();
    if (stift.style() == Qt::SolidLine || stift.style() == Qt::NoPen) {
        p.drawPath(weg);
        return;
    }
    const QTransform w = p.worldTransform();
    const qreal sx = std::hypot(w.m11(), w.m12()), sy = std::hypot(w.m21(), w.m22());
    if (sx <= 0 || sy <= 0) return;
    const QTransform skala = QTransform::fromScale(sx, sy);
    const QList<qreal> muster = stift.dashPattern();
    if (muster.isEmpty()) return;
    const qreal einheit = std::max<qreal>(std::max<qreal>(stift.widthF(), 1) * sx, 1);
    qreal periode = 0;
    for (const qreal m : muster) periode += m * einheit;
    if (periode <= 0) return;
    //  Ziel in Massstabslage samt Strichbreite; ohne Geraet alles.
    QRectF ziel(-1e300, -1e300, 2e300, 2e300);
    if (const QPaintDevice* g = p.device(); g && w.isInvertible()) {
        const qreal rand = stift.widthF() * std::max(sx, sy) + 2;
        ziel = skala.mapRect(w.inverted().mapRect(QRectF(0, 0, g->width(), g->height())))
                   .adjusted(-rand, -rand, rand, rand);
    }
    const qreal ix = 1 / sx, iy = 1 / sy;
    QList<QLineF> striche;
    for (const QPolygonF& zug : weg.toSubpathPolygons(skala)) {
        qsizetype i = 0;
        qreal rest = muster[0] * einheit;
        bool an = true;
        for (qsizetype k = 0; k + 1 < zug.size(); ++k) {
            QPointF a = zug[k];
            const QPointF b = zug[k + 1];
            qreal l = std::hypot(b.x() - a.x(), b.y() - a.y());
            const bool draussen = std::max(a.x(), b.x()) < ziel.left() || std::min(a.x(), b.x()) > ziel.right()
                                  || std::max(a.y(), b.y()) < ziel.top() || std::min(a.y(), b.y()) > ziel.bottom();
            //  Ganze Perioden enden im selben Musterstand.
            if (draussen && l > periode) l = std::fmod(l, periode);
            const QPointF schrittweise = draussen ? QPointF() : (b - a) / std::max(l, qreal(1e-12));
            while (l > 0) {
                const qreal schritt = std::min(l, rest);
                const QPointF e = a + schrittweise * schritt;
                if (an && !draussen) striche.append(QLineF(a.x() * ix, a.y() * iy, e.x() * ix, e.y() * iy));
                a = e;
                l -= schritt;
                rest -= schritt;
                if (rest <= 1e-9) {
                    i = (i + 1) % muster.size();
                    rest = muster[i] * einheit;
                    an = !an;
                }
            }
        }
    }
    QPen voll = stift;
    voll.setStyle(Qt::SolidLine);
    p.setPen(voll);
    p.drawLines(striche);
    p.setPen(stift);
}

void ziehe(QPainter& p, QPointF a, QPointF b) {
    QPainterPath weg(a);
    weg.lineTo(b);
    ziehe(p, weg);
}

void maleText(QPainter& p, const QString& text, const QFont& f, const QRectF& r) {
    //  Der Satz darf bis 400 breit ueber `r` hinausragen.
    const qreal rand = std::max<qreal>(0, 2 * kTextBreite - r.width()) / 2;
    if (!sichtbar(p, r.adjusted(-rand, -r.height(), rand, r.height()))) return;
    QTextLayout tl;
    const QSizeF g = setzeText(tl, text, f);
    const qreal oben = r.top() + (r.height() - g.height()) / 2;
    for (int i = 0; i < tl.lineCount(); ++i) {
        QTextLine z = tl.lineAt(i);
        z.setPosition(QPointF((g.width() - z.naturalTextWidth()) / 2, z.y()));
    }
    tl.draw(&p, QPointF(r.left() + (r.width() - g.width()) / 2, oben));
}

// ---------------------------------------------------------------- Formen

constexpr qreal kPadX = 22, kPadY = 10;

QSizeF formGroesse(Form form, QSizeF t) {
    const qreal w = t.width() + 2 * kPadX, h = t.height() + 2 * kPadY;
    switch (form) {
    case Form::Unterprogramm: return {w + 16, h};
    case Form::Stadion:       return {w + h / 2, h};
    case Form::Zylinder:      return {w, h + 2 * std::min<qreal>(12, 6 + w / 40)};
    case Form::Kreis: {
        const qreal d = std::ceil(std::hypot(t.width(), t.height())) + 2 * kPadY;
        return {d, d};
    }
    case Form::Sechseck:     return {w + h / 2, h};
    case Form::Fahne:        return {w + h / 2, h};
    case Form::SchiefRechts:
    case Form::SchiefLinks:  return {w + h * 0.4, h};
    case Form::Trapez:
    case Form::TrapezKopf:   return {w + h * 0.8, h};
    case Form::Start:        return {14, 14};
    case Form::Ende:         return {18, 18};
    case Form::Gabel:        return {70, 8};
    case Form::Wahl:         return {28, 28};
    default:                 return {w, h};
    }
}

QPainterPath umriss(Form form, const QRectF& r) {
    QPainterPath p;
    const qreal l = r.left(), o = r.top(), re = r.right(), u = r.bottom(), h = r.height();
    const QPointF m = r.center();
    const auto vieleck = [&](std::initializer_list<QPointF> pt) {
        p.addPolygon(QPolygonF(QList<QPointF>(pt)));
        p.closeSubpath();
    };
    switch (form) {
    //  Entscheidungen sind Kaesten mit Akzentrahmen: eine Raute braucht fuer denselben Text die doppelte Flaeche.
    case Form::Rechteck:
    case Form::Raute:    p.addRoundedRect(r, 6, 6); break;
    case Form::Rund:     p.addRoundedRect(r, 12, 12); break;
    case Form::Stadion:  p.addRoundedRect(r, h / 2, h / 2); break;
    case Form::Kreis:
    case Form::Start:
    case Form::Ende:     p.addEllipse(r); break;
    case Form::Gabel:    p.addRoundedRect(r, 2, 2); break;
    case Form::Wahl:     vieleck({{m.x(), o}, {re, m.y()}, {m.x(), u}, {l, m.y()}}); break;
    case Form::Wolke:
    case Form::Knall: {
        //  Je etwa 30 px Rand ein Bogen (Wolke) oder eine Zacke (Knall), 10 px ueber den inneren Kasten hinaus.
        const QRectF in = r.adjusted(10, 10, -10, -10);
        const int nx = std::max(3, int(in.width() / 30)), ny = std::max(2, int(in.height() / 30));
        const QPointF ecken[] = {in.topLeft(), in.topRight(), in.bottomRight(), in.bottomLeft()};
        const QPointF aussen[] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
        p.moveTo(ecken[0]);
        for (int seite = 0; seite < 4; ++seite) {
            const QPointF a = ecken[seite], b = ecken[(seite + 1) % 4];
            const int n = seite % 2 == 0 ? nx : ny;
            for (int j = 0; j < n; ++j) {
                const QPointF s0 = a + (b - a) * (qreal(j) / n), s1 = a + (b - a) * (qreal(j + 1) / n);
                const QPointF mitte = (s0 + s1) / 2;
                if (form == Form::Wolke) p.quadTo(mitte + aussen[seite] * 20, s1);
                else {
                    p.lineTo(mitte + aussen[seite] * 10);
                    p.lineTo(s1);
                }
            }
        }
        p.closeSubpath();
        break;
    }
    case Form::Sechseck: vieleck({{l + h / 4, o}, {re - h / 4, o}, {re, m.y()}, {re - h / 4, u}, {l + h / 4, u}, {l, m.y()}}); break;
    case Form::Fahne:    vieleck({{l, o}, {re, o}, {re, u}, {l, u}, {l + h / 2, m.y()}}); break;
    case Form::SchiefRechts: vieleck({{l + h * 0.4, o}, {re, o}, {re - h * 0.4, u}, {l, u}}); break;
    case Form::SchiefLinks:  vieleck({{l, o}, {re - h * 0.4, o}, {re, u}, {l + h * 0.4, u}}); break;
    case Form::Trapez:       vieleck({{l + h * 0.4, o}, {re - h * 0.4, o}, {re, u}, {l, u}}); break;
    case Form::TrapezKopf:   vieleck({{l, o}, {re, o}, {re - h * 0.4, u}, {l + h * 0.4, u}}); break;
    case Form::Zylinder: {
        const qreal ry = std::min<qreal>(12, 6 + r.width() / 40);
        const QRectF oben(l, o, r.width(), 2 * ry), unten(l, u - 2 * ry, r.width(), 2 * ry);
        p.moveTo(l, o + ry);
        p.lineTo(l, u - ry);
        p.arcTo(unten, 180, 180);
        p.lineTo(re, o + ry);
        p.arcTo(oben, 0, 180);
        p.closeSubpath();
        break;
    }
    default: p.addRect(r); break;
    }
    return p;
}

// Schnitt der Strecke Mitte -> `nach` mit dem Rand: Pfeilspitzen enden am Umriss.
QPointF randpunkt(Form form, const QRectF& r, QPointF nach) {
    const QPointF m = r.center();
    const qreal dx = nach.x() - m.x(), dy = nach.y() - m.y();
    if (std::abs(dx) < 1e-6 && std::abs(dy) < 1e-6) return m;
    const qreal a = r.width() / 2, b = r.height() / 2;
    qreal t;
    if (form == Form::Kreis || form == Form::Start || form == Form::Ende) t = a / std::hypot(dx, dy);
    else if (form == Form::Wahl) t = 1 / (std::abs(dx) / a + std::abs(dy) / b);
    else t = std::min(std::abs(dx) > 1e-6 ? a / std::abs(dx) : 1e9, std::abs(dy) > 1e-6 ? b / std::abs(dy) : 1e9);
    return t >= 1 ? nach : QPointF(m.x() + dx * t, m.y() + dy * t);
}

// ---------------------------------------------------------------- Lagen-Auslegung einer Ebene

constexpr qreal kKnotenAbstand = 30, kDummyAbstand = 10, kLagenAbstand = 45, kRand = 12, kZeilenBudget = 720;

struct EbenenKante {
    int a, b;        // Ecken der Ebene: Kinder, dann Anschluesse
    int kante;
    int minlen;
    QSizeF text;     // Lagenraum; leer ohne Beschriftung
};

struct EbenenErgebnis {
    std::vector<QPointF> lage;                 // Kinder und Anschluesse, Mitte
    std::vector<std::vector<QPointF>> punkte;  // je Kante die Zwischenpunkte von a nach b
    std::vector<QPointF> textPunkt;
    std::vector<std::pair<double, double>> zeile;   // Kinder und Anschluesse: Ober- und Unterkante ihrer Lage
    std::vector<bool> umgekehrt;
    QSizeF inhalt;
};

// Vereinigt benachbarte Verletzer zu Mittelwerten: kleinste Quadrate unter "nicht fallend".
void isoton(std::vector<double>& q, const std::vector<double>& w) {
    struct Block { double summe, gewicht; size_t anzahl; };
    std::vector<Block> st;
    st.reserve(q.size());
    for (size_t i = 0; i < q.size(); ++i) {
        st.push_back({q[i] * w[i], w[i], 1});
        while (st.size() > 1 && st[st.size() - 2].summe / st[st.size() - 2].gewicht >= st.back().summe / st.back().gewicht) {
            const Block b = st.back();
            st.pop_back();
            st.back().summe += b.summe;
            st.back().gewicht += b.gewicht;
            st.back().anzahl += b.anzahl;
        }
    }
    size_t i = 0;
    for (const Block& b : st)
        for (size_t n = 0; n < b.anzahl; ++n) q[i++] = b.summe / b.gewicht;
}

// Kreuzungen zwischen zwei Lagen: Kanten nach oberer Lage sortiert, Fehlstellungen der unteren gezaehlt.
long kreuzungen(const std::vector<std::pair<int, int>>& kanten, int unten) {
    std::vector<std::pair<int, int>> k = kanten;
    std::sort(k.begin(), k.end());
    std::vector<int> baum(static_cast<size_t>(unten) + 1, 0);
    long n = 0;
    for (size_t i = 0; i < k.size(); ++i) {
        int s = 0;
        for (int j = k[i].second + 1; j > 0; j -= j & -j) s += baum[j];
        n += long(i) - s;
        for (int j = k[i].second + 1; j <= unten; j += j & -j) ++baum[j];
    }
    return n;
}

EbenenErgebnis ebeneAuslegen(const std::vector<QSizeF>& kinder, const std::vector<bool>& anschlussOben,
                             const std::vector<EbenenKante>& kanten) {
    const int n = int(kinder.size()), p = int(anschlussOben.size()), v0 = n + p;
    EbenenErgebnis erg;
    erg.punkte.resize(kanten.size());
    erg.textPunkt.resize(kanten.size());

    //  Kreise brechen (nur zwischen Kindern; Anschluesse liegen fest oben bzw. unten).
    std::vector<bool> umgekehrt(kanten.size(), false);
    {
        std::vector<std::vector<int>> aus(static_cast<size_t>(n));
        for (size_t e = 0; e < kanten.size(); ++e)
            if (kanten[e].a < n && kanten[e].b < n) aus[size_t(kanten[e].a)].push_back(int(e));
        std::vector<quint8> zustand(static_cast<size_t>(n), 0);
        std::vector<std::pair<int, size_t>> st;
        for (int w = 0; w < n; ++w) {
            if (zustand[size_t(w)]) continue;
            st.push_back({w, 0});
            zustand[size_t(w)] = 1;
            while (!st.empty()) {
                auto& [x, i] = st.back();
                if (i < aus[size_t(x)].size()) {
                    const int e = aus[size_t(x)][i++];
                    const int y = kanten[size_t(e)].b;
                    if (zustand[size_t(y)] == 1) umgekehrt[size_t(e)] = true;
                    else if (zustand[size_t(y)] == 0) {
                        zustand[size_t(y)] = 1;
                        st.push_back({y, 0});
                    }
                } else {
                    zustand[size_t(x)] = 2;
                    st.pop_back();
                }
            }
        }
    }
    const auto quelle = [&](size_t e) { return umgekehrt[e] ? kanten[e].b : kanten[e].a; };
    const auto ziel = [&](size_t e) { return umgekehrt[e] ? kanten[e].a : kanten[e].b; };

    //  Lagen: laengster Weg von oben, Quellen danach dicht an ihre Nachfolger.
    std::vector<int> rang(static_cast<size_t>(v0), 0);
    std::vector<int> eingang(static_cast<size_t>(n), 0);
    std::vector<bool> hatEin(static_cast<size_t>(n), false), hatAus(static_cast<size_t>(n), false);
    std::vector<std::vector<int>> nachKind(static_cast<size_t>(n));
    for (size_t e = 0; e < kanten.size(); ++e) {
        const int s = quelle(e), t = ziel(e);
        if (t < n) hatEin[size_t(t)] = true;
        if (s < n) hatAus[size_t(s)] = true;
        if (s < n && t < n) {
            ++eingang[size_t(t)];
            nachKind[size_t(s)].push_back(int(e));
        } else if (s >= n && t < n) {
            rang[size_t(t)] = std::max(rang[size_t(t)], kanten[e].minlen);
        }
    }
    std::vector<int> reihe;
    reihe.reserve(size_t(n));
    for (int w = 0; w < n; ++w)
        if (eingang[size_t(w)] == 0) reihe.push_back(w);
    for (size_t i = 0; i < reihe.size(); ++i)
        for (const int e : nachKind[size_t(reihe[i])]) {
            const int t = ziel(size_t(e));
            rang[size_t(t)] = std::max(rang[size_t(t)], rang[size_t(reihe[i])] + kanten[size_t(e)].minlen);
            if (--eingang[size_t(t)] == 0) reihe.push_back(t);
        }
    for (auto it = reihe.rbegin(); it != reihe.rend(); ++it) {
        const int w = *it;
        if (hatEin[size_t(w)] || nachKind[size_t(w)].empty()) continue;
        int r = INT_MAX;
        for (const int e : nachKind[size_t(w)]) r = std::min(r, rang[size_t(ziel(size_t(e)))] - kanten[size_t(e)].minlen);
        rang[size_t(w)] = r;
    }

    //  Zu breite Lagen umbrechen: nur-Ziele oben, nur-Quellen unten, sonst in Reihenfolge.
    {
        int hoechster = 0;
        for (int w = 0; w < n; ++w) hoechster = std::max(hoechster, rang[size_t(w)]);
        std::vector<std::vector<int>> lagen(static_cast<size_t>(hoechster) + 1);
        for (int w = 0; w < n; ++w) lagen[size_t(rang[size_t(w)])].push_back(w);
        int schub = 0;
        for (size_t r = 0; r < lagen.size(); ++r) {
            auto& l = lagen[r];
            qreal breite = 0;
            for (const int w : l) breite += kinder[size_t(w)].width() + kKnotenAbstand;
            if (breite - kKnotenAbstand <= kZeilenBudget || l.size() < 2) {
                for (const int w : l) rang[size_t(w)] = int(r) + schub;
                continue;
            }
            std::stable_sort(l.begin(), l.end(), [&](int a, int b) {
                const int ka = int(hatAus[size_t(a)]) - int(hatEin[size_t(a)]);
                const int kb = int(hatAus[size_t(b)]) - int(hatEin[size_t(b)]);
                return ka < kb;
            });
            int zeile = 0;
            qreal x = 0;
            for (const int w : l) {
                const qreal b = kinder[size_t(w)].width();
                if (x > 0 && x + b > kZeilenBudget) {
                    ++zeile;
                    x = 0;
                }
                x += b + kKnotenAbstand;
                rang[size_t(w)] = int(r) + schub + zeile;
            }
            schub += zeile;
        }
    }
    int unterster = 0;
    for (int w = 0; w < n; ++w) unterster = std::max(unterster, rang[size_t(w)]);
    for (int a = 0; a < p; ++a) rang[size_t(n + a)] = anschlussOben[size_t(a)] ? 0 : unterster + 1;

    //  Ecken: Kinder, Anschluesse, dann Zwischenpunkte langer Kanten.
    struct Ecke { qreal w, h; int rang; };
    std::vector<Ecke> ecken;
    ecken.reserve(size_t(v0) + kanten.size());
    for (int w = 0; w < n; ++w) ecken.push_back({kinder[size_t(w)].width(), kinder[size_t(w)].height(), rang[size_t(w)]});
    for (int a = 0; a < p; ++a) ecken.push_back({0, 0, rang[size_t(n + a)]});
    std::vector<std::vector<int>> hoch(static_cast<size_t>(v0)), runter(static_cast<size_t>(v0));
    std::vector<std::vector<int>> kette(kanten.size());
    std::vector<int> textEcke(kanten.size(), -1);
    for (size_t e = 0; e < kanten.size(); ++e) {
        const int s = quelle(e), t = ziel(e);
        const int rs = ecken[size_t(s)].rang, rt = ecken[size_t(t)].rang;
        const int mitte = (rs + rt) / 2;
        int vorher = s;
        for (int r = rs + 1; r < rt; ++r) {
            const bool text = !kanten[e].text.isEmpty() && r == mitte;
            ecken.push_back({text ? kanten[e].text.width() : 0, text ? kanten[e].text.height() : 0, r});
            hoch.emplace_back();
            runter.emplace_back();
            const int d = int(ecken.size()) - 1;
            if (text) textEcke[e] = d;
            kette[e].push_back(d);
            runter[size_t(vorher)].push_back(d);
            hoch[size_t(d)].push_back(vorher);
            vorher = d;
        }
        if (rt > rs) {
            runter[size_t(vorher)].push_back(t);
            hoch[size_t(t)].push_back(vorher);
        }
    }
    const int alle = int(ecken.size());
    int lagenZahl = 0;
    for (const Ecke& e : ecken) lagenZahl = std::max(lagenZahl, e.rang + 1);
    std::vector<std::vector<int>> lagen(static_cast<size_t>(lagenZahl));
    for (int v = 0; v < alle; ++v) lagen[size_t(ecken[size_t(v)].rang)].push_back(v);

    //  Reihenfolge: Schwerpunkt-Durchgaenge abwechselnd, die mit den wenigsten Kreuzungen bleibt.
    std::vector<int> stelle(static_cast<size_t>(alle));
    const auto stellenSetzen = [&]() {
        for (const auto& l : lagen)
            for (size_t i = 0; i < l.size(); ++i) stelle[size_t(l[i])] = int(i);
    };
    const auto zaehlen = [&]() {
        long summe = 0;
        std::vector<std::pair<int, int>> k;
        for (size_t r = 0; r + 1 < lagen.size(); ++r) {
            k.clear();
            for (const int v : lagen[r])
                for (const int u : runter[size_t(v)]) k.push_back({stelle[size_t(v)], stelle[size_t(u)]});
            summe += kreuzungen(k, int(lagen[r + 1].size()));
        }
        return summe;
    };
    stellenSetzen();
    auto beste = lagen;
    long wenigste = zaehlen();
    std::vector<double> schwer(static_cast<size_t>(alle));
    for (int runde = 0; runde < 8 && wenigste > 0; ++runde) {
        const bool abwaerts = runde % 2 == 0;
        for (size_t i = 1; i < lagen.size(); ++i) {
            auto& l = lagen[abwaerts ? i : lagen.size() - 1 - i];
            for (const int v : l) {
                const auto& nb = abwaerts ? hoch[size_t(v)] : runter[size_t(v)];
                double s = 0;
                for (const int u : nb) s += stelle[size_t(u)];
                schwer[size_t(v)] = nb.empty() ? stelle[size_t(v)] : s / double(nb.size());
            }
            std::stable_sort(l.begin(), l.end(), [&](int a, int b) { return schwer[size_t(a)] < schwer[size_t(b)]; });
            for (size_t j = 0; j < l.size(); ++j) stelle[size_t(l[j])] = int(j);
        }
        const long k = zaehlen();
        if (k < wenigste) {
            wenigste = k;
            beste = lagen;
        }
    }
    lagen = std::move(beste);
    stellenSetzen();

    //  Waagrecht: je Lage kleinste Quadrate zu den Nachbarn unter Mindestabstaenden, abwechselnd von oben und unten.
    std::vector<double> x(static_cast<size_t>(alle), 0);
    const auto abstand = [&](int a, int b) {
        const bool da = a >= n, db = b >= n;
        return (ecken[size_t(a)].w + ecken[size_t(b)].w) / 2 + (da && db ? kDummyAbstand : da || db ? kDummyAbstand * 1.5 : kKnotenAbstand);
    };
    for (const auto& l : lagen) {
        double c = 0;
        for (size_t i = 0; i < l.size(); ++i) {
            if (i > 0) c += abstand(l[i - 1], l[i]);
            x[size_t(l[i])] = c;
        }
        for (const int v : l) x[size_t(v)] -= c / 2;
    }
    std::vector<double> q, gewicht, versatz;
    for (int runde = 0; runde < 8; ++runde) {
        const int art = runde % 3;   // 0 von oben, 1 von unten, 2 beide
        for (size_t i = 0; i < lagen.size(); ++i) {
            const auto& l = lagen[art == 1 ? lagen.size() - 1 - i : i];
            q.assign(l.size(), 0);
            gewicht.assign(l.size(), 0);
            versatz.assign(l.size(), 0);
            for (size_t j = 0; j < l.size(); ++j) {
                const int v = l[j];
                if (j > 0) versatz[j] = versatz[j - 1] + abstand(l[j - 1], v);
                double s = 0, g = 0;
                const auto nimm = [&](const std::vector<int>& nb) {
                    for (const int u : nb) {
                        const double gw = (v >= v0 && u >= v0) ? 4 : 1;   // Zwischenpunkte ziehen Kanten gerade
                        s += gw * x[size_t(u)];
                        g += gw;
                    }
                };
                if (art != 1) nimm(hoch[size_t(v)]);
                if (art != 0) nimm(runter[size_t(v)]);
                const double ziel = g > 0 ? s / g : x[size_t(v)];
                q[j] = ziel - versatz[j];
                gewicht[j] = g > 0 ? g : 0.25;
            }
            isoton(q, gewicht);
            for (size_t j = 0; j < l.size(); ++j) x[size_t(l[j])] = q[j] + versatz[j];
        }
    }

    //  Breite deckeln: das Ausgleichen schiebt Lagen treppenartig zur Seite. Jede Lage wird starr in ein Band von
    //  1,15 der breitesten geschoben; schraeger werden nur Kanten, das Bild bleibt lesbar schmal.
    {
        double breiteste = -1, bandLinks = 0;
        const auto rand = [&](const std::vector<int>& l) {
            return std::pair(x[size_t(l.front())] - ecken[size_t(l.front())].w / 2, x[size_t(l.back())] + ecken[size_t(l.back())].w / 2);
        };
        for (const auto& l : lagen) {
            if (l.empty()) continue;
            const auto [li, re] = rand(l);
            if (re - li > breiteste) {
                breiteste = re - li;
                bandLinks = li;
            }
        }
        const double band = breiteste * 1.15;
        bandLinks -= (band - breiteste) / 2;
        for (const auto& l : lagen) {
            if (l.empty()) continue;
            const auto [li, re] = rand(l);
            const double schub = li < bandLinks ? bandLinks - li : re > bandLinks + band ? bandLinks + band - re : 0;
            for (const int v : l) x[size_t(v)] += schub;
        }
    }

    //  Senkrecht: Zeilenhoehe = hoechste Ecke; reine Anschlusszeilen haben keine Hoehe und wenig Abstand.
    std::vector<double> zeileOben(static_cast<size_t>(lagenZahl), 0), zeileHoehe(static_cast<size_t>(lagenZahl), 0);
    std::vector<bool> nurAnschluss(static_cast<size_t>(lagenZahl), true);
    for (int v = 0; v < alle; ++v) {
        const int r = ecken[size_t(v)].rang;
        zeileHoehe[size_t(r)] = std::max(zeileHoehe[size_t(r)], ecken[size_t(v)].h);
        if (v < n || v >= v0) nurAnschluss[size_t(r)] = false;
    }
    for (int r = 1; r < lagenZahl; ++r)
        zeileOben[size_t(r)] = zeileOben[size_t(r - 1)] + zeileHoehe[size_t(r - 1)]
            + (nurAnschluss[size_t(r - 1)] || nurAnschluss[size_t(r)] ? 20 : kLagenAbstand);
    double links = 0, rechts = 0;
    for (int v = 0; v < alle; ++v) {
        links = std::min(links, x[size_t(v)] - ecken[size_t(v)].w / 2);
        rechts = std::max(rechts, x[size_t(v)] + ecken[size_t(v)].w / 2);
    }
    const auto lageVon = [&](int v) {
        const int r = ecken[size_t(v)].rang;
        const double y = (v >= n && v < v0) ? zeileOben[size_t(r)] : zeileOben[size_t(r)] + zeileHoehe[size_t(r)] / 2;
        return QPointF(x[size_t(v)] - links, y);
    };
    erg.lage.reserve(size_t(v0));
    for (int v = 0; v < v0; ++v) erg.lage.push_back(lageVon(v));
    for (int v = 0; v < v0; ++v) {
        const int r = ecken[size_t(v)].rang;
        erg.zeile.push_back({zeileOben[size_t(r)], zeileOben[size_t(r)] + zeileHoehe[size_t(r)]});
    }
    erg.umgekehrt = umgekehrt;
    //  Ein Zwischenpunkt ist eine senkrechte Strecke ueber die ganze Lage: schraeg laeuft eine Kante nur im Abstand
    //  zwischen den Lagen und schneidet so keinen hohen Kasten daneben.
    for (size_t e = 0; e < kanten.size(); ++e) {
        auto& pt = erg.punkte[e];
        for (const int d : kette[e]) {
            const int r = ecken[size_t(d)].rang;
            const double xd = x[size_t(d)] - links;
            pt.push_back(QPointF(xd, zeileOben[size_t(r)]));
            if (zeileHoehe[size_t(r)] > 0.5) pt.push_back(QPointF(xd, zeileOben[size_t(r)] + zeileHoehe[size_t(r)]));
        }
        if (umgekehrt[e]) std::reverse(pt.begin(), pt.end());
        if (textEcke[e] >= 0) erg.textPunkt[e] = lageVon(textEcke[e]);
    }
    erg.inhalt = QSizeF(rechts - links, lagenZahl > 0 ? zeileOben.back() + zeileHoehe.back() : 0);
    return erg;
}

// ---------------------------------------------------------------- Sequenzdiagramm: Zerleger

// Mermaid schreibt Schluesselwoerter der Sequenz in beliebiger Gross- und Kleinschreibung.
bool istSchluessel(QStringView s, QStringView wort) {
    return s.size() >= wort.size() && s.left(wort.size()).compare(wort, Qt::CaseInsensitive) == 0
           && (s.size() == wort.size() || s[wort.size()].isSpace());
}

struct PfeilMuster {
    const char16_t* zeichen;
    Strich strich;
    Spitze anfang, ende;
};
// Laengste zuerst: `-->>` vor `-->`, `--x` vor `-x`.
constexpr PfeilMuster kPfeile[] = {
    {u"<<-->>", Strich::Punkte, Spitze::Pfeil, Spitze::Pfeil}, {u"<<->>", Strich::Voll, Spitze::Pfeil, Spitze::Pfeil},
    {u"-->>", Strich::Punkte, Spitze::Keine, Spitze::Pfeil},   {u"->>", Strich::Voll, Spitze::Keine, Spitze::Pfeil},
    {u"--x", Strich::Punkte, Spitze::Keine, Spitze::Kreuz},    {u"-x", Strich::Voll, Spitze::Keine, Spitze::Kreuz},
    {u"--)", Strich::Punkte, Spitze::Keine, Spitze::Offen},    {u"-)", Strich::Voll, Spitze::Keine, Spitze::Offen},
    {u"-->", Strich::Punkte, Spitze::Keine, Spitze::Keine},    {u"->", Strich::Voll, Spitze::Keine, Spitze::Keine},
};

class SequenzZerleger {
public:
    explicit SequenzZerleger(Diagramm& d) : m_d(d), m_q(d.seq) {}
    bool anweisung(QStringView s);
    bool abschliessen() const { return m_rahmen.empty() && !m_d.knoten.empty(); }

private:
    int teilnehmer(QStringView id);
    bool schritt(Schritt::Typ typ, int a, int b = 0);
    bool nachricht(QStringView s);
    bool notiz(QStringView rest);
    bool aktiv(int t, bool an);

    Diagramm& m_d;
    Sequenz& m_q;
    QHash<QString, int> m_namen;
    std::vector<int> m_rahmen;   // offene Rahmen, innerster hinten
    std::vector<int> m_aktiv;    // offene Aktivierungen je Teilnehmer
    int m_nummer = 0, m_schritt = 1;
    bool m_zaehlen = false;
};

int SequenzZerleger::teilnehmer(QStringView id) {
    id = id.trimmed();
    if (id.isEmpty() || id.contains(u"@{") || id.contains(u',')) return -1;
    const QString name = id.toString();
    const auto it = m_namen.constFind(name);
    if (it != m_namen.constEnd()) return *it;
    if (int(m_d.knoten.size()) >= kMaxKnoten) return -1;
    m_d.knoten.push_back({name, name, {}, -1, Form::Rechteck});
    m_aktiv.push_back(0);
    m_namen.insert(name, int(m_d.knoten.size()) - 1);
    return int(m_d.knoten.size()) - 1;
}

bool SequenzZerleger::schritt(Schritt::Typ typ, int a, int b) {
    if (int(m_q.schritte.size()) >= 4 * kMaxKanten) return false;
    m_q.schritte.push_back({typ, a, b});
    return true;
}

// Mermaid lehnt ein `deactivate` ohne offene Aktivierung ab; hier zeigt die Ansicht dann den Quelltext.
bool SequenzZerleger::aktiv(int t, bool an) {
    if (t < 0) return false;
    if (!an && m_aktiv[size_t(t)] == 0) return false;
    m_aktiv[size_t(t)] += an ? 1 : -1;
    return schritt(an ? Schritt::Aktiv : Schritt::Inaktiv, t);
}

bool SequenzZerleger::nachricht(QStringView s) {
    const PfeilMuster* m = nullptr;
    qsizetype pos = 1;
    for (; pos < s.size() && !m; ++pos) {
        if (s[pos] == u':') return false;
        if (s[pos] != u'-' && s[pos] != u'<') continue;
        for (const PfeilMuster& p : kPfeile)
            if (s.mid(pos).startsWith(QStringView(p.zeichen))) { m = &p; break; }
    }
    if (!m) return false;
    --pos;
    QStringView rest = s.mid(pos + qsizetype(std::char_traits<char16_t>::length(m->zeichen)));
    const QChar plus = rest.isEmpty() ? QChar() : rest.front();
    if (plus == u'+' || plus == u'-') rest = rest.mid(1);
    const qsizetype doppelpunkt = rest.indexOf(u':');
    Nachricht n;
    n.von = teilnehmer(s.left(pos));
    n.nach = teilnehmer(doppelpunkt < 0 ? rest : rest.left(doppelpunkt));
    if (n.von < 0 || n.nach < 0 || int(m_q.nachrichten.size()) >= kMaxKanten) return false;
    if (doppelpunkt >= 0) {
        QStringView text = rest.mid(doppelpunkt + 1).trimmed();
        for (const char16_t* w : {u"wrap:", u"nowrap:"})
            if (text.startsWith(QStringView(w), Qt::CaseInsensitive)) text = text.mid(qsizetype(std::char_traits<char16_t>::length(w)));
        n.text = beschriftung(text);
    }
    n.strich = m->strich;
    n.anfang = m->anfang;
    n.ende = m->ende;
    if (m_zaehlen) {
        n.nummer = m_nummer;
        m_nummer += m_schritt;
    }
    m_q.nachrichten.push_back(std::move(n));
    if (!schritt(Schritt::Senden, int(m_q.nachrichten.size()) - 1)) return false;
    if (plus == u'+') return aktiv(m_q.nachrichten.back().nach, true);
    if (plus == u'-') return aktiv(m_q.nachrichten.back().von, false);
    return true;
}

// `note left of A: …`, `note right of A: …`, `note over A: …`, `note over A,B: …`
bool SequenzZerleger::notiz(QStringView rest) {
    rest = rest.trimmed();
    const auto wort = [&](QStringView w) {
        if (!istSchluessel(rest, w)) return false;
        rest = rest.mid(w.size()).trimmed();
        return true;
    };
    Notiz n;
    if (wort(u"left") && wort(u"of")) n.lage = Notiz::Links;
    else if (wort(u"right") && wort(u"of")) n.lage = Notiz::Rechts;
    else if (wort(u"over")) n.lage = Notiz::Ueber;
    else return false;
    const qsizetype doppelpunkt = rest.indexOf(u':');
    if (doppelpunkt < 0) return false;
    const QStringView namen = rest.left(doppelpunkt);
    const qsizetype komma = namen.indexOf(u',');
    if (komma >= 0 && n.lage != Notiz::Ueber) return false;
    n.a = teilnehmer(komma < 0 ? namen : namen.left(komma));
    n.b = komma < 0 ? n.a : teilnehmer(namen.mid(komma + 1));
    if (n.a < 0 || n.b < 0 || int(m_q.notizen.size()) >= kMaxKanten) return false;
    if (n.a > n.b) std::swap(n.a, n.b);
    n.text = beschriftung(rest.mid(doppelpunkt + 1));
    m_q.notizen.push_back(std::move(n));
    return schritt(Schritt::Vermerk, int(m_q.notizen.size()) - 1);
}

bool SequenzZerleger::anweisung(QStringView s) {
    s = s.trimmed();
    if (s.endsWith(u';')) {
        //  `;` beendet die Anweisung, ausser es schliesst eine Entitaet wie `#quot;` ab.
        const qsizetype raute = s.lastIndexOf(u'#');
        bool entitaet = raute >= 0 && raute + 1 < s.size() - 1;
        for (qsizetype i = raute + 1; entitaet && i < s.size() - 1; ++i) entitaet = s[i].isLetterOrNumber();
        if (!entitaet) s = s.chopped(1).trimmed();
    }
    if (s.isEmpty() || s.startsWith(u"%%")) return true;
    for (const char16_t* w : {u"accTitle", u"accDescr", u"links", u"link", u"properties", u"details"})
        if (istSchluessel(s, w) || (s.startsWith(QStringView(w)) && s.mid(qsizetype(std::char_traits<char16_t>::length(w))).trimmed().startsWith(u':')))
            return true;
    if (istSchluessel(s, u"title")) {
        m_q.titel = beschriftung(s.mid(5));
        return true;
    }
    if (istSchluessel(s, u"autonumber")) {
        const QStringView rest = s.mid(10).trimmed();
        if (rest.compare(u"off", Qt::CaseInsensitive) == 0) {
            m_zaehlen = false;
            return true;
        }
        int start = 1, schritt = 1;
        if (!rest.isEmpty()) {
            const auto teile = rest.split(u' ', Qt::SkipEmptyParts);
            bool ok = teile.size() <= 2;
            if (ok) start = teile[0].toInt(&ok);
            if (ok && teile.size() == 2) schritt = teile[1].toInt(&ok);
            if (!ok || start < 0 || start > 1000000 || schritt < 1 || schritt > 1000000) return false;
        }
        m_zaehlen = true;
        m_nummer = start;
        m_schritt = schritt;
        return true;
    }
    for (const char16_t* w : {u"participant", u"actor"}) {
        const QStringView wort(w);
        if (!istSchluessel(s, wort)) continue;
        QStringView rest = s.mid(wort.size()).trimmed();
        QStringView text;
        for (qsizetype i = 1; i + 3 < rest.size(); ++i)
            if (rest[i].isSpace() && rest.mid(i + 1, 2) == u"as" && rest[i + 3].isSpace()) {
                text = rest.mid(i + 4);
                rest = rest.left(i);
                break;
            }
        const int t = teilnehmer(rest);
        if (t < 0) return false;
        Knoten& k = m_d.knoten[size_t(t)];
        if (!text.trimmed().isEmpty()) k.text = beschriftung(text);
        k.form = wort == u"actor" ? Form::Figur : Form::Rechteck;
        return true;
    }
    if (istSchluessel(s, u"activate")) return aktiv(teilnehmer(s.mid(8)), true);
    if (istSchluessel(s, u"deactivate")) return aktiv(teilnehmer(s.mid(10)), false);
    if (istSchluessel(s, u"note")) return notiz(s.mid(4));
    for (const char16_t* w : {u"loop", u"alt", u"opt", u"par", u"critical", u"break", u"rect"}) {
        const QStringView wort(w);
        if (!istSchluessel(s, wort)) continue;
        if (int(m_q.rahmen.size()) >= kMaxKanten) return false;
        Rahmen r;
        //  `rect rgb(…)` toent nur; die Farbe weicht der Palette des Editors.
        if (wort != u"rect") {
            r.art = wort.toString().toLower();
            r.titel = beschriftung(s.mid(wort.size()));
        }
        m_q.rahmen.push_back(std::move(r));
        m_rahmen.push_back(int(m_q.rahmen.size()) - 1);
        return schritt(Schritt::Auf, m_rahmen.back());
    }
    static constexpr std::pair<const char16_t*, const char16_t*> kTeile[] = {
        {u"else", u"alt"}, {u"and", u"par"}, {u"option", u"critical"}};
    for (const auto& [teil, zu] : kTeile) {
        if (!istSchluessel(s, QStringView(teil))) continue;
        if (m_rahmen.empty() || m_q.rahmen[size_t(m_rahmen.back())].art != QStringView(zu)) return false;
        auto& teile = m_q.rahmen[size_t(m_rahmen.back())].teile;
        teile.push_back({0, beschriftung(s.mid(qsizetype(std::char_traits<char16_t>::length(teil))))});
        return schritt(Schritt::Teil, m_rahmen.back(), int(teile.size()) - 1);
    }
    if (s.compare(u"end", Qt::CaseInsensitive) == 0) {
        if (m_rahmen.empty()) return false;
        const int r = m_rahmen.back();
        m_rahmen.pop_back();
        return schritt(Schritt::Zu, r);
    }
    //  Alles uebrige muss eine Nachricht sein; `box`, `create`, `destroy` fallen so auf den Quelltext zurueck.
    return nachricht(s);
}

// ---------------------------------------------------------------- Sequenzdiagramm: Auslegung

constexpr qreal kSeqRand = 12, kSeqLuecke = 36, kAktivBreite = 10, kAktivVersatz = 5, kZeilenLuft = 14;
constexpr qreal kFigur = 46;      // Hoehe der Strichfigur ueber dem Namen
constexpr qreal kNotizPad = 10;
constexpr qreal kRahmenRand = 14;

QSizeF seqText(const QString& text, const QFont& f) { return text.isEmpty() ? QSizeF() : textGroesse(text, f); }

void auslegenSequenz(Diagramm& d, const QFont& schrift) {
    Sequenz& q = d.seq;
    const int P = int(d.knoten.size());
    if (P == 0) return;
    QFont fett = schrift;
    fett.setBold(true);
    const qreal zeile = std::ceil(QFontMetricsF(fett).height());

    std::vector<QSizeF> kasten(static_cast<size_t>(P));
    qreal kopfH = 0;
    for (int i = 0; i < P; ++i) {
        const QSizeF t = textGroesse(d.knoten[size_t(i)].text, schrift);
        kasten[size_t(i)] = d.knoten[size_t(i)].form == Form::Figur
                                ? QSizeF(std::max<qreal>(t.width() + 8, 44), kFigur + t.height() + 4)
                                : QSizeF(std::max<qreal>(t.width() + 2 * kPadX, 90), t.height() + 2 * kPadY);
        kopfH = std::max(kopfH, kasten[size_t(i)].height());
    }

    //  Spaltenabstaende: erst die Kaesten, dann jede Beschriftung zwischen ihren Lebenslinien, kurze Spannen zuerst;
    //  ein Fehlbetrag verteilt sich gleich auf die Luecken der Spanne.
    std::vector<qreal> luecke(static_cast<size_t>(P - 1));
    for (int i = 0; i + 1 < P; ++i)
        luecke[size_t(i)] = (kasten[size_t(i)].width() + kasten[size_t(i + 1)].width()) / 2 + kSeqLuecke;
    struct Bedarf { int a, b; qreal abstand; };
    std::vector<Bedarf> bedarf;
    std::vector<QSizeF> nText(q.nachrichten.size()), notizGroesse(q.notizen.size());
    for (size_t i = 0; i < q.nachrichten.size(); ++i) {
        const Nachricht& n = q.nachrichten[i];
        nText[i] = seqText(n.text, schrift);
        const qreal nummer = n.nummer > 0 ? 20 : 0;
        if (n.von == n.nach) {
            if (n.von + 1 < P) bedarf.push_back({n.von, n.von + 1, std::max<qreal>(nText[i].width() + 8, 40) + kAktivBreite + nummer});
        } else {
            bedarf.push_back({std::min(n.von, n.nach), std::max(n.von, n.nach), nText[i].width() + 24 + nummer});
        }
    }
    for (size_t i = 0; i < q.notizen.size(); ++i) {
        const Notiz& n = q.notizen[i];
        const QSizeF t = seqText(n.text, schrift);
        notizGroesse[i] = QSizeF(std::max<qreal>(t.width() + 2 * kNotizPad, 60), t.height() + 2 * kNotizPad * 0.7);
        const qreal w = notizGroesse[i].width();
        if (n.lage == Notiz::Rechts && n.a + 1 < P) bedarf.push_back({n.a, n.a + 1, w + 16 + kAktivBreite});
        else if (n.lage == Notiz::Links && n.a > 0) bedarf.push_back({n.a - 1, n.a, w + 16 + kAktivBreite});
        else if (n.lage == Notiz::Ueber && n.b > n.a) bedarf.push_back({n.a, n.b, w - 40});
    }
    std::stable_sort(bedarf.begin(), bedarf.end(), [](const Bedarf& x, const Bedarf& y) { return x.b - x.a < y.b - y.a; });
    for (const Bedarf& b : bedarf) {
        qreal jetzt = 0;
        for (int i = b.a; i < b.b; ++i) jetzt += luecke[size_t(i)];
        if (jetzt >= b.abstand) continue;
        const qreal mehr = (b.abstand - jetzt) / (b.b - b.a);
        for (int i = b.a; i < b.b; ++i) luecke[size_t(i)] += mehr;
    }
    std::vector<qreal> mitte(static_cast<size_t>(P), 0);
    for (int i = 1; i < P; ++i) mitte[size_t(i)] = mitte[size_t(i - 1)] + luecke[size_t(i - 1)];

    qreal y = kSeqRand;
    if (!q.titel.isEmpty()) y += seqText(q.titel, fett).height() + 10;
    for (int i = 0; i < P; ++i)
        d.knoten[size_t(i)].rect = QRectF(mitte[size_t(i)] - kasten[size_t(i)].width() / 2, y, kasten[size_t(i)].width(), kopfH);
    q.kopf = y + kopfH;
    y = q.kopf + 16;

    std::vector<int> tiefe(static_cast<size_t>(P), 0);
    std::vector<std::vector<int>> offen(static_cast<size_t>(P));
    q.aktivierungen.clear();
    qreal letzteY = q.kopf + 8;
    struct OffenerRahmen { int r; qreal l, re; };
    std::vector<OffenerRahmen> stapel;
    const auto ausdehnen = [&](qreal l, qreal r) {
        if (stapel.empty()) return;
        stapel.back().l = std::min(stapel.back().l, l);
        stapel.back().re = std::max(stapel.back().re, r);
    };
    //  Kante der innersten Aktivierung zur Seite `seite`; verschachtelte ruecken je einen Versatz nach rechts.
    const auto randX = [&](int t, qreal seite) {
        const int n = tiefe[size_t(t)];
        if (n == 0) return mitte[size_t(t)];
        return mitte[size_t(t)] + (n - 1) * kAktivVersatz + seite * kAktivBreite / 2;
    };
    for (size_t s = 0; s < q.schritte.size(); ++s) {
        const Schritt& st = q.schritte[s];
        switch (st.typ) {
        case Schritt::Senden: {
            Nachricht& n = q.nachrichten[size_t(st.a)];
            const QSizeF t = nText[size_t(st.a)];
            y += t.height() > 0 ? t.height() + 4 : 0;
            n.y = y;
            if (n.von == n.nach) {
                n.x1 = n.x2 = randX(n.von, 1);
                n.textRect = QRectF(n.x1 + 6, y - t.height() - 3, t.width(), t.height());
                ausdehnen(mitte[size_t(n.von)], std::max(n.textRect.right(), n.x1 + 34));
                y += kSchleife;
            } else {
                //  Ein `activate` des Empfaengers gleich danach zaehlt schon fuer die Spitze, wie `+` am Pfeil.
                int vorab = 0;
                for (size_t f = s + 1; f < q.schritte.size() && q.schritte[f].typ == Schritt::Aktiv; ++f)
                    vorab += q.schritte[f].a == n.nach;
                const qreal r = mitte[size_t(n.nach)] > mitte[size_t(n.von)] ? 1 : -1;
                n.x1 = randX(n.von, r);
                tiefe[size_t(n.nach)] += vorab;
                n.x2 = randX(n.nach, -r);
                tiefe[size_t(n.nach)] -= vorab;
                n.textRect = QRectF((n.x1 + n.x2) / 2 - t.width() / 2, y - t.height() - 3, t.width(), t.height());
                ausdehnen(std::min({mitte[size_t(n.von)], mitte[size_t(n.nach)], n.textRect.left()}),
                          std::max({mitte[size_t(n.von)], mitte[size_t(n.nach)], n.textRect.right()}));
            }
            letzteY = n.y;
            y += kZeilenLuft;
            break;
        }
        case Schritt::Vermerk: {
            Notiz& n = q.notizen[size_t(st.a)];
            const QSizeF g = notizGroesse[size_t(st.a)];
            qreal l = 0, w = g.width();
            if (n.lage == Notiz::Rechts) l = randX(n.a, 1) + 8;
            else if (n.lage == Notiz::Links) l = randX(n.a, -1) - 8 - w;
            else {
                const qreal a = mitte[size_t(n.a)] - (n.b > n.a ? 20 : 0), b = mitte[size_t(n.b)] + (n.b > n.a ? 20 : 0);
                w = std::max(w, b - a);
                l = (a + b) / 2 - w / 2;
            }
            y += 4;
            n.rect = QRectF(l, y, w, g.height());
            ausdehnen(n.rect.left(), n.rect.right());
            y = n.rect.bottom() + kZeilenLuft;
            break;
        }
        case Schritt::Auf:
            q.rahmen[size_t(st.a)].rect.setTop(y);
            stapel.push_back({st.a, std::numeric_limits<qreal>::max(), std::numeric_limits<qreal>::lowest()});
            y += q.rahmen[size_t(st.a)].art.isEmpty() ? 8 : zeile + 10;
            break;
        case Schritt::Teil:
            y += 4;
            q.rahmen[size_t(st.a)].teile[size_t(st.b)].first = y;
            y += zeile + 8;
            break;
        case Schritt::Zu: {
            if (stapel.empty()) break;
            OffenerRahmen o = stapel.back();
            stapel.pop_back();
            Rahmen& r = q.rahmen[size_t(o.r)];
            if (o.l > o.re) {
                o.l = mitte.front();
                o.re = mitte.back();
            }
            qreal l = o.l - kRahmenRand, re = o.re + kRahmenRand;
            //  Reiter und Titel muessen hineinpassen, auch die der Teile.
            qreal noetig = 0;
            if (!r.art.isEmpty()) {
                noetig = QFontMetricsF(fett).horizontalAdvance(r.art) + 16 + 24;
                if (!r.titel.isEmpty()) noetig += seqText(QStringLiteral("[%1]").arg(ohneMarken(r.titel)), schrift).width() + 8;
                for (const auto& teil : r.teile)
                    if (!teil.second.isEmpty())
                        noetig = std::max(noetig, seqText(QStringLiteral("[%1]").arg(ohneMarken(teil.second)), schrift).width() + 24);
            }
            re = std::max(re, l + noetig);
            y += 6;
            r.rect = QRectF(l, r.rect.top(), re - l, y - r.rect.top());
            y += 10;
            ausdehnen(l, re);
            break;
        }
        case Schritt::Aktiv: {
            const int t = st.a;
            ++tiefe[size_t(t)];
            q.aktivierungen.push_back({t, QRectF(mitte[size_t(t)] + (tiefe[size_t(t)] - 1) * kAktivVersatz - kAktivBreite / 2,
                                                 letzteY, kAktivBreite, 0)});
            offen[size_t(t)].push_back(int(q.aktivierungen.size()) - 1);
            break;
        }
        case Schritt::Inaktiv: {
            const int t = st.a;
            if (offen[size_t(t)].empty()) break;
            QRectF& r = q.aktivierungen[size_t(offen[size_t(t)].back())].rect;
            offen[size_t(t)].pop_back();
            --tiefe[size_t(t)];
            r.setBottom(std::max(r.top() + 10, letzteY));
            break;
        }
        }
    }
    y += 6;
    for (Aktivierung& a : q.aktivierungen)
        if (a.rect.height() <= 0) a.rect.setBottom(std::max(a.rect.top() + 10, y));
    q.fuss = std::max(y, q.kopf + 30);

    //  Linker Rand: alles, was links der ersten Lebenslinie hinausragt, schiebt das Diagramm nach rechts.
    qreal links = std::numeric_limits<qreal>::max(), rechts = std::numeric_limits<qreal>::lowest();
    const auto nimm = [&](const QRectF& r) {
        links = std::min(links, r.left());
        rechts = std::max(rechts, r.right());
    };
    for (const Knoten& k : d.knoten) nimm(k.rect);
    for (const Nachricht& n : q.nachrichten) {
        if (!n.textRect.isEmpty()) nimm(n.textRect);
        if (n.von == n.nach) nimm(QRectF(n.x1, n.y, 34 + (n.nummer > 0 ? 10 : 0), kSchleife));
        if (n.nummer > 0) nimm(QRectF(n.x1 - 24, n.y - 10, 48, 20));
    }
    for (const Notiz& n : q.notizen) nimm(n.rect);
    for (const Rahmen& r : q.rahmen) nimm(r.rect);
    for (const Aktivierung& a : q.aktivierungen) nimm(a.rect);
    qreal breite = rechts - links + 2 * kSeqRand;
    if (!q.titel.isEmpty()) breite = std::max(breite, seqText(q.titel, fett).width() + 2 * kSeqRand);
    const qreal dx = kSeqRand - links + (breite - (rechts - links + 2 * kSeqRand)) / 2;
    for (Knoten& k : d.knoten) k.rect.translate(dx, 0);
    for (Nachricht& n : q.nachrichten) {
        n.x1 += dx;
        n.x2 += dx;
        n.textRect.translate(dx, 0);
    }
    for (Notiz& n : q.notizen) n.rect.translate(dx, 0);
    for (Rahmen& r : q.rahmen) r.rect.translate(dx, 0);
    for (Aktivierung& a : q.aktivierungen) a.rect.translate(dx, 0);
    d.groesse = QSizeF(std::ceil(breite), std::ceil(q.fuss + kopfH + kSeqRand));
}

// ---------------------------------------------------------------- Sequenzdiagramm: Zeichnung

void maleSeqSpitze(QPainter& p, QPointF spitze, QPointF e, Spitze s, const QColor& farbe) {
    const QPointF n(-e.y(), e.x());
    constexpr qreal l = 8, b = 4;
    if (s == Spitze::Pfeil) {
        p.setPen(Qt::NoPen);
        p.setBrush(farbe);
        p.drawPolygon(QPolygonF({spitze, spitze - e * l + n * b, spitze - e * l - n * b}));
    } else if (s == Spitze::Offen) {
        p.setPen(QPen(farbe, 1.5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(spitze, spitze - e * l + n * b);
        p.drawLine(spitze, spitze - e * l - n * b);
    } else if (s == Spitze::Kreuz) {
        p.setPen(QPen(farbe, 1.5));
        const QPointF m = spitze - e * 4;
        p.drawLine(m + (e + n) * 4, m - (e + n) * 4);
        p.drawLine(m + (e - n) * 4, m - (e - n) * 4);
    }
}

void maleSequenz(QPainter& p, const Diagramm& d, const QFont& schrift, const Farben& f, bool geschwungen) {
    const Sequenz& q = d.seq;
    const QColor leise = f.leise.isValid() ? f.leise : f.text;
    const QColor akzent = f.akzent.isValid() ? f.akzent : f.rahmen;
    QFont fett = schrift;
    fett.setBold(true);
    const QFontMetricsF fm(fett);
    const qreal zeile = std::ceil(fm.height());
    //  Klar: fast eckige Rahmen; natuerlich: weich gerundet.
    const qreal ecke = geschwungen ? 8 : 2;

    if (!q.titel.isEmpty()) {
        p.setPen(f.text);
        maleText(p, q.titel, fett, QRectF(0, kSeqRand, d.groesse.width(), seqText(q.titel, fett).height()));
    }

    QColor toenung = akzent;
    toenung.setAlphaF(0.08f);
    for (const Rahmen& r : q.rahmen) {
        p.setPen(r.art.isEmpty() ? QPen(Qt::NoPen) : QPen(f.gruppenRahmen, 1));
        p.setBrush(r.art.isEmpty() ? QBrush(toenung) : QBrush(f.gruppe));
        p.drawRoundedRect(r.rect, ecke, ecke);
    }

    p.setPen(QPen(f.rahmen, 1));
    for (const Knoten& k : d.knoten) {
        const qreal x = k.rect.center().x();
        p.drawLine(QPointF(x, q.kopf), QPointF(x, q.fuss));
    }
    p.setBrush(f.flaeche);
    for (const Aktivierung& a : q.aktivierungen) p.drawRoundedRect(a.rect, geschwungen ? 3 : 0, geschwungen ? 3 : 0);

    //  Schrift liegt auf einem Flecken in der Farbe darunter: Lebenslinien laufen sonst mitten durch die Woerter.
    const auto unterlage = [&](const QRectF& t) {
        const QRectF r = t.adjusted(-3, -1, 3, 1);
        QColor grund = f.grund;
        bool getoent = false;
        for (const Rahmen& rr : q.rahmen) {
            if (!rr.rect.contains(r.center())) continue;
            if (rr.art.isEmpty()) getoent = true;
            else grund = f.gruppe;
        }
        p.setPen(Qt::NoPen);
        p.setBrush(grund);
        p.drawRect(r);
        if (getoent) {
            p.setBrush(toenung);
            p.drawRect(r);
        }
    };
    for (const Rahmen& r : q.rahmen) {
        if (r.art.isEmpty()) continue;
        //  Reiter oben links mit abgeschraegter (klar) oder gerundeter (natuerlich) Ecke, wie UML-Rahmen.
        const qreal w = fm.horizontalAdvance(r.art) + 16, h = zeile + 4, l = r.rect.left(), o = r.rect.top();
        QPainterPath reiter;
        reiter.moveTo(l + ecke, o);
        reiter.lineTo(l + w, o);
        reiter.lineTo(l + w, o + h - 6);
        if (geschwungen) reiter.quadTo(l + w, o + h, l + w - 6, o + h);
        else reiter.lineTo(l + w - 6, o + h);
        reiter.lineTo(l, o + h);
        reiter.lineTo(l, o + ecke);
        reiter.quadTo(l, o, l + ecke, o);
        p.setPen(QPen(f.gruppenRahmen, 1));
        p.setBrush(f.flaeche);
        p.drawPath(reiter);
        p.setFont(fett);
        p.setPen(f.text);
        p.drawText(QRectF(l, o, w, h), Qt::AlignCenter, r.art);
        p.setFont(schrift);
        const auto titel = [&](const QString& t, qreal x, qreal y, qreal hoehe) {
            const qreal b = std::max<qreal>(0, r.rect.right() - x - 6);
            const QString text = p.fontMetrics().elidedText(QStringLiteral("[%1]").arg(ohneMarken(t)), Qt::ElideRight, int(b) + 1);
            unterlage(QRectF(x, y + (hoehe - zeile) / 2, std::min<qreal>(b, p.fontMetrics().horizontalAdvance(text)), zeile));
            p.setPen(leise);
            p.drawText(QRectF(x, y, b, hoehe), Qt::AlignLeft | Qt::AlignVCenter, text);
        };
        if (!r.titel.isEmpty()) titel(r.titel, l + w + 8, o, h);
        for (const auto& [ty, t] : r.teile) {
            QPen strich(f.gruppenRahmen, 1);
            strich.setDashPattern({4, 3});
            p.setPen(strich);
            ziehe(p, QPointF(r.rect.left(), ty), QPointF(r.rect.right(), ty));
            if (!t.isEmpty()) titel(t, r.rect.left() + 10, ty + 2, zeile);
        }
    }

    for (const Notiz& n : q.notizen) {
        if (!sichtbar(p, n.rect.adjusted(-1, -1, 1, 1))) continue;
        QColor flaeche = akzent, rand = akzent;
        flaeche.setAlphaF(0.14f);
        rand.setAlphaF(0.6f);
        p.setPen(QPen(rand, 1));
        p.setBrush(flaeche);
        p.drawRoundedRect(n.rect, ecke, ecke);
        p.setPen(f.text);
        maleText(p, n.text, schrift, n.rect);
    }

    QFont klein = fett;
    klein.setPixelSize(std::max(7, int(schrift.pixelSize() > 0 ? schrift.pixelSize() * 0.72 : 10)));
    for (const Nachricht& n : q.nachrichten) {
        const QRectF zeile = QRectF(QPointF(std::min(n.x1, n.x2) - 12, n.y - 10),
                                    QPointF(std::max({n.x1, n.x2, n.x1 + 40}) + 12, n.y + kSchleife + 10)).united(n.textRect);
        if (!sichtbar(p, zeile)) continue;
        QPen stift(f.linie, 1.5);
        if (n.strich == Strich::Punkte) stift.setDashPattern({3, 3});
        stift.setCapStyle(Qt::FlatCap);
        p.setPen(stift);
        p.setBrush(Qt::NoBrush);
        //  Die Linie endet vor einer gefuellten Spitze, sonst ragt sie hindurch.
        const auto kurz = [](Spitze s) { return s == Spitze::Pfeil ? 6.0 : 0.0; };
        if (n.von == n.nach) {
            const qreal unten = n.y + kSchleife, aussen = n.x1 + 30;
            QPainterPath pfad(QPointF(n.x1, n.y));
            if (geschwungen) {
                pfad.cubicTo(QPointF(aussen + 8, n.y), QPointF(aussen + 8, unten), QPointF(n.x2 + kurz(n.ende), unten));
            } else {
                pfad.lineTo(aussen, n.y);
                pfad.lineTo(aussen, unten);
                pfad.lineTo(n.x2 + kurz(n.ende), unten);
            }
            ziehe(p, pfad);
            maleSeqSpitze(p, QPointF(n.x2, unten), QPointF(-1, 0), n.ende, f.linie);
        } else {
            const qreal r = n.x2 > n.x1 ? 1 : -1;
            ziehe(p, QPointF(n.x1 + r * kurz(n.anfang), n.y), QPointF(n.x2 - r * kurz(n.ende), n.y));
            maleSeqSpitze(p, QPointF(n.x2, n.y), QPointF(r, 0), n.ende, f.linie);
            maleSeqSpitze(p, QPointF(n.x1, n.y), QPointF(-r, 0), n.anfang, f.linie);
        }
        if (n.nummer > 0) {
            //  Ab zwei Ziffern waechst der Kreis zur Pille, sonst ragen die Ziffern hinaus.
            const QString zahl = QString::number(n.nummer);
            const qreal halb = std::max<qreal>(8, QFontMetricsF(klein).horizontalAdvance(zahl) / 2 + 4);
            const QRectF pille(n.x1 - halb, n.y - 8, 2 * halb, 16);
            p.setPen(Qt::NoPen);
            p.setBrush(akzent);
            p.drawRoundedRect(pille, 8, 8);
            p.setFont(klein);
            p.setPen(f.grund);
            p.drawText(pille, Qt::AlignCenter, zahl);
            p.setFont(schrift);
        }
        if (!n.text.isEmpty()) {
            unterlage(n.textRect);
            p.setPen(f.text);
            maleText(p, n.text, schrift, n.textRect);
        }
    }

    for (const Knoten& k : d.knoten)
        for (const QRectF& r : {k.rect, k.rect.translated(0, q.fuss - k.rect.top())}) {
            if (k.form != Form::Figur) {
                p.setPen(QPen(f.rahmen, 1));
                p.setBrush(f.flaeche);
                p.drawRoundedRect(r, 6, 6);
                p.setPen(f.text);
                maleText(p, k.text, schrift, r);
                continue;
            }
            //  Strichfigur aus Linien, kein Schriftzeichen.
            const qreal x = r.center().x(), o = r.top() + 2;
            p.setPen(QPen(f.rahmen, 1.5, Qt::SolidLine, Qt::RoundCap));
            p.setBrush(f.flaeche);
            p.drawEllipse(QPointF(x, o + 8), 7, 7);
            p.drawLine(QPointF(x, o + 15), QPointF(x, o + 31));
            p.drawLine(QPointF(x - 12, o + 21), QPointF(x + 12, o + 21));
            p.drawLine(QPointF(x, o + 31), QPointF(x - 10, o + 43));
            p.drawLine(QPointF(x, o + 31), QPointF(x + 10, o + 43));
            p.setPen(f.text);
            maleText(p, k.text, schrift, QRectF(r.left(), r.top() + kFigur, r.width(), r.height() - kFigur));
        }
}


// ---------------------------------------------------------------- Zustandsdiagramm

// `stateDiagram`/`-v2` auf das Flussmodell: Zustaende sind runde Kaesten, `[*]` je Ebene ein Start- und ein
// Endpunkt, zusammengesetzte Zustaende Gruppen, Notizen getoente Kaesten an einer gepunkteten Linie.
class ZustandZerleger {
public:
    explicit ZustandZerleger(Diagramm& d) : m_d(d) {}
    bool anweisung(QStringView s);
    bool abschliessen();

private:
    int neu(QString id, QString text, Form form, int gruppe);
    int knoten(QStringView id);
    int punkt(bool ende);
    int liesZustand(QStringView s, qsizetype& i);
    bool beschreibe(int k, QStringView text);
    bool zustand(QStringView rest);
    bool notiz(QStringView rest);
    int ebene() const { return m_stapel.empty() ? -1 : m_stapel.back(); }

    Diagramm& m_d;
    QHash<QString, int> m_knoten;
    QHash<int, std::pair<int, int>> m_punkte;   // Ebene -> Start, Ende
    std::vector<bool> m_beschrieben;
    std::vector<int> m_stapel;
    std::vector<std::pair<int, int>> m_notizen;   // Notiz, Zustand
    int m_notiz = -1;                             // mehrzeilige Notiz bis `end note`
};

int ZustandZerleger::neu(QString id, QString text, Form form, int gruppe) {
    if (int(m_d.knoten.size()) >= kMaxKnoten) return -1;
    m_d.knoten.push_back({std::move(id), std::move(text), {}, gruppe, form});
    m_beschrieben.push_back(false);
    return int(m_d.knoten.size()) - 1;
}

int ZustandZerleger::knoten(QStringView id) {
    const QString name = id.toString();
    const auto it = m_knoten.constFind(name);
    if (it != m_knoten.constEnd()) {
        if (m_d.knoten[size_t(*it)].gruppe < 0) m_d.knoten[size_t(*it)].gruppe = ebene();
        return *it;
    }
    const int k = neu(name, name, Form::Rund, ebene());
    if (k >= 0) m_knoten.insert(name, k);
    return k;
}

// `[*]` links ist der Start der Ebene, rechts ihr Ende; jede Ebene hat hoechstens einen von beiden.
int ZustandZerleger::punkt(bool ende) {
    auto it = m_punkte.find(ebene());
    if (it == m_punkte.end()) it = m_punkte.insert(ebene(), {-1, -1});
    int& k = ende ? it->second : it->first;
    if (k < 0)
        k = neu((ende ? QStringLiteral("\x01ende%1") : QStringLiteral("\x01start%1")).arg(ebene()), {},
                ende ? Form::Ende : Form::Start, ebene());
    return k;
}

// Name (Bindestrich nur zwischen Namenszeichen) oder `[*]` (-2); -1: kein Zustand oder Grenze erreicht.
int ZustandZerleger::liesZustand(QStringView s, qsizetype& i) {
    if (s.mid(i).startsWith(u"[*]")) {
        i += 3;
        return -2;
    }
    const qsizetype start = i;
    while (i < s.size() && (istIdZeichen(s[i]) || (s[i] == u'-' && i > start && i + 1 < s.size() && istIdZeichen(s[i + 1]))))
        ++i;
    if (i == start) return -1;
    const int k = knoten(s.mid(start, i - start));
    if (s.mid(i).startsWith(u":::")) {
        i += 3;
        while (i < s.size() && (istIdZeichen(s[i]) || s[i] == u'-')) ++i;
    }
    return k;
}

// Mehrere `X : text` stehen untereinander im Kasten.
bool ZustandZerleger::beschreibe(int k, QStringView text) {
    const QString t = beschriftung(text);
    Knoten& n = m_d.knoten[size_t(k)];
    if (!m_beschrieben[size_t(k)]) n.text = t;
    else if (!t.isEmpty()) n.text += QChar(QChar::LineSeparator) + t;
    m_beschrieben[size_t(k)] = true;
    return true;
}

bool ZustandZerleger::zustand(QStringView rest) {
    rest = rest.trimmed();
    QString titel;
    if (rest.startsWith(u'"')) {
        const qsizetype q = rest.indexOf(u'"', 1);
        if (q < 0) return false;
        titel = beschriftung(rest.mid(1, q - 1));
        rest = rest.mid(q + 1).trimmed();
        if (!istWort(rest, u"as")) return false;
        rest = rest.mid(2).trimmed();
    }
    qsizetype i = 0;
    while (i < rest.size() && (istIdZeichen(rest[i]) || (rest[i] == u'-' && i > 0 && i + 1 < rest.size() && istIdZeichen(rest[i + 1]))))
        ++i;
    if (i == 0) return false;
    const QStringView id = rest.left(i);
    rest = rest.mid(i).trimmed();
    std::optional<Form> art;
    if (rest.startsWith(u"<<")) {
        const qsizetype zu = rest.indexOf(u">>");
        if (zu < 0) return false;
        const QStringView name = rest.mid(2, zu - 2).trimmed();
        if (name == u"choice") art = Form::Wahl;
        else if (name == u"fork" || name == u"join") art = Form::Gabel;
        else return false;
        rest = rest.mid(zu + 2).trimmed();
    }
    if (rest == u"{") {
        if (int(m_d.gruppen.size()) >= kMaxKnoten) return false;
        m_d.gruppen.push_back({id.toString(), titel.isEmpty() ? id.toString() : titel, {}, ebene()});
        m_stapel.push_back(int(m_d.gruppen.size()) - 1);
        return true;
    }
    const int k = knoten(id);
    if (k < 0) return false;
    if (art) {
        m_d.knoten[size_t(k)].form = *art;
        m_d.knoten[size_t(k)].text.clear();
        m_beschrieben[size_t(k)] = true;
    }
    if (!titel.isEmpty()) {
        m_d.knoten[size_t(k)].text = titel;
        m_beschrieben[size_t(k)] = true;
    }
    if (rest.isEmpty()) return true;
    return rest.front() == u':' && beschreibe(k, rest.mid(1));
}

bool ZustandZerleger::notiz(QStringView rest) {
    rest = rest.trimmed();
    if (rest.startsWith(u'"')) {
        const qsizetype q = rest.indexOf(u'"', 1);
        if (q < 0) return false;
        QStringView id = rest.mid(q + 1).trimmed();
        if (!istWort(id, u"as")) return false;
        id = id.mid(2).trimmed();
        if (id.isEmpty() || m_knoten.contains(id.toString())) return false;
        const int n = neu(id.toString(), beschriftung(rest.mid(1, q - 1)), Form::Notiz, ebene());
        if (n < 0) return false;
        m_knoten.insert(id.toString(), n);
        return true;
    }
    const bool links = istWort(rest, u"left");
    if (!links && !istWort(rest, u"right")) return false;
    rest = rest.mid(links ? 4 : 5).trimmed();
    if (!istWort(rest, u"of")) return false;
    rest = rest.mid(2).trimmed();
    qsizetype i = 0;
    const int z = liesZustand(rest, i);
    if (z < 0) return false;
    rest = rest.mid(i).trimmed();
    if (!rest.isEmpty() && rest.front() != u':') return false;
    const int n = neu(QStringLiteral("\x01notiz%1").arg(m_d.knoten.size()), {}, Form::Notiz, ebene());
    if (n < 0 || int(m_d.kanten.size()) >= kMaxKanten) return false;
    if (rest.isEmpty()) m_notiz = n;
    else m_d.knoten[size_t(n)].text = beschriftung(rest.mid(1));
    //  Links steht vor dem Zustand im Fluss, rechts danach: ohne Spitzen bleibt nur die Lage.
    Kante k;
    k.von = links ? n : z;
    k.nach = links ? z : n;
    k.strich = Strich::Punkte;
    k.ende = Spitze::Keine;
    m_d.kanten.push_back(k);
    m_notizen.push_back({n, z});
    return true;
}

bool ZustandZerleger::anweisung(QStringView s) {
    s = s.trimmed();
    if (m_notiz >= 0) {
        if (s == u"end note") {
            m_notiz = -1;
            return true;
        }
        QString& text = m_d.knoten[size_t(m_notiz)].text;
        if (!text.isEmpty()) text += QChar::LineSeparator;
        text += beschriftung(s);
        return true;
    }
    if (s.isEmpty() || s.startsWith(u"%%")) return true;
    if (s == u"}") {
        if (m_stapel.empty()) return false;
        m_stapel.pop_back();
        return true;
    }
    //  Nebenlaeufige Bereiche teilt Mermaid mit `--`; hier liegen sie ohne Trennlinie in einem Kasten.
    if (s == u"--") return true;
    if (istWort(s, u"direction")) {
        if (!m_stapel.empty()) return true;
        const QStringView r = s.mid(9).trimmed();
        if (r == u"TB" || r == u"TD") m_d.richtung = Richtung::TB;
        else if (r == u"BT") m_d.richtung = Richtung::BT;
        else if (r == u"LR") m_d.richtung = Richtung::LR;
        else if (r == u"RL") m_d.richtung = Richtung::RL;
        else return false;
        return true;
    }
    for (const char16_t* w : {u"classDef", u"class", u"style", u"hide", u"scale", u"click", u"accTitle", u"accDescr"})
        if (istWort(s, w) || (s.startsWith(w) && s.size() > qsizetype(std::char_traits<char16_t>::length(w))
                              && s[std::char_traits<char16_t>::length(w)] == u':'))
            return true;
    if (istWort(s, u"state")) return zustand(s.mid(5));
    if (istWort(s, u"note")) return notiz(s.mid(4));
    qsizetype i = 0;
    const int a = liesZustand(s, i);
    if (a == -1) return false;
    leerUeberspringen(s, i);
    if (s.mid(i).startsWith(u"-->")) {
        i += 3;
        leerUeberspringen(s, i);
        const int b = liesZustand(s, i);
        if (b == -1) return false;
        Kante k;
        k.von = a == -2 ? punkt(false) : a;
        k.nach = b == -2 ? punkt(true) : b;
        if (k.von < 0 || k.nach < 0 || int(m_d.kanten.size()) >= kMaxKanten) return false;
        leerUeberspringen(s, i);
        if (i < s.size()) {
            if (s[i] != u':') return false;
            k.text = beschriftung(s.mid(i + 1));
        }
        m_d.kanten.push_back(std::move(k));
        return true;
    }
    if (a == -2) return false;
    if (i >= s.size()) return true;
    return s[i] == u':' && beschreibe(a, s.mid(i + 1));
}

bool ZustandZerleger::abschliessen() {
    if (!m_stapel.empty() || m_notiz >= 0) return false;
    QHash<QString, int> gruppe;
    for (int g = 0; g < int(m_d.gruppen.size()); ++g) gruppe.insert(m_d.gruppen[g].id, g);
    //  Eine Notiz liegt in derselben Ebene wie ihr Zustand, auch wenn der erst spaeter in eine Gruppe kam.
    for (const auto& [n, z] : m_notizen) {
        const auto it = gruppe.constFind(m_d.knoten[size_t(z)].id);
        m_d.knoten[size_t(n)].gruppe = it != gruppe.constEnd() ? m_d.gruppen[size_t(*it)].eltern : m_d.knoten[size_t(z)].gruppe;
    }
    namenAlsGruppen(m_d, [&](size_t k, int g) {
        if (m_beschrieben[k] && !m_d.knoten[k].text.isEmpty()) m_d.gruppen[size_t(g)].titel = m_d.knoten[k].text;
        return true;
    });
    return !m_d.knoten.empty() || !m_d.gruppen.empty();
}

// ---------------------------------------------------------------- Git-Graph und Mindmap: gemeinsam

QFont kleiner(const QFont& f) {
    QFont k = f;
    if (f.pixelSize() > 0) k.setPixelSize(std::max(7, int(std::lround(f.pixelSize() * 0.85))));
    else k.setPointSizeF(std::max<qreal>(6, f.pointSizeF() * 0.85));
    return k;
}

// Zweig- bzw. Astfarben: 0 ist der Akzent, die weiteren drehen dessen Farbton, damit sie zum Profil passen.
QColor reihenFarbe(const Farben& f, int i) {
    const QColor a = f.akzent.isValid() ? f.akzent : f.rahmen;
    if (i <= 0) return a;
    const int ton = a.hsvHue() < 0 ? 210 : a.hsvHue();
    return QColor::fromHsv((ton + i * 47) % 360, std::max(a.hsvSaturation(), 110), std::max(a.value(), 150));
}

// ---------------------------------------------------------------- Git-Graph

// `name: wert`-Paare hinter einem Befehl; Werte in Anfuehrungszeichen oder bis zum Leerraum.
template <typename F>
bool gitOptionen(QStringView s, F&& f) {
    qsizetype i = 0;
    for (;;) {
        leerUeberspringen(s, i);
        if (i >= s.size()) return true;
        const qsizetype a = i;
        while (i < s.size() && s[i] != u':' && !s[i].isSpace()) ++i;
        const QStringView name = s.mid(a, i - a);
        leerUeberspringen(s, i);
        if (name.isEmpty() || i >= s.size() || s[i] != u':') return false;
        ++i;
        leerUeberspringen(s, i);
        QStringView wert;
        if (i < s.size() && s[i] == u'"') {
            const qsizetype zu = s.indexOf(u'"', i + 1);
            if (zu < 0) return false;
            wert = s.mid(i + 1, zu - i - 1);
            i = zu + 1;
        } else {
            const qsizetype b = i;
            while (i < s.size() && !s[i].isSpace()) ++i;
            wert = s.mid(b, i - b);
        }
        if (!f(name, wert)) return false;
    }
}

// Zweignamen duerfen `/`, `-`, `.` enthalten; in Anfuehrungszeichen auch Leerzeichen.
QStringView gitName(QStringView s, qsizetype& i) {
    leerUeberspringen(s, i);
    if (i < s.size() && s[i] == u'"') {
        const qsizetype zu = s.indexOf(u'"', i + 1);
        if (zu < 0) return {};
        const QStringView n = s.mid(i + 1, zu - i - 1);
        i = zu + 1;
        return n;
    }
    const qsizetype a = i;
    while (i < s.size() && !s[i].isSpace()) ++i;
    return s.mid(a, i - a);
}

class GitZerleger {
public:
    explicit GitZerleger(Diagramm& d) : m_d(d) { zweig(u"main"); }
    bool anweisung(QStringView s);
    bool abschliessen();

private:
    int zweig(QStringView name);
    int finde(QStringView name) const;
    bool commit(Commit c, int zweiter, bool pick);
    bool merkmale(QStringView rest, Commit& c, bool artErlaubt);

    Diagramm& m_d;
    std::vector<int> m_kopf;      // je Zweig letzter Commit, -1: noch keiner
    std::vector<int> m_ordnung;   // `order:` oder Anlagereihenfolge
    QHash<QString, int> m_ids;
    int m_aktuell = 0;
};

int GitZerleger::zweig(QStringView name) {
    if (name.isEmpty() || finde(name) >= 0 || int(m_d.knoten.size()) >= kMaxKnoten) return -1;
    m_d.knoten.push_back({name.toString(), name.toString(), {}, -1, Form::Rund});
    m_kopf.push_back(-1);
    m_ordnung.push_back(int(m_d.knoten.size()) - 1);
    return int(m_d.knoten.size()) - 1;
}

int GitZerleger::finde(QStringView name) const {
    for (size_t z = 0; z < m_d.knoten.size(); ++z)
        if (m_d.knoten[z].id == name) return int(z);
    return -1;
}

bool GitZerleger::commit(Commit c, int zweiter, bool pick) {
    Git& g = m_d.git;
    if (int(g.commits.size()) >= kMaxKanten) return false;
    const int neu = int(g.commits.size());
    if (!c.id.isEmpty()) {
        if (m_ids.contains(c.id)) return false;
        m_ids.insert(c.id, neu);
    }
    c.zweig = m_aktuell;
    if (m_kopf[size_t(m_aktuell)] >= 0) g.linien.push_back({m_kopf[size_t(m_aktuell)], neu, false, false});
    if (zweiter >= 0 && zweiter != m_kopf[size_t(m_aktuell)]) g.linien.push_back({zweiter, neu, true, pick});
    g.commits.push_back(std::move(c));
    m_kopf[size_t(m_aktuell)] = neu;
    return true;
}

bool GitZerleger::merkmale(QStringView rest, Commit& c, bool artErlaubt) {
    return gitOptionen(rest, [&](QStringView name, QStringView wert) {
        if (name == u"id") c.id = beschriftung(wert);
        else if (name == u"tag") c.tag = beschriftung(wert);
        else if (name == u"msg") return true;
        else if (name == u"type" && artErlaubt) {
            if (wert == u"NORMAL") c.art = c.art == Commit::Zusammen ? Commit::Zusammen : Commit::Normal;
            else if (wert == u"REVERSE") c.art = Commit::Umkehr;
            else if (wert == u"HIGHLIGHT") c.art = Commit::Hervor;
            else return false;
        } else return false;
        return true;
    });
}

bool GitZerleger::anweisung(QStringView s) {
    s = s.trimmed();
    if (s.endsWith(u';')) s.chop(1);
    if (s.isEmpty() || s.startsWith(u"%%")) return true;
    for (const char16_t* w : {u"accTitle", u"accDescr", u"title"})
        if (istWort(s, w) || (s.startsWith(w) && s.mid(qsizetype(std::char_traits<char16_t>::length(w))).startsWith(u':')))
            return true;
    if (s == u"commit" || istWort(s, u"commit")) {
        Commit c;
        return merkmale(s.mid(6), c, true) && commit(std::move(c), -1, false);
    }
    qsizetype i = 0;
    if (istWort(s, u"branch")) {
        i = 6;
        const QStringView name = gitName(s, i);
        int ordnung = -1;
        if (!gitOptionen(s.mid(i), [&](QStringView n, QStringView w) {
                bool ok = false;
                ordnung = w.toInt(&ok);
                return n == u"order" && ok && ordnung >= 0;
            }))
            return false;
        const int z = zweig(name);
        if (z < 0) return false;
        if (ordnung >= 0) m_ordnung[size_t(z)] = ordnung;
        m_kopf[size_t(z)] = m_kopf[size_t(m_aktuell)];
        m_aktuell = z;
        return true;
    }
    if (istWort(s, u"checkout") || istWort(s, u"switch")) {
        i = s.indexOf(u' ');
        const QStringView name = gitName(s, i);
        leerUeberspringen(s, i);
        const int z = finde(name);
        if (z < 0 || i < s.size()) return false;
        m_aktuell = z;
        return true;
    }
    if (istWort(s, u"merge")) {
        i = 5;
        const int z = finde(gitName(s, i));
        if (z < 0 || z == m_aktuell || m_kopf[size_t(z)] < 0) return false;
        Commit c;
        c.art = Commit::Zusammen;
        return merkmale(s.mid(i), c, true) && commit(std::move(c), m_kopf[size_t(z)], false);
    }
    if (istWort(s, u"cherry-pick")) {
        QString quelle;
        Commit c;
        c.art = Commit::Pick;
        if (!gitOptionen(s.mid(11), [&](QStringView n, QStringView w) {
                if (n == u"id") quelle = w.toString();
                else if (n == u"tag") c.tag = beschriftung(w);
                else if (n != u"parent") return false;
                return true;
            }))
            return false;
        const auto it = m_ids.constFind(quelle);
        if (it == m_ids.constEnd()) return false;
        return commit(std::move(c), *it, true);
    }
    return false;
}

// Bahnen nach `order:`, gleiche Ordnung in Anlagereihenfolge; danach ist der Knotenindex die Bahn.
bool GitZerleger::abschliessen() {
    if (m_d.git.commits.empty()) return false;
    std::vector<int> folge(m_d.knoten.size());
    std::iota(folge.begin(), folge.end(), 0);
    std::stable_sort(folge.begin(), folge.end(), [&](int a, int b) { return m_ordnung[size_t(a)] < m_ordnung[size_t(b)]; });
    std::vector<int> bahn(folge.size());
    std::vector<Knoten> neu;
    neu.reserve(folge.size());
    for (size_t b = 0; b < folge.size(); ++b) {
        bahn[size_t(folge[b])] = int(b);
        neu.push_back(std::move(m_d.knoten[size_t(folge[b])]));
    }
    m_d.knoten = std::move(neu);
    for (Commit& c : m_d.git.commits) c.zweig = bahn[size_t(c.zweig)];
    return true;
}

constexpr qreal kCommit = 9;

// Flussachse h (Commit-Reihenfolge), Querachse q (Bahnen); LR legt h nach rechts, TB nach unten, BT wird gespiegelt.
void auslegenGit(Diagramm& d, const QFont& schrift) {
    Git& g = d.git;
    const QFont klein = kleiner(schrift);
    const bool quer = d.richtung == Richtung::LR || d.richtung == Richtung::RL;
    const size_t C = g.commits.size(), Z = d.knoten.size();
    std::vector<QSizeF> idG(C), tagG(C);
    qreal idW = 0, idH = 0, tagW = 0, tagH = 0;
    for (size_t c = 0; c < C; ++c) {
        if (!g.commits[c].id.isEmpty()) idG[c] = textGroesse(g.commits[c].id, klein) + QSizeF(8, 2);
        if (!g.commits[c].tag.isEmpty()) tagG[c] = textGroesse(g.commits[c].tag, klein) + QSizeF(14, 4);
        idW = std::max(idW, idG[c].width());
        idH = std::max(idH, idG[c].height());
        tagW = std::max(tagW, tagG[c].width());
        tagH = std::max(tagH, tagG[c].height());
    }
    qreal schildW = 0, schildH = 0;
    for (Knoten& k : d.knoten) {
        k.rect.setSize(textGroesse(k.text, schrift) + QSizeF(20, 8));
        schildW = std::max(schildW, k.rect.width());
        schildH = std::max(schildH, k.rect.height());
    }
    const auto pt = [&](qreal h, qreal q) { return quer ? QPointF(h, q) : QPointF(q, h); };
    std::vector<qreal> bahn(Z);
    qreal h0 = 0;
    if (quer) {
        const qreal abstand = std::max(tagH + 2 * kCommit + idH + 24, schildH + 12);
        for (size_t z = 0; z < Z; ++z) bahn[z] = kRand + std::max(tagH + kCommit + 4, schildH / 2) + qreal(z) * abstand;
        h0 = kRand + schildW + 30;
    } else {
        const qreal abstand = std::max(tagW + idW + 2 * kCommit + 28, schildW + 12);
        for (size_t z = 0; z < Z; ++z) bahn[z] = kRand + std::max(tagW + kCommit + 6, schildW / 2) + qreal(z) * abstand;
        h0 = kRand + schildH + 30;
    }
    //  Ein Schritt je Commit; breite Beschriftungen ruecken die Nachbarn weiter.
    qreal h = h0, vorher = 0;
    for (size_t c = 0; c < C; ++c) {
        Commit& cm = g.commits[c];
        const qreal ausdehnung = quer ? std::max({idG[c].width(), tagG[c].width(), 2 * kCommit})
                                      : std::max({idG[c].height(), tagG[c].height(), 2 * kCommit});
        if (c > 0) h += std::max<qreal>(quer ? 44 : 40, (vorher + ausdehnung) / 2 + 10);
        vorher = ausdehnung;
        const qreal q = bahn[size_t(cm.zweig)];
        cm.pos = pt(h, q);
        if (quer) {
            if (!idG[c].isEmpty()) cm.idRect = QRectF(QPointF(h - idG[c].width() / 2, q + kCommit + 4), idG[c]);
            if (!tagG[c].isEmpty()) cm.tagRect = QRectF(QPointF(h - tagG[c].width() / 2, q - kCommit - 4 - tagG[c].height()), tagG[c]);
        } else {
            if (!idG[c].isEmpty()) cm.idRect = QRectF(QPointF(q + kCommit + 6, h - idG[c].height() / 2), idG[c]);
            if (!tagG[c].isEmpty()) cm.tagRect = QRectF(QPointF(q - kCommit - 6 - tagG[c].width(), h - tagG[c].height() / 2), tagG[c]);
        }
    }
    g.bahnEnde = h + 30;
    for (size_t z = 0; z < Z; ++z) {
        QRectF& r = d.knoten[z].rect;
        if (quer) r.moveTopLeft(QPointF(kRand, bahn[z] - r.height() / 2));
        else r.moveTopLeft(QPointF(bahn[z] - r.width() / 2, kRand + (schildH - r.height()) / 2));
    }
    qreal breite = 0, hoehe = 0;
    const auto weite = [&](const QRectF& r) {
        if (r.isEmpty()) return;
        breite = std::max(breite, r.right());
        hoehe = std::max(hoehe, r.bottom());
    };
    for (const Commit& cm : g.commits) {
        weite(QRectF(cm.pos - QPointF(kCommit, kCommit), QSizeF(2 * kCommit, 2 * kCommit)));
        weite(cm.idRect);
        weite(cm.tagRect);
    }
    for (const Knoten& k : d.knoten) weite(k.rect);
    if (quer) breite = std::max(breite, g.bahnEnde);
    else hoehe = std::max(hoehe, g.bahnEnde);
    d.groesse = QSizeF(std::ceil(breite + kRand), std::ceil(hoehe + kRand));
    if (d.richtung == Richtung::BT || d.richtung == Richtung::RL) {
        const bool senk = d.richtung == Richtung::BT;
        const qreal H = senk ? d.groesse.height() : d.groesse.width();
        const auto spiegel = [&](QRectF& r) {
            if (r.isEmpty()) return;
            if (senk) r.moveTop(H - r.bottom());
            else r.moveLeft(H - r.right());
        };
        for (Commit& cm : g.commits) {
            if (senk) cm.pos.setY(H - cm.pos.y());
            else cm.pos.setX(H - cm.pos.x());
            spiegel(cm.idRect);
            spiegel(cm.tagRect);
        }
        for (Knoten& k : d.knoten) spiegel(k.rect);
        g.bahnEnde = H - g.bahnEnde;
    }
}

void maleGit(QPainter& p, const Diagramm& d, const QFont& schrift, const Farben& f, bool geschwungen) {
    const Git& g = d.git;
    const bool quer = d.richtung == Richtung::LR || d.richtung == Richtung::RL;
    const QFont klein = kleiner(schrift);
    const QColor leise = f.leise.isValid() ? f.leise : f.text;
    const QColor akzent = f.akzent.isValid() ? f.akzent : f.rahmen;
    const auto hq = [&](QPointF p) { return quer ? QPointF(p.x(), p.y()) : QPointF(p.y(), p.x()); };
    const auto pt = [&](qreal h, qreal q) { return quer ? QPointF(h, q) : QPointF(q, h); };

    for (size_t z = 0; z < d.knoten.size(); ++z) {
        const QRectF& r = d.knoten[z].rect;
        QColor c = reihenFarbe(f, int(z));
        c.setAlphaF(0.45f);
        QPen stift(c, 1.2);
        stift.setDashPattern({4, 4});
        p.setPen(stift);
        const QPointF m = r.center();
        if (d.richtung == Richtung::LR) ziehe(p, QPointF(r.right(), m.y()), QPointF(g.bahnEnde, m.y()));
        else if (d.richtung == Richtung::RL) ziehe(p, QPointF(r.left(), m.y()), QPointF(g.bahnEnde, m.y()));
        else if (d.richtung == Richtung::BT) ziehe(p, QPointF(m.x(), r.top()), QPointF(m.x(), g.bahnEnde));
        else ziehe(p, QPointF(m.x(), r.bottom()), QPointF(m.x(), g.bahnEnde));
    }

    //  Abzweig biegt an der Quelle in die neue Bahn, Zusammenfuehrung erst am Ziel: so laeuft jede Linie in ihrer Bahn.
    for (const GitLinie& l : g.linien) {
        const Commit& a = g.commits[size_t(l.von)];
        const Commit& b = g.commits[size_t(l.nach)];
        const QPointF A = hq(a.pos), B = hq(b.pos);
        QPen stift(reihenFarbe(f, l.zweiter ? a.zweig : b.zweig), 2);
        if (l.pick) {
            stift = QPen(leise, 1.5);
            stift.setDashPattern({2, 3});
        }
        p.setPen(stift);
        p.setBrush(Qt::NoBrush);
        QPainterPath weg(pt(A.x(), A.y()));
        if (std::abs(A.y() - B.y()) < 0.5) {
            weg.lineTo(pt(B.x(), B.y()));
        } else {
            const qreal rh = B.x() >= A.x() ? 1 : -1, rq = B.y() >= A.y() ? 1 : -1;
            const qreal dh = std::min<qreal>(std::abs(B.x() - A.x()), 40);
            const qreal ecke = std::min<qreal>({10, std::abs(B.y() - A.y()) / 2, dh / 2});
            const qreal knick = l.zweiter ? B.x() : A.x();
            if (geschwungen) {
                if (!l.zweiter) {
                    weg.cubicTo(pt(A.x() + rh * dh / 2, A.y()), pt(A.x() + rh * dh / 2, B.y()), pt(A.x() + rh * dh, B.y()));
                    weg.lineTo(pt(B.x(), B.y()));
                } else {
                    weg.lineTo(pt(B.x() - rh * dh, A.y()));
                    weg.cubicTo(pt(B.x() - rh * dh / 2, A.y()), pt(B.x() - rh * dh / 2, B.y()), pt(B.x(), B.y()));
                }
            } else {
                weg.lineTo(pt(knick - (l.zweiter ? rh * ecke : 0), A.y()));
                if (l.zweiter) {
                    weg.quadTo(pt(knick, A.y()), pt(knick, A.y() + rq * ecke));
                    weg.lineTo(pt(knick, B.y()));
                } else {
                    weg.lineTo(pt(knick, B.y() - rq * ecke));
                    weg.quadTo(pt(knick, B.y()), pt(knick + rh * ecke, B.y()));
                    weg.lineTo(pt(B.x(), B.y()));
                }
            }
        }
        ziehe(p, weg);
    }

    for (const Commit& c : g.commits) {
        const QColor farbe = reihenFarbe(f, c.zweig);
        const QPointF m = c.pos;
        p.setPen(QPen(f.grund, 2));
        p.setBrush(farbe);
        switch (c.art) {
        case Commit::Hervor: {
            const QRectF r(m - QPointF(kCommit, kCommit), QSizeF(2 * kCommit, 2 * kCommit));
            p.drawRect(r);
            p.setPen(Qt::NoPen);
            p.setBrush(f.grund);
            p.drawRect(r.adjusted(kCommit * 0.55, kCommit * 0.55, -kCommit * 0.55, -kCommit * 0.55));
            break;
        }
        case Commit::Pick:
            p.setPen(QPen(farbe, 2));
            p.setBrush(f.grund);
            p.drawEllipse(m, kCommit - 1, kCommit - 1);
            p.setPen(Qt::NoPen);
            p.setBrush(farbe);
            p.drawEllipse(m, kCommit * 0.4, kCommit * 0.4);
            break;
        default:
            p.drawEllipse(m, kCommit, kCommit);
            p.setPen(QPen(f.grund, 2));
            if (c.art == Commit::Zusammen) {
                p.setPen(Qt::NoPen);
                p.setBrush(f.grund);
                p.drawEllipse(m, kCommit * 0.45, kCommit * 0.45);
            } else if (c.art == Commit::Umkehr) {
                const qreal k = kCommit * 0.45;
                p.drawLine(m + QPointF(-k, -k), m + QPointF(k, k));
                p.drawLine(m + QPointF(-k, k), m + QPointF(k, -k));
            }
        }
    }

    QColor toenung = akzent;
    toenung.setAlphaF(0.12f);
    for (const Commit& c : g.commits) {
        if (!c.idRect.isEmpty()) {
            p.setPen(Qt::NoPen);
            p.setBrush(f.flaeche);
            p.drawRoundedRect(c.idRect, 3, 3);
            p.setPen(leise);
            maleText(p, c.id, klein, c.idRect);
        }
        if (!c.tagRect.isEmpty()) {
            p.setPen(QPen(akzent, 1));
            p.setBrush(f.flaeche);
            p.drawRoundedRect(c.tagRect, 4, 4);
            p.setBrush(toenung);
            p.drawRoundedRect(c.tagRect, 4, 4);
            p.setPen(f.text);
            maleText(p, c.tag, klein, c.tagRect);
        }
    }
    for (size_t z = 0; z < d.knoten.size(); ++z) {
        p.setPen(Qt::NoPen);
        p.setBrush(reihenFarbe(f, int(z)));
        p.drawRoundedRect(d.knoten[z].rect, 6, 6);
        p.setPen(f.grund);
        maleText(p, d.knoten[z].text, schrift, d.knoten[z].rect);
    }
}

// ---------------------------------------------------------------- Mindmap

struct MindForm {
    const char16_t* auf;
    const char16_t* zu;
    Form form;
};
constexpr MindForm kMindFormen[] = {
    {u"((", u"))", Form::Kreis}, {u"))", u"((", Form::Knall},  {u"{{", u"}}", Form::Sechseck},
    {u"(", u")", Form::Rund},    {u")", u"(", Form::Wolke},    {u"[", u"]", Form::Rechteck},
};

// Der Baum steht in der Einrueckung: Eltern ist der letzte weniger eingerueckte Knoten.
class MindmapZerleger {
public:
    explicit MindmapZerleger(Diagramm& d) : m_d(d) {}
    bool zeile(QStringView roh);
    bool abschliessen() const { return !m_d.knoten.empty(); }

private:
    Diagramm& m_d;
    std::vector<std::pair<qsizetype, int>> m_stapel;   // Einrueckung, Knoten
    int m_aeste = 0;
};

bool MindmapZerleger::zeile(QStringView roh) {
    qsizetype ein = 0;
    for (const QChar c : roh) {
        if (c == u' ') ++ein;
        else if (c == u'\t') ein += 4;
        else break;
    }
    QStringView s = roh.trimmed();
    if (s.isEmpty() || s.startsWith(u"%%") || s.startsWith(u"::icon(") || s.startsWith(u":::")) return true;
    if (const qsizetype k = s.indexOf(u":::"); k > 0) s = s.left(k).trimmed();
    qsizetype i = 0;
    while (i < s.size() && (istIdZeichen(s[i]) || s[i] == u'-')) ++i;
    Knoten n;
    n.form = Form::Schlicht;
    QStringView text = s;
    for (const MindForm& m : kMindFormen) {
        const QStringView auf(m.auf), zu(m.zu);
        if (s.mid(i).startsWith(auf) && s.endsWith(zu) && s.size() - zu.size() >= i + auf.size()) {
            n.form = m.form;
            n.id = s.left(i).toString();
            text = s.mid(i + auf.size(), s.size() - zu.size() - i - auf.size());
            break;
        }
    }
    n.text = beschriftung(text);
    while (!m_stapel.empty() && m_stapel.back().first >= ein) m_stapel.pop_back();
    if (m_stapel.empty() && !m_d.knoten.empty()) return false;   // eine zweite Wurzel
    if (int(m_d.knoten.size()) >= kMaxKnoten || int(m_d.kanten.size()) >= kMaxKanten) return false;
    const int neu = int(m_d.knoten.size());
    if (!m_stapel.empty()) {
        const int eltern = m_stapel.back().second;
        n.gruppe = eltern == 0 ? m_aeste++ : m_d.knoten[size_t(eltern)].gruppe;
        Kante k;
        k.von = eltern;
        k.nach = neu;
        k.ende = Spitze::Keine;
        m_d.kanten.push_back(k);
    }
    m_d.knoten.push_back(std::move(n));
    m_stapel.push_back({ein, neu});
    return true;
}

constexpr qreal kAstX = 48, kAstY = 12;

QSizeF mindGroesse(Form form, QSizeF t) {
    if (form == Form::Schlicht) return t + QSizeF(12, 10);
    if (form == Form::Wolke || form == Form::Knall) return {t.width() + 2 * kPadX + 20, t.height() + 2 * kPadY + 20};
    return formGroesse(form, t);
}

// Zwei Seiten um die Wurzel: jeder Hauptast geht auf die bisher niedrigere; Kinder stehen gestapelt neben den Eltern.
void auslegenMindmap(Diagramm& d, const QFont& schrift) {
    const size_t N = d.knoten.size();
    std::vector<std::vector<int>> kinder(N);
    std::vector<int> eltern(N, -1);
    for (const Kante& k : d.kanten) {
        kinder[size_t(k.von)].push_back(k.nach);
        eltern[size_t(k.nach)] = k.von;
    }
    std::vector<QSizeF> g(N);
    for (size_t k = 0; k < N; ++k) g[k] = mindGroesse(d.knoten[k].form, textGroesse(d.knoten[k].text, schrift));
    //  Kinder haben groessere Indizes als ihre Eltern: rueckwaerts ergibt die Teilbaumhoehen ohne Rekursion.
    std::vector<qreal> hoehe(N), kinderHoehe(N);
    for (size_t k = N; k-- > 0;) {
        qreal summe = 0;
        for (const int c : kinder[k]) summe += hoehe[size_t(c)];
        if (!kinder[k].empty()) summe += kAstY * qreal(kinder[k].size() - 1);
        kinderHoehe[k] = summe;
        hoehe[k] = std::max(g[k].height(), summe);
    }
    std::vector<int> seite(N, 1);
    std::vector<qreal> nah(N), oben(N);
    qreal rechts = 0, links = 0;
    std::vector<int> r, l;
    for (const int c : kinder[0]) {
        (rechts <= links ? r : l).push_back(c);
        (rechts <= links ? rechts : links) += hoehe[size_t(c)] + kAstY;
    }
    d.knoten[0].rect = QRectF(QPointF(-g[0].width() / 2, -g[0].height() / 2), g[0]);
    for (const auto& [liste, s] : {std::pair{&r, 1}, std::pair{&l, -1}}) {
        qreal summe = -kAstY;
        for (const int c : *liste) summe += hoehe[size_t(c)] + kAstY;
        qreal y = -summe / 2;
        for (const int c : *liste) {
            seite[size_t(c)] = s;
            nah[size_t(c)] = s > 0 ? d.knoten[0].rect.right() + kAstX * 1.5 : d.knoten[0].rect.left() - kAstX * 1.5;
            oben[size_t(c)] = y;
            y += hoehe[size_t(c)] + kAstY;
        }
    }
    for (size_t k = 1; k < N; ++k) {
        const int s = seite[k];
        QRectF& rect = d.knoten[k].rect;
        rect = QRectF(QPointF(s > 0 ? nah[k] : nah[k] - g[k].width(), oben[k] + (hoehe[k] - g[k].height()) / 2), g[k]);
        qreal y = oben[k] + (hoehe[k] - kinderHoehe[k]) / 2;
        for (const int c : kinder[k]) {
            seite[size_t(c)] = s;
            nah[size_t(c)] = s > 0 ? rect.right() + kAstX : rect.left() - kAstX;
            oben[size_t(c)] = y;
            y += hoehe[size_t(c)] + kAstY;
        }
    }
    QRectF alles;
    for (const Knoten& k : d.knoten) alles |= k.rect;
    const QPointF schub = QPointF(kRand, kRand) - alles.topLeft();
    for (Knoten& k : d.knoten) k.rect.translate(schub);
    d.groesse = QSizeF(std::ceil(alles.width() + 2 * kRand), std::ceil(alles.height() + 2 * kRand));
    //  Schlichte Knoten haengen an ihrem Unterstrich, die anderen an der Seitenmitte.
    const auto anschluss = [&](int k, qreal s) {
        const QRectF& rr = d.knoten[size_t(k)].rect;
        const qreal y = d.knoten[size_t(k)].form == Form::Schlicht && k != 0 ? rr.bottom() : rr.center().y();
        return QPointF(s > 0 ? rr.right() : rr.left(), y);
    };
    for (Kante& k : d.kanten) {
        const qreal s = seite[size_t(k.nach)];
        k.weg = {anschluss(k.von, s), anschluss(k.nach, -s)};
    }
}

void maleMindmap(QPainter& p, const Diagramm& d, const QFont& schrift, const Farben& f, bool geschwungen) {
    const size_t N = d.knoten.size();
    std::vector<int> tiefe(N, 0);
    for (const Kante& k : d.kanten) tiefe[size_t(k.nach)] = tiefe[size_t(k.von)] + 1;
    const auto farbe = [&](size_t k) { return k == 0 ? reihenFarbe(f, 0) : reihenFarbe(f, d.knoten[k].gruppe + 1); };
    const auto staerke = [&](int t) { return std::max<qreal>(1.5, 4 - 0.9 * t); };
    p.setBrush(Qt::NoBrush);
    for (const Kante& k : d.kanten) {
        if (k.weg.size() < 2) continue;
        const QPointF a = k.weg.front(), b = k.weg.back();
        p.setPen(QPen(farbe(size_t(k.nach)), staerke(tiefe[size_t(k.von)]), Qt::SolidLine, Qt::RoundCap));
        QPainterPath weg(a);
        const qreal dx = b.x() - a.x(), dy = b.y() - a.y();
        if (geschwungen || std::abs(dy) < 0.5) {
            weg.cubicTo(QPointF(a.x() + dx / 2, a.y()), QPointF(b.x() - dx / 2, b.y()), b);
        } else {
            const qreal mx = a.x() + dx / 2, sx = dx >= 0 ? 1 : -1, sy = dy >= 0 ? 1 : -1;
            const qreal ecke = std::min<qreal>({8, std::abs(dx) / 2, std::abs(dy) / 2});
            weg.lineTo(mx - sx * ecke, a.y());
            weg.quadTo(QPointF(mx, a.y()), QPointF(mx, a.y() + sy * ecke));
            weg.lineTo(mx, b.y() - sy * ecke);
            weg.quadTo(QPointF(mx, b.y()), QPointF(mx + sx * ecke, b.y()));
            weg.lineTo(b);
        }
        p.drawPath(weg);
    }
    for (size_t k = 0; k < N; ++k) {
        const Knoten& kn = d.knoten[k];
        const QColor c = farbe(k);
        if (kn.form == Form::Schlicht && k != 0) {
            p.setPen(QPen(c, staerke(tiefe[k] - 1), Qt::SolidLine, Qt::RoundCap));
            p.drawLine(kn.rect.bottomLeft(), kn.rect.bottomRight());
            p.setPen(f.text);
            maleText(p, kn.text, schrift, kn.rect.adjusted(0, 0, 0, -2));
            continue;
        }
        QColor ton = c;
        ton.setAlphaF(k == 0 ? 0.3f : 0.18f);
        const QPainterPath umr = umriss(kn.form == Form::Schlicht ? Form::Rund : kn.form, kn.rect);
        p.setPen(QPen(c, k == 0 ? 2 : 1.5));
        p.setBrush(f.flaeche);
        p.drawPath(umr);
        p.setBrush(ton);
        p.drawPath(umr);
        p.setBrush(Qt::NoBrush);
        p.setPen(f.text);
        maleText(p, kn.text, schrift, kn.rect);
    }
}

// ---------------------------------------------------------------- Ganzes Diagramm

struct Lagenraum {
    Richtung r;
    bool quer() const { return r == Richtung::LR || r == Richtung::RL; }
    QSizeF groesse(QSizeF s) const { return quer() ? s.transposed() : s; }
};

}  // namespace

std::optional<Diagramm> zerlege(QStringView quelle) {
    Diagramm d;
    Zerleger z(d);
    std::optional<SequenzZerleger> seq;
    std::optional<ZustandZerleger> zustand;
    std::optional<GitZerleger> git;
    std::optional<MindmapZerleger> mind;
    bool kopf = false, vorspann = false;
    qsizetype anfang = 0;
    int zeilenNr = 0;
    while (anfang <= quelle.size()) {
        qsizetype ende = quelle.indexOf(u'\n', anfang);
        if (ende < 0) ende = quelle.size();
        const QStringView roh = quelle.mid(anfang, ende - anfang);
        const QStringView zeile = roh.trimmed();
        anfang = ende + 1;
        if (zeilenNr++ == 0 && zeile == u"---") {
            vorspann = true;
            continue;
        }
        if (vorspann) {
            if (zeile == u"---") vorspann = false;
            continue;
        }
        if (zeile.isEmpty() || zeile.startsWith(u"%%")) continue;
        if (seq) {
            if (!seq->anweisung(zeile)) return std::nullopt;
            continue;
        }
        if (zustand) {
            if (!zustand->anweisung(zeile)) return std::nullopt;
            continue;
        }
        if (git) {
            if (!git->anweisung(zeile)) return std::nullopt;
            continue;
        }
        if (mind) {
            if (!mind->zeile(roh)) return std::nullopt;
            continue;
        }
        if (!kopf && (istWort(zeile, u"gitGraph") || zeile.startsWith(u"gitGraph:"))) {
            QStringView rest = zeile.mid(8).trimmed();
            if (rest.endsWith(u':')) rest.chop(1);
            rest = rest.trimmed();
            if (rest.startsWith(u':')) rest = rest.mid(1).trimmed();
            d.gattung = Gattung::Git;
            d.richtung = Richtung::LR;
            if (rest == u"TB" || rest == u"TD") d.richtung = Richtung::TB;
            else if (rest == u"BT") d.richtung = Richtung::BT;
            else if (!rest.isEmpty() && rest != u"LR") return std::nullopt;
            git.emplace(d);
            continue;
        }
        if (!kopf && istWort(zeile, u"mindmap")) {
            d.gattung = Gattung::Mindmap;
            mind.emplace(d);
            continue;
        }
        if (!kopf && (istWort(zeile, u"stateDiagram") || istWort(zeile, u"stateDiagram-v2"))) {
            zustand.emplace(d);
            continue;
        }
        if (!kopf && istWort(zeile, u"sequenceDiagram")) {
            d.gattung = Gattung::Sequenz;
            seq.emplace(d);
            continue;
        }
        if (!kopf) {
            QStringView rest;
            if (istWort(zeile, u"flowchart") || zeile.startsWith(u"flowchart-elk")) rest = zeile.mid(zeile.indexOf(u' ') < 0 ? zeile.size() : zeile.indexOf(u' '));
            else if (istWort(zeile, u"graph")) rest = zeile.mid(5);
            else return std::nullopt;
            rest = rest.trimmed();
            if (rest.endsWith(u';')) rest.chop(1);
            const QStringView r = rest.left(2);
            if (r == u"BT") d.richtung = Richtung::BT;
            else if (r == u"LR") d.richtung = Richtung::LR;
            else if (r == u"RL") d.richtung = Richtung::RL;
            kopf = true;
            if (rest.size() > 2 && !rest.mid(2).trimmed().isEmpty()
                && !jedeAnweisung(rest.mid(2), [&](QStringView a) { return z.anweisung(a); }))
                return std::nullopt;
            continue;
        }
        if (!jedeAnweisung(zeile, [&](QStringView a) { return z.anweisung(a); })) return std::nullopt;
    }
    if (seq) return seq->abschliessen() ? std::optional<Diagramm>(std::move(d)) : std::nullopt;
    if (zustand) return zustand->abschliessen() ? std::optional<Diagramm>(std::move(d)) : std::nullopt;
    if (git) return git->abschliessen() ? std::optional<Diagramm>(std::move(d)) : std::nullopt;
    if (mind) return mind->abschliessen() ? std::optional<Diagramm>(std::move(d)) : std::nullopt;
    if (!kopf || !z.abschliessen()) return std::nullopt;
    return d;
}

void auslegen(Diagramm& d, const QFont& schrift) {
    if (d.gattung == Gattung::Sequenz) return auslegenSequenz(d, schrift);
    if (d.gattung == Gattung::Git) return auslegenGit(d, schrift);
    if (d.gattung == Gattung::Mindmap) return auslegenMindmap(d, schrift);
    const Lagenraum raum{d.richtung};
    const int N = int(d.knoten.size()), G = int(d.gruppen.size());
    //  Elemente: Knoten 0..N-1, Gruppe g als N + g; Ebene 0 ist die Wurzel, Ebene g + 1 das Innere von Gruppe g.
    const auto element = [&](int ende) { return ende >= 0 ? ende : N + (-ende - 1); };
    const auto eltern = [&](int e) { return e < N ? d.knoten[size_t(e)].gruppe : d.gruppen[size_t(e - N)].eltern; };
    const auto enthaelt = [&](int gruppe, int e) {
        for (int g = eltern(e); g >= 0; g = d.gruppen[size_t(g)].eltern)
            if (g == gruppe) return true;
        return false;
    };

    std::vector<QSizeF> endGroesse(static_cast<size_t>(N + G));
    std::vector<QSizeF> titel(static_cast<size_t>(G));
    QFont titelSchrift = schrift;
    titelSchrift.setBold(true);
    const QFontMetricsF fm(titelSchrift);
    for (int k = 0; k < N; ++k) {
        const Knoten& kn = d.knoten[size_t(k)];
        endGroesse[size_t(k)] = formGroesse(kn.form, kn.text.isEmpty() ? QSizeF() : textGroesse(kn.text, schrift));
        //  Gabelbalken liegen quer zum Fluss.
        if (kn.form == Form::Gabel && raum.quer()) endGroesse[size_t(k)].transpose();
    }
    for (int g = 0; g < G; ++g)
        if (!d.gruppen[size_t(g)].titel.isEmpty())
            titel[size_t(g)] = QSizeF(std::ceil(fm.horizontalAdvance(ohneMarken(d.gruppen[size_t(g)].titel))), std::ceil(fm.height()));

    //  Gesamtrichtung: Rueckkanten (Tiefensuche) laufen umgekehrt, damit jede Kante ein oberes und ein unteres Ende hat.
    std::vector<int> oberes(d.kanten.size(), -1), unteres(d.kanten.size(), -1);
    std::vector<bool> zurueck(d.kanten.size(), false), schleife(d.kanten.size(), false);
    {
        std::vector<std::vector<int>> aus(static_cast<size_t>(N + G));
        for (size_t k = 0; k < d.kanten.size(); ++k) {
            const int a = element(d.kanten[k].von), b = element(d.kanten[k].nach);
            if (a == b) { schleife[k] = d.kanten[k].von >= 0; continue; }
            if ((a >= N && enthaelt(a - N, b)) || (b >= N && enthaelt(b - N, a))) continue;
            aus[size_t(a)].push_back(int(k));
        }
        std::vector<quint8> zustand(static_cast<size_t>(N + G), 0);
        std::vector<std::pair<int, size_t>> st;
        for (int w = 0; w < N + G; ++w) {
            if (zustand[size_t(w)]) continue;
            st.push_back({w, 0});
            zustand[size_t(w)] = 1;
            while (!st.empty()) {
                auto& [x, i] = st.back();
                if (i < aus[size_t(x)].size()) {
                    const int k = aus[size_t(x)][i++];
                    const int y = element(d.kanten[size_t(k)].nach);
                    zurueck[size_t(k)] = zustand[size_t(y)] == 1;
                    oberes[size_t(k)] = zurueck[size_t(k)] ? y : x;
                    unteres[size_t(k)] = zurueck[size_t(k)] ? x : y;
                    if (zustand[size_t(y)] == 0) {
                        zustand[size_t(y)] = 1;
                        st.push_back({y, 0});
                    }
                } else {
                    zustand[size_t(x)] = 2;
                    st.pop_back();
                }
            }
        }
    }

    //  Ebenen: Kinder, Anschluesse (eine Kante betritt oder verlaesst die Gruppe) und Kanten.
    struct Ebene {
        std::vector<int> kinder;
        std::vector<bool> anschlussOben;
        std::vector<EbenenKante> kanten;
        QHash<qint64, int> anschluss;   // (Kante, oben) -> Ecke
        EbenenErgebnis erg;
        QSizeF kasten;                  // Lagenraum, nur Gruppen
        QPointF innen;                  // Inhalt im Kasten
        QPointF ursprung;               // Inhalt absolut
    };
    std::vector<Ebene> ebenen(static_cast<size_t>(G + 1));
    std::vector<int> lokal(static_cast<size_t>(N + G), 0);
    for (int e = 0; e < N + G; ++e) {
        auto& kinder = ebenen[size_t(eltern(e) + 1)].kinder;
        lokal[size_t(e)] = int(kinder.size());
        kinder.push_back(e);
    }
    const auto anschluss = [&](int gruppe, int kante, bool oben) {
        Ebene& eb = ebenen[size_t(gruppe + 1)];
        const int ecke = int(eb.kinder.size() + eb.anschlussOben.size());
        eb.anschlussOben.push_back(oben);
        eb.anschluss.insert(qint64(kante) * 2 + int(oben), ecke);
        return ecke;
    };
    struct Abschnitt { int ebene, kante; };
    std::vector<std::vector<Abschnitt>> abschnitte(d.kanten.size());
    for (size_t k = 0; k < d.kanten.size(); ++k) {
        if (oberes[k] < 0) continue;
        std::vector<int> pfadOben, pfadUnten;
        for (int g = eltern(oberes[k]); g >= 0; g = d.gruppen[size_t(g)].eltern) pfadOben.push_back(g);
        for (int g = eltern(unteres[k]); g >= 0; g = d.gruppen[size_t(g)].eltern) pfadUnten.push_back(g);
        int gemeinsam = -1;
        while (!pfadOben.empty() && !pfadUnten.empty() && pfadOben.back() == pfadUnten.back()) {
            gemeinsam = pfadOben.back();
            pfadOben.pop_back();
            pfadUnten.pop_back();
        }
        int v = oberes[k];
        for (const int g : pfadOben) {
            const int a = anschluss(g, int(k), false);
            ebenen[size_t(g + 1)].kanten.push_back({lokal[size_t(v)], a, int(k), 1, {}});
            abschnitte[k].push_back({g + 1, int(ebenen[size_t(g + 1)].kanten.size()) - 1});
            v = N + g;
        }
        const int cu = v;
        std::vector<Abschnitt> unten;
        v = unteres[k];
        for (const int g : pfadUnten) {
            const int a = anschluss(g, int(k), true);
            ebenen[size_t(g + 1)].kanten.push_back({a, lokal[size_t(v)], int(k), 1, {}});
            unten.push_back({g + 1, int(ebenen[size_t(g + 1)].kanten.size()) - 1});
            v = N + g;
        }
        const Kante& ka = d.kanten[k];
        QSizeF text;
        if (!ka.text.isEmpty()) text = raum.groesse(textGroesse(ka.text, schrift) + QSizeF(8, 4));
        Ebene& eb = ebenen[size_t(gemeinsam + 1)];
        eb.kanten.push_back({lokal[size_t(cu)], lokal[size_t(v)], int(k), text.isEmpty() ? int(ka.laenge) : std::max(2, ka.laenge + 1), text});
        abschnitte[k].push_back({gemeinsam + 1, int(eb.kanten.size()) - 1});
        abschnitte[k].insert(abschnitte[k].end(), unten.rbegin(), unten.rend());
    }

    //  Innen vor aussen: eine Gruppe ist in ihrer Elternebene ein Kasten fester Groesse.
    std::vector<int> tiefe(static_cast<size_t>(G), 0);
    for (int g = 0; g < G; ++g)
        for (int e = d.gruppen[size_t(g)].eltern; e >= 0; e = d.gruppen[size_t(e)].eltern) ++tiefe[size_t(g)];
    std::vector<int> folge(static_cast<size_t>(G));
    std::iota(folge.begin(), folge.end(), 0);
    std::stable_sort(folge.begin(), folge.end(), [&](int a, int b) { return tiefe[size_t(a)] > tiefe[size_t(b)]; });
    folge.push_back(-1);
    std::vector<QSizeF> lagenGroesse(static_cast<size_t>(N + G));
    for (int k = 0; k < N; ++k) lagenGroesse[size_t(k)] = raum.groesse(endGroesse[size_t(k)]);
    for (const int g : folge) {
        Ebene& eb = ebenen[size_t(g + 1)];
        std::vector<QSizeF> groessen;
        groessen.reserve(eb.kinder.size());
        for (const int e : eb.kinder) groessen.push_back(lagenGroesse[size_t(e)]);
        eb.erg = ebeneAuslegen(groessen, eb.anschlussOben, eb.kanten);
        if (g < 0) continue;
        //  Titelstreifen dort, wo nach dem Drehen oben ist.
        const qreal th = titel[size_t(g)].isEmpty() ? 0 : titel[size_t(g)].height() + 4;
        qreal l = kRand, o = kRand, r = kRand, u = kRand;
        if (d.richtung == Richtung::TB) o += th;
        else if (d.richtung == Richtung::BT) u += th;
        else l += th;
        const QSizeF in = eb.erg.inhalt;
        qreal bw = in.width() + l + r, bh = in.height() + o + u;
        const qreal titelBreite = titel[size_t(g)].width() + 2 * kRand;
        if (raum.quer()) bh = std::max(bh, titelBreite);
        else bw = std::max(bw, titelBreite);
        eb.kasten = QSizeF(bw, bh);
        eb.innen = QPointF(l + (bw - l - r - in.width()) / 2, o + (bh - o - u - in.height()) / 2);
        lagenGroesse[size_t(N + g)] = eb.kasten;
    }

    //  Absolut, aussen nach innen.
    std::vector<QPointF> mitte(static_cast<size_t>(N + G));
    std::vector<QRectF> kasten(static_cast<size_t>(G));
    for (auto it = folge.rbegin(); it != folge.rend(); ++it) {
        const int g = *it;
        Ebene& eb = ebenen[size_t(g + 1)];
        for (size_t i = 0; i < eb.kinder.size(); ++i) {
            const int e = eb.kinder[i];
            mitte[size_t(e)] = eb.ursprung + eb.erg.lage[i];
            if (e >= N) {
                Ebene& innen = ebenen[size_t(e - N + 1)];
                const QPointF ol = mitte[size_t(e)] - QPointF(innen.kasten.width() / 2, innen.kasten.height() / 2);
                kasten[size_t(e - N)] = QRectF(ol, innen.kasten);
                innen.ursprung = ol + innen.innen;
            }
        }
    }

    const QSizeF gesamt = ebenen[0].erg.inhalt;
    constexpr qreal kAussen = 8;
    const auto dreh = [&](QPointF p) {
        switch (d.richtung) {
        case Richtung::BT: p = {p.x(), gesamt.height() - p.y()}; break;
        case Richtung::LR: p = {p.y(), p.x()}; break;
        case Richtung::RL: p = {gesamt.height() - p.y(), p.x()}; break;
        default: break;
        }
        return p + QPointF(kAussen, kAussen);
    };
    const auto drehRect = [&](const QRectF& r) { return QRectF(dreh(r.topLeft()), dreh(r.bottomRight())).normalized(); };
    d.groesse = raum.groesse(gesamt) + QSizeF(2 * kAussen, 2 * kAussen);
    for (int k = 0; k < N; ++k) {
        const QSizeF s = endGroesse[size_t(k)];
        d.knoten[size_t(k)].rect = QRectF(dreh(mitte[size_t(k)]) - QPointF(s.width() / 2, s.height() / 2), s);
    }
    for (int g = 0; g < G; ++g) d.gruppen[size_t(g)].rect = drehRect(kasten[size_t(g)]);

    //  Wege: innere Abschnitte bis zum Anschluss, am Kastenrand weiter in der Elternebene.
    const auto randAnschluss = [&](int e, int kante, bool oben, QPointF& punkt, QPointF& rand) {
        if (e < N) return false;
        const Ebene& innen = ebenen[size_t(e - N + 1)];
        const auto it = innen.anschluss.constFind(qint64(kante) * 2 + int(oben));
        if (it == innen.anschluss.constEnd()) return false;
        punkt = innen.ursprung + innen.erg.lage[size_t(*it)];
        const QRectF& k = kasten[size_t(e - N)];
        rand = QPointF(punkt.x(), oben ? k.top() : k.bottom());
        return true;
    };
    for (size_t k = 0; k < d.kanten.size(); ++k) {
        Kante& ka = d.kanten[k];
        ka.weg.clear();
        if (schleife[k]) {
            const QRectF& r = d.knoten[size_t(ka.von)].rect;
            const qreal y1 = r.center().y() - r.height() / 4, y2 = r.center().y() + r.height() / 4;
            ka.weg = {{r.right(), y1}, {r.right() + 22, y1}, {r.right() + 22, y2}, {r.right(), y2}};
            ka.textMitte = QPointF(r.right() + 26, r.center().y());
            //  Die Schleife ragt rechts aus der Lage; das Bild waechst mit, sonst schnitte es sie ab.
            qreal rechts = r.right() + 24 + kAussen;
            if (!ka.text.isEmpty()) {
                const QSizeF t = textGroesse(ka.text, schrift);
                rechts = std::max(rechts, ka.textMitte.x() + t.width() / 2 + 4 + kAussen);
            }
            d.groesse.setWidth(std::max(d.groesse.width(), std::ceil(rechts)));
            continue;
        }
        if (oberes[k] < 0 || ka.strich == Strich::Unsichtbar) continue;
        std::vector<QPointF> w;
        const auto dazu = [&](QPointF p) {
            if (w.empty() || std::abs(w.back().x() - p.x()) + std::abs(w.back().y() - p.y()) > 0.5) w.push_back(p);
        };
        for (const Abschnitt& a : abschnitte[k]) {
            const Ebene& eb = ebenen[size_t(a.ebene)];
            const EbenenKante& ek = eb.kanten[size_t(a.kante)];
            const int nk = int(eb.kinder.size());
            QPointF punkt, rand;
            const bool um = eb.erg.umgekehrt[size_t(a.kante)];
            const auto stummel = [&](int ecke, qreal x, bool unten) {
                const auto [o, u] = eb.erg.zeile[size_t(ecke)];
                dazu(QPointF(x, eb.ursprung.y() + (unten ? u : o)));
            };
            if (ek.a >= nk) {
                dazu(eb.ursprung + eb.erg.lage[size_t(ek.a)]);
            } else {
                const int e = eb.kinder[size_t(ek.a)];
                if (randAnschluss(e, int(k), false, punkt, rand)) dazu(rand);
                else dazu(mitte[size_t(e)]);
                stummel(ek.a, w.back().x(), !um);
            }
            for (const QPointF& p : eb.erg.punkte[size_t(a.kante)]) dazu(eb.ursprung + p);
            if (!ek.text.isEmpty()) ka.textMitte = dreh(eb.ursprung + eb.erg.textPunkt[size_t(a.kante)]);
            if (ek.b >= nk) {
                dazu(eb.ursprung + eb.erg.lage[size_t(ek.b)]);
            } else {
                const int e = eb.kinder[size_t(ek.b)];
                const bool amRand = randAnschluss(e, int(k), true, punkt, rand);
                stummel(ek.b, amRand ? rand.x() : mitte[size_t(e)].x(), um);
                if (amRand) {
                    dazu(rand);
                    dazu(punkt);
                } else {
                    dazu(mitte[size_t(e)]);
                }
            }
        }
        //  Der Abschnitt einer inneren Ebene endet am Anschluss; der folgende beginnt am Rand darueber bzw. darunter.
        if (w.size() < 2) continue;
        for (QPointF& p : w) p = dreh(p);
        if (zurueck[k]) std::reverse(w.begin(), w.end());
        const auto umriss = [&](int ende, QPointF nach) {
            if (ende >= 0) return randpunkt(d.knoten[size_t(ende)].form, d.knoten[size_t(ende)].rect, nach);
            return randpunkt(Form::Rechteck, d.gruppen[size_t(-ende - 1)].rect, nach);
        };
        w.front() = umriss(ka.von, w[1]);
        w.back() = umriss(ka.nach, w[w.size() - 2]);
        //  Ein Stummel kann genau auf dem Rand liegen; ohne letzte Strecke fehlte die Richtung der Spitze.
        std::vector<QPointF> rein;
        rein.reserve(w.size());
        for (size_t i = 0; i < w.size(); ++i) {
            if (!rein.empty() && std::abs(rein.back().x() - w[i].x()) + std::abs(rein.back().y() - w[i].y()) < 0.5) {
                if (i + 1 == w.size()) rein.back() = w[i];
                continue;
            }
            rein.push_back(w[i]);
        }
        if (rein.size() < 2) continue;
        w = std::move(rein);
        if (ka.text.isEmpty() == false && ka.textMitte.isNull()) ka.textMitte = (w.front() + w.back()) / 2;
        ka.weg = std::move(w);
    }
}

namespace {

// Haupt laeuft in Flussrichtung (TB/BT senkrecht), Quer quer dazu: beide Linienstile rechnen nur so.
struct Achsen {
    bool senk = true;
    qreal h(QPointF p) const { return senk ? p.y() : p.x(); }
    qreal q(QPointF p) const { return senk ? p.x() : p.y(); }
    QPointF pt(qreal h, qreal q) const { return senk ? QPointF(q, h) : QPointF(h, q); }
};

bool gleich(qreal a, qreal b) { return std::abs(a - b) < 0.5; }
qreal vorzeichen(qreal v) { return v < 0 ? -1 : 1; }

// Austritt in Flussrichtung auf der Querlinie `q`: Kanten verlassen den Knoten gerade, nicht schraeg zur Ecke.
QPointF randAuf(const Knoten& k, const Achsen& ax, qreal q, qreal seite) {
    const qreal halb = ax.senk ? k.rect.height() / 2 : k.rect.width() / 2;
    qreal t = halb;
    const qreal o = q - ax.q(k.rect.center());
    if (k.form == Form::Kreis || k.form == Form::Start || k.form == Form::Ende)
        t = std::sqrt(std::max<qreal>(0, halb * halb - o * o));
    else if (k.form == Form::Wahl)
        t = std::max<qreal>(0, halb - std::abs(o));
    return ax.pt(ax.h(k.rect.center()) + seite * t, q);
}

// Achsparallele Zwischenpunkte und Doppelte fallen weg; Knicke bleiben.
std::vector<QPointF> ohneGerade(const std::vector<QPointF>& w) {
    std::vector<QPointF> r;
    for (const QPointF& p : w) {
        if (!r.empty() && gleich(r.back().x(), p.x()) && gleich(r.back().y(), p.y())) continue;
        if (r.size() >= 2) {
            const QPointF a = r[r.size() - 2], b = r.back();
            if ((gleich(a.x(), b.x()) && gleich(b.x(), p.x())) || (gleich(a.y(), b.y()) && gleich(b.y(), p.y())))
                r.pop_back();
        }
        r.push_back(p);
    }
    return r;
}

// QPainterPath::intersects schliesst offene Zuege zur Flaeche; hier zaehlt nur der Strich.
bool trifft(const QList<QPolygonF>& linien, const QRectF& r) {
    const QLineF kanten[4] = {{r.topLeft(), r.topRight()}, {r.topRight(), r.bottomRight()},
                              {r.bottomRight(), r.bottomLeft()}, {r.bottomLeft(), r.topLeft()}};
    for (const QPolygonF& l : linien)
        for (qsizetype j = 0; j + 1 < l.size(); ++j) {
            if (r.contains(l[j]) || r.contains(l[j + 1])) return true;
            const QLineF s(l[j], l[j + 1]);
            if (!r.intersects(QRectF(l[j], l[j + 1]).normalized().adjusted(-0.5, -0.5, 0.5, 0.5))) continue;
            for (const QLineF& k : kanten)
                if (s.intersects(k) == QLineF::BoundedIntersection) return true;
        }
    return false;
}

enum Art : quint8 { Gerade, Schwung, Bogen };

// Ein gezeichneter Kantenzug: Punkte, je Stueck die Art; Steuerpunkte folgen aus den Enden.
struct Zug {
    std::vector<QPointF> p;
    std::vector<Art> art;   // art[i]: Stueck p[i] -> p[i + 1]
    qreal biegung = 0;      // Bogen: Querversatz der Steuerpunkte
    Achsen ax;

    std::pair<QPointF, QPointF> steuer(size_t i) const {
        const QPointF a = p[i], b = p[i + 1];
        if (art[i] == Schwung) {
            const qreal m = (ax.h(a) + ax.h(b)) / 2;
            return {ax.pt(m, ax.q(a)), ax.pt(m, ax.q(b))};
        }
        const QPointF n = ax.pt(0, biegung);
        return {a + (b - a) / 3 + n, a + (b - a) * 2 / 3 + n};
    }
    QPointF vorEnde() const {
        const size_t i = p.size() - 2;
        return art[i] == Gerade ? p[i] : steuer(i).second;
    }
    QPointF vorAnfang() const { return art[0] == Gerade ? p[1] : steuer(0).first; }
    QPainterPath pfad() const {
        QPainterPath r(p.front());
        for (size_t i = 0; i + 1 < p.size(); ++i) {
            if (art[i] == Gerade) {
                r.lineTo(p[i + 1]);
            } else {
                const auto [c1, c2] = steuer(i);
                r.cubicTo(c1, c2, p[i + 1]);
            }
        }
        return r;
    }
};

// Klar: Knick auf halbem Weg zwischen zwei Stuetzpunkten, Verzweigungen teilen sich so dieselbe Querlinie.
Zug klar(const std::vector<QPointF>& w, const Achsen& ax, const std::vector<qreal>& spuren) {
    std::vector<QPointF> r{w.front()};
    for (size_t i = 1; i < w.size(); ++i) {
        const QPointF a = w[i - 1], b = w[i];
        if (!gleich(ax.q(a), ax.q(b)) && !gleich(ax.h(a), ax.h(b))) {
            const bool eigen = i - 1 < spuren.size() && !std::isnan(spuren[i - 1]);
            const qreal m = eigen ? spuren[i - 1] : (ax.h(a) + ax.h(b)) / 2;
            r.push_back(ax.pt(m, ax.q(a)));
            r.push_back(ax.pt(m, ax.q(b)));
        }
        r.push_back(b);
    }
    Zug z{ohneGerade(r), {}, 0, ax};
    z.art.assign(z.p.size() - 1, Gerade);
    return z;
}

// Natuerlich: S-Kurven mit Tangenten in Flussrichtung; Stummel am Knoten und Punkte mitten in einer geraden Strecke
// fallen weg. Die Enden einer Strecke durch Platzhalter bleiben, sonst schnitte die Kurve fremde Knoten.
Zug natuerlich(const std::vector<QPointF>& w, const Achsen& ax) {
    Zug z{{w.front()}, {}, 0, ax};
    const size_t n = w.size();
    for (size_t i = 1; i + 1 < n; ++i) {
        const bool wieVor = gleich(ax.q(w[i]), ax.q(w[i - 1])), wieNach = gleich(ax.q(w[i]), ax.q(w[i + 1]));
        if ((i == 1 && wieVor) || (i + 2 == n && wieNach) || (wieVor && wieNach)) continue;
        z.p.push_back(w[i]);
    }
    z.p.push_back(w.back());
    for (size_t i = 0; i + 1 < z.p.size(); ++i)
        z.art.push_back(gleich(ax.q(z.p[i]), ax.q(z.p[i + 1])) || gleich(ax.h(z.p[i]), ax.h(z.p[i + 1])) ? Gerade : Schwung);
    return z;
}

}  // namespace

void male(QPainter& p, const Diagramm& d, const QFont& schrift, const Farben& f, bool geschwungen) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(schrift);
    if (d.gattung != Gattung::Fluss) {
        if (d.gattung == Gattung::Sequenz) maleSequenz(p, d, schrift, f, geschwungen);
        else if (d.gattung == Gattung::Git) maleGit(p, d, schrift, f, geschwungen);
        else maleMindmap(p, d, schrift, f, geschwungen);
        p.restore();
        return;
    }
    const QColor leise = f.leise.isValid() ? f.leise : f.text;
    const QColor akzent = f.akzent.isValid() ? f.akzent : f.rahmen;
    const Achsen ax{d.richtung == Richtung::TB || d.richtung == Richtung::BT};
    const QPointF mitte(d.groesse.width() / 2, d.groesse.height() / 2);

    std::vector<int> folge(d.gruppen.size());
    std::iota(folge.begin(), folge.end(), 0);
    const auto tiefe = [&](int g) {
        int t = 0;
        for (int e = d.gruppen[size_t(g)].eltern; e >= 0; e = d.gruppen[size_t(e)].eltern) ++t;
        return t;
    };
    std::stable_sort(folge.begin(), folge.end(), [&](int a, int b) { return tiefe(a) < tiefe(b); });
    for (const int g : folge) {
        if (!sichtbar(p, d.gruppen[size_t(g)].rect.adjusted(-1, -1, 1, 1))) continue;
        p.setPen(QPen(f.gruppenRahmen, 1));
        p.setBrush(f.gruppe);
        p.drawRoundedRect(d.gruppen[size_t(g)].rect, 8, 8);
    }

    //  Mehrere Kanten zwischen denselben zwei Knoten liegen sonst aufeinander: sie ruecken quer auseinander.
    QHash<qint64, int> paare;
    std::vector<int> paarRang(d.kanten.size(), 0);
    const auto paarSchluessel = [](const Kante& k) {
        return (qint64(std::min(k.von, k.nach)) << 32) | quint32(std::max(k.von, k.nach));
    };
    for (size_t i = 0; i < d.kanten.size(); ++i) {
        const Kante& k = d.kanten[i];
        if (k.weg.size() >= 2 && k.von >= 0 && k.nach >= 0 && k.von != k.nach) paarRang[i] = paare[paarSchluessel(k)]++;
    }

    std::vector<int> eingaenge(d.knoten.size(), 0);
    for (const Kante& k : d.kanten)
        if (k.nach >= 0 && k.weg.size() >= 2) ++eingaenge[size_t(k.nach)];
    constexpr qreal kSpitze = 7, kVersatz = 7;
    QFont titelSchrift = schrift;
    titelSchrift.setBold(true);
    const QFontMetricsF fm(titelSchrift);
    std::vector<QRectF> titelRechtecke(d.gruppen.size());
    for (size_t g = 0; g < d.gruppen.size(); ++g) {
        const Gruppe& gr = d.gruppen[g];
        if (gr.titel.isEmpty()) continue;
        const qreal b = std::min(fm.horizontalAdvance(ohneMarken(gr.titel)), std::max<qreal>(0, gr.rect.width() - 24));
        titelRechtecke[g] = QRectF(gr.rect.left() + 12, gr.rect.top() + 6, b, fm.height());
    }
    //  Beschriftungen kommen erst nach allen Linien, damit keine auf einer spaeter gezogenen Linie landet.
    std::vector<QList<QPolygonF>> linien(d.kanten.size());
    std::vector<QRectF> linienRahmen(d.kanten.size());
    std::vector<Zug> zuege(d.kanten.size());
    struct Beschriftung { QRectF r; const QString* text; bool grund; };
    std::vector<Beschriftung> beschriftungen;
    //  Erster Kandidat ohne Knoten oder fruehere Beschriftung darunter; sonst auf der Linie mit deckendem Grund.
    const auto platziere = [&](const std::vector<QPointF>& orte, QSizeF t, const QString* text, size_t eigene) {
        const QRectF rahmen(QPointF(0, 0), d.groesse);
        const auto setze = [&](QPointF m) {
            QRectF r(m - QPointF(t.width() / 2, t.height() / 2), t);
            r.moveLeft(std::clamp(r.left(), 0.0, std::max(0.0, rahmen.width() - r.width())));
            r.moveTop(std::clamp(r.top(), 0.0, std::max(0.0, rahmen.height() - r.height())));
            return r;
        };
        //  Knoten, Titel und Beschriftungen verdecken Text, eine fremde Linie nur einen Strich: ohne freien Ort gewinnt
        //  der billigste, mit deckendem Grund. Am Bildrand verschoben laege sie auf der eigenen Linie.
        const auto kosten = [&](const QRectF& r) {
            const QRectF luft = r.adjusted(-2, -2, 2, 2);
            int k = 0;
            for (const Knoten& kn : d.knoten) k += kn.rect.intersects(luft) ? 100 : 0;
            for (const Beschriftung& b : beschriftungen) k += b.r.intersects(luft) ? 100 : 0;
            for (const QRectF& t : titelRechtecke) k += t.intersects(luft) ? 100 : 0;
            for (size_t j = 0; j < linien.size(); ++j)
                k += j != eigene && linienRahmen[j].intersects(luft) && trifft(linien[j], luft) ? 2 : 0;
            return k;
        };
        int billigst = INT_MAX;
        QRectF wahl;
        for (size_t n = 0; n < orte.size(); ++n) {
            const bool aufLinie = n + 1 == orte.size();
            QRectF r(orte[n] - QPointF(t.width() / 2, t.height() / 2), t);
            if (!rahmen.contains(r)) {
                if (!aufLinie) continue;
                r = setze(orte[n]);
            }
            const int k = kosten(r) + (aufLinie ? 1 : 0);
            if (k == 0) {
                beschriftungen.push_back({r, text, false});
                return;
            }
            if (k < billigst) {
                billigst = k;
                wahl = r;
            }
        }
        beschriftungen.push_back({wahl, text, true});
    };
    //  Kanten mit und ohne Spitze an derselben Knotenseite teilten sonst einen Punkt und laesen sich wie eine Gabel:
    //  die Gruppe, deren Wege weiter links liegen, rueckt nach links.
    std::vector<qreal> torVon(d.kanten.size(), 0), torNach(d.kanten.size(), 0);
    {
        struct Seite { qreal summe[2] = {0, 0}; int zahl[2] = {0, 0}; };
        QHash<qint64, Seite> seiten;
        const auto jedesEnde = [&](size_t i, auto&& f) {
            const Kante& k = d.kanten[i];
            if (k.weg.size() < 2 || k.von < 0 || k.nach < 0 || k.von == k.nach) return;
            if (paare.value(paarSchluessel(k), 1) > 1) return;
            const size_t n = k.weg.size();
            for (const int aus : {1, 0}) {
                const QRectF& r = d.knoten[size_t(aus ? k.von : k.nach)].rect;
                const qreal abstand = ax.h(aus ? k.weg[1] : k.weg[n - 2]) - ax.h(r.center());
                if (std::abs(abstand) <= (ax.senk ? r.height() : r.width()) / 2 + 1) continue;
                qreal q = 0;
                for (size_t j = size_t(aus); j + 1 - size_t(aus) < n; ++j) q += ax.q(k.weg[j]);
                const int ohneSpitze = (aus ? k.anfang : k.ende) == Spitze::Keine;
                f(qint64(aus ? k.von : k.nach) * 2 + (abstand > 0), aus, ohneSpitze, q / qreal(n - 1), r);
            }
        };
        for (size_t i = 0; i < d.kanten.size(); ++i)
            jedesEnde(i, [&](qint64 s, int, int rolle, qreal q, const QRectF&) {
                Seite& se = seiten[s];
                se.summe[rolle] += q;
                ++se.zahl[rolle];
            });
        for (size_t i = 0; i < d.kanten.size(); ++i)
            jedesEnde(i, [&](qint64 s, int aus, int rolle, qreal, const QRectF& r) {
                const Seite se = seiten.value(s);
                if (se.zahl[0] == 0 || se.zahl[1] == 0) return;
                const qreal hier = se.summe[rolle] / se.zahl[rolle], dort = se.summe[1 - rolle] / se.zahl[1 - rolle];
                const qreal tor = std::min<qreal>((ax.senk ? r.width() : r.height()) / 5, 16);
                (aus ? torVon : torNach)[i] = hier < dort || (gleich(hier, dort) && rolle) ? -tor : tor;
            });
    }

    struct Lauf { std::vector<QPointF> w; qreal versatz = 0; };
    std::vector<Lauf> laeufe(d.kanten.size());
    for (size_t i = 0; i < d.kanten.size(); ++i) {
        const Kante& k = d.kanten[i];
        if (k.weg.size() < 2 || k.von == k.nach) continue;
        std::vector<QPointF>& w = laeufe[i].w;
        w = k.weg;
        const int anzahl = k.von < 0 || k.nach < 0 ? 1 : paare.value(paarSchluessel(k), 1);
        //  Versatz je Richtung der Kante: Hin- und Rueckweg landen so auf verschiedenen Seiten.
        const qreal versatz = anzahl > 1 ? (paarRang[i] - (anzahl - 1) / 2.0) * 2 * kVersatz : 0;
        laeufe[i].versatz = versatz;
        {
            //  Paar, dessen Kaesten eine gemeinsame Mittellinie decken, ohne Knoten dazwischen: zwei Parallelen statt
            //  der Umwege der Auslegung.
            std::optional<qreal> paarLinie;
            if (versatz != 0) {
                const QRectF& ra = d.knoten[size_t(k.von)].rect;
                const QRectF& rb = d.knoten[size_t(k.nach)].rect;
                const qreal qm = (ax.q(ra.center()) + ax.q(rb.center())) / 2, rand = std::abs(versatz) + 4;
                const auto deckt = [&](const QRectF& r) {
                    const qreal halb = (ax.senk ? r.width() : r.height()) / 2;
                    return std::abs(qm - ax.q(r.center())) + rand < halb;
                };
                if (deckt(ra) && deckt(rb)) {
                    const QPointF pa = ax.pt(ax.h(ra.center()), qm), pb = ax.pt(ax.h(rb.center()), qm);
                    const QRectF band = QRectF(pa, pb).normalized().adjusted(-rand, -rand, rand, rand);
                    bool frei = true;
                    for (size_t n = 0; n < d.knoten.size() && frei; ++n)
                        frei = int(n) == k.von || int(n) == k.nach || !d.knoten[n].rect.intersects(band);
                    if (frei) {
                        w = {pa, pb};
                        paarLinie = qm;
                    }
                }
                for (size_t j = 1; j + 1 < w.size(); ++j) w[j] = w[j] + ax.pt(0, versatz);
            }
            //  Platzhalter einer langen Kante liegen je Ebene wenige Pixel versetzt; fast gerade Laeufe werden gerade.
            for (size_t j = 1; j + 1 < w.size();) {
                size_t e = j + 1;
                qreal lo = ax.q(w[j]), hi = lo, summe = lo;
                while (e + 1 < w.size() && std::max(hi, ax.q(w[e])) - std::min(lo, ax.q(w[e])) < 16) {
                    lo = std::min(lo, ax.q(w[e]));
                    hi = std::max(hi, ax.q(w[e]));
                    summe += ax.q(w[e++]);
                }
                for (size_t m = j; e - j > 1 && m < e; ++m) w[m] = ax.pt(ax.h(w[m]), summe / qreal(e - j));
                j = e;
            }
            const auto gerade = [&](int ende, QPointF& rand, QPointF nach, qreal tor) {
                if (ende < 0) return;
                const Knoten& kn = d.knoten[size_t(ende)];
                const qreal abstand = ax.h(nach) - ax.h(kn.rect.center());
                const qreal halb = ax.senk ? kn.rect.height() / 2 : kn.rect.width() / 2;
                const qreal linie = paarLinie ? *paarLinie : ax.q(kn.rect.center());
                if (std::abs(abstand) > halb + 1) rand = randAuf(kn, ax, linie + versatz + tor, vorzeichen(abstand));
            };
            gerade(k.von, w.front(), w[1], torVon[i]);
            gerade(k.nach, w.back(), w[w.size() - 2], torNach[i]);
            //  Anschluesse liegen um wenige Pixel neben der Mitte; ohne Angleichen entstuende ein Zacken am Knoten.
            for (size_t j = 1; j + 1 < w.size() && std::abs(ax.q(w[j]) - ax.q(w.front()) + torVon[i]) < 8; ++j)
                w[j] = ax.pt(ax.h(w[j]), ax.q(w.front()));
            for (size_t j = w.size() - 2; j > 0 && std::abs(ax.q(w[j]) - ax.q(w.back()) + torNach[i]) < 8; --j)
                w[j] = ax.pt(ax.h(w[j]), ax.q(w.back()));
        }
    }

    //  Klar: Querstuecke verschiedener Kanten auf einer Hoehe laesen sich als eine Linie; ueberlappende bekommen eigene
    //  Spuren. Gabeln (gleicher Anfang) und Zusammenfuehrungen (gleiches Ende) bleiben auf einer.
    std::vector<std::vector<qreal>> spuren(d.kanten.size());
    if (!geschwungen) {
        struct Quer { size_t kante, stueck; QPointF a, b; };
        QHash<qint64, std::vector<Quer>> hoehen;
        for (size_t i = 0; i < laeufe.size(); ++i) {
            const std::vector<QPointF>& w = laeufe[i].w;
            for (size_t j = 0; j + 1 < w.size(); ++j)
                if (!gleich(ax.q(w[j]), ax.q(w[j + 1])) && !gleich(ax.h(w[j]), ax.h(w[j + 1])))
                    hoehen[std::llround(ax.h(w[j]) + ax.h(w[j + 1]))].push_back({i, j, w[j], w[j + 1]});
        }
        const auto selbe = [](QPointF p, QPointF q) { return gleich(p.x(), q.x()) && gleich(p.y(), q.y()); };
        for (const std::vector<Quer>& s : std::as_const(hoehen)) {
            if (s.size() < 2) continue;
            std::vector<int> netz(s.size());
            std::iota(netz.begin(), netz.end(), 0);
            const auto wurzel = [&](int x) {
                while (netz[size_t(x)] != x) x = netz[size_t(x)] = netz[size_t(netz[size_t(x)])];
                return x;
            };
            for (size_t a = 0; a < s.size(); ++a)
                for (size_t b = a + 1; b < s.size(); ++b)
                    if (selbe(s[a].a, s[b].a) || selbe(s[a].b, s[b].b)) netz[size_t(wurzel(int(a)))] = wurzel(int(b));
            struct Netz { qreal lo, hi; int spur = 0; };
            QHash<int, Netz> netze;
            qreal oben = -1e18, unten = 1e18;
            for (size_t a = 0; a < s.size(); ++a) {
                const qreal lo = std::min(ax.q(s[a].a), ax.q(s[a].b)), hi = std::max(ax.q(s[a].a), ax.q(s[a].b));
                auto it = netze.find(wurzel(int(a)));
                if (it == netze.end()) netze.insert(wurzel(int(a)), {lo, hi});
                else *it = {std::min(it->lo, lo), std::max(it->hi, hi)};
                oben = std::max(oben, std::min(ax.h(s[a].a), ax.h(s[a].b)));
                unten = std::min(unten, std::max(ax.h(s[a].a), ax.h(s[a].b)));
            }
            std::vector<Netz*> folge;
            for (Netz& n : netze) folge.push_back(&n);
            std::sort(folge.begin(), folge.end(), [](const Netz* a, const Netz* b) { return a->lo < b->lo; });
            std::vector<qreal> belegt;
            for (Netz* n : folge) {
                size_t t = 0;
                while (t < belegt.size() && belegt[t] + 6 > n->lo) ++t;
                if (t == belegt.size()) belegt.push_back(0);
                belegt[t] = n->hi;
                n->spur = int(t);
            }
            if (belegt.size() < 2) continue;
            const qreal abstand = std::min<qreal>(10, (unten - oben) / qreal(belegt.size() + 1));
            const qreal mitte0 = (ax.h(s[0].a) + ax.h(s[0].b)) / 2;
            for (size_t a = 0; a < s.size(); ++a) {
                std::vector<qreal>& sp = spuren[s[a].kante];
                sp.resize(laeufe[s[a].kante].w.size() - 1, std::numeric_limits<qreal>::quiet_NaN());
                sp[s[a].stueck] = mitte0 + (netze.value(wurzel(int(a))).spur - (qreal(belegt.size()) - 1) / 2) * abstand;
            }
        }
    }

    for (size_t i = 0; i < d.kanten.size(); ++i) {
        const Kante& k = d.kanten[i];
        if (k.weg.size() < 2) continue;
        const bool schleife = k.von == k.nach;
        const qreal versatz = laeufe[i].versatz;
        Zug z;
        if (schleife) {
            const std::vector<QPointF>& w = k.weg;
            z = {w, std::vector<Art>(w.size() - 1, Gerade), 0, ax};
            if (geschwungen && w.size() == 4) z = {{w[0], w[3]}, {Bogen}, 0, ax};
        } else {
            z = geschwungen ? natuerlich(laeufe[i].w, ax) : klar(laeufe[i].w, ax, spuren[i]);
            if (z.p.size() < 2) continue;
            if (geschwungen && versatz != 0 && z.p.size() == 2) {
                z.art[0] = Bogen;
                z.biegung = versatz * 2;
            }
        }

        QPen stift(f.linie, k.strich == Strich::Dick ? 3 : 1.5);
        if (k.strich == Strich::Punkte) stift.setDashPattern({3, 3});
        stift.setCapStyle(Qt::FlatCap);
        const QPointF spitzeEnde = z.p.back(), spitzeAnfang = z.p.front();
        QPointF vorEnde = z.vorEnde(), vorAnfang = z.vorAnfang();
        if (schleife && z.art[0] == Bogen) {
            //  Schleife: Bogen rechts neben dem Knoten, beide Enden waagrecht.
            const QPointF aus(28, 0);
            vorAnfang = spitzeAnfang + aus;
            vorEnde = spitzeEnde + aus;
        }
        //  Die Linie endet vor der Spitze, sonst ragt der dicke Strich durch die Spitze.
        const auto kuerzen = [&](QPointF& ende, QPointF vor, Spitze s) {
            const QPointF r = ende - vor;
            const qreal l = std::hypot(r.x(), r.y());
            if (s == Spitze::Keine || l < 1e-6) return;
            ende -= r / l * std::min(l, s == Spitze::Pfeil ? kSpitze * 0.8 : 4.0);
        };
        Zug gekuerzt = z;
        kuerzen(gekuerzt.p.back(), vorEnde, k.ende);
        kuerzen(gekuerzt.p.front(), vorAnfang, k.anfang);
        QPainterPath pfad;
        if (schleife && z.art[0] == Bogen) {
            pfad.moveTo(gekuerzt.p.front());
            pfad.cubicTo(vorAnfang + QPointF(0, -6), vorEnde + QPointF(0, 6), gekuerzt.p.back());
        } else {
            pfad = gekuerzt.pfad();
        }
        const bool linieSichtbar = sichtbar(p, pfad.controlPointRect().adjusted(-kSpitze - 3, -kSpitze - 3, kSpitze + 3, kSpitze + 3));
        p.setPen(stift);
        p.setBrush(Qt::NoBrush);
        if (linieSichtbar) ziehe(p, pfad);
        const auto maleSpitze = [&](QPointF spitze, QPointF vor, Spitze s) {
            if (!linieSichtbar) return;
            const QPointF r = spitze - vor;
            const qreal l = std::hypot(r.x(), r.y());
            if (s == Spitze::Keine || l < 1e-6) return;
            const QPointF e = r / l, n(-e.y(), e.x());
            p.setPen(Qt::NoPen);
            if (s == Spitze::Pfeil) {
                p.setBrush(f.linie);
                p.drawPolygon(QPolygonF({spitze, spitze - e * kSpitze + n * 3.5, spitze - e * kSpitze - n * 3.5}));
            } else if (s == Spitze::Kreis) {
                p.setPen(QPen(f.linie, 1.5));
                p.setBrush(f.grund);
                p.drawEllipse(spitze - e * 4, 4, 4);
            } else {
                p.setPen(QPen(f.linie, 1.5));
                const QPointF m = spitze - e * 4;
                p.drawLine(m + (e + n) * 3.5, m - (e + n) * 3.5);
                p.drawLine(m + (e - n) * 3.5, m - (e - n) * 3.5);
            }
        };
        maleSpitze(spitzeEnde, vorEnde, k.ende);
        maleSpitze(spitzeAnfang, vorAnfang, k.anfang);
        linien[i] = pfad.toSubpathPolygons();
        for (const QPolygonF& l : linien[i]) linienRahmen[i] |= l.boundingRect();
        zuege[i] = std::move(z);
    }

    for (size_t i = 0; i < d.kanten.size(); ++i) {
        const Kante& k = d.kanten[i];
        if (k.text.isEmpty() || zuege[i].p.size() < 2) continue;
        const Zug& z = zuege[i];
        const bool schleife = k.von == k.nach;
        const qreal versatz = laeufe[i].versatz;
        //  Neben die Linie statt darauf: am laengsten Stueck in Flussrichtung, auf der Aussenseite des Diagramms.
        const QSizeF t = textGroesse(k.text, schrift);
        const qreal halbQ = (ax.senk ? t.width() : t.height()) / 2, halbH = (ax.senk ? t.height() : t.width()) / 2;
        if (schleife) {
            platziere({k.textMitte}, t, &k.text, i);
            continue;
        }
        //  Zusammenfuehrungen liegen meist am Ziel: ein Stueck naeher an der Quelle gewinnt, wenn es kaum kuerzer ist.
        size_t best = 0;
        qreal laenge = -1;
        for (size_t j = 0; j + 1 < z.p.size(); ++j) {
            //  Geschwungen traegt die Kurve die Beschriftung, nicht der gerade Ansatz am Gruppenrand.
            const qreal l = std::abs(ax.h(z.p[j + 1]) - ax.h(z.p[j])) * (z.art[j] == Gerade ? 1 : 2);
            if (l > laenge * 1.25 + 0.5) { laenge = l; best = j; }
        }
        const QPointF a = z.p[best], b = z.p[best + 1];
        QPointF anker = (a + b) / 2;
        if (z.art[best] == Bogen) anker += ax.pt(0, z.biegung * 0.75);
        qreal seite = versatz != 0 ? vorzeichen(versatz) : 0;
        if (seite == 0 && !gleich(ax.q(anker), ax.q(mitte))) seite = vorzeichen(ax.q(anker) - ax.q(mitte));
        if (seite == 0) seite = ax.senk ? 1 : -1;
        //  Erst beide Seiten, dann entlang der Linie verschoben; zuletzt auf der Linie.
        const qreal zurueck = z.art[best] == Schwung ? vorzeichen(ax.h(a) - ax.h(b)) * (halbH + 4) : 0;
        const qreal abstand = halbQ + (z.art[best] == Schwung ? 10 : 6), schritt = 2 * halbH + 4;
        std::vector<QPointF> orte;
        if (z.art[best] == Schwung) {
            //  Neben einem steilen Ende der Kurve, in der Mitte laeuft sie fast quer. Laufen mehrere Kanten im Ziel
            //  zusammen, teilen sie dort ein Ende: dann am Anfang, aussen an der Zusammenfuehrung.
            const bool zusammen = k.nach >= 0 && eingaenge[size_t(k.nach)] > 1;
            const qreal aussen = vorzeichen(ax.q(b) - ax.q(a)) * (zusammen ? -1 : 1);
            const qreal h = ax.h(a) + (ax.h(b) - ax.h(a)) * (zusammen ? 0.3 : 0.7), q = ax.q(zusammen ? a : b);
            orte.push_back(ax.pt(h, q + aussen * (halbQ + 6)));
            orte.push_back(ax.pt(h, q - aussen * (halbQ + 6)));
        }
        for (const qreal entlang : {0.0, -1.0, 1.0, -2.0, 2.0}) {
            const qreal h = zurueck + entlang * schritt;
            if (entlang != 0 && std::abs(h) > std::abs(ax.h(b) - ax.h(a)) / 2) continue;
            orte.push_back(anker + ax.pt(h, seite * abstand));
            orte.push_back(anker + ax.pt(h, -seite * abstand));
        }
        orte.push_back(anker);
        platziere(orte, t, &k.text, i);
    }

    QColor toenung = akzent;
    toenung.setAlphaF(0.08f);
    for (const Knoten& k : d.knoten) {
        if (!sichtbar(p, k.rect.adjusted(-2, -2, 2, 2))) continue;
        if (k.form == Form::Start || k.form == Form::Gabel) {
            p.setPen(Qt::NoPen);
            p.setBrush(f.text);
            p.drawPath(umriss(k.form, k.rect));
            continue;
        }
        if (k.form == Form::Ende) {
            p.setPen(QPen(f.text, 1.5));
            p.setBrush(f.grund);
            p.drawEllipse(k.rect.adjusted(0.75, 0.75, -0.75, -0.75));
            p.setPen(Qt::NoPen);
            p.setBrush(f.text);
            p.drawEllipse(k.rect.center(), 4.5, 4.5);
            continue;
        }
        const bool entscheidung = k.form == Form::Raute || k.form == Form::Wahl;
        p.setPen(QPen(entscheidung || k.form == Form::Notiz ? akzent : f.rahmen, entscheidung ? 1.3 : 1));
        p.setBrush(f.flaeche);
        p.drawPath(umriss(k.form, k.rect));
        if (k.form == Form::Notiz) {
            p.setBrush(toenung);
            p.drawPath(umriss(k.form, k.rect));
        }
        p.setBrush(Qt::NoBrush);
        if (k.form == Form::Unterprogramm) {
            p.drawLine(QPointF(k.rect.left() + 8, k.rect.top()), QPointF(k.rect.left() + 8, k.rect.bottom()));
            p.drawLine(QPointF(k.rect.right() - 8, k.rect.top()), QPointF(k.rect.right() - 8, k.rect.bottom()));
        } else if (k.form == Form::Zylinder) {
            const qreal ry = std::min<qreal>(12, 6 + k.rect.width() / 40);
            QPainterPath vorne;
            const QRectF oben(k.rect.left(), k.rect.top(), k.rect.width(), 2 * ry);
            vorne.arcMoveTo(oben, 180);
            vorne.arcTo(oben, 180, 180);
            p.drawPath(vorne);
        }
        p.setPen(f.text);
        QRectF innen = k.rect;
        if (k.form == Form::Zylinder) innen.setTop(innen.top() + 2 * std::min<qreal>(12, 6 + k.rect.width() / 40) - kPadY / 2);
        if (!k.text.isEmpty()) maleText(p, k.text, schrift, innen);
    }

    p.setFont(titelSchrift);
    p.setPen(leise);
    for (size_t g = 0; g < d.gruppen.size(); ++g) {
        const QRectF& r = titelRechtecke[g];
        if (r.isNull() || !sichtbar(p, r)) continue;
        p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(ohneMarken(d.gruppen[g].titel), Qt::ElideRight, r.width() + 1));
    }
    p.setFont(schrift);
    for (const Beschriftung& b : beschriftungen) {
        if (!sichtbar(p, b.r.adjusted(-4, -2, 4, 2))) continue;
        if (b.grund) {
            p.setPen(Qt::NoPen);
            p.setBrush(f.grund);
            p.drawRoundedRect(b.r.adjusted(-4, -2, 4, 2), 3, 3);
        }
        p.setPen(leise);
        maleText(p, *b.text, schrift, b.r);
    }
    p.restore();
}

}  // namespace mg::editor::mmd
