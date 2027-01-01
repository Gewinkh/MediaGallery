#include "editor/MarkdownView.h"

#include "core/AppSettings.h"
#include "core/LayoutMotion.h"
#include "core/OpenDocuments.h"
#include "core/PathUtils.h"
#include "core/Strings.h"
#include "core/TextEncoding.h"
#include "editor/EditorController.h"
#include "editor/MarkdownRaster.h"
#include "editor/MarkdownRender.h"
#include "editor/TextPdfExporter.h"

#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QInputMethod>
#include <QRunnable>
#include <QTextBlock>
#include <QQuickItem>
#include <QQuickWindow>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QRawFont>
#include <QMetaMethod>
#include <QMouseEvent>
#include <QPainter>
#include <QtMath>
#include <cmath>
#include <cstring>
#include <limits>
#include <QStyleHints>
#include <QSGImageNode>
#include <QSGRectangleNode>
#include <QSGTextNode>
#include <QSGTransformNode>
#include <QSGTexture>
#include <QTextCursor>
#include <QTextLayout>
#include <QTextList>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextTable>
#include <QThread>
#include <QUrl>
#include <algorithm>
#include <functional>
#include <tuple>

namespace mg::editor {
namespace {

constexpr qint64 kMaxBytes = 8LL * 1024 * 1024;   // derselbe Deckel wie im Texteditor
constexpr int kFontPx = 15;
// Mitschnitt jedes Einhaengens - fuer Darstellungsfehler, die nur in der laufenden App auftreten.
const bool kLog = qEnvironmentVariableIntValue("MG_LOG_MD") == 1;

struct Result {
    md::RenderedDocument* doc = nullptr;
    QString text;
    bool ok = true;
    bool truncated = false;
    QList<std::pair<QFont, QString>> waerme;
    // Kommt das Ergebnis nie an (Kachel geschlossen), faellt das Dokument hier - im GUI-Faden, dem es gehoert.
    ~Result() { delete doc; }
};

class RenderTask : public QRunnable {
public:
    RenderTask(QObject* owner, QString path, QString text, bool readFile, md::RenderStyle style, md::LayoutVorgabe vorgabe,
               qreal tocBreite, std::shared_ptr<std::atomic<bool>> abort,
               std::function<void(std::shared_ptr<Result>)> back)
        : m_owner(owner), m_target(owner->thread()), m_path(std::move(path)), m_text(std::move(text)),
          m_readFile(readFile), m_style(std::move(style)), m_vorgabe(vorgabe), m_tocBreite(tocBreite),
          m_abort(std::move(abort)), m_back(std::move(back)) {
        setAutoDelete(true);
    }

    void run() override {
        auto r = std::make_shared<Result>();
        if (m_readFile) {
            QFile f(m_path);
            if (!f.open(QIODevice::ReadOnly)) {
                r->ok = false;
            } else {
                const QByteArray roh = f.read(kMaxBytes);
                r->truncated = f.size() > kMaxBytes;
                r->text = mg::decodeUnknownText(roh);
            }
        } else {
            r->text = std::move(m_text);
        }
        if (m_abort->load()) return;
        if (r->ok) {
            const md::Document doc = md::parseDatei(m_path, r->text);
            if (m_abort->load()) return;
            md::RenderedDocument* d = md::buildDocument(doc, m_style, m_abort.get());
            if (m_tocBreite > 0 && md::hatVerzeichnis(*d)) m_vorgabe.width = m_tocBreite;
            md::layoutDocument(*d, m_vorgabe, m_abort.get());
            if (m_abort->load()) {
                delete d;
                return;
            }
            r->waerme = md::rueckfallZeichen(*d);
            d->moveToThread(m_target);
            r->doc = d;
        }
        auto back = m_back;
        QMetaObject::invokeMethod(m_owner, [back, r] { back(r); }, Qt::QueuedConnection);
    }

private:
    QObject* m_owner;
    QThread* m_target;
    QString m_path;
    QString m_text;
    bool m_readFile;
    md::RenderStyle m_style;
    md::LayoutVorgabe m_vorgabe;
    qreal m_tocBreite;
    std::shared_ptr<std::atomic<bool>> m_abort;
    std::function<void(std::shared_ptr<Result>)> m_back;
};

bool leer(QChar c) { return c == u' ' || c == u'\t'; }

// Stelle des Zustandszeichens in `[ ]`/`[x]` einer Listenzeile (auch in Zitaten und `- - [ ]`), sonst -1. Alles davor
// ist ASCII: dieselbe Stelle gilt im Rohtext und in den Bytes der Datei.
qsizetype aufgabenStelle(QStringView z) {
    const qsizetype n = z.size();
    qsizetype i = 0;
    while (i < n && leer(z[i])) ++i;
    while (i < n && z[i] == u'>') {
        ++i;
        while (i < n && leer(z[i])) ++i;
    }
    bool marke = false;
    for (;;) {
        qsizetype j = i;
        if (j < n && (z[j] == u'-' || z[j] == u'*' || z[j] == u'+')) {
            ++j;
        } else {
            while (j < n && j - i < 9 && z[j] >= u'0' && z[j] <= u'9') ++j;
            if (j == i || j >= n || (z[j] != u'.' && z[j] != u')')) break;
            ++j;
        }
        if (j >= n || !leer(z[j])) break;
        i = j;
        while (i < n && leer(z[i])) ++i;
        marke = true;
    }
    if (!marke || i + 2 >= n || z[i] != u'[' || z[i + 2] != u']') return -1;
    const QChar c = z[i + 1];
    if (c != u' ' && c != u'x' && c != u'X') return -1;
    return i + 3 == n || leer(z[i + 3]) ? i + 1 : -1;
}

// Schreibt das eine Zeichen an seiner Stelle in die Datei, statt sie neu zu schreiben: kein Umbenennen (die Galerie
// liest den Ordner nicht neu), Kodierung und Zeilenenden bleiben. Nur wenn die Zeile dort noch `soll` lautet.
class AufgabeSchreiben : public QRunnable {
public:
    AufgabeSchreiben(QObject* owner, QString path, int zeile, QString soll, qsizetype stelle, char neu,
                     std::function<void(bool)> back)
        : m_owner(owner), m_path(std::move(path)), m_zeile(zeile), m_soll(std::move(soll)), m_stelle(stelle),
          m_zeichen(neu), m_back(std::move(back)), m_writing(mg::OpenDocument::writing(m_path)) {
        setAutoDelete(true);
    }

    void run() override {
        const bool ok = schreibe();
        auto back = m_back;
        QMetaObject::invokeMethod(m_owner, [back, ok] { back(ok); }, Qt::QueuedConnection);
    }

private:
    bool schreibe() const {
        QFile f(m_path);
        if (!f.open(QIODevice::ReadWrite)) return false;
        qint64 anfang = 0;
        int zeile = 0;
        QByteArray puffer(64 * 1024, Qt::Uninitialized);
        while (zeile < m_zeile) {
            const qint64 n = f.read(puffer.data(), puffer.size());
            if (n <= 0) return false;
            const char* p = puffer.constData();
            const char* e = p + n;
            while (zeile < m_zeile && (p = static_cast<const char*>(std::memchr(p, '\n', e - p)))) {
                ++p;
                ++zeile;
            }
            anfang = zeile == m_zeile ? f.pos() - (e - p) : f.pos();
        }
        if (!f.seek(anfang)) return false;
        QByteArray z = f.readLine(kMaxBytes);
        while (z.endsWith('\n') || z.endsWith('\r')) z.chop(1);
        const qsizetype bom = m_zeile == 0 && z.startsWith("\xEF\xBB\xBF") ? 3 : 0;
        const qsizetype k = bom + m_stelle;
        if (k >= z.size() || z[k] != m_soll[m_stelle].toLatin1() || mg::decodeUnknownText(z) != m_soll) return false;
        return f.seek(anfang + k) && f.write(&m_zeichen, 1) == 1 && f.flush();
    }

    QObject* m_owner;
    QString m_path;
    int m_zeile;
    QString m_soll;
    qsizetype m_stelle;
    char m_zeichen;
    std::function<void(bool)> m_back;
    std::shared_ptr<void> m_writing;
};

}  // namespace

int MarkdownCodeBoxes::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : m_end - m_first; }

QVariant MarkdownCodeBoxes::data(const QModelIndex& index, int role) const {
    const int i = m_first + index.row();
    if (!index.isValid() || i < m_first || i >= m_end) return {};
    const Box& b = m_boxes[i];
    switch (role) {
    case IndexRole:    return i;
    case XRole:        return b.rect.x();
    case YRole:        return b.rect.y();
    case WidthRole:    return b.rect.width();
    case HeaderRole:   return md::kCodeHeader;
    default:           return {};
    }
}

QHash<int, QByteArray> MarkdownCodeBoxes::roleNames() const {
    return {{IndexRole, "boxIndex"}, {XRole, "boxX"}, {YRole, "boxY"}, {WidthRole, "boxWidth"},
            {HeaderRole, "boxHeader"}};
}

//  Beide Kanten wachsen mit dem Index: die Kaesten stehen in Dokumentreihenfolge und ueberlappen nicht. Der Saum baut
//  einen Kasten, bevor er ins Bild rollt.
std::pair<int, int> MarkdownCodeBoxes::fenster() const {
    constexpr qreal kSaum = 200;
    const qreal oben = m_top - kSaum;
    const qreal unten = m_top + m_height + kSaum;
    const auto anfang = std::partition_point(m_boxes.cbegin(), m_boxes.cend(),
                                             [&](const Box& b) { return b.rect.bottom() <= oben; });
    const auto ende = std::partition_point(anfang, m_boxes.cend(), [&](const Box& b) { return b.rect.top() < unten; });
    return {int(anfang - m_boxes.cbegin()), int(ende - m_boxes.cbegin())};
}

void MarkdownCodeBoxes::geheZu(int first, int end) {
    const md::FensterWechsel w = md::fensterWechsel(m_first, m_end, first, end);
    if (w.vorneWeg > 0) {
        beginRemoveRows({}, 0, w.vorneWeg - 1);
        m_first += w.vorneWeg;
        endRemoveRows();
    }
    if (w.hintenWeg > 0) {
        beginRemoveRows({}, rowCount() - w.hintenWeg, rowCount() - 1);
        m_end -= w.hintenWeg;
        endRemoveRows();
    }
    if (w.springe) m_first = m_end = first;
    if (w.vorneNeu > 0) {
        beginInsertRows({}, 0, w.vorneNeu - 1);
        m_first -= w.vorneNeu;
        endInsertRows();
    }
    if (w.hintenNeu > 0) {
        beginInsertRows({}, rowCount(), rowCount() + w.hintenNeu - 1);
        m_end += w.hintenNeu;
        endInsertRows();
    }
}

void MarkdownCodeBoxes::setBoxes(QList<Box> boxes, bool neu) {
    if (neu) {
        beginResetModel();
        m_boxes = std::move(boxes);
        std::tie(m_first, m_end) = fenster();
        endResetModel();
        return;
    }
    m_boxes = std::move(boxes);
    const auto [first, end] = fenster();
    geheZu(first, end);
    if (rowCount() > 0) emit dataChanged(index(0), index(rowCount() - 1));
}

void MarkdownCodeBoxes::setViewport(qreal top, qreal height) {
    m_top = top;
    m_height = height;
    const auto [first, end] = fenster();
    geheZu(first, end);
}

qreal UmbruchVorschau::umrechnen(qreal y, bool zur) const {
    if (stufen.isEmpty()) return y;
    const auto von = [zur](const Stufe& s) { return zur ? s.neuOben : s.altOben; };
    const auto it = std::upper_bound(stufen.cbegin(), stufen.cend(), y,
                                     [&](qreal v, const Stufe& s) { return v < von(s); });
    if (it == stufen.cbegin()) {
        const Stufe& s = stufen.first();
        return zur ? y - s.neuOben + s.altOben : y + s.neuOben - s.altOben;
    }
    const Stufe& s = *std::prev(it);
    const qreal ao = zur ? s.neuOben : s.altOben, au = zur ? s.neuUnten : s.altUnten;
    const qreal no = zur ? s.altOben : s.neuOben, nu = zur ? s.altUnten : s.neuUnten;
    if (y <= au) return au > ao ? no + (y - ao) * (nu - no) / (au - ao) : no;
    return y + nu - au;
}

QRectF UmbruchVorschau::abbilden(const QRectF& r, bool mitBreite) const {
    const qreal oben = abbilden(r.top());
    return QRectF(r.left(), oben, r.width() + (mitBreite ? dw : 0), abbilden(r.bottom()) - oben);
}

MarkdownView::MarkdownView(QObject* parent) : QObject(parent) {
    m_pool.setMaxThreadCount(1);
    //  Jeder Faden haelt eigene Schriften samt Formungstabellen: sie gehen mit ihm, nicht erst nach Qts 30 s.
    m_pool.setExpiryTimeout(0);
    m_pdfPool.setMaxThreadCount(1);
    m_pdfPool.setExpiryTimeout(0);
    connect(&AppSettings::instance(), &AppSettings::languageChanged, this, [this] { start(false); });
    connect(&AppSettings::instance(), &AppSettings::markdownTablesChanged, this, [this] { start(false); });
    connect(&AppSettings::instance(), &AppSettings::markdownDiagramsChanged, this, [this] { start(false); });
    if (EditorController* c = activeController())
        connect(c, &EditorController::paletteChanged, this, [this] { start(false); });
}

MarkdownView::~MarkdownView() {
    if (m_abort) m_abort->store(true);
    m_pdfAbort->store(true);
    for (const auto& stopp : {m_zaehlStopp, m_vorschauStopp})
        if (stopp) stopp->store(true);
    m_pool.waitForDone();
    m_pdfPool.waitForDone();
}

void MarkdownView::setSource(const QString& pathOrUrl) {
    const QString pfad = mg::toLocalPath(pathOrUrl);
    if (pfad == m_source) return;
    m_source = pfad;
    m_text.clear();
    m_textValid = false;
    m_flipped.clear();
    m_diagrammSichten.clear();
    m_truncated = false;
    m_failed = false;
    emit sourceChanged();
    if (pfad.isEmpty()) {
        //  Die Kachel wird freigegeben: der Inhalt geht sofort, nicht erst mit der naechsten Datei.
        //  Erst die Griffe in die Bloecke loslassen: `clear` meldet eine neue Groesse, und die fragt nach den Kaesten.
        m_ready = false;
        updateBoxes(true);
        if (m_ownDoc) {
            m_ownDoc->codeBoxes.clear();
            m_ownDoc->tables.clear();
            m_ownDoc->headings.clear();
            m_ownDoc->diagramme.clear();
            m_ownDoc->clear();
        }
        ++m_vorschauGen;
        m_vorschau.leere();
        emit decorationsChanged();
    }
    start(true);
}

bool MarkdownView::startRename() { return m_ready && m_textValid && !m_busy; }

void MarkdownView::endRename(const QString& path) {
    if (path.isEmpty() || path == m_source) return;
    m_source = path;
    emit sourceChanged();
}

void MarkdownView::setDocument(QQuickTextDocument* d) {
    if (d == m_quickDoc) return;
    m_quickDoc = d;
    m_ownDoc = nullptr;
    emit documentChanged();
    start(!m_textValid);
}

void MarkdownView::reload() { start(true); }

void MarkdownView::setTargetWidth(qreal w) {
    if (w == m_targetWidth) return;
    m_targetWidth = w;
    emit targetWidthChanged();
}

void MarkdownView::setTocTargetWidth(qreal w) {
    if (w == m_tocTargetWidth) return;
    m_tocTargetWidth = w;
    emit targetWidthChanged();
}

void MarkdownView::setDiagramWidth(qreal w) {
    if (w == m_diagramWidth) return;
    m_diagramWidth = w;
    emit diagramWidthChanged();
}

void MarkdownView::setLayoutWidth(qreal w) {
    if (w == m_layoutWidth) return;
    m_layoutWidth = w;
    emit layoutWidthChanged();
}

void MarkdownView::relayout() {
    if (m_ready && !m_source.isEmpty()) start(false);
}

void MarkdownView::setUmbruch(UmbruchVorschau u) {
    if (u.stufen.isEmpty() && m_umbruch.stufen.isEmpty()) return;
    m_umbruch = std::move(u);
    kaestenAbbilden(false);
    emit umbruchChanged();
}

void MarkdownView::toggleDetails(int id) {
    if (!m_flipped.remove(id)) m_flipped.insert(id);
    start(false);
}

bool MarkdownView::toggleTask(const QTextBlock& block) {
    md::RenderedDocument* d = m_ownDoc;
    if (!d || !m_ready || !m_textValid || block.document() != d || !block.textList()) return false;
    if (block.blockFormat().marker() == QTextBlockFormat::MarkerType::NoMarker) return false;
    const bool erledigt = taskDone(block);
    //  `- - [ ]`: der aeussere Punkt traegt dieselbe Zeile ein. Dass dort ein Kaestchen im selben Zustand steht, prueft
    //  der Rohtext unten.
    const int zeile = md::sourceLineAt(*d, block.position());
    if (zeile < 0) return false;
    qsizetype anfang = 0;
    for (int k = 0; k < zeile; ++k) {
        anfang = m_text.indexOf(u'\n', anfang);
        if (anfang < 0) return false;
        ++anfang;
    }
    qsizetype ende = m_text.indexOf(u'\n', anfang);
    if (ende < 0) ende = m_text.size();
    if (ende > anfang && m_text[ende - 1] == u'\r') --ende;
    const QString soll = m_text.mid(anfang, ende - anfang);
    const qsizetype stelle = aufgabenStelle(soll);
    if (stelle < 0 || (soll[stelle] != u' ') != erledigt) return false;
    const char neu = erledigt ? ' ' : 'x';
    m_text[anfang + stelle] = QLatin1Char(neu);
    QPointer<MarkdownView> self(this);
    m_pool.start(new AufgabeSchreiben(this, m_source, zeile, soll, stelle, neu, [self, zeile, stelle, neu](bool ok) {
        if (!self) return;
        if (ok) {
            emit self->sourceWritten(zeile, int(stelle), QString(QLatin1Char(neu)));
            return;
        }
        //  Schreibgeschuetzt oder von aussen geaendert: die Ansicht zeigt wieder, was in der Datei steht.
        qWarning("[md] Aufgabe nicht geschrieben: %s", qPrintable(self->m_source));
        self->start(true);
    }));
    //  Laeuft schon ein Neuaufbau, stammt er aus dem alten Text.
    if (m_busy) {
        start(false);
        return true;
    }
    QTextBlock b = block;
    b.setUserState(b.userState() == 1 ? -1 : 1);
    emit blockChanged(block.blockNumber());
    return true;
}

void MarkdownView::start(bool readFile) {
    if (m_abort) m_abort->store(true);
    ++m_generation;
    if (m_source.isEmpty() || !m_quickDoc) {
        if (m_busy) {
            m_busy = false;
            emit stateChanged();
        }
        return;
    }
    if (!m_textValid) readFile = true;

    md::RenderStyle st = renderStyle();
    st.qtTableLines = false;
    //  Auf jedem Backend selbst: Qts Textknoten malte die Toenung von Inline-Code ueber die Markierung.
    st.eigeneToenung = s_toenungTest != 0;

    m_abort = std::make_shared<std::atomic<bool>>(false);
    m_busy = true;
    emit stateChanged();
    const int gen = m_generation;
    auto* self = this;
    //  Stand von jetzt: stimmen Breite und Option beim Einhaengen noch, legt die TextEdit nichts mehr aus.
    md::LayoutVorgabe vorgabe;
    if (const auto* edit = qobject_cast<QQuickItem*>(m_quickDoc->parent()))
        vorgabe.width = m_targetWidth > 0 ? m_targetWidth : edit->width();
    vorgabe.option = m_quickDoc->textDocument()->defaultTextOption();
    vorgabe.ohneRichtung = QGuiApplication::inputMethod()->inputDirection();
    for (auto it = m_diagrammSichten.cbegin(); it != m_diagrammSichten.cend(); ++it)
        if (it->zoom != 1) vorgabe.diagrammZoom.insert(it.key(), it->zoom);
    if (kLog) qInfo("[md] start lesen=%d gen=%d breite=%.0f %s", int(readFile), m_generation, vorgabe.width, qPrintable(m_source));
    m_pool.start(new RenderTask(this, m_source, readFile ? QString() : m_text, readFile, std::move(st), vorgabe,
                                m_tocTargetWidth, m_abort,
                                [self, gen, readFile](std::shared_ptr<Result> r) {
                                    self->adopt(std::exchange(r->doc, nullptr), gen, r->text, readFile, r->ok,
                                                r->truncated);
                                    if (gen != self->m_generation || r->waerme.isEmpty()) return;
                                    self->m_waerme = std::move(r->waerme);
                                    if (!self->m_waermeLaeuft) self->waermeSchritt();
                                }));
}

void MarkdownView::waermeSchritt() {
    m_waermeLaeuft = md::rueckfallWaermen(m_waerme, 4);
    if (m_waermeLaeuft) QMetaObject::invokeMethod(this, &MarkdownView::waermeSchritt, Qt::QueuedConnection);
}

md::RenderStyle MarkdownView::renderStyle() const { return styleFor(m_source, m_flipped); }

md::RenderStyle MarkdownView::styleFor(const QString& source, const QSet<int>& flipped) {
    md::RenderStyle st;
    st.body = QGuiApplication::font();
    st.body.setPixelSize(kFontPx);
    //  Latein aus der Festbreitenschrift, alles andere faellt je Zeichen auf die Familien der App zurueck.
    st.mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QStringList familien{st.mono.family()};
    familien += st.body.families().isEmpty() ? QStringList{st.body.family()} : st.body.families();
    st.mono.setFamilies(familien);
    st.mono.setPixelSize(kFontPx);
    st.palette = activeController() ? activeController()->palette() : paletteForProfile(EditorProfile::Nightfall);
    st.baseDir = QFileInfo(source).absolutePath();
    st.flipped = flipped;
    st.fullTables = AppSettings::instance().markdownTablesFull();
    st.diagramsCurved = AppSettings::instance().markdownDiagramsCurved();
    st.showLabel = Strings::get(StringKey::MarkdownDetailsShow);
    st.hideLabel = Strings::get(StringKey::MarkdownDetailsHide);
    return st;
}

QString MarkdownView::pdfTarget() const { return TextPdf::targetPathFor(m_source); }

void MarkdownView::countPdfPages(bool print, bool landscape) {
    md::PdfOptions o;
    o.print = print;
    o.landscape = landscape;
    runPdf(PdfArt::Zaehlen, QString(), o, ++m_countGeneration);
}

void MarkdownView::previewPdf(bool print, bool landscape) {
    const QString ziel = m_vorschau.neu();
    if (ziel.isEmpty()) return;
    md::PdfOptions o;
    o.print = print;
    o.landscape = landscape;
    runPdf(PdfArt::Vorschau, ziel, o, ++m_vorschauGen);
}

void MarkdownView::exportPdf(const QString& target, bool print, bool landscape, int firstPage, int lastPage,
                             const QList<int>& pages) {
    if (m_exporting || target.isEmpty() || !m_textValid) {
        QMetaObject::invokeMethod(this, [this, target] {
            emit pdfExportFinished(false, target, Strings::get(StringKey::MarkdownPdfNotReady));
        }, Qt::QueuedConnection);
        return;
    }
    m_exporting = true;
    emit exportingChanged();
    md::PdfOptions o;
    o.print = print;
    o.landscape = landscape;
    o.firstPage = firstPage;
    o.lastPage = lastPage;
    o.pages = pages;
    runPdf(PdfArt::Schreiben, mg::toLocalPath(target), o, 0);
}

// Zaehlen, Vorschau und Schreiben teilen sich den Faden: alle legen das Dokument aus, und zwei auf einmal
// kosteten nur RAM.
void MarkdownView::runPdf(PdfArt art, const QString& target, const md::PdfOptions& opt, int generation) {
    class PdfTask : public QRunnable {
    public:
        std::function<void()> work;
        void run() override { work(); }
    };
    auto* t = new PdfTask;
    t->setAutoDelete(true);
    QPointer<MarkdownView> self(this);
    //  Eine neuere Zaehlung oder Vorschau macht die laufende wertlos; im einen Faden wartete der Export sonst dahinter.
    std::shared_ptr<std::atomic<bool>> stopp = m_pdfAbort;
    if (art != PdfArt::Schreiben) {
        auto& juengste = art == PdfArt::Zaehlen ? m_zaehlStopp : m_vorschauStopp;
        if (juengste) juengste->store(true);
        juengste = std::make_shared<std::atomic<bool>>(false);
        stopp = juengste;
    }
    t->work = [self, art, text = m_text, quelle = m_source, st = renderStyle(), opt, target, generation, abort = m_pdfAbort,
               stopp] {
        QString err;
        const int seiten = md::writePdf(md::parseDatei(quelle, text), st, opt, target, &err, stopp.get());
        if (abort->load()) return;
        QMetaObject::invokeMethod(self, [self, art, seiten, err, target, generation] {
            if (!self) return;
            switch (art) {
            case PdfArt::Zaehlen:
                //  Nur die juengste Zaehlung zaehlt - der Dialog fragt bei jedem Umschalten neu.
                if (generation == self->m_countGeneration) emit self->pdfPagesCounted(seiten);
                return;
            case PdfArt::Vorschau:
                if (generation != self->m_vorschauGen || seiten <= 0) {
                    self->m_vorschau.verwerfe(target);
                    return;
                }
                self->m_vorschau.uebernehme(target);
                emit self->pdfPreviewReady(target, seiten);
                return;
            case PdfArt::Schreiben:
                self->m_exporting = false;
                emit self->exportingChanged();
                emit self->pdfExportFinished(seiten > 0, target, err);
                return;
            }
        }, Qt::QueuedConnection);
    };
    m_pdfPool.start(t);
}

void MarkdownView::adopt(md::RenderedDocument* doc, int generation, const QString& text, bool readFile, bool ok,
                         bool truncated) {
    if (generation != m_generation) {
        delete doc;
        return;
    }
    m_busy = false;
    m_failed = !ok;
    if (readFile) {
        m_text = text;
        m_textValid = ok;
        m_truncated = truncated;
    }
    if (doc && m_quickDoc) {
        //  Kind der TextEdit: sie raeumt es mit sich ab. Das eigene Dokument der TextEdit loescht Qt beim ersten
        //  Tausch selbst - geloescht wird hier nur ein zuvor uebergebenes.
        auto* edit = qobject_cast<QQuickItem*>(m_quickDoc->parent());
        doc->setParent(edit);
        md::RenderedDocument* alt = m_ownDoc;
        m_umbruch = {};
        //  Andere Breite als die TextEdit: sie bekommt die neue erst mit dem Platzhalter, sonst legte sie das alte Dokument
        //  dafuer aus.
        const qreal breite = doc->textWidth();
        if (edit && breite > 0 && edit->width() != breite) {
            m_haltHoehe = alt ? alt->size().height() : 0;
            emit haltHoeheChanged();
            if (!m_platzhalter) m_platzhalter = new QTextDocument(edit);
            m_quickDoc->setTextDocument(m_platzhalter);
        }
        if (breite > 0) setLayoutWidth(breite);
        m_quickDoc->setTextDocument(doc);
        if (m_haltHoehe > 0) {
            m_haltHoehe = 0;
            emit haltHoeheChanged();
        }
        m_ownDoc = doc;
        delete alt;
        m_ready = true;
        ++m_revision;
        connect(doc->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this, [this] {
            updateBoxes(false);
            emit decorationsChanged();
        });
        if (kLog) {
            const auto* edit = qobject_cast<QQuickItem*>(doc->parent());
            qInfo("[md] eingehaengt rev=%d zeichen=%d rahmen=%lld breite=%.1f textbreite=%.1f x=%.2f", m_revision,
                  doc->characterCount(), static_cast<long long>(doc->rootFrame()->childFrames().size()),
                  edit ? edit->width() : -1.0, doc->textWidth(), edit ? edit->x() : -1.0);
        }
        updateBoxes(true);
        emit decorationsChanged();
    } else {
        delete doc;
    }
    emit stateChanged();
}

QVariantList MarkdownView::codeBlocks() const {
    QVariantList out;
    if (!m_ownDoc || !m_ready) return out;
    for (const md::CodeBox& k : m_ownDoc->codeBoxes) {
        const QRectF r = md::codeBoxRect(*m_ownDoc, k);
        QVariantMap m;
        m.insert(QStringLiteral("x"), r.x());
        m.insert(QStringLiteral("y"), r.y());
        m.insert(QStringLiteral("width"), r.width());
        m.insert(QStringLiteral("height"), r.height());
        m.insert(QStringLiteral("language"), k.language);
        m.insert(QStringLiteral("header"), md::kCodeHeader);
        out << m;
    }
    return out;
}

void MarkdownView::updateBoxes(bool neu) {
    m_kaesten.clear();
    if (m_ownDoc && m_ready) {
        m_kaesten.reserve(m_ownDoc->codeBoxes.size());
        for (const md::CodeBox& k : m_ownDoc->codeBoxes) m_kaesten.append({md::codeBoxRect(*m_ownDoc, k), k.language});
    }
    kaestenAbbilden(neu);
    m_grids.clear();
    if (m_ownDoc && m_ready) {
        m_grids.reserve(m_ownDoc->tables.size());
        for (QTextTable* t : m_ownDoc->tables) m_grids.append(md::tableGrid(*m_ownDoc, t));
    }
    m_balken.clear();
    if (m_ownDoc && m_ready) {
        const QAbstractTextDocumentLayout* lay = m_ownDoc->documentLayout();
        m_balken.reserve(m_ownDoc->quotes.size());
        for (const md::QuoteFrame& q : m_ownDoc->quotes) {
            const QRectF r = lay->frameBoundingRect(q.frame);
            m_balken.append({r.left(), r.top(), r.bottom(), q.callout});
        }
    }
}

void MarkdownView::kaestenAbbilden(bool neu) {
    QList<MarkdownCodeBoxes::Box> boxes = m_kaesten;
    if (const UmbruchVorschau* u = umbruch())
        for (MarkdownCodeBoxes::Box& b : boxes) b.rect = u->abbilden(b.rect, true);
    m_boxes.setBoxes(std::move(boxes), neu);
}

QColor MarkdownView::tableLineColor() const { return m_ownDoc ? m_ownDoc->tableLine : QColor(); }

//  Das gewaehlte Backend samt Qts eigenem Rueckfall; graphicsApi() kennt nur RHI und meldete bei Software OpenGL.
bool MarkdownView::eigeneToenung() {
    return s_toenungTest >= 0 ? s_toenungTest == 1 : QQuickWindow::sceneGraphBackend() == u"software";
}

MarkdownGrid::MarkdownGrid(QQuickItem* parent) : QQuickItem(parent) { setFlag(ItemHasContents); }

void MarkdownGrid::setView(MarkdownView* v) {
    if (v == m_view) return;
    disconnect(m_conn);
    disconnect(m_connUmbruch);
    m_view = v;
    if (v) {
        m_conn = connect(v, &MarkdownView::decorationsChanged, this, [this] { rebuild(true); });
        m_connUmbruch = connect(v, &MarkdownView::umbruchChanged, this, [this] { rebuild(true); });
    }
    emit viewChanged();
    rebuild(true);
}

void MarkdownGrid::setViewTop(qreal v) {
    if (qFuzzyCompare(v, m_top)) return;
    m_top = v;
    emit viewportChanged();
    rebuild(false);
}

void MarkdownGrid::setViewHeight(qreal v) {
    if (qFuzzyCompare(v, m_height)) return;
    m_height = v;
    emit viewportChanged();
    rebuild(false);
}

//  Ein Fenster Vorlauf nach oben und unten: beim Rollen entsteht der Knoten nur alle paar Bildschirme neu.
void MarkdownGrid::rebuild(bool erzwungen) {
    if (!erzwungen && m_top >= m_von && m_top + m_height <= m_bis) return;
    const bool hatte = !m_lines.isEmpty() || !m_kopf.isEmpty() || !m_balken.isEmpty();
    m_von = m_top - m_height;
    m_bis = m_top + 2 * m_height;
    m_lines.clear();
    m_kopf.clear();
    m_balken.clear();
    if (m_view) {
        //  In der Vorschau jede Zeilenlinie einzeln abgebildet; fliessen die Spalten mit, kommen sie aus der Vorschau.
        const UmbruchVorschau* u = m_view->umbruch();
        const QList<md::TableGrid>& gitter = m_view->tableGrids();
        if (!u) {
            md::gridLines(gitter, m_von, m_bis, m_lines, &m_kopf);
        } else {
            const qreal von = u->zurueck(m_von), bis = u->zurueck(m_bis);
            QList<md::TableGrid> neu;
            for (qsizetype i = 0; i < gitter.size(); ++i) {
                const md::TableGrid& g = gitter[i];
                if (g.rows.isEmpty() || g.rows.last() + md::kTableLine <= von) continue;
                if (g.rows.first() >= bis) break;
                md::TableGrid n;
                n.slim = g.slim;
                n.rows.reserve(g.rows.size());
                for (const qreal y : g.rows) n.rows.append(u->abbilden(y));
                n.cols = u->spalten.value(int(i), g.cols);
                neu.append(std::move(n));
            }
            md::gridLines(neu, m_von, m_bis, m_lines, &m_kopf);
        }
        m_color = m_view->tableLineColor();
        for (const md::QuoteBar& q : m_view->quoteBars()) {
            const qreal oben = u ? u->abbilden(q.top) : q.top, unten = u ? u->abbilden(q.bottom) : q.bottom;
            if (oben >= m_bis) break;
            if (unten > m_von) m_balken.append({QRectF(q.x, oben, md::kQuoteBar, unten - oben), q.callout});
        }
        if (const md::RenderedDocument* d = m_view->shownDocument()) {
            m_kopfFarbe = d->tableHead;
            m_quoteColor = d->quoteLine;
            m_accent = d->accent;
        }
    }
    if (hatte || !m_lines.isEmpty() || !m_kopf.isEmpty() || !m_balken.isEmpty()) emit linesChanged();
    m_deckelFaellig = true;
    update();
}

void MarkdownGrid::itemChange(ItemChange change, const ItemChangeData& data) {
    QQuickItem::itemChange(change, data);
    if (change == ItemDevicePixelRatioHasChanged) update();
}

//  Rechteckknoten wie Qts eigene Raender: eigene Geometrie liesse der Software-Renderer still weg.
QSGNode* MarkdownGrid::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    if (!window()) {
        delete old;
        return nullptr;
    }
    //  Transformknoten: neue Kinder einer schlichten Wurzel zeichnete der Software-Renderer ohne die Lage des Items.
    QSGNode* oben = old;
    if (!oben) {
        oben = new QSGTransformNode;
        oben->appendChildNode(new QSGTransformNode);
        oben->appendChildNode(window()->createRectangleNode());
    }
    //  Durchsichtig und zuoberst: ist er neu, schluckt der Schaden des Software-Renderers alle Teile darunter als
    //  ein Rechteck. Sonst vereinte er hunderte Linien- und Glyphenrechtecke einzeln, quadratisch in ihrer Zahl.
    auto* deckel = static_cast<QSGRectangleNode*>(oben->lastChild());
    if (m_deckelFaellig) {
        m_deckelFaellig = false;
        const QQuickItem* inhalt = parentItem();
        deckel->setRect(QRectF(-x(), m_top, inhalt ? inhalt->width() : width(), m_height));
        deckel->setColor(Qt::transparent);
        deckel->markDirty(QSGNode::DirtyMaterial);
    }
    QSGNode* wurzel = oben->firstChild();
    const qreal d = window()->effectiveDevicePixelRatio();
    const auto alle = [&](const auto& dazu) {
        for (const QRectF& r : std::as_const(m_kopf)) dazu(raster::gitter(r, d), m_kopfFarbe);   // die Kopfflaeche unter den Linien
        for (const QRectF& r : std::as_const(m_lines)) dazu(raster::gitter(r, d), m_color);
        for (const auto& [r, hinweis] : std::as_const(m_balken)) dazu(raster::flaeche(r, d), hinweis ? m_accent : m_quoteColor);
    };
    QSGNode* k = wurzel->firstChild();
    const auto rest = [&] {
        while (k) {
            QSGNode* weiter = k->nextSibling();
            wurzel->removeChildNode(k);
            delete k;
            k = weiter;
        }
    };
    if (MarkdownView::eigeneToenung()) {
        rest();
        auto knoten = std::make_unique<raster::Flaechen>(window(), d);
        alle([&](const QRect& g, const QColor& farbe) { knoten->dazu(g, farbe); });
        if (!knoten->leer()) wurzel->appendChildNode(knoten.release());
        return oben;
    }
    if (k && k->type() == QSGNode::RenderNodeType) rest();
    alle([&](const QRect& g, const QColor& farbe) {
        auto* r = static_cast<QSGRectangleNode*>(k);
        if (r) k = r->nextSibling();
        else wurzel->appendChildNode(r = window()->createRectangleNode());
        r->setRect(raster::logisch(g, d));
        r->setColor(farbe);
    });
    rest();
    return oben;
}

const md::RenderedDocument* MarkdownView::shownDocument() const { return m_ready ? m_ownDoc.data() : nullptr; }

void MarkdownView::diagrammHoeheAnwenden(int i) {
    if (!m_ready || !m_ownDoc || i < 0 || i >= m_ownDoc->diagramme.size()) return;
    const QHash<int, qreal> zoom{{i, m_diagrammSichten.value(i).zoom}};
    md::diagrammeEinpassen(*m_ownDoc, m_ownDoc->textWidth(), 0, &zoom, i);
}

MarkdownViewport::MarkdownViewport(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents);
    //  Ein Faden fuer alle Diagramme; er haelt eigene Schriften und Glyphen, die eine Zoom- oder Zugfolge ueberdauern.
    m_malPool.setMaxThreadCount(1);
    m_malPool.setExpiryTimeout(2000);
    setFiltersChildMouseEvents(true);
    //  Nach dem Griff eines Diagramm-Zugs gehen Zug und Loslassen an die Ansicht; ohne Knopf stellte Qt sie nie zu.
    setAcceptedMouseButtons(Qt::LeftButton);
    connect(this, &MarkdownViewport::boxStyleChanged, this, [this] {
        m_koepfeNeu = true;
        update();
    });
    connect(&LayoutMotion::instance(), &LayoutMotion::movingChanged, this, [this](bool bewegt) {
        const md::RenderedDocument* d = m_view ? m_view->shownDocument() : nullptr;
        if (bewegt || !d || d->diagramme.isEmpty() || m_revision != m_view->revision()) return;
        for (const auto& g : d->diagramme) m_neu << g.block.blockNumber();
        update();
    });
}

//  Qts Treffer im Abstand zwischen Absaetzen oder im Kopf eines Code-Kastens springt an Anfang bzw. Ende eines Blocks,
//  bis zu eine Zeilenbreite neben die Maus. Hier zaehlt die naechste Zeile in den Bloecken um diesen Treffer.
int MarkdownViewport::naechsteStelle(QPointF p) const {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (!doc || m_revision != m_view->revision()) return -1;
    const QAbstractTextDocumentLayout* lay = doc->documentLayout();
    const QTextBlock mitte = doc->findBlock(qMax(0, lay->hitTest(p, Qt::FuzzyHit)));
    int beste = -1;
    qreal abstand = std::numeric_limits<qreal>::max();
    for (const QTextBlock& b : {mitte.previous(), mitte, mitte.next()}) {
        const QTextLayout* tl = b.isValid() && b.isVisible() ? b.layout() : nullptr;
        if (!tl) continue;
        const QRectF r = lay->blockBoundingRect(b);
        //  Waagrecht nur fuer Tabellenzellen nebeneinander; im Fluss sind alle Bloecke gleich breit.
        const qreal dx = p.x() < r.left() ? r.left() - p.x() : p.x() > r.right() ? p.x() - r.right() : 0;
        for (int i = 0; i < tl->lineCount(); ++i) {
            const QTextLine z = tl->lineAt(i);
            const qreal oben = r.top() + z.y();
            const qreal d = dx + (p.y() < oben ? oben - p.y() : qMax<qreal>(0, p.y() - oben - z.height()));
            if (d < abstand) {
                abstand = d;
                beste = b.position() + z.xToCursor(p.x() - r.left());
            }
        }
    }
    return beste;
}

//  Nur die gezeichneten Bloecke: ein Kaestchen ausserhalb des Fensters trifft niemand.
QTextBlock MarkdownViewport::kaestchenBei(QPointF p) const {
    if (!m_view || !m_view->shownDocument() || m_revision != m_view->revision()) return {};
    for (const Stueck& s : m_bloecke) {
        const QTextLayout* tl = s.tl ? s.tl : s.block.layout();
        if (!tl || tl->lineCount() == 0 || p.y() < s.pos.y() - 8 || p.y() > s.pos.y() + tl->lineAt(0).rect().bottom() + 8
            || !s.block.textList() || s.block.blockFormat().marker() == QTextBlockFormat::MarkerType::NoMarker)
            continue;
        const QRectF r = md::kaestchenLage(s.block, tl, s.pos);
        const qreal rand = r.width() * 0.3;
        if (r.adjusted(-rand, -rand, rand, rand).contains(p)) return s.block;
    }
    return {};
}

//  Wie `bild`: die Breite steht in der Zeile, die Hoehe folgt dem Seitenverhaeltnis des Platzhalters. Mit `nur` das
//  Diagramm dieser Nummer, wo immer `p` liegt.
int MarkdownViewport::diagrammBei(QPointF p, Kasten* kasten, int nur) const {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (!doc || doc->diagramme.isEmpty() || m_revision != m_view->revision()) return -1;
    //  Waehrend der Breitenvorschau ruht das Diagramm: sein Kasten im Dokument ist noch der alte.
    for (const Stueck& s : m_bloecke) {
        const QTextLayout* tl = s.tl ? s.tl : s.block.layout();
        if (!tl || tl->lineCount() == 0 || s.diagramm.grund > 0
            || (nur < 0 && (p.y() < s.pos.y() || p.y() > s.pos.y() + tl->boundingRect().bottom())))
            continue;
        for (int i = nur < 0 ? 0 : nur; i < (nur < 0 ? doc->diagramme.size() : std::min<int>(nur + 1, doc->diagramme.size()));
             ++i) {
            if (doc->diagramme[i].block != s.block) continue;
            const QTextImageFormat bf = s.block.begin().fragment().charFormat().toImageFormat();
            const QTextLine z = tl->lineForTextPosition(0);
            if (!bf.isValid() || bf.width() <= 0 || !z.isValid()) return -1;
            const qreal a = z.cursorToX(0), e = z.cursorToX(1);
            const qreal bw = std::abs(e - a), h = bf.height() * bw / bf.width();
            Kasten k;
            k.zeile = QRectF(s.pos.x() + std::min(a, e), s.pos.y() + z.y() + z.ascent() - h, bw, h);
            k.kasten = md::diagrammKasten(doc->diagramme[i], k.zeile, z.width(), m_view->diagrammSichten().value(i).zoom,
                                          m_view->diagramWidth());
            k.grund = md::diagrammGrund(bf, bw);
            if (nur < 0 && !k.kasten.contains(p)) return -1;
            if (kasten) *kasten = k;
            return i;
        }
    }
    return -1;
}

bool MarkdownViewport::diagrammRad(QPointF p, qreal stufen, qreal dx, qreal dy) {
    Kasten k;
    const int i = diagrammBei(p, &k);
    return i >= 0 && diagrammSchieben(i, k, p, stufen, QPointF(dx, dy));
}

//  Um `p` zoomen `stufen` Rastungen, sonst verschiebt `weg` den Ausschnitt. Der Kasten behaelt beim Zoom seine Hoehe
//  (Ausschnitt) bis nach dem ersten Bild: so erscheint der Zoom ohne die Neuauslegung ab dem Diagramm.
bool MarkdownViewport::diagrammSchieben(int i, const Kasten& k, QPointF p, qreal stufen, QPointF weg) {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (!doc || i < 0 || i >= doc->diagramme.size() || k.grund <= 0) return false;
    const md::DiagrammBild& d = doc->diagramme[i];
    md::DiagrammSicht& s = m_view->diagrammSichten()[i];
    const md::DiagrammSicht vorher = s;
    s.anteil = k.anteil();
    const qreal m = md::diagrammBegrenzen(d, k.kasten.size(), k.grund, s);
    if (stufen != 0) {
        //  Der Punkt unter dem Zeiger bleibt stehen; 15 % je Rastung wie der PDF-Zoom.
        const QPointF q = p - k.kasten.center();
        const QPointF punkt = s.mitte + q / m;
        s.zoom *= std::pow(1.15, stufen);
        //  Die Breite gilt sofort, sie legt nichts neu aus.
        const auto breit = [&] {
            const qreal b = md::diagrammKasten(d, k.zeile, zeilenBreite(d), s.zoom, m_view->diagramWidth()).width();
            s.anteil = k.zeile.width() / b;
            return QSizeF(b, k.kasten.height());
        };
        const qreal neu = md::diagrammBegrenzen(d, breit(), k.grund, s);
        s.mitte = punkt - q / neu;
        m_radDiagramm = i;
        m_radPunkt = punkt;
        m_radZeiger = p;
        md::diagrammBegrenzen(d, breit(), k.grund, s);
        m_radWaechst = window() && std::abs(kastenHoehe(d, k, s.zoom) - k.kasten.height()) >= 0.5 ? i : -1;
        //  Der Kasten waechst nach dem ersten Bild des Zooms; Rastungen bis dahin fasst ein Aufruf zusammen.
        if (!m_radBild && window())
            m_radBild = connect(window(), &QQuickWindow::frameSwapped, this, [this] {
                disconnect(std::exchange(m_radBild, {}));
                radRuhe();
            }, Qt::QueuedConnection);
    } else {
        if (!md::diagrammUeberstehend(d, k.kasten.size(), k.grund, s)) return false;
        s.mitte += weg / m;
        md::diagrammBegrenzen(d, k.kasten.size(), k.grund, s);
    }
    if (s.zoom != vorher.zoom || s.mitte != vorher.mitte) {
        ++s.stand;
        m_neu << d.block.blockNumber();
        update();
    }
    return true;
}

qreal MarkdownViewport::zeilenBreite(const md::DiagrammBild& d) const {
    const QTextLayout* tl = d.block.layout();
    return tl && tl->lineCount() > 0 ? tl->lineAt(0).width() : 0;
}

qreal MarkdownViewport::kastenHoehe(const md::DiagrammBild& d, const Kasten& k, qreal zoom) const {
    const QTextImageFormat f = d.block.begin().fragment().charFormat().toImageFormat();
    return md::diagrammHoehe(d, f.property(md::kDiagrammGrund).toReal(), zoom) * k.zeile.width() / f.width();
}

//  Nach dem Zoombild: der Kasten nimmt die Hoehe des Zooms an (einmal neu auslegen), und die Seite rueckt so, dass der Punkt
//  unter dem Zeiger stehen bleibt; ganz gezeigt bestimmt sonst das Diagramm selbst, wo er im Kasten liegt.
void MarkdownViewport::radRuhe() {
    const int i = std::exchange(m_radDiagramm, -1);
    if (const int w = std::exchange(m_radWaechst, -1); w >= 0) {
        const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
        if (doc && w < doc->diagramme.size()) m_neu << doc->diagramme[w].block.blockNumber();
        update();
    }
    Kasten k;
    if (i < 0 || diagrammBei({}, &k, i) != i) return;
    const md::DiagrammBild& d = m_view->shownDocument()->diagramme[i];
    md::DiagrammSicht& s = m_view->diagrammSichten()[i];
    const QSizeF neu(k.kasten.width(), kastenHoehe(d, k, s.zoom));
    if (std::abs(neu.height() - k.kasten.height()) < 0.5) return;
    s.anteil = k.anteil();
    const QPointF q = m_radZeiger - k.kasten.topLeft();
    s.mitte = m_radPunkt - (q - QPointF(neu.width(), neu.height()) / 2) / md::diagrammBegrenzen(d, neu, k.grund, s);
    const qreal m = md::diagrammBegrenzen(d, neu, k.grund, s);
    ++s.stand;
    m_view->diagrammHoeheAnwenden(i);
    const qreal dy = (m_radPunkt.y() - s.mitte.y()) * m + neu.height() / 2 - q.y();
    if (std::abs(dy) >= 0.5) emit ankerVerschoben(dy);
}

bool MarkdownViewport::diagrammZiehbar(QPointF p) const {
    Kasten k;
    const int i = diagrammBei(p, &k);
    if (i < 0) return false;
    md::DiagrammSicht s = m_view->diagrammSichten().value(i);
    s.anteil = k.anteil();
    return md::diagrammUeberstehend(m_view->shownDocument()->diagramme[i], k.kasten.size(), k.grund, s);
}

bool MarkdownViewport::zugBeginnen(QPointF p) {
    if (!diagrammZiehbar(p)) return false;
    m_ziehDiagramm = diagrammBei(p, &m_ziehKasten);
    m_ziehPunkt = p;
    m_zug = false;
    grabMouse();
    setKeepMouseGrab(true);
    return true;
}

//  Ein gezoomtes Diagramm reicht ueber die Lesespalte hinaus; der Druck dort gehoert ihm, nicht der Rolle.
bool MarkdownViewport::contains(const QPointF& p) const {
    return QQuickItem::contains(p) || (p.y() >= 0 && p.y() <= height() && diagrammZiehbar(p));
}

void MarkdownViewport::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !zugBeginnen(e->position())) e->ignore();
}

//  Der Inhalt folgt dem Zeiger, auch ueber den Kastenrand hinaus.
bool MarkdownViewport::diagrammZiehen(QPointF p) {
    if (m_ziehDiagramm < 0) return false;
    diagrammSchieben(m_ziehDiagramm, m_ziehKasten, p, 0, m_ziehPunkt - p);
    m_ziehPunkt = p;
    return true;
}

void MarkdownViewport::mouseMoveEvent(QMouseEvent* e) {
    if (!diagrammZiehen(e->position())) e->ignore();
}

void MarkdownViewport::mouseReleaseEvent(QMouseEvent* e) {
    if (m_ziehDiagramm < 0) {
        e->ignore();
        return;
    }
    m_ziehDiagramm = -1;
    setKeepMouseGrab(false);
}

bool MarkdownViewport::childMouseEventFilter(QQuickItem* item, QEvent* e) {
    if (item != m_text) return false;
    switch (e->type()) {
    case QEvent::MouseButtonPress: {
        const auto* me = static_cast<QMouseEvent*>(e);
        if (me->button() == Qt::LeftButton) {
            const QPointF p = mapFromScene(me->scenePosition());
            const QTextBlock b = kaestchenBei(p);
            if (b.isValid() && m_view->toggleTask(b)) {
                m_zug = false;
                return true;
            }
            if (zugBeginnen(p)) return true;
        }
        //  Dritter Klick: Qt zieht dann absatzweise.
        const bool dreifach = m_doppel.isValid()
            && m_doppel.elapsed() < QGuiApplication::styleHints()->mouseDoubleClickInterval();
        m_zug = me->button() == Qt::LeftButton && !dreifach;
        return false;
    }
    case QEvent::MouseButtonDblClick:
        m_zug = false;
        m_doppel.start();
        return false;
    case QEvent::MouseButtonRelease:
        m_zug = false;
        if (m_ziehDiagramm >= 0) {
            m_ziehDiagramm = -1;
            setKeepMouseGrab(false);
            return true;
        }
        return false;
    case QEvent::MouseMove: {
        const auto* me = static_cast<QMouseEvent*>(e);
        if (diagrammZiehen(mapFromScene(me->scenePosition()))) return true;
        if (!m_zug || !(me->buttons() & Qt::LeftButton)) return false;
        const int pos = naechsteStelle(m_text->mapFromScene(me->scenePosition()));
        if (pos < 0) return false;
        QMetaObject::invokeMethod(m_text, "moveCursorSelection", Q_ARG(int, pos));
        return true;
    }
    default:
        return false;
    }
}

MarkdownViewport::~MarkdownViewport() {
    m_malStopp->store(true);
    m_malPool.waitForDone();
    setTextItem(nullptr);
}

QVariantMap MarkdownViewport::diagrammStand() const {
    return {{QStringLiteral("gemalt"), m_mal.gemalt}, {QStringLiteral("laufend"), int(m_mal.laeuft.size())},
            {QStringLiteral("malMs"), m_mal.malNs / 1e6}, {QStringLiteral("texturen"), m_mal.texturen},
            {QStringLiteral("texturBytes"), m_mal.texturBytes}, {QStringLiteral("unscharf"), m_mal.unscharf}};
}

void MarkdownViewport::setView(MarkdownView* v) {
    if (v == m_view) return;
    for (const auto& c : std::as_const(m_conns)) disconnect(c);
    m_conns.clear();
    m_view = v;
    if (v) {
        //  Neues Dokument oder neue Breite: die Liste zeigte sonst auf verworfene Bloecke bzw. alte Lagen.
        m_conns << connect(v, &MarkdownView::decorationsChanged, this, [this] { follow(true); })
                << connect(v, &MarkdownView::stateChanged, this, [this] {
                       if (m_view && (!m_view->shownDocument() || m_view->revision() != m_revision)) follow(true);
                   })
                << connect(v, &MarkdownView::blockChanged, this, [this](int nummer) {
                       m_neu << nummer;
                       update();
                   })
                << connect(v, &MarkdownView::diagramWidthChanged, this, [this] {
                       const md::RenderedDocument* d = m_view->shownDocument();
                       if (!d || m_revision != m_view->revision()) return;
                       const auto& sichten = m_view->diagrammSichten();
                       for (auto it = sichten.cbegin(); it != sichten.cend(); ++it)
                           if (it->zoom > md::kDiagrammGezoomt && it.key() < d->diagramme.size())
                               m_neu << d->diagramme[it.key()].block.blockNumber();
                       if (!m_neu.isEmpty()) update();
                   });
    }
    emit viewChanged();
    follow(true);
}

void MarkdownViewport::setTextItem(QQuickItem* t) {
    if (t == m_text) return;
    for (const auto& c : std::as_const(m_textConns)) disconnect(c);
    m_textConns.clear();
    if (m_text) m_text->setFlag(ItemHasContents, true);
    m_text = t;
    if (t) {
        t->setFlag(ItemHasContents, false);
        const QMetaObject* mo = t->metaObject();
        const QMetaMethod ziel = metaObject()->method(metaObject()->indexOfSlot("readText()"));
        for (const char* name : {"selectionStart", "selectionEnd", "selectionColor", "renderType"}) {
            const QMetaProperty p = mo->property(mo->indexOfProperty(name));
            if (p.hasNotifySignal()) m_textConns << connect(t, p.notifySignal(), this, ziel);
        }
        readText();
    }
    emit textItemChanged();
}

void MarkdownViewport::readText() {
    if (!m_text) return;
    m_selVon = m_text->property("selectionStart").toInt();
    m_selBis = m_text->property("selectionEnd").toInt();
    const QColor farbe = m_text->property("selectionColor").value<QColor>();
    const int art = m_text->property("renderType").toInt();
    if (farbe != m_selFarbe || art != m_renderType) ++m_stand;
    m_selFarbe = farbe;
    m_renderType = art;
    update();
}

void MarkdownViewport::setViewTop(qreal v) {
    if (qFuzzyCompare(v, m_top)) return;
    m_top = v;
    emit viewportChanged();
    follow(false);
}

void MarkdownViewport::setViewHeight(qreal v) {
    if (qFuzzyCompare(v, m_height)) return;
    m_height = v;
    emit viewportChanged();
    follow(false);
}

//  Je ein Fenster Vorlauf; der Bereich rueckt schon ein halbes Fenster vor seinem Rand weiter.
void MarkdownViewport::follow(bool erzwungen) {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (!doc || m_height <= 0) {
        if (!m_bloecke.isEmpty() || !m_flaechen.isEmpty()) update();
        m_bloecke.clear();
        m_flaechen.clear();
        m_abschnitte.clear();
        m_von = 0;
        m_bis = -1;
        return;
    }
    //  Neues Dokument: die Abschnitte zeigen ins alte. Den Anker liest die Rolle ueber `ankerVersatz`.
    const bool neuesDok = m_revision != m_view->revision();
    if (neuesDok) {
        m_abschnitte.clear();
        m_bloecke.clear();
        m_ziehDiagramm = -1;
        erzwungen = true;
    }
    if (vorschau()) {
        //  Einmal je Bild, wie oft die Breite in diesem Bild auch wechselt.
        const qreal viertel = m_height / 4;
        if (!erzwungen && !m_abschnitte.empty() && m_vorschauDw == width() - doc->textWidth()
            && m_top - viertel >= m_von && m_top + m_height + viertel <= m_bis)
            return;
        m_vorschauFaellig = true;
        polish();
        return;
    }
    qreal versatz = 0;
    if (!m_abschnitte.empty()) {
        m_abschnitte.clear();
        m_view->setUmbruch({});
        m_gezeichnetDw = 0;
        versatz = ankerVersatz();
        erzwungen = true;
    }
    const qreal rand = m_height / 2;
    if (!erzwungen && m_top - rand >= m_von && m_top + m_height + rand <= m_bis) return;
    //  Erzwungen heisst neue Lage der Bloecke (Dokument, Breite): bestehende Teile taugen nicht mehr.
    if (erzwungen) ++m_stand;
    m_von = m_top - m_height;
    m_bis = m_top + 2 * m_height;
    sammle(*doc);
    rastern();
    ++m_moves;
    emit movesChanged();
    update();
    if (versatz != 0) emit ankerVerschoben(versatz);
}

void MarkdownViewport::geometryChange(const QRectF& neu, const QRectF& alt) {
    QQuickItem::geometryChange(neu, alt);
    if (neu.width() != alt.width()) follow(false);
}

void MarkdownViewport::itemChange(ItemChange change, const ItemChangeData& data) {
    QQuickItem::itemChange(change, data);
    if (change == ItemParentHasChanged) ketteFolgen();
    else if (change == ItemSceneChange || change == ItemDevicePixelRatioHasChanged) ursprungLesen();
}

void MarkdownViewport::ketteFolgen() {
    for (const auto& c : std::as_const(m_kette)) disconnect(c);
    m_kette.clear();
    for (QQuickItem* i = parentItem(); i; i = i->parentItem())
        m_kette << connect(i, &QQuickItem::xChanged, this, &MarkdownViewport::ursprungLesen)
                << connect(i, &QQuickItem::yChanged, this, &MarkdownViewport::ursprungLesen)
                << connect(i, &QQuickItem::parentChanged, this, &MarkdownViewport::ketteFolgen);
    ursprungLesen();
}

//  Mit jeder neuen Lage der Rolle, nicht erst im Bild: dort kaeme der Versatz einen Abgleich zu spaet und kostete am Teiler
//  auf der Grafikkarte zusaetzliche Bilder.
void MarkdownViewport::ursprungLesen() {
    if (!window()) return;
    const qreal d = window()->effectiveDevicePixelRatio();
    if (d != m_dichte) {
        m_dichte = d;
        emit pixelRatioChanged();
        follow(true);
    }
    const QQuickItem* inhalt = parentItem();
    const QQuickItem* rolle = inhalt ? inhalt->parentItem() : nullptr;
    QPointF schub;
    if (rolle) {
        const QPointF o = rolle->mapToScene(inhalt->position()) * d;
        const auto rest = [](qreal v) { return std::floor(v + 0.5 + 1e-6) - v; };
        schub = QPointF(rest(o.x()), rest(o.y())) / d;
    }
    if (schub == m_schub) return;
    m_schub = schub;
    emit originShiftChanged();
}

void MarkdownViewport::updatePolish() {
    if (!m_vorschauFaellig) return;
    m_vorschauFaellig = false;
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (doc && m_height > 0 && vorschau())
        vorschauSammle(*doc);
    else
        follow(true);
}

bool MarkdownViewport::vorschau() const {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    return doc && doc->textWidth() > 0 && std::abs(width() - doc->textWidth()) >= 0.5;
}

qreal MarkdownViewport::zeileOben(const md::RenderedDocument& doc, int pos) const {
    const QTextBlock b = doc.findBlock(pos);
    const QTextLayout* tl = b.layout();
    const QTextLine z = tl ? tl->lineForTextPosition(pos - b.position()) : QTextLine();
    return doc.documentLayout()->blockBoundingRect(b).top() + (z.isValid() ? z.y() : 0);
}

qreal MarkdownViewport::ankerVersatz() {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (!doc || m_ankerPos < 0 || vorschau()) return 0;
    const qreal dy = zeileOben(*doc, qMin(m_ankerPos, doc->characterCount() - 1)) - m_ankerY;
    m_ankerPos = -1;
    return dy;
}

const MarkdownViewport::Tabelle& MarkdownViewport::tabelle(const QTextTable* t, qreal dw) {
    auto it = m_tabellen.find(t);
    if (it == m_tabellen.end()) {
        Tabelle neu;
        neu.spalten = md::tabellenSpalten(t);
        it = m_tabellen.insert(t, std::move(neu));
    }
    Tabelle& tab = *it;
    if (!tab.spalten || tab.dw == dw) return tab;
    const md::TabellenSpalten& s = *tab.spalten;
    tab.dw = dw;
    tab.inhalt = md::spaltenInhalt(s, t->document()->textWidth() + dw);
    tab.fliesst = tab.inhalt != s.inhalt;
    //  Zwischen den Spalten bleibt der Abstand des ausgelegten Dokuments: Rand und Innenabstand.
    tab.links.resize(s.links.size());
    tab.links[0] = s.links[0];
    for (qsizetype c = 1; c < s.links.size(); ++c)
        tab.links[c] = tab.links[c - 1] + tab.inhalt[c - 1] + (s.links[c] - s.links[c - 1] - s.inhalt[c - 1]);
    return tab;
}

//  Eine Zeile reicht von ihrer Linie bis zur naechsten wie in `md::tableGrid`; ihre Hoehe waechst mit der hoechsten Zelle.
MarkdownViewport::Abschnitt MarkdownViewport::tabellenZeile(const md::RenderedDocument& doc, const QTextTable* t,
                                                            const Tabelle& tab, int zeile) {
    const QAbstractTextDocumentLayout* lay = doc.documentLayout();
    const qreal pad = t->format().cellPadding();
    const int cols = t->columns();
    const auto zelle = [&](int r, int c) { return t->cellAt(r, c).firstCursorPosition().block(); };
    Abschnitt a;
    a.tabelle = t;
    a.erster = zelle(zeile, 0);
    a.letzter = zelle(zeile, cols - 1);
    a.altOben = lay->blockBoundingRect(a.erster).top() - pad - md::kTableLine;
    if (zeile + 1 < t->rows()) {
        a.altUnten = lay->blockBoundingRect(zelle(zeile + 1, 0)).top() - pad - md::kTableLine;
    } else {
        a.altUnten = 0;
        for (int c = 0; c < cols; ++c) a.altUnten = qMax(a.altUnten, lay->blockBoundingRect(zelle(zeile, c)).bottom());
        a.altUnten += pad;
    }
    qreal alt = 0, neu = 0;
    a.zellen.reserve(cols);
    for (int c = 0; c < cols; ++c) {
        const QTextBlock b = zelle(zeile, c);
        const QRectF r = lay->blockBoundingRect(b);
        Zelle z{b, brechen(b, true, tab.inhalt[c] - tab.spalten->inhalt[c]), QPointF(tab.links[c], r.top() - a.altOben)};
        const qreal h = z.g.tl ? z.g.tl->boundingRect().height() : r.height();
        alt = qMax(alt, r.height());
        neu = qMax(neu, h);
        a.zellen.push_back(std::move(z));
    }
    a.neuHoehe = a.altUnten - a.altOben - alt + neu;
    return a;
}

MarkdownViewport::Abschnitt MarkdownViewport::abschnitt(const md::RenderedDocument& doc, const QTextBlock& b,
                                                        qreal dw) {
    const QAbstractTextDocumentLayout* lay = doc.documentLayout();
    Abschnitt a;
    if (auto* t = qobject_cast<QTextTable*>(doc.frameAt(b.position()))) {
        const Tabelle& tab = tabelle(t, dw);
        if (tab.fliesst) return tabellenZeile(doc, t, tab, t->cellAt(b.position()).row());
        a.erster = t->firstCursorPosition().block();
        a.letzter = t->lastCursorPosition().block();
        const QRectF r = lay->frameBoundingRect(t);
        a.altOben = r.top();
        a.altUnten = r.bottom();
        a.neuHoehe = r.height();
        return a;
    }
    a.erster = a.letzter = b;
    const QRectF r = lay->blockBoundingRect(b);
    a.altOben = r.top();
    a.altUnten = r.bottom();
    a.g = brechen(b, false, dw);
    a.neuHoehe = a.g.tl ? a.g.tl->boundingRect().height() : r.height();
    if (!a.g.tl) diagrammVorschau(doc, a, dw);
    return a;
}

//  Ein Diagramm folgt der neuen Breite schon vor dem Auslegen: Groesse wie `md::diagrammeEinpassen`, mittig in der um
//  `dw` breiteren Zeile; seine Oberkante bleibt, der Abschnitt waechst um die neue Hoehe.
void MarkdownViewport::diagrammVorschau(const md::RenderedDocument& doc, Abschnitt& a, qreal dw) {
    const QTextBlock& b = a.erster;
    if (doc.diagramme.isEmpty() || b.length() != 2) return;
    const QTextImageFormat bf = b.begin().fragment().charFormat().toImageFormat();
    const md::DiagrammBild* d = bf.isValid() ? md::diagrammZu(doc, bf.name()) : nullptr;
    const QTextLayout* tl = b.layout();
    if (!d || !tl || tl->lineCount() == 0 || bf.width() <= 0) return;
    const QTextLine z = tl->lineAt(0);
    const qreal x0 = z.cursorToX(0), x1 = z.cursorToX(1);
    const qreal alt = std::abs(x1 - x0), altHoehe = bf.height() * alt / bf.width();
    const qreal zoom = m_view->diagrammSichten().value(int(d - doc.diagramme.constData())).zoom;
    const md::DiagrammMass m = md::diagrammMass(doc, *d, doc.textWidth() + dw, 0, zoom);
    a.diagramm.kasten = md::diagrammKasten(
        *d, QRectF(std::min(x0, x1) + (dw + alt - m.breite) / 2, z.y() + z.ascent() - altHoehe, m.breite, m.hoehe),
        z.width() + dw, zoom, m_view->diagramWidth());
    a.diagramm.grund = m.grund;
    a.diagramm.breite = m.breite;
    a.diagrammNr = ++m_lageNr;
    a.neuHoehe += m.hoehe - altHoehe;
}

//  Aus dem Vorrat, solange sein Umbruch bei `dw` gleich bliebe: ein Schritt am Teiler bricht nur, was sich aendert.
MarkdownViewport::Gebrochen MarkdownViewport::brechen(const QTextBlock& b, bool zelle, qreal dw) {
    Gebrochen g;
    if (auto it = m_vorrat.find(b.blockNumber()); it != m_vorrat.end()) {
        g = std::move(it->second);
        m_vorrat.erase(it);
        if (g.tl && g.lo <= dw && dw < g.hi) return g;
    }
    if (!g.tl) g.tl = md::vorschauLayout(b, zelle);
    if (!g.tl) return g;
    md::vorschauBrechen(*g.tl, b, dw);
    std::tie(g.lo, g.hi) = md::vorschauSpanne(*g.tl, b, dw, g.grenzen);
    g.nr = ++m_lageNr;
    return g;
}

//  Die Zeile an `y` (Lage der Ansicht) wird Anker: aus der Vorschau, solange sie dort liegt, sonst aus dem Dokument.
void MarkdownViewport::ankerSetzen(const md::RenderedDocument& doc, qreal y, const UmbruchVorschau* bisher) {
    //  In einer Tabellenzeile die erste Zelle, die bis an `y` reicht.
    const auto treffer = [&](const QTextLayout* tl, const QTextBlock& b, qreal oben) {
        if (y >= oben + tl->boundingRect().bottom()) return false;
        for (int i = 0; i < tl->lineCount(); ++i) {
            const QTextLine z = tl->lineAt(i);
            if (oben + z.y() + z.height() <= y && i + 1 < tl->lineCount()) continue;
            m_ankerPos = b.position() + z.textStart();
            m_ankerY = oben + z.y();
            return true;
        }
        return false;
    };
    for (const Abschnitt& a : m_abschnitte) {
        if (y < a.neuOben || y >= a.neuOben + a.neuHoehe) continue;
        if (a.g.tl && treffer(a.g.tl.get(), a.erster, a.neuOben)) return;
        for (const Zelle& z : a.zellen)
            if (z.g.tl && treffer(z.g.tl.get(), z.block, a.neuOben + z.versatz.y())) return;
    }
    const qreal alt = bisher ? bisher->zurueck(y) : y;
    const QAbstractTextDocumentLayout* lay = doc.documentLayout();
    QTextBlock b = doc.findBlock(qMax(0, lay->hitTest(QPointF(0, qMax<qreal>(0, alt)), Qt::FuzzyHit)));
    while (b.isValid() && !b.isVisible()) b = b.next();
    if (!b.isValid()) b = doc.lastBlock();
    const QRectF r = lay->blockBoundingRect(b);
    const QTextLayout* tl = b.layout();
    int start = 0;
    qreal oben = r.top();
    for (int i = 0; tl && i < tl->lineCount(); ++i) {
        const QTextLine z = tl->lineAt(i);
        start = z.textStart();
        oben = r.top() + z.y();
        if (oben + z.height() > alt) break;
    }
    m_ankerPos = b.position() + start;
    m_ankerY = bisher ? bisher->abbilden(oben) : oben;
}

//  Bricht nur, was um das Fenster liegt, je Bild hoechstens einmal: ab dem Anker nach unten und oben, die Abstaende
//  zwischen den Abschnitten aus dem alten Layout. Die Zeile des Ankers bleibt stehen, bis jemand rollt.
void MarkdownViewport::vorschauSammle(const md::RenderedDocument& doc) {
    rahmenLesen(doc);
    const QAbstractTextDocumentLayout* lay = doc.documentLayout();
    const qreal dw = width() - doc.textWidth();
    const qreal von = m_top - m_height / 2;
    const qreal bis = m_top + 1.5 * m_height;
    UmbruchVorschau bisher;
    for (const Abschnitt& a : m_abschnitte) bisher.stufen.append({a.altOben, a.altUnten, a.neuOben, a.neuOben + a.neuHoehe});
    const bool fern = !m_abschnitte.empty()
        && (bis < m_abschnitte.front().neuOben || von > m_abschnitte.back().neuOben + m_abschnitte.back().neuHoehe);
    if (m_abschnitte.empty() || dw != m_vorschauDw || fern) {
        if (m_ankerPos < 0 || fern || std::abs(m_top - m_ankerTop) >= 0.5) {
            if (fern) m_abschnitte.clear();
            ankerSetzen(doc, m_top, bisher.stufen.isEmpty() ? nullptr : &bisher);
            m_ankerTop = m_top;
        }
        for (Abschnitt& a : m_abschnitte) {
            if (a.g.tl) m_vorrat[a.erster.blockNumber()] = std::move(a.g);
            for (Zelle& z : a.zellen)
                if (z.g.tl) m_vorrat[z.block.blockNumber()] = std::move(z.g);
        }
        m_abschnitte.clear();
        m_vorschauDw = dw;
        QTextBlock ab = doc.findBlock(m_ankerPos);
        while (ab.isValid() && !ab.isVisible()) ab = ab.next();
        if (!ab.isValid()) {
            m_vorrat.clear();
            return;
        }
        Abschnitt a = abschnitt(doc, ab, dw);
        //  Die Zeile des Ankers im neuen Umbruch: im Block, in seiner Zelle oder starr wie im Dokument.
        const auto zeile = [&](const QTextLayout* tl) {
            const QTextLine z = tl->lineForTextPosition(m_ankerPos - ab.position());
            return z.isValid() ? z.y() : 0;
        };
        qreal abstand = zeileOben(doc, m_ankerPos) - a.altOben;
        if (a.g.tl) abstand = zeile(a.g.tl.get());
        for (const Zelle& z : a.zellen)
            if (z.g.tl && z.block == ab) abstand = z.versatz.y() + zeile(z.g.tl.get());
        a.neuOben = m_ankerY - abstand;
        m_abschnitte.push_back(std::move(a));
    }
    while (m_abschnitte.back().neuOben + m_abschnitte.back().neuHoehe < bis) {
        QTextBlock n = m_abschnitte.back().letzter.next();
        while (n.isValid() && !n.isVisible()) n = n.next();
        if (!n.isValid()) break;
        Abschnitt a = abschnitt(doc, n, dw);
        const Abschnitt& v = m_abschnitte.back();
        a.neuOben = v.neuOben + v.neuHoehe + (a.altOben - v.altUnten);
        m_abschnitte.push_back(std::move(a));
    }
    while (m_abschnitte.front().neuOben > von) {
        QTextBlock p = m_abschnitte.front().erster.previous();
        while (p.isValid() && !p.isVisible()) p = p.previous();
        if (!p.isValid()) break;
        Abschnitt a = abschnitt(doc, p, dw);
        const Abschnitt& h = m_abschnitte.front();
        a.neuOben = h.neuOben - (h.altOben - a.altUnten) - a.neuHoehe;
        m_abschnitte.push_front(std::move(a));
    }
    while (m_abschnitte.size() > 1 && m_abschnitte.back().neuOben > bis + m_height) m_abschnitte.pop_back();
    while (m_abschnitte.size() > 1 && m_abschnitte.front().neuOben + m_abschnitte.front().neuHoehe < von - m_height)
        m_abschnitte.pop_front();
    m_vorrat.clear();

    UmbruchVorschau u;
    u.dw = dw;
    m_bloecke.clear();
    for (const Abschnitt& a : m_abschnitte) {
        u.stufen.append({a.altOben, a.altUnten, a.neuOben, a.neuOben + a.neuHoehe});
        if (a.tabelle) {
            const int nr = int(doc.tables.indexOf(const_cast<QTextTable*>(a.tabelle)));
            if (nr >= 0 && !u.spalten.contains(nr)) {
                const Tabelle& tab = m_tabellen[a.tabelle];
                u.spalten.insert(nr, md::gridCols(tab.links, tab.inhalt, a.tabelle->format().cellPadding()));
            }
        }
        if (a.neuOben > bis || a.neuOben + a.neuHoehe < von) continue;
        if (!a.zellen.empty()) {
            for (const Zelle& z : a.zellen)
                if (z.g.tl)
                    m_bloecke.append({z.block, QPointF(0, a.neuOben) + z.versatz, z.block.blockNumber(), z.g.tl.get(),
                                      z.g.nr});
            continue;
        }
        if (a.g.tl) {
            m_bloecke.append({a.erster, QPointF(lay->blockBoundingRect(a.erster).left(), a.neuOben),
                              a.erster.blockNumber(), a.g.tl.get(), a.g.nr});
            continue;
        }
        const qreal dy = a.neuOben - a.altOben;
        if (a.diagrammNr) {
            m_bloecke.append({a.erster, lay->blockBoundingRect(a.erster).topLeft() + QPointF(0, dy), a.erster.blockNumber(),
                              nullptr, a.diagrammNr, a.diagramm});
            continue;
        }
        for (QTextBlock b = a.erster; b.isValid(); b = b.next()) {
            if (b.isVisible()) {
                const QRectF r = lay->blockBoundingRect(b).translated(0, dy);
                if (r.bottom() >= von && r.top() <= bis) m_bloecke.append({b, r.topLeft(), b.blockNumber()});
            }
            if (b == a.letzter) break;
        }
    }
    m_flaechen.clear();
    for (QTextFrame* f : std::as_const(m_rahmen)) {
        const QTextFrameFormat ff = f->frameFormat();
        const QRectF r = u.abbilden(lay->frameBoundingRect(f).adjusted(ff.leftMargin(), ff.topMargin(),
                                                                       -ff.rightMargin(), -ff.bottomMargin()), true);
        if (r.bottom() >= von && r.top() <= bis) m_flaechen.append({r, ff.background().color()});
    }
    m_von = von;
    m_bis = bis;
    m_gezeichnetDw = dw;
    m_view->setUmbruch(std::move(u));
    rastern();   // erst jetzt liegen auch die Kaesten fuer die neue Breite
    ++m_moves;
    emit movesChanged();
    update();
}

//  Bloecke auf ganze Geraetepunkte, in Dokumentlage: gerollt aendert sich daran nichts. Codezeilen haengen wie die Kopfleiste
//  an der gerundeten Ecke ihres Kastens.
void MarkdownViewport::rastern() {
    using raster::auf;
    m_koepfeNeu = true;
    const qreal d = m_dichte;
    const QList<raster::Kasten>& kaesten = m_view->boxes();
    for (Stueck& s : m_bloecke) {
        const qreal y = s.pos.y();
        const auto k = std::partition_point(kaesten.cbegin(), kaesten.cend(),
                                            [&](const raster::Kasten& b) { return b.rect.bottom() <= y; });
        const bool drin = k != kaesten.cend() && k->rect.top() <= y;
        const int punkt = drin ? auf(k->rect.top() * d) + auf((y - k->rect.top()) * d) : auf(y * d);
        const QTextLayout* tl = s.tl ? s.tl : s.block.layout();
        s.schub = tl ? raster::zeilenSchub(*tl, d) : 0;
        s.pos = {s.pos.x() + raster::kSeitSchub / d, (punkt + s.schub) / d};
    }
}

void MarkdownViewport::rahmenLesen(const md::RenderedDocument& doc) {
    if (m_revision != m_view->revision()) {
        m_revision = m_view->revision();
        m_rahmen.clear();
        m_tabellen.clear();
        std::function<void(QTextFrame*)> rein = [&](QTextFrame* f) {
            for (QTextFrame* k : f->childFrames()) {
                if (!qobject_cast<QTextTable*>(k) && k->frameFormat().background().style() != Qt::NoBrush)
                    m_rahmen.append(k);
                rein(k);
            }
        };
        rein(doc.rootFrame());
    }
}

void MarkdownViewport::sammle(const md::RenderedDocument& doc) {
    const QAbstractTextDocumentLayout* lay = doc.documentLayout();
    rahmenLesen(doc);
    m_flaechen.clear();
    for (QTextFrame* f : std::as_const(m_rahmen)) {
        const QTextFrameFormat ff = f->frameFormat();
        const QRectF r = lay->frameBoundingRect(f).adjusted(ff.leftMargin(), ff.topMargin(), -ff.rightMargin(),
                                                             -ff.bottomMargin());
        if (r.bottom() >= m_von && r.top() <= m_bis) m_flaechen.append({r, ff.background().color()});
    }

    m_bloecke.clear();
    QTextBlock b = doc.findBlock(qMax(0, lay->hitTest(QPointF(0, qMax<qreal>(0, m_von)), Qt::FuzzyHit)));
    //  Zurueck zu Zellen weiter vorn in derselben Tabellenzeile; im Fluss endet das nach einem Block.
    for (int n = 0; n < 1024 && b.previous().isValid() && lay->blockBoundingRect(b.previous()).bottom() > m_von; ++n)
        b = b.previous();
    for (; b.isValid(); b = b.next()) {
        const QRectF r = lay->blockBoundingRect(b);
        if (r.top() > m_bis) {
            //  Eine Zelle mit mehreren Bloecken ragt unten hinaus, die Nachbarzellen derselben Zeile beginnen noch im Bereich.
            const QTextTable* t = QTextCursor(b).currentTable();
            if (!t || lay->blockBoundingRect(t->cellAt(b.position()).firstCursorPosition().block()).top() > m_bis) break;
            continue;
        }
        if (r.bottom() < m_von || !b.isVisible()) continue;
        m_bloecke.append({b, r.topLeft(), b.blockNumber()});
    }
}

namespace {

// Wurzel der eigenen Zeichnung: Code-Kaesten und Flaechen unten, darueber je Block ein Teil, der bleibt, solange der
// Block im Bereich liegt. Transformknoten statt schlichter: Qts Software-Renderer kennt nur deren Lage, neue Kinder eines schlichten
// zeichnete er ohne die Lage der Ansicht. Die Bildtexturen bleiben bis zum naechsten Dokument.
// Diagramme malt ein eigener Faden in der sichtbaren Groesse; bis das Bild kommt, steht das alte verschoben bzw.
// skaliert. Eine neue Groesse (Teiler) wird erst gemalt, wenn sie steht. Die Texturen gehen mit ihrem Teil.
constexpr int kDiagrammKachel = 512;   // Geraetezeilen je Kachel eines hohen Diagramms

struct DiagrammTextur {
    QSGTexture* tex = nullptr;
    MarkdownViewport::Malung abbild;   // ohne Bild
    size_t basis = 0;                  // Schluessel des Diagramms; bei Kacheln ist der eigene ein anderer
    int bau = 0;                       // Bau des Teils, der sie zuletzt wollte: aeltere Kacheln liegen ausserhalb
    int block = -1;
    bool scharf = false;
    bool gekachelt = false;
};
struct DiagrammAuftrag {
    size_t schluessel;
    int diagramm;
    QSize px;
    QRect band;
    md::DiagrammSicht sicht;
    qreal grund;
};
struct DiagrammStand {
    QHash<size_t, DiagrammTextur> texturen;
    QHash<size_t, QSize> wunsch;
    QHash<size_t, int> bau;          // je Diagramm: wie oft sein Teil gebaut wurde
    QList<DiagrammAuftrag> auftraege;
    size_t zuletzt = 0;   // Schluessel des Diagramms im zuletzt gebauten Teil
    //  Formelbilder je Name und Massstab; fallen mit dem letzten Teil, der sie zeigt (sonst +6-8 MB beim Rollen).
    QHash<QString, QSGTexture*> formeln;
    QStringList formelnZuletzt;
    qreal von = 0, bis = -1;   // gebauter Bereich, Ansichtslage
    //  Nur waehrend updatePaintNode, der GUI-Faden steht.
    const QHash<int, md::DiagrammSicht>* sichten = nullptr;
    qreal raum = 0;       // siehe `MarkdownView::diagramWidth`
    int waechst = -1;     // siehe `m_radWaechst`
    MarkdownViewport::MalStand* mal = nullptr;
};

class DiagrammMalen : public QRunnable {
public:
    DiagrammMalen(QObject* owner, md::DiagrammBild d, mmd::Farben f, bool geschwungen, DiagrammAuftrag a,
                  std::shared_ptr<std::atomic<bool>> stopp,
                  std::function<void(size_t, int, MarkdownViewport::Malung, qint64)> back)
        : m_owner(owner), m_d(std::move(d)), m_f(f), m_geschwungen(geschwungen), m_a(a), m_stopp(std::move(stopp)),
          m_back(std::move(back)) {
        setAutoDelete(true);
    }
    void run() override {
        if (m_stopp->load()) return;
        QElapsedTimer uhr;
        uhr.start();
        MarkdownViewport::Malung m;
        //  Deckend (RGB32): der Software-Renderer kopiert es ohne Mischen.
        m.bild = QImage(m_a.band.size(), QImage::Format_RGB32);
        m.bild.fill(m_f.grund);
        QPainter p(&m.bild);
        md::maleDiagramm(p, m_f, m_geschwungen, m_d, QRectF(-m_a.band.topLeft(), QSizeF(m_a.px)), &m_a.sicht, m_a.grund);
        p.end();
        md::DiagrammSicht s = m_a.sicht;
        m.m = md::diagrammBegrenzen(m_d, QSizeF(m_a.px), m_a.grund, s);
        m.ursprung = s.mitte - QPointF(m_a.px.width(), m_a.px.height()) / (2 * m.m);
        m.px = m_a.px;
        m.band = m_a.band;
        m.stand = m_a.sicht.stand;
        const qint64 ns = uhr.nsecsElapsed();
        QMetaObject::invokeMethod(m_owner, [back = m_back, k = m_a.schluessel, i = m_a.diagramm, m = std::move(m), ns]() mutable {
            back(k, i, std::move(m), ns);
        }, Qt::QueuedConnection);
    }

private:
    QObject* m_owner;
    md::DiagrammBild m_d;
    mmd::Farben m_f;
    bool m_geschwungen;
    DiagrammAuftrag m_a;
    std::shared_ptr<std::atomic<bool>> m_stopp;
    std::function<void(size_t, int, MarkdownViewport::Malung, qint64)> m_back;
};

class Zeichnung : public QSGTransformNode {
public:
    Zeichnung() {
        appendChildNode(koepfe);
        appendChildNode(flaechen);
        appendChildNode(text);
    }
    ~Zeichnung() override {
        qDeleteAll(bilder);
        for (const DiagrammTextur& t : std::as_const(diagramme.texturen)) delete t.tex;
        qDeleteAll(diagramme.formeln);
    }
    struct Teil {
        QSGTransformNode* knoten;
        int von, bis, erste, anzahl;   // Markierung und Zeilenausschnitt, mit denen er gebaut ist
        const QTextLayout* tl;
        quint64 lage;
        QPointF gebaut, lagePos;       // Lage beim Bau und jetzt: ein Teiler-Schritt verschiebt nur
        QList<qreal> zeilen;           // Umbruch beim Bau, siehe `zeilenLage`
        size_t diagramm = 0;           // Schluessel seiner Diagrammtextur
        QStringList formeln;           // Schluessel seiner Formeltexturen
    };
    raster::Koepfe* koepfe = new raster::Koepfe;
    QSGTransformNode* flaechen = new QSGTransformNode;
    QSGTransformNode* text = new QSGTransformNode;
    QHash<int, Teil> teile;            // nach Blocknummer
    QHash<QString, QSGTexture*> bilder;
    DiagrammStand diagramme;
    int revision = -1;
    int stand = -1;

    void weg(QHash<int, Teil>::iterator it) {
        text->removeChildNode(it->knoten);
        delete it->knoten;
    }
};

// Anfang, Laenge und Lage der gezeichneten Zeilen: gleich gebrochen heisst gleich gezeichnet, auch wenn die Vorschau
// neu brach. Blocksatz verteilt die Zeichen nach der Zeilenbreite, dort zaehlt sie mit.
QList<qreal> zeilenLage(const QTextLayout& tl, int erste, int anzahl) {
    const bool block = tl.textOption().alignment() & Qt::AlignJustify;
    const int ende = anzahl < 0 ? tl.lineCount() : erste + anzahl;
    QList<qreal> l;
    l.reserve((ende - erste) * (block ? 6 : 5));
    for (int i = erste; i < ende; ++i) {
        const QTextLine z = tl.lineAt(i);
        l << z.textStart() << z.textLength() << z.x() << z.y() << z.height();
        if (block) l << z.width();
    }
    return l;
}

// Aufzaehlungszeichen bzw. Nummer vor der ersten Zeile, auf deren Grundlinie; wie Qts Textflaeche als Zeichen.
void listenMarke(QSGTextNode* text, const QTextBlock& b, const QTextLayout* tl, QPointF pos, const QColor& grund) {
    const QTextList* liste = b.textList();
    QString s;
    switch (liste->format().style()) {
    case QTextListFormat::ListDisc:   s = QChar(0x2022); break;
    case QTextListFormat::ListCircle: s = QChar(0x25E6); break;
    case QTextListFormat::ListSquare: s = QChar(0x25AA); break;
    default:                          s = liste->itemText(b); break;
    }
    const QTextCharFormat cf = b.charFormat();
    const QFont schrift = cf.font().resolve(b.document()->defaultFont());
    QTextLayout marke(s, schrift);
    QTextLayout::FormatRange farbe{0, int(s.size()), {}};
    farbe.format.setForeground(cf.hasProperty(QTextFormat::ForegroundBrush) ? cf.foreground().color() : grund);
    marke.setFormats({farbe});
    marke.beginLayout();
    const QTextLine z = marke.createLine();
    marke.endLayout();
    const QTextLine erste = tl->lineAt(0);
    const qreal abstand = QFontMetricsF(schrift).horizontalAdvance(QLatin1Char(' '));
    const qreal x = b.textDirection() == Qt::RightToLeft ? erste.x() + erste.width() + abstand
                                                        : erste.x() - abstand - z.naturalTextWidth();
    text->addTextLayout(pos + QPointF(x, erste.y() + erste.ascent() - z.ascent()), &marke);
}

// Aufgabe `- [ ]`/`- [x]` statt des Zeichens: addTextLayout zeichnet keine Marker. Ein Bildknoten je Kaestchen, die
// Textur je Zustand und Groesse einmal je Dokument.
void kaestchen(QQuickWindow* win, QHash<QString, QSGTexture*>& bilder, QSGNode* wurzel, const QTextBlock& b,
               const QTextLayout* tl, QPointF pos, const md::RenderedDocument& doc, bool erledigt) {
    const QTextCharFormat cf = b.charFormat();
    const QRectF lage = md::kaestchenLage(b, tl, pos);
    const qreal seite = lage.width();
    const qreal dpr = win->effectiveDevicePixelRatio();
    QSGTexture*& tex = bilder[QStringLiteral("\x01kaestchen ") + QString::number(int(erledigt)) + QLatin1Char(' ')
                              + QString::number(seite) + QLatin1Char(' ') + QString::number(dpr)];
    if (!tex) {
        const int px = qCeil(seite * dpr);
        QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.scale(dpr, dpr);
        md::maleKaestchen(p, QRectF(0, 0, seite, seite), erledigt,
                          cf.hasProperty(QTextFormat::ForegroundBrush) ? cf.foreground().color() : doc.text, doc.accent,
                          doc.background);
        p.end();
        tex = win->createTextureFromImage(img);
    }
    //  Auf ganzen Geraetepunkten eine Kopie ohne Skalierung; dazwischen sprang es beim Rollen um eine Zeile.
    QSGImageNode* n = win->createImageNode();
    n->setTexture(tex);
    n->setFiltering(QSGTexture::Nearest);
    n->setRect(raster::logisch({{raster::auf(lage.x() * dpr), raster::auf(lage.y() * dpr)}, tex->textureSize()}, dpr));
    wurzel->appendChildNode(n);
}

// Hoch- und tiefgestellte Stuecke: im Zeilenlayout durchsichtig, hier verschoben nachgezeichnet. Versatz wie Qts
// Textflaeche, aus der ungekuerzten Schrift; die Groesse wie Qts Layout, zwei Drittel.
void hochTief(QSGTextNode* text, QPointF pos, const QTextLayout* tl, const QTextFragment& frag, int blockPos,
              const QTextDocument& doc) {
    const QTextCharFormat cf = frag.charFormat();
    const QFont voll = cf.font().resolve(doc.defaultFont());
    const QColor grund = static_cast<const md::RenderedDocument&>(doc).text;
    QFont klein = voll;
    if (klein.pointSize() != -1)
        klein.setPointSize(klein.pointSize() * 2 / 3);
    else
        klein.setPixelSize(klein.pixelSize() * 2 / 3);
    const QFontMetricsF fm(voll);
    const int hoehe = int(fm.ascent() + fm.descent());
    const int schub = cf.verticalAlignment() == QTextCharFormat::AlignSuperScript ? -(hoehe / 2) : hoehe / 6;
    const int rel = frag.position() - blockPos;
    const QTextLine z = tl->lineForTextPosition(rel);
    if (!z.isValid()) return;
    QTextLayout stueck(frag.text(), klein);
    QTextLayout::FormatRange farbe{0, frag.length(), {}};
    farbe.format.setForeground(cf.hasProperty(QTextFormat::ForegroundBrush) ? cf.foreground().color() : grund);
    stueck.setFormats({farbe});
    stueck.beginLayout();
    const QTextLine eine = stueck.createLine();
    stueck.endLayout();
    const qreal x = qMin(z.cursorToX(rel), z.cursorToX(rel + frag.length()));
    text->addTextLayout(pos + QPointF(x, z.y() + z.ascent() + schub - eine.ascent()), &stueck);
}

// Ein eingebettetes Bild: Qt verkleinert breite Bilder beim Auslegen; die Breite steht in der Zeile, die Hoehe folgt
// dem Seitenverhaeltnis. Die Textur bleibt bis zum naechsten Dokument.
void bild(QQuickWindow* win, QHash<QString, QSGTexture*>& bilder, DiagrammStand& ds, QSGNode* wurzel, QPointF pos,
          const QTextLayout* tl, const QTextFragment& frag, const QTextBlock& block, const QTextDocument& doc,
          const DiagrammVorschau& vor) {
    const int blockPos = block.position();
    const QTextImageFormat bf = frag.charFormat().toImageFormat();
    const auto& rdoc = static_cast<const md::RenderedDocument&>(doc);
    if (const md::DiagrammBild* dg = md::diagrammZu(rdoc, bf.name())) {
        //  Aus `tl` wie die anderen Bilder: im Teiler-Vorschau ist es nicht das Blocklayout.
        const int rel = frag.position() - blockPos;
        const QTextLine z = tl->lineForTextPosition(rel);
        if (!z.isValid() || bf.width() <= 0) return;
        const qreal a = z.cursorToX(rel), e = z.cursorToX(rel + 1);
        const qreal bw = std::abs(e - a);
        const bool vorschau = vor.grund > 0;
        const int index = int(dg - rdoc.diagramme.constData());
        md::DiagrammSicht sicht = ds.sichten ? ds.sichten->value(index) : md::DiagrammSicht{};
        const QRectF lage = vorschau
            ? vor.kasten.translated(pos)
            : md::diagrammKasten(*dg, QRectF(pos.x() + qMin(a, e), 0, bw, bf.height() * bw / bf.width()), z.width(), sicht.zoom,
                                 ds.raum);
        if (lage.isEmpty()) return;
        sicht.anteil = (vorschau ? vor.breite : bw) / lage.width();
        const qreal dpr = win->effectiveDevicePixelRatio();
        const QSize px(qMax(1, qCeil(lage.width() * dpr - 0.01)), qMax(1, qCeil(lage.height() * dpr - 0.01)));
        const size_t basis = qHashMulti(dg->schluessel, index);
        ds.zuletzt = basis;
        const int bau = ++ds.bau[basis];
        const qreal grund = vorschau || lage.width() != bw
            ? (vorschau ? vor.grund : md::diagrammGrund(bf, bw)) * px.width() / lage.width()
            : md::diagrammGrund(bf, px.width());
        QPointF ecke = vorschau ? lage.topLeft() : QPointF(lage.x(), pos.y() + z.y() + z.ascent() - lage.height());
        //  Knapp neben der ganzen Kante, sonst entscheidet das float-Rauschen je Rollstand anders.
        ecke.setY((raster::auf(ecke.y() * dpr) + 1. / 32) / dpr);
        QSize& wunsch = ds.wunsch[basis];
        //  Zoom, Zug, das erste Bild und eine einzelne neue Groesse sofort; am Teiler und Fensterrand erst nach der
        //  Bewegung, dann meldet sie die Bloecke neu.
        const bool ruhig = !LayoutMotion::instance().moving();
        wunsch = px;
        md::DiagrammSicht s = sicht;
        const qreal m = md::diagrammBegrenzen(*dg, QSizeF(px), grund, s);
        const QPointF ursprung = s.mitte - QPointF(px.width(), px.height()) / (2 * m);
        //  Hoeher als der gebaute Bereich: Kacheln, nur die im Bereich; ein Bereichswechsel malt nur die neuen.
        const int letzte = (px.height() - 1) / kDiagrammKachel;
        const bool gekachelt = ds.bis > ds.von && px.height() > (ds.bis - ds.von) * dpr;
        const int k0 = gekachelt ? std::clamp(int(std::floor((ds.von - ecke.y()) * dpr / kDiagrammKachel)), 0, letzte) : 0;
        const int k1 = gekachelt
            ? std::clamp(int(std::floor(((ds.bis - ecke.y()) * dpr - 1) / kDiagrammKachel)), k0, letzte) : 0;
        const auto bandVon = [&](int k) {
            return gekachelt
                ? QRect(0, k * kDiagrammKachel, px.width(), qMin(kDiagrammKachel, px.height() - k * kDiagrammKachel))
                : QRect(QPoint(), px);
        };
        const auto schluesselVon = [&](int k) { return gekachelt ? qHashMulti(basis, k) : basis; };
        //  Kacheln mit altem Bild wechseln nur gemeinsam: zwischen zwei Sichten nebeneinander bliebe ein Streifen Grund.
        bool wartet = false;
        for (int k = k0; k <= k1 && !wartet; ++k)
            wartet = ds.mal->laeuft.contains(schluesselVon(k)) && ds.texturen.value(schluesselVon(k)).tex;
        //  Erst alle fertigen Bilder uebernehmen: die Vorschau einer Kachel greift auch auf die Nachbarn zu.
        for (int k = k0; k <= k1; ++k) {
            const QRect band = bandVon(k);
            const size_t schluessel = schluesselVon(k);
            DiagrammTextur& t = ds.texturen[schluessel];
            t.basis = basis;
            t.bau = bau;
            t.block = block.blockNumber();
            t.gekachelt = gekachelt;
            const auto f = ds.mal->fertig.find(schluessel);
            if (f != ds.mal->fertig.end() && t.tex && wartet) {
                t.scharf = false;
                continue;
            }
            if (f != ds.mal->fertig.end()) {
                delete t.tex;
                t.tex = win->createTextureFromImage(f->bild);
                t.abbild = std::move(*f);
                t.abbild.bild = QImage();
                ds.mal->fertig.erase(f);
            }
            t.scharf = t.tex && t.abbild.px == px && t.abbild.stand == sicht.stand && t.abbild.band == band;
            //  Vor dem Wachsen nichts malen: das Bild waere fuer den alten Kasten und liesse im neuen einen Streifen Grund.
            if (!t.scharf && !ds.mal->laeuft.contains(schluessel) && !(t.tex && (wartet || ds.waechst == index))) {
                if (!t.tex || t.abbild.stand != sicht.stand || ruhig) {
                    ds.auftraege.append({schluessel, index, px, band, sicht, grund});
                    ds.mal->laeuft.insert(schluessel);
                }
            }
        }
        const auto flaeche = [&](const QRect& b) {
            return QRectF(ecke + QPointF(b.topLeft()) / dpr, QSizeF(b.size()) / dpr);
        };
        for (int k = k0; k <= k1; ++k) {
            if (ds.texturen[schluesselVon(k)].scharf) continue;
            int ende = k;
            while (ende < k1 && !ds.texturen[schluesselVon(ende + 1)].scharf) ++ende;
            const QRect band = bandVon(k) | bandVon(ende);
            k = ende;
            QSGRectangleNode* r = win->createRectangleNode();
            r->setRect(flaeche(band));
            r->setColor(rdoc.diagrammFarben.grund);
            wurzel->appendChildNode(r);
            //  Die alten Bilder auf die neue Sicht abgebildet, Grund und Bilder je einmal ueber alle unscharfen Kacheln: je
            //  Kachel deckte der Grund der naechsten bei 1,25 eine halbe Zeile der vorigen zu. Texturpunkt = a0 +
            //  Kastenpunkt * f (Geraetepixel). Aeltere Baue fallen danach.
            for (const DiagrammTextur& a : std::as_const(ds.texturen)) {
                if (!a.tex || a.basis != basis || a.bau != bau) continue;
                const qreal f = a.abbild.m / m;
                const QPointF a0 = (ursprung - a.abbild.ursprung) * a.abbild.m - QPointF(a.abbild.band.topLeft());
                const QRectF q = QRectF(-a0 / f, QSizeF(a.abbild.band.size()) / f) & QRectF(band);
                if (q.isEmpty()) continue;
                QSGImageNode* n = win->createImageNode();
                n->setTexture(a.tex);
                n->setSourceRect(QRectF(a0 + q.topLeft() * f, q.size() * f));
                n->setFiltering(QSGTexture::Linear);
                n->setRect(QRectF(ecke + q.topLeft() / dpr, q.size() / dpr));
                wurzel->appendChildNode(n);
            }
        }
        for (int k = k0; k <= k1; ++k) {
            const DiagrammTextur& t = ds.texturen[schluesselVon(k)];
            if (!t.scharf) continue;
            //  In Geraetepixeln so gross wie die Flaeche: ohne Skalierung nimmt der Software-Renderer den Kopierweg.
            QSGImageNode* n = win->createImageNode();
            n->setTexture(t.tex);
            n->setFiltering(QSGTexture::Nearest);
            n->setRect(flaeche(t.abbild.band));
            wurzel->appendChildNode(n);
        }
        return;
    }
    if (const md::FormelBild* fb = md::formelZu(rdoc, bf.name())) {
        const int rel = frag.position() - blockPos;
        const QTextLine z = tl->lineForTextPosition(rel);
        if (!z.isValid() || fb->groesse.isEmpty()) return;
        const qreal a = z.cursorToX(rel), e = z.cursorToX(rel + 1);
        const qreal s = std::abs(e - a) / fb->groesse.width();
        if (s <= 0) return;
        //  Je Massstab ein Bild in Geraetepixeln: Kopie ohne Skalierung, so scharf wie der Text daneben.
        const qreal dpr = win->effectiveDevicePixelRatio();
        const QString schluessel = bf.name() + u'@' + QString::number(s * dpr, 'g', 6);
        QSGTexture*& tex = ds.formeln[schluessel];
        if (!tex) tex = win->createTextureFromImage(md::formelBild(*fb, s * dpr), QQuickWindow::TextureHasAlphaChannel);
        ds.formelnZuletzt.append(schluessel);
        const auto raster = [dpr](qreal v) { return std::round(v * dpr) / dpr; };
        QSGImageNode* n = win->createImageNode();
        n->setTexture(tex);
        n->setFiltering(QSGTexture::Nearest);
        n->setRect(QRectF(raster(pos.x() + qMin(a, e)), raster(pos.y() + z.y() + z.ascent() - fb->oben * s),
                          tex->textureSize().width() / dpr, tex->textureSize().height() / dpr));
        wurzel->appendChildNode(n);
        return;
    }
    QSGTexture*& tex = bilder[bf.name()];
    if (!tex) {
        const QImage img = doc.resource(QTextDocument::ImageResource, QUrl(bf.name())).value<QImage>();
        if (img.isNull()) return;
        tex = win->createTextureFromImage(img);
    }
    for (int i = frag.position() - blockPos; i < frag.position() - blockPos + frag.length(); ++i) {
        const QTextLine z = tl->lineForTextPosition(i);
        if (!z.isValid()) continue;
        const qreal a = z.cursorToX(i);
        const qreal e = z.cursorToX(i + 1);
        const qreal w = std::abs(e - a);
        const qreal h = bf.width() > 0 ? bf.height() * w / bf.width() : bf.height();
        QSGImageNode* n = win->createImageNode();
        n->setTexture(tex);
        n->setFiltering(QSGTexture::Linear);
        const qreal dpr = win->effectiveDevicePixelRatio();
        const qreal schub = MarkdownView::eigeneToenung() ? raster::kKantenSchub / dpr : 0;
        n->setRect(raster::logisch(raster::flaeche({pos.x() + qMin(a, e), pos.y() + z.y() + z.ascent() - h, w, h}, dpr), dpr)
                       .translated(schub, schub));
        wurzel->appendChildNode(n);
    }
}

// Ein Block samt Markierung, Aufzaehlungszeichen, Hochgestelltem und Bildern.
QSGTransformNode* teil(QQuickWindow* win, QHash<QString, QSGTexture*>& bilder, DiagrammStand& ds, const md::RenderedDocument& doc,
                       const QTextBlock& block, QTextLayout* tl, QPointF pos, int von, int bis, int erste, int anzahl,
                       const QColor& selFarbe, int renderType, const DiagrammVorschau& vor, qreal schub) {
    auto* knoten = new QSGTransformNode;
    const qreal d = win->effectiveDevicePixelRatio();
    const QPointF ohneSchub = pos - QPointF(0, schub / d);   // nur die Grundlinien sind versetzt
    //  Toenungen und Markierung auf dem Raster; `r` ab der Lage des Blocks.
    raster::Flaechen* sammel = nullptr;
    const auto flaeche = [&](const QRectF& r, const QColor& farbe) {
        const QRect g = raster::flaeche(r.translated(ohneSchub), d);
        if (MarkdownView::eigeneToenung()) {
            if (!sammel) sammel = new raster::Flaechen(win, d);
            sammel->dazu(g, farbe);
            return;
        }
        QSGRectangleNode* n = win->createRectangleNode();
        n->setRect(raster::logisch(g, d));
        n->setColor(farbe);
        knoten->appendChildNode(n);
    };
    QSGTextNode* text = win->createTextNode();
    text->setColor(doc.text);
    text->setRenderType(QSGTextNode::RenderType(renderType));
    QList<QTextFragment> hochtief;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment frag = it.fragment();
        const QTextCharFormat cf = frag.charFormat();
        if (cf.isImageFormat()) {
            bild(win, bilder, ds, knoten, ohneSchub, tl, frag, block, doc, vor);
            continue;
        }
        const int lage = cf.verticalAlignment();
        if (lage == QTextCharFormat::AlignSuperScript || lage == QTextCharFormat::AlignSubScript) hochtief << frag;
    }
    const int ende = anzahl < 0 ? tl->lineCount() : erste + anzahl;
    //  Toenungen selbst (`eigeneToenung`): Qts deckende Flaechen zerstueckelten je Bild die verdeckte Region aller Knoten
    //  darunter. Lage wie Qts: Breite des Glyphenlaufs, Hoehe der Zeile.
    for (const QTextLayout::FormatRange& r : tl->formats()) {
        const QRgb hinten = r.format.property(md::kHintergrund).toUInt();
        if (!qAlpha(hinten)) continue;
        for (int i = erste; i < ende; ++i) {
            const QTextLine z = tl->lineAt(i);
            const int a = qMax(r.start, z.textStart());
            const int e = qMin(r.start + r.length, z.textStart() + z.textLength());
            if (e <= a) continue;
            for (const QGlyphRun& lauf : z.glyphRuns(a, e - a)) {
                const QRectF b = lauf.boundingRect();
                flaeche(QRectF(b.left(), z.y(), b.width(), z.height()), QColor::fromRgba(hinten));
            }
        }
    }
    //  Die Markierung immer selbst, ueber den Toenungen und unter dem Text: Qt 6.12 liest den Zaehler von addTextLayout
    //  als Ende und zeichnete ab Zeilenmitte nichts oder zu kurz; unter der Toenung von Inline-Code verschwand sie.
    //  Je Glyphenlauf eine Flaeche, damit gemischte Laufrichtungen stimmen.
    if (bis > von) {
        for (int i = erste; i < ende; ++i) {
            const QTextLine z = tl->lineAt(i);
            const int a = qMax(von, z.textStart());
            const int e = qMin(bis, z.textStart() + z.textLength());
            if (e <= a) continue;
            for (const QGlyphRun& lauf : z.glyphRuns(a, e - a)) {
                const QList<QPointF> lage = lauf.positions();
                const QList<QPointF> vor = lauf.rawFont().advancesForGlyphIndexes(lauf.glyphIndexes());
                if (lage.isEmpty() || vor.size() != lage.size()) continue;
                qreal links = lage[0].x(), rechts = lage[0].x() + vor[0].x();
                for (qsizetype g = 1; g < lage.size(); ++g) {
                    links = qMin(links, lage[g].x());
                    rechts = qMax(rechts, lage[g].x() + vor[g].x());
                }
                //  Auf dem Raster teilen sich zwei Laeufe eine Kante, statt an einer halben Spalte beide durchscheinend zu
                //  mischen (dunkle Naht vor und nach Inline-Code).
                flaeche(QRectF(links, z.y(), rechts - links, z.height()), selFarbe);
            }
        }
    }
    if (sammel) knoten->appendChildNode(sammel);
    text->addTextLayout(pos, tl, -1, -1, erste, anzahl);
    if (block.textList()) {
        const auto marke = block.blockFormat().marker();
        if (marke == QTextBlockFormat::MarkerType::NoMarker) listenMarke(text, block, tl, pos, doc.text);
        else kaestchen(win, bilder, knoten, block, tl, ohneSchub, doc, MarkdownView::taskDone(block));
    }
    for (const QTextFragment& frag : std::as_const(hochtief)) hochTief(text, pos, tl, frag, block.position(), doc);
    knoten->appendChildNode(text);
    return knoten;
}

}  // namespace

QSGNode* MarkdownViewport::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    const md::RenderedDocument* doc = m_view ? m_view->shownDocument() : nullptr;
    if (!doc || !window() || m_revision != m_view->revision() || (m_bloecke.isEmpty() && m_flaechen.isEmpty())) {
        delete old;
        return nullptr;
    }
    auto* w = old ? static_cast<Zeichnung*>(old) : new Zeichnung;
    //  Neues Dokument, neue Breite oder Farben: alle Teile neu, die Texturen nur mit dem Dokument.
    if (w->revision != m_revision || w->stand != m_stand) {
        m_koepfeNeu = true;
        if (w->revision != m_revision) {
            qDeleteAll(w->bilder);
            w->bilder.clear();
            //  Formelnamen zaehlen je Dokument neu.
            qDeleteAll(w->diagramme.formeln);
            w->diagramme.formeln.clear();
            //  Diagrammtexturen haengen am Inhalt, nicht am Dokument: was das neue zeigt, bleibt.
        }
        for (auto it = w->teile.begin(); it != w->teile.end(); ++it) w->weg(it);
        w->teile.clear();
        w->revision = m_revision;
        w->stand = m_stand;
    }
    while (QSGNode* k = w->flaechen->firstChild()) {
        w->flaechen->removeChildNode(k);
        delete k;
    }
    const qreal d = window()->effectiveDevicePixelRatio();
    raster::Flaechen* sammel = nullptr;
    for (const auto& [r, farbe] : std::as_const(m_flaechen)) {
        const QRect g = raster::strich(r, d);
        if (MarkdownView::eigeneToenung()) {
            if (!sammel) sammel = new raster::Flaechen(window(), d);
            sammel->dazu(g, farbe);
            continue;
        }
        QSGRectangleNode* n = window()->createRectangleNode();
        n->setRect(raster::logisch(g, d));
        n->setColor(farbe);
        w->flaechen->appendChildNode(n);
    }
    //  Erst gefuellt einhaengen: der Software-Renderer liest den Rahmen eines Knotens genau dabei.
    if (sammel) w->flaechen->appendChildNode(sammel);
    if (m_boxFill.isValid() && std::exchange(m_koepfeNeu, false))
        w->koepfe->setze(window(), m_view->boxes(), m_von, m_bis, {m_boxFill, m_boxHead, m_boxLine, m_boxText, m_boxFont},
                         m_renderType, MarkdownView::eigeneToenung());
    w->diagramme.sichten = &m_view->diagrammSichten();
    w->diagramme.raum = m_view->diagramWidth();
    w->diagramme.waechst = m_radWaechst;
    w->diagramme.mal = &m_mal;
    //  Neuer Bereich: Diagramme, von denen nur ein Teil gemalt ist, bauen neu und malen den Teil des neuen Bereichs.
    if (w->diagramme.von != m_von || w->diagramme.bis != m_bis) {
        for (const DiagrammTextur& t : std::as_const(w->diagramme.texturen))
            if (t.gekachelt && t.block >= 0 && !m_neu.contains(t.block)) m_neu << t.block;
        w->diagramme.von = m_von;
        w->diagramme.bis = m_bis;
    }
    const qreal bereich = m_bis - m_von;
    //  Erst die sichtbare Hoehe, dann der Vorlauf nach Abstand, je Bild nur ein paar ms: drei Hoehen auf einmal
    //  formten nach Sprung oder Wechsel ueber 100 ms in einem Bild.
    std::vector<std::pair<qreal, int>> reihe;
    reihe.reserve(m_bloecke.size());
    for (int i = 0; i < m_bloecke.size(); ++i) {
        const Stueck& s = m_bloecke[i];
        const QTextLayout* tl = s.tl ? s.tl : s.block.layout();
        const QRectF r = tl ? tl->boundingRect().translated(s.pos) : QRectF(s.pos, QSizeF());
        reihe.emplace_back(qMax<qreal>(0, qMax(m_top - r.bottom(), r.top() - (m_top + m_height))), i);
    }
    std::stable_sort(reihe.begin(), reihe.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    constexpr qint64 kVorlaufNs = 4'000'000;
    QElapsedTimer uhr;
    uhr.start();
    bool offen = false;
    QList<int> spaeter;
    QSet<int> da;
    da.reserve(m_bloecke.size());
    for (const auto& [abstand, i] : reihe) {
        const Stueck& s = m_bloecke[i];
        QTextLayout* tl = s.tl ? s.tl : s.block.layout();
        if (!tl || tl->lineCount() == 0) continue;
        const int pos = s.block.position();
        int von = qMax(m_selVon, pos) - pos;
        int bis = qMin(m_selBis, pos + s.block.length()) - pos;
        if (bis <= von) von = bis = -1;
        //  Ein riesiger Absatz zeichnet nur seine Zeilen im Bereich.
        int erste = 0;
        int anzahl = -1;
        if (tl->boundingRect().height() > bereich) {
            const int n = tl->lineCount();
            while (erste < n && s.pos.y() + tl->lineAt(erste).rect().bottom() < m_von) ++erste;
            int letzte = erste;
            while (letzte < n && s.pos.y() + tl->lineAt(letzte).y() <= m_bis) ++letzte;
            anzahl = letzte - erste;
            if (anzahl <= 0) continue;
        }
        auto it = w->teile.find(s.nummer);
        const bool gebaut = it != w->teile.end();
        if (gebaut) da.insert(s.nummer);
        const bool ausschnitt = gebaut && it->von == von && it->bis == bis && it->erste == erste
                                && it->anzahl == anzahl && !m_neu.contains(s.nummer);
        //  Ein Teiler-Schritt bricht Bloecke neu, deren Zeilen gleich bleiben (gut ein Fuenftel): nur verschieben. Ein
        //  Diagramm der Vorschau hat dieselben Zeilen in jeder Groesse.
        QList<qreal> zeilen;
        if (ausschnitt && (it->tl != tl || it->lage != s.lage) && s.diagramm.grund <= 0) {
            zeilen = zeilenLage(*tl, erste, anzahl);
            if (zeilen == it->zeilen) {
                it->tl = tl;
                it->lage = s.lage;
            }
        }
        if (ausschnitt && it->tl == tl && it->lage == s.lage) {
            if (it->lagePos != s.pos) {
                QMatrix4x4 m;
                m.translate(float(s.pos.x() - it->gebaut.x()), float(s.pos.y() - it->gebaut.y()));
                it->knoten->setMatrix(m);
                it->lagePos = s.pos;
            }
            continue;
        }
        //  Ein veralteter Teil ausserhalb der Sicht bleibt stehen, bis er an der Reihe ist.
        if (abstand > 0 && uhr.nsecsElapsed() > kVorlaufNs) {
            offen = true;
            if (m_neu.contains(s.nummer)) spaeter << s.nummer;
            continue;
        }
        da.insert(s.nummer);
        if (gebaut) w->weg(it);
        w->diagramme.zuletzt = 0;
        w->diagramme.formelnZuletzt.clear();
        QSGTransformNode* k = teil(window(), w->bilder, w->diagramme, *doc, s.block, tl, s.pos, von, bis, erste, anzahl, m_selFarbe,
                                   m_renderType, s.diagramm, s.schub);
        w->text->appendChildNode(k);
        if (zeilen.isEmpty()) zeilen = zeilenLage(*tl, erste, anzahl);
        w->teile.insert(s.nummer, {k, von, bis, erste, anzahl, tl, s.lage, s.pos, s.pos, std::move(zeilen),
                                   w->diagramme.zuletzt, std::exchange(w->diagramme.formelnZuletzt, {})});
    }
    for (auto it = w->teile.begin(); it != w->teile.end();) {
        if (da.contains(it.key())) {
            ++it;
            continue;
        }
        w->weg(it);
        it = w->teile.erase(it);
    }
    m_neu = std::move(spaeter);
    //  Texturen und fertige Bilder ohne gezeigten Teil fallen: beim Rollen durch viele Diagramme blieb sonst jedes.
    QSet<size_t> gezeigt;
    for (const Zeichnung::Teil& t : std::as_const(w->teile))
        if (t.diagramm) gezeigt.insert(t.diagramm);
    m_mal.texturen = 0;
    m_mal.texturBytes = 0;
    m_mal.unscharf = 0;
    for (auto it = w->diagramme.texturen.begin(); it != w->diagramme.texturen.end();) {
        if (!gezeigt.contains(it->basis) || it->bau != w->diagramme.bau.value(it->basis)) {
            delete it->tex;
            it = w->diagramme.texturen.erase(it);
            continue;
        }
        if (it->tex) {
            ++m_mal.texturen;
            m_mal.texturBytes += qint64(it->abbild.band.width()) * it->abbild.band.height() * 4;
        }
        m_mal.unscharf += !it->scharf;
        ++it;
    }
    m_mal.fertig.removeIf([&](const auto& e) { return !w->diagramme.texturen.contains(e.key()); });
    QSet<QString> formelnGezeigt;
    for (const Zeichnung::Teil& t : std::as_const(w->teile))
        for (const QString& f : t.formeln) formelnGezeigt.insert(f);
    for (auto it = w->diagramme.formeln.begin(); it != w->diagramme.formeln.end();) {
        if (formelnGezeigt.contains(it.key())) {
            ++it;
            continue;
        }
        delete it.value();
        it = w->diagramme.formeln.erase(it);
    }
    w->diagramme.wunsch.removeIf([&](const auto& e) { return !gezeigt.contains(e.key()); });
    w->diagramme.bau.removeIf([&](const auto& e) { return !gezeigt.contains(e.key()); });
    for (const DiagrammAuftrag& a : std::exchange(w->diagramme.auftraege, {})) {
        m_malPool.start(new DiagrammMalen(this, doc->diagramme[a.diagramm], doc->diagrammFarben, doc->diagrammeGeschwungen, a,
                                          m_malStopp, [this](size_t k, int i, Malung m, qint64 ns) {
            m_mal.laeuft.remove(k);
            ++m_mal.gemalt;
            m_mal.malNs += ns;
            const md::RenderedDocument* d = m_view ? m_view->shownDocument() : nullptr;
            if (!d || i >= d->diagramme.size()) return;
            m_mal.fertig.insert(k, std::move(m));
            m_neu << d->diagramme[i].block.blockNumber();
            update();
        }));
    }
    //  Aus dem Renderfaden nur ueber die Schlange: update() gehoert dem GUI-Faden.
    if (offen) QMetaObject::invokeMethod(this, [this] { update(); }, Qt::QueuedConnection);
    return w;
}

bool MarkdownView::copyCode(int index) const {
    if (!m_ownDoc || index < 0 || index >= m_ownDoc->codeBoxes.size()) return false;
    QGuiApplication::clipboard()->setText(md::codeBoxText(m_ownDoc->codeBoxes[index]));
    return true;
}

int MarkdownView::anchorPosition(const QString& name) const {
    if (!m_ownDoc || name.isEmpty()) return -1;
    const QString gesucht = QUrl::fromPercentEncoding(name.toUtf8());
    const QString slug = md::slugify(gesucht);
    for (QTextBlock b = m_ownDoc->begin(); b.isValid(); b = b.next()) {
        const QString a = b.blockFormat().property(md::kAnchorProperty).toString();
        if (!a.isEmpty() && (a == gesucht || a == slug)) return b.position();
    }
    return -1;
}

int MarkdownView::sourceLineAt(int position) const {
    const md::RenderedDocument* d = shownDocument();
    return d ? md::sourceLineAt(*d, position) : -1;
}

int MarkdownView::positionOfSourceLine(int line) const {
    const md::RenderedDocument* d = shownDocument();
    return d ? md::positionOfSourceLine(*d, line) : -1;
}

QVariantMap MarkdownView::resolveLink(const QString& href) const {
    QVariantMap m;
    m.insert(QStringLiteral("kind"), QStringLiteral("none"));
    if (href.startsWith(md::kDetailsScheme)) {
        m.insert(QStringLiteral("kind"), QStringLiteral("details"));
        m.insert(QStringLiteral("id"), href.mid(md::kDetailsScheme.size()).toInt());
        return m;
    }
    if (href.startsWith(u'#')) {
        m.insert(QStringLiteral("kind"), QStringLiteral("anchor"));
        m.insert(QStringLiteral("position"), anchorPosition(href.mid(1)));
        return m;
    }
    const QUrl url(href);
    const QString schema = url.scheme().toLower();
    if (schema == u"http" || schema == u"https" || schema == u"mailto" || schema == u"ftp") {
        m.insert(QStringLiteral("kind"), QStringLiteral("url"));
        m.insert(QStringLiteral("url"), href);
        return m;
    }
    QString pfad;
    QString anker;
    if (schema == u"file") {
        pfad = url.toLocalFile();
        anker = url.fragment();
    } else if (schema.isEmpty() || (schema.size() == 1 && QDir::isAbsolutePath(href))) {
        const int raute = href.indexOf(u'#');
        pfad = QUrl::fromPercentEncoding((raute >= 0 ? href.left(raute) : href).toUtf8());
        anker = raute >= 0 ? href.mid(raute + 1) : QString();
        if (!pfad.isEmpty() && QDir::isRelativePath(pfad))
            pfad = QDir(QFileInfo(m_source).absolutePath()).absoluteFilePath(pfad);
    } else {
        return m;
    }
    if (pfad.isEmpty() || QDir::cleanPath(pfad) == QDir::cleanPath(m_source)) {
        m.insert(QStringLiteral("kind"), QStringLiteral("anchor"));
        m.insert(QStringLiteral("position"), anchorPosition(anker));
        return m;
    }
    pfad = QDir::cleanPath(pfad);
    if (!QFileInfo(pfad).isFile()) return m;
    m.insert(QStringLiteral("kind"), QStringLiteral("file"));
    m.insert(QStringLiteral("path"), pfad);
    return m;
}

}  // namespace mg::editor
