#include "editor/MarkdownRaster.h"

#include "editor/MarkdownRender.h"

#include <QPainter>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGRendererInterface>
#include <QSGTextNode>
#include <QSGTexture>
#include <QTextLayout>
#include <algorithm>
#include <cmath>

namespace mg::editor::raster {
namespace {

constexpr qreal kSchritte[] = {0,         1. / 16,  -1. / 16, 1. / 8, -1. / 8, 3. / 16,
                               -3. / 16, 1. / 4,   -1. / 4,  5. / 16, -5. / 16};
//  Logische Masse der Kopfleiste.
constexpr qreal kRadius = 8, kPunkt = 10, kPunktX = 12, kPunktSchritt = 16, kSchildX = 66;

//  Der Schritt mit dem groessten Abstand; `frei` liefert ihn, bei Gleichstand gilt der kleinere Versatz.
template <class F>
qreal besterSchub(F frei) {
    qreal schub = 0, abstand = -1;
    for (const qreal s : kSchritte) {
        const qreal a = frei(s, abstand);
        if (a <= abstand + 1e-6) continue;
        abstand = a;
        schub = s;
    }
    return schub;
}

Formen formen(const KastenStil& stil, qreal d) {
    Formen f;
    const int r = f.radius = auf(kRadius * d), t = dicke(d), k = 2 * r + 4;
    for (int unten = 0; unten < 2; ++unten) {
        QImage b(k, k, QImage::Format_ARGB32_Premultiplied);
        b.fill(Qt::transparent);
        QPainter p(&b);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        //  Ersetzen statt mischen: die durchscheinende Linie liegt auf der Seite, nicht auf der Fuellung.
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.setBrush(stil.linie);
        p.drawRoundedRect(QRectF(0, 0, k, k), r, r);
        p.setBrush(unten ? stil.rumpf : stil.leiste);
        p.drawRoundedRect(QRectF(t, t, k - 2 * t, k - 2 * t), r - t, r - t);
        p.end();
        f.bilder[2 * unten] = b.copy(0, unten ? k - r : 0, r, r);
        f.bilder[2 * unten + 1] = b.copy(k - r, unten ? k - r : 0, r, r);
    }
    const int g = auf(kPunkt * d), links = auf(kPunktX * d);
    QImage b(auf((kPunktX + 2 * kPunktSchritt) * d) - links + g, g, QImage::Format_ARGB32_Premultiplied);
    b.fill(Qt::transparent);
    QPainter p(&b);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setOpacity(0.85);
    qreal x = kPunktX;
    for (const QRgb c : {0xffff5f57u, 0xfffebc2eu, 0xff28c840u}) {
        p.setBrush(QColor(c));
        p.drawEllipse(QRectF(auf(x * d) - links, 0, g, g));
        x += kPunktSchritt;
    }
    p.end();
    f.bilder[4] = b;
    return f;
}

//  Flaechen und Bilder eines Kastens; Zahl und Reihenfolge haengen nicht von der Groesse ab.
template <class F, class B>
void teile(const QRect& g, const KastenStil& stil, const Formen& f, qreal d, F fuelle, B bild) {
    const int t = dicke(d), k = auf(md::kCodeHeader * d), r = f.radius;
    const int l = g.x(), o = g.y(), w = g.width(), h = g.height(), u = o + h, re = l + w;
    fuelle(QRect(l + r, o, w - 2 * r, t), stil.linie);
    fuelle(QRect(l + r, o + t, w - 2 * r, r - t), stil.leiste);
    fuelle(QRect(l + t, o + r, w - 2 * t, k - r), stil.leiste);
    fuelle(QRect(l + t, o + k, w - 2 * t, h - k - r), stil.rumpf);
    fuelle(QRect(l + t, o + k, w - 2 * t, t), stil.linie);
    fuelle(QRect(l + r, u - r, w - 2 * r, r - t), stil.rumpf);
    fuelle(QRect(l + r, u - t, w - 2 * r, t), stil.linie);
    fuelle(QRect(l, o + r, t, h - 2 * r), stil.linie);
    fuelle(QRect(re - t, o + r, t, h - 2 * r), stil.linie);
    bild(QPoint(l, o), 0);
    bild(QPoint(re - r, o), 1);
    bild(QPoint(l, u - r), 2);
    bild(QPoint(re - r, u - r), 3);
    bild(QPoint(l + auf(kPunktX * d), o + (auf((md::kCodeHeader + 2) * d) - auf(kPunkt * d)) / 2), 4);
}

//  Beschriftung mit ihrer Grundlinie in Geraetepunkten ab der Ecke des Kastens.
struct Schild {
    std::shared_ptr<QTextLayout> tl;
    int grundlinie = 0;
};
Schild schild(const QString& text, const QFont& font, qreal d) {
    Schild s{std::make_shared<QTextLayout>(text, font)};
    s.tl->setCacheEnabled(true);
    s.tl->beginLayout();
    QTextLine z = s.tl->createLine();
    z.setLineWidth(1e6);
    s.tl->endLayout();
    s.grundlinie = auf((std::round(1 + (md::kCodeHeader - 1 - std::ceil(z.height())) / 2) + z.ascent()) * d);
    return s;
}

//  Qts Textknoten schneidet Glyphen am Tintenkasten ab: auch dessen Kanten muessen weg von ganzen und halben Punkten.
qreal schildSchub(const QTextLayout& tl, qreal d) {
    const QList<QGlyphRun> laeufe = tl.glyphRuns();
    const QRectF tinte = laeufe.isEmpty() ? QRectF() : laeufe.first().boundingRect();
    const qreal auf0 = tl.lineAt(0).ascent();
    const auto kante = [](qreal b) {
        b = 2 * b - std::floor(2 * b);
        return qMin(b, 1 - b) / 2;
    };
    return besterSchub([&](qreal s, qreal) {
        return std::min({0.5 - std::abs(s), kante((tinte.top() - auf0) * d + s), kante((tinte.bottom() - auf0) * d + s)});
    });
}

class KopfKnoten final : public Knoten {
public:
    KopfKnoten(QQuickWindow* w, qreal d, const KastenStil& stil, const Formen& f)
        : Knoten(w, d), m_stil(stil), m_formen(f) {}
    void dazu(const Kasten& k) {
        const QRect g = flaeche(k.rect, m_d);
        m_kaesten.push_back({g, k.language});
        m_rahmen |= logisch(g.adjusted(-1, -1, 1, 1), m_d);
        if (!k.language.isEmpty() && !m_schilder.contains(k.language))
            m_schilder.insert(k.language, schild(k.language, m_stil.font, m_d));
    }

protected:
    void male(QPainter& p, QPoint o, const QRect& sicht) override {
        for (const auto& [g, sprache] : m_kaesten) {
            if (!g.translated(o).intersects(sicht)) continue;
            teile(g.translated(o), m_stil, m_formen, m_d,
                  [&](const QRect& z, const QColor& c) { if (z.intersects(sicht)) p.fillRect(z, c); },
                  [&](QPoint z, int i) {
                      if (QRect(z, m_formen.bilder[i].size()).intersects(sicht)) p.drawImage(z, m_formen.bilder[i]);
                  });
        }
        //  Selbst gemalt statt als Textknoten: Qt schnitte die Glyphen an einer ganzen logischen Zeile ab.
        const qreal pr = p.device()->devicePixelRatio();
        p.setPen(m_stil.schrift);
        for (const auto& [g, sprache] : m_kaesten) {
            const QPoint ecke = g.topLeft() + o;
            const QSize leiste(g.width(), auf((md::kCodeHeader + 2) * m_d));
            if (sprache.isEmpty() || !QRect(ecke, leiste).intersects(sicht)) continue;
            const Schild s = m_schilder.value(sprache);
            //  Die Lage in der Abbildung, nicht als Punkt: den rundete `draw` auf 1/64 und waehlte je Ecke andere
            //  Glyphenbilder.
            p.setTransform(QTransform::fromTranslate((ecke.x() + auf(kSchildX * m_d) + kSeitSchub) / pr,
                                                     (ecke.y() + s.grundlinie) / pr));
            s.tl->draw(&p, QPointF(0, -s.tl->lineAt(0).ascent()));
        }
    }

private:
    std::vector<std::pair<QRect, QString>> m_kaesten;
    QHash<QString, Schild> m_schilder;
    KastenStil m_stil;
    Formen m_formen;
};

struct KastenKnoten : QSGTransformNode {
    int nr = -1;
    QRect g;
    QString sprache;
};

}  // namespace

int auf(qreal v) { return int(std::floor(v + 0.5)); }
int dicke(qreal d) { return qMax(1, auf(d)); }

QRect flaeche(const QRectF& r, qreal d) {
    const int l = auf(r.left() * d), o = auf(r.top() * d);
    return {l, o, qMax(1, auf(r.right() * d) - l), qMax(1, auf(r.bottom() * d) - o)};
}

//  Die Breitenvorschau rechnet Hoehen um: 1 kommt dort als 1 plus Rundungsfehler an.
constexpr qreal kStrich = 1.01;

QRect strich(const QRectF& r, qreal d) {
    QRect g = flaeche(r, d);
    if (r.height() <= kStrich) g.setHeight(dicke(d));
    return g;
}

QRect gitter(const QRectF& r, qreal d) {
    const int t = dicke(d);
    const auto hinter = [&](qreal linie) { return auf(linie * d) + t; };   // Ende einer Linie, die bei `linie` beginnt
    const bool waagrecht = r.height() <= kStrich, senkrecht = r.width() <= kStrich;
    const int l = waagrecht || senkrecht ? auf(r.left() * d) : hinter(r.left() - md::kTableLine);
    const int o = waagrecht || senkrecht ? auf(r.top() * d) : hinter(r.top() - md::kTableLine);
    const int re = waagrecht || senkrecht ? hinter(r.right() - md::kTableLine) : auf(r.right() * d);
    const int u = waagrecht || senkrecht ? hinter(r.bottom() - md::kTableLine) : auf(r.bottom() * d);
    return {l, o, senkrecht ? t : qMax(1, re - l), waagrecht ? t : qMax(1, u - o)};
}

QRectF logisch(const QRect& g, qreal d) { return {g.x() / d, g.y() / d, g.width() / d, g.height() / d}; }

qreal zeilenSchub(const QTextLayout& tl, qreal d) {
    return besterSchub([&](qreal s, qreal bisher) {
        qreal kleinst = 0.5 - std::abs(s);
        for (int i = 0; i < tl.lineCount() && kleinst > bisher; ++i) {
            const QTextLine z = tl.lineAt(i);
            const qreal b = (z.y() + z.ascent()) * d + s;
            kleinst = qMin(kleinst, std::abs(b - std::floor(b) - 0.5));
        }
        return kleinst;
    });
}

void Knoten::render(const RenderState* state) {
    auto* p = static_cast<QPainter*>(
        m_fenster->rendererInterface()->getResource(m_fenster, QSGRendererInterface::PainterResource));
    const QRegion* klipp = state->clipRegion();
    //  Eine leere Region heisst hier ganz verdeckt, nicht ungeklippt.
    if (!p || (klipp && klipp->isEmpty())) return;
    p->save();
    if (klipp) p->setClipRegion(*klipp, p->hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
    p->setOpacity(p->opacity() * inheritedOpacity());
    const qreal pr = p->device()->devicePixelRatio();
    const QRect ziel(0, 0, p->device()->width(), p->device()->height());
    const QRect sicht = p->hasClipping() ? QTransform::fromScale(pr, pr).mapRect(p->clipBoundingRect()).toAlignedRect()
                                         : QTransform::fromScale(pr, pr).mapRect(QRectF(ziel)).toAlignedRect();
    p->setTransform(matrix()->toTransform(), true);
    const QTransform t = p->deviceTransform();
    p->setTransform(QTransform::fromScale(1 / pr, 1 / pr));
    p->setRenderHint(QPainter::Antialiasing, false);
    male(*p, QPoint(auf(t.dx()), auf(t.dy())), sicht);
    p->restore();
}

void Flaechen::dazu(const QRect& g, const QColor& farbe) {
    m_teile.emplace_back(g, farbe);
    m_rahmen |= logisch(g, m_d);
}

void Flaechen::male(QPainter& p, QPoint o, const QRect& sicht) {
    for (const auto& [g, farbe] : m_teile)
        if (const QRect z = g.translated(o); z.intersects(sicht)) p.fillRect(z, farbe);
}

void Koepfe::leeren() {
    while (QSGNode* k = firstChild()) {
        removeChildNode(k);
        delete k;
    }
    qDeleteAll(m_farben);
    m_farben.clear();
    for (QSGTexture*& t : m_bilder) delete std::exchange(t, nullptr);
}

//  Alle im Atlas: Qt fasst die Knoten sonst nicht zusammen. Das zweite, durchsichtige Pixel haelt den Alphakanal.
QSGTexture* Koepfe::farbe(QQuickWindow* fenster, const QColor& c) {
    QSGTexture*& t = m_farben[c.rgba()];
    if (!t) {
        QImage punkt(2, 1, QImage::Format_ARGB32_Premultiplied);
        punkt.fill(Qt::transparent);
        punkt.setPixelColor(0, 0, c);
        t = fenster->createTextureFromImage(punkt, {QQuickWindow::TextureHasAlphaChannel, QQuickWindow::TextureCanUseAtlas});
    }
    return t;
}

void Koepfe::setze(QQuickWindow* fenster, const QList<Kasten>& kaesten, qreal von, qreal bis, const KastenStil& stil,
                   int renderType, bool software) {
    const qreal d = fenster->effectiveDevicePixelRatio();
    if (d != m_d || stil != m_stil || renderType != m_renderType || software != m_software) {
        leeren();
        m_d = d;
        m_stil = stil;
        m_renderType = renderType;
        m_software = software;
        m_formen = formen(stil, d);
    }
    const auto anfang = std::partition_point(kaesten.cbegin(), kaesten.cend(),
                                             [&](const Kasten& k) { return k.rect.bottom() <= von; });
    const auto ende = std::partition_point(anfang, kaesten.cend(), [&](const Kasten& k) { return k.rect.top() < bis; });
    if (software) {
        leeren();
        if (anfang == ende) return;
        auto* n = new KopfKnoten(fenster, d, stil, m_formen);
        for (auto k = anfang; k != ende; ++k) n->dazu(*k);
        appendChildNode(n);
        return;
    }
    for (int i = 0; i < 5; ++i)
        if (!m_bilder[i])
            m_bilder[i] = fenster->createTextureFromImage(
                m_formen.bilder[i], {QQuickWindow::TextureHasAlphaChannel, QQuickWindow::TextureCanUseAtlas});
    auto* alt = static_cast<KastenKnoten*>(firstChild());
    const auto verwerfe = [&] {
        auto* n = static_cast<KastenKnoten*>(alt->nextSibling());
        removeChildNode(alt);
        delete alt;
        alt = n;
    };
    for (auto k = anfang; k != ende; ++k) {
        const int nr = int(k - kaesten.cbegin());
        const QRect g = flaeche(k->rect, d);
        while (alt && (alt->nr < nr || (alt->nr == nr && alt->sprache != k->language))) verwerfe();
        KastenKnoten* n = alt && alt->nr == nr ? alt : nullptr;
        const bool neu = !n;
        if (neu) {
            n = new KastenKnoten;
            n->nr = nr;
            n->sprache = k->language;
        } else {
            alt = static_cast<KastenKnoten*>(alt->nextSibling());
        }
        if (neu || n->g.topLeft() != g.topLeft()) {
            QMatrix4x4 m;
            m.translate(float(g.x() / d), float(g.y() / d));
            n->setMatrix(m);
        }
        if (neu || n->g.size() != g.size()) {
            QSGNode* kind = n->firstChild();
            const auto setzeBild = [&](QSGTexture* t, const QRect& z, const QRectF& quelle) {
                auto* b = static_cast<QSGImageNode*>(kind);
                if (b) {
                    kind = b->nextSibling();
                } else {
                    b = fenster->createImageNode();
                    b->setTexture(t);
                    b->setSourceRect(quelle);
                    b->setFiltering(QSGTexture::Nearest);
                }
                b->setRect(logisch(z, d));
                if (neu) n->appendChildNode(b);
            };
            teile(QRect(QPoint(), g.size()), stil, m_formen, d,
                  [&](const QRect& z, const QColor& c) { setzeBild(farbe(fenster, c), z, QRectF(0, 0, 1, 1)); },
                  [&](QPoint z, int i) {
                      const QSize s = m_formen.bilder[i].size();
                      setzeBild(m_bilder[i], QRect(z, s), QRectF(QPointF(), s));
                  });
        }
        n->g = g;
        if (!neu) continue;
        if (!k->language.isEmpty()) {
            const Schild s = schild(k->language, stil.font, d);
            QSGTextNode* text = fenster->createTextNode();
            text->setColor(stil.schrift);
            text->setRenderType(QSGTextNode::RenderType(renderType));
            text->addTextLayout(QPointF((auf(kSchildX * d) + kSeitSchub) / d,
                                        (s.grundlinie + schildSchub(*s.tl, d)) / d - s.tl->lineAt(0).ascent()), s.tl.get());
            n->appendChildNode(text);
        }
        if (alt) insertChildNodeBefore(n, alt);
        else appendChildNode(n);
    }
    while (alt) verwerfe();
}

}  // namespace mg::editor::raster
