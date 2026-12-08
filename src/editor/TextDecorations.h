#pragma once
#include "core/SearchPattern.h"
#include "editor/TextFoldBar.h"
#include "editor/TextProblems.h"

#include <QColor>
#include <QFont>
#include <QImage>
#include <QQuickItem>
#include <QQuickTextDocument>

#include <vector>

// Einrueckungshilfen, Faltmarken und Klammernpaare in EINEM Element - sie brauchen
// dieselbe Maschinerie, ein zweiter Durchgang brachte nur Kosten. Gezeichnet wird
// HINTER dem Text, damit die Schriftfarbe die des Faerbers bleibt.
namespace mg::editor {

class TextDecorations : public QQuickItem {
    Q_OBJECT

    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(QString path READ path WRITE setPath NOTIFY pathChanged)
    Q_PROPERTY(mg::editor::TextFoldBar* foldBar READ foldBar WRITE setFoldBar NOTIFY foldBarChanged)
    //  Die Fundstellen der Struktur-Pruefung. Gezeichnet wird eine Wellenlinie
    //  unter der Stelle; die Liste gehoert `TextProblems`, nicht diesem Element.
    Q_PROPERTY(mg::editor::TextProblems* problems READ problems WRITE setProblems
                                                  NOTIFY problemsItemChanged)

    Q_PROPERTY(qreal contentY READ contentY WRITE setContentY NOTIFY viewChanged)
    Q_PROPERTY(qreal viewportHeight READ viewportHeight WRITE setViewportHeight NOTIFY viewChanged)
    Q_PROPERTY(int cursorPosition READ cursorPosition WRITE setCursorPosition NOTIFY viewChanged)
    //  Innenabstand der `TextArea`: ihr Text beginnt um diesen Betrag versetzt,
    //  waehrend `blockBoundingRect` bei 0/0 anfaengt. Ohne beides saessen
    //  Hilfslinien und Klammernkaesten um genau die Polsterung daneben.
    Q_PROPERTY(qreal leftPadding READ leftPadding WRITE setLeftPadding NOTIFY viewChanged)
    Q_PROPERTY(qreal topPadding READ topPadding WRITE setTopPadding NOTIFY viewChanged)

    Q_PROPERTY(QFont font READ font WRITE setFont NOTIFY styleChanged)
    Q_PROPERTY(int tabWidth READ tabWidth WRITE setTabWidth NOTIFY styleChanged)
    Q_PROPERTY(bool showGuides READ showGuides WRITE setShowGuides NOTIFY styleChanged)
    Q_PROPERTY(bool showBrackets READ showBrackets WRITE setShowBrackets NOTIFY styleChanged)

    Q_PROPERTY(QColor guideColor READ guideColor WRITE setGuideColor NOTIFY styleChanged)
    Q_PROPERTY(QColor markerColor READ markerColor WRITE setMarkerColor NOTIFY styleChanged)
    Q_PROPERTY(QColor bracketColor READ bracketColor WRITE setBracketColor NOTIFY styleChanged)
    Q_PROPERTY(QColor errorColor READ errorColor WRITE setErrorColor NOTIFY styleChanged)
    Q_PROPERTY(QColor matchColor READ matchColor WRITE setMatchColor NOTIFY styleChanged)
    //  Flaeche hinter einer Fundstelle der Suchleiste. Sie wird HIER gemalt und
    //  nicht als Zeichenformat gesetzt: ein Format zwingt Qt, den Block neu zu
    //  vermessen - gemessen 10,3 s, wenn in 10 000 Zeilen jede einen Treffer
    //  traegt. Gezeichnet kostet es nur die sichtbaren Zeilen.
    Q_PROPERTY(QColor searchColor READ searchColor WRITE setSearchColor NOTIFY styleChanged)
    Q_PROPERTY(bool showSearch READ showSearch WRITE setShowSearch NOTIFY styleChanged)
    //  Solange der Faden laedt: graue Balken fuer so viele Zeilen (0 = aus), gemalt nur die sichtbaren.
    Q_PROPERTY(int placeholderLines READ placeholderLines WRITE setPlaceholderLines NOTIFY placeholderLinesChanged)
    Q_PROPERTY(QColor placeholderColor READ placeholderColor WRITE setPlaceholderColor NOTIFY styleChanged)

public:
    explicit TextDecorations(QQuickItem* parent = nullptr);

    virtual void paint(QPainter* p);

    QQuickTextDocument* document() const { return m_quickDoc; }
    void setDocument(QQuickTextDocument* d);
    QString path() const { return m_path; }
    void    setPath(const QString& p);
    TextFoldBar* foldBar() const { return m_foldBar; }
    void         setFoldBar(TextFoldBar* b);
    TextProblems* problems() const { return m_problems; }
    void          setProblems(TextProblems* p);

    qreal contentY() const { return m_contentY; }
    void  setContentY(qreal v);
    qreal viewportHeight() const { return m_viewportH; }
    void  setViewportHeight(qreal v);
    int   cursorPosition() const { return m_cursor; }
    void  setCursorPosition(int p);
    qreal leftPadding() const { return m_leftPad; }
    void  setLeftPadding(qreal v);
    qreal topPadding() const { return m_topPad; }
    void  setTopPadding(qreal v);

    QFont font() const { return m_font; }
    void  setFont(const QFont& f);
    int   tabWidth() const { return m_tabWidth; }
    void  setTabWidth(int v);
    bool  showGuides() const { return m_guides; }
    void  setShowGuides(bool v);
    bool  showBrackets() const { return m_brackets; }
    void  setShowBrackets(bool v);

    QColor guideColor() const { return m_guideColor; }
    void   setGuideColor(const QColor& c);
    QColor markerColor() const { return m_markerColor; }
    void   setMarkerColor(const QColor& c);
    QColor bracketColor() const { return m_bracketColor; }
    void   setBracketColor(const QColor& c);
    QColor errorColor() const { return m_errorColor; }
    void   setErrorColor(const QColor& c);
    QColor matchColor() const { return m_matchColor; }
    void   setMatchColor(const QColor& c);
    QColor searchColor() const { return m_searchColor; }
    void   setSearchColor(const QColor& c);
    bool   showSearch() const { return m_showSearch; }
    void   setShowSearch(bool v);
    int    placeholderLines() const { return m_placeholderLines; }
    void   setPlaceholderLines(int n);
    QColor placeholderColor() const { return m_placeholderColor; }
    void   setPlaceholderColor(const QColor& c);

    //  Suchbegriff der Leiste - nur dafuer, eine zugeklappte Stelle mit Treffer
    //  zu markieren. Leer = nichts markieren.
    Q_INVOKABLE void setSearchTerm(const QString& term, bool caseSensitive);

    //  Fuer Pruefstaende: Position der beiden Klammern (-1 = keine).
    Q_INVOKABLE int bracketA() const { return m_klammerA; }
    Q_INVOKABLE int bracketB() const { return m_klammerB; }

    // Liegt (x, y) auf den drei Punkten einer zugeklappten Zeile? Dann die Blocknummer, sonst -1. Die Oberfläche
    // klappt daraufhin auf: die Punkte SIND der Knopf, nicht nur eine Marke.
    Q_INVOKABLE int foldMarkerAt(qreal x, qreal y) const;

signals:
    void documentChanged();
    void pathChanged();
    void foldBarChanged();
    void problemsItemChanged();
    void viewChanged();
    void styleChanged();
    void placeholderLinesChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* alt, UpdatePaintNodeData*) override;
    void geometryChange(const QRectF& neu, const QRectF& alt) override;
    void itemChange(ItemChange change, const ItemChangeData& data) override;

private:
    QTextDocument* doc() const;
    void klammernSuchen();
    void zeichneFundstellen(QPainter* p);
    void trefferBereicheNeu();
    void zeichneHilfen(QPainter* p);
    void zeichneFaltmarken(QPainter* p);
    void zeichneKlammern(QPainter* p);
    //  Wellenlinie unter jeder Fundstelle - nur fuer die SICHTBAREN Zeilen.
    void zeichneProbleme(QPainter* p);
    void zeichnePlatzhalter(QPainter* p);
    //  Rechteck eines einzelnen Zeichens in Sicht-Koordinaten; ungueltig, wenn
    //  es nicht sichtbar ist.
    QRectF zeichenRect(int position) const;
    //  Rechteck der drei Punkte hinter einer zugeklappten Zeile - dieselbe
    //  Rechnung fuer das Malen UND fuer den Klick.
    QRectF markenRect(int startBlock) const;
    void merke(const QRectF& r) { if (m_spuren) m_spuren->push_back(r); }

    QQuickTextDocument* m_quickDoc = nullptr;
    TextFoldBar*        m_foldBar = nullptr;
    TextProblems*       m_problems = nullptr;
    QString m_path;
    qreal   m_contentY = 0;
    qreal   m_viewportH = 0;
    int     m_cursor = 0;
    qreal   m_leftPad = 0;
    qreal   m_topPad = 0;
    QFont   m_font;
    int     m_tabWidth = 4;
    bool    m_guides = true;
    bool    m_brackets = true;

    QColor m_guideColor   = QColor(255, 255, 255, 26);
    QColor m_markerColor  = QColor(120, 132, 150);
    QColor m_bracketColor = QColor(255, 255, 255, 46);
    QColor m_errorColor   = QColor(220, 80, 80, 90);
    QColor m_matchColor   = QColor(255, 210, 80, 120);
    QColor m_searchColor  = QColor(120, 160, 255, 120);
    bool   m_showSearch   = true;
    int    m_placeholderLines = 0;
    QColor m_placeholderColor = QColor(255, 255, 255, 30);

    //  Die Klammernsuche laeuft ueber bis zu 5 000 Bloecke. Sie darf deshalb
    //  nur laufen, wenn sich wirklich etwas geaendert hat - sonst zahlt jeder
    //  Cursorschritt und jeder Tastendruck dafuer.
    int  m_letzterCursor = -1;
    int  m_letzteRevision = -1;
    int m_klammerA = -1;      // Klammer am Cursor
    int m_klammerB = -1;      // ihre Partnerin (-1 = keine gefunden)

    mg::search::Pattern m_suche;
    QSet<int>           m_trefferBereiche;   // Startbloecke mit Treffer darin

    //  Malgrund in Geraetepixeln; ausserhalb von `m_baender` (letztes Bild) ist er durchsichtig.
    QImage              m_bild;
    std::vector<QRect>  m_baender;
    std::vector<QRectF>* m_spuren = nullptr;  // Huellen der Zeichnungen, nur waehrend `updatePaintNode`
};

}  // namespace mg::editor
