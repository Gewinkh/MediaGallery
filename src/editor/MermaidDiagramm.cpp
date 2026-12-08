#include "editor/MermaidDiagramm.h"

#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QTextLayout>
#include <algorithm>
#include <climits>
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

// Beschriftung: Anfuehrungszeichen weg, `<br>` als Zeilenwechsel, Mermaids `#quot;`-Entitaeten.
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
                if (ok && z > 0 && z <= 0x10FFFF && !(z >= 0xD800 && z <= 0xDFFF)) {
                    r += QString::fromUcs4(&z, 1);
                    i = zu;
                    continue;
                }
            }
        }
        r += t[i] == u'\n' ? QChar(QChar::LineSeparator) : t[i];
    }
    return r.trimmed();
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

// Ein Name, der eine Untergruppe meint, ist kein Knoten: Kanten dorthin enden am Kasten.
bool Zerleger::abschliessen() {
    if (!m_stapel.empty()) return false;
    QHash<QString, int> gruppe;
    for (int g = 0; g < int(m_d.gruppen.size()); ++g) gruppe.insert(m_d.gruppen[g].id, g);
    std::vector<int> neu(m_d.knoten.size());
    std::vector<Knoten> bleiben;
    bleiben.reserve(m_d.knoten.size());
    for (size_t k = 0; k < m_d.knoten.size(); ++k) {
        const auto it = gruppe.constFind(m_d.knoten[k].id);
        if (it != gruppe.constEnd() && !m_definiert[k]) {
            neu[k] = -(*it + 1);
        } else {
            neu[k] = int(bleiben.size());
            bleiben.push_back(std::move(m_d.knoten[k]));
        }
    }
    m_d.knoten = std::move(bleiben);
    for (Kante& k : m_d.kanten) {
        k.von = neu[k.von];
        k.nach = neu[k.nach];
    }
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
QSizeF setzeText(QTextLayout& tl, const QString& text, const QFont& f) {
    const QFontMetricsF fm(f);
    qreal wort = 0;
    for (const QStringView w : QStringView(text).split(u' ', Qt::SkipEmptyParts))
        wort = std::max(wort, fm.horizontalAdvance(w.toString()));
    const qreal zeile = std::clamp(std::ceil(wort), kTextBreite, 2 * kTextBreite);
    tl.setText(text);
    tl.setFont(f);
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

void maleText(QPainter& p, const QString& text, const QFont& f, const QRectF& r) {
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
    case Form::Kreis:    p.addEllipse(r); break;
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
    if (form == Form::Kreis) t = a / std::hypot(dx, dy);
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
    bool kopf = false, vorspann = false;
    qsizetype anfang = 0;
    int zeilenNr = 0;
    while (anfang <= quelle.size()) {
        qsizetype ende = quelle.indexOf(u'\n', anfang);
        if (ende < 0) ende = quelle.size();
        const QStringView zeile = quelle.mid(anfang, ende - anfang).trimmed();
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
    if (!kopf || !z.abschliessen()) return std::nullopt;
    return d;
}

void auslegen(Diagramm& d, const QFont& schrift) {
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
    for (int k = 0; k < N; ++k) endGroesse[size_t(k)] = formGroesse(d.knoten[size_t(k)].form, textGroesse(d.knoten[size_t(k)].text, schrift));
    for (int g = 0; g < G; ++g)
        if (!d.gruppen[size_t(g)].titel.isEmpty())
            titel[size_t(g)] = QSizeF(std::ceil(fm.horizontalAdvance(d.gruppen[size_t(g)].titel)), std::ceil(fm.height()));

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
    if (k.form == Form::Kreis) {
        const qreal o = q - ax.q(k.rect.center());
        t = std::sqrt(std::max<qreal>(0, halb * halb - o * o));
    }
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
Zug klar(const std::vector<QPointF>& w, const Achsen& ax) {
    std::vector<QPointF> r{w.front()};
    for (size_t i = 1; i < w.size(); ++i) {
        const QPointF a = w[i - 1], b = w[i];
        if (!gleich(ax.q(a), ax.q(b)) && !gleich(ax.h(a), ax.h(b))) {
            const qreal m = (ax.h(a) + ax.h(b)) / 2;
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
        const qreal b = std::min(fm.horizontalAdvance(gr.titel), std::max<qreal>(0, gr.rect.width() - 24));
        titelRechtecke[g] = QRectF(gr.rect.left() + 12, gr.rect.top() + 6, b, fm.height());
    }
    struct Beschriftung { QRectF r; const QString* text; bool grund; };
    std::vector<Beschriftung> beschriftungen;
    //  Erster Kandidat ohne Knoten oder fruehere Beschriftung darunter; sonst auf der Linie mit deckendem Grund.
    const auto platziere = [&](const std::vector<QPointF>& orte, QSizeF t, const QString* text) {
        const QRectF rahmen(QPointF(0, 0), d.groesse);
        const auto setze = [&](QPointF m) {
            QRectF r(m - QPointF(t.width() / 2, t.height() / 2), t);
            r.moveLeft(std::clamp(r.left(), 0.0, std::max(0.0, rahmen.width() - r.width())));
            r.moveTop(std::clamp(r.top(), 0.0, std::max(0.0, rahmen.height() - r.height())));
            return r;
        };
        //  Am Bildrand verschoben laege sie auf der eigenen Linie.
        const auto frei = [&](const QRectF& r) {
            if (!rahmen.contains(r)) return false;
            const QRectF luft = r.adjusted(-2, -2, 2, 2);
            for (const Knoten& kn : d.knoten)
                if (kn.rect.intersects(luft)) return false;
            for (const Beschriftung& b : beschriftungen)
                if (b.r.intersects(luft)) return false;
            for (const QRectF& t : titelRechtecke)
                if (t.intersects(luft)) return false;
            return true;
        };
        QPointF letzter;
        for (const QPointF& m : orte) {
            const QRectF r(m - QPointF(t.width() / 2, t.height() / 2), t);
            if (frei(r)) {
                beschriftungen.push_back({r, text, false});
                return;
            }
            letzter = m;
        }
        beschriftungen.push_back({setze(letzter), text, true});
    };
    for (size_t i = 0; i < d.kanten.size(); ++i) {
        const Kante& k = d.kanten[i];
        if (k.weg.size() < 2) continue;
        std::vector<QPointF> w = k.weg;
        const bool schleife = k.von == k.nach;
        const int anzahl = schleife || k.von < 0 || k.nach < 0 ? 1 : paare.value(paarSchluessel(k), 1);
        //  Versatz je Richtung der Kante: Hin- und Rueckweg landen so auf verschiedenen Seiten.
        const qreal versatz = anzahl > 1 ? (paarRang[i] - (anzahl - 1) / 2.0) * 2 * kVersatz : 0;
        Zug z;
        if (schleife) {
            z = {w, std::vector<Art>(w.size() - 1, Gerade), 0, ax};
            if (geschwungen && w.size() == 4) z = {{w[0], w[3]}, {Bogen}, 0, ax};
        } else {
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
            const auto gerade = [&](int ende, QPointF& rand, QPointF nach) {
                if (ende < 0) return;
                const Knoten& kn = d.knoten[size_t(ende)];
                const qreal abstand = ax.h(nach) - ax.h(kn.rect.center());
                const qreal halb = ax.senk ? kn.rect.height() / 2 : kn.rect.width() / 2;
                const qreal linie = paarLinie ? *paarLinie : ax.q(kn.rect.center());
                if (std::abs(abstand) > halb + 1) rand = randAuf(kn, ax, linie + versatz, vorzeichen(abstand));
            };
            gerade(k.von, w.front(), w[1]);
            gerade(k.nach, w.back(), w[w.size() - 2]);
            //  Anschluesse liegen um wenige Pixel neben der Mitte; ohne Angleichen entstuende ein Zacken am Knoten.
            for (size_t j = 1; j + 1 < w.size() && std::abs(ax.q(w[j]) - ax.q(w.front())) < 8; ++j)
                w[j] = ax.pt(ax.h(w[j]), ax.q(w.front()));
            for (size_t j = w.size() - 2; j > 0 && std::abs(ax.q(w[j]) - ax.q(w.back())) < 8; --j)
                w[j] = ax.pt(ax.h(w[j]), ax.q(w.back()));
            z = geschwungen ? natuerlich(w, ax) : klar(w, ax);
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
        p.setPen(stift);
        p.setBrush(Qt::NoBrush);
        p.drawPath(pfad);
        const auto maleSpitze = [&](QPointF spitze, QPointF vor, Spitze s) {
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

        if (k.text.isEmpty()) continue;
        //  Neben die Linie statt darauf: am laengsten Stueck in Flussrichtung, auf der Aussenseite des Diagramms.
        const QSizeF t = textGroesse(k.text, schrift);
        const qreal halbQ = (ax.senk ? t.width() : t.height()) / 2, halbH = (ax.senk ? t.height() : t.width()) / 2;
        if (schleife) {
            platziere({k.textMitte}, t, &k.text);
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
        platziere(orte, t, &k.text);
    }

    for (const Knoten& k : d.knoten) {
        const bool entscheidung = k.form == Form::Raute;
        p.setPen(QPen(entscheidung ? akzent : f.rahmen, entscheidung ? 1.3 : 1));
        p.setBrush(f.flaeche);
        p.drawPath(umriss(k.form, k.rect));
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
        maleText(p, k.text, schrift, innen);
    }

    p.setFont(titelSchrift);
    p.setPen(leise);
    for (size_t g = 0; g < d.gruppen.size(); ++g) {
        const QRectF& r = titelRechtecke[g];
        if (r.isNull()) continue;
        p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(d.gruppen[g].titel, Qt::ElideRight, r.width() + 1));
    }
    p.setFont(schrift);
    for (const Beschriftung& b : beschriftungen) {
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
