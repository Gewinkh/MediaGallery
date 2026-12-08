#pragma once
#include <QColor>
#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringView>
#include <optional>
#include <vector>

class QPainter;

// Mermaid-Flussdiagramme (`flowchart`/`graph`): eigener Zerleger, Lagen-Auslegung und Zeichnung, ohne JavaScript.
// Zerlegen und Auslegen laufen im Arbeitsfaden; gezeichnet wird erst in der Groesse, in der es zu sehen ist.
namespace mg::editor::mmd {

enum class Richtung : quint8 { TB, BT, LR, RL };
enum class Form : quint8 {
    Rechteck, Rund, Stadion, Unterprogramm, Zylinder, Kreis, Raute, Sechseck, Fahne,
    SchiefRechts, SchiefLinks, Trapez, TrapezKopf
};
enum class Strich : quint8 { Voll, Punkte, Dick, Unsichtbar };
enum class Spitze : quint8 { Keine, Pfeil, Kreuz, Kreis };

struct Knoten {
    QString id;
    QString text;
    QRectF rect;
    int gruppe = -1;   // innerste Untergruppe, -1 auf oberster Ebene
    Form form = Form::Rechteck;
};
struct Gruppe {
    QString id;
    QString titel;
    QRectF rect;
    int eltern = -1;
};
// Enden: Knoten ab 0, Gruppe g als -(g + 1).
struct Kante {
    int von = 0, nach = 0;
    QString text;
    std::vector<QPointF> weg;   // von `von` nach `nach`; leer: nicht gezeichnet
    QPointF textMitte;
    quint8 laenge = 1;          // Mindestabstand in Lagen (`--->` = 2)
    Strich strich = Strich::Voll;
    Spitze anfang = Spitze::Keine, ende = Spitze::Pfeil;
};
struct Diagramm {
    std::vector<Knoten> knoten;
    std::vector<Gruppe> gruppen;
    std::vector<Kante> kanten;
    QSizeF groesse;
    Richtung richtung = Richtung::TB;
};

inline constexpr int kMaxKnoten = 2000;
inline constexpr int kMaxKanten = 4000;

// nullopt: kein Flussdiagramm, Syntaxfehler oder ueber den Grenzen - die Ansicht zeigt dann den Quelltext.
std::optional<Diagramm> zerlege(QStringView quelle);
void auslegen(Diagramm& d, const QFont& schrift);

struct Farben {
    QColor text, linie, flaeche, rahmen, gruppe, gruppenRahmen, grund;
    QColor leise, akzent;   // Beschriftungen und Gruppentitel; Rahmen der Entscheidungen
};
// geschwungen: S-Kurven, gerade nur bei Ausrichtung; sonst rechtwinklige Knicke.
void male(QPainter& p, const Diagramm& d, const QFont& schrift, const Farben& f, bool geschwungen = false);

}  // namespace mg::editor::mmd
