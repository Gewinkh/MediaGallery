#pragma once
#include "core/PdfVorschau.h"

#include <QColor>
#include <QFont>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QHash>
#include <QSet>

class QPdfDocument;
class PdfMediaHandler;
struct MediaAnnotation;

// Viewer-Hilfsdienste, die kein Property oder Modell sind: Textdatei lesen, extern
// oeffnen, PDF-Annotationen asynchron scannen. Kein QPdfDocument bleibt resident -
// nur die fertige Annotationsliste je Pfad landet in einem kleinen LRU.
class ViewerController : public QObject {
    Q_OBJECT
public:
    explicit ViewerController(QObject* parent = nullptr);
    ~ViewerController() override;

    //  Groessendeckel des Text-Editors. Groesseres wird NUR ANGELESEN - der
    //  Editor schaltet die Datei dann auf nur lesen (s. textFileTruncated).
    static constexpr qint64 kMaxTextBytes = 8 * 1024 * 1024;

    Q_INVOKABLE QString readTextFile(const QString& filePathOrUrl) const;
    //  Die eigene Ablage wird lesbar angezeigt, aber nie zurueckgeschrieben.
    Q_INVOKABLE bool    isStorageFile(const QString& filePathOrUrl) const;
    //  Dieselbe Datei als Hex-Auszug - fuer den, der die Bytes selbst sehen will.
    Q_INVOKABLE QString readStorageRaw(const QString& filePathOrUrl) const;
    //  Vor dem ersten Video: FFmpeg auf „nur Fehler" stellen (s. MediaLogs.h).
    //  Aus QML aufgerufen, weil dort entschieden wird, WANN ein Medium aufgeht.
    Q_INVOKABLE void    quietMediaLogs() const;
    //  Datei zu oder gewechselt: 2 s spaeter JS-Bereinigung und Heap zurueck (grosses Markdown liess sonst ~170 MB stehen).
    Q_INVOKABLE void    releaseLater();
    //  Ansichten zaehlen: 60 s nach dem Schliessen der letzten laufen die Caches ab (Szenengraph, unbenutzte QML-Typen).
    Q_INVOKABLE void    viewOpened();
    Q_INVOKABLE void    viewClosed();
    void expireCaches();
    bool expiryPending() const { return m_expireTimer.isActive(); }
    //  Beidatei statt Ordner-Ablage: beide nur lesbar, aber der Hinweis muss sagen, WO man sie aendert.
    Q_INVOKABLE bool    isEditNotesFile(const QString& filePathOrUrl) const;

    //  Groesser als der Deckel, liegt also nur der Anfang vor? QML sperrt dann das Schreiben.
    Q_INVOKABLE bool textFileTruncated(const QString& filePathOrUrl) const;

    // VERWEIGERT die Arbeit, wenn die Zieldatei größer als `kMaxTextBytes` ist: von so einer Datei liegt uns nur der
    // Anfang vor, ein Rückschreiben schnitte den Rest ab (gemessen: 9,86-MB-Log verlor 1,47 MB nach einem Tastendruck).
    //  Sieht die Datei nach einem DATEV-Buchungsstapel aus? Entschieden wird am
    //  INHALT: dieselbe Datei wird als .csv UND als .txt ausgeliefert.
    Q_INVOKABLE bool isDatevFile(const QString& filePathOrUrl) const;

    //  Entschieden an der Endung: eine `.txt` bleibt Text, sonst ginge ein Logfile mit Semikolons als Tabelle auf.
    Q_INVOKABLE bool isTableFile(const QString& filePathOrUrl) const;

    Q_INVOKABLE bool writeTextFile(const QString& filePathOrUrl, const QString& content) const;

    Q_INVOKABLE bool openExternally(const QString& filePathOrUrl) const;

    Q_INVOKABLE void requestPdfAnnotations(const QString& filePathOrUrl);
    Q_INVOKABLE bool loadPdfDocument(QObject* pdfDocument, const QString& filePathOrUrl);
    Q_INVOKABLE void retirePdfDocument(QObject* pdfDocument);
    // Dieselbe PDF unter neuem Namen: gelesene Anmerkungen und Sprünge ziehen mit; unter dem alten Namen kann bald eine
    // andere Datei liegen.
    Q_INVOKABLE void renamedPdfDocument(QObject* pdfDocument, const QString& from, const QString& to);
    Q_INVOKABLE void requestPdfPageLinks(const QString& filePathOrUrl, int page);

    // Schreibt content als PDF neben die Quelle; die Quelldatei bleibt unangetastet.
    // content kommt AUS DEM EDITOR, nicht von Platte - erneutes Einlesen verloere
    // ungespeicherte Aenderungen. tabWidth in Zeichen, damit Druck und Schirm gleich sind.
    //  `native` faerbt wie der Editor: Flaeche, Grundfarbe und Syntax kommen aus
    //  dessen Profil, `textColor` gilt dann nicht. Ohne `native` bleibt es beim
    //  bisherigen Weg - EINE Farbe auf weissem Papier, fuer Ausdrucke.
    Q_INVOKABLE void exportTextToPdf(const QString& filePathOrUrl, const QString& content,
                                     const QColor& textColor = QColor(Qt::black),
                                     int tabWidth = 4,
                                     bool native = false,
                                     bool landscape = false, int firstPage = 1, int lastPage = 0,
                                     const QList<int>& pages = {});
    //  Nur zaehlen, fuer den Seitenbereich im Export-Fenster -> `textPdfPagesCounted`.
    Q_INVOKABLE void countTextPdfPages(const QString& filePathOrUrl, const QString& content,
                                       int tabWidth, bool native, bool landscape);
    //  Das ganze PDF als Vorschau-Datei -> `textPdfPreviewReady`. `token` ist die anfragende Flaeche: es gibt
    //  EINEN Viewer fuer alle Textflaechen, und jede haelt ihre eigene Vorschau.
    Q_INVOKABLE void previewTextPdf(const QString& token, const QString& filePathOrUrl, const QString& content,
                                    int tabWidth, bool native, bool landscape);
    Q_INVOKABLE void dropTextPdfPreview(const QString& token);

    //  Aus der Galerie: je Datei ein PDF daneben (Text, Markdown, Tabelle; DATEV und Ablage nicht).
    //  `tableFont` ist die Zellschrift der Tabellenansicht.
    Q_INVOKABLE bool canExportPdf(const QString& filePathOrUrl) const;
    //  Nur nach dem Dateityp, ohne eine Datei zu oeffnen - fuer die Zahl im Dialog einer grossen Auswahl.
    Q_INVOKABLE QStringList pdfCandidates(const QStringList& paths) const;
    Q_INVOKABLE void exportFilesToPdf(const QStringList& paths, bool native, bool landscape,
                                      const QFont& tableFont);


    // Intern (vom Worker-Thread per QueuedConnection aufgerufen)
    //  Nimmt das Scan-Ergebnis auf dem GUI-Thread entgegen: Cache pflegen,
    //  Temp-Dateien vormerken, Signal feuern. NICHT direkt aus QML aufrufen.
    void applyScanResult(const QString& path, const QVariantList& anns,
                         const QStringList& tempFiles);
    void applyPageLinks(const QString& path, const QHash<int, QVariantList>& links);

signals:
    void pdfAnnotationsReady(const QString& path, const QVariantList& annotations);
    void pdfPageLinksReady(const QString& path, int page, const QVariantList& links);

    void textPdfExportFinished(bool ok, const QString& target, const QString& error);
    void textPdfPagesCounted(int pages);
    void textPdfPreviewReady(const QString& token, const QString& path, int pages);
    void filesPdfExportFinished(int written, int failed, const QString& lastTarget);

private:
    void touchCache(const QString& path);
    void insertIntoCache(const QString& path, const QVariantList& anns);
    QVariantList withPageLinks(const QString& path, QVariantList anns) const;

    static constexpr int kMaxCachedPdfs = 16;

    QHash<QString, QVariantList> m_annCache;        // Pfad -> fertige Annotation-Liste
    QStringList                  m_cacheOrder;      // LRU-Reihenfolge (alt -> neu)
    QSet<QString>                m_inFlight;        // laufende Scans (Dedup)
    QHash<QString, QHash<int, QVariantList>> m_pageLinks;   // Pfad -> Seite -> interne Spruenge
    QHash<QString, QSet<int>>    m_linksRequested;
    QHash<QString, QList<int>>   m_linkQueue;       // noch nicht gestartet, wartet auf m_linkTimer
    QTimer                       m_linkTimer;
    QTimer                       m_trimTimer;
    QTimer                       m_expireTimer;
    int                          m_openViews = 0;
    QThreadPool                  m_linkPool;
    QStringList                  m_sessionTempFiles;// extrahierte Medien (Cleanup bei Exit)

    //  Export und Zaehlen in EINEM Faden: beide legen ganze Dokumente aus.
    QThreadPool                  m_pdfPool;
    std::shared_ptr<std::atomic<bool>> m_pdfAbbruch = std::make_shared<std::atomic<bool>>(false);
    int                          m_textZaehlGen = 0;
    struct TextVorschau { mg::PdfVorschau datei; int gen = 0; };
    QHash<QString, std::shared_ptr<TextVorschau>> m_textVorschau;
    void startPdf(std::function<void()> arbeit);
};
