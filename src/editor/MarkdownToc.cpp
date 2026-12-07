#include "editor/MarkdownToc.h"

#include "editor/MarkdownRender.h"
#include "editor/MarkdownView.h"

#include <QAbstractTextDocumentLayout>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGGeometry>
#include <QSGRectangleNode>
#include <QSGTextNode>
#include <QSGTransformNode>

namespace mg::editor {

namespace {

constexpr qreal kKopf = 28;      // mindestens: Titelzeile bis zur Liste
constexpr qreal kKopfLuft = 12;  // unter mehrzeiligem Titel
constexpr qreal kLinks = 12;     // Text der obersten Ebene, rechts der Leitlinie
constexpr qreal kEinzug = 14;    // je Ebene
constexpr qreal kPad = 5;        // ueber und unter jedem Eintrag
constexpr qreal kRechts = 4;
//  Ein Sprung stellt die Ueberschrift 8 px unter die Kante; bis hierhin gilt ihr Abschnitt schon als gelesen.
constexpr qreal kSchwelle = 24;

// Titel aussen, die Liste im Ausschnitt darunter. Transformknoten: neue Kinder einer schlichten Wurzel zeichnete der
// Software-Renderer ohne die Lage des Items.
class TocZeichnung : public QSGTransformNode {
public:
    QSGTextNode* kopf = nullptr;
    QSGClipNode* ausschnitt = nullptr;
    QSGRectangleNode* linie = nullptr;
    QSGRectangleNode* balken = nullptr;
    QSGTextNode* text = nullptr;
};

}  // namespace

MarkdownToc::MarkdownToc(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    m_schrift = QGuiApplication::font();
    m_schrift.setPixelSize(13);
    m_kopfSchrift = QGuiApplication::font();
    m_kopfSchrift.setPixelSize(11);
    m_kopfSchrift.setBold(true);
    m_kopfSchrift.setCapitalization(QFont::AllUppercase);
    m_kopfSchrift.setLetterSpacing(QFont::AbsoluteSpacing, 1);
    m_titelSchrift = QGuiApplication::font();
    m_titelSchrift.setPixelSize(14);
    m_titelSchrift.setBold(true);
    m_kopfHoehe = kKopf;
    //  Wie `SmoothWheelArea`: gleiche Schrittweite und Kurve wie die Textflaeche daneben.
    m_rad.setDuration(180);
    m_rad.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_rad, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { rollen(v.toReal()); });
}

void MarkdownToc::setView(MarkdownView* v) {
    if (v == m_view) return;
    for (const auto& c : std::as_const(m_conns)) disconnect(c);
    m_conns.clear();
    m_view = v;
    if (v) {
        m_conns << connect(v, &MarkdownView::stateChanged, this, &MarkdownToc::eintraegeLesen);
        const auto lagen = [this] {
            lagenLesen();
            aktivSetzen();
        };
        //  Auch das Freigeben der Kachel meldet sich nur hier, ohne Zustandswechsel.
        m_conns << connect(v, &MarkdownView::decorationsChanged, this, [this, lagen] {
            eintraegeLesen();
            lagen();
        });
        m_conns << connect(v, &MarkdownView::umbruchChanged, this, lagen);
    }
    eintraegeLesen();
    emit viewChanged();
}

void MarkdownToc::setViewTop(qreal v) {
    if (v == m_top) return;
    m_top = v;
    m_sprung = -1;
    aktivSetzen();
    emit viewTopChanged();
}

void MarkdownToc::setTitle(const QString& t) {
    if (t == m_title) return;
    m_title = t;
    kopfAuslegen();
    emit lookChanged();
}

void MarkdownToc::setTextColor(const QColor& c) {
    if (c == m_textColor) return;
    m_textColor = c;
    auslegen();
    kopfAuslegen();
    emit lookChanged();
}

void MarkdownToc::setMutedColor(const QColor& c) {
    if (c == m_mutedColor) return;
    m_mutedColor = c;
    auslegen();
    kopfAuslegen();
    emit lookChanged();
}

void MarkdownToc::setLineColor(const QColor& c) {
    if (c == m_lineColor) return;
    m_lineColor = c;
    update();
    emit lookChanged();
}

qreal MarkdownToc::flaeche() const { return qMax<qreal>(0, height() - m_kopfHoehe); }

QColor MarkdownToc::farbe(int i) const { return i == m_aktiv || i == m_hover ? m_textColor : m_mutedColor; }

void MarkdownToc::eintraegeLesen() {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    const int rev = doc ? m_view->revision() : -1;
    if (rev == m_revision) return;
    m_revision = rev;
    m_eintraege.clear();
    m_aktiv = m_hover = m_druck = m_sprung = -1;
    m_rad.stop();
    m_dokTitel = doc ? doc->title : QString();
    kopfAuslegen();
    if (doc && md::hatVerzeichnis(*doc)) {
        m_eintraege.reserve(doc->headings.size());
        for (const md::Ueberschrift& u : doc->headings) m_eintraege.push_back({u.position, u.level, u.text, 0, 0, 0, {}});
    }
    m_ausgelegtFuer = -1;
    auslegen();
    lagenLesen();
    m_scroll = 0;
    aktivSetzen();
    update();
    emit entriesChanged();
    emit activeChanged();
    emit scrollChanged();
}

//  Je Ueberschrift ein Suchen und ein Rechteck: billig neben dem Auslegen, das dieses Signal ausloest.
void MarkdownToc::lagenLesen() {
    m_ys.clear();
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (!doc || m_eintraege.empty()) return;
    const QAbstractTextDocumentLayout* lay = doc->documentLayout();
    const UmbruchVorschau* u = m_view->umbruch();
    m_ys.reserve(qsizetype(m_eintraege.size()));
    for (const Eintrag& e : m_eintraege) {
        const qreal y = lay->blockBoundingRect(doc->findBlock(e.position)).top();
        m_ys.append(u ? u->abbilden(y) : y);
    }
}

void MarkdownToc::auslegen() {
    if (m_eintraege.empty() || width() <= 0) return;
    int oben = 6;
    for (const Eintrag& e : m_eintraege) oben = qMin(oben, e.level);
    qreal y = 0;
    for (int i = 0; i < int(m_eintraege.size()); ++i) {
        Eintrag& e = m_eintraege[size_t(i)];
        e.x = kLinks + kEinzug * (e.level - oben);
        e.y = y;
        faerben(i);
        y += e.h;
    }
    m_hoehe = y;
    m_ausgelegtFuer = width();
    rollen(m_scroll);
    update();
}

//  Die Farbe steht im Layout: der Textknoten nimmt sie nur aus dessen Formaten.
void MarkdownToc::faerben(int i) {
    Eintrag& e = m_eintraege[size_t(i)];
    e.tl = std::make_unique<QTextLayout>(e.text, m_schrift);
    QTextOption o;
    o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    e.tl->setTextOption(o);
    QTextLayout::FormatRange f{0, int(e.text.size()), {}};
    f.format.setForeground(farbe(i));
    e.tl->setFormats({f});
    e.tl->beginLayout();
    qreal y = 0;
    for (QTextLine z = e.tl->createLine(); z.isValid(); z = e.tl->createLine()) {
        z.setLineWidth(qMax<qreal>(1, width() - e.x - kRechts));
        z.setPosition(QPointF(0, y));
        y += z.height();
    }
    e.tl->endLayout();
    e.h = y + 2 * kPad;
}

void MarkdownToc::kopfAuslegen() {
    const bool dok = !m_dokTitel.isEmpty();
    const QString t = shownTitle();
    m_kopf = std::make_unique<QTextLayout>(t, dok ? m_titelSchrift : m_kopfSchrift);
    QTextOption o;
    o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_kopf->setTextOption(o);
    QTextLayout::FormatRange f{0, int(t.size()), {}};
    f.format.setForeground(dok ? m_textColor : m_mutedColor);
    m_kopf->setFormats({f});
    m_kopf->beginLayout();
    qreal y = 0;
    for (QTextLine z = m_kopf->createLine(); z.isValid(); z = m_kopf->createLine()) {
        z.setLineWidth(qMax<qreal>(1, width() - kLinks - kRechts));
        z.setPosition(QPointF(0, y));
        y += z.height();
    }
    m_kopf->endLayout();
    m_kopfHoehe = qMax(kKopf, y + kKopfLuft);
    rollen(m_scroll);
    update();
}

void MarkdownToc::aktivSetzen() {
    const int a = m_sprung >= 0 && m_top == m_sprungTop ? m_sprung
                  : m_ys.size() == qsizetype(m_eintraege.size()) ? tocAktiv(m_ys, m_top + kSchwelle) : -1;
    if (a == m_aktiv) return;
    const int alt = m_aktiv;
    m_aktiv = a;
    if (alt >= 0) faerben(alt);
    if (a >= 0) {
        faerben(a);
        //  Folgt der Leseposition: ein Eintrag ausserhalb rollt ins obere Drittel.
        const Eintrag& e = m_eintraege[size_t(a)];
        if (e.y < m_scroll || e.y + e.h > m_scroll + flaeche()) {
            m_rad.stop();
            rollen(e.y - flaeche() / 3);
        }
    }
    update();
    emit activeChanged();
}

void MarkdownToc::rollen(qreal s) {
    s = qBound<qreal>(0, s, qMax<qreal>(0, m_hoehe - flaeche()));
    if (s == m_scroll) return;
    m_scroll = s;
    update();
    emit scrollChanged();
}

int MarkdownToc::entryAt(qreal x, qreal y) const {
    if (y < m_kopfHoehe || y >= height() || x < 0 || x >= width()) return -1;
    const qreal yy = y - m_kopfHoehe + m_scroll;
    const auto it = std::upper_bound(m_eintraege.cbegin(), m_eintraege.cend(), yy,
                                     [](qreal v, const Eintrag& e) { return v < e.y; });
    if (it == m_eintraege.cbegin()) return -1;
    const auto& e = *std::prev(it);
    return yy < e.y + e.h ? int(std::prev(it) - m_eintraege.cbegin()) : -1;
}

void MarkdownToc::geometryChange(const QRectF& neu, const QRectF& alt) {
    QQuickItem::geometryChange(neu, alt);
    if (neu.width() != m_ausgelegtFuer) {
        auslegen();
        kopfAuslegen();
    }
    rollen(m_scroll);
    //  Nur verschoben (Teiler daneben): die Lage traegt Qts Knoten des Items, sonst baute jeder Schritt alle Texte neu.
    if (neu.size() != alt.size()) update();
}

void MarkdownToc::wheelEvent(QWheelEvent* e) {
    if (m_hoehe <= flaeche()) {
        e->ignore();
        return;
    }
    const qreal dy = e->angleDelta().y() != 0 ? e->angleDelta().y() / 120.0 * flaeche() * 0.45 : e->pixelDelta().y() * 1.6;
    //  Vom laufenden Ziel aus: schnelle Rastungen addieren sich.
    const qreal basis = m_rad.state() == QAbstractAnimation::Running ? m_rad.endValue().toReal() : m_scroll;
    const qreal ziel = qBound<qreal>(0, basis - dy, m_hoehe - flaeche());
    m_rad.stop();
    m_rad.setStartValue(m_scroll);
    m_rad.setEndValue(ziel);
    m_rad.start();
}

void MarkdownToc::mousePressEvent(QMouseEvent* e) {
    m_druck = entryAt(e->position().x(), e->position().y());
    if (m_druck < 0) e->ignore();
}

void MarkdownToc::mouseReleaseEvent(QMouseEvent* e) {
    const int i = entryAt(e->position().x(), e->position().y());
    const bool treffer = i >= 0 && i == m_druck;
    m_druck = -1;
    if (!treffer) return;
    //  Die Flaeche rollt noch im Signal; danach steht `m_top` am Ziel.
    emit activated(m_eintraege[size_t(i)].position);
    m_sprung = i;
    m_sprungTop = m_top;
    aktivSetzen();
}

void MarkdownToc::hoverMoveEvent(QHoverEvent* e) {
    const int i = entryAt(e->position().x(), e->position().y());
    if (i == m_hover) return;
    const int alt = m_hover;
    m_hover = i;
    if (alt >= 0) faerben(alt);
    if (i >= 0) {
        faerben(i);
        setCursor(Qt::PointingHandCursor);
    } else {
        unsetCursor();
    }
    update();
}

void MarkdownToc::hoverLeaveEvent(QHoverEvent*) {
    if (m_hover < 0) return;
    const int alt = m_hover;
    m_hover = -1;
    faerben(alt);
    unsetCursor();
    update();
}

QSGNode* MarkdownToc::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    if (m_eintraege.empty() || !window()) {
        delete old;
        return nullptr;
    }
    auto* w = static_cast<TocZeichnung*>(old);
    if (!w) {
        w = new TocZeichnung;
        const auto art = QSGTextNode::RenderType(QQuickWindow::textRenderType());
        w->kopf = window()->createTextNode();
        w->kopf->setRenderType(art);
        w->appendChildNode(w->kopf);
        //  Rechteckiger Ausschnitt; die Geometrie braucht nur der Schablonenweg bei gedrehter Lage.
        w->ausschnitt = new QSGClipNode;
        w->ausschnitt->setIsRectangular(true);
        w->ausschnitt->setGeometry(new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 4));
        w->ausschnitt->setFlag(QSGNode::OwnsGeometry);
        w->appendChildNode(w->ausschnitt);
        w->linie = window()->createRectangleNode();
        w->balken = window()->createRectangleNode();
        w->text = window()->createTextNode();
        w->text->setRenderType(art);
        w->ausschnitt->appendChildNode(w->linie);
        w->ausschnitt->appendChildNode(w->balken);
        w->ausschnitt->appendChildNode(w->text);
    }
    w->kopf->clear();
    if (m_kopf) w->kopf->addTextLayout(QPointF(kLinks, 0), m_kopf.get());

    const QRectF clip(0, m_kopfHoehe, width(), flaeche());
    QSGGeometry::updateRectGeometry(w->ausschnitt->geometry(), clip);
    w->ausschnitt->setClipRect(clip);
    w->ausschnitt->markDirty(QSGNode::DirtyGeometry);

    const qreal y0 = m_kopfHoehe - m_scroll;
    w->linie->setRect(QRectF(0, y0, 1, m_hoehe));
    w->linie->setColor(m_lineColor);
    if (m_aktiv >= 0) {
        const Eintrag& e = m_eintraege[size_t(m_aktiv)];
        w->balken->setRect(QRectF(0, y0 + e.y, 2, e.h));
    } else {
        w->balken->setRect(QRectF());
    }
    w->balken->setColor(m_textColor);

    w->text->clear();
    for (const Eintrag& e : m_eintraege) {
        if (y0 + e.y + e.h <= m_kopfHoehe) continue;
        if (y0 + e.y >= height()) break;
        w->text->addTextLayout(QPointF(e.x, y0 + e.y + kPad), e.tl.get());
    }
    return w;
}

}  // namespace mg::editor
