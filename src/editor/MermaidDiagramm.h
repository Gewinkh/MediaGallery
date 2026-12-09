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

// Mermaid-Fluss-, Sequenz-, Zustands-, Git- und Mindmap-Diagramme: eigener Zerleger, Auslegung und Zeichnung, ohne JavaScript.
// Zerlegen und Auslegen laufen im Arbeitsfaden; gezeichnet wird erst in der Groesse, in der es zu sehen ist.
namespace mg::editor::mmd {

enum class Gattung : quint8 { Fluss, Sequenz, Git, Mindmap };
enum class Richtung : quint8 { TB, BT, LR, RL };
enum class Form : quint8 {
    Rechteck, Rund, Stadion, Unterprogramm, Zylinder, Kreis, Raute, Sechseck, Fahne,
    SchiefRechts, SchiefLinks, Trapez, TrapezKopf, Figur,
    Start, Ende, Gabel, Wahl, Notiz,  // Zustandsdiagramm: `[*]`, `<<fork>>`/`<<join>>`, `<<choice>>`, `note`
    Schlicht, Wolke, Knall            // Mindmap: Text mit Unterstrich, `)wolke(`, `))knall((`
};
enum class Strich : quint8 { Voll, Punkte, Dick, Unsichtbar };
enum class Spitze : quint8 { Keine, Pfeil, Kreuz, Kreis, Offen };

struct Knoten {
    QString id;
    QString text;
    QRectF rect;
    int gruppe = -1;   // innerste Untergruppe, -1 auf oberster Ebene; Mindmap: Hauptast fuer die Farbe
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
// Sequenzdiagramm: die Teilnehmer sind `Diagramm::knoten` (rect = Kasten oben), alles andere liegt in Zeilen.
struct Nachricht {
    int von = 0, nach = 0;
    QString text;
    QRectF textRect;
    qreal x1 = 0, x2 = 0, y = 0;   // an sich selbst: Schleife rechts von x1, zurueck bei x2 auf y + kSchleife
    int nummer = 0;                // 0: ohne `autonumber`
    Strich strich = Strich::Voll;
    Spitze anfang = Spitze::Keine, ende = Spitze::Pfeil;
};
struct Notiz {
    QString text;
    QRectF rect;
    int a = 0, b = 0;   // Teilnehmer; b != a nur bei `over A,B`
    enum Lage : quint8 { Links, Rechts, Ueber } lage = Ueber;
};
struct Rahmen {
    QString art, titel;   // art leer: `rect`, nur getoent
    QRectF rect;
    std::vector<std::pair<qreal, QString>> teile;   // `else`/`and`/`option`: Trennlinie y und Titel
};
struct Aktivierung {
    int teilnehmer = 0;
    QRectF rect;
};
struct Schritt {
    enum Typ : quint8 { Senden, Vermerk, Auf, Teil, Zu, Aktiv, Inaktiv } typ = Senden;
    int a = 0, b = 0;   // Index in den Listen der Sequenz bzw. Teilnehmer; Teil: Rahmen a, Teil b
};
struct Sequenz {
    std::vector<Nachricht> nachrichten;
    std::vector<Notiz> notizen;
    std::vector<Rahmen> rahmen;        // in Oeffnungsreihenfolge: aeussere vor inneren
    std::vector<Aktivierung> aktivierungen;
    std::vector<Schritt> schritte;     // Quellreihenfolge fuer die Auslegung
    QString titel;
    qreal kopf = 0, fuss = 0;          // Lebenslinien von kopf bis fuss; unten die Teilnehmer noch einmal
};
inline constexpr qreal kSchleife = 22;

// Git-Graph: die Zweige sind `Diagramm::knoten` (rect = Namensschild am Anfang der Bahn, Reihenfolge = Bahn).
struct Commit {
    QString id, tag;    // id leer: erzeugt, ohne Beschriftung
    QPointF pos;
    QRectF idRect, tagRect;
    int zweig = 0;
    enum Art : quint8 { Normal, Umkehr, Hervor, Zusammen, Pick } art = Normal;
};
struct GitLinie {
    int von = 0, nach = 0;   // Commits
    bool zweiter = false;    // zweiter Elternteil (`merge`, `cherry-pick`): biegt am Ziel ab, sonst an der Quelle
    bool pick = false;       // `cherry-pick`: gepunktet von der Quelle
};
struct Git {
    std::vector<Commit> commits;
    std::vector<GitLinie> linien;
    qreal bahnEnde = 0;   // Bahnen laufen vom Schild bis hier (Flussachse)
};

struct Diagramm {
    Gattung gattung = Gattung::Fluss;
    std::vector<Knoten> knoten;
    std::vector<Gruppe> gruppen;
    std::vector<Kante> kanten;
    Sequenz seq;
    Git git;
    QSizeF groesse;
    Richtung richtung = Richtung::TB;
};

inline constexpr int kMaxKnoten = 2000;
inline constexpr int kMaxKanten = 4000;

// nullopt: keine unterstuetzte Art, Syntaxfehler oder ueber den Grenzen - die Ansicht zeigt dann den Quelltext.
std::optional<Diagramm> zerlege(QStringView quelle);
void auslegen(Diagramm& d, const QFont& schrift);

struct Farben {
    QColor text, linie, flaeche, rahmen, gruppe, gruppenRahmen, grund;
    QColor leise, akzent;   // Beschriftungen und Gruppentitel; Rahmen der Entscheidungen
};
// geschwungen: S-Kurven, gerade nur bei Ausrichtung; sonst rechtwinklige Knicke.
void male(QPainter& p, const Diagramm& d, const QFont& schrift, const Farben& f, bool geschwungen = false);

}  // namespace mg::editor::mmd
