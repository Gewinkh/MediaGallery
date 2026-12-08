#include "editor/TextDecorations.h"

#include "editor/SyntaxScanner.h"
#include "editor/TextGutter.h"

#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGTransformNode>
#include <QtMath>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QVarLengthArray>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mg::editor {
namespace {

//  Wie weit die Partnersuche laeuft, bevor sie aufgibt. Eine Klammer, deren
//  Partnerin zehntausend Zeilen entfernt steht, hilft niemandem mehr - und ein
//  unbegrenzter Lauf haenge bei jedem Cursorschritt an der Datei.
constexpr int kMaxBloecke = 5000;

bool istAuf(QChar c)  { return c == u'(' || c == u'[' || c == u'{'; }
bool istZu(QChar c)   { return c == u')' || c == u']' || c == u'}'; }
//  Huellen werden auf ein Zeilenraster gelegt: je Zeile die Spannen in x (nahe vereint), gleiche Spannen untereinander
//  ein Band. So bleibt die Zahl der Knoten klein, auch bei Hunderten Hilfslinien.
constexpr int kZeile = 32;
constexpr int kLuecke = 32;

std::vector<QRect> baender(const std::vector<QRectF>& spuren, qreal dpr, const QRect& bild) {
    const int zeilen = (bild.height() + kZeile - 1) / kZeile;
    std::vector<std::vector<std::pair<int, int>>> spannen(size_t(qMax(0, zeilen)));
    for (const QRectF& r : spuren) {
        //  Zwei Geraetepixel Rand: Kantenglaettung und Stiftbreite reichen ueber die Huelle hinaus.
        const QRect d = QRectF(r.topLeft() * dpr, r.size() * dpr).toAlignedRect().adjusted(-2, -2, 2, 2) & bild;
        if (d.isEmpty()) continue;
        for (int z = d.top() / kZeile; z <= d.bottom() / kZeile; ++z) spannen[size_t(z)].push_back({d.left(), d.right() + 1});
    }
    std::vector<QRect> aus;
    std::vector<std::pair<std::pair<int, int>, size_t>> offen, weiter;
    for (int z = 0; z < zeilen; ++z) {
        auto& sp = spannen[size_t(z)];
        std::sort(sp.begin(), sp.end());
        std::vector<std::pair<int, int>> vereint;
        for (const auto& s : sp) {
            if (!vereint.empty() && s.first <= vereint.back().second + kLuecke)
                vereint.back().second = qMax(vereint.back().second, s.second);
            else
                vereint.push_back(s);
        }
        const int y = z * kZeile;
        const int h = qMin(kZeile, bild.height() - y);
        weiter.clear();
        for (const auto& s : vereint) {
            auto it = std::find_if(offen.begin(), offen.end(), [&](const auto& o) { return o.first == s; });
            if (it != offen.end()) {
                aus[it->second].setHeight(aus[it->second].height() + h);
                weiter.push_back(*it);
            } else {
                aus.emplace_back(s.first, y, s.second - s.first, h);
                weiter.push_back({s, aus.size() - 1});
            }
        }
        offen.swap(weiter);
    }
    return aus;
}

QChar partnerVon(QChar c) {
    switch (c.unicode()) {
    case u'(': return u')';   case u')': return u'(';
    case u'[': return u']';   case u']': return u'[';
    case u'{': return u'}';   case u'}': return u'{';
    }
    return QChar();
}

}  // namespace

TextDecorations::TextDecorations(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    setAntialiasing(true);
}

QTextDocument* TextDecorations::doc() const {
    return m_quickDoc ? m_quickDoc->textDocument() : nullptr;
}

void TextDecorations::setDocument(QQuickTextDocument* d) {
    if (d == m_quickDoc) return;
    if (m_quickDoc) disconnect(m_quickDoc, nullptr, this, nullptr);
    if (QTextDocument* alt = doc()) {
        disconnect(alt, nullptr, this, nullptr);
        if (auto* lay = alt->documentLayout()) disconnect(lay, nullptr, this, nullptr);
    }
    m_quickDoc = d;
    //  Ein im Faden geladenes Dokument tauscht den Inhalt hinter demselben `d`: dann wie neu gesetzt anhaengen.
    if (d)
        connect(d, &QQuickTextDocument::textDocumentChanged, this, [this, d] {
            disconnect(d, nullptr, this, nullptr);
            m_quickDoc = nullptr;
            setDocument(d);
        });
    if (QTextDocument* neu = doc()) {
        connect(neu, &QTextDocument::contentsChanged, this, [this] {
            //  `trefferBereicheNeu` laeuft hier NICHT mit: es durchsucht die
            //  zugeklappten Bereiche, und in denen kann man gar nicht tippen.
            //  Es genuegt, wenn es sich beim Suchbegriff und beim Falten meldet.
            klammernSuchen();
            update();
        });
        //  Ein Neuumbruch verschiebt Hilfslinien und Klammerkaesten, ohne dass sich Text oder Groesse des Elements aendern.
        if (auto* lay = neu->documentLayout()) {
            connect(lay, &QAbstractTextDocumentLayout::update, this, [this] { update(); });
            connect(lay, &QAbstractTextDocumentLayout::documentSizeChanged, this, [this] { update(); });
        }
    }
    emit documentChanged();
    klammernSuchen();
    update();
}

void TextDecorations::setPath(const QString& p) {
    if (p == m_path) return;
    m_path = p;
    emit pathChanged();
    klammernSuchen();
    update();
}

void TextDecorations::setProblems(TextProblems* pr) {
    if (pr == m_problems) return;
    if (m_problems) disconnect(m_problems, nullptr, this, nullptr);
    m_problems = pr;
    if (m_problems)
        connect(m_problems, &TextProblems::problemsChanged, this, [this] { update(); });
    emit problemsItemChanged();
    update();
}

void TextDecorations::setFoldBar(TextFoldBar* b) {
    if (b == m_foldBar) return;
    if (m_foldBar) disconnect(m_foldBar, nullptr, this, nullptr);
    m_foldBar = b;
    if (m_foldBar)
        connect(m_foldBar, &TextFoldBar::foldingChanged, this, [this] {
            trefferBereicheNeu();
            update();
        });
    emit foldBarChanged();
    update();
}

void TextDecorations::setContentY(qreal v) {
    if (qFuzzyCompare(v, m_contentY)) return;
    m_contentY = v; emit viewChanged(); update();
}
void TextDecorations::setViewportHeight(qreal v) {
    if (qFuzzyCompare(v, m_viewportH)) return;
    m_viewportH = v; emit viewChanged(); update();
}
void TextDecorations::setCursorPosition(int p) {
    if (p == m_cursor) return;
    m_cursor = p;
    emit viewChanged();
    klammernSuchen();
    update();
}
void TextDecorations::setLeftPadding(qreal v) {
    if (qFuzzyCompare(v + 1, m_leftPad + 1)) return;
    m_leftPad = v; emit viewChanged(); update();
}
void TextDecorations::setTopPadding(qreal v) {
    if (qFuzzyCompare(v + 1, m_topPad + 1)) return;
    m_topPad = v; emit viewChanged(); update();
}
void TextDecorations::setFont(const QFont& f) {
    if (f == m_font) return;
    m_font = f; emit styleChanged(); update();
}
void TextDecorations::setTabWidth(int v) {
    const int w = qBound(2, v, 8);
    if (w == m_tabWidth) return;
    m_tabWidth = w; emit styleChanged(); update();
}
void TextDecorations::setShowGuides(bool v) {
    if (v == m_guides) return;
    m_guides = v; emit styleChanged(); update();
}
void TextDecorations::setShowBrackets(bool v) {
    if (v == m_brackets) return;
    m_brackets = v;
    emit styleChanged();
    klammernSuchen();
    update();
}
void TextDecorations::setGuideColor(const QColor& c) {
    if (c == m_guideColor) return;
    m_guideColor = c; emit styleChanged(); update();
}
void TextDecorations::setMarkerColor(const QColor& c) {
    if (c == m_markerColor) return;
    m_markerColor = c; emit styleChanged(); update();
}
void TextDecorations::setBracketColor(const QColor& c) {
    if (c == m_bracketColor) return;
    m_bracketColor = c; emit styleChanged(); update();
}
void TextDecorations::setErrorColor(const QColor& c) {
    if (c == m_errorColor) return;
    m_errorColor = c; emit styleChanged(); update();
}
void TextDecorations::setMatchColor(const QColor& c) {
    if (c == m_matchColor) return;
    m_matchColor = c; emit styleChanged(); update();
}

void TextDecorations::setSearchColor(const QColor& c) {
    if (c == m_searchColor) return;
    m_searchColor = c; emit styleChanged(); update();
}

void TextDecorations::setShowSearch(bool v) {
    if (v == m_showSearch) return;
    m_showSearch = v; emit styleChanged(); update();
}

void TextDecorations::setSearchTerm(const QString& term, bool caseSensitive) {
    m_suche = mg::search::Pattern(term, caseSensitive, false);
    trefferBereicheNeu();
    update();
}

void TextDecorations::trefferBereicheNeu() {
    m_trefferBereiche.clear();
    QTextDocument* d = doc();
    if (!d || !m_foldBar || m_suche.isEmpty()) return;

    //  Nur die ZUGEKLAPPTEN Bereiche werden durchsucht, und nur solange ein
    //  Suchbegriff steht - so kostet das nichts, wenn niemand sucht.
    for (const FoldRegion& r : m_foldBar->regions()) {
        if (!m_foldBar->foldedStarts().contains(r.start)) continue;
        QTextBlock b = d->findBlockByNumber(r.start + 1);
        for (int i = r.start + 1; i <= r.end && b.isValid(); ++i, b = b.next()) {
            if (m_suche.contains(b.text())) { m_trefferBereiche.insert(r.start); break; }
        }
    }
}

void TextDecorations::klammernSuchen() {
    QTextDocument* d = doc();
    if (!d || !m_brackets) { m_klammerA = m_klammerB = -1; return; }

    //  Nichts zu tun, wenn Cursor UND Dokumentstand dieselben sind wie beim
    //  letzten Mal - das Signal kommt oefter, als sich etwas aendert.
    const int rev = int(d->revision());
    if (m_cursor == m_letzterCursor && rev == m_letzteRevision) return;
    m_letzterCursor = m_cursor;
    m_letzteRevision = rev;
    m_klammerA = m_klammerB = -1;

    //  Die Klammer AM Cursor - erst das Zeichen davor (wie in Qt Creator, nach
    //  dem Tippen von `)` steht der Cursor dahinter), sonst das darunter.
    QTextBlock block = d->findBlock(m_cursor);
    if (!block.isValid()) return;
    const QString text = block.text();
    const int rel = m_cursor - block.position();

    int relKlammer = -1;
    if (rel > 0 && rel - 1 < text.size()
        && (istAuf(text.at(rel - 1)) || istZu(text.at(rel - 1))))
        relKlammer = rel - 1;
    else if (rel >= 0 && rel < text.size()
             && (istAuf(text.at(rel)) || istZu(text.at(rel))))
        relKlammer = rel;
    if (relKlammer < 0) return;

    const LanguageDef& def = languageForPath(m_path);
    SpanList spans;
    //  Der Zustand am Anfang DIESES Blocks steht im Block davor - der Faerber
    //  legt ihn dort ab (`QSyntaxHighlighter` fuehrt je Block ein int).
    int zustand = block.previous().isValid()
                      ? qMax(0, block.previous().userState()) : 0;
    scanLine(text, def, zustand, spans);
    if (inStringOrComment(spans, relKlammer)) return;   // Klammer in Text, nicht im Code

    const QChar hier = text.at(relKlammer);
    const QChar suche = partnerVon(hier);
    const bool vorwaerts = istAuf(hier);
    m_klammerA = block.position() + relKlammer;

    int tiefe = 0;
    int bloecke = 0;
    if (vorwaerts) {
        QTextBlock b = block;
        int start = relKlammer;
        int zst = zustand;
        while (b.isValid() && bloecke < kMaxBloecke) {
            const QString t = b.text();
            if (b != block) { zst = qMax(0, b.previous().userState()); }
            scanLine(t, def, zst, spans);
            for (int i = start; i < t.size(); ++i) {
                const QChar c = t.at(i);
                if (c != hier && c != suche) continue;
                if (inStringOrComment(spans, i)) continue;
                if (c == hier) ++tiefe;
                else if (--tiefe == 0) { m_klammerB = b.position() + i; return; }
            }
            b = b.next(); start = 0; ++bloecke;
        }
    } else {
        QTextBlock b = block;
        int start = relKlammer;
        while (b.isValid() && bloecke < kMaxBloecke) {
            const QString t = b.text();
            const int zst = b.previous().isValid()
                                ? qMax(0, b.previous().userState()) : 0;
            scanLine(t, def, zst, spans);
            for (int i = start; i >= 0; --i) {
                if (i >= t.size()) continue;
                const QChar c = t.at(i);
                if (c != hier && c != suche) continue;
                if (inStringOrComment(spans, i)) continue;
                if (c == hier) ++tiefe;
                else if (--tiefe == 0) { m_klammerB = b.position() + i; return; }
            }
            b = b.previous();
            start = b.isValid() ? int(b.text().size()) - 1 : -1;
            ++bloecke;
        }
    }
}

QRectF TextDecorations::zeichenRect(int position) const {
    QTextDocument* d = doc();
    if (!d || position < 0) return {};
    const QTextBlock b = d->findBlock(position);
    if (!b.isValid() || !b.isVisible() || !b.layout()) return {};
    const int rel = position - b.position();
    const QTextLine line = b.layout()->lineForTextPosition(rel);
    if (!line.isValid()) return {};

    const QRectF bb = d->documentLayout()->blockBoundingRect(b);
    const qreal x0 = line.cursorToX(rel);
    const qreal x1 = line.cursorToX(rel + 1);
    return QRectF(m_leftPad + bb.left() + qMin(x0, x1),
                  bb.top() + line.y() - m_contentY + m_topPad,
                  qAbs(x1 - x0), line.height());
}

void TextDecorations::zeichneHilfen(QPainter* p) {
    QTextDocument* d = doc();
    if (!d) return;
    // Gemessen wird an der SCHRIFT DES DOKUMENTS, nicht an der aus QML: die trägt eine Ersatzfamilien-Liste, und
    // `QFontMetricsF` darauf lieferte 2,86 px je Leerzeichen statt ~7,8 - die Linien säßen am linken Rand.
    const QFontMetricsF fm(d->defaultFont());
    const qreal zeichenB = fm.horizontalAdvance(QLatin1Char(' '));
    const qreal stufe = zeichenB * m_tabWidth;
    if (stufe <= 0.5) return;

    p->setPen(Qt::NoPen);
    p->setBrush(m_guideColor);
    //  Linien auf ganze Geraetepixel: bei 7,8 px je Leerzeichen lagen sie zwischen zwei Pixeln, die Glaettung machte
    //  manche doppelt so breit und blasser als ihre Nachbarn.
    const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.0;
    const qreal linieB = qMax(1.0, std::round(dpr)) / dpr;
    const bool aa = p->testRenderHint(QPainter::Antialiasing);
    p->setRenderHint(QPainter::Antialiasing, false);

    // Beim ERSTEN SICHTBAREN Block anfangen, nicht vorne im Dokument: der Durchgang lief sonst je Bild über alle
    // Blöcke - bei 20.000 Zeilen bei jedem Scrollschritt spürbar. `hitTest` findet die Stelle direkt.
    QAbstractTextDocumentLayout* lay = d->documentLayout();
    QTextBlock start = d->findBlock(qMax(0, lay->hitTest(QPointF(0, m_contentY),
                                                         Qt::FuzzyHit)));
    if (!start.isValid()) start = d->firstBlock();
    if (start.previous().isValid()) start = start.previous();

    //  Einrueckung der vorigen sichtbaren Zeile: fuer eine Leerzeile wird sie
    //  uebernommen. Beim Einstieg mittendrin ist sie unbekannt - dann traegt
    //  die erste sichtbare Zeile ihre eigene.
    int letzterEinzug = 0;
    for (QTextBlock b = start; b.isValid(); b = b.next()) {
        if (!b.isVisible()) continue;
        const QRectF bb = d->documentLayout()->blockBoundingRect(b);
        const qreal y = bb.top() - m_contentY + m_topPad;
        if (y > height()) break;

        const QString t = b.text();
        int spalte = 0;
        bool leer = true;
        for (const QChar c : t) {
            if (c == u'\t')     spalte += m_tabWidth - (spalte % m_tabWidth);
            else if (c == u' ') ++spalte;
            else                { leer = false; break; }
        }
        if (leer) spalte = letzterEinzug;
        else      letzterEinzug = spalte;
        if (y + bb.height() < 0) continue;

        // Je Stufe eine Linie; Stufe 0 bekommt keine, dort steht schon die Nummernspalte. Nur bis EINE Stufe vor der
        // eigenen Einrückung - eine Linie auf dem ersten Zeichen stünde im Text statt daneben.
        for (int s = 1; s * m_tabWidth < spalte; ++s) {
            const qreal x = std::round((m_leftPad + s * stufe) * dpr) / dpr;
            if (x > width()) break;
            const QRectF r(x, y, linieB, bb.height());
            p->drawRect(r);
            merke(r);
        }
    }
    p->setRenderHint(QPainter::Antialiasing, aa);
}

QRectF TextDecorations::markenRect(int startBlock) const {
    QTextDocument* d = doc();
    if (!d) return {};
    const QTextBlock b = d->findBlockByNumber(startBlock);
    if (!b.isValid() || !b.isVisible() || !b.layout()) return {};
    const QRectF bb = d->documentLayout()->blockBoundingRect(b);
    const qreal y = bb.top() - m_contentY + m_topPad;
    if (y > height() || y + bb.height() < 0) return {};

    //  Hinter dem letzten Zeichen der Zeile - `naturalTextWidth` ist die
    //  Breite OHNE den nachlaufenden Leerraum.
    const int letzte = b.layout()->lineCount() - 1;
    if (letzte < 0) return {};
    const QTextLine line = b.layout()->lineAt(letzte);
    const QFontMetricsF fm(d->defaultFont());
    const qreal punkt = qMax(1.5, fm.height() * 0.09);
    const qreal x = m_leftPad + bb.left() + line.naturalTextWidth()
                    + fm.horizontalAdvance(QLatin1Char(' '));
    const qreal mitteY = y + line.y() + line.height() / 2.0;
    return QRectF(x - punkt, mitteY - fm.height() * 0.36,
                  punkt * 8.0, fm.height() * 0.72);
}

int TextDecorations::foldMarkerAt(qreal x, qreal y) const {
    if (!m_foldBar) return -1;
    for (const int start : m_foldBar->foldedStarts()) {
        //  Etwas Luft rundherum: die Marke ist nur ein paar Pixel hoch, und
        //  getroffen werden soll sie mit der Maus, nicht mit der Pinzette.
        const QRectF r = markenRect(start).adjusted(-3, -3, 3, 3);
        if (!r.isNull() && r.contains(x, y)) return start;
    }
    return -1;
}

void TextDecorations::zeichneFaltmarken(QPainter* p) {
    QTextDocument* d = doc();
    if (!d || !m_foldBar) return;
    const QFontMetricsF fm(d->defaultFont());
    const qreal punkt = qMax(1.5, fm.height() * 0.09);

    for (const int start : m_foldBar->foldedStarts()) {
        const QRectF r = markenRect(start);
        if (r.isNull()) continue;

        //  Steckt in dem verborgenen Teil ein Suchtreffer, wird die Marke
        //  hervorgehoben - der Zaehler der Leiste zaehlt ihn ja mit.
        const bool treffer = m_trefferBereiche.contains(start);
        p->setPen(Qt::NoPen);
        p->setBrush(treffer ? m_matchColor : m_bracketColor);
        p->drawRoundedRect(r, punkt, punkt);
        merke(r);

        p->setBrush(m_markerColor);
        const qreal mitteY = r.center().y();
        for (int i = 0; i < 3; ++i)
            p->drawEllipse(QPointF(r.left() + punkt * (1.8 + i * 2.4), mitteY),
                           punkt, punkt);
    }
}

void TextDecorations::zeichneKlammern(QPainter* p) {
    if (!m_brackets || m_klammerA < 0) return;
    p->setPen(Qt::NoPen);

    const QRectF a = zeichenRect(m_klammerA);
    if (a.isNull()) return;
    //  Ohne Partnerin: rot. Das ist die eigentliche Hilfe - eine fehlende
    //  Klammer sieht man sonst erst beim Uebersetzen.
    p->setBrush(m_klammerB >= 0 ? m_bracketColor : m_errorColor);
    p->drawRoundedRect(a.adjusted(-1, 0, 1, 0), 2, 2);
    merke(a.adjusted(-1, 0, 1, 0));

    if (m_klammerB >= 0) {
        const QRectF b = zeichenRect(m_klammerB);
        if (!b.isNull()) {
            p->drawRoundedRect(b.adjusted(-1, 0, 1, 0), 2, 2);
            merke(b.adjusted(-1, 0, 1, 0));
        }
    }
}

//  Wellenlinie unter jeder Fundstelle. Gelaufen wird ueber die SICHTBAREN
//  Bloecke, nicht ueber die Liste: eine Datei darf zweihundert Fundstellen
//  haben, im Bild stehen hoechstens ein paar Dutzend Zeilen.
void TextDecorations::zeichneProbleme(QPainter* p) {
    QTextDocument* d = doc();
    if (!d || !m_problems || m_problems->count() == 0) return;
    QAbstractTextDocumentLayout* lay = d->documentLayout();
    if (!lay) return;

    QPen stift(m_errorColor.lighter(130));
    stift.setWidthF(1.4);
    p->setPen(stift);
    p->setBrush(Qt::NoBrush);

    QTextBlock b = d->findBlock(qMax(0, lay->hitTest(QPointF(0, m_contentY),
                                                     Qt::FuzzyHit)));
    while (b.isValid()) {
        const QRectF bb = lay->blockBoundingRect(b);
        if (bb.top() - m_contentY > m_viewportH) break;
        const QList<Problem>* liste = b.isVisible() ? m_problems->inBlock(b.blockNumber())
                                                    : nullptr;
        if (liste) {
            for (const Problem& pr : *liste) {
                const int pos = b.position() + qBound(0, pr.start, qMax(0, b.length() - 1));
                QRectF r = zeichenRect(pos);
                if (r.isNull()) continue;
                if (pr.length > 1) {
                    const QRectF ende = zeichenRect(pos + pr.length - 1);
                    if (!ende.isNull()) r.setRight(ende.right());
                }
                const qreal y = r.bottom() - 1.5;
                const qreal breite = qMax(r.width(), 6.0);
                QPainterPath welle;
                welle.moveTo(r.left(), y);
                //  Vier Pixel je Welle: feiner wird sie zum geraden Strich.
                for (qreal x = r.left(); x < r.left() + breite; x += 4.0) {
                    welle.quadTo(x + 1.0, y - 2.0, x + 2.0, y);
                    welle.quadTo(x + 3.0, y + 2.0, x + 4.0, y);
                }
                p->drawPath(welle);
                merke(welle.controlPointRect().adjusted(-1, -1, 1, 1));
            }
        }
        b = b.next();
    }
}

//  Die Treffer der Suchleiste als Flaeche hinter dem Text - nur fuer die
//  SICHTBAREN Zeilen. Frueher setzte der Faerber dafuer ein Zeichenformat je
//  Block; das erklaert den Block fuer geaendert, und Qt vermisst das Dokument
//  neu (gemessen 124 ms bei 1000 und 10,3 s bei 10 000 Zeilen, in denen jede
//  Zeile einen Treffer traegt - je Tastendruck in der Suchleiste).
void TextDecorations::zeichneFundstellen(QPainter* p) {
    QTextDocument* d = doc();
    if (!d || m_suche.isEmpty()) return;
    QAbstractTextDocumentLayout* lay = d->documentLayout();
    if (!lay) return;

    QTextBlock start = d->findBlock(qMax(0, lay->hitTest(QPointF(0, m_contentY),
                                                         Qt::FuzzyHit)));
    if (!start.isValid()) start = d->firstBlock();
    if (start.previous().isValid()) start = start.previous();

    QList<QRectF> flaechen;
    for (QTextBlock b = start; b.isValid(); b = b.next()) {
        if (!b.isVisible()) continue;
        const QRectF bb = lay->blockBoundingRect(b);
        const qreal y = bb.top() - m_contentY + m_topPad;
        if (y > height()) break;

        const QString zeile = b.text();
        if (zeile.isEmpty()) continue;
        QTextLayout* tl = b.layout();
        if (!tl) continue;
        //  Deckel wie im Faerber zuvor: eine Zeile mit Zehntausenden Treffern
        //  ist kein Fall, den ein Mensch ansieht.
        for (const mg::search::Range& r : m_suche.findAll(zeile, 2000)) {
            const QTextLine line = tl->lineForTextPosition(int(r.start));
            if (!line.isValid()) continue;
            const qreal x1 = line.cursorToX(int(r.start));
            const qreal x2 = line.cursorToX(int(r.start + r.length));
            flaechen.append(QRectF(m_leftPad + qMin(x1, x2), y + line.y(),
                                   qAbs(x2 - x1), line.height()));
        }
    }
    if (flaechen.isEmpty()) return;

    //  In EINEM Zug und ohne Kantenglaettung: die Flaechen sind achsenparallel,
    //  ein weicher Rand waere an ihnen nicht zu sehen.
    const bool aa = p->testRenderHint(QPainter::Antialiasing);
    p->setRenderHint(QPainter::Antialiasing, false);
    p->setPen(Qt::NoPen);
    p->setBrush(m_searchColor);
    p->drawRects(flaechen.constData(), int(flaechen.size()));
    for (const QRectF& r : std::as_const(flaechen)) merke(r);
    p->setRenderHint(QPainter::Antialiasing, aa);
}

void TextDecorations::setPlaceholderLines(int n) {
    n = qMax(0, n);
    if (n == m_placeholderLines) return;
    m_placeholderLines = n;
    emit placeholderLinesChanged();
    update();
}
void TextDecorations::setPlaceholderColor(const QColor& c) {
    if (c == m_placeholderColor) return;
    m_placeholderColor = c; emit styleChanged(); update();
}

//  Laenge und Einzug je Zeile aus ihrer Nummer: dieselbe Zeile sieht bei jedem Malen gleich aus, nichts flackert.
void TextDecorations::zeichnePlatzhalter(QPainter* p) {
    const QFontMetricsF fm(doc()->defaultFont());
    const qreal lh = platzhalterZeilenhoehe(*doc());
    if (lh <= 0) return;
    const qreal zeichen = fm.horizontalAdvance(u'0');
    const qreal balken = qMax<qreal>(2.0, qRound(lh * 0.45));
    const qreal rechts = width() - m_leftPad;
    const int von = qMax(0, int(m_contentY / lh));
    const int bis = qMin(m_placeholderLines, int((m_contentY + m_viewportH) / lh) + 1);
    QVarLengthArray<QRectF, 128> flaechen;
    for (int i = von; i < bis; ++i) {
        const quint32 h = quint32(i + 1) * 2654435761u;
        if ((h >> 7) % 9 == 0) continue;
        const qreal x = m_leftPad + ((h >> 11) % 3) * 4 * zeichen;
        const qreal w = qMin((8 + (h >> 15) % 52) * zeichen, rechts - x);
        if (w <= 0) continue;
        flaechen.append(QRectF(x, qRound(i * lh - m_contentY + m_topPad + (lh - balken) / 2), w, balken));
    }
    p->setPen(Qt::NoPen);
    p->setBrush(m_placeholderColor);
    p->drawRects(flaechen.constData(), int(flaechen.size()));
    for (const QRectF& r : flaechen) merke(r);
}

void TextDecorations::geometryChange(const QRectF& neu, const QRectF& alt) {
    QQuickItem::geometryChange(neu, alt);
    if (neu.size() != alt.size()) update();
}

void TextDecorations::itemChange(ItemChange change, const ItemChangeData& data) {
    QQuickItem::itemChange(change, data);
    if (change == ItemDevicePixelRatioHasChanged) update();
}

//  Statt eines durchsichtigen Bilds ueber die ganze Flaeche (je Bild gefuellt und ueberblendet) gehen nur die Baender
//  mit Zeichnung an den Szenegraphen; Leeren, Kopieren und Mischen kosten so nur, was wirklich gemalt ist.
QSGNode* TextDecorations::updatePaintNode(QSGNode* alt, UpdatePaintNodeData*) {
    //  Transformknoten als Wurzel: neue Kinder eines schlichten Knotens zeichnete der Software-Renderer ohne die Lage.
    auto* wurzel = alt ? static_cast<QSGTransformNode*>(alt) : new QSGTransformNode;
    QQuickWindow* fenster = window();
    const qreal dpr = fenster ? fenster->effectiveDevicePixelRatio() : 1.0;
    const QSize groesse(qCeil(width() * dpr), qCeil(height() * dpr));
    if (m_bild.size() != groesse || m_bild.devicePixelRatio() != dpr) {
        m_bild = groesse.isEmpty() ? QImage() : QImage(groesse, QImage::Format_ARGB32_Premultiplied);
        m_bild.setDevicePixelRatio(dpr);
        m_bild.fill(Qt::transparent);
    } else {
        for (const QRect& r : m_baender)
            for (int y = r.top(); y <= r.bottom(); ++y)
                std::memset(m_bild.scanLine(y) + size_t(r.left()) * 4, 0, size_t(r.width()) * 4);
    }
    m_baender.clear();
    if (fenster && !m_bild.isNull()) {
        std::vector<QRectF> spuren;
        m_spuren = &spuren;
        {
            QPainter p(&m_bild);
            paint(&p);
        }
        m_spuren = nullptr;
        m_baender = baender(spuren, dpr, m_bild.rect());
    }

    QSGNode* kind = wurzel->firstChild();
    for (const QRect& b : m_baender) {
        QSGTexture* tex = fenster->createTextureFromImage(m_bild.copy(b));
        auto* k = static_cast<QSGImageNode*>(kind);
        if (k) {
            //  Besitz kurz abgeben: ob `setTexture` die alte selbst loescht, haengt sonst am Backend.
            QSGTexture* weg = k->texture();
            k->setOwnsTexture(false);
            k->setTexture(tex);
            delete weg;
            kind = kind->nextSibling();
        } else {
            k = fenster->createImageNode();
            k->setTexture(tex);
            wurzel->appendChildNode(k);
        }
        k->setOwnsTexture(true);
        k->setFiltering(smooth() ? QSGTexture::Linear : QSGTexture::Nearest);
        k->setRect(QRectF(QPointF(b.topLeft()) / dpr, QSizeF(b.size()) / dpr));
    }
    while (kind) {
        QSGNode* naechster = kind->nextSibling();
        wurzel->removeChildNode(kind);
        delete kind;
        kind = naechster;
    }
    return wurzel;
}

void TextDecorations::paint(QPainter* p) {
    if (!doc()) return;
    if (m_placeholderLines > 0) { zeichnePlatzhalter(p); return; }
    p->setRenderHint(QPainter::Antialiasing, true);
    //  Zuerst die Fundstellen: sie liegen hinter allem anderen.
    if (m_showSearch) zeichneFundstellen(p);
    if (m_guides) zeichneHilfen(p);
    zeichneFaltmarken(p);
    zeichneKlammern(p);
    zeichneProbleme(p);
}

}  // namespace mg::editor
