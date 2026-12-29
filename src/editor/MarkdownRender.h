#pragma once
#include "editor/MarkdownParser.h"
#include "editor/MermaidDiagramm.h"
#include "editor/TexFormel.h"
#include "editor/SyntaxPalette.h"

#include <QFont>
#include <QHash>
#include <QPainter>
#include <QRectF>
#include <QSet>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFormat>
#include <QTextBoundaryFinder>
#include <QTextOption>
#include <atomic>
#include <memory>
#include <optional>

class QTextDocument;
class QTextTable;
class QTextLayout;

// MarkdownRender - baut aus dem zerlegten Markdown ein QTextDocument; laeuft im Arbeitsfaden, ausgelegt wird spaeter.
namespace mg::editor::md {

struct RenderStyle {
    QFont body;                  // Fliesstext; die Pixelgroesse ist die Grundgroesse aller Abstaende
    QFont mono;
    SyntaxPalette palette;
    QString baseDir;             // Ordner der Datei: Bilder und relative Verweise
    QSet<int> flipped;           // Details, die gegen ihre Vorgabe auf- bzw. zugeklappt sind
    QString showLabel;           // Zusatz hinter einer zugeklappten Summary
    QString hideLabel;
    int maxImageWidth = 1600;    // groessere Bilder werden beim Laden verkleinert
    qint64 imageBudget = 64LL * 1024 * 1024;   // dekodierte Bytes je Dokument, danach nur Alternativtext
    //  Aus: die Ansicht zeichnet Text und Tabellenlinien selbst, Farben stehen dann auch in den Zeilenformaten. Das PDF
    //  behaelt Qts Linien, weil Qt dort Tabellen umbricht und den Kopf wiederholt.
    bool qtTableLines = true;
    //  Toenungen als `kHintergrund` unter der Markierung; Qts lagen darueber. Das PDF behaelt Qts.
    bool eigeneToenung = false;
    bool fullTables = false;    // volles Gitter mit Kopfflaeche; sonst schlank: nur waagrechte Linien, Kopf in Kapitaelchen
    bool diagramsCurved = false;
};

inline constexpr int kAnchorProperty = QTextFormat::UserProperty + 1;   // Anker einer Ueberschrift am Block
inline constexpr int kHintergrund = QTextFormat::UserProperty + 2;      // Toenung (QRgb) eines Farbbereichs der Zeile
// Hoehe der Kopfleiste ueber einem Code-Block; den Kasten selbst zeichnet die Oberflaeche.
inline constexpr int kCodeHeader = 28;
inline constexpr QLatin1StringView kDetailsScheme("mg-details:");

// Bloecke im Fluss, kein Rahmen: Qt weitet eine Markierung an Rahmengrenzen auf den ganzen Rahmen.
struct CodeBox {
    QTextBlock first;
    QTextBlock last;
    qreal padding = 0;
    QString language;
};

// Zitatkasten fuer den Balken am linken Rand; `callout` (`> [!typ]`) in der Akzentfarbe.
struct QuoteFrame {
    QTextFrame* frame;
    bool callout;
};
inline constexpr qreal kQuoteBar = 3;
struct QuoteBar {
    qreal x, top, bottom;
    bool callout;
};

// Eintrag des Inhaltsverzeichnisses: Ebene 1-6 im Fluss, nicht in Listen oder Zitaten.
struct Ueberschrift {
    int level;
    int position;   // erstes Zeichen des Blocks
    QString text;
};

// Mermaid-Block als Bild-Platzhalter: Qt legt nur die Groesse aus, gemalt wird aus `diagramm`.
struct DiagrammBild {
    QTextBlock block;
    mmd::Diagramm diagramm;
    QFont schrift;
    size_t schluessel = 0;   // Quelle, Schrift, Farben und Linienart: gleicher Schluessel, gleiches Bild
};
inline constexpr QLatin1StringView kDiagrammSchema("mg-mmd:");

// Formel als Bild-Platzhalter wie ein Diagramm; im Fliesstext so aufgefuellt, dass Qts Mitte-Ausrichtung genau
// `oben` ueber der Grundlinie reserviert.
struct FormelBild {
    int position = -1;
    tex::Formel formel;
    QSizeF groesse;
    qreal oben = 0;
    qreal grundlinie = 0;     // Bildoberkante -> Grundlinie der Formel
    QColor farbe;
};
inline constexpr QLatin1StringView kFormelSchema("mg-tex:");

class RenderedDocument : public QTextDocument {
public:
    QList<Ueberschrift> headings; // von oben nach unten
    QString title;                // einziges H1, steht ueber dem Verzeichnis; sonst leer
    QList<CodeBox> codeBoxes;     // von oben nach unten
    QList<QTextTable*> tables;    // von oben nach unten, ohne die Karte der Kopfdaten
    QList<QuoteFrame> quotes;     // nach Anfang, aeussere vor inneren
    QList<DiagrammBild> diagramme;
    QList<FormelBild> formeln;
    mmd::Farben diagrammFarben;
    bool diagrammeGeschwungen = false;
    QColor tableLine;
    bool fullTables = false;
    QColor tableHead;             // schlank die Linie unter dem Kopf, voll die durchscheinende Kopfflaeche
    QColor quoteLine, accent;
    QColor text;                  // Grundfarbe: Text ohne eigenen Farbbereich
    QColor background;            // Haken im erledigten Aufgaben-Kaestchen
    // (Position im Dokument, Quellzeile), beide aufsteigend: haelt beim Wechsel zum Rohtext dieselbe Stelle.
    QList<QPair<int, int>> sourceLines;
};
// Quellzeile des Blocks an `position` und umgekehrt der Anfang des Blocks einer Quellzeile; -1 ohne Eintrag.
int sourceLineAt(const RenderedDocument& doc, int position);
//  Ab zwei Eintraegen lohnt die Spalte; die Ansicht und der Arbeitsfaden entscheiden danach dieselbe Breite.
inline bool hatVerzeichnis(const RenderedDocument& doc) { return doc.headings.size() >= 2; }
int positionOfSourceLine(const RenderedDocument& doc, int line);

// Aufgaben-Kaestchen `- [ ]`/`- [x]` vor der ersten Zeile eines Listenblocks, fuer Ansicht und PDF gleich: Lage zur
// Blocklage `pos` und Zeichnung in `r` (offen: Rahmen in `rand`; erledigt: Flaeche `akzent`, Haken in `grund`).
QRectF kaestchenLage(const QTextBlock& b, const QTextLayout* tl, QPointF pos);
void maleKaestchen(QPainter& p, const QRectF& r, bool erledigt, const QColor& rand, const QColor& akzent,
                   const QColor& grund);

// Linien einer Tabelle in Dokumentkoordinaten, je `kTableLine` breit: waagrecht ab `rows`, senkrecht ab `cols`, aufsteigend.
inline constexpr qreal kTableLine = 1;
struct TableGrid {
    QList<qreal> rows;
    QList<qreal> cols;
    bool slim = false;
};
TableGrid tableGrid(const RenderedDocument& doc, QTextTable* table);
QList<qreal> gridCols(const QList<qreal>& links, const QList<qreal>& inhalt, qreal pad);
// Die ungerundeten Linienrechtecke aller Tabellen, die [von, bis) beruehren; `grids` von oben nach unten. In `kopf` (Farbe
// `tableHead`) schlank die Linie unter dem Kopf, voll die Kopfflaeche; ohne `kopf` faellt beides weg bzw. in `out`.
void gridLines(const QList<TableGrid>& grids, qreal von, qreal bis, QList<QRectF>& out, QList<QRectF>* kopf = nullptr);

const FormelBild* formelZu(const RenderedDocument& doc, const QString& name);
QRectF formelLage(const RenderedDocument& doc, const FormelBild& f);
void maleFormel(QPainter& p, const FormelBild& f, const QRectF& ziel);
// `massstab` = Geraetepixel je Dokumentpixel.
QImage formelBild(const FormelBild& f, qreal massstab);

const DiagrammBild* diagrammZu(const RenderedDocument& doc, const QString& name);
QRectF diagrammLage(const RenderedDocument& doc, const DiagrammBild& d);
// Gezoomt so breit wie das Fenster (`raum`), mittig um die Zeile; in Listen, Zitaten und Hinweisen nur wie deren Zeile.
QRectF diagrammKasten(const DiagrammBild& d, const QRectF& zeile, qreal zeilenBreite, qreal zoom, qreal raum);
// Zoom relativ zum Grundmassstab, Mitte in Diagrammeinheiten (negativ: oben links); `stand` loest das Neumalen aus.
inline constexpr qreal kDiagrammGezoomt = 1.001;
struct DiagrammSicht {
    qreal zoom = 1;
    QPointF mitte{-1, -1};
    int stand = 0;
    //  Zeile zu Kasten: begrenzt wird an der Zeile, sonst spraenge der Punkt unter dem Zeiger beim Verbreitern.
    qreal anteil = 1;
};
inline constexpr int kDiagrammGrund = QTextFormat::UserProperty + 3;
qreal diagrammGrund(const QTextImageFormat& f, qreal kastenBreite);
void maleDiagramm(QPainter& p, const RenderedDocument& doc, const DiagrammBild& d, const QRectF& ziel,
                  const DiagrammSicht* sicht = nullptr, qreal grund = 1);
//  Ohne Dokument, fuer den Maler-Faden der Ansicht.
void maleDiagramm(QPainter& p, const mmd::Farben& farben, bool geschwungen, const DiagrammBild& d, const QRectF& ziel,
                  const DiagrammSicht* sicht, qreal grund);
// Zoom von "alles passt" bis "drei Knoten fuellen die Breite"; liefert den Massstab Diagramm -> Kasten.
qreal diagrammBegrenzen(const DiagrammBild& d, QSizeF kasten, qreal grund, DiagrammSicht& s);
bool diagrammUeberstehend(const DiagrammBild& d, QSizeF kasten, qreal grund, const DiagrammSicht& s);
inline constexpr qreal kMaxDiagrammHoehe = 640;
qreal diagrammHoehe(const DiagrammBild& d, qreal grund, qreal zoom);
// Vor dem Auslegen (Qt kuerzte nur die Breite); die Ansicht (ohne `hoehe`) schrumpft nur bis `kMinDiagramm`.
inline constexpr qreal kMinDiagramm = 0.75;
struct DiagrammMass {
    qreal breite = 0, hoehe = 0, grund = 0;
};
DiagrammMass diagrammMass(const RenderedDocument& doc, const DiagrammBild& d, qreal breite, qreal hoehe, qreal zoom);
void diagrammeEinpassen(RenderedDocument& doc, qreal breite, qreal hoehe = 0, const QHash<int, qreal>* zoom = nullptr,
                        int nur = -1);

RenderedDocument* buildDocument(const Document& doc, const RenderStyle& style,
                                const std::atomic<bool>* abort = nullptr);

// Was die TextEdit beim Einhaengen setzt: weicht die Option ab, wirft Qt das ganze Layout weg und legt im GUI-Faden neu aus.
struct LayoutVorgabe {
    qreal width = 0;
    QHash<int, qreal> diagrammZoom;
    QTextOption option;
    Qt::LayoutDirection ohneRichtung = Qt::LeftToRight;   // Eingaberichtung, gilt fuer Text ohne starkes Zeichen
};
// Legt im Arbeitsfaden aus: das Formen ist der teuerste Schritt, und die TextEdit fragt beim Einhaengen nach der Groesse.
void layoutDocument(QTextDocument& doc, const LayoutVorgabe& vorgabe, const std::atomic<bool>* abort);
void layoutAbschliessen(QTextDocument& doc, const std::atomic<bool>* abort);
QList<std::pair<QFont, QString>> rueckfallZeichen(const QTextDocument& doc);
bool rueckfallWaermen(QList<std::pair<QFont, QString>>& vorrat, int ms);
Qt::LayoutDirection inhaltsRichtung(const QTextDocument& doc, Qt::LayoutDirection ohneRichtung);

QRectF codeBoxRect(const RenderedDocument& doc, const CodeBox& box);
QString codeBoxText(const CodeBox& box);
// Breitenvorschau: Blocklayout kopiert, `dw` breiter umbrochen wie Qt; nullptr = starr (Tabelle ausser `zelle`, Bild).
std::unique_ptr<QTextLayout> vorschauLayout(const QTextBlock& b, bool zelle = false);
qreal vorschauBrechen(QTextLayout& tl, const QTextBlock& b, qreal dw);
std::pair<qreal, qreal> vorschauSpanne(const QTextLayout& tl, const QTextBlock& b, qreal dw,
                                       std::optional<QTextBoundaryFinder>& grenzen);

// Spalten einer Tabelle wie Qts Tabellenlayout, in 1/64 px wie Qts Festkomma; leer = starr (Rechnung trifft Qt nicht).
struct TabellenSpalten {
    QList<int> minB, maxB;       // samt Innenabstand; maxB < 0 = ohne natuerliche Breite
    int innen = 0;
    int abzug = 0;               // von der Textbreite bis zur verteilbaren Breite
    QList<qreal> links, inhalt;  // je Spalte im ausgelegten Dokument
};
std::optional<TabellenSpalten> tabellenSpalten(const QTextTable* t);
QList<qreal> spaltenInhalt(const TabellenSpalten& s, qreal textBreite);

// Von Zeilenfenster [a,b) nach [c,d), a <= b und c <= d: bleibende Zeilen behalten ihre QML-Elemente.
struct FensterWechsel {
    bool springe;     // nichts bleibt: das Fenster beginnt leer an c
    int vorneWeg;
    int hintenWeg;
    int vorneNeu;
    int hintenNeu;
};
constexpr FensterWechsel fensterWechsel(int a, int b, int c, int d) {
    if (b <= c || d <= a) return {true, 0, b - a, 0, d - c};
    return {false, c > a ? c - a : 0, b > d ? b - d : 0, a > c ? a - c : 0, d > b ? d - b : 0};
}

// Sprache eines Code-Zauns (`c`, `asm`, `sh`, `make` …) als Bezeichner der LanguageTable; leer = ungefaerbt.
QString languageForFence(const QString& info);

}  // namespace mg::editor::md
