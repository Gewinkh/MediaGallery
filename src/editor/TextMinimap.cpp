#include "editor/TextMinimap.h"
#include "editor/SteppedLayout.h"

#include <QAbstractTextDocumentLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>

#include <cmath>

namespace mg::editor {
namespace {

//  Hoehe einer Zeile in der Spalte. Drei Pixel sind der Punkt, an dem die FORM
//  des Dokuments noch zu erkennen ist (Einrueckung, Bloecke, Leerzeilen) und
//  gleichzeitig genug Zeilen hineinpassen, damit die Spalte etwas nuetzt.
constexpr qreal kZeilenhoehe = 3.0;
//  Wie viele Spalten Text die Breite darstellt. Laengere Zeilen laufen rechts
//  aus - genau wie in Kate: die Minimap zeigt die Form, nicht den Inhalt.
constexpr int kSpalten = 90;

}  // namespace

TextMinimap::TextMinimap(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setAcceptedMouseButtons(Qt::LeftButton);
    setAntialiasing(false);   // Balken von wenigen Pixeln - Glaettung macht Matsch
    grundUebernehmen();
}

QTextDocument* TextMinimap::doc() const {
    return m_quickDoc ? m_quickDoc->textDocument() : nullptr;
}

void TextMinimap::setDocument(QQuickTextDocument* d) {
    if (d == m_quickDoc) return;
    if (m_quickDoc) disconnect(m_quickDoc, nullptr, this, nullptr);
    if (QTextDocument* alt = doc())
        disconnect(alt, nullptr, this, nullptr);

    m_quickDoc = d;
    //  Die Zaehlung gehoert dem alten Dokument: ein im Faden geladenes kam mit einem Block, die Spalte blieb dabei.
    m_zaehlungAlt = true;
    //  Ein im Faden geladenes Dokument tauscht den Inhalt hinter demselben `d`: dann wie neu gesetzt anhaengen.
    if (d)
        connect(d, &QQuickTextDocument::textDocumentChanged, this, [this, d] {
            disconnect(d, nullptr, this, nullptr);
            m_quickDoc = nullptr;
            setDocument(d);
        });

    if (QTextDocument* neu = doc()) {
        connect(neu, &QTextDocument::contentsChanged, this,
                [this] { m_zaehlungAlt = true; balkenAlt(); });
        //  Der Faerber schreibt Formate ohne Inhaltsaenderung, das meldet nur das Layout. `SteppedLayout` trennt es
        //  von Breitenschritten, die die Balken nicht aendern; bei Qts Layout gilt jedes `update` als neue Faerbung.
        //  Neu gezaehlt wird nur auf `updateBlock`: `TextFoldBar` sendet es nach jedem `setVisible`.
        if (auto* lay = neu->documentLayout()) {
            if (auto* stufen = qobject_cast<SteppedLayout*>(lay)) {
                connect(stufen, &SteppedLayout::formatsChanged, this, [this] { balkenAlt(); });
                connect(lay, &QAbstractTextDocumentLayout::update, this, [this] { update(); });
            } else {
                connect(lay, &QAbstractTextDocumentLayout::update, this, [this] { balkenAlt(); });
            }
            connect(lay, &QAbstractTextDocumentLayout::updateBlock, this,
                    [this] { m_zaehlungAlt = true; balkenAlt(); });
        }
    }
    emit documentChanged();
    balkenAlt();
}

void TextMinimap::setContentY(qreal v) {
    if (qFuzzyCompare(v, m_contentY)) return;
    m_contentY = v; emit viewChanged(); update();
}
void TextMinimap::setViewportHeight(qreal v) {
    if (qFuzzyCompare(v, m_viewportH)) return;
    m_viewportH = v; emit viewChanged(); update();
}
void TextMinimap::setContentHeight(qreal v) {
    if (qFuzzyCompare(v, m_contentH)) return;
    m_contentH = v; emit viewChanged(); update();
}
void TextMinimap::setTopPadding(qreal v) {
    if (qFuzzyCompare(1 + v, 1 + m_textOben)) return;
    m_textOben = v; emit viewChanged(); update();
}
void TextMinimap::setBackgroundColor(const QColor& c) {
    if (c == m_background) return;
    m_background = c;
    grundUebernehmen();
    emit styleChanged(); update();
}
//  Qt fuellt das Bild vor paint() ohnehin mit fillColor: ein deckender Grund geht dorthin, paint() fuellt nicht noch
//  einmal. opaquePainting bleibt aus: die Verdeckungsrechnung des Software-Renderers kostete mehr als sie sparte.
void TextMinimap::grundUebernehmen() {
    const bool deckend = m_background.alpha() == 255;
    setFillColor(deckend ? m_background : QColor(Qt::transparent));
}
void TextMinimap::setTextColor(const QColor& c) {
    if (c == m_textColor) return;
    m_textColor = c; emit styleChanged(); balkenAlt();
}
void TextMinimap::setViewportColor(const QColor& c) {
    if (c == m_viewportColor) return;
    m_viewportColor = c; emit styleChanged(); update();
}
void TextMinimap::setBorderColor(const QColor& c) {
    if (c == m_borderColor) return;
    m_borderColor = c; emit styleChanged(); update();
}

int TextMinimap::sichtbareAnzahl() const {
    const QTextDocument* d = doc();
    if (!d) return 0;
    if (m_zaehlungAlt) {
        m_sichtbare.clear();
        int n = 0;
        for (QTextBlock b = d->begin(); b.isValid(); b = b.next())
            if (b.isVisible()) ++n;
        if (n != d->blockCount()) {
            m_sichtbare.reserve(size_t(n));
            for (QTextBlock b = d->begin(); b.isValid(); b = b.next())
                if (b.isVisible()) m_sichtbare.push_back(b.blockNumber());
        }
        m_sichtbar = n;
        m_zaehlungAlt = false;
    }
    return m_sichtbar;
}

QTextBlock TextMinimap::sichtbarerBlock(int rang) const {
    const QTextDocument* d = doc();
    const int n = sichtbareAnzahl();
    if (!d || n == 0) return {};
    rang = qBound(0, rang, n - 1);
    return d->findBlockByNumber(m_sichtbare.empty() ? rang : m_sichtbare[size_t(rang)]);
}

//  Eine Zeile der Spalte je sichtbarem Block, gleich wie hoch er im Text umbricht: der Bruchteil innerhalb des Blocks
//  kommt aus seiner echten Lage. Verborgene Bloecke haben keine Lage, gesucht wird darum ueber den Rang der sichtbaren.
qreal TextMinimap::spalteBei(qreal inhaltY) const {
    const QTextDocument* d = doc();
    const int n = sichtbareAnzahl();
    if (!d || n == 0) return 0;
    const QAbstractTextDocumentLayout* lay = d->documentLayout();
    const qreal y = inhaltY - m_textOben;
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        const int mitte = (lo + hi + 1) / 2;
        if (lay->blockBoundingRect(sichtbarerBlock(mitte)).top() <= y) lo = mitte;
        else hi = mitte - 1;
    }
    const QRectF r = lay->blockBoundingRect(sichtbarerBlock(lo));
    const qreal anteil = r.height() > 0 ? qBound(0.0, (y - r.top()) / r.height(), 1.0) : 0.0;
    return (lo + anteil) * kZeilenhoehe;
}

qreal TextMinimap::inhaltBei(qreal spalteY) const {
    const QTextDocument* d = doc();
    const int n = sichtbareAnzahl();
    if (!d || n == 0) return 0;
    const qreal zeile = qBound(0.0, spalteY / kZeilenhoehe, qreal(n));
    const int rang = qMin(int(zeile), n - 1);
    const QRectF r = d->documentLayout()->blockBoundingRect(sichtbarerBlock(rang));
    return m_textOben + r.top() + (zeile - rang) * r.height();
}

//  Passt die Datei nicht hinein, wandert die Spalte so mit, dass das Sichtfenster ueber die ganze Hoehe laeuft wie der
//  Griff einer Bildlaufleiste (oben am Anfang, unten am Ende) und dabei auf den Zeilen liegt, die der Text zeigt.
TextMinimap::Lage TextMinimap::lage(qreal c) const {
    Lage l;
    const qreal gesamt = sichtbareAnzahl() * kZeilenhoehe;
    if (gesamt <= 0) return l;
    const qreal oben = spalteBei(c);
    l.hoch = qMax(6.0, spalteBei(c + m_viewportH) - oben);
    if (gesamt > height()) {
        const qreal anteil = qBound(0.0, c / qMax(1.0, m_contentH - m_viewportH), 1.0);
        l.versatz = qBound(0.0, oben - anteil * qMax(0.0, height() - l.hoch), gesamt - height());
    }
    l.oben = oben - l.versatz;
    return l;
}

void TextMinimap::setProblems(TextProblems* pr) {
    if (pr == m_problems) return;
    if (m_problems) disconnect(m_problems, nullptr, this, nullptr);
    m_problems = pr;
    if (m_problems)
        connect(m_problems, &TextProblems::problemsChanged, this, [this] { balkenAlt(); });
    emit problemsItemChanged();
    balkenAlt();
}

void TextMinimap::setProblemColor(const QColor& c) {
    if (c == m_problemColor) return;
    m_problemColor = c; emit styleChanged(); balkenAlt();
}

void TextMinimap::paint(QPainter* p) {
    if (m_background.alpha() != 255) p->fillRect(QRectF(0, 0, width(), height()), m_background);
    if (m_borderColor.alpha() > 0)
        p->fillRect(QRectF(0, 0, 1, height()), m_borderColor);

    if (!doc() || width() <= 0) return;

    //  Die Balken haengen an Text, Formaten und Faltung, nicht an Breite oder Rollstand des Textes: ein Ausschnitt mit
    //  einer Viertelhoehe Vorrat je Seite traegt Breitenschritte und kurzes Rollen, gezeichnet wird nur der Rahmen.
    const Lage sicht = lage(m_contentY);
    const qreal rand = std::ceil(height() / 4.0 / kZeilenhoehe) * kZeilenhoehe;
    const qreal dpr = p->device()->devicePixelRatio();
    const QSize groesse(int(std::ceil(width() * dpr)), int(std::ceil((height() + 2 * rand) * dpr)));
    const qreal hoch = groesse.height() / dpr;
    if (m_streifenStand != m_stand || m_streifen.size() != groesse || m_streifen.devicePixelRatio() != dpr
        || sicht.versatz < m_streifenOben || sicht.versatz + height() > m_streifenOben + hoch) {
        if (m_streifen.size() != groesse) m_streifen = QImage(groesse, QImage::Format_ARGB32_Premultiplied);
        m_streifen.setDevicePixelRatio(dpr);
        m_streifen.fill(Qt::transparent);
        m_streifenOben = std::max(0.0, std::floor((sicht.versatz - rand) / kZeilenhoehe) * kZeilenhoehe);
        QPainter q(&m_streifen);
        balkenZeichnen(&q, m_streifenOben, hoch);
        m_streifenStand = m_stand;
    }
    p->drawImage(QPointF(0, m_streifenOben - sicht.versatz), m_streifen);

    if (m_contentH > 0 && m_viewportH > 0) p->fillRect(QRectF(0, sicht.oben, width(), sicht.hoch), m_viewportColor);
}

void TextMinimap::balkenZeichnen(QPainter* p, qreal versatz, qreal hoch) {
    const qreal zeichenB = width() / qreal(kSpalten);

    //  Gezaehlt wird ueber die SICHTBAREN Bloecke - eine zugeklappte Funktion
    //  ist auch in der Uebersicht weg, sonst zeigte die Spalte etwas anderes
    //  als der Text daneben (s. `TextFoldBar`).
    const int ersterSichtbar = qMax(0, int(versatz / kZeilenhoehe));
    QTextBlock block = ersterSichtbar < sichtbareAnzahl() ? sichtbarerBlock(ersterSichtbar) : QTextBlock();
    int lfd = ersterSichtbar;

    //  Grundfarbe fuer Text ohne eigene Faerbung, bewusst abgeschwaecht: die
    //  Syntaxfarben sollen die Form tragen, nicht ein Grauschleier.
    QColor grund = m_textColor;
    grund.setAlpha(110);

    while (block.isValid()) {
        if (!block.isVisible()) { block = block.next(); continue; }
        const qreal y = lfd * kZeilenhoehe - versatz;
        ++lfd;
        if (y > hoch) break;
        if (y + kZeilenhoehe >= 0) {
            const QString text = block.text();
            //  Vom ersten bis zum letzten sichtbaren Zeichen - die Einrueckung
            //  bleibt dadurch leer, und genau daran erkennt man die Form.
            qsizetype von = 0;
            while (von < text.size() && text.at(von).isSpace()) ++von;
            qsizetype bis = text.size();
            while (bis > von && text.at(bis - 1).isSpace()) --bis;

            if (bis > von) {
                const qreal x0 = von * zeichenB;
                const qreal x1 = qMin(width(), bis * zeichenB);
                if (x1 > x0)
                    p->fillRect(QRectF(x0, y, x1 - x0, kZeilenhoehe - 1.0), grund);

                //  Die Farben des Faerbers daruebersetzen - sie stehen bereits
                //  im Block, es wird nichts neu gerechnet.
                if (const QTextLayout* lay = block.layout()) {
                    const auto bereiche = lay->formats();
                    for (const QTextLayout::FormatRange& fr : bereiche) {
                        if (fr.length <= 0) continue;
                        const QBrush b = fr.format.foreground();
                        if (b.style() == Qt::NoBrush) continue;
                        const qreal fx0 = fr.start * zeichenB;
                        const qreal fx1 = qMin(width(), (fr.start + fr.length) * zeichenB);
                        if (fx1 <= fx0 || fx0 >= width()) continue;
                        p->fillRect(QRectF(fx0, y, fx1 - fx0, kZeilenhoehe - 1.0),
                                    b.color());
                    }
                }
            }

            //  Ein Punkt am rechten Rand, wenn diese Zeile eine Fundstelle
            //  traegt. Er entsteht HIER, weil `lfd` die Zeile in der Spalte
            //  schon kennt - eine eigene Umrechnung liefe je Punkt ueber das
            //  ganze Dokument, und zugeklappte Zeilen zaehlen nicht mit.
            if (m_problems && m_problems->inBlock(block.blockNumber())) {
                const qreal r = qMin(2.0, width() * 0.12);
                p->setRenderHint(QPainter::Antialiasing, true);
                p->setPen(Qt::NoPen);
                p->setBrush(m_problemColor);
                p->drawEllipse(QPointF(width() - r - 1.0, y + kZeilenhoehe * 0.5), r, r);
            }
        }
        block = block.next();
    }
}

void TextMinimap::itemChange(ItemChange change, const ItemChangeData& value) {
    if (change == ItemVisibleHasChanged && !value.boolValue) {
        m_streifen = QImage();
        m_streifenStand = 0;
    }
    QQuickPaintedItem::itemChange(change, value);
}

//  Gezogen wird das Sichtfenster am gegriffenen Punkt: es bleibt unter dem Zeiger und erreicht oben den Anfang, unten
//  das Ende der Datei.
void TextMinimap::ziehen(qreal y) {
    const qreal gesamt = sichtbareAnzahl() * kZeilenhoehe;
    const qreal rollbar = qMax(0.0, m_contentH - m_viewportH);
    if (gesamt <= 0 || m_contentH <= 0) return;
    qreal ziel;
    if (gesamt <= height()) {
        ziel = inhaltBei(y - m_griff);
    } else {
        const qreal lauf = height() - lage(m_contentY).hoch;
        ziel = lauf > 0 ? qBound(0.0, (y - m_griff) / lauf, 1.0) * rollbar : 0.0;
    }
    emit scrollRequested(qBound(0.0, ziel, rollbar));
}

//  Ein Klick ins Sichtfenster greift es; daneben springt die Zeile unter dem Zeiger in die Mitte der Sicht.
void TextMinimap::mousePressEvent(QMouseEvent* e) {
    e->accept();
    const qreal y = e->position().y();
    const Lage l = lage(m_contentY);
    if (y >= l.oben && y <= l.oben + l.hoch) {
        m_griff = y - l.oben;
        return;
    }
    const qreal rollbar = qMax(0.0, m_contentH - m_viewportH);
    if (m_contentH <= 0 || sichtbareAnzahl() == 0) return;
    const qreal ziel = qBound(0.0, inhaltBei(y + l.versatz) - m_viewportH / 2.0, rollbar);
    const Lage neu = lage(ziel);
    m_griff = qBound(0.0, y - neu.oben, neu.hoch);
    emit scrollRequested(ziel);
}

void TextMinimap::mouseMoveEvent(QMouseEvent* e) {
    ziehen(e->position().y());
    e->accept();
}

}  // namespace mg::editor
