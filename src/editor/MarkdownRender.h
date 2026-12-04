#pragma once
#include "editor/MarkdownParser.h"
#include "editor/SyntaxPalette.h"

#include <QFont>
#include <QRectF>
#include <QSet>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFormat>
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
};

inline constexpr int kAnchorProperty = QTextFormat::UserProperty + 1;   // Anker einer Ueberschrift am Block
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

class RenderedDocument : public QTextDocument {
public:
    QList<CodeBox> codeBoxes;     // von oben nach unten
    QList<QTextTable*> tables;    // von oben nach unten, ohne die Karte der Kopfdaten
    QColor tableLine;
    QColor text;                  // Grundfarbe: Text ohne eigenen Farbbereich
    QTextFrame* metaFrame = nullptr;
    // (Position im Dokument, Quellzeile), beide aufsteigend: haelt beim Wechsel zum Rohtext dieselbe Stelle.
    QList<QPair<int, int>> sourceLines;
};
// Quellzeile des Blocks an `position` und umgekehrt der Anfang des Blocks einer Quellzeile; -1 ohne Eintrag.
int sourceLineAt(const RenderedDocument& doc, int position);
int positionOfSourceLine(const RenderedDocument& doc, int line);

// Linien einer Tabelle in Dokumentkoordinaten, je `kTableLine` breit: waagrecht ab `rows`, senkrecht ab `cols`, aufsteigend.
inline constexpr qreal kTableLine = 1;
struct TableGrid {
    QList<qreal> rows;
    QList<qreal> cols;
};
TableGrid tableGrid(const RenderedDocument& doc, QTextTable* table);
QList<qreal> gridCols(const QList<qreal>& links, const QList<qreal>& inhalt, qreal pad);
// Die Linienrechtecke aller Tabellen, die [von, bis) beruehren; `grids` von oben nach unten.
void gridLines(const QList<TableGrid>& grids, qreal von, qreal bis, QList<QRectF>& out);

RenderedDocument* buildDocument(const Document& doc, const RenderStyle& style,
                                const std::atomic<bool>* abort = nullptr);

// Was die TextEdit beim Einhaengen setzt: weicht die Option ab, wirft Qt das ganze Layout weg und legt im GUI-Faden neu aus.
struct LayoutVorgabe {
    qreal width = 0;
    QTextOption option;
    Qt::LayoutDirection ohneRichtung = Qt::LeftToRight;   // Eingaberichtung, gilt fuer Text ohne starkes Zeichen
};
// Legt im Arbeitsfaden aus: das Formen ist der teuerste Schritt, und die TextEdit fragt beim Einhaengen nach der Groesse.
void layoutDocument(QTextDocument& doc, const LayoutVorgabe& vorgabe, const std::atomic<bool>* abort);
void layoutAbschliessen(QTextDocument& doc, const std::atomic<bool>* abort);
Qt::LayoutDirection inhaltsRichtung(const QTextDocument& doc, Qt::LayoutDirection ohneRichtung);

QRectF codeBoxRect(const RenderedDocument& doc, const CodeBox& box);
QString codeBoxText(const CodeBox& box);
// Breitenvorschau: Blocklayout kopiert, `dw` breiter umbrochen wie Qt; nullptr = starr (Tabelle ausser `zelle`, Bild).
std::unique_ptr<QTextLayout> vorschauLayout(const QTextBlock& b, bool zelle = false);
qreal vorschauBrechen(QTextLayout& tl, const QTextBlock& b, qreal dw);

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
