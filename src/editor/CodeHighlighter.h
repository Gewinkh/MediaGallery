#pragma once
#include "core/SearchPattern.h"
#include "editor/SyntaxPalette.h"

#include <QByteArray>
#include <QFont>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QSyntaxHighlighter>
#include <QVariantMap>
//  VOLLSTAENDIG einbinden, nicht vorwaerts deklarieren: Qts Metatyp-System
//  verlangt fuer einen Zeiger in einem Q_PROPERTY den fertigen Typ
//  („Pointer Meta Types must either point to fully-defined types").
#include <QQuickTextDocument>

#include <atomic>
#include <initializer_list>
#include <memory>

// Der Anschluss an Qts Dokumentmodell - alles Fachliche liegt GUI-frei daneben.
// highlightBlock faerbt nur geaenderte Bloecke; ein Tastendruck kostet genau einen,
// das volle Faerben ~5 us je Zeile. Eine Instanz je Kachel, kein Singleton.
namespace mg::editor {

//  Zeichnet die Schrift Zeilen bis U+02AF ohne HarfBuzz pixelgleich? Nur Festbreite, deren Schnitte und Rueckfaelle
//  keine Ligatur- und Kerning-Merkmale tragen und deren Probe in Glyphen und Lagen gleich ausfaellt; je Schrift gemerkt.
bool formungEntbehrlich(const QFont& schrift);
//  Fuehrt die Merkmalsliste des GSUB/GPOS-Tisches eines der Merkmale? Ein abgeschnittener Tisch zaehlt als ja.
bool hatMerkmal(const QByteArray& tisch, std::initializer_list<const char*> merkmale);

class Highlighter : public QSyntaxHighlighter {
    Q_OBJECT
public:
    //  Die Palette kommt als Wert: im Arbeitsfaden darf der Faerber den Controller nicht lesen.
    Highlighter(QTextDocument* doc, const SyntaxPalette& palette);

    void setLanguageId(const QString& id);
    void setPalette(const SyntaxPalette& p);
    QString languageId() const { return m_languageId; }
    //  Nach einem Schriftwechsel: faellt die Entscheidung ohne Formung anders aus, wird alles neu gefaerbt.
    Q_SLOT void schriftPruefen();

protected:
    void highlightBlock(const QString& text) override;

private:
    QString       m_languageId;
    SyntaxPalette m_palette;
    //  Fertige Formate je Token-Klasse: `QTextCharFormat` bei JEDEM Block neu
    //  zu bauen waere die teuerste Zeile des ganzen Wegs.
    QTextCharFormat m_formats[int(Tok::Count)];
    //  Dieselben mit PreferNoShaping, dazu eines fuer die Luecken: so formt Qt sichere Zeilen nicht bei jedem Umbruch neu.
    QTextCharFormat m_schlicht[int(Tok::Count)];
    QTextCharFormat m_grundSchlicht;
    QFont m_schrift;
    bool  m_geprueft = false;
    bool  m_ohneFormung = false;
    //  MG_EDITOR_SCHLICHT=0 formt jede Zeile wie vorher (Vergleichslaeufe).
    const bool m_schlichtErlaubt;
    void rebuildFormats();
    bool schriftErlaubt();
};

struct LadeUebergabe;
struct LadeAnker;

//  Die QML-Fassade. Haelt genau einen `Highlighter` und haengt ihn um, wenn
//  QML ein anderes Dokument setzt.
class CodeHighlighter : public QObject {
    Q_OBJECT
    //  Das `textDocument` einer QML-`TextArea`. Ohne das gibt es keinen Zugriff
    //  auf den Text - `TextArea` baut darauf auf.
    Q_PROPERTY(QQuickTextDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(QString path READ path WRITE setPath NOTIFY languageChanged)
    Q_PROPERTY(QString languageLabel READ languageLabel NOTIFY languageChanged)
    //  Faerbt ueberhaupt? Falsch bei unbekannter Endung - die Oberflaeche kann
    //  die Sprachanzeige dann weglassen.
    Q_PROPERTY(bool active READ active NOTIFY languageChanged)
    // Tabulatorbreite in ZEICHEN. Qts Vorgabe sind feste 80 px, bei 13-px-Monospace also
    // zehn Zeichen statt vier. Gerechnet wird an QTextDocument::defaultFont, nicht ueber
    // QMLs FontMetrics - das lag um ein Pixel daneben (11,438 gegen 12,438).
    Q_PROPERTY(int tabWidth READ tabWidth WRITE setTabWidth NOTIFY tabWidthChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    //  Zeilenzahl der Datei, die gerade ausgelegt wird (0 sonst), und ob sie Faltbereiche hat: Nummernspalte und
    //  Faltleiste stellen ihre Breite danach ein, bevor der Faden die Zeilen umbricht.
    Q_PROPERTY(int lineHint READ lineHint NOTIFY hintsChanged)
    Q_PROPERTY(bool foldHint READ foldHint NOTIFY hintsChanged)
    // Breiteste Zeile ohne Umbruch: mit dem gestuften Layout melden `implicitWidth` und `paintedWidth` nur die Textbreite.
    Q_PROPERTY(qreal naturalWidth READ naturalWidth NOTIFY naturalWidthChanged)
    // Ob das Dokument nach einer Breitenaenderung in Schritten auslegt; sonst haelt die Ansicht beim Ziehen die Breite.
    Q_PROPERTY(bool steppedLayout READ steppedLayout NOTIFY naturalWidthChanged)

public:
    explicit CodeHighlighter(QObject* parent = nullptr);
    ~CodeHighlighter() override;

    QQuickTextDocument* document() const { return m_quickDoc; }
    qreal naturalWidth() const;
    bool steppedLayout() const;
    void setDocument(QQuickTextDocument* d);

    QString path() const { return m_path; }
    void    setPath(const QString& p);

    QString languageLabel() const;
    bool    active() const;

    int  tabWidth() const { return m_tabWidth; }
    void setTabWidth(int zeichen);

    Q_INVOKABLE int columnAt(int position) const;

    // Lesen, Faerben und Auslegen im Arbeitsfaden: `setText` legte 20.000 Zeilen ueber eine Sekunde im GUI-Faden aus.
    // Danach `loaded`; QML haengt das Dokument mit `adoptLoaded` unter eigener Sperre ein (sonst gaelte es als geaendert).
    Q_INVOKABLE void loadFile(const QString& pathOrUrl);
    Q_INVOKABLE bool adoptLoaded();
    Q_INVOKABLE void cancelLoad();
    bool loading() const { return m_loading; }
    int  lineHint() const { return m_lineHint; }
    bool foldHint() const { return m_foldHint; }

    // Alles über `QTextDocument::find` - das Dokument kann das auf seiner eigenen Struktur statt auf einer Vollkopie.
    // Rückgabe `{ found, start, length, index, total }`; daraus baut die Leiste ihr "3 / 17". Die Suche läuft UM.
    Q_INVOKABLE QVariantMap findNext(const QString& needle, int from,
                                     bool caseSensitive, bool wholeWords,
                                     bool backward) const;
    Q_INVOKABLE int countMatches(const QString& needle, bool caseSensitive,
                                 bool wholeWords) const;
    Q_INVOKABLE QVariantMap replaceAndFind(const QString& needle,
                                           const QString& replacement, int from,
                                           bool caseSensitive, bool wholeWords);
    Q_INVOKABLE int replaceAll(const QString& needle, const QString& replacement,
                               bool caseSensitive, bool wholeWords);
    // Ersetzt `alt` an `pos` durch `neu` als EIN Schritt (eine Aenderung, ein Undo); falsch, wenn dort anderes steht.
    // Fuer Aenderungen, die schon in der Datei stehen (Haken der Markdown-Ansicht).
    Q_INVOKABLE bool replaceAt(int pos, const QString& alt, const QString& neu);

    Q_INVOKABLE bool usesRegex(const QString& needle) const;

signals:
    void documentChanged();
    void languageChanged();
    void tabWidthChanged();
    void loadingChanged();
    void hintsChanged();
    void naturalWidthChanged();
    // Alles unterhalb von `ab` (Dokumentkoordinaten) rueckte um `um`, weil die Auslegung die Schaetzung ersetzte.
    void layoutShifted(qreal ab, qreal um);
    void loaded(bool ok);

private:
    void neuAufbauen();
    void starten(const QString& pfad);
    void zeilenVorab(int generation, int zeilen);
    void hinweise(int generation, const std::shared_ptr<LadeUebergabe>& ueber, int zeilen, bool falten);
    void fertig(int generation, QTextDocument* doc, bool ok);
    void vorwaermen(int generation, QList<std::pair<QFont, QString>> vorrat);
    void waermeSchritt();
    void tabBreiteAnwenden();

    QQuickTextDocument* m_quickDoc = nullptr;
    //  Gehoert dem Dokument: faellt es beim Tausch, darf hier kein haengender Zeiger bleiben.
    QPointer<Highlighter> m_highlighter;
    QString             m_path;
    QString             m_languageId;
    int                 m_tabWidth = 0;  // 0 = nicht gesetzt, Qt-Vorgabe gilt

    std::shared_ptr<LadeAnker> m_anker;
    std::shared_ptr<std::atomic<bool>> m_abort;
    int m_generation = 0;
    bool m_loading = false;
    int  m_lineHint = 0;
    bool m_foldHint = false;
    std::unique_ptr<QTextDocument> m_fertig;
    //  Das zuletzt eingehaengte: die TextEdit gibt ein uebergebenes Dokument beim naechsten Tausch nicht frei.
    QPointer<QTextDocument> m_eingehaengt;
    //  Je Schrift die Zeichen, deren Rueckfall der GUI-Faden noch nicht gesucht hat; abgearbeitet in kurzen Scheiben.
    QList<std::pair<QFont, QString>> m_waerme;
    bool m_waermeLaeuft = false;
};

}  // namespace mg::editor
