#include "editor/CodeHighlighter.h"

#include "core/PathUtils.h"
#include "core/SearchPattern.h"
#include "core/TextEncoding.h"

#include "editor/EditorController.h"
#include "editor/TextFoldBar.h"
#include "editor/SyntaxProblems.h"
#include "editor/LanguageTable.h"
#include "editor/MarkdownRender.h"
#include "editor/SyntaxScanner.h"
#include "editor/SteppedLayout.h"


#include <QAbstractTextDocumentLayout>
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QInputMethod>
#include <QQuickItem>
#include <QRunnable>
#include <QSet>
#include <QThreadPool>
#include <QTextDocument>
#include <QFontMetricsF>
#include <QTextBlock>
#include <QTextCursor>
#include <QGlyphRun>
#include <QHash>
#include <QRawFont>
#include <QTextLayout>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <QTextOption>

namespace mg::editor {

namespace {
constexpr qint64 kMaxBytes = 8LL * 1024 * 1024;   // derselbe Deckel wie `Viewer.readTextFile`

//  Kommt das Ergebnis nie an (Kachel zu), faellt das Dokument hier - im GUI-Faden, dem es dann gehoert.
struct Geladen {
    QTextDocument* doc = nullptr;
    bool ok = false;
    ~Geladen() {
        //  Die Zeitgeber des Layouts haengt Qt erst per Nachricht im neuen Faden an; ohne sie stoppte das Loeschen
        //  sie im falschen Faden.
        if (doc)
            if (auto* lay = doc->findChild<QAbstractTextDocumentLayout*>(QString(), Qt::FindDirectChildrenOnly))
                QCoreApplication::sendPostedEvents(lay, QEvent::MetaCall);
        delete doc;
    }
};

SyntaxPalette aktuellePalette() {
    return activeController() ? activeController()->palette() : paletteForProfile(EditorProfile::Nightfall);
}

//  Gehoert der App, nicht der Kachel: ein Pool als Member wartete beim Schliessen auf den laufenden Faden (bis 435 ms).
QThreadPool* ladePool() {
    static QPointer<QThreadPool> p;
    if (!p) {
        p = new QThreadPool(QCoreApplication::instance());
        p->setObjectName(QStringLiteral("mgTextLoad"));
        p->setMaxThreadCount(2);
        //  Jeder Faden haelt eigene Schriften samt Formungstabellen: sie gehen mit ihm, nicht erst nach Qts 30 s.
        p->setExpiryTimeout(0);
    }
    return p;
}
}  // namespace

namespace {
//  Bis IPA (U+02AF). Darueber verbinden Schriften Tonzeichen (Noto Sans Mono U+02E5-02E9), dann folgen kombinierende
//  Zeichen, Schriften mit Pflichtformung und Emoji-Folgen; Steuerzeichen bleiben aussen vor.
bool zeileOhneFormung(QStringView t) {
    for (const QChar c : t) {
        const char16_t u = c.unicode();
        if (u != u'\t' && (u < 0x20 || (u >= 0x7f && u < 0xa0) || u >= 0x2b0)) return false;
    }
    return true;
}
}  // namespace

bool hatMerkmal(const QByteArray& tisch, std::initializer_list<const char*> merkmale) {
    const qsizetype n = tisch.size();
    if (n == 0) return false;
    if (n < 10) return true;
    const auto* d = reinterpret_cast<const uchar*>(tisch.constData());
    const auto u16 = [d](qsizetype o) { return qsizetype(d[o]) << 8 | d[o + 1]; };
    const qsizetype liste = u16(6);
    if (liste == 0) return false;
    if (liste + 2 > n) return true;
    const qsizetype anzahl = u16(liste);
    if (liste + 2 + anzahl * 6 > n) return true;
    for (qsizetype i = 0; i < anzahl; ++i)
        for (const char* m : merkmale)
            if (std::memcmp(d + liste + 2 + i * 6, m, 4) == 0) return true;
    return false;
}

namespace {
//  Jedes Paar druckbarer ASCII-Zeichen genau einmal (de-Bruijn-Folge), dann jedes Zeichen bis U+02AF zwischen
//  Buchstaben und am Stueck, dazu laengere Ligaturausloeser.
const QString& formungsProbe() {
    static const QString probe = [] {
        QString s;
        for (char16_t i = 0x20; i < 0x7f; ++i) {
            s += QChar(i);
            for (char16_t j = i + 1; j < 0x7f; ++j) s += QChar(i), s += QChar(j);
        }
        s += u' ';
        for (char16_t c = 0xa0; c < 0x2b0; ++c) s += u'x', s += QChar(c), s += u'a';
        for (char16_t c = 0xa0; c < 0x2b0; ++c) s += QChar(c);
        s += QStringLiteral(" ffi ffl Nr. www === !== <=> --> <!-- /** */ ... ::= |||> <<= >>= && || 0xF \t");
        s += u'\t';
        return s;
    }();
    return probe;
}

QFont ohneFormung(QFont f) {
    f.setStyleStrategy(QFont::StyleStrategy(f.styleStrategy() | QFont::PreferNoShaping));
    return f;
}

//  Nach Merkmalen statt nach QFontInfo::fixedPitch: Fontconfig fuehrt Noto Sans Mono nicht als Festbreite.
bool festeBreite(const QFont& f) {
    const QFontMetricsF fm(f);
    const qreal breite = fm.horizontalAdvance(QLatin1Char('M'));
    for (char16_t c = 0x20; c < 0x7f; ++c)
        if (fm.horizontalAdvance(QChar(c)) != breite) return false;
    return breite > 0;
}

//  Ligaturen, Kontextvarianten und Unterschneidung wendet nur HarfBuzz an.
bool ohneFormungsMerkmale(const QRawFont& f) {
    return f.isValid() && f.fontTable("kern").isEmpty()
           && !hatMerkmal(f.fontTable("GSUB"), {"liga", "clig", "calt", "rlig", "rclt"})
           && !hatMerkmal(f.fontTable("GPOS"), {"kern", "dist"});
}

//  Probe mit und ohne Formung: gleiche Glyphen an gleichen Stellen, und jede beteiligte Schrift, Rueckfaelle
//  eingeschlossen, ohne Formungsmerkmale. Qt liefert die Laeufe je Weg in anderer Folge, darum sortiert.
bool gleicheLaeufe(const QFont& f) {
    const auto laeufe = [](const QFont& schrift) {
        QTextLayout tl(formungsProbe(), schrift);
        tl.beginLayout();
        tl.createLine().setLineWidth(1e6);
        tl.endLayout();
        QList<QGlyphRun> r = tl.glyphRuns();
        std::sort(r.begin(), r.end(), [](const QGlyphRun& x, const QGlyphRun& y) {
            const qreal ax = x.positions().isEmpty() ? 0 : x.positions().first().x();
            const qreal bx = y.positions().isEmpty() ? 0 : y.positions().first().x();
            return ax < bx;
        });
        return r;
    };
    const QList<QGlyphRun> a = laeufe(f), b = laeufe(ohneFormung(f));
    if (a.size() != b.size()) return false;
    for (qsizetype i = 0; i < a.size(); ++i) {
        const QRawFont& x = a.at(i).rawFont();
        const QRawFont& y = b.at(i).rawFont();
        if (x.familyName() != y.familyName() || x.styleName() != y.styleName() || x.pixelSize() != y.pixelSize()
            || a.at(i).glyphIndexes() != b.at(i).glyphIndexes() || a.at(i).positions() != b.at(i).positions()
            || !ohneFormungsMerkmale(x))
            return false;
    }
    return true;
}
}  // namespace

namespace {
std::mutex formungSperre;
QHash<QFont, bool> formungGemerkt;

std::optional<bool> formungBekannt(const QFont& schrift) {
    const std::lock_guard<std::mutex> l(formungSperre);
    if (const auto it = formungGemerkt.constFind(schrift); it != formungGemerkt.cend()) return *it;
    return std::nullopt;
}
}  // namespace

bool formungEntbehrlich(const QFont& schrift) {
    if (const std::optional<bool> b = formungBekannt(schrift)) return *b;
    //  Fett und kursiv tragen Ueberschrift und Betonung; jede Schnittdatei kann eigene Merkmale haben.
    QFont fett = schrift, kursiv = schrift;
    fett.setBold(true);
    kursiv.setItalic(true);
    bool ok = true;
    for (const QFont& f : {schrift, fett, kursiv})
        ok = ok && festeBreite(f) && ohneFormungsMerkmale(QRawFont::fromFont(f)) && gleicheLaeufe(f);
    const std::lock_guard<std::mutex> l(formungSperre);
    formungGemerkt.insert(schrift, ok);
    return ok;
}

//  Der Faden erreicht seinen Besitzer nur unter dieser Sperre; der Destruktor kappt sie, statt zu warten.
struct LadeAnker {
    std::mutex m;
    CodeHighlighter* besitzer = nullptr;
};

Highlighter::Highlighter(QTextDocument* doc, const SyntaxPalette& palette)
    : QSyntaxHighlighter(doc), m_palette(palette), m_schlichtErlaubt(qEnvironmentVariable("MG_EDITOR_SCHLICHT") != u"0") {
    rebuildFormats();
}

void Highlighter::rebuildFormats() {
    for (int i = 0; i < int(Tok::Count); ++i) {
        QTextCharFormat f;
        f.setForeground(m_palette.colorFor(Tok(i)));
        //  Zwei Klassen tragen zusaetzlich eine Schriftauszeichnung - sie
        //  bedeuten in Markdown genau das, und ohne sie saehe eine Ueberschrift
        //  aus wie gewoehnlicher Text in einer anderen Farbe.
        if (Tok(i) == Tok::Heading)  f.setFontWeight(QFont::Bold);
        if (Tok(i) == Tok::Emphasis) f.setFontItalic(true);
        m_formats[i] = f;
    }
    if (m_geprueft) {
        const QFont::StyleStrategy s = ohneFormung(m_schrift).styleStrategy();
        for (int i = 0; i < int(Tok::Count); ++i) {
            m_schlicht[i] = m_formats[i];
            m_schlicht[i].setFontStyleStrategy(s);
        }
        m_grundSchlicht = QTextCharFormat();
        m_grundSchlicht.setFontStyleStrategy(s);
    }
}

bool Highlighter::schriftErlaubt() {
    if (!m_schlichtErlaubt) return false;
    if (const QFont f = document()->defaultFont(); !m_geprueft || f != m_schrift) {
        m_schrift = f;
        m_geprueft = true;
        const std::optional<bool> bekannt = formungBekannt(f);
        if (bekannt || thread() != QCoreApplication::instance()->thread()) {
            m_ohneFormung = bekannt ? *bekannt : formungEntbehrlich(f);
        } else {
            //  Die erste Probe kostet bis ~60 ms: im GUI-Faden bleibt es solange geformt, danach wird neu gefaerbt.
            m_ohneFormung = false;
            ladePool()->start(QRunnable::create([selbst = QPointer<Highlighter>(this), f] {
                formungEntbehrlich(f);
                QMetaObject::invokeMethod(QCoreApplication::instance(), [selbst] {
                    if (selbst) selbst->schriftPruefen();
                }, Qt::QueuedConnection);
            }));
        }
        rebuildFormats();
    }
    return m_ohneFormung;
}

void Highlighter::schriftPruefen() {
    const bool vorher = m_geprueft && m_ohneFormung;
    const QFont alt = m_schrift;
    m_geprueft = false;
    if (schriftErlaubt() != vorher || (m_ohneFormung && alt.styleStrategy() != m_schrift.styleStrategy())) rehighlight();
}

void Highlighter::setLanguageId(const QString& id) {
    if (id == m_languageId) return;
    m_languageId = id;
    rehighlight();
}

void Highlighter::setPalette(const SyntaxPalette& p) {
    m_palette = p;
    rebuildFormats();
    rehighlight();
}

void Highlighter::highlightBlock(const QString& text) {
    const LanguageDef& def = languageForId(m_languageId);
    //  Ohne Formung legt Qt einen Breitenschritt rund ein Viertel schneller aus, im Bild gleich (formungEntbehrlich).
    //  Qt dehnt einen Bereich ueber einen Eingabevorschlag in der Zeile: der muss dann selbst sicher sein.
    const bool schlicht = !text.isEmpty() && schriftErlaubt() && zeileOhneFormung(text)
                          && zeileOhneFormung(currentBlock().layout()->preeditAreaText());
    if (schlicht) setFormat(0, int(text.size()), m_grundSchlicht);
    if (def.kind == ScannerKind::PlainText) {
        setCurrentBlockState(0);
        return;
    }
    //  `previousBlockState` ist -1 fuer den ersten Block bzw. fuer einen, der
    //  noch nie gefaerbt wurde - der Zerleger versteht das als „nichts offen".
    const int zustandRein = qMax(0, previousBlockState());

    SpanList spans;
    const int zustandRaus = scanLine(text, def, zustandRein, spans);
    const QTextCharFormat* formate = schlicht ? m_schlicht : m_formats;
    for (const Span& s : spans)
        setFormat(int(s.start), int(s.length), formate[int(s.tok)]);

    setCurrentBlockState(zustandRaus);
}

CodeHighlighter::CodeHighlighter(QObject* parent) : QObject(parent), m_anker(std::make_shared<LadeAnker>()) {
    m_anker->besitzer = this;
    if (EditorController* c = activeController()) {
        connect(c, &EditorController::paletteChanged, this, [this] {
            if (m_highlighter && activeController())
                m_highlighter->setPalette(activeController()->palette());
        });
    }
}

CodeHighlighter::~CodeHighlighter() {
    if (m_abort) m_abort->store(true);
    const std::lock_guard<std::mutex> l(m_anker->m);
    m_anker->besitzer = nullptr;
}

void CodeHighlighter::setDocument(QQuickTextDocument* d) {
    if (d == m_quickDoc) return;
    if (m_quickDoc) disconnect(m_quickDoc, nullptr, this, nullptr);
    m_quickDoc = d;
    if (d) connect(d, &QQuickTextDocument::textDocumentChanged, this, [this] { neuAufbauen(); });
    neuAufbauen();
    emit documentChanged();
}

void CodeHighlighter::cancelLoad() {
    if (m_abort) m_abort->store(true);
    ++m_generation;
    m_fertig.reset();
    m_waerme.clear();
    if (m_lineHint != 0 || m_foldHint) {
        m_lineHint = 0;
        m_foldHint = false;
        emit hintsChanged();
    }
    if (m_loading) {
        m_loading = false;
        emit loadingChanged();
    }
}

void CodeHighlighter::loadFile(const QString& pathOrUrl) {
    cancelLoad();
    m_loading = true;
    emit loadingChanged();
    //  Erst nach dem laufenden Ereignis: beim Bau der Flaeche kommt `source` vor Dokument und Breite der TextEdit.
    const int gen = m_generation;
    QMetaObject::invokeMethod(this, [this, gen, pfad = mg::toLocalPath(pathOrUrl)] {
        if (gen == m_generation) starten(pfad);
    }, Qt::QueuedConnection);
}

//  Das Layout wartet auf die Breite, die die Flaeche NACH den Hinweisen hat; der GUI-Faden legt sie hier ab.
struct LadeUebergabe {
    std::mutex m;
    std::condition_variable cv;
    std::optional<md::LayoutVorgabe> vorgabe;
};

void CodeHighlighter::starten(const QString& pfad) {
    if (!m_quickDoc || !m_quickDoc->textDocument()) {
        cancelLoad();
        return;
    }
    const QTextDocument* jetzt = m_quickDoc->textDocument();
    m_abort = std::make_shared<std::atomic<bool>>(false);
    const int gen = m_generation;
    auto ueber = std::make_shared<LadeUebergabe>();
    ladePool()->start(QRunnable::create([anker = m_anker, gen, abort = m_abort, ueber, pfad,
                                         schrift = jetzt->defaultFont(), rand = jetzt->documentMargin(),
                                         designMetrik = jetzt->useDesignMetrics(), sprache = m_languageId,
                                         palette = aktuellePalette(), tab = m_tabWidth, ziel = thread()] {
        QFile f(pfad);
        const bool ok = f.open(QIODevice::ReadOnly);
        const QString text = ok ? mg::decodeUnknownText(f.read(kMaxBytes)) : QString();
        if (abort->load()) return;
        //  Die Zeilenzahl gleich, nicht erst nach den Abtastungen (20.000 Zeilen C++: 2 statt 291 ms): an ihr haengt der
        //  Ladeplatzhalter. Gezaehlt wie `setPlainText` Bloecke trennt; die genaue Zahl folgt mit den Hinweisen.
        {
            int vorab = 1;
            const qsizetype n = text.size();
            for (qsizetype i = 0; i < n; ++i) {
                const char16_t c = text.at(i).unicode();
                if (c == u'\n' || c == u'\u2029' || (c == u'\r' && (i + 1 == n || text.at(i + 1) != u'\n'))) ++vorab;
            }
            const std::lock_guard<std::mutex> l(anker->m);
            if (CodeHighlighter* b = anker->besitzer)
                QMetaObject::invokeMethod(b, [b, gen, vorab] { b->zeilenVorab(gen, vorab); }, Qt::QueuedConnection);
        }
        //  Zaehlen und Abtasten an einem schlichten Dokument: das echte bekommt sein Layout VOR dem Text. Entstand es erst
        //  am vollen Dokument, legte Qt beim ersten Tastendruck alle Zeilen neu aus (20.000 Zeilen: 2 s im GUI-Faden).
        auto roh = std::make_unique<QTextDocument>();
        roh->setPlainText(text);
        if (abort->load()) return;
        const LanguageDef& def = languageForId(sprache);
        const int zeilen = roh->blockCount();
        FoldVorrat falt{sprache, tab, scanFolds(roh.get(), def, tab)};
        const bool falten = !falt.bereiche.isEmpty();
        //  Beide Durchgaenge liefen sonst beim Anhaengen im GUI-Faden (20.000 Zeilen C++: 25 und 42 ms).
        ProblemVorrat probleme{sprache, pfad, scanProblems(roh.get(), def, pfad)};
        {
            const std::lock_guard<std::mutex> l(anker->m);
            if (CodeHighlighter* b = anker->besitzer)
                QMetaObject::invokeMethod(b, [b, gen, ueber, zeilen, falten] {
                    b->hinweise(gen, ueber, zeilen, falten);
                }, Qt::QueuedConnection);
        }
        {
            std::unique_lock<std::mutex> l(ueber->m);
            while (!ueber->vorgabe && !abort->load()) ueber->cv.wait_for(l, std::chrono::milliseconds(20));
        }
        if (abort->load()) return;
        const md::LayoutVorgabe& v = *ueber->vorgabe;
        QTextOption opt = v.option;
        opt.setTextDirection(md::inhaltsRichtung(*roh, v.ohneRichtung));
        roh.reset();
        auto doc = std::make_unique<QTextDocument>();
        //  Vor allem anderen: ein spaeter getauschtes Layout legte das ganze Dokument noch einmal aus.
        //  MG_EDITOR_STUFEN=0 laesst Qts Layout allein (Vergleichslaeufe).
        static const bool gestuft = qgetenv("MG_EDITOR_STUFEN") != "0";
        SteppedLayout* stufen = gestuft ? new SteppedLayout(doc.get()) : nullptr;
        if (stufen) doc->setDocumentLayout(stufen);
        doc->setDefaultFont(schrift);
        doc->setDocumentMargin(rand);
        doc->setUseDesignMetrics(designMetrik);
        doc->setDefaultTextOption(opt);
        if (v.width > 0) {
            doc->setTextWidth(v.width);
            doc->documentLayout();
        }
        //  Vor dem Text angehaengt: so faerbt er beim Einfuegen gleich mit, und das Layout formt nur einmal.
        auto* faerber = new Highlighter(doc.get(), palette);
        faerber->setLanguageId(sprache);
        doc->setPlainText(text);
        if (abort->load()) return;
        //  Qt sucht Rueckfallschriften je Faden neu (bis 25 ms je Zeichen in FcFontMatch): der GUI-Faden tut es, waehrend
        //  hier noch ausgelegt wird, statt im ersten Rollen nach dem Einhaengen.
        if (auto vorrat = md::rueckfallZeichen(*doc); !vorrat.isEmpty()) {
            const std::lock_guard<std::mutex> l(anker->m);
            if (CodeHighlighter* b = anker->besitzer)
                QMetaObject::invokeMethod(b, [b, gen, vorrat = std::move(vorrat)]() mutable {
                    b->vorwaermen(gen, std::move(vorrat));
                }, Qt::QueuedConnection);
        }
        //  Nicht ganz auslegen: das waren ~500 der ~570 ms bis zum Text; den Rest legen die Schritte im GUI-Faden nach,
        //  die Ansicht haelt dabei ihre oberste Zeile.
        if (v.width > 0) md::layoutAbschliessen(*doc, abort.get());
        if (abort->load()) return;
        doc->setProperty(kFoldVorrat, QVariant::fromValue(std::move(falt)));
        doc->setProperty(kProblemVorrat, QVariant::fromValue(std::move(probleme)));
        //  Umziehen nur mit lebendem Besitzer: sonst faellt das Dokument hier, in seinem eigenen Faden. Mit ihm haelt
        //  es allein die Nachricht; geht er vorher, loescht Qt sie samt Dokument im GUI-Faden.
        const std::lock_guard<std::mutex> l(anker->m);
        CodeHighlighter* b = anker->besitzer;
        if (!b) return;
        doc->moveToThread(ziel);
        auto r = std::make_shared<Geladen>();
        r->doc = doc.release();
        r->ok = ok;
        QMetaObject::invokeMethod(b, [b, gen, r = std::move(r)] {
            b->fertig(gen, std::exchange(r->doc, nullptr), r->ok);
        }, Qt::QueuedConnection);
    }));
}

void CodeHighlighter::zeilenVorab(int generation, int zeilen) {
    if (generation != m_generation || zeilen == m_lineHint) return;
    m_lineHint = zeilen;
    emit hintsChanged();
}

void CodeHighlighter::hinweise(int generation, const std::shared_ptr<LadeUebergabe>& ueber, int zeilen, bool falten) {
    if (generation != m_generation) return;
    if (zeilen != m_lineHint || falten != m_foldHint) {
        m_lineHint = zeilen;
        m_foldHint = falten;
        emit hintsChanged();
    }
    //  Anker und Bindungen ziehen sofort nach, Layouts der Flaeche erst beim Polieren: erst danach steht die Breite.
    QMetaObject::invokeMethod(this, [this, generation, ueber] {
        if (generation != m_generation || !m_quickDoc || !m_quickDoc->textDocument()) return;
        const QTextDocument* jetzt = m_quickDoc->textDocument();
        //  Alles, was die TextEdit am Dokument einstellt: weicht davon etwas ab, legt sie beim Einhaengen neu aus.
        md::LayoutVorgabe v;
        v.width = jetzt->textWidth();
        if (const auto* edit = qobject_cast<QQuickItem*>(m_quickDoc->parent()); edit && v.width <= 0)
            v.width = edit->width() - edit->property("leftPadding").toReal() - edit->property("rightPadding").toReal();
        v.option = jetzt->defaultTextOption();
        v.ohneRichtung = QGuiApplication::inputMethod()->inputDirection();
        {
            const std::lock_guard<std::mutex> l(ueber->m);
            ueber->vorgabe = v;
        }
        ueber->cv.notify_one();
    }, Qt::QueuedConnection);
}

void CodeHighlighter::fertig(int generation, QTextDocument* doc, bool ok) {
    std::unique_ptr<QTextDocument> halter(doc);
    if (generation != m_generation) return;
    m_fertig = std::move(halter);
    m_loading = false;
    emit loadingChanged();
    emit loaded(ok);
}

void CodeHighlighter::vorwaermen(int generation, QList<std::pair<QFont, QString>> vorrat) {
    if (generation != m_generation) return;
    m_waerme = std::move(vorrat);
    if (!m_waermeLaeuft) waermeSchritt();
}

void CodeHighlighter::waermeSchritt() {
    m_waermeLaeuft = md::rueckfallWaermen(m_waerme, 4);
    if (m_waermeLaeuft) QMetaObject::invokeMethod(this, &CodeHighlighter::waermeSchritt, Qt::QueuedConnection);
}

bool CodeHighlighter::adoptLoaded() {
    if (!m_fertig || !m_quickDoc) return false;
    QTextDocument* neu = m_fertig.release();
    auto* edit = qobject_cast<QQuickItem*>(m_quickDoc->parent());
    neu->setParent(edit);
    QPointer<QTextDocument> alt = m_eingehaengt;
    m_eingehaengt = neu;
    m_quickDoc->setTextDocument(neu);
    delete alt.data();
    if (m_lineHint != 0 || m_foldHint) {
        m_lineHint = 0;
        m_foldHint = false;
        emit hintsChanged();
    }
    //  Qt beobachtet das Sichtfenster nur nach `setText`; ohne das Flag baute die TextEdit Knoten fuer das ganze Dokument.
    if (edit) edit->setFlag(QQuickItem::ItemObservesViewport);
    return true;
}

void CodeHighlighter::setPath(const QString& p) {
    if (p == m_path) return;
    m_path = p;
    const QString neueSprache = languageForPath(p).id;
    const bool gewechselt = neueSprache != m_languageId;
    m_languageId = neueSprache;
    if (m_highlighter && gewechselt)
        m_highlighter->setLanguageId(m_languageId);
    emit languageChanged();
}

void CodeHighlighter::neuAufbauen() {
    //  Der alte Faerber haengt am ALTEN Dokument - er muss weg, sonst faerbte
    //  er weiter mit und der neue kaeme obendrauf.
    delete m_highlighter;
    m_highlighter = nullptr;
    if (!m_quickDoc) return;

    QTextDocument* doc = m_quickDoc->textDocument();
    if (!doc) return;

    //  Ein im Faden geladenes Dokument bringt seinen Faerber schon mit; ein neuer faerbte alles noch einmal im GUI-Faden.
    m_highlighter = doc->findChild<Highlighter*>(QString(), Qt::FindDirectChildrenOnly);
    if (!m_highlighter) m_highlighter = new Highlighter(doc, aktuellePalette());
    m_highlighter->setLanguageId(m_languageId);
    if (auto* edit = m_quickDoc->parent(); edit && edit->metaObject()->indexOfSignal("fontChanged(QFont)") >= 0)
        connect(edit, SIGNAL(fontChanged(QFont)), m_highlighter.data(), SLOT(schriftPruefen()), Qt::QueuedConnection);
    tabBreiteAnwenden();

    // `QQuickTextEdit` setzt die Textoptionen neu, sobald sich Umbruch oder Ausrichtung ändern - dabei fällt die
    // Tabulatorbreite auf Qts 80 px zurück. Deshalb nach JEDER Layout-Änderung erneut setzen.
    if (auto* lay = doc->documentLayout()) {
        connect(lay, &QAbstractTextDocumentLayout::documentSizeChanged, this, [this] {
            tabBreiteAnwenden();
            emit naturalWidthChanged();
        });
        if (auto* stufen = qobject_cast<SteppedLayout*>(lay)) {
            connect(stufen, &SteppedLayout::verschoben, this, &CodeHighlighter::layoutShifted,
                    Qt::UniqueConnection);
            stufen->setAnzeige(m_quickDoc->parent());
        }
    }
    emit naturalWidthChanged();
}

qreal CodeHighlighter::naturalWidth() const {
    const QTextDocument* doc = m_quickDoc ? m_quickDoc->textDocument() : nullptr;
    if (!doc) return 0;
    if (const auto* stufen = qobject_cast<const SteppedLayout*>(doc->documentLayout()))
        return stufen->natuerlicheBreite();
    return doc->idealWidth();
}

bool CodeHighlighter::steppedLayout() const {
    const QTextDocument* doc = m_quickDoc ? m_quickDoc->textDocument() : nullptr;
    return doc && qobject_cast<const SteppedLayout*>(doc->documentLayout());
}

void CodeHighlighter::setTabWidth(int zeichen) {
    if (zeichen == m_tabWidth || zeichen < 0) return;
    m_tabWidth = zeichen;
    tabBreiteAnwenden();
    emit tabWidthChanged();
}

int CodeHighlighter::columnAt(int position) const {
    if (!m_quickDoc) return 0;
    const QTextDocument* doc = m_quickDoc->textDocument();
    if (!doc) return 0;
    const QTextBlock b = doc->findBlock(position);
    if (!b.isValid()) return 0;
    return qMax(0, position - b.position());
}

void CodeHighlighter::tabBreiteAnwenden() {
    if (!m_quickDoc || m_tabWidth <= 0) return;
    QTextDocument* doc = m_quickDoc->textDocument();
    if (!doc) return;

    //  An der Schrift des DOKUMENTS messen - mit ihr rechnet das Layout auch.
    //  Und an echten Leerzeichen, damit ein Tabulator genau dort endet, wo
    //  `m_tabWidth` Leerzeichen enden.
    const QFontMetricsF fm(doc->defaultFont());
    const qreal px = fm.horizontalAdvance(QString(m_tabWidth, u' '));
    if (px <= 0) return;

    QTextOption opt = doc->defaultTextOption();
    if (qFuzzyCompare(opt.tabStopDistance(), px))
        return;
    opt.setTabStopDistance(px);
    doc->setDefaultTextOption(opt);
}

namespace {

//  Deckel fuer die Trefferliste. Die ANZEIGE „999+" sagt genug, und die Leiste
//  soll beim Tippen nicht stehenbleiben.
constexpr int kMaxTreffer = 10000;

// Gesammelt wird BLOCKWEISE, nicht über `QTextDocument::find`: nur so laufen wörtlicher und Muster-Zweig über
// denselben Text, und der Volltext muss nicht kopiert werden. Ein Treffer über einen Zeilenumbruch geht damit nicht.
QList<mg::search::Range> alleTreffer(const QTextDocument* doc,
                                     const mg::search::Pattern& p) {
    QList<mg::search::Range> raus;
    if (!doc || p.isEmpty()) return raus;
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const int basis = b.position();
        for (const mg::search::Range& r : p.findAll(b.text(), kMaxTreffer)) {
            raus.append({ basis + r.start, r.length });
            if (raus.size() >= kMaxTreffer) return raus;
        }
    }
    return raus;
}

//  Der wievielte Treffer beginnt bei `pos`? 1-basiert, 0 = keiner.
int indexBei(const QList<mg::search::Range>& treffer, int pos) {
    for (qsizetype i = 0; i < treffer.size(); ++i)
        if (treffer.at(i).start == pos) return int(i) + 1;
    return 0;
}

QVariantMap ergebnis(bool gefunden, int start, int len, int index, int total) {
    QVariantMap m;
    m.insert(QStringLiteral("found"),  gefunden);
    m.insert(QStringLiteral("start"),  start);
    m.insert(QStringLiteral("length"), len);
    m.insert(QStringLiteral("index"),  index);
    m.insert(QStringLiteral("total"),  total);
    return m;
}

}  // namespace

int CodeHighlighter::countMatches(const QString& needle, bool caseSensitive,
                                  bool wholeWords) const {
    if (!m_quickDoc || needle.isEmpty()) return 0;
    QTextDocument* doc = m_quickDoc->textDocument();
    if (!doc) return 0;
    return int(alleTreffer(doc, mg::search::Pattern(needle, caseSensitive,
                                                    wholeWords)).size());
}

QVariantMap CodeHighlighter::findNext(const QString& needle, int from,
                                      bool caseSensitive, bool wholeWords,
                                      bool backward) const {
    if (!m_quickDoc || needle.isEmpty()) return ergebnis(false, 0, 0, 0, 0);
    QTextDocument* doc = m_quickDoc->textDocument();
    if (!doc) return ergebnis(false, 0, 0, 0, 0);

    const mg::search::Pattern p(needle, caseSensitive, wholeWords);
    const QList<mg::search::Range> treffer = alleTreffer(doc, p);
    if (treffer.isEmpty()) return ergebnis(false, 0, 0, 0, 0);

    //  Vorwaerts: der erste, der bei oder hinter `from` beginnt. Rueckwaerts:
    //  der letzte, der davor endet. Findet sich keiner, wird UMGELAUFEN -
    //  hinter dem letzten Treffer geht es beim ersten weiter.
    qsizetype ziel = -1;
    if (backward) {
        for (qsizetype i = treffer.size() - 1; i >= 0; --i)
            if (treffer.at(i).start + treffer.at(i).length <= from) { ziel = i; break; }
        if (ziel < 0) ziel = treffer.size() - 1;
    } else {
        for (qsizetype i = 0; i < treffer.size(); ++i)
            if (treffer.at(i).start >= from) { ziel = i; break; }
        if (ziel < 0) ziel = 0;
    }

    const mg::search::Range& r = treffer.at(ziel);
    return ergebnis(true, r.start, r.length, int(ziel) + 1, int(treffer.size()));
}

QVariantMap CodeHighlighter::replaceAndFind(const QString& needle,
                                            const QString& replacement, int from,
                                            bool caseSensitive, bool wholeWords) {
    if (!m_quickDoc || needle.isEmpty()) return ergebnis(false, 0, 0, 0, 0);
    QTextDocument* doc = m_quickDoc->textDocument();
    if (!doc) return ergebnis(false, 0, 0, 0, 0);

    //  Nur ersetzen, wenn bei `from` WIRKLICH ein Treffer beginnt. Sonst wuerde
    //  „Ersetzen" etwas anfassen, das der Nutzer gar nicht ausgewaehlt sieht.
    const mg::search::Pattern p(needle, caseSensitive, wholeWords);
    const QList<mg::search::Range> treffer = alleTreffer(doc, p);
    const int idx = indexBei(treffer, from);
    if (idx > 0) {
        const mg::search::Range& r = treffer.at(idx - 1);
        QTextCursor c(doc);
        c.setPosition(r.start);
        c.setPosition(r.start + r.length, QTextCursor::KeepAnchor);
        c.beginEditBlock();
        //  WOERTLICH einsetzen: `\1` waere fuer einen woertlichen Treffer
        //  bedeutungslos, und ein Treffer kann aus beiden Zweigen stammen.
        c.insertText(replacement);
        c.endEditBlock();
        return findNext(needle, from + int(replacement.size()),
                        caseSensitive, wholeWords, false);
    }
    return findNext(needle, from, caseSensitive, wholeWords, false);
}

bool CodeHighlighter::replaceAt(int pos, const QString& alt, const QString& neu) {
    QTextDocument* doc = m_quickDoc ? m_quickDoc->textDocument() : nullptr;
    if (!doc || pos < 0 || alt.isEmpty() || pos + alt.size() >= doc->characterCount()) return false;
    QTextCursor c(doc);
    c.setPosition(pos);
    c.setPosition(pos + int(alt.size()), QTextCursor::KeepAnchor);
    if (c.selectedText() != alt) return false;
    c.beginEditBlock();
    c.insertText(neu);
    c.endEditBlock();
    return true;
}

int CodeHighlighter::replaceAll(const QString& needle, const QString& replacement,
                                bool caseSensitive, bool wholeWords) {
    if (!m_quickDoc || needle.isEmpty()) return 0;
    QTextDocument* doc = m_quickDoc->textDocument();
    if (!doc) return 0;

    const mg::search::Pattern p(needle, caseSensitive, wholeWords);
    const QList<mg::search::Range> treffer = alleTreffer(doc, p);
    if (treffer.isEmpty()) return 0;

    QTextCursor klammer(doc);
    //  EIN Undo-Schritt fuer alles: sonst muesste der Nutzer so oft Strg+Z
    //  druecken, wie ersetzt wurde.
    klammer.beginEditBlock();
    //  VON HINTEN nach vorn, damit die Positionen der noch offenen Treffer
    //  gueltig bleiben - ein laengerer oder kuerzerer Ersatz verschiebt sonst
    //  alles Nachfolgende. (Die Liste ist ueberschneidungsfrei, s. mergeRanges.)
    int n = 0;
    for (qsizetype i = treffer.size() - 1; i >= 0; --i) {
        const mg::search::Range& r = treffer.at(i);
        QTextCursor c(doc);
        c.setPosition(r.start);
        c.setPosition(r.start + r.length, QTextCursor::KeepAnchor);
        c.insertText(replacement);
        ++n;
    }
    klammer.endEditBlock();
    return n;
}

bool CodeHighlighter::usesRegex(const QString& needle) const {
    return mg::search::Pattern(needle, false, false).usesRegex();
}

QString CodeHighlighter::languageLabel() const {
    return languageForId(m_languageId).label;
}

bool CodeHighlighter::active() const {
    return languageForId(m_languageId).kind != ScannerKind::PlainText;
}

}  // namespace mg::editor
