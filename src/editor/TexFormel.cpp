#include "editor/TexFormel.h"

#include <QFontDatabase>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPen>
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

namespace mg::editor::tex {

struct Mass {
    qreal b, o, u;
};
struct Vorrat::Daten {
    QHash<QString, QFontMetricsF> metrik;               // nach QFont::key()
    QHash<QPair<QString, QString>, Mass> masse;
};
Vorrat::Vorrat() : m_d(std::make_unique<Daten>()) {}
Vorrat::~Vorrat() = default;

namespace {

// Ob die Mathe-Schrift kursive Mathe-Buchstaben (1D434...) hat; sonst kursiv geschnitten.
bool kursivCodes() {
    static const bool ja = [] {
        if (matheFamilie().isEmpty()) return false;
        QFont m(matheFamilie());
        m.setPixelSize(16);
        const QFontMetrics fm(m);
        return fm.inFontUcs4(0x1D44E) && fm.inFontUcs4(0x1D434);
    }();
    return ja;
}

enum Klasse : quint8 { Ord, Op, Bin, Rel, Open, Close, Punct, Inner, Keine };
enum Stil : quint8 { D, T, S, SS };
enum SchriftArt : quint8 { Kursiv, Aufrecht, Fett, Text, TextFett, TextKursiv };

constexpr int kMaxTiefe = 40;
constexpr int kMaxZellen = 2000;

struct Knoten {
    enum Art : quint8 { Zeichen, Liste, Skript, Bruch, Wurzel, Begrenzt, Matrix, Akzent, Leer, Op, Grenzen, StilWechsel,
                        Gross };
    Art art = Zeichen;
    Klasse klasse = Ord;
    SchriftArt schrift = Kursiv;
    quint8 skripte = 0;         // Skript/Grenzen: 1 = hoch, 2 = tief
    qint8 grenzen = 0;          // Op: 1 immer darueber/darunter, 0 nur abgesetzt, -1 nie
    qint8 stil = -1;            // Bruch/StilWechsel: erzwungener Stil
    bool integral = false;
    QString text;               // Zeichen, Op, Begrenzer links, Akzentart
    QString rechts;             // Begrenzer rechts
    QString spalten;            // Matrix: Ausrichtung je Spalte, wiederholt
    qreal mass = 0;             // Leer: em; Bruch: -1 = ohne Strich; Gross: Hoehe in em; Op: Groesse (0 = Name)
    QList<Knoten> kinder;       // Skript/Grenzen: Basis, hoch, tief; Bruch: Zaehler, Nenner; Wurzel: Inhalt, Index
    QList<QList<QList<Knoten>>> zeilen;   // Matrix
    Stil zellStil = T;
};

Knoten liste(QList<Knoten> l = {}) {
    Knoten k;
    k.art = Knoten::Liste;
    k.kinder = std::move(l);
    return k;
}

Knoten zeichen(const QString& t, Klasse k, SchriftArt s) {
    Knoten n;
    n.text = t;
    n.klasse = k;
    n.schrift = s;
    return n;
}

struct Sym {
    const char* name;
    char32_t zeichen;
    Klasse klasse;
};

// Aufrecht ausser den kleinen griechischen Buchstaben (TeX setzt sie kursiv).
constexpr Sym kSymbole[] = {
    {"alpha", U'α', Ord}, {"beta", U'β', Ord}, {"gamma", U'γ', Ord}, {"delta", U'δ', Ord}, {"epsilon", U'ϵ', Ord},
    {"varepsilon", U'ε', Ord}, {"zeta", U'ζ', Ord}, {"eta", U'η', Ord}, {"theta", U'θ', Ord}, {"vartheta", U'ϑ', Ord},
    {"iota", U'ι', Ord}, {"kappa", U'κ', Ord}, {"lambda", U'λ', Ord}, {"mu", U'μ', Ord}, {"nu", U'ν', Ord},
    {"xi", U'ξ', Ord}, {"omicron", U'ο', Ord}, {"pi", U'π', Ord}, {"varpi", U'ϖ', Ord}, {"rho", U'ρ', Ord},
    {"varrho", U'ϱ', Ord}, {"sigma", U'σ', Ord}, {"varsigma", U'ς', Ord}, {"tau", U'τ', Ord}, {"upsilon", U'υ', Ord},
    {"phi", U'ϕ', Ord}, {"varphi", U'φ', Ord}, {"chi", U'χ', Ord}, {"psi", U'ψ', Ord}, {"omega", U'ω', Ord},
    {"Gamma", U'Γ', Ord}, {"Delta", U'Δ', Ord}, {"Theta", U'Θ', Ord}, {"Lambda", U'Λ', Ord}, {"Xi", U'Ξ', Ord},
    {"Pi", U'Π', Ord}, {"Sigma", U'Σ', Ord}, {"Upsilon", U'Υ', Ord}, {"Phi", U'Φ', Ord}, {"Psi", U'Ψ', Ord},
    {"Omega", U'Ω', Ord},
    {"infty", U'∞', Ord}, {"partial", U'∂', Ord}, {"nabla", U'∇', Ord}, {"forall", U'∀', Ord}, {"exists", U'∃', Ord},
    {"nexists", U'∄', Ord}, {"emptyset", U'∅', Ord}, {"varnothing", U'∅', Ord}, {"neg", U'¬', Ord}, {"lnot", U'¬', Ord},
    {"prime", U'′', Ord}, {"angle", U'∠', Ord}, {"triangle", U'△', Ord}, {"ell", U'ℓ', Ord}, {"hbar", U'ℏ', Ord},
    {"Re", U'ℜ', Ord}, {"Im", U'ℑ', Ord}, {"aleph", U'ℵ', Ord}, {"wp", U'℘', Ord}, {"top", U'⊤', Ord},
    {"bot", U'⊥', Ord}, {"degree", U'°', Ord}, {"ldots", U'…', Inner}, {"dots", U'…', Inner}, {"dotsc", U'…', Inner},
    {"cdots", U'⋯', Inner}, {"dotsb", U'⋯', Inner}, {"vdots", U'⋮', Ord}, {"ddots", U'⋱', Inner},
    {"imath", U'ı', Ord}, {"jmath", U'ȷ', Ord}, {"surd", U'√', Ord}, {"square", U'□', Ord}, {"Box", U'□', Ord},
    {"blacksquare", U'■', Ord}, {"checkmark", U'✓', Ord}, {"clubsuit", U'♣', Ord}, {"diamondsuit", U'♢', Ord},
    {"heartsuit", U'♡', Ord}, {"spadesuit", U'♠', Ord}, {"flat", U'♭', Ord}, {"sharp", U'♯', Ord},
    {"backslash", U'\\', Ord}, {"vert", U'|', Ord}, {"Vert", U'‖', Ord}, {"|", U'‖', Ord},
    {"lvert", U'|', Open}, {"rvert", U'|', Close}, {"lVert", U'‖', Open}, {"rVert", U'‖', Close},
    {"langle", U'⟨', Open}, {"rangle", U'⟩', Close}, {"lfloor", U'⌊', Open}, {"rfloor", U'⌋', Close},
    {"lceil", U'⌈', Open}, {"rceil", U'⌉', Close}, {"lbrace", U'{', Open}, {"rbrace", U'}', Close},
    {"{", U'{', Open}, {"}", U'}', Close}, {"%", U'%', Ord}, {"$", U'$', Ord}, {"&", U'&', Ord}, {"#", U'#', Ord},
    {"_", U'_', Ord}, {"colon", U':', Punct}, {"ldotp", U'.', Punct}, {"cdotp", U'·', Punct},
    {"pm", U'±', Bin}, {"mp", U'∓', Bin}, {"times", U'×', Bin}, {"div", U'÷', Bin}, {"cdot", U'⋅', Bin},
    {"ast", U'∗', Bin}, {"star", U'⋆', Bin}, {"circ", U'∘', Bin}, {"bullet", U'∙', Bin}, {"oplus", U'⊕', Bin},
    {"ominus", U'⊖', Bin}, {"otimes", U'⊗', Bin}, {"oslash", U'⊘', Bin}, {"odot", U'⊙', Bin}, {"cap", U'∩', Bin},
    {"cup", U'∪', Bin}, {"sqcap", U'⊓', Bin}, {"sqcup", U'⊔', Bin}, {"vee", U'∨', Bin}, {"lor", U'∨', Bin},
    {"wedge", U'∧', Bin}, {"land", U'∧', Bin}, {"setminus", U'∖', Bin}, {"wr", U'≀', Bin}, {"diamond", U'⋄', Bin},
    {"dagger", U'†', Bin}, {"ddagger", U'‡', Bin}, {"uplus", U'⊎', Bin}, {"amalg", U'⨿', Bin},
    {"triangleleft", U'◁', Bin}, {"triangleright", U'▷', Bin}, {"bigtriangleup", U'△', Bin},
    {"bigtriangledown", U'▽', Bin},
    {"leq", U'≤', Rel}, {"le", U'≤', Rel}, {"geq", U'≥', Rel}, {"ge", U'≥', Rel}, {"neq", U'≠', Rel},
    {"ne", U'≠', Rel}, {"equiv", U'≡', Rel}, {"approx", U'≈', Rel}, {"cong", U'≅', Rel}, {"sim", U'∼', Rel},
    {"simeq", U'≃', Rel}, {"propto", U'∝', Rel}, {"ll", U'≪', Rel}, {"gg", U'≫', Rel}, {"subset", U'⊂', Rel},
    {"supset", U'⊃', Rel}, {"subseteq", U'⊆', Rel}, {"supseteq", U'⊇', Rel}, {"subsetneq", U'⊊', Rel},
    {"supsetneq", U'⊋', Rel}, {"nsubseteq", U'⊈', Rel}, {"in", U'∈', Rel}, {"ni", U'∋', Rel}, {"notin", U'∉', Rel},
    {"perp", U'⊥', Rel}, {"parallel", U'∥', Rel}, {"mid", U'∣', Rel}, {"models", U'⊨', Rel}, {"vdash", U'⊢', Rel},
    {"dashv", U'⊣', Rel}, {"asymp", U'≍', Rel}, {"doteq", U'≐', Rel}, {"prec", U'≺', Rel}, {"succ", U'≻', Rel},
    {"preceq", U'⪯', Rel}, {"succeq", U'⪰', Rel}, {"leqslant", U'⩽', Rel}, {"geqslant", U'⩾', Rel},
    {"lesssim", U'≲', Rel}, {"gtrsim", U'≳', Rel}, {"nleq", U'≰', Rel}, {"ngeq", U'≱', Rel}, {"nless", U'≮', Rel},
    {"ngtr", U'≯', Rel}, {"coloneqq", U'≔', Rel}, {"triangleq", U'≜', Rel}, {"sqsubseteq", U'⊑', Rel},
    {"sqsupseteq", U'⊒', Rel}, {"smile", U'⌣', Rel}, {"frown", U'⌢', Rel}, {"bowtie", U'⋈', Rel},
    {"to", U'→', Rel}, {"rightarrow", U'→', Rel}, {"leftarrow", U'←', Rel}, {"gets", U'←', Rel},
    {"leftrightarrow", U'↔', Rel}, {"Rightarrow", U'⇒', Rel}, {"Leftarrow", U'⇐', Rel},
    {"Leftrightarrow", U'⇔', Rel}, {"implies", U'⟹', Rel}, {"impliedby", U'⟸', Rel}, {"iff", U'⟺', Rel},
    {"mapsto", U'↦', Rel}, {"longrightarrow", U'⟶', Rel}, {"longleftarrow", U'⟵', Rel},
    {"longleftrightarrow", U'⟷', Rel}, {"Longrightarrow", U'⟹', Rel}, {"Longleftarrow", U'⟸', Rel},
    {"Longleftrightarrow", U'⟺', Rel}, {"longmapsto", U'⟼', Rel}, {"uparrow", U'↑', Rel},
    {"downarrow", U'↓', Rel}, {"updownarrow", U'↕', Rel}, {"Uparrow", U'⇑', Rel}, {"Downarrow", U'⇓', Rel},
    {"nearrow", U'↗', Rel}, {"searrow", U'↘', Rel}, {"swarrow", U'↙', Rel}, {"nwarrow", U'↖', Rel},
    {"hookrightarrow", U'↪', Rel}, {"hookleftarrow", U'↩', Rel}, {"rightharpoonup", U'⇀', Rel},
    {"leftharpoonup", U'↼', Rel}, {"rightleftharpoons", U'⇌', Rel},
};

struct Gross {
    const char* name;
    char32_t zeichen;
    bool integral;
};
constexpr Gross kOperatoren[] = {
    {"sum", U'∑', false}, {"prod", U'∏', false}, {"coprod", U'∐', false}, {"bigcup", U'⋃', false},
    {"bigcap", U'⋂', false}, {"bigvee", U'⋁', false}, {"bigwedge", U'⋀', false}, {"bigoplus", U'⨁', false},
    {"bigotimes", U'⨂', false}, {"bigodot", U'⨀', false}, {"biguplus", U'⨄', false}, {"bigsqcup", U'⨆', false},
    {"int", U'∫', true}, {"iint", U'∬', true}, {"iiint", U'∭', true}, {"oint", U'∮', true}, {"oiint", U'∯', true},
};

// Namen ohne Grenzen; die mit Grenzen setzen ihr Unten in Anzeige darunter (lim, max).
constexpr const char* kFunktionen[] = {"arccos", "arcsin", "arctan", "arg", "cos", "cosh", "cot", "coth", "csc", "deg",
                                       "dim", "exp", "hom", "ker", "lg", "ln", "log", "sec", "sin", "sinh", "tan",
                                       "tanh"};
constexpr const char* kGrenzFunktionen[] = {"det", "gcd", "inf", "lim", "liminf", "limsup", "max", "min", "Pr", "sup"};

const QHash<QString, Sym>& symbole() {
    static const QHash<QString, Sym> h = [] {
        QHash<QString, Sym> t;
        for (const Sym& s : kSymbole) t.insert(QString::fromLatin1(s.name), s);
        return t;
    }();
    return h;
}

QString ucs4(char32_t c) { return QString::fromUcs4(&c, 1); }

Klasse klasseVonZeichen(char32_t c) {
    switch (c) {
    case U'+': case U'−': case U'∗': case U'±': case U'×': case U'÷': case U'⋅': case U'·': case U'∘': case U'∪':
    case U'∩': return Bin;
    case U'=': case U'<': case U'>': case U':': case U'≤': case U'≥': case U'≠': case U'≈': case U'≡': case U'∈':
    case U'∉': case U'⊂': case U'⊆': case U'→': case U'←': case U'⇒': case U'⇔': case U'∼': case U'↦': return Rel;
    case U',': case U';': return Punct;
    case U'(': case U'[': case U'⟨': return Open;
    case U')': case U']': case U'!': case U'?': case U'⟩': return Close;
    default: return Ord;
    }
}

bool asciiBuchstabe(QChar c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'); }

// Mathematische Alphabete aus Unicode-Block 1D400; die Luecken liegen im Block "Letterlike Symbols".
char32_t alphabet(char32_t c, char art) {
    const bool gross = c >= U'A' && c <= U'Z', klein = c >= U'a' && c <= U'z';
    if (!gross && !klein && !(c >= U'0' && c <= U'9') && art != 'i') return c;
    switch (art) {
    case 'b':
        if (c >= U'0' && c <= U'9') return 0x1D7D8 + (c - U'0');
        switch (c) {
        case U'C': return U'ℂ'; case U'H': return U'ℍ'; case U'N': return U'ℕ'; case U'P': return U'ℙ';
        case U'Q': return U'ℚ'; case U'R': return U'ℝ'; case U'Z': return U'ℤ'; default: break;
        }
        return gross ? 0x1D538 + (c - U'A') : klein ? 0x1D552 + (c - U'a') : c;
    case 'c':
        switch (c) {
        case U'B': return U'ℬ'; case U'E': return U'ℰ'; case U'F': return U'ℱ'; case U'H': return U'ℋ';
        case U'I': return U'ℐ'; case U'L': return U'ℒ'; case U'M': return U'ℳ'; case U'R': return U'ℛ';
        case U'e': return U'ℯ'; case U'g': return U'ℊ'; case U'o': return U'ℴ'; default: break;
        }
        return gross ? 0x1D49C + (c - U'A') : klein ? 0x1D4B6 + (c - U'a') : c;
    case 'f':
        switch (c) {
        case U'C': return U'ℭ'; case U'H': return U'ℌ'; case U'I': return U'ℑ'; case U'R': return U'ℜ';
        case U'Z': return U'ℨ'; default: break;
        }
        return gross ? 0x1D504 + (c - U'A') : klein ? 0x1D51E + (c - U'a') : c;
    case 'i':
        if (c == U'h') return U'ℎ';
        if (c >= U'α' && c <= U'ω') return 0x1D6FC + (c - U'α');
        switch (c) {
        case U'ϵ': return 0x1D716; case U'ϑ': return 0x1D717; case U'ϕ': return 0x1D719; case U'ϱ': return 0x1D71A;
        case U'ϖ': return 0x1D71B; default: break;
        }
        return gross ? 0x1D434 + (c - U'A') : klein ? 0x1D44E + (c - U'a') : c;
    default: return c;
    }
}

class Zerleger {
public:
    explicit Zerleger(QStringView s) : m_s(s) {}
    QList<Knoten> alles() {
        QList<Knoten> l = folge(0, false, QChar());
        while (!amEnde()) {   // ueberzaehlige `}` oder `\right`: als Text weiter
            fehler = true;
            if (c() == u'\\') l.append(zeichen(QStringLiteral("\\") + befehlLesen(), Ord, Text));
            else l.append(zeichen(QString(c()), Ord, Text)), ++m_p;
            l.append(folge(0, false, QChar()));
        }
        return l;
    }
    bool fehler = false;

private:
    QStringView m_s;
    qsizetype m_p = 0;
    int m_zellen = 0;

    bool amEnde() const { return m_p >= m_s.size(); }
    QChar c() const { return m_s[m_p]; }
    void leer() {
        while (!amEnde() && c().isSpace()) ++m_p;
    }
    QString befehlSehen() const {
        if (amEnde() || c() != u'\\' || m_p + 1 >= m_s.size()) return {};
        qsizetype e = m_p + 1;
        if (!asciiBuchstabe(m_s[e])) return m_s.mid(e, 1).toString();
        while (e < m_s.size() && asciiBuchstabe(m_s[e])) ++e;
        return m_s.mid(m_p + 1, e - m_p - 1).toString();
    }
    QString befehlLesen() {
        const QString b = befehlSehen();
        m_p += 1 + b.size();
        return b;
    }
    QString klammerText();
    QList<Knoten> folge(int tiefe, bool matrix, QChar stopp);
    Knoten mitSkripten(Knoten basis, int tiefe);
    Knoten argument(int tiefe);
    std::optional<Knoten> atom(int tiefe, bool einzeln, QList<Knoten>& davor);
    std::optional<Knoten> befehl(int tiefe, QList<Knoten>& davor);
    QString begrenzer();
    Knoten umgebung(int tiefe);
};

// Roher Inhalt von `{...}` mit verschachtelten Klammern, fuer `\text` und Umgebungsnamen.
QString Zerleger::klammerText() {
    leer();
    if (amEnde() || c() != u'{') {
        fehler = true;
        return {};
    }
    int tief = 0;
    const qsizetype a = m_p + 1;
    for (; !amEnde(); ++m_p) {
        if (c() == u'\\' && m_p + 1 < m_s.size()) {
            ++m_p;
            continue;
        }
        if (c() == u'{') ++tief;
        else if (c() == u'}' && --tief == 0) {
            const QString t = m_s.mid(a, m_p - a).toString();
            ++m_p;
            return t;
        }
    }
    fehler = true;
    return m_s.mid(a).toString();
}

QList<Knoten> Zerleger::folge(int tiefe, bool matrix, QChar stopp) {
    QList<Knoten> out;
    while (true) {
        leer();
        if (amEnde()) break;
        const QChar x = c();
        if (x == u'}' || (!stopp.isNull() && x == stopp)) break;
        if (x == u'&') {
            if (matrix) break;
            ++m_p;
            continue;
        }
        if (x == u'\\') {
            const QString b = befehlSehen();
            if (b == u"right" || b == u"end") break;
            if (b == u"\\" || b == u"cr") {
                if (matrix) break;
                befehlLesen();
                continue;
            }
        }
        if (x == u'^' || x == u'_') {
            out.append(mitSkripten(liste(), tiefe));
            continue;
        }
        std::optional<Knoten> k = atom(tiefe, false, out);
        if (k) out.append(mitSkripten(std::move(*k), tiefe));
    }
    return out;
}

Knoten Zerleger::mitSkripten(Knoten basis, int tiefe) {
    Knoten s;
    s.art = Knoten::Skript;
    s.kinder = {std::move(basis), liste(), liste()};
    while (true) {
        leer();
        if (amEnde() || (c() != u'^' && c() != u'_')) break;
        const int bit = c() == u'^' ? 1 : 2;
        ++m_p;
        Knoten arg = argument(tiefe + 1);
        if (s.skripte & bit) {
            fehler = true;   // doppelt: das erste gilt
            continue;
        }
        s.skripte |= bit;
        s.kinder[bit] = std::move(arg);
    }
    return s.skripte ? s : std::move(s.kinder[0]);
}

Knoten Zerleger::argument(int tiefe) {
    leer();
    if (amEnde()) {
        fehler = true;
        return liste();
    }
    if (c() == u'{') {
        ++m_p;
        Knoten l = liste(folge(tiefe + 1, false, QChar()));
        if (!amEnde() && c() == u'}') ++m_p;
        else fehler = true;
        return l;
    }
    QList<Knoten> davor;
    std::optional<Knoten> k = atom(tiefe + 1, true, davor);
    return k ? std::move(*k) : liste();
}

std::optional<Knoten> Zerleger::atom(int tiefe, bool einzeln, QList<Knoten>& davor) {
    if (tiefe > kMaxTiefe) {
        fehler = true;
        const QString rest = m_s.mid(m_p).toString();
        m_p = m_s.size();
        return zeichen(rest, Ord, Text);
    }
    const QChar x = c();
    if (x == u'{') {
        ++m_p;
        Knoten l = liste(folge(tiefe + 1, false, QChar()));
        if (!amEnde() && c() == u'}') ++m_p;
        else fehler = true;
        return l;
    }
    if (x == u'\\') return befehl(tiefe, davor);
    if (x.isDigit()) {
        qsizetype e = m_p + 1;
        if (!einzeln) {
            while (e < m_s.size() && (m_s[e].isDigit() || (m_s[e] == u'.' && e + 1 < m_s.size() && m_s[e + 1].isDigit())))
                ++e;
        }
        const QString t = m_s.mid(m_p, e - m_p).toString();
        m_p = e;
        return zeichen(t, Ord, Aufrecht);
    }
    if (asciiBuchstabe(x)) {
        ++m_p;
        return zeichen(QString(x), Ord, Kursiv);
    }
    if (x == u'\'') {
        int n = 0;
        while (!amEnde() && c() == u'\'') ++n, ++m_p;
        return zeichen(QString(qMin(n, 4), QChar(0x2032)), Ord, Aufrecht);
    }
    if (x == u'~') {
        ++m_p;
        Knoten l;
        l.art = Knoten::Leer;
        l.mass = 1.0 / 3;
        return l;
    }
    char32_t z = x.unicode();
    if (x.isHighSurrogate() && m_p + 1 < m_s.size() && m_s[m_p + 1].isLowSurrogate()) {
        z = QChar::surrogateToUcs4(x, m_s[m_p + 1]);
        ++m_p;
    }
    ++m_p;
    if (z == U'-') z = U'−';
    if (z == U'*') z = U'∗';
    const bool griechisch = z >= U'α' && z <= U'ω';
    return zeichen(ucs4(z), klasseVonZeichen(z), griechisch ? Kursiv : Aufrecht);
}

QString Zerleger::begrenzer() {
    leer();
    if (amEnde()) {
        fehler = true;
        return QStringLiteral(".");
    }
    if (c() == u'\\') {
        const QString b = befehlLesen();
        if (b == u"{" || b == u"lbrace") return QStringLiteral("{");
        if (b == u"}" || b == u"rbrace") return QStringLiteral("}");
        if (b == u"|" || b == u"Vert" || b == u"lVert" || b == u"rVert") return QStringLiteral("‖");
        if (b == u"vert" || b == u"lvert" || b == u"rvert" || b == u"mid") return QStringLiteral("|");
        if (b == u"langle") return QStringLiteral("⟨");
        if (b == u"rangle") return QStringLiteral("⟩");
        if (b == u"lfloor") return QStringLiteral("⌊");
        if (b == u"rfloor") return QStringLiteral("⌋");
        if (b == u"lceil") return QStringLiteral("⌈");
        if (b == u"rceil") return QStringLiteral("⌉");
        if (b == u"backslash") return QStringLiteral("\\");
        fehler = true;
        return QStringLiteral(".");
    }
    const QChar d = c();
    ++m_p;
    if (QStringView(u"()[]|./<>").contains(d)) {
        if (d == u'<') return QStringLiteral("⟨");
        if (d == u'>') return QStringLiteral("⟩");
        return QString(d);
    }
    fehler = true;
    return QStringLiteral(".");
}

std::optional<Knoten> Zerleger::befehl(int tiefe, QList<Knoten>& davor) {
    const QString b = befehlLesen();
    if (b.isEmpty()) {   // einzelner `\` am Ende
        fehler = true;
        return zeichen(QStringLiteral("\\"), Ord, Text);
    }
    const auto leerRaum = [](qreal em) {
        Knoten l;
        l.art = Knoten::Leer;
        l.mass = em;
        return l;
    };
    if (b == u",") return leerRaum(3.0 / 18);
    if (b == u":" || b == u">") return leerRaum(4.0 / 18);
    if (b == u";") return leerRaum(5.0 / 18);
    if (b == u"!") return leerRaum(-3.0 / 18);
    if (b == u" ") return leerRaum(1.0 / 3);
    if (b == u"quad") return leerRaum(1);
    if (b == u"qquad") return leerRaum(2);
    if (b == u"enspace") return leerRaum(0.5);
    if (b == u"thinspace") return leerRaum(3.0 / 18);
    if (b == u"medspace") return leerRaum(4.0 / 18);
    if (b == u"thickspace") return leerRaum(5.0 / 18);
    if (b == u"negthinspace") return leerRaum(-3.0 / 18);
    if (b == u"hspace" || b == u"hspace*" || b == u"kern" || b == u"mkern") {
        if (b.startsWith(u"hspace")) klammerText();
        return leerRaum(0.5);
    }
    if (const auto it = symbole().constFind(b); it != symbole().constEnd()) {
        const bool griechisch = it->zeichen >= U'α' && it->zeichen <= U'ω';
        return zeichen(ucs4(it->zeichen), it->klasse, griechisch ? Kursiv : Aufrecht);
    }
    for (const Gross& g : kOperatoren) {
        if (b != QLatin1StringView(g.name)) continue;
        Knoten o;
        o.art = Knoten::Op;
        o.klasse = Op;
        o.schrift = Aufrecht;
        o.text = ucs4(g.zeichen);
        o.mass = 1;
        o.integral = g.integral;
        o.grenzen = g.integral ? -1 : 0;
        while (true) {
            leer();
            const QString n = befehlSehen();
            if (n == u"limits") o.grenzen = 1;
            else if (n == u"nolimits") o.grenzen = -1;
            else if (n == u"displaylimits") o.grenzen = 0;
            else break;
            befehlLesen();
        }
        return o;
    }
    const auto funktion = [&](const QString& name, qint8 grenzen) {
        Knoten o;
        o.art = Knoten::Op;
        o.klasse = Op;
        o.schrift = Aufrecht;
        o.text = name;
        o.grenzen = grenzen;
        leer();
        if (befehlSehen() == u"limits") befehlLesen(), o.grenzen = 1;
        else if (befehlSehen() == u"nolimits") befehlLesen(), o.grenzen = -1;
        return o;
    };
    for (const char* f : kFunktionen)
        if (b == QLatin1StringView(f)) return funktion(b, -1);
    for (const char* f : kGrenzFunktionen)
        if (b == QLatin1StringView(f)) return funktion(b, 0);
    if (b == u"operatorname") {
        leer();
        bool mitGrenzen = false;
        if (!amEnde() && c() == u'*') ++m_p, mitGrenzen = true;
        return funktion(klammerText().simplified(), mitGrenzen ? 0 : -1);
    }
    if (b == u"bmod" || b == u"mod") return zeichen(QStringLiteral("mod"), Bin, Aufrecht);
    if (b == u"pmod") {
        Knoten l = liste({leerRaum(1), zeichen(QStringLiteral("("), Open, Aufrecht),
                          zeichen(QStringLiteral("mod"), Ord, Aufrecht), leerRaum(1.0 / 3), argument(tiefe + 1),
                          zeichen(QStringLiteral(")"), Close, Aufrecht)});
        return l;
    }
    if (b == u"frac" || b == u"dfrac" || b == u"tfrac" || b == u"cfrac" || b == u"binom" || b == u"dbinom"
        || b == u"tbinom") {
        Knoten f;
        f.art = Knoten::Bruch;
        f.kinder = {argument(tiefe + 1), argument(tiefe + 1)};
        if (b.endsWith(u"binom")) {
            f.mass = -1;
            f.text = QStringLiteral("(");
            f.rechts = QStringLiteral(")");
        }
        if (b.startsWith(u'd') || b == u"cfrac") f.stil = D;
        else if (b.startsWith(u't')) f.stil = T;
        return f;
    }
    if (b == u"sqrt") {
        Knoten w;
        w.art = Knoten::Wurzel;
        leer();
        Knoten index = liste();
        if (!amEnde() && c() == u'[') {
            ++m_p;
            index = liste(folge(tiefe + 1, false, u']'));
            if (!amEnde() && c() == u']') ++m_p;
            else fehler = true;
        }
        w.kinder = {argument(tiefe + 1), std::move(index)};
        return w;
    }
    if (b == u"text" || b == u"textrm" || b == u"textnormal" || b == u"mbox" || b == u"textup" || b == u"textsf"
        || b == u"texttt" || b == u"hbox")
        return zeichen(klammerText(), Ord, Text);
    if (b == u"textbf") return zeichen(klammerText(), Ord, TextFett);
    if (b == u"textit" || b == u"emph") return zeichen(klammerText(), Ord, TextKursiv);
    if (b == u"mathrm" || b == u"mathsf" || b == u"mathtt" || b == u"mathbf" || b == u"boldsymbol" || b == u"bm"
        || b == u"mathit" || b == u"mathbb" || b == u"mathcal" || b == u"mathscr" || b == u"mathfrak") {
        Knoten arg = argument(tiefe + 1);
        const char art = b == u"mathbb" ? 'b' : (b == u"mathcal" || b == u"mathscr") ? 'c' : b == u"mathfrak" ? 'f' : 0;
        const SchriftArt s = (b == u"mathbf" || b == u"boldsymbol" || b == u"bm") ? Fett
                             : b == u"mathit" ? Kursiv : Aufrecht;
        //  Nur Buchstaben und Ziffern wechseln das Alphabet; Befehle darin (`\mathbf{\alpha}`) behalten ihre Form.
        std::function<void(Knoten&)> umsetzen = [&](Knoten& k) {
            if (k.art == Knoten::Zeichen && k.schrift != Text && k.schrift != TextFett && k.schrift != TextKursiv) {
                const bool lateinisch = !k.text.isEmpty() && (asciiBuchstabe(k.text[0]) || k.text[0].isDigit());
                if (!lateinisch) return;
                if (art) {
                    QString neu;
                    for (const char32_t z : k.text.toUcs4()) neu += ucs4(alphabet(z, art));
                    k.text = neu;
                    k.schrift = Aufrecht;
                } else {
                    k.schrift = s;
                }
            }
            for (Knoten& n : k.kinder) umsetzen(n);
        };
        umsetzen(arg);
        return arg;
    }
    if (b == u"left") {
        Knoten g;
        g.art = Knoten::Begrenzt;
        g.klasse = Inner;
        g.text = begrenzer();
        g.kinder = folge(tiefe + 1, false, QChar());
        if (befehlSehen() == u"right") {
            befehlLesen();
            g.rechts = begrenzer();
        } else {
            fehler = true;
            g.rechts = QStringLiteral(".");
        }
        return g;
    }
    if (b == u"right") {   // ohne `\left`: nur das Zeichen
        fehler = true;
        return zeichen(begrenzer(), Close, Aufrecht);
    }
    if (b == u"middle") return zeichen(begrenzer(), Rel, Aufrecht);
    static const QStringList kGroessen = {QStringLiteral("big"), QStringLiteral("Big"), QStringLiteral("bigg"),
                                          QStringLiteral("Bigg")};
    for (int i = 0; i < kGroessen.size(); ++i) {
        const QString& g = kGroessen[i];
        if (!b.startsWith(g) || b.size() > g.size() + 1) continue;
        const QStringView rest = QStringView(b).mid(g.size());
        if (!rest.isEmpty() && rest != u"l" && rest != u"r" && rest != u"m") continue;
        Knoten k;
        k.art = Knoten::Gross;
        k.text = begrenzer();
        k.mass = 1.2 + 0.6 * i;
        k.klasse = rest == u"l" ? Open : rest == u"r" ? Close : rest == u"m" ? Rel : Ord;
        return k;
    }
    if (b == u"not") {
        leer();
        QList<Knoten> leerDavor;
        std::optional<Knoten> k = amEnde() ? std::nullopt : atom(tiefe + 1, true, leerDavor);
        if (!k) return zeichen(QStringLiteral("/"), Rel, Aufrecht);
        static const QHash<QString, QString> kNicht = {
            {QStringLiteral("="), QStringLiteral("≠")}, {QStringLiteral("∈"), QStringLiteral("∉")},
            {QStringLiteral("⊂"), QStringLiteral("⊄")}, {QStringLiteral("⊆"), QStringLiteral("⊈")},
            {QStringLiteral("≡"), QStringLiteral("≢")}, {QStringLiteral("<"), QStringLiteral("≮")},
            {QStringLiteral(">"), QStringLiteral("≯")}, {QStringLiteral("∼"), QStringLiteral("≁")},
            {QStringLiteral("≤"), QStringLiteral("≰")}, {QStringLiteral("≥"), QStringLiteral("≱")}};
        if (k->art == Knoten::Zeichen && kNicht.contains(k->text)) k->text = kNicht.value(k->text);
        else k->text += QChar(0x0338);
        return k;
    }
    if (b == u"displaystyle" || b == u"textstyle" || b == u"scriptstyle" || b == u"scriptscriptstyle") {
        Knoten s;
        s.art = Knoten::StilWechsel;
        s.stil = b == u"displaystyle" ? D : b == u"textstyle" ? T : b == u"scriptstyle" ? S : SS;
        return s;
    }
    if (b == u"limits" || b == u"nolimits") {   // hinter einem schon gesetzten Operator-Skript
        if (!davor.isEmpty() && davor.last().art == Knoten::Op) davor.last().grenzen = b == u"limits" ? 1 : -1;
        return std::nullopt;
    }
    static const QStringList kAkzente = {
        QStringLiteral("hat"), QStringLiteral("widehat"), QStringLiteral("check"), QStringLiteral("bar"),
        QStringLiteral("overline"), QStringLiteral("underline"), QStringLiteral("vec"), QStringLiteral("overrightarrow"),
        QStringLiteral("overleftarrow"), QStringLiteral("dot"), QStringLiteral("ddot"), QStringLiteral("tilde"),
        QStringLiteral("widetilde"), QStringLiteral("acute"), QStringLiteral("grave"), QStringLiteral("breve"),
        QStringLiteral("boxed"), QStringLiteral("phantom"), QStringLiteral("overbrace"), QStringLiteral("underbrace")};
    if (kAkzente.contains(b)) {
        Knoten a;
        a.art = Knoten::Akzent;
        a.text = b;
        a.kinder = {argument(tiefe + 1)};
        return a;
    }
    if (b == u"overset" || b == u"underset" || b == u"stackrel") {
        Knoten ueber = argument(tiefe + 1);
        Knoten basis = argument(tiefe + 1);
        Knoten g;
        g.art = Knoten::Grenzen;
        g.klasse = basis.art == Knoten::Zeichen ? basis.klasse : Ord;
        if (b == u"stackrel") g.klasse = Rel;
        g.skripte = b == u"underset" ? 2 : 1;
        g.kinder = {std::move(basis), b == u"underset" ? liste() : ueber, b == u"underset" ? ueber : liste()};
        return g;
    }
    if (b == u"color") {
        klammerText();
        return std::nullopt;
    }
    if (b == u"textcolor") {
        klammerText();
        return argument(tiefe + 1);
    }
    if (b == u"begin") return umgebung(tiefe);
    fehler = true;
    return zeichen(QStringLiteral("\\") + b, Ord, Text);
}

Knoten Zerleger::umgebung(int tiefe) {
    const QString name = klammerText().trimmed();
    Knoten m;
    m.art = Knoten::Matrix;
    m.spalten = QStringLiteral("c");
    QString n = name;
    n.remove(u'*');
    if (n == u"pmatrix") m.text = QStringLiteral("("), m.rechts = QStringLiteral(")");
    else if (n == u"bmatrix") m.text = QStringLiteral("["), m.rechts = QStringLiteral("]");
    else if (n == u"Bmatrix") m.text = QStringLiteral("{"), m.rechts = QStringLiteral("}");
    else if (n == u"vmatrix") m.text = QStringLiteral("|"), m.rechts = QStringLiteral("|");
    else if (n == u"Vmatrix") m.text = QStringLiteral("‖"), m.rechts = QStringLiteral("‖");
    else if (n == u"smallmatrix") m.zellStil = S;
    else if (n == u"cases" || n == u"dcases") {
        m.text = QStringLiteral("{");
        m.rechts = QStringLiteral(".");
        m.spalten = QStringLiteral("l");
        if (n == u"dcases") m.zellStil = D;
    } else if (n == u"rcases") {
        m.text = QStringLiteral(".");
        m.rechts = QStringLiteral("}");
        m.spalten = QStringLiteral("l");
    } else if (n == u"aligned" || n == u"align" || n == u"split" || n == u"alignat" || n == u"eqnarray") {
        m.spalten = QStringLiteral("rl");
        m.zellStil = D;
        if (n == u"alignat") klammerText();
    } else if (n == u"gathered" || n == u"gather" || n == u"equation" || n == u"multline") {
        m.zellStil = D;
    } else if (n == u"array") {
        m.spalten.clear();
        for (const QChar x : klammerText())
            if (x == u'l' || x == u'c' || x == u'r') m.spalten += x;
        if (m.spalten.isEmpty()) m.spalten = QStringLiteral("c");
    } else if (n != u"matrix") {
        fehler = true;
    }
    QList<QList<Knoten>> zeile;
    while (true) {
        if (++m_zellen > kMaxZellen) {
            fehler = true;
            break;
        }
        zeile.append(folge(tiefe + 1, true, QChar()));
        leer();
        if (amEnde()) {
            fehler = true;
            break;
        }
        if (c() == u'&') {
            ++m_p;
            continue;
        }
        const QString b = befehlSehen();
        if (b == u"\\" || b == u"cr") {
            befehlLesen();
            leer();
            if (!amEnde() && c() == u'[') {   // Zeilenabstand `\\[2pt]`: uebergangen
                while (!amEnde() && c() != u']') ++m_p;
                if (!amEnde()) ++m_p;
            }
            m.zeilen.append(std::move(zeile));
            zeile = {};
            continue;
        }
        if (b == u"end") {
            befehlLesen();
            if (klammerText().trimmed() != name) fehler = true;
            break;
        }
        //  `}` ohne Gegenstueck in einer Zelle: ueberspringen, sonst bliebe die Schleife stehen.
        fehler = true;
        ++m_p;
    }
    //  Eine leere letzte Zeile hinter `\\` zeichnet TeX nicht.
    const bool leerZeile = zeile.size() == 1 && zeile[0].isEmpty();
    if (!zeile.isEmpty() && !leerZeile) m.zeilen.append(std::move(zeile));
    return m;
}

// ---- Setzen ----

struct Kasten {
    qreal b = 0, o = 0, u = 0;
    qreal kursiv = 0;            // Ueberhang eines kursiven Zeichens: das Hochgestellte rueckt nach
    bool zeichen = false;        // ein einzelnes Zeichen: Skripte ohne Absenkung
    QList<Stueck> s;

    void dazu(Kasten&& k, qreal dx, qreal dy) {
        s.reserve(s.size() + k.s.size());
        for (Stueck& x : k.s) {
            x.pos += QPointF(dx, dy);
            x.flaeche.translate(dx, dy);
            if (!x.pfad.isEmpty()) x.pfad.translate(dx, dy);
            s.append(std::move(x));
        }
    }
};

constexpr qreal faktor(Stil st) { return st <= T ? 1.0 : st == S ? 0.7 : 0.5; }
constexpr Stil skriptStil(Stil st) { return st <= T ? S : SS; }
constexpr Stil bruchStil(Stil st) { return st == D ? T : st == T ? S : SS; }

// Abstand zwischen zwei Atomklassen in 1/18 em; negativ = nur in D und T (TeXbook, Kap. 18).
constexpr int kAbstand[8][8] = {
    //  Ord Op  Bin Rel Open Close Punct Inner
    {0, 3, -4, -5, 0, 0, 0, -3},       // Ord
    {3, 3, 0, -5, 0, 0, 0, -3},        // Op
    {-4, -4, 0, 0, -4, 0, 0, -4},      // Bin
    {-5, -5, 0, 0, -5, 0, 0, -5},      // Rel
    {0, 0, 0, 0, 0, 0, 0, 0},          // Open
    {0, 3, -4, -5, 0, 0, 0, -3},       // Close
    {-3, -3, 0, -3, -3, -3, -3, -3},   // Punct
    {-3, 3, -4, -5, -3, 0, -3, -3},    // Inner
};

class Setzer {
public:
    Setzer(const QFont& basis, Formel& f, Vorrat::Daten& vorrat) : m_basis(basis), m_f(f), m_vorrat(vorrat) {
        m_px = basis.pixelSize() > 0 ? basis.pixelSize() : basis.pointSizeF() > 0 ? basis.pointSizeF() * 96 / 72 : 16;
        m_familie = matheFamilie();
        m_kursivCodes = kursivCodes();
    }
    Kasten folge(const QList<Knoten>& l, Stil st);
    bool fehler = false;

private:
    QFont m_basis;
    Formel& m_f;
    Vorrat::Daten& m_vorrat;
    qreal m_px = 16;
    QString m_familie;
    bool m_kursivCodes = false;
    QHash<quint64, int> m_schriftIndex;
    QList<QString> m_schluessel;                   // QFont::key() je Index in m_f.schriften
    const QFontMetricsF& metrik(int s) { return *m_vorrat.metrik.constFind(m_schluessel[s]); }

    qreal em(Stil st) const { return m_px * faktor(st); }
    qreal strich(Stil st) const { return std::max(0.75, em(st) * 0.05); }
    int schrift(SchriftArt a, qreal px);
    Mass mass(int schrift, const QString& t);
    qreal xHoehe(Stil st) { return metrik(schrift(Aufrecht, em(st))).xHeight(); }
    qreal achse(Stil st) {
        const Mass m = mass(schrift(Aufrecht, em(st)), QStringLiteral("−"));
        const qreal a = (m.o - m.u) / 2;
        return a > 0 && a < em(st) ? a : xHoehe(st) / 2;
    }
    Kasten text(const QString& t, SchriftArt a, Stil st, qreal groesse = 1);
    Kasten knoten(const Knoten& k, Stil st);
    Kasten skripte(const Knoten& k, Stil st);
    Kasten grenzen(Kasten basis, const Knoten* hoch, const Knoten* tief, Stil st);
    Kasten bruch(const Knoten& k, Stil st);
    Kasten wurzel(const Knoten& k, Stil st);
    Kasten umrahmen(Kasten innen, const QString& links, const QString& rechts, Stil st);
    Kasten begrenzer(const QString& d, qreal hoehe, Stil st, bool immerGezeichnet = false);
    Kasten matrix(const Knoten& k, Stil st);
    Kasten akzent(const Knoten& k, Stil st);
    Kasten op(const Knoten& k, Stil st);
};

int Setzer::schrift(SchriftArt a, qreal px) {
    const int p = std::max(6, int(std::lround(px)));
    const quint64 schluessel = (quint64(a) << 32) | quint64(p);
    if (const auto it = m_schriftIndex.constFind(schluessel); it != m_schriftIndex.constEnd()) return *it;
    QFont f = (a >= Text || m_familie.isEmpty()) ? m_basis : QFont(m_familie);
    f.setPixelSize(p);
    f.setBold(a == Fett || a == TextFett);
    f.setItalic(a == TextKursiv || (a == Kursiv && (m_familie.isEmpty() || !m_kursivCodes)));
    f.setUnderline(false);
    f.setStrikeOut(false);
    //  Index als quint8 im Stueck: mehr Schriften gibt es nicht (6 Arten x wenige Groessen).
    if (m_f.schriften.size() >= 255) return 0;
    m_f.schriften.append(f);
    const QString k = f.key();
    if (!m_vorrat.metrik.contains(k)) m_vorrat.metrik.insert(k, QFontMetricsF(f));
    m_schluessel.append(k);
    const int i = int(m_f.schriften.size()) - 1;
    m_schriftIndex.insert(schluessel, i);
    return i;
}

Mass Setzer::mass(int s, const QString& t) {
    const auto k = qMakePair(m_schluessel[s], t);
    if (const auto it = m_vorrat.masse.constFind(k); it != m_vorrat.masse.constEnd()) return *it;
    const QFontMetricsF& fm = metrik(s);
    const QRectF r = fm.tightBoundingRect(t);
    const Mass m{fm.horizontalAdvance(t), r.isEmpty() ? 0 : std::max<qreal>(0, -r.top()),
                 r.isEmpty() ? 0 : std::max<qreal>(0, r.bottom())};
    m_vorrat.masse.insert(k, m);
    return m;
}

Kasten Setzer::text(const QString& t, SchriftArt a, Stil st, qreal groesse) {
    QString zeigen = t;
    if (a == Kursiv && m_kursivCodes) {
        zeigen.clear();
        for (const char32_t z : t.toUcs4()) zeigen += ucs4(alphabet(z, 'i'));
    }
    const int s = schrift(a, em(st) * groesse);
    const Mass m = mass(s, zeigen);
    Kasten k;
    k.b = m.b;
    k.o = m.o;
    k.u = m.u;
    k.zeichen = t.toUcs4().size() == 1;
    if (a == Kursiv) k.kursiv = em(st) * 0.06;
    Stueck x;
    x.art = Stueck::Text;
    x.schrift = quint8(s);
    x.text = zeigen;
    k.s.append(std::move(x));
    return k;
}

Klasse klasseVon(const Knoten& k) {
    switch (k.art) {
    case Knoten::Skript: return k.kinder.isEmpty() ? Ord : klasseVon(k.kinder[0]);
    case Knoten::Leer:
    case Knoten::StilWechsel: return Keine;
    case Knoten::Begrenzt: return Inner;
    default: return k.klasse;
    }
}

Kasten Setzer::folge(const QList<Knoten>& l, Stil st) {
    struct Glied {
        Kasten k;
        Klasse kl;
        Stil st;
    };
    QList<Glied> g;
    g.reserve(l.size());
    Stil aktuell = st;
    for (const Knoten& k : l) {
        if (k.art == Knoten::StilWechsel) {
            aktuell = Stil(k.stil);
            continue;
        }
        if (k.art == Knoten::Leer) {
            Kasten r;
            r.b = k.mass * em(aktuell);
            g.append({std::move(r), Keine, aktuell});
            continue;
        }
        g.append({knoten(k, aktuell), klasseVon(k), aktuell});
    }
    //  Ein Bin ohne linken Partner (Anfang, nach Rel/Open/...) oder vor Rel/Close/Punct ist ein Vorzeichen: Ord.
    Klasse vorher = Keine;
    for (qsizetype i = 0; i < g.size(); ++i) {
        if (g[i].kl == Keine) continue;
        if (g[i].kl == Bin && (vorher == Keine || vorher == Bin || vorher == Op || vorher == Rel || vorher == Open
                               || vorher == Punct))
            g[i].kl = Ord;
        if (g[i].kl == Bin) {
            Klasse danach = Keine;
            for (qsizetype j = i + 1; j < g.size() && danach == Keine; ++j) danach = g[j].kl;
            if (danach == Keine || danach == Rel || danach == Close || danach == Punct) g[i].kl = Ord;
        }
        vorher = g[i].kl;
    }
    Kasten out;
    qreal x = 0;
    Klasse letzte = Keine;
    for (Glied& e : g) {
        if (e.kl != Keine && letzte != Keine) {
            const int a = kAbstand[letzte][e.kl];
            if (a > 0 || (a < 0 && e.st <= T)) x += std::abs(a) / 18.0 * em(e.st);
        }
        out.o = std::max(out.o, e.k.o);
        out.u = std::max(out.u, e.k.u);
        const qreal w = e.k.b;
        out.kursiv = e.k.kursiv;
        out.dazu(std::move(e.k), x, 0);
        x += w;
        if (e.kl != Keine) letzte = e.kl;
    }
    out.b = std::max<qreal>(0, x);
    out.zeichen = g.size() == 1 && g[0].k.zeichen;
    return out;
}

Kasten Setzer::knoten(const Knoten& k, Stil st) {
    switch (k.art) {
    case Knoten::Zeichen: return text(k.text, k.schrift, st);
    case Knoten::Liste: {
        Kasten l = folge(k.kinder, st);
        l.zeichen = false;
        if (k.kinder.size() == 1 && k.kinder[0].art == Knoten::Zeichen) l.zeichen = true;
        return l;
    }
    case Knoten::Skript: return skripte(k, st);
    case Knoten::Bruch: return bruch(k, st);
    case Knoten::Wurzel: return wurzel(k, st);
    case Knoten::Begrenzt: return umrahmen(folge(k.kinder, st), k.text, k.rechts, st);
    case Knoten::Matrix: return matrix(k, st);
    case Knoten::Akzent: return akzent(k, st);
    case Knoten::Op: return op(k, st);
    case Knoten::Grenzen:
        return grenzen(knoten(k.kinder[0], st), (k.skripte & 1) ? &k.kinder[1] : nullptr,
                       (k.skripte & 2) ? &k.kinder[2] : nullptr, st);
    case Knoten::Gross: return begrenzer(k.text, k.mass * em(st), st, true);
    case Knoten::Leer:
    case Knoten::StilWechsel: break;
    }
    return {};
}

Kasten Setzer::op(const Knoten& k, Stil st) {
    if (k.mass <= 0) {
        Kasten t = text(k.text, Aufrecht, st);
        t.zeichen = false;
        return t;
    }
    const qreal g = st == D ? (k.integral ? 2.0 : 1.45) : st == T ? (k.integral ? 1.3 : 1.1) : 1.0;
    Kasten z = text(k.text, Aufrecht, st, g);
    //  Mittig auf die Achse wie TeXs grosse Operatoren.
    const qreal hoch = achse(st) - (z.o - z.u) / 2;
    Kasten out;
    out.b = z.b;
    out.o = z.o + hoch;
    out.u = z.u - hoch;
    out.kursiv = k.integral ? z.b * 0.3 : 0;
    out.dazu(std::move(z), 0, -hoch);
    return out;
}

Kasten Setzer::skripte(const Knoten& k, Stil st) {
    const Knoten& b = k.kinder[0];
    const bool grenzenModus = b.art == Knoten::Op && (b.grenzen > 0 || (b.grenzen == 0 && st == D));
    if (grenzenModus)
        return grenzen(knoten(b, st), (k.skripte & 1) ? &k.kinder[1] : nullptr, (k.skripte & 2) ? &k.kinder[2] : nullptr,
                       st);
    Kasten basis = knoten(b, st);
    const Stil ss = skriptStil(st);
    const qreal E = em(st), es = em(ss), xh = xHoehe(st), theta = strich(st);
    Kasten h, t;
    if (k.skripte & 1) h = knoten(k.kinder[1], ss);
    if (k.skripte & 2) t = knoten(k.kinder[2], ss);
    qreal u = basis.zeichen ? 0 : basis.o - 0.36 * es;
    qreal v = basis.zeichen ? 0 : basis.u + 0.05 * es;
    if (k.skripte & 1) u = std::max({u, st == D ? 0.413 * E : 0.363 * E, h.u + xh / 4});
    if ((k.skripte & 2) && !(k.skripte & 1)) v = std::max({v, 0.15 * E, t.o - 0.8 * xh});
    if ((k.skripte & 3) == 3) {
        v = std::max(v, 0.247 * E);
        if ((u - h.u) - (t.o - v) < 4 * theta) {
            v = 4 * theta - u + h.u + t.o;
            const qreal psi = 0.8 * xh - (u - h.u);
            if (psi > 0) {
                u += psi;
                v -= psi;
            }
        }
    }
    const bool integral = b.art == Knoten::Op && b.integral;
    const qreal hx = basis.b + (integral ? 0 : basis.kursiv);
    const qreal tx = basis.b - (integral ? basis.kursiv : 0);
    Kasten out;
    out.o = basis.o;
    out.u = basis.u;
    qreal ende = basis.b;
    out.dazu(std::move(basis), 0, 0);
    if (k.skripte & 1) {
        out.o = std::max(out.o, u + h.o);
        ende = std::max(ende, hx + h.b);
        out.dazu(std::move(h), hx, -u);
    }
    if (k.skripte & 2) {
        out.u = std::max(out.u, v + t.u);
        ende = std::max(ende, tx + t.b);
        out.dazu(std::move(t), tx, v);
    }
    out.b = ende + 0.05 * E;
    return out;
}

Kasten Setzer::grenzen(Kasten basis, const Knoten* hoch, const Knoten* tief, Stil st) {
    const Stil ss = skriptStil(st);
    const qreal E = em(st);
    Kasten h, t;
    if (hoch) h = knoten(*hoch, ss);
    if (tief) t = knoten(*tief, ss);
    const qreal w = std::max({basis.b, hoch ? h.b : 0, tief ? t.b : 0});
    Kasten out;
    out.b = w;
    out.o = basis.o;
    out.u = basis.u;
    const qreal luecke = 0.15 * E;
    if (hoch) {
        const qreal y = basis.o + luecke + h.u;
        out.o = y + h.o + 0.05 * E;
        const qreal hb = h.b;
        out.dazu(std::move(h), (w - hb) / 2, -y);
    }
    if (tief) {
        const qreal y = basis.u + luecke + t.o;
        out.u = y + t.u + 0.05 * E;
        const qreal tb = t.b;
        out.dazu(std::move(t), (w - tb) / 2, y);
    }
    const qreal bb = basis.b;
    out.dazu(std::move(basis), (w - bb) / 2, 0);
    return out;
}

Kasten Setzer::bruch(const Knoten& k, Stil st) {
    const Stil fs = k.stil >= 0 ? Stil(k.stil) : st;
    const Stil ts = fs == D ? T : bruchStil(fs);
    Kasten z = knoten(k.kinder[0], ts), n = knoten(k.kinder[1], ts);
    const qreal E = em(fs), theta = strich(fs), a = achse(fs);
    const bool linie = k.mass >= 0;
    qreal u = std::max(fs == D ? 0.677 * E : 0.394 * E, 0.0);
    qreal v = fs == D ? 0.686 * E : 0.345 * E;
    if (linie) {
        const qreal phi = fs == D ? 3 * theta : theta;
        u = std::max(u, a + theta / 2 + phi + z.u);
        v = std::max(v, -a + theta / 2 + phi + n.o);
    } else {
        const qreal phi = fs == D ? 7 * theta : 3 * theta;
        const qreal luecke = (u - z.u) - (n.o - v);
        if (luecke < phi) {
            u += (phi - luecke) / 2;
            v += (phi - luecke) / 2;
        }
    }
    const qreal rand = 0.12 * E;
    const qreal w = std::max(z.b, n.b) + 2 * rand;
    Kasten out;
    out.b = w;
    out.o = u + z.o;
    out.u = v + n.u;
    const qreal zb = z.b, nb = n.b;
    out.dazu(std::move(z), (w - zb) / 2, -u);
    out.dazu(std::move(n), (w - nb) / 2, v);
    if (linie) {
        Stueck s;
        s.art = Stueck::Flaeche;
        s.flaeche = QRectF(rand / 2, -a - theta / 2, w - rand, theta);
        out.s.append(std::move(s));
    }
    if (!k.text.isEmpty()) return umrahmen(std::move(out), k.text, k.rechts, fs);
    return out;
}

Kasten Setzer::wurzel(const Knoten& k, Stil st) {
    Kasten x = knoten(k.kinder[0], st);
    const qreal E = em(st), theta = strich(st), xh = xHoehe(st);
    const qreal phi = st == D ? theta + xh / 4 : theta + theta / 4 + 0.05 * E;
    const qreal oben = x.o + phi + theta / 2;           // Mitte des Strichs ueber dem Inhalt
    const qreal unten = std::max(x.u, 0.1 * E);
    const qreal h = oben + unten;
    const qreal ws = std::clamp(0.42 * E + 0.08 * h, 0.5 * E, 1.1 * E);
    qreal vorlauf = 0;
    Kasten idx;
    const bool mitIndex = !k.kinder[1].kinder.isEmpty();
    if (mitIndex) {
        idx = knoten(k.kinder[1], SS);
        vorlauf = std::max<qreal>(0, idx.b - 0.55 * ws);
    }
    QPainterPath p;
    p.moveTo(vorlauf, unten - 0.45 * h);
    p.lineTo(vorlauf + 0.2 * ws, unten - 0.52 * h);
    p.lineTo(vorlauf + 0.5 * ws, unten);
    p.lineTo(vorlauf + ws, -oben);
    p.lineTo(vorlauf + ws + x.b + 0.1 * E, -oben);
    Kasten out;
    out.b = vorlauf + ws + x.b + 0.1 * E;
    out.o = oben + theta / 2 + 0.05 * E;
    out.u = unten + theta / 2;
    Stueck s;
    s.art = Stueck::Strich;
    s.pfad = p;
    s.breite = theta;
    out.s.append(std::move(s));
    out.dazu(std::move(x), vorlauf + ws, 0);
    if (mitIndex) {
        const qreal y = unten - 0.55 * h - idx.u;
        out.o = std::max(out.o, -y + idx.o);
        const qreal ib = idx.b;
        out.dazu(std::move(idx), vorlauf + 0.55 * ws - ib, y);
    }
    return out;
}

Kasten Setzer::umrahmen(Kasten innen, const QString& links, const QString& rechts, Stil st) {
    const qreal a = achse(st), E = em(st);
    const qreal delta = std::max(innen.o - a, innen.u + a);
    const qreal h = std::max(2 * delta * 0.901, 2 * delta - 0.5 * E);
    Kasten l = begrenzer(links, h, st), r = begrenzer(rechts, h, st);
    Kasten out;
    out.o = std::max({l.o, innen.o, r.o});
    out.u = std::max({l.u, innen.u, r.u});
    const qreal lb = l.b, ib = innen.b, rb = r.b;
    out.dazu(std::move(l), 0, 0);
    out.dazu(std::move(innen), lb, 0);
    out.dazu(std::move(r), lb + ib, 0);
    out.b = lb + ib + rb;
    return out;
}

// Bis zur natuerlichen Hoehe das Schriftzeichen, darueber gezeichnet: Schriften haben selten ausreichend Stufen.
Kasten Setzer::begrenzer(const QString& d, qreal hoehe, Stil st, bool immerGezeichnet) {
    const qreal E = em(st), theta = strich(st), a = achse(st);
    if (d.isEmpty() || d == u".") {
        Kasten k;
        k.b = 0.12 * E;
        return k;
    }
    Kasten g = text(d, Aufrecht, st);
    g.zeichen = false;
    const qreal natur = g.o + g.u;
    static const QString kGezeichnet = QStringLiteral("()[]{}|‖⟨⟩⌊⌋⌈⌉");
    if ((!immerGezeichnet && hoehe <= natur * 1.08) || !kGezeichnet.contains(d)) return g;
    hoehe = std::max(hoehe, natur);
    const qreal w = std::clamp(0.28 * E + 0.05 * hoehe, 0.36 * E, 0.8 * E);
    const qreal y0 = -a - hoehe / 2, y1 = -a + hoehe / 2;
    const qreal t = std::max(theta * 1.25, std::min(theta * 2.2, 0.015 * hoehe + theta));
    const QChar z = d[0];
    const bool rechts = z == u')' || z == u']' || z == u'}' || z == u'⟩' || z == u'⌋' || z == u'⌉';
    const auto x = [&](qreal v) { return rechts ? w - v : v; };
    Stueck s;
    s.art = Stueck::Fuellung;
    QPainterPath& p = s.pfad;
    if (z == u'(' || z == u')') {
        const qreal ende = 0.85 * w, bauch = 0.12 * w;
        p.moveTo(x(ende), y0);
        p.cubicTo(x(bauch), y0 + 0.22 * hoehe, x(bauch), y1 - 0.22 * hoehe, x(ende), y1);
        p.cubicTo(x(bauch + 1.9 * t), y1 - 0.22 * hoehe, x(bauch + 1.9 * t), y0 + 0.22 * hoehe, x(ende), y0);
        p.closeSubpath();
    } else if (z == u'[' || z == u']' || z == u'⌊' || z == u'⌋' || z == u'⌈' || z == u'⌉') {
        //  Ein Umriss statt Rechtecke: ueberlappende Rechtecke deckt der Rasterer an der Kante doppelt,
        //  der Fuss wirkte dann gegen den Stamm versetzt.
        const qreal l = 0.3 * w, arm = 0.5 * w;
        const bool oben = z != u'⌊' && z != u'⌋', unten = z != u'⌈' && z != u'⌉';
        p.moveTo(x(l), y0);
        p.lineTo(x(oben ? l + arm : l + t), y0);
        if (oben) p.lineTo(x(l + arm), y0 + t), p.lineTo(x(l + t), y0 + t);
        if (unten) p.lineTo(x(l + t), y1 - t), p.lineTo(x(l + arm), y1 - t), p.lineTo(x(l + arm), y1);
        else p.lineTo(x(l + t), y1);
        p.lineTo(x(l), y1);
        p.closeSubpath();
    } else if (z == u'|' || z == u'‖') {
        if (z == u'|') {
            p.addRect(QRectF((w - t) / 2, y0, t, hoehe));
        } else {
            p.addRect(QRectF(w / 2 - 1.6 * t, y0, t, hoehe));
            p.addRect(QRectF(w / 2 + 0.6 * t, y0, t, hoehe));
        }
    } else {
        s.art = Stueck::Strich;
        s.breite = t * 0.8;
        const qreal m = (y0 + y1) / 2;
        if (z == u'{' || z == u'}') {
            const qreal r = std::min(0.12 * hoehe, 0.35 * E);
            p.moveTo(x(0.85 * w), y0);
            p.quadTo(x(0.5 * w), y0, x(0.5 * w), y0 + r);
            p.lineTo(x(0.5 * w), m - r);
            p.quadTo(x(0.5 * w), m, x(0.15 * w), m);
            p.quadTo(x(0.5 * w), m, x(0.5 * w), m + r);
            p.lineTo(x(0.5 * w), y1 - r);
            p.quadTo(x(0.5 * w), y1, x(0.85 * w), y1);
        } else {   // spitze Klammern
            p.moveTo(x(0.8 * w), y0);
            p.lineTo(x(0.2 * w), m);
            p.lineTo(x(0.8 * w), y1);
        }
    }
    Kasten k;
    k.b = w;
    k.o = -y0;
    k.u = y1;
    k.s.append(std::move(s));
    return k;
}

Kasten Setzer::matrix(const Knoten& k, Stil st) {
    const Stil zs = st >= S ? st : k.zellStil;
    const qreal E = em(st), ez = em(zs);
    QList<QList<Kasten>> zellen;
    int spalten = 0;
    const bool ausgerichtet = k.spalten == u"rl";
    for (const auto& zeile : k.zeilen) {
        QList<Kasten> z;
        for (const QList<Knoten>& zelle : zeile) {
            //  Wie amsmath: rechte Spalten beginnen mit `{}`, so bekommt ein `=` am Anfang seinen Abstand.
            if (ausgerichtet && z.size() % 2 == 1) {
                QList<Knoten> mit{liste()};
                mit.append(zelle);
                z.append(folge(mit, zs));
            } else {
                z.append(folge(zelle, zs));
            }
        }
        spalten = std::max(spalten, int(z.size()));
        zellen.append(std::move(z));
    }
    QList<qreal> breite(spalten, 0), o, u, tinteO, tinteU;
    for (const auto& z : zellen) {
        qreal to = 0, tu = 0;
        for (int c = 0; c < z.size(); ++c) {
            breite[c] = std::max(breite[c], z[c].b);
            to = std::max(to, z[c].o);
            tu = std::max(tu, z[c].u);
        }
        o.append(std::max(to, 0.84 * ez));
        u.append(std::max(tu, 0.36 * ez));
        tinteO.append(to);
        tinteU.append(tu);
    }
    const qreal zeilenLuecke = ausgerichtet || k.text == u"{" ? 0.3 * E : 0.15 * E;
    const auto luecke = [&](int c) {   // vor Spalte c
        if (c == 0) return 0.0;
        if (ausgerichtet) return c % 2 ? 0.0 : 1.5 * E;
        return 1.0 * E;
    };
    qreal gesamtB = 0;
    QList<qreal> spaltenX;
    for (int c = 0; c < spalten; ++c) {
        gesamtB += luecke(c);
        spaltenX.append(gesamtB);
        gesamtB += breite[c];
    }
    qreal gesamtH = 0;
    for (qsizetype r = 0; r < zellen.size(); ++r) gesamtH += o[r] + u[r] + (r ? zeilenLuecke : 0);
    const qreal a = achse(st);
    //  Die Zeilenstuetzen sind unten knapper als oben: Ziffern ohne Unterlaenge stuenden in der Klammer zu hoch,
    //  ihr Fuss ragte unten weiter ueber. Mit Klammern wird daher die Tinte auf die Achse gemittelt.
    qreal versatz = 0;
    if (!zellen.isEmpty() && (!k.text.isEmpty() || !k.rechts.isEmpty())
        && tinteO.first() + tinteU.first() > 0 && tinteO.last() + tinteU.last() > 0) {
        const qreal oben = o.first() - tinteO.first(), unten = u.last() - tinteU.last();
        versatz = std::clamp((oben - unten) / 2, -0.25 * E, 0.25 * E);
    }
    qreal y = -a - gesamtH / 2 - versatz;
    Kasten out;
    out.b = gesamtB;
    out.o = a + gesamtH / 2 + versatz;
    out.u = gesamtH / 2 - a - versatz;
    for (qsizetype r = 0; r < zellen.size(); ++r) {
        if (r) y += zeilenLuecke;
        y += o[r];
        for (int c = 0; c < zellen[r].size(); ++c) {
            const QChar ausr = k.spalten.isEmpty() ? QChar(u'c') : k.spalten[c % k.spalten.size()];
            const qreal frei = breite[c] - zellen[r][c].b;
            const qreal dx = ausr == u'l' ? 0 : ausr == u'r' ? frei : frei / 2;
            out.dazu(std::move(zellen[r][c]), spaltenX[c] + dx, y);
        }
        y += u[r];
    }
    if (k.text.isEmpty() && k.rechts.isEmpty()) return out;
    //  Etwas Luft zwischen Klammer und Zellen wie amsmath.
    Kasten innen;
    innen.o = out.o;
    innen.u = out.u;
    innen.b = out.b + 0.3 * E;
    innen.dazu(std::move(out), 0.15 * E, 0);
    return umrahmen(std::move(innen), k.text, k.rechts, st);
}

Kasten Setzer::akzent(const Knoten& k, Stil st) {
    Kasten b = knoten(k.kinder[0], st);
    const qreal E = em(st), theta = strich(st);
    const QString& art = k.text;
    if (art == u"phantom") {
        b.s.clear();
        return b;
    }
    Kasten out;
    out.b = b.b;
    out.o = b.o;
    out.u = b.u;
    const qreal mitte = b.b / 2 + (b.zeichen ? b.kursiv / 2 : 0);
    const qreal oben = b.o + 0.08 * E;
    Stueck s;
    s.art = Stueck::Strich;
    s.breite = theta;
    QPainterPath& p = s.pfad;
    if (art == u"boxed") {
        const qreal r = 0.2 * E;
        Kasten neu;
        neu.b = b.b + 2 * r;
        neu.o = b.o + r;
        neu.u = b.u + r;
        p.addRect(QRectF(theta / 2, -b.o - r + theta / 2, b.b + 2 * r - theta, b.o + b.u + 2 * r - theta));
        neu.s.append(std::move(s));
        neu.dazu(std::move(b), r, 0);
        return neu;
    }
    if (art == u"bar" || art == u"overline") {
        const qreal w = art == u"bar" && b.zeichen ? std::max(b.b * 0.8, 0.3 * E) : b.b;
        s.art = Stueck::Flaeche;
        s.flaeche = QRectF(mitte - w / 2, -oben - theta, w, theta);
        out.o = oben + theta;
    } else if (art == u"underline") {
        s.art = Stueck::Flaeche;
        s.flaeche = QRectF(0, b.u + 0.1 * E, b.b, theta);
        out.u = b.u + 0.1 * E + theta;
    } else if (art == u"hat" || art == u"widehat" || art == u"check") {
        const qreal w = art == u"widehat" ? std::max(b.b, 0.5 * E) : std::min(std::max(b.b, 0.35 * E), 0.5 * E);
        const qreal h = art == u"widehat" ? 0.2 * E : 0.16 * E;
        const qreal fuss = -oben, spitze = -oben - h;
        const bool umgekehrt = art == u"check";
        p.moveTo(mitte - w / 2, umgekehrt ? spitze : fuss);
        p.lineTo(mitte, umgekehrt ? fuss : spitze);
        p.lineTo(mitte + w / 2, umgekehrt ? spitze : fuss);
        out.o = oben + h + theta;
    } else if (art == u"tilde" || art == u"widetilde") {
        const qreal w = art == u"widetilde" ? std::max(b.b, 0.5 * E) : std::max(std::min(b.b, 0.5 * E), 0.35 * E);
        const qreal h = 0.09 * E, y = -oben - h;
        p.moveTo(mitte - w / 2, y + h / 2);
        p.cubicTo(mitte - w / 4, y - h, mitte - w / 12, y - h, mitte, y);
        p.cubicTo(mitte + w / 12, y + h, mitte + w / 4, y + h, mitte + w / 2, y - h / 2);
        out.o = oben + 2 * h + theta;
    } else if (art == u"vec" || art == u"overrightarrow" || art == u"overleftarrow") {
        const qreal w = art == u"vec" ? std::max(b.b, 0.45 * E) : b.b;
        const qreal y = -oben - 0.1 * E, kopf = 0.13 * E;
        const bool links = art == u"overleftarrow";
        const qreal x0 = mitte - w / 2, x1 = mitte + w / 2;
        p.moveTo(x0, y);
        p.lineTo(x1, y);
        const qreal spitzeX = links ? x0 : x1, rueck = links ? kopf : -kopf;
        p.moveTo(spitzeX + rueck, y - kopf * 0.8);
        p.lineTo(spitzeX, y);
        p.lineTo(spitzeX + rueck, y + kopf * 0.8);
        out.o = oben + 0.1 * E + kopf;
    } else if (art == u"dot" || art == u"ddot") {
        s.art = Stueck::Fuellung;
        const qreal r = 0.055 * E, y = -oben - r;
        if (art == u"dot") p.addEllipse(QPointF(mitte, y), r, r);
        else {
            p.addEllipse(QPointF(mitte - 0.13 * E, y), r, r);
            p.addEllipse(QPointF(mitte + 0.13 * E, y), r, r);
        }
        out.o = oben + 2 * r;
    } else if (art == u"acute" || art == u"grave") {
        const qreal h = 0.15 * E, rechts = art == u"acute" ? 1 : -1;
        p.moveTo(mitte - rechts * 0.06 * E, -oben);
        p.lineTo(mitte + rechts * 0.08 * E, -oben - h);
        out.o = oben + h + theta;
    } else if (art == u"breve") {
        const qreal w = 0.3 * E, h = 0.12 * E;
        p.moveTo(mitte - w / 2, -oben - h);
        p.quadTo(mitte, -oben + h * 0.6, mitte + w / 2, -oben - h);
        out.o = oben + h + theta;
    } else if (art == u"overbrace" || art == u"underbrace") {
        const bool unter = art == u"underbrace";
        const qreal h = 0.25 * E, w = b.b;
        const qreal y0 = unter ? b.u + 0.1 * E : -oben, dir = unter ? 1 : -1;
        p.moveTo(0, y0);
        p.quadTo(0, y0 + dir * h / 2, h / 2, y0 + dir * h / 2);
        p.lineTo(w / 2 - h / 2, y0 + dir * h / 2);
        p.quadTo(w / 2, y0 + dir * h / 2, w / 2, y0 + dir * h);
        p.quadTo(w / 2, y0 + dir * h / 2, w / 2 + h / 2, y0 + dir * h / 2);
        p.lineTo(w - h / 2, y0 + dir * h / 2);
        p.quadTo(w, y0 + dir * h / 2, w, y0);
        if (unter) out.u = b.u + 0.1 * E + h + theta;
        else out.o = oben + h + theta;
    }
    out.s.append(std::move(s));
    out.dazu(std::move(b), 0, 0);
    return out;
}

}  // namespace

QString matheFamilie() {
    static const QString familie = [] {
        for (const char* n : {"STIX Two Math", "Latin Modern Math", "Cambria Math", "TeX Gyre Termes Math", "Libertinus Math",
                              "Noto Sans Math", "DejaVu Math TeX Gyre", "XITS Math", "Asana Math"}) {
            const QString f = QString::fromLatin1(n);
            if (QFontDatabase::hasFamily(f)) return f;
        }
        return QString();
    }();
    return familie;
}

Formel setze(QStringView quelle, const QFont& basis, bool anzeige, Vorrat* vorrat) {
    Formel f;
    if (quelle.size() > kMaxQuelle) {
        quelle = quelle.left(kMaxQuelle);
        f.fehler = true;
    }
    Zerleger z(quelle);
    const QList<Knoten> knoten = z.alles();
    Vorrat eigener;
    Setzer s(basis, f, vorrat ? vorrat->daten() : eigener.daten());
    Kasten k = s.folge(knoten, anzeige ? D : T);
    f.breite = k.b;
    f.oben = k.o;
    f.unten = k.u;
    f.stuecke = std::move(k.s);
    f.fehler = f.fehler || z.fehler || s.fehler;
    return f;
}

void male(QPainter& p, const Formel& f, QPointF grundlinie, const QColor& farbe) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.translate(grundlinie);
    p.setPen(farbe);
    int aktiv = -1;
    for (const Stueck& s : f.stuecke) {
        switch (s.art) {
        case Stueck::Text:
            if (s.schrift >= f.schriften.size()) break;
            if (s.schrift != aktiv) {
                p.setFont(f.schriften[s.schrift]);
                aktiv = s.schrift;
            }
            p.drawText(s.pos, s.text);
            break;
        case Stueck::Flaeche: p.fillRect(s.flaeche, farbe); break;
        case Stueck::Strich:
            p.strokePath(s.pfad, QPen(farbe, s.breite, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            break;
        case Stueck::Fuellung: p.fillPath(s.pfad, farbe); break;
        }
    }
    p.restore();
}

}  // namespace mg::editor::tex
