#pragma once
#include "editor/TextProblems.h"

#include <QColor>
#include <QImage>
#include <QQuickPaintedItem>
#include <QQuickTextDocument>
#include <QTextBlock>

#include <vector>

// Zeigt die ganze Datei als farbige Balken, nicht als Text - bei drei Pixel Zeilenhoehe
// waere Text unlesbar und teuer. Die Farben kommen aus den Bloecken des Faerbers
// (layout()->formats()), ein eigener Zerleger-Lauf waere ein zweiter voller Durchgang.
namespace mg::editor {

class TextMinimap : public QQuickPaintedItem {
    Q_OBJECT

    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    //  Scrollstand und Sichthoehe der `Flickable` daneben, dazu die Gesamthoehe
    //  des Inhalts - daraus entsteht der Sichtfenster-Rahmen.
    Q_PROPERTY(qreal contentY READ contentY WRITE setContentY NOTIFY viewChanged)
    Q_PROPERTY(qreal viewportHeight READ viewportHeight WRITE setViewportHeight NOTIFY viewChanged)
    Q_PROPERTY(qreal contentHeight READ contentHeight WRITE setContentHeight NOTIFY viewChanged)
    //  Abstand des Dokuments vom Anfang des Inhalts (Polsterung der TextArea).
    Q_PROPERTY(qreal topPadding READ topPadding WRITE setTopPadding NOTIFY viewChanged)

    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY styleChanged)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY styleChanged)
    Q_PROPERTY(QColor viewportColor READ viewportColor WRITE setViewportColor NOTIFY styleChanged)
    Q_PROPERTY(QColor borderColor READ borderColor WRITE setBorderColor NOTIFY styleChanged)
    //  Die Fundstellen der Struktur-Pruefung; je betroffener Zeile steht ein
    //  Punkt am rechten Rand der Spalte. Dieselbe Liste wie die Unterstreichung.
    Q_PROPERTY(mg::editor::TextProblems* problems READ problems WRITE setProblems
                                                  NOTIFY problemsItemChanged)
    Q_PROPERTY(QColor problemColor READ problemColor WRITE setProblemColor NOTIFY styleChanged)

public:
    explicit TextMinimap(QQuickItem* parent = nullptr);

    void paint(QPainter* p) override;

    QQuickTextDocument* document() const { return m_quickDoc; }
    void setDocument(QQuickTextDocument* d);

    qreal contentY() const { return m_contentY; }
    void  setContentY(qreal v);
    qreal viewportHeight() const { return m_viewportH; }
    void  setViewportHeight(qreal v);
    qreal contentHeight() const { return m_contentH; }
    void  setContentHeight(qreal v);
    qreal topPadding() const { return m_textOben; }
    void  setTopPadding(qreal v);

    QColor backgroundColor() const { return m_background; }
    void   setBackgroundColor(const QColor& c);
    QColor textColor() const { return m_textColor; }
    void   setTextColor(const QColor& c);
    QColor viewportColor() const { return m_viewportColor; }
    void   setViewportColor(const QColor& c);
    QColor borderColor() const { return m_borderColor; }
    void   setBorderColor(const QColor& c);
    TextProblems* problems() const { return m_problems; }
    void          setProblems(TextProblems* p);
    QColor problemColor() const { return m_problemColor; }
    void   setProblemColor(const QColor& c);

signals:
    void documentChanged();
    void viewChanged();
    void styleChanged();
    void problemsItemChanged();
    //  Der Nutzer hat in der Spalte geklickt oder gezogen. Die Oberflaeche
    //  setzt daraufhin `contentY` der `Flickable` - die Spalte scrollt NICHT
    //  selbst, sie bittet nur darum. So bleibt EINE Stelle fuer den Scrollstand.
    void scrollRequested(qreal contentY);

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;

private:
    void grundUebernehmen();
    QTextDocument* doc() const;
    //  Sichtfenster in der Spalte bei Rollstand `c`: Oberkante und Hoehe auf dem Schirm, dazu wie weit die Spalte selbst
    //  verschoben ist, wenn die Datei nicht hineinpasst.
    struct Lage {
        qreal oben = 0, hoch = 0, versatz = 0;
    };
    Lage lage(qreal c) const;
    //  Inhaltskoordinate -> Spaltenkoordinate (ohne Versatz) und zurueck, ueber die echten Blocklagen.
    qreal spalteBei(qreal inhaltY) const;
    qreal inhaltBei(qreal spalteY) const;
    QTextBlock sichtbarerBlock(int rang) const;
    //  Sichtbare Bloecke, aus dem Zwischenspeicher.
    int   sichtbareAnzahl() const;
    void  ziehen(qreal y);
    void  balkenAlt() { ++m_stand; update(); }
    void  balkenZeichnen(QPainter* p, qreal versatz, qreal hoch);

    QQuickTextDocument* m_quickDoc = nullptr;
    qreal  m_contentY = 0;
    qreal  m_viewportH = 0;
    qreal  m_contentH = 0;
    qreal  m_textOben = 0;
    qreal  m_griff = 0;   // Abstand des Zeigers von der Oberkante des Sichtfensters beim Ziehen
    QColor m_background    = QColor(20, 24, 29);
    QColor m_textColor     = QColor(216, 222, 233);
    QColor m_viewportColor = QColor(255, 255, 255, 28);
    QColor m_borderColor   = QColor(0, 0, 0, 0);
    TextProblems* m_problems = nullptr;
    QColor m_problemColor  = QColor(228, 96, 96);
    //  Anzahl der SICHTBAREN Bloecke (zugeklappte zaehlen nicht mit). Wird nur
    //  neu gezaehlt, wenn sich am Dokument etwas geaendert hat - beim blossen
    //  Scrollen waere ein Durchgang ueber 200 000 Bloecke je Bild zu teuer.
    mutable int  m_sichtbar = 0;
    mutable bool m_zaehlungAlt = true;
    //  Blocknummern der sichtbaren Bloecke, nur solange etwas zugeklappt ist; sonst ist der Rang die Nummer.
    mutable std::vector<int> m_sichtbare;
    //  Balken eines Ausschnitts ab Spaltenzeile `m_streifenOben`; gilt, solange `m_streifenStand == m_stand`.
    QImage  m_streifen;
    qreal   m_streifenOben = 0;
    quint64 m_stand = 1;
    quint64 m_streifenStand = 0;
};

}  // namespace mg::editor
