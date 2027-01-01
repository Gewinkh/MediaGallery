#pragma once
#include <QAbstractListModel>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QTextBlock>
#include <QSet>
#include <QString>
#include <QThreadPool>
#include <QVariantMap>
#include <atomic>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>
#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QQuickItem>
// Vollstaendig einbinden: ein Zeiger in einem Q_PROPERTY verlangt den fertigen Typ.
#include <QQuickTextDocument>

#include "core/PdfVorschau.h"
#include "editor/MarkdownPdf.h"
#include "editor/MarkdownRaster.h"
#include "editor/MarkdownRender.h"


// MarkdownView - gerenderte Markdown-Ansicht je Kachel: baut das Dokument im Arbeitsfaden, schreibt nie.
namespace mg::editor {

// Nur die Kaesten im Sichtfenster: je Kasten ein Kopierknopf in QML, den Rest zeichnet `MarkdownViewport`.
class MarkdownCodeBoxes : public QAbstractListModel {
    Q_OBJECT
public:
    using Box = raster::Kasten;
    enum Role { IndexRole = Qt::UserRole + 1, XRole, YRole, WidthRole, HeaderRole };

    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    const QList<Box>& boxes() const { return m_boxes; }
    void setBoxes(QList<Box> boxes, bool neu);
    void setViewport(qreal top, qreal height);

private:
    QList<Box> m_boxes;
    int m_first = 0;
    int m_end = 0;
    qreal m_top = 0;
    qreal m_height = 0;

    std::pair<int, int> fenster() const;
    void geheZu(int first, int end);
};

// Breitenvorschau, solange das Dokument noch fuer die alte Breite ausgelegt ist: je Abschnitt alte und neue Lage, von
// oben nach unten. Dazwischen bleiben die Abstaende, ausserhalb gilt die Verschiebung des naechsten Abschnitts.
struct UmbruchVorschau {
    struct Stufe {
        qreal altOben, altUnten, neuOben, neuUnten;
    };
    qreal dw = 0;
    QList<Stufe> stufen;
    QHash<int, QList<qreal>> spalten;   // Tabellennummer -> senkrechte Linien, wenn ihre Spalten mitfliessen
    qreal abbilden(qreal y) const { return umrechnen(y, false); }
    qreal zurueck(qreal y) const { return umrechnen(y, true); }
    QRectF abbilden(const QRectF& r, bool mitBreite) const;
private:
    qreal umrechnen(qreal y, bool zurueck) const;
};

// Diagramm in der Breitenvorschau: Kasten zur Blocklage und Grundmassstab bei der neuen Breite.
struct DiagrammVorschau {
    QRectF kasten;
    qreal grund = 0;
    qreal breite = 0;   // Platz in der Textzeile, siehe `md::DiagrammSicht::anteil`
};

class MarkdownView : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY stateChanged)
    Q_PROPERTY(bool failed READ failed NOTIFY stateChanged)
    Q_PROPERTY(bool truncated READ truncated NOTIFY stateChanged)
    //  Zaehlt jedes neu uebergebene Dokument - die Flaeche haelt daran ihren Scrollstand.
    Q_PROPERTY(int revision READ revision NOTIFY stateChanged)
    //  In Koordinaten der TextEdit, neu je Layout.
    Q_PROPERTY(QVariantList codeBlocks READ codeBlocks NOTIFY decorationsChanged)
    Q_PROPERTY(QAbstractItemModel* codeBoxes READ codeBoxes CONSTANT)
    Q_PROPERTY(bool exporting READ exporting NOTIFY exportingChanged)
    //  Breite, fuer die das naechste Dokument ausgelegt wird, und die, fuer die das gezeigte ausgelegt ist (0 = keins).
    Q_PROPERTY(qreal targetWidth READ targetWidth WRITE setTargetWidth NOTIFY targetWidthChanged)
    Q_PROPERTY(qreal layoutWidth READ layoutWidth WRITE setLayoutWidth NOTIFY layoutWidthChanged)
    //  Breite neben dem Inhaltsverzeichnis, 0 = kein Platz dafuer. Erst der Arbeitsfaden kennt die Ueberschriften und
    //  waehlt damit zwischen beiden Breiten; so legt das Oeffnen nicht ein zweites Mal aus.
    Q_PROPERTY(qreal tocTargetWidth READ tocTargetWidth WRITE setTocTargetWidth NOTIFY targetWidthChanged)
    //  Platz fuer ein gezoomtes Diagramm: die Fensterbreite neben dem Verzeichnis, meist mehr als die Lesespalte.
    Q_PROPERTY(qreal diagramWidth READ diagramWidth WRITE setDiagramWidth NOTIFY diagramWidthChanged)
    Q_PROPERTY(bool hasToc READ hasToc NOTIFY stateChanged)
    //  Hoehe des alten Dokuments, solange beim Einhaengen getauscht wird: die Rolle kappt ihren Stand sonst am Platzhalter.
    Q_PROPERTY(qreal haltHoehe READ haltHoehe NOTIFY haltHoeheChanged)

public:
    explicit MarkdownView(QObject* parent = nullptr);
    ~MarkdownView() override;

    QString source() const { return m_source; }
    void    setSource(const QString& pathOrUrl);
    // Umbenennen aus dem Namensfeld: `startRename` hält den Stand fest (false: gerade wird gelesen, dann neu öffnen),
    // `endRename` zeigt auf den neuen Pfad; leer = es blieb beim alten.
    Q_INVOKABLE bool startRename();
    Q_INVOKABLE void endRename(const QString& path);

    QQuickTextDocument* document() const { return m_quickDoc; }
    void setDocument(QQuickTextDocument* d);

    bool busy() const { return m_busy; }
    bool ready() const { return m_ready; }
    bool failed() const { return m_failed; }
    bool truncated() const { return m_truncated; }
    int  revision() const { return m_revision; }
    QVariantList codeBlocks() const;
    QAbstractItemModel* codeBoxes() { return &m_boxes; }
    //  Alle Kaesten, in der Breitenvorschau schon auf die neue Lage abgebildet.
    const QList<raster::Kasten>& boxes() const { return m_boxes.boxes(); }
    const QList<md::TableGrid>& tableGrids() const { return m_grids; }
    //  Zitatbalken in Dokumentlage, nach Oberkante aufsteigend.
    const QList<md::QuoteBar>& quoteBars() const { return m_balken; }
    const md::RenderedDocument* shownDocument() const;
    QColor tableLineColor() const;
    //  Zoom und Ausschnitt je Diagrammnummer; bleibt ueber Neuaufbauten derselben Datei, der Arbeitsfaden legt danach aus.
    QHash<int, md::DiagrammSicht>& diagrammSichten() { return m_diagrammSichten; }
    //  Die Kastenhoehe von Diagramm `i` folgt seinem Zoom; legt das gezeigte Dokument ab dort neu aus.
    void diagrammHoeheAnwenden(int i);

    Q_INVOKABLE void setViewport(qreal top, qreal height) { m_boxes.setViewport(top, height); }
    Q_INVOKABLE void reload();
    qreal targetWidth() const { return m_targetWidth; }
    void setTargetWidth(qreal w);
    qreal layoutWidth() const { return m_layoutWidth; }
    qreal tocTargetWidth() const { return m_tocTargetWidth; }
    void setTocTargetWidth(qreal w);
    qreal diagramWidth() const { return m_diagramWidth; }
    void setDiagramWidth(qreal w);
    bool hasToc() const { return m_ready && m_ownDoc && md::hatVerzeichnis(*m_ownDoc); }
    //  Legt im GUI-Faden neu aus; fuer kleine Dokumente. Grosse gehen ueber `relayout`.
    void setLayoutWidth(qreal w);
    //  Baut im Arbeitsfaden neu fuer `targetWidth`; bis dahin zeigt `MarkdownViewport` die Vorschau.
    Q_INVOKABLE void relayout();
    qreal haltHoehe() const { return m_haltHoehe; }
    const UmbruchVorschau* umbruch() const { return m_umbruch.stufen.isEmpty() ? nullptr : &m_umbruch; }
    void setUmbruch(UmbruchVorschau u);
    Q_INVOKABLE void toggleDetails(int id);
    //  Kaestchen einer Aufgabe `- [ ]`/`- [x]` umschalten: das Dokument an diesem Block, ein Zeichen im Rohtext und ein
    //  Byte der Datei, ohne Neuaufbau. Falsch, wenn der Block keine Aufgabe ist oder die Quellzeile nicht passt.
    bool toggleTask(const QTextBlock& block);
    //  Ob die Aufgabe gerade abgehakt gezeigt wird: Marker des Blocks, umgekehrt nach einem Klick. Der Klick merkt sich
    //  das im userState statt im Format - eine Formataenderung legte Qt neu aus (2,7 ms je Klick).
    static bool taskDone(const QTextBlock& b) {
        return (b.blockFormat().marker() == QTextBlockFormat::MarkerType::Checked) != (b.userState() == 1);
    }
    //  Nur fuer Tests: 0/1 erzwingt Qts bzw. die eigene Toenung, -1 = Text immer eigen, Tabellenflaechen nach Backend.
    static inline int s_toenungTest = -1;
    //  Toenungen und deckende Gitterflaechen selbst als Bild mit Alphakanal zeichnen: nur auf dem Software-Backend.
    static bool eigeneToenung();
    //  { kind: details|anchor|file|url|none, id, position, path, url }; relativ gilt ab dem Ordner der Datei.
    Q_INVOKABLE QVariantMap resolveLink(const QString& href) const;
    Q_INVOKABLE bool copyCode(int index) const;
    //  Quellzeile an einer Dokumentstelle und zurueck, je -1 ohne Dokument: der Wechsel zum Rohtext haelt die Stelle.
    Q_INVOKABLE int sourceLineAt(int position) const;
    Q_INVOKABLE int positionOfSourceLine(int line) const;

    //  Als PDF, so wie die Ansicht gerade steht (aufgeklappte Hinweise eingeschlossen). `print` = Schwarz/Weiss.
    bool exporting() const { return m_exporting; }
    Q_INVOKABLE QString pdfTarget() const;
    Q_INVOKABLE void countPdfPages(bool print, bool landscape);
    Q_INVOKABLE void exportPdf(const QString& target, bool print, bool landscape, int firstPage, int lastPage,
                               const QList<int>& pages = {});
    //  Das ganze PDF in eine Vorschau-Datei, an deren Seiten man auswaehlt -> `pdfPreviewReady`.
    Q_INVOKABLE void previewPdf(bool print, bool landscape);
    //  Fuer Ansicht, PDF und den Export aus der Galerie.
    static md::RenderStyle styleFor(const QString& source, const QSet<int>& flipped);

signals:
    void sourceChanged();
    void documentChanged();
    void stateChanged();
    void decorationsChanged();
    void exportingChanged();
    void targetWidthChanged();
    void diagramWidthChanged();
    void layoutWidthChanged();
    void umbruchChanged();
    void haltHoeheChanged();
    //  Kein Parameter namens `print`: er verdeckt in QML die gleichnamige Funktion.
    void pdfPagesCounted(int pages);
    void pdfPreviewReady(const QString& path, int pages);
    void pdfExportFinished(bool ok, const QString& target, const QString& error);
    //  Nur dieser Block ist neu zu zeichnen (Kaestchen umgeschaltet).
    void blockChanged(int blockNumber);
    //  Ein Haken hat die Datei geschrieben: Quellzeile, Spalte und das neue Zeichen, damit ein offener Rohtext nur dieses
    //  eine Zeichen tauscht.
    void sourceWritten(int line, int column, const QString& text);

private:
    QString m_source;
    QHash<int, md::DiagrammSicht> m_diagrammSichten;
    QPointer<QQuickTextDocument> m_quickDoc;
    //  Das zuletzt uebergebene Dokument. Kind der TextEdit, damit es nie vor ihr stirbt.
    QPointer<md::RenderedDocument> m_ownDoc;
    //  Steht beim Einhaengen kurz in der TextEdit, damit sie die neue Breite nicht am alten Dokument auslegt.
    QPointer<QTextDocument> m_platzhalter;
    qreal m_targetWidth = 0;
    qreal m_layoutWidth = 0;
    qreal m_tocTargetWidth = 0;
    qreal m_diagramWidth = 0;
    UmbruchVorschau m_umbruch;
    qreal m_haltHoehe = 0;
    MarkdownCodeBoxes m_boxes;
    QList<md::TableGrid> m_grids;
    QList<md::QuoteBar> m_balken;
    bool m_busy = false;
    bool m_ready = false;
    bool m_failed = false;
    bool m_truncated = false;
    int  m_revision = 0;
    int  m_generation = 0;
    //  Rohtext der Datei; ein Umklappen oder Farbwechsel baut daraus neu, ohne die Platte zu fragen.
    QString m_text;
    bool m_textValid = false;
    QSet<int> m_flipped;

    QThreadPool m_pool;
    std::shared_ptr<std::atomic<bool>> m_abort;
    //  Eigener Faden: ein langer Export soll das Neuaufbauen der Ansicht nicht aufhalten.
    QThreadPool m_pdfPool;
    std::shared_ptr<std::atomic<bool>> m_pdfAbort = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> m_zaehlStopp, m_vorschauStopp;   // je die juengste Zaehlung bzw. Vorschau
    bool m_exporting = false;
    int  m_countGeneration = 0;

    void start(bool readFile);
    md::RenderStyle renderStyle() const;
    enum class PdfArt { Schreiben, Zaehlen, Vorschau };
    void runPdf(PdfArt art, const QString& target, const md::PdfOptions& opt, int generation);
    mg::PdfVorschau m_vorschau;
    int m_vorschauGen = 0;
    void adopt(md::RenderedDocument* doc, int generation, const QString& text, bool readFile, bool ok,
               bool truncated);
    void updateBoxes(bool neu);
    //  Die Kaesten in Dokumentlage; die Vorschau bildet sie je Bild ab, ohne die Bloecke neu zu fragen.
    QList<MarkdownCodeBoxes::Box> m_kaesten;
    void kaestenAbbilden(bool neu);
    int anchorPosition(const QString& name) const;
    //  Rueckfallschriften je Faden: im GUI-Faden vorgewaermt, bevor die Sicht die Zeichen zeichnet.
    QList<std::pair<QFont, QString>> m_waerme;
    bool m_waermeLaeuft = false;
    void waermeSchritt();
};

// Tabellenlinien und Zitatbalken der Ansicht unter EINEM Knoten, nur nahe dem Sichtfenster. Liegt deckungsgleich auf der TextEdit.
class MarkdownGrid : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(mg::editor::MarkdownView* markdownView READ view WRITE setView NOTIFY viewChanged)
    //  Sichtfenster in Koordinaten der TextEdit, wie `MarkdownView::setViewport`.
    Q_PROPERTY(qreal viewTop READ viewTop WRITE setViewTop NOTIFY viewportChanged)
    Q_PROPERTY(qreal viewHeight READ viewHeight WRITE setViewHeight NOTIFY viewportChanged)
    Q_PROPERTY(int lineCount READ lineCount NOTIFY linesChanged)

public:
    explicit MarkdownGrid(QQuickItem* parent = nullptr);

    MarkdownView* view() const { return m_view; }
    void setView(MarkdownView* v);
    qreal viewTop() const { return m_top; }
    void  setViewTop(qreal v);
    qreal viewHeight() const { return m_height; }
    void  setViewHeight(qreal v);
    int lineCount() const { return int(m_lines.size()); }
    int barCount() const { return int(m_balken.size()); }
    int headCount() const { return int(m_kopf.size()); }

signals:
    void viewChanged();
    void viewportChanged();
    void linesChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    void itemChange(ItemChange change, const ItemChangeData& data) override;

private:
    QPointer<MarkdownView> m_view;
    QMetaObject::Connection m_conn;
    QMetaObject::Connection m_connUmbruch;
    qreal m_top = 0;
    qreal m_height = 0;
    //  Gebauter Bereich: erst wenn das Fenster ihn verlaesst, entstehen die Linien neu.
    qreal m_von = 0;
    qreal m_bis = -1;
    QList<QRectF> m_lines;
    QList<QRectF> m_kopf;
    QColor m_color, m_kopfFarbe;
    QList<QPair<QRectF, bool>> m_balken;   // Rechteck, Hinweiskasten
    QColor m_quoteColor, m_accent;
    bool m_deckelFaellig = false;

    void rebuild(bool erzwungen);
};

// Zeichnet die Bloecke nahe dem Sichtfenster selbst; die TextEdit darin legt aus, markiert und kennt die Verweise, zeichnet
// aber nichts. Qts eigene baute in jeder Tabelle, auf die noch ein Rahmen folgt, alle Zellen bis zu deren Ende.
class MarkdownViewport : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(mg::editor::MarkdownView* markdownView READ view WRITE setView NOTIFY viewChanged)
    Q_PROPERTY(QQuickItem* textItem READ textItem WRITE setTextItem NOTIFY textItemChanged)
    Q_PROPERTY(qreal viewTop READ viewTop WRITE setViewTop NOTIFY viewportChanged)
    Q_PROPERTY(qreal viewHeight READ viewHeight WRITE setViewHeight NOTIFY viewportChanged)
    Q_PROPERTY(int moves READ moves NOTIFY movesChanged)
    Q_PROPERTY(int blockCount READ blockCount NOTIFY movesChanged)
    //  Geraetepunkte je logischem Pixel, bindbar.
    Q_PROPERTY(qreal pixelRatio READ pixelRatio NOTIFY pixelRatioChanged)
    //  Um so viel verschoben liegt der Inhalt der Rolle auf ganzen Geraetepunkten.
    Q_PROPERTY(QPointF originShift READ originShift NOTIFY originShiftChanged)
    //  `raster::kKantenSchub` in logischen Pixeln fuer QML-Teile, auf der Grafikkarte 0.
    Q_PROPERTY(qreal itemNudge READ itemNudge NOTIFY pixelRatioChanged)
    //  Aussehen der Code-Kaesten; ohne `boxFill` zeichnet sie niemand.
    Q_PROPERTY(QColor boxFill MEMBER m_boxFill NOTIFY boxStyleChanged)
    Q_PROPERTY(QColor boxHead MEMBER m_boxHead NOTIFY boxStyleChanged)
    Q_PROPERTY(QColor boxLine MEMBER m_boxLine NOTIFY boxStyleChanged)
    Q_PROPERTY(QColor boxText MEMBER m_boxText NOTIFY boxStyleChanged)
    Q_PROPERTY(QFont boxFont MEMBER m_boxFont NOTIFY boxStyleChanged)

public:
    explicit MarkdownViewport(QQuickItem* parent = nullptr);
    ~MarkdownViewport() override;

    MarkdownView* view() const { return m_view; }
    void setView(MarkdownView* v);
    QQuickItem* textItem() const { return m_text; }
    void setTextItem(QQuickItem* t);
    qreal viewTop() const { return m_top; }
    void  setViewTop(qreal v);
    qreal viewHeight() const { return m_height; }
    void  setViewHeight(qreal v);
    bool contains(const QPointF& p) const override;
    int moves() const { return m_moves; }
    int blockCount() const { return int(m_bloecke.size()); }
    qreal pixelRatio() const { return m_dichte; }
    QPointF originShift() const { return m_schub; }
    qreal itemNudge() const { return MarkdownView::eigeneToenung() ? raster::kKantenSchub / m_dichte : 0; }
    //  Nach einem neuen Dokument: um wie viel die Zeile, die oben stand, jetzt tiefer liegt; die Rolle gleicht es aus.
    //  0, solange die Vorschau weiterlaeuft. Liest den Anker nur einmal.
    Q_INVOKABLE qreal ankerVersatz();
    Q_INVOKABLE void ankerVerwerfen() { m_ankerPos = -1; }
    //  Fuer Pruefungen: Zeichen am oberen Rand und ob gerade die Vorschau zeichnet, mit welcher Breite.
    Q_INVOKABLE bool vorschauAktiv() const { return !m_abschnitte.empty(); }
    Q_INVOKABLE qreal vorschauBreite() const { return m_gezeichnetDw; }
    //  Liegt ein Aufgaben-Kaestchen unter `p` (Ansichtslage)? Fuer den Zeiger.
    Q_INVOKABLE bool taskBoxAt(QPointF p) const { return kaestchenBei(p).isValid(); }
    //  Diagramm unter `p`: `stufen` Rastungen zoomen um den Punkt, sonst verschiebt (dx, dy) den Ausschnitt. false,
    //  wenn dort keines liegt oder es sich nicht verschieben laesst: dann rollt die Seite.
    Q_INVOKABLE bool diagrammRad(QPointF p, qreal stufen, qreal dx, qreal dy);
    //  Laesst sich das Diagramm unter `p` ziehen? Fuer den Zeiger.
    Q_INVOKABLE bool diagrammZiehbar(QPointF p) const;
    //  Fuer Pruefstaende: gemalt, laufend, Malzeit, Texturen samt Bytes und gezeigte Diagramme ohne passendes Bild.
    Q_INVOKABLE QVariantMap diagrammStand() const;

    //  Ein im Maler-Faden gemaltes Diagramm und die Abbildung Diagramm -> Bildpunkt: ein veraltetes Bild bleibt damit
    //  bis zum neuen verschoben bzw. skaliert stehen.
    struct Malung {
        QImage bild;
        QSize px;           // ganzer Kasten
        QRect band;         // gemalter Teil des Kastens: bei hohen Diagrammen nur der gebaute Bereich
        int stand = -1;
        qreal m = 1;        // Geraetepixel je Diagrammeinheit
        QPointF ursprung;   // Diagrammpunkt in der linken oberen Ecke
    };
    //  Stand, den die Zeichnung im Renderfaden liest; der GUI-Faden steht dann.
    struct MalStand {
        QHash<size_t, Malung> fertig;   // nach Schluessel, bis die Zeichnung es als Textur nimmt
        QSet<size_t> laeuft;
        int gemalt = 0;
        qint64 malNs = 0;
        int texturen = 0;
        qint64 texturBytes = 0;
        int unscharf = 0;
    };

signals:
    void viewChanged();
    void textItemChanged();
    void viewportChanged();
    void movesChanged();
    //  Die Vorschau endet ohne neues Dokument (Breite zurueck): die Rolle verschiebt um `dy`.
    void ankerVerschoben(qreal dy);
    void pixelRatioChanged();
    void originShiftChanged();
    void boxStyleChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    bool childMouseEventFilter(QQuickItem* item, QEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void geometryChange(const QRectF& neu, const QRectF& alt) override;
    void itemChange(ItemChange change, const ItemChangeData& data) override;
    void updatePolish() override;

private slots:
    void readText();

private:
    struct Stueck {
        QTextBlock block;
        QPointF pos;
        int nummer;
        QTextLayout* tl = nullptr;   // Vorschau; sonst das Blocklayout
        quint64 lage = 0;            // Nummer des Vorschau-Layouts: ein gebauter Teil passt nur zu genau diesem
        DiagrammVorschau diagramm{};
        qreal schub = 0;             // in `pos` enthaltener `raster::zeilenSchub`, Geraetepunkte
    };
    //  Breitenvorschau: Abschnitte um den Anker, fuer die neue Breite gebrochen. Ein Abschnitt ist ein Block, eine
    //  Tabellenzeile, deren Spalten mitfliessen, oder eine ganze starre Tabelle; Bilder und feste Zeilen ruecken nur.
    //  Ein gebrochenes Vorschau-Layout und der Bereich von `dw`, in dem sein Umbruch gleich bliebe.
    struct Gebrochen {
        std::unique_ptr<QTextLayout> tl;
        std::optional<QTextBoundaryFinder> grenzen;   // Umbruchstellen von `tl`, breitenunabhaengig
        qreal lo = 0, hi = 0;
        quint64 nr = 0;
    };
    struct Zelle {
        QTextBlock block;
        Gebrochen g;
        QPointF versatz;   // zur Oberkante des Abschnitts
    };
    struct Abschnitt {
        QTextBlock erster, letzter;
        qreal altOben = 0, altUnten = 0, neuOben = 0, neuHoehe = 0;
        Gebrochen g;
        std::vector<Zelle> zellen;
        const QTextTable* tabelle = nullptr;
        DiagrammVorschau diagramm{};
        quint64 diagrammNr = 0;
    };
    //  Je Tabelle und Dokument einmal vermessen; Kanten und Breiten der Spalten bei der Vorschaubreite `dw`.
    struct Tabelle {
        std::optional<md::TabellenSpalten> spalten;
        qreal dw = std::numeric_limits<qreal>::quiet_NaN();
        QList<qreal> links, inhalt;
        bool fliesst = false;
    };
    std::deque<Abschnitt> m_abschnitte;
    std::unordered_map<int, Gebrochen> m_vorrat;   // nur waehrend des Neuaufbaus: Layouts der alten Abschnitte nach Blocknummer
    quint64 m_lageNr = 0;
    QHash<const QTextTable*, Tabelle> m_tabellen;
    int m_ankerPos = -1;       // Zeichen, dessen Zeile oben in der Vorschau bei m_ankerY steht
    qreal m_ankerY = 0;
    qreal m_ankerTop = 0;      // Rollstand beim Setzen: erst wer rollt, verlegt den Anker
    qreal m_vorschauDw = 0;
    qreal m_gezeichnetDw = 0;
    bool m_vorschauFaellig = false;
    QPointer<MarkdownView> m_view;
    QPointer<QQuickItem> m_text;
    QList<QMetaObject::Connection> m_conns;
    QList<QMetaObject::Connection> m_textConns;
    qreal m_top = 0;
    qreal m_height = 0;
    qreal m_von = 0;
    qreal m_bis = -1;
    int m_moves = 0;
    int m_revision = -1;          // Dokument, aus dem die Liste stammt
    int m_stand = 0;              // erhoeht, wenn gebaute Teile nicht mehr taugen: neue Lage oder Farben
    QList<Stueck> m_bloecke;
    QList<QTextFrame*> m_rahmen;  // Rahmen mit Hintergrund: Linien, Zitate, Details
    QList<std::pair<QRectF, QColor>> m_flaechen;
    qreal m_dichte = 1;
    QPointF m_schub;
    QList<QMetaObject::Connection> m_kette;   // Lage aller Vorfahren: der Teiler verschiebt die rechte Haelfte
    QColor m_boxFill, m_boxHead, m_boxLine, m_boxText;
    QFont m_boxFont;
    bool m_koepfeNeu = true;                  // Kaesten liegen anders oder sehen anders aus, auch je Schritt der Vorschau
    int m_selVon = 0;
    int m_selBis = 0;
    QColor m_selFarbe;
    int m_renderType = 0;
    //  Zug nach einfachem Druck: nur dann waehlt die Ansicht die Stelle selbst; Wort- und Absatzzug bleiben bei Qt.
    bool m_zug = false;
    QElapsedTimer m_doppel;
    QList<int> m_neu;             // Bloecke, deren gebauter Teil nicht mehr taugt; leer bis zum ersten Haken

    QThreadPool m_malPool;
    std::shared_ptr<std::atomic<bool>> m_malStopp = std::make_shared<std::atomic<bool>>(false);
    MalStand m_mal;

    //  Zoom per Rad: Diagramm, Diagrammpunkt unter dem Zeiger und Zeiger der letzten Rastung.
    int m_radDiagramm = -1;
    int m_radWaechst = -1;     // Diagramm, dessen Kasten nach dem naechsten Bild eine neue Hoehe bekommt
    QMetaObject::Connection m_radBild;
    QPointF m_radPunkt, m_radZeiger;

    struct Kasten {
        QRectF zeile, kasten;   // Platz im Text und gezeigter Kasten, Ansichtslage
        qreal grund = 0;
        qreal anteil() const { return zeile.width() / kasten.width(); }
    };
    int m_ziehDiagramm = -1;
    Kasten m_ziehKasten;
    QPointF m_ziehPunkt;

    QTextBlock kaestchenBei(QPointF p) const;
    //  Das Diagramm unter `p`; -1 ohne.
    int diagrammBei(QPointF p, Kasten* kasten = nullptr, int nur = -1) const;
    qreal zeilenBreite(const md::DiagrammBild& d) const;
    qreal kastenHoehe(const md::DiagrammBild& d, const Kasten& k, qreal zoom) const;
    bool zugBeginnen(QPointF p);
    bool diagrammZiehen(QPointF p);
    bool diagrammSchieben(int i, const Kasten& k, QPointF p, qreal stufen, QPointF weg);
    void radRuhe();

    int naechsteStelle(QPointF p) const;
    void follow(bool erzwungen);
    void sammle(const md::RenderedDocument& doc);
    void rahmenLesen(const md::RenderedDocument& doc);
    void rastern();
    void ketteFolgen();
    void ursprungLesen();
    bool vorschau() const;
    void vorschauSammle(const md::RenderedDocument& doc);
    Abschnitt abschnitt(const md::RenderedDocument& doc, const QTextBlock& b, qreal dw);
    const Tabelle& tabelle(const QTextTable* t, qreal dw);
    Abschnitt tabellenZeile(const md::RenderedDocument& doc, const QTextTable* t, const Tabelle& tab, int zeile);
    Gebrochen brechen(const QTextBlock& b, bool zelle, qreal dw);
    void diagrammVorschau(const md::RenderedDocument& doc, Abschnitt& a, qreal dw);
    void ankerSetzen(const md::RenderedDocument& doc, qreal y, const UmbruchVorschau* bisher);
    qreal zeileOben(const md::RenderedDocument& doc, int pos) const;
};

}  // namespace mg::editor
