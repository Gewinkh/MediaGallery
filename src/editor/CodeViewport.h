#pragma once

#include <QColor>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QTimer>

#include <atomic>

class QTextDocument;

namespace mg::editor {

// Zeichnet den Editortext im Software-Backend selbst: jeder Block nahe der Sicht wird einmal in ein Bild gerastert und
// danach nur kopiert. Qts TextEdit baute bei jedem Rollschritt alle sichtbaren Textknoten neu; es legt hier nur aus.
class CodeViewport : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QQuickItem* textItem READ textItem WRITE setTextItem NOTIFY textItemChanged)
    Q_PROPERTY(qreal viewTop READ viewTop WRITE setViewTop NOTIFY viewportChanged)
    Q_PROPERTY(qreal viewHeight READ viewHeight WRITE setViewHeight NOTIFY viewportChanged)
    Q_PROPERTY(qreal viewLeft READ viewLeft WRITE setViewLeft NOTIFY viewportChanged)
    Q_PROPERTY(qreal viewWidth READ viewWidth WRITE setViewWidth NOTIFY viewportChanged)
    //  Die Farbe unter dem Text; nur darauf ist das Bild pixelgleich mit Qts eigener Zeichnung.
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY backgroundColorChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)

public:
    explicit CodeViewport(QQuickItem* parent = nullptr);
    ~CodeViewport() override;

    QQuickItem* textItem() const { return m_text; }
    void setTextItem(QQuickItem* t);
    qreal viewTop() const { return m_top; }
    void  setViewTop(qreal v);
    qreal viewHeight() const { return m_height; }
    void  setViewHeight(qreal v);
    qreal viewLeft() const { return m_left; }
    void  setViewLeft(qreal v);
    qreal viewWidth() const { return m_width; }
    void  setViewWidth(qreal v);
    QColor backgroundColor() const { return m_grund; }
    void setBackgroundColor(const QColor& c);
    bool active() const { return m_aktiv; }

    //  Fuer Pruefstaende: gerasterte Bloecke seit dem Start, Bytes der lebenden Bilder, davon im Zug roh gerastert.
    Q_INVOKABLE QVariantMap stats() const;

signals:
    void textItemChanged();
    void viewportChanged();
    void activeChanged();
    void backgroundColorChanged();
    //  Die Sichtbreite hat sich seit dem letzten Bild geaendert; kommt einmal je Bild vor dem Abgleich.
    void breiteFaellig();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    void updatePolish() override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;

private slots:
    void readText();
    void readCursor();
    void neuerStand();

private:
    QPointer<QQuickItem> m_text;
    QMetaObject::Connection m_sichtConn;
    QPointer<QTextDocument> m_doc;
    QList<QMetaObject::Connection> m_conns;
    bool m_aktiv = false;
    qreal m_top = 0, m_height = 0, m_left = 0, m_width = 0;
    qreal m_von = 0, m_bis = -1;        // senkrechter Bereich mit Vorlauf, in eigenen Koordinaten
    qreal m_hVon = 0, m_hBis = 0;       // waagrecht, nur fuer Zeilen breiter als der Bereich
    int m_stand = 0;                    // erhoeht, wenn kein gebautes Bild mehr taugt: Farben, Schrift
    bool m_schmutz = true;              // Dokument oder Breite geaendert: Kennungen der Bilder pruefen
    int m_erster = 0;                   // erster Block im Bereich beim letzten Zeichnen
    int m_selVon = 0, m_selBis = 0;
    QColor m_textFarbe, m_selFarbe, m_selTextFarbe;
    QColor m_grund = Qt::black;
    QRectF m_cursorRect;
    bool m_cursorSichtbar = false;
    bool m_cursorAn = true;
    bool m_eigenerCursor = true;        // ein cursorDelegate zeichnet sich selbst
    bool m_sichtGenommen = false;       // ItemObservesViewport der TextArea abgeschaltet, beim Abgeben zurueck
    QTimer m_blink;
    QTimer m_zugRuhe;
    bool m_imZug = false;               // Breite aendert sich gerade: nur die Sicht rastern
    bool m_breiteFaellig = false;
    std::atomic<int> m_gebaut{0};
    std::atomic<qint64> m_lebend{0};
    std::atomic<int> m_rohe{0};
    std::atomic<int> m_maskenGlyphen{0};
    std::atomic<double> m_gezeichnetBreite{0}; // Umbruchbreite des letzten Bilds, fuer den Pruefstand
    bool m_masken = true;               // im Zug eigene Glyphenmasken statt drawGlyphRun (MG_EDITOR_MASKEN=0: Qt)

    void pruefeAktiv();
    void nimmSichtfenster();
    void sichtMelden();
    void gibTextZurueck();
    void follow(bool erzwungen);
    void dokumentGeaendert();
};

}  // namespace mg::editor
