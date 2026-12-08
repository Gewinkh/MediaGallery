#pragma once
#include "editor/TextProblems.h"

#include <QColor>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QQuickPaintedItem>
#include <QQuickTextDocument>
#include <QStaticText>

class QTextDocument;
class QTextLayout;

// C++ statt QML: eine Spalte aus QML waere ein Repeater ueber alle Zeilen, also
// 20.000 Items fuer eine mittlere Logdatei. Hier entsteht kein Item - gemalt werden
// nur die sichtbaren Bloecke. Bei weichem Umbruch traegt nur die ERSTE Zeile die Nummer.
namespace mg::editor {

//  Zeilenhoehe des Ladeplatzhalters: an einer Probezeile gemessen, denn die leere Zeile kennt nur die erste Schrift
//  der Ersatzliste, der echte Text laeuft ueber die Ersatzschrift (gemessen 23 statt 24 px).
qreal platzhalterZeilenhoehe(const QTextDocument& d);

class TextGutter : public QQuickPaintedItem {
    Q_OBJECT

    //  Das Dokument der `TextArea` daneben.
    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    //  Scrollstand der `Flickable`, in der die `TextArea` sitzt.
    Q_PROPERTY(qreal contentY READ contentY WRITE setContentY NOTIFY contentYChanged)
    //  Innenabstand der `TextArea` oben - ohne ihn saessen die Nummern um genau
    //  diesen Betrag zu hoch.
    Q_PROPERTY(qreal topPadding READ topPadding WRITE setTopPadding NOTIFY topPaddingChanged)
    //  Cursorposition: bestimmt, welche Zeile hervorgehoben wird.
    Q_PROPERTY(int cursorPosition READ cursorPosition WRITE setCursorPosition
                   NOTIFY cursorPositionChanged)

    Q_PROPERTY(QFont font READ font WRITE setFont NOTIFY styleChanged)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY styleChanged)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY styleChanged)
    Q_PROPERTY(QColor activeColor READ activeColor WRITE setActiveColor NOTIFY styleChanged)
    Q_PROPERTY(QColor borderColor READ borderColor WRITE setBorderColor NOTIFY styleChanged)
    //  Traegt die Zeile eine Fundstelle, wird ihre NUMMER eingefaerbt - die
    //  Wellenlinie steht im Text, die Nummer sagt es schon am Rand.
    Q_PROPERTY(mg::editor::TextProblems* problems READ problems WRITE setProblems
                                                  NOTIFY problemsItemChanged)
    Q_PROPERTY(QColor problemColor READ problemColor WRITE setProblemColor NOTIFY styleChanged)

    //  Breite, die die Spalte braucht - richtet sich nach der hoechsten Nummer.
    //  QML bindet die Breite darauf; die Spalte bestimmt sie selbst, weil nur
    //  sie die Schriftmasse kennt.
    Q_PROPERTY(qreal requiredWidth READ requiredWidth NOTIFY requiredWidthChanged)
    //  So viele Zeilen haelt die Breite mindestens frei: eine im Faden geladene Datei ist noch nicht im Dokument.
    Q_PROPERTY(int reservedLines READ reservedLines WRITE setReservedLines NOTIFY requiredWidthChanged)
    //  Solange der Faden laedt: so viele Nummern stehen als Platzhalter da (0 = aus), gemalt nur die sichtbaren.
    Q_PROPERTY(int placeholderLines READ placeholderLines WRITE setPlaceholderLines NOTIFY placeholderLinesChanged)

    //  Zeile und Spalte des Cursors (1-basiert) fuer die Statuszeile. Sie stehen
    //  hier, weil dieselbe Blockrechnung sie ohnehin liefert - QML muesste
    //  sonst den ganzen Text vor dem Cursor durchzaehlen.
    Q_PROPERTY(int cursorLine READ cursorLine NOTIFY cursorPositionChanged)
    Q_PROPERTY(int cursorColumn READ cursorColumn NOTIFY cursorPositionChanged)
    Q_PROPERTY(int lineCount READ lineCount NOTIFY lineCountChanged)

public:
    explicit TextGutter(QQuickItem* parent = nullptr);

    void paint(QPainter* p) override;

    QQuickTextDocument* document() const { return m_quickDoc; }
    void setDocument(QQuickTextDocument* d);

    qreal contentY() const { return m_contentY; }
    void  setContentY(qreal y);
    qreal topPadding() const { return m_topPadding; }
    void  setTopPadding(qreal v);
    int   cursorPosition() const { return m_cursorPosition; }
    void  setCursorPosition(int p);

    QFont  font() const { return m_font; }
    void   setFont(const QFont& f);
    QColor backgroundColor() const { return m_background; }
    void   setBackgroundColor(const QColor& c);
    QColor textColor() const { return m_textColor; }
    void   setTextColor(const QColor& c);
    QColor activeColor() const { return m_activeColor; }
    void   setActiveColor(const QColor& c);
    TextProblems* problems() const { return m_problems; }
    void          setProblems(TextProblems* p);
    QColor problemColor() const { return m_problemColor; }
    void   setProblemColor(const QColor& c);
    QColor borderColor() const { return m_borderColor; }
    void   setBorderColor(const QColor& c);

    qreal requiredWidth() const { return m_requiredWidth; }
    int   reservedLines() const { return m_reservedLines; }
    void  setReservedLines(int n);
    int   placeholderLines() const { return m_placeholderLines; }
    void  setPlaceholderLines(int n);
    int   cursorLine() const;
    int   cursorColumn() const;
    int   lineCount() const;

signals:
    void documentChanged();
    void contentYChanged();
    void topPaddingChanged();
    void cursorPositionChanged();
    void styleChanged();
    void problemsItemChanged();
    void requiredWidthChanged();
    void lineCountChanged();
    void placeholderLinesChanged();

private:
    void grundUebernehmen();
    QTextDocument* doc() const;
    void breiteNeuRechnen();
    //  Der Ast einer weich umgebrochenen Zeile (senkrechter Strich + Abzweige).
    void zeichneAst(QPainter* p, const QTextLayout& tl, qreal blockOben,
                    const QColor& farbe);
    struct Stempel { QImage bild; QPoint versatz; };
    const Stempel& stempel(const QPen& stift, qreal laenge, qreal skala, QPointF bruch);
    QHash<quint64, Stempel> m_stempel;
    bool strichStempeln(QPainter* p, const QPen& stift, const QTransform& t, QPointF oben, qreal unten);
    QHash<QPair<quint64, QRgb>, QImage> m_striche;
    //  Nummern einmal ausgelegt: drawText formt jede Nummer bei jedem Malen neu.
    QHash<int, QStaticText> m_nummern;
    QFont m_nummernSchrift;
    qreal m_nummernSkala = 0;

    QQuickTextDocument* m_quickDoc = nullptr;
    qreal  m_contentY = 0;
    qreal  m_topPadding = 0;
    int    m_cursorPosition = 0;
    QFont  m_font;
    QColor m_background  = QColor(20, 24, 29);
    QColor m_textColor   = QColor(94, 104, 120);
    QColor m_activeColor = QColor(200, 210, 226);
    QColor m_borderColor = QColor(0, 0, 0, 0);
    TextProblems* m_problems = nullptr;
    QColor m_problemColor = QColor(228, 96, 96);
    qreal  m_requiredWidth = 40;
    int    m_letzteZeilenzahl = -1;
    int    m_gemeldeteZeilen = -1;
    int    m_reservedLines = 0;
    int    m_placeholderLines = 0;
};

}  // namespace mg::editor
