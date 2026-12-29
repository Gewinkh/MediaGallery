#pragma once
#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QList>
#include <QRect>
#include <QSGRenderNode>
#include <QSGTransformNode>
#include <QString>
#include <memory>
#include <vector>

class QPainter;
class QQuickWindow;
class QSGTexture;
class QTextLayout;

// MarkdownRaster - ein Raster aus Geraetepunkten fuer die Markdown-Ansicht: gerundet wird im Dokument, nie in der Szene.
namespace mg::editor::raster {

int auf(qreal v);
int dicke(qreal d);   // einer Linie von einem logischen Pixel
//  In Geraetepunkten des Dokuments, beide Kanten nach derselben Regel: Nachbarn teilen sich eine.
QRect flaeche(const QRectF& r, qreal d);
//  Wie `flaeche`, aber was hoechstens ein logisches Pixel hoch ist, behaelt die feste Dicke.
QRect strich(const QRectF& r, qreal d);
//  Teil eines Tabellengitters: Linien fest dick und bis ans Ende der querenden, die Kopfflaeche genau zwischen ihnen.
QRect gitter(const QRectF& r, qreal d);
QRectF logisch(const QRect& g, qreal d);
//  Haelt die Grundlinien vom halben Geraetepunkt fern: dort entscheidet das float-Rauschen je Rollstand anders.
qreal zeilenSchub(const QTextLayout& tl, qreal d);

//  Seitlicher Versatz von Text: genau auf einem Viertelpunkt wechselte Qts Glyphenbild mit jedem Schritt des Teilers.
inline constexpr qreal kSeitSchub = 2.5 / 256;
//  Abstand zur ganzen Kante, nur fuer Qts Software-Renderer: auf der Grafikkarte verwaesche er sie.
inline constexpr qreal kKantenSchub = 0.125;

struct Kasten {
    QRectF rect;
    QString language;
};

struct KastenStil {
    QColor rumpf, leiste, linie, schrift;
    QFont font;
    bool operator==(const KastenStil&) const = default;
};

// Zeichnet auf dem Software-Backend selbst, auf ganzen Geraetepunkten; auf der Grafikkarte zeigte er nichts.
class Knoten : public QSGRenderNode {
public:
    Knoten(QQuickWindow* fenster, qreal d) : m_fenster(fenster), m_d(d) {}
    RenderingFlags flags() const override { return BoundedRectRendering; }
    StateFlags changedStates() const override { return {}; }
    QRectF rect() const override { return m_rahmen; }
    void render(const RenderState* state) override;

protected:
    //  `o`: Ursprung des Dokuments, `sicht`: zu zeichnender Bereich, beide in Geraetepunkten des Ziels.
    virtual void male(QPainter& p, QPoint o, const QRect& sicht) = 0;

    QQuickWindow* m_fenster;
    qreal m_d;
    QRectF m_rahmen;
};

// Viele einfarbige Flaechen in einem Knoten: einzelne zerstueckelten je Bild die Schadensregion.
class Flaechen final : public Knoten {
public:
    using Knoten::Knoten;
    void dazu(const QRect& g, const QColor& farbe);
    bool leer() const { return m_teile.empty(); }

protected:
    void male(QPainter& p, QPoint o, const QRect& sicht) override;

private:
    std::vector<std::pair<QRect, QColor>> m_teile;
};

struct Formen {
    int radius = 0;
    QImage bilder[5];   // Ecken oben links, rechts, unten links, rechts, dann die drei Punkte
};

// Rahmen und Kopfleiste der Code-Kaesten, alles an der einen gerundeten Ecke. Software malt sie in einem Knoten, sonst
// steht je Kasten ein Teilbaum, den ein Teiler-Schritt nur anpasst.
class Koepfe final : public QSGTransformNode {
public:
    ~Koepfe() override { leeren(); }
    //  `kaesten` von oben nach unten; gebaut wird, was [von, bis) beruehrt.
    void setze(QQuickWindow* fenster, const QList<Kasten>& kaesten, qreal von, qreal bis, const KastenStil& stil,
               int renderType, bool software);

private:
    QHash<QRgb, QSGTexture*> m_farben;   // alle Texturen fallen nach den Kindern, nie mit einem Dokument
    QSGTexture* m_bilder[5] = {};
    Formen m_formen;
    KastenStil m_stil;
    qreal m_d = 0;
    int m_renderType = -1;
    bool m_software = false;

    void leeren();
    QSGTexture* farbe(QQuickWindow* fenster, const QColor& c);
};

}  // namespace mg::editor::raster
