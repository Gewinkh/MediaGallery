#pragma once

#include <QAbstractTextDocumentLayout>
#include <QBasicTimer>
#include <QElapsedTimer>
#include <QFont>
#include <QPointer>
#include <QTextOption>

#include <atomic>
#include <cstdint>
#include <vector>

namespace mg::editor {

// Blockhoehen in 1/64 px (Qts Festkomma): Summen bleiben exakt, gleich in welcher Reihenfolge addiert.
// Fenwick-Baum fuer Lage und Block an einer Hoehe in O(log n); Einfuegen und Entfernen baut in O(n) neu.
class HoehenSumme {
public:
    int size() const { return int(m_h.size()); }
    void assign(std::vector<int32_t> hoehen);
    int32_t hoehe(int i) const { return m_h[size_t(i)]; }
    void setzen(int i, int32_t h);
    // `alt` Eintraege ab `pos` durch `neu` Eintraege mit Hoehe 0 ersetzen.
    void ersetzen(int pos, int alt, int neu);
    int64_t summeBis(int i) const;  // Bloecke [0, i)
    int64_t gesamt() const { return m_gesamt; }
    // Kleinstes i mit summeBis(i + 1) > y; size(), wenn y >= gesamt().
    int blockBei(int64_t y) const;

private:
    void aufbauen();
    std::vector<int32_t> m_h;
    std::vector<int64_t> m_baum;
    int64_t m_gesamt = 0;
    int m_stufe = 0;
};

// Eigenes Dokumentlayout des Editors: jeder sichtbare Block hat genau eine Hoehe, die Lagen sind ihre Summen. Um die
// Sicht liegen exakt ausgelegte Bloecke, der Rest ist geschaetzt und wird in Schritten exakt. Eine Aenderung legt nur
// ihre Bloecke neu aus. Zeilen bricht es wie Qts `QTextDocumentLayout` fuer schlichten Text (`tst_steppedlayout`).
class SteppedLayout : public QAbstractTextDocumentLayout {
    Q_OBJECT
public:
    explicit SteppedLayout(QTextDocument* doc);
    ~SteppedLayout() override;

    void draw(QPainter* painter, const PaintContext& context) override;
    int hitTest(const QPointF& point, Qt::HitTestAccuracy accuracy) const override;
    int pageCount() const override { return 1; }
    QSizeF documentSize() const override;
    QRectF frameBoundingRect(QTextFrame* frame) const override;
    QRectF blockBoundingRect(const QTextBlock& block) const override;

    bool fertig() const { return m_offen == 0; }
    int ohneFormen() const { return m_ohneFormen; }  // Umbrueche mit Qts behaltener Formung (Test)
    // Breiteste Zeile samt Raendern wie `QTextDocument::idealWidth`, das bei fremdem Layout nur die Textbreite nennt.
    qreal natuerlicheBreite() const;
    void vollenden(const std::atomic<bool>* abbruch = nullptr);
    // Legt bis zum Budget weiter aus; false, sobald alles ausgelegt ist.
    bool schritt(double budgetMs);
    // Sichtbarer Bereich in Dokumentkoordinaten; die Bloecke darin und im Vorlauf werden sofort ausgelegt.
    void setSicht(qreal oben, qreal unten);
    // Die TextEdit misst sich nur selbst nach (`updateSize`), auf die Groessenmeldung des Layouts hoert sie nicht.
    void setAnzeige(QObject* textItem);

signals:
    // Alles unterhalb von `ab` ist um `um` gerueckt; die Ansicht zieht nach, damit die oberste Zeile stehen bleibt.
    void verschoben(qreal ab, qreal um);
    // Formate, Sichtbarkeit oder Inhalt eines Bereichs neu; Breite, Schrift und Umbruch allein melden es nicht.
    void formatsChanged();

protected:
    void documentChanged(int from, int oldLength, int length) override;
    bool event(QEvent* e) override;
    void timerEvent(QTimerEvent* e) override;

private:
    // Was die Zeilen eines Blocks bestimmt; aendert sich etwas davon, gilt kein ausgelegter Block mehr.
    struct Vorgabe {
        bool ohneBreite = true;  // textWidth < 0: Qt bricht dann nur an Zeilentrennern
        int32_t breite = 0;      // textWidth, auf 1/64 abgeschnitten wie Qt
        int32_t rand = 0;        // Dokumentrand, auf ganze Pixel gerundet wie Qt
        QFont schrift;
        QTextOption option;
        bool gleichBisAufBreite(const Vorgabe& o) const;
    };
    struct Eintrag {
        int32_t natur = 0;      // breiteste Zeile in 1/64 px, gilt mit `Geometrie`
        float textBreite = -1;  // Schaetzbreite des Texts in px; < 0 = neu zu messen
        uint8_t art = 0;
    };
    enum : uint8_t {
        Genau = 1,      // Zeilen gelten fuer die aktuelle Vorgabe
        Geometrie = 2,  // Hoehe und `natur` stimmen, auch ohne Zeilen
        Sichtbar = 4,
        Belegt = 8,     // das QTextLayout traegt Zeilen von hier
        Puffer = 16,    // mit Glyphen-Puffer ausgelegt (nur im Fenster)
        Abgeben = 32,   // Puffer ausserhalb des Fensters: die Schritte legen ohne Puffer neu aus
        Geformt = 64,   // Qts Formung liegt noch im QTextLayout; ueberlebt nur eine reine Breitenaenderung
    };

    Vorgabe vorgabeJetzt() const;
    int32_t zeilenBreite() const { return m_vorgabe.ohneBreite ? 0 : m_vorgabe.breite - 2 * m_vorgabe.rand; }
    void setzeArt(int k, uint8_t art);
    void setzeNatur(int k, int32_t natur);
    void zaehlen(uint8_t art, int richtung);
    int32_t maxNatur() const;
    int32_t auslegen(const QTextBlock& b, int k, bool puffer);
    //  Was eine Schaetzung je Block braucht, einmal je Vorgabe bestimmt: die Breitenschritte laufen ueber alle Bloecke.
    struct Schaetzung {
        qreal breite;
        int32_t zeilenHoehe;
        bool umbruch;
        int32_t operator()(float textBreite) const;
    };
    Schaetzung schaetzung() const;
    int32_t schaetzen(const QTextBlock& b, int k);
    void sichern(const QTextBlock& b, int k, bool puffer, bool auffangen);
    int64_t auffangen(int k, int64_t delta);
    int64_t auffangenUnten(int k, int64_t delta, int anker);
    void abrufen(const QTextBlock& b, int k);
    int ankerBlock() const;
    bool imFensterbereich(int k) const;
    bool pufferFuer(int k) const;
    void hoeheSetzen(int k, int32_t h);
    void verfolgen(int a, int b);
    int abschnitt(int k) const;
    void laeufeMelden(std::vector<std::pair<int64_t, int64_t>>* ziel);
    void fensterSichern(int anker);
    void fensterAbgeben(int w0, int w1);
    void vorlaufNachholen();
    void verschiebungenMelden(const std::vector<std::pair<int64_t, int64_t>>& meldungen);
    void sichtNachholen();

    int inhaltGeaendert(int from, int length, bool auslegenErlaubt);
    int bereichGeaendert(int from, int length);
    int vorgabeGeaendert(const Vorgabe& neu);
    void allesNeu();
    void bereichAuslegen(int von, int bis);
    void alleAuslegen(const std::atomic<bool>* abbruch);

    qreal yVon(int k) const { return (m_vorgabe.rand + m_hoehen.summeBis(k)) / 64.0; }
    QRectF schaetzRechteck(int k) const;
    void taktStarten();
    void melden();
    void nachreichen();
    void abschliessen(int anker, int64_t ankerY, int erster, bool immerMelden, int bis = -1);

    QTextDocument* m_doc;
    Vorgabe m_vorgabe;
    HoehenSumme m_hoehen;
    std::vector<Eintrag> m_e;
    int m_offen = 0;       // sichtbare Bloecke ohne `Genau`
    int m_ohneFormen = 0;
    int m_ungeom = 0;      // sichtbare Bloecke ohne `Geometrie`
    int m_abgeben = 0;
    int m_suchAb = 0;      // vor diesem Block ist alles `Genau`
    struct Lauf {
        int von, bis;
        int64_t um;
    };
    bool m_verfolgen = false;     // Hoehenaenderungen des laufenden Ablaufs werden als Laeufe gemeldet
    int m_verfolgA = -1, m_verfolgB = -1;  // Anker des Ablaufs: Laeufe reichen nie ueber sie
    int m_obenVorher = -1;
    std::vector<Lauf> m_laeufe;
    mutable int32_t m_maxNatur = 0;
    mutable bool m_maxNaturAlt = false;
    int32_t m_zeilenHoehe = 18 * 64;  // fuer Schaetzungen
    int m_halteAnker = -1;  // von der letzten Vorgabe-Aenderung gehaltener Block, bis sich Sicht oder Text bewegen
    int m_w0 = -1, m_w1 = -1;         // mit Puffer ausgelegte Bloecke um die Sicht
    bool m_vorlaufOffen = false;      // im Zug nur die Sicht ausgelegt
    qreal m_sichtOben = 0, m_sichtUnten = -1;
    bool m_inArbeit = false;
    bool m_meldet = false;      // `verschoben` laeuft: die Ansicht rueckt, ihre neue Sicht kommt mitten hinein
    bool m_sichtOffen = false;  // dabei gemeldete Sicht, nach den Meldungen ausgelegt
    int m_bereichBis = -1;  // letzter Block der laufenden Aenderung
    bool m_inhaltKommt = false;  // `contentsChange` kam: der folgende `documentChanged` ist eine Textaenderung
    std::vector<std::pair<int64_t, int64_t>> m_offenMeldungen;  // aus Abfragen, nachgereicht
    bool m_nachreichenGeplant = false;
    QBasicTimer m_takt;
    QElapsedTimer m_letzteBreite;
    QSizeF m_gemeldet;
    QPointer<QObject> m_anzeige;
};

}  // namespace mg::editor
