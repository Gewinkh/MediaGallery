#include "editor/TextGutter.h"

#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QPainter>
#include <QPen>
#include <QTextBlock>
#include <QTextLayout>
#include <QTextDocument>

#include <cmath>
#include <cstring>

namespace mg::editor {

namespace {
constexpr qreal kSpitze = 3.5;    // Laenge der beiden Spitzenstriche
}  // namespace

TextGutter::TextGutter(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setAcceptedMouseButtons(Qt::NoButton);
    //  Glaettung erst in paint(): mit ihr fuellt Qts Malknoten den Grund vorher ueber den Kantenrasterer statt flach.
    grundUebernehmen();
}

QTextDocument* TextGutter::doc() const {
    return m_quickDoc ? m_quickDoc->textDocument() : nullptr;
}

void TextGutter::setDocument(QQuickTextDocument* d) {
    if (d == m_quickDoc) return;
    if (m_quickDoc) disconnect(m_quickDoc, nullptr, this, nullptr);
    if (QTextDocument* alt = doc())
        disconnect(alt, nullptr, this, nullptr);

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
            breiteNeuRechnen();
            update();
        });
        if (auto* lay = neu->documentLayout())
            connect(lay, &QAbstractTextDocumentLayout::documentSizeChanged,
                    this, [this] { update(); });
    }
    breiteNeuRechnen();
    emit documentChanged();
    update();
}

void TextGutter::setContentY(qreal y) {
    if (qFuzzyCompare(y, m_contentY)) return;
    m_contentY = y;
    emit contentYChanged();
    update();
}

void TextGutter::setTopPadding(qreal v) {
    if (qFuzzyCompare(v, m_topPadding)) return;
    m_topPadding = v;
    emit topPaddingChanged();
    update();
}

void TextGutter::setCursorPosition(int p) {
    if (p == m_cursorPosition) return;
    m_cursorPosition = p;
    emit cursorPositionChanged();
    update();
}

void TextGutter::setFont(const QFont& f) {
    if (f == m_font) return;
    m_font = f;
    breiteNeuRechnen();
    emit styleChanged();
    update();
}

void TextGutter::setBackgroundColor(const QColor& c) {
    if (c == m_background) return;
    m_background = c;
    grundUebernehmen();
    emit styleChanged(); update();
}
//  Qt fuellt das Bild vor paint() ohnehin mit fillColor: ein deckender Grund geht dorthin, paint() fuellt nicht noch
//  einmal. opaquePainting bleibt aus: die Verdeckungsrechnung des Software-Renderers kostete mehr als sie sparte.
void TextGutter::grundUebernehmen() {
    const bool deckend = m_background.alpha() == 255;
    setFillColor(deckend ? m_background : QColor(Qt::transparent));
}
void TextGutter::setTextColor(const QColor& c) {
    if (c == m_textColor) return;
    m_textColor = c; emit styleChanged(); update();
}
void TextGutter::setActiveColor(const QColor& c) {
    if (c == m_activeColor) return;
    m_activeColor = c; emit styleChanged(); update();
}
void TextGutter::setBorderColor(const QColor& c) {
    if (c == m_borderColor) return;
    m_borderColor = c; emit styleChanged(); update();
}

int TextGutter::lineCount() const {
    const QTextDocument* d = doc();
    return d ? d->blockCount() : 0;
}

int TextGutter::cursorLine() const {
    const QTextDocument* d = doc();
    if (!d) return 1;
    return d->findBlock(m_cursorPosition).blockNumber() + 1;
}

int TextGutter::cursorColumn() const {
    const QTextDocument* d = doc();
    if (!d) return 1;
    const QTextBlock b = d->findBlock(m_cursorPosition);
    if (!b.isValid()) return 1;
    return m_cursorPosition - b.position() + 1;
}

void TextGutter::setReservedLines(int n) {
    if (n == m_reservedLines) return;
    m_reservedLines = n;
    breiteNeuRechnen();
}

qreal platzhalterZeilenhoehe(const QTextDocument& d) {
    QTextLayout probe(QStringLiteral("Ag0_{"), d.defaultFont());
    probe.beginLayout();
    const QTextLine zeile = probe.createLine();
    probe.endLayout();
    return zeile.isValid() ? zeile.height() : QFontMetricsF(d.defaultFont()).height();
}

void TextGutter::setPlaceholderLines(int n) {
    n = qMax(0, n);
    if (n == m_placeholderLines) return;
    m_placeholderLines = n;
    emit placeholderLinesChanged();
    update();
}

void TextGutter::breiteNeuRechnen() {
    //  Eigenes Signal: mit reservierten Zeilen aendert sich die Breite beim Laden nicht, die Statuszeile blieb bei 1.
    if (const int n = lineCount(); n != m_gemeldeteZeilen) {
        m_gemeldeteZeilen = n;
        emit lineCountChanged();
    }
    const int zeilen = qMax(qMax(1, lineCount()), m_reservedLines);
    if (zeilen == m_letzteZeilenzahl && m_requiredWidth > 0)
        return;
    m_letzteZeilenzahl = zeilen;

    //  Breite aus der HOECHSTEN Nummer, nicht aus der laengsten sichtbaren:
    //  sonst zuckte die Spalte beim Scrollen, sobald die Stellenzahl wechselt,
    //  und der Text daneben rutschte mit.
    const int stellen = QString::number(zeilen).size();
    const QFontMetricsF fm(m_font);
    const qreal neu = fm.horizontalAdvance(QString(qMax(2, stellen), u'9')) + 18.0;
    if (!qFuzzyCompare(neu, m_requiredWidth)) {
        m_requiredWidth = neu;
        emit requiredWidthChanged();
    }
}

// Der Strich beginnt an der Oberkante der ersten Fortsetzungszeile und endet auf
// halber Hoehe der letzten; je Fortsetzungszeile geht ein kurzer Pfeil nach rechts ab.
void TextGutter::zeichneAst(QPainter* p, const QTextLayout& tl,
                            qreal blockOben, const QColor& farbe) {
    const int zeilen = tl.lineCount();
    if (zeilen < 2) return;

    constexpr qreal kStaerke = 1.6;    // Strichstaerke
    constexpr qreal kStummel = 9.0;    // Laenge des Abzweigs inkl. Spitze
    constexpr qreal kRand    = 6.0;    // Abstand der Pfeilspitze zum Textrand

    const qreal xEnde   = width() - kRand;
    const qreal xStrich = qRound(xEnde - kStummel) + 0.5;   // scharf, nicht grau

    QPen stift(farbe);
    stift.setWidthF(kStaerke);
    stift.setCapStyle(Qt::RoundCap);
    stift.setJoinStyle(Qt::RoundJoin);
    p->save();
    p->setPen(stift);

    // Anfang: Oberkante der ersten FORTSETZUNGSzeile. Soll der Strich später bis kurz unter die Nummer
    // hochgezogen werden, ist das genau diese eine Zeile - dann die Mitte der ERSTEN Zeile nehmen.
    const qreal oben = blockOben + tl.lineAt(1).y();

    const QTextLine letzte = tl.lineAt(zeilen - 1);
    const qreal unten = blockOben + letzte.y() + letzte.height() / 2.0;

    //  Drei Striche mit runden Enden kosten je Fortsetzungszeile den Strichrechner (im Zug 9 % der Arbeit); ein je
    //  Bruchteil der Geraetelage einmal gemalter Stempel ist sechsmal billiger, Abweichung hoechstens 1/255.
    const QTransform t = p->transform();
    const bool stempeln = t.type() <= QTransform::TxScale && qFuzzyCompare(t.m11(), t.m22());
    if (!stempeln || !strichStempeln(p, stift, t, QPointF(xStrich, oben), unten))
        p->drawLine(QPointF(xStrich, oben), QPointF(xStrich, unten));
    if (stempeln) p->resetTransform();
    for (int i = 1; i < zeilen; ++i) {
        const QTextLine zeile = tl.lineAt(i);
        const qreal mitte = qRound(blockOben + zeile.y() + zeile.height() / 2.0) + 0.5;
        if (!stempeln) {
            p->drawLine(QPointF(xStrich, mitte), QPointF(xEnde, mitte));
            p->drawLine(QPointF(xEnde, mitte), QPointF(xEnde - kSpitze, mitte - kSpitze));
            p->drawLine(QPointF(xEnde, mitte), QPointF(xEnde - kSpitze, mitte + kSpitze));
            continue;
        }
        const QPointF g = t.map(QPointF(xStrich, mitte));
        const QPointF ganz(std::floor(g.x()), std::floor(g.y()));
        const Stempel& s = stempel(stift, xEnde - xStrich, t.m11(), g - ganz);
        p->drawImage(ganz.toPoint() + s.versatz, s.bild);
    }
    p->restore();
}

//  Senkrechter Strich aus Kopf, Rumpf und Fuss: zwischen den runden Enden ist jede Geraetezeile gleich, der Rumpf kommt
//  aus einer einmal gemalten Spalte. Der Strichrechner je umbrochenem Block kostete im Zug 4 % der Arbeit.
bool TextGutter::strichStempeln(QPainter* p, const QPen& stift, const QTransform& t, QPointF oben, qreal unten) {
    const qreal skala = t.m11();
    const QPointF a = t.map(oben);
    const qreal bY = t.map(QPointF(oben.x(), unten)).y();
    const qreal r = stift.widthF() * skala / 2;
    const int rand = int(std::ceil(r)) + 2;
    const int ax = int(std::floor(a.x())), ay = int(std::floor(a.y())), by = int(std::floor(bY));
    const qreal fx = a.x() - ax, fyA = a.y() - ay, fyB = bY - by;
    const int kopfH = rand + int(std::ceil(fyA + r)) + 1;
    const int fussH = rand + int(std::ceil(fyB + r)) + 1;
    const int rumpfVon = ay - rand + kopfH, fussVon = by - rand;
    if (fussVon < rumpfVon) return false;

    const QRgb farbe = stift.color().rgba();
    const auto schluessel = [&](quint64 art, qreal fy) {
        return qMakePair(art | quint64(qRound(fx * 4096)) << 2 | quint64(qRound(fy * 4096)) << 15
                             | quint64(qRound(skala * 64) & 0xfff) << 28 | quint64(qRound(stift.widthF() * 64) & 0xfff) << 40,
                         farbe);
    };
    if (m_striche.size() >= 64) m_striche.clear();
    //  In Seitenmass gemalt wie Qts eigener Strich; von, bis und yNull in Geraetezeilen des Bilds.
    const auto malen = [&](int hoehe, qreal yNull, qreal von, qreal bis) {
        QImage bild(2 * rand + 1, hoehe, QImage::Format_ARGB32_Premultiplied);
        bild.fill(Qt::transparent);
        QPainter q(&bild);
        q.setRenderHint(QPainter::Antialiasing);
        q.translate(rand + fx, yNull);
        q.scale(skala, skala);
        q.setPen(stift);
        q.drawLine(QPointF(0, von / skala), QPointF(0, bis / skala));
        return bild;
    };
    const auto holen = [&](const QPair<quint64, QRgb>& k, auto&& neu) {
        auto it = m_striche.constFind(k);
        return it != m_striche.constEnd() ? *it : *m_striche.insert(k, neu());
    };
    const QImage kopf = holen(schluessel(0, fyA), [&] { return malen(kopfH, rand + fyA, 0, kopfH + 2 * rand); });
    const QImage fuss = holen(schluessel(1, fyB), [&] { return malen(fussH, rand + fyB, -(fussH + 2 * rand), 0); });
    const int hoehe = p->device()->height();
    const int v0 = std::max(rumpfVon, 0), v1 = std::min(fussVon, hoehe);
    p->resetTransform();
    p->drawImage(QPoint(ax - rand, ay - rand), kopf);
    if (v1 > v0) {
        QImage rumpf = m_striche.value(schluessel(2, 0));
        if (rumpf.height() < v1 - v0) {
            const QImage zeile = malen(1, 0, -2 * rand, 2 * rand);
            rumpf = QImage(zeile.width(), std::max(v1 - v0, hoehe), QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < rumpf.height(); ++y)
                std::memcpy(rumpf.scanLine(y), zeile.constScanLine(0), size_t(zeile.bytesPerLine()));
            m_striche.insert(schluessel(2, 0), rumpf);
        }
        p->drawImage(QPoint(ax - rand, v0), rumpf, QRect(0, 0, rumpf.width(), v1 - v0));
    }
    p->drawImage(QPoint(ax - rand, fussVon), fuss);
    return true;
}

const TextGutter::Stempel& TextGutter::stempel(const QPen& stift, qreal laenge, qreal skala, QPointF bruch) {
    const quint64 schluessel = (quint64(qRound(bruch.x() * 4096)) << 52) ^ (quint64(qRound(bruch.y() * 4096)) << 40)
                             ^ (quint64(qRound(skala * 64)) << 32) ^ (quint64(qRound(laenge * 64)) << 20)
                             ^ quint64(stift.color().rgba());
    auto it = m_stempel.constFind(schluessel);
    if (it != m_stempel.constEnd()) return *it;
    if (m_stempel.size() >= 64) m_stempel.clear();
    const int rand = int(std::ceil(stift.widthF() * skala)) + 1;
    const int seite = int(std::ceil((laenge + kSpitze) * skala)) + 2 * rand;
    QImage bild(seite, seite, QImage::Format_ARGB32_Premultiplied);
    bild.fill(Qt::transparent);
    QPainter q(&bild);
    q.setRenderHint(QPainter::Antialiasing);
    q.translate(rand + bruch.x(), seite / 2 + bruch.y());
    q.scale(skala, skala);
    q.setPen(stift);
    q.drawLine(QPointF(0, 0), QPointF(laenge, 0));
    q.drawLine(QPointF(laenge, 0), QPointF(laenge - kSpitze, -kSpitze));
    q.drawLine(QPointF(laenge, 0), QPointF(laenge - kSpitze, kSpitze));
    q.end();
    return *m_stempel.insert(schluessel, {bild, QPoint(-rand, -(seite / 2))});
}

void TextGutter::setProblems(TextProblems* pr) {
    if (pr == m_problems) return;
    if (m_problems) disconnect(m_problems, nullptr, this, nullptr);
    m_problems = pr;
    if (m_problems)
        connect(m_problems, &TextProblems::problemsChanged, this, [this] { update(); });
    emit problemsItemChanged();
    update();
}

void TextGutter::setProblemColor(const QColor& c) {
    if (c == m_problemColor) return;
    m_problemColor = c; emit styleChanged(); update();
}

void TextGutter::paint(QPainter* p) {
    p->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    if (m_background.alpha() != 255) p->fillRect(QRectF(0, 0, width(), height()), m_background);
    if (m_borderColor.alpha() > 0)
        p->fillRect(QRectF(width() - 1, 0, 1, height()), m_borderColor);

    QTextDocument* d = doc();
    if (!d) return;
    QAbstractTextDocumentLayout* lay = d->documentLayout();
    if (!lay) return;

    p->setFont(m_font);

    if (m_placeholderLines > 0) {
        const qreal lh = platzhalterZeilenhoehe(*d);
        if (lh <= 0) return;
        p->setPen(m_textColor);
        const int von = qMax(0, int(m_contentY / lh));
        const int bis = qMin(m_placeholderLines, int((m_contentY + height()) / lh) + 1);
        for (int i = von; i < bis; ++i)
            p->drawText(QRectF(0, i * lh - m_contentY + m_topPadding, width() - 10, lh),
                        Qt::AlignRight | Qt::AlignVCenter, QString::number(i + 1));
        return;
    }

    const int aktiveZeile = d->findBlock(m_cursorPosition).blockNumber();

    //  Beim ERSTEN sichtbaren Block anfangen statt vorne im Dokument: bei
    //  240 000 Zeilen waere das Durchlaufen von Block 0 an bei JEDEM Malen
    //  spuerbar. `hitTest` findet die Stelle direkt.
    const int trefferPos = lay->hitTest(QPointF(0, m_contentY), Qt::FuzzyHit);
    QTextBlock block = d->findBlock(qMax(0, trefferPos));
    if (!block.isValid())
        block = d->firstBlock();
    if (block.previous().isValid())
        block = block.previous();

    const qreal unten = m_contentY + height();
    const QFontMetricsF fm(m_font);
    //  Wie drawText(Rechteck, rechts | mittig): Zeilenhoehe der Geraeteschrift, rechte Kante minus Breite.
    const QFont geraeteSchrift(m_font, p->device());
    const qreal schriftHoehe = QFontMetricsF(geraeteSchrift).height();
    const QTransform t = p->transform();
    if (m_nummernSkala != t.m11() || m_nummernSchrift != geraeteSchrift || m_nummern.size() > 2048) {
        m_nummern.clear();
        m_nummernSkala = t.m11();
        m_nummernSchrift = geraeteSchrift;
    }

    while (block.isValid()) {
        //  Zugeklappte Zeilen bekommen KEINE Nummer. Ihr Rechteck ist null hoch
        //  und laege sonst genau auf der naechsten sichtbaren Zeile - die
        //  Nummern druckten uebereinander (s. `TextFoldBar`).
        if (!block.isVisible()) { block = block.next(); continue; }
        const QRectF r = lay->blockBoundingRect(block);
        if (r.top() > unten) break;
        if (r.bottom() >= m_contentY) {
            const qreal y = r.top() - m_contentY + m_topPadding;
            QTextLayout* tl = block.layout();
            const qreal zeilenhoehe = (tl && tl->lineCount() > 0) ? tl->lineAt(0).height()
                                                                  : fm.height();
            const bool aktiv = (block.blockNumber() == aktiveZeile);
            //  Eine Fundstelle sticht die aktive Zeile: sie ist die seltenere
            //  und die wichtigere Auskunft.
            const bool kaputt = m_problems && m_problems->inBlock(block.blockNumber());
            const QColor farbe = kaputt ? m_problemColor
                               : aktiv  ? m_activeColor : m_textColor;
            p->setPen(farbe);
            const int nummer = block.blockNumber() + 1;
            auto nr = m_nummern.constFind(nummer);
            if (nr == m_nummern.constEnd()) {
                QStaticText neu(QString::number(nummer));
                neu.setTextFormat(Qt::PlainText);
                neu.prepare(t, geraeteSchrift);
                nr = m_nummern.insert(nummer, neu);
            }
            p->drawStaticText(QPointF(width() - 10 - nr->size().width(), y + (zeilenhoehe - schriftHoehe) / 2), *nr);

            // In den Fortsetzungszeilen steht ein dünner senkrechter Strich mit kurzem Pfeil statt Leere: er zeigt, wie weit
            // eine logische Zeile reicht, ohne eine Nummer vorzutäuschen, die es dort nicht gibt.
            if (tl && tl->lineCount() > 1)
                zeichneAst(p, *tl, y, farbe);
        }
        block = block.next();
    }
}

}  // namespace mg::editor
