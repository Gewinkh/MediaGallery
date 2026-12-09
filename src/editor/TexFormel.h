#pragma once
#include <QColor>
#include <QFont>
#include <QList>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringView>
#include <memory>

class QPainter;

// TexFormel - eine Teilmenge der TeX-Mathematik zerlegen, nach TeXs Regeln setzen und malen; ohne JavaScript und ohne
// Fremdbibliothek. Laeuft im Arbeitsfaden (setzen) und im Zeichenfaden bzw. beim PDF (malen).
namespace mg::editor::tex {

// Ein Malbefehl in Formelkoordinaten: Grundlinie y = 0, y waechst nach unten.
struct Stueck {
    enum Art : quint8 { Text, Flaeche, Strich, Fuellung };
    Art art = Text;
    quint8 schrift = 0;     // Text: Index in Formel::schriften
    QPointF pos;            // Text: Grundlinie links
    QString text;
    QRectF flaeche;
    QPainterPath pfad;      // Strich mit `breite` oder Fuellung
    qreal breite = 0;
};

struct Formel {
    qreal breite = 0;
    qreal oben = 0;         // ueber der Grundlinie
    qreal unten = 0;        // unter der Grundlinie
    QList<QFont> schriften;
    QList<Stueck> stuecke;
    bool fehler = false;    // unbekannter Befehl, offene Klammer, Grenze erreicht; gesetzt wird trotzdem
};

inline constexpr int kMaxQuelle = 8000;

// Schriftmasse ueber alle Formeln eines Dokuments: jedes Zeichen wird je Schrift nur einmal vermessen. Ein Faden.
class Vorrat {
public:
    Vorrat();
    ~Vorrat();
    Vorrat(const Vorrat&) = delete;
    Vorrat& operator=(const Vorrat&) = delete;
    struct Daten;
    Daten& daten() { return *m_d; }

private:
    std::unique_ptr<Daten> m_d;
};

// `anzeige` = abgesetzt: grosse Operatoren, Grenzen ueber/unter dem Operator, Brueche in voller Groesse.
// `basis` gibt die Pixelgroesse und die Schrift fuer `\text`.
Formel setze(QStringView quelle, const QFont& basis, bool anzeige, Vorrat* vorrat = nullptr);
void male(QPainter& p, const Formel& f, QPointF grundlinie, const QColor& farbe);
// Mathe-Schrift der Plattform (STIX Two Math, Cambria Math, Noto Sans Math, ...); leer, wenn keine da ist.
QString matheFamilie();

}  // namespace mg::editor::tex
