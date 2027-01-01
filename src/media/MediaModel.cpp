#include "media/MediaModel.h"

#include "media/ContentSniff.h"
#include "media/FileGroup.h"

#include "core/EditSidecar.h"
#include "core/OpenDocuments.h"
#include "core/AppSettings.h"
#include "tags/JsonStorage.h"
#include "core/Strings.h"
#include "media/MediaProxyModel.h"
#include "tags/TagCategory.h"
#include "tags/TagManager.h"
#include "tags/TagUndoMark.h"
#include "media/ThumbnailLoader.h"

#include <QFileSystemWatcher>
#include <QDir>
#include "core/PathUtils.h"

#include <QBitArray>
#include <QDirIterator>
#include <QTimeZone>
#include <QFileInfo>
#include <QFile>
#include <QUuid>
#include <functional>
#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>
#include <QPointer>
#include <QRunnable>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>

#include "core/MemoryUtils.h"   // mg::trimHeap - RSS-Rückgabe nach Ordnerwechsel

// MG_LOG_THUMBS=1 protokolliert Anforderung, Abbestellung und Lieferung.
static const bool kLogThumbs = qEnvironmentVariableIntValue("MG_LOG_THUMBS") == 1;
//  MG_LOG_FILL=1: je Charge Dauer und Stand; die Zeit geht ZWISCHEN den Chargen verloren.
static const bool kLogFill = qEnvironmentVariableIntValue("MG_LOG_FILL") == 1;

namespace {

// Ordner OHNE Sidecar sind der Normalfall: dann wird `fileName()` gar nicht erst
// gerufen - bei 300 Dateien 300 Allokationen weniger.
void uebernehmeTags(const JsonStorage& st, QVector<MediaItem>& items) {
    if (!st.hasFileMeta()) return;
    for (auto& item : items)
        if (const QStringList* tags = st.tagsFor(item.fileName())) item.tags = *tags;
}

// Ein Verzeichnis kann Zehntausende Eintraege haben - auf dem GUI-Thread waere
// das ein Ruckler je sichtbarer Ordnerkachel.
class FolderCountTask : public QRunnable {
public:
    FolderCountTask(QPointer<MediaModel> owner, QString folder, QString sidecar,
                    bool showAll, int generation, int ticket)
        : m_owner(std::move(owner)), m_folder(std::move(folder))
        , m_sidecar(std::move(sidecar)), m_showAll(showAll), m_generation(generation)
        , m_ticket(ticket) {
        setAutoDelete(true);
    }

    void run() override {
        int n = 0;
        QDirIterator it(m_folder, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | MediaModel::hiddenFlag(),
                        QDirIterator::NoIteratorFlags);
        while (it.hasNext()) {
            it.next();
            const QFileInfo fi = it.fileInfo();
            if (fi.isDir()) { ++n; continue; }
            if (!m_showAll && mg::isCompanionFile(fi.fileName(), m_sidecar)) continue;
            if (!m_showAll && MediaItem::detectType(fi.filePath()) == MediaType::Unknown)
                continue;
            ++n;
        }
        // Zugestellt wird am Besitzer, nicht an qApp: das Makro castet auf
        // QGuiApplication, was in einem Prozess ohne GUI ungueltig ist.
        MediaModel* owner = m_owner.data();
        if (!owner) return;
        const QString folder = m_folder;
        const int gen = m_generation;
        const int ticket = m_ticket;
        // Kein zweiter QPointer im Lambda - er traegt einen Referenzzaehler ueber die
        // Thread-Grenze, den Helgrind als Rennen meldet.
        QMetaObject::invokeMethod(owner, [owner, folder, n, gen, ticket]() {
            owner->noteFolderCount(folder, n, gen, ticket);
        }, Qt::QueuedConnection);
    }

private:
    QPointer<MediaModel> m_owner;
    QString m_folder;
    QString m_sidecar;
    bool    m_showAll = false;
    int     m_generation = 0;
    int     m_ticket = 0;
};

// Je Ordner einmal das Sidecar lesen, dann jede Datei mit
// MediaProxyModel::acceptsFile pruefen - derselben Regel wie die Anzeige.
class DeepScanTask : public QRunnable {
public:
    DeepScanTask(QPointer<MediaModel> owner, QString root,
                 MediaProxyModel::FilterCriteria crit, QStringList categoryNames,
                 bool showAll, int generation,
                 std::shared_ptr<std::atomic<bool>> cancel)
        : m_owner(std::move(owner)), m_root(std::move(root))
        , m_crit(std::move(crit)), m_categoryNames(std::move(categoryNames))
        , m_showAll(showAll), m_generation(generation), m_cancel(std::move(cancel)) {
        setAutoDelete(true);
    }

    // Rein funktional, damit es gleichzeitig auf mehreren Faeden laufen darf.
    bool scanOne(const QString& dir, QStringList* subdirs) const {
        const bool isRoot = (dir == m_root);
            const QString sidecar = mg::folderSidecarName(dir);

            // Eigene Instanz im Worker; sie liest nur.
            JsonStorage st;
            st.loadFolder(dir);

            MediaProxyModel::FilterCriteria crit = m_crit;
            if (crit.categoryActive) {
                QSet<QString> files;
                std::function<void(const QList<TagCategory>&)> walk =
                    [&](const QList<TagCategory>& list) {
                        for (const TagCategory& c : list) {
                            if (m_categoryNames.contains(c.name))
                                for (const QString& f : c.files) files.insert(f);
                            walk(c.children);
                        }
                    };
                walk(st.categoriesRef());
                crit.catFiles = files;
            }

            bool hit = !isRoot && !crit.search.isEmpty()
                    && crit.pattern.contains(QFileInfo(dir).fileName());

            QDirIterator it(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | MediaModel::hiddenFlag(),
                            QDirIterator::NoIteratorFlags);
            while (it.hasNext()) {
                if (m_cancel && m_cancel->load()) return false;
                it.next();
                const QFileInfo fi = it.fileInfo();
                if (fi.isDir()) {
                    if (!fi.isSymLink()) subdirs->append(fi.filePath());
                    continue;
                }
                if (isRoot || hit) continue;   // Wurzel ist ohnehin sichtbar
                if (!m_showAll && mg::isCompanionFile(fi.fileName(), sidecar)) continue;
                // Auch die Tiefensuche muss die mehrdeutige Endung nachbessern - sonst zaehlte
                // eine TypeScript-Datei beim Filter nur Videos als Video.
                const MediaType t = mg::refineType(fi.filePath(),
                                                   MediaItem::detectType(fi.filePath()));
                if (t == MediaType::Unknown && !m_showAll) continue;

                const QString name = fi.completeBaseName();
                if (MediaProxyModel::acceptsFile(static_cast<int>(t), name, fi.fileName(),
                                                 st.getTags(fi.fileName()), crit)) {
                    hit = true;
                }
            }
        return hit;
    }

    void run() override {
        // Einfaedig: billig (259 Ordner in wenigen Millisekunden), und der Baum ist
        // erst danach bekannt.
        QStringList dirs;
        {
            QStringList stack{ m_root };
            while (!stack.isEmpty() && dirs.size() < 20000) {
                if (m_cancel && m_cancel->load()) return;
                const QString dir = stack.takeLast();
                dirs.append(dir);
                QDirIterator it(dir, QDir::Dirs | QDir::NoDotAndDotDot,
                                QDirIterator::NoIteratorFlags);
                while (it.hasNext()) {
                    it.next();
                    const QFileInfo fi = it.fileInfo();
                    if (!fi.isSymLink()) stack.append(fi.filePath());
                }
            }
        }

        // Die Zahl der Faeden kommt vom Rechner (idealThreadCount); jeder Ordner ist
        // unabhaengig - eigener Sidecar, eigene Dateien.
        const int wanted = qEnvironmentVariableIntValue("MG_DEEPTHREADS");
        const int threads = wanted > 0 ? qBound(1, wanted, 64)
                                       : qBound(1, QThread::idealThreadCount(), 8);
        QElapsedTimer scanTimer;
        if (qEnvironmentVariableIntValue("MG_DEEPLOG") >= 1) scanTimer.start();
        QStringList hits;
        if (threads <= 1 || dirs.size() < 8) {
            for (const QString& d : std::as_const(dirs)) {
                if (m_cancel && m_cancel->load()) return;
                QStringList ignored;
                if (scanOne(d, &ignored)) hits.append(d);
            }
        } else {
            // Ein Pool nur fuer diesen Lauf, damit zwischen zwei Suchen keine Faeden im
            // Leerlauf haengen.
            QThreadPool pool;
            pool.setMaxThreadCount(threads);
            std::atomic<int> next{ 0 };
            QVector<QStringList> perThread(threads);
            QMutex done;
            QWaitCondition wake;
            int running = threads;

            for (int w = 0; w < threads; ++w) {
                pool.start([&, w] {
                    QStringList mine;
                    for (;;) {
                        const int i = next.fetch_add(1, std::memory_order_relaxed);
                        if (i >= dirs.size()) break;
                        if (m_cancel && m_cancel->load()) break;
                        QStringList ignored;
                        if (scanOne(dirs.at(i), &ignored)) mine.append(dirs.at(i));
                    }
                    QMutexLocker lock(&done);
                    perThread[w] = std::move(mine);
                    if (--running == 0) wake.wakeAll();
                });
            }
            {
                QMutexLocker lock(&done);
                while (running > 0) wake.wait(&done);
            }
            pool.waitForDone();
            if (m_cancel && m_cancel->load()) return;

            // Die Treffer sollen aufklappen wie der Nutzer den Baum sieht, nicht wie die
            // Faeden fertig wurden.
            QSet<QString> found;
            for (const QStringList& l : std::as_const(perThread))
                for (const QString& d : l) found.insert(d);
            for (const QString& d : std::as_const(dirs))
                if (found.contains(d)) hits.append(d);
        }

        // Nur mit MG_DEEPLOG=1: Dauer des Suchens ohne das Aufklappen danach.
        if (scanTimer.isValid())
            qInfo("[MG_DEEPLOG] %lld Ordner auf %d Faeden: %lld ms, %lld Treffer",
                  dirs.size(), threads, scanTimer.elapsed(), hits.size());

        MediaModel* owner = m_owner.data();
        if (!owner) return;
        const int gen = m_generation;
        QMetaObject::invokeMethod(owner, [owner, hits, gen]() {
            owner->noteDeepMatches(hits, gen);
        }, Qt::QueuedConnection);
    }

private:
    QPointer<MediaModel> m_owner;
    QString              m_root;
    MediaProxyModel::FilterCriteria m_crit;
    QStringList          m_categoryNames;
    bool                 m_showAll = false;
    int                  m_generation = 0;
    std::shared_ptr<std::atomic<bool>> m_cancel;
};

} // namespace

namespace {
//  Der Sortiername: beim Ordner der ganze Name, bei einer Datei der Teil vor der Endung, wie `feedChunk` ihn setzt.
QString anzeigeName(const QFileInfo& fi, bool istOrdner) {
    return istOrdner ? fi.fileName() : fi.completeBaseName();
}

constexpr int kFirstChunk = 256;
constexpr int kChunk      = 512;

//  Fingerabdruck (FNV-1a): Fuellen und Watcher brauchen dieselben Eintraege, sonst gilt jeder Ordner als geaendert.
constexpr quint64 kFingerBasis = 1469598103934665603ULL;

//  Summe statt Verkettung: das vorsortierte Einspeisen hat eine andere Reihenfolge als das Verzeichnis.
inline quint64 eintragsFinger(QStringView name, qint64 groesse, qint64 msecs) {
    quint64 h = kFingerBasis;
    const auto misch = [&h](quint64 v) { h ^= v; h *= 1099511628211ULL; };
    misch(qHash(name));
    misch(quint64(groesse));
    misch(quint64(msecs));
    return h;
}

inline void mischeFinger(quint64& h, const QFileInfo& fi) {
    h += eintragsFinger(fi.fileName(), fi.size(),
                        fi.lastModified().toMSecsSinceEpoch());
}

inline bool imFingerabdruck(bool istOrdner, QStringView name, const QString& sidecar) {
    return istOrdner || !mg::isCompanionFile(name.toString(), sidecar);
}
}

MediaModel::MediaModel(JsonStorage& storage,
                       TagManager& tagManager,
                       ThumbnailLoader& loader,
                       QObject* parent)
    : QAbstractListModel(parent)
    , m_storage(storage)
    , m_tagManager(tagManager)
    , m_loader(loader)
    , m_watcher(new QFileSystemWatcher(this))
{
    // Nur der Sidecar des offenen Ordners sammelt Schreibvorgaenge - dort fallen sie
    // im Rudel an, und jeder einzelne serialisiert die ganze Datei.
    m_storage.setDeferredSaves(true);

    connect(&m_loader, &ThumbnailLoader::thumbnailReady,
            this, &MediaModel::onThumbnailReady, Qt::QueuedConnection);
    connect(&m_loader, &ThumbnailLoader::thumbnailFailed,
            this, &MediaModel::onThumbnailFailed, Qt::QueuedConnection);

    connect(m_watcher, &QFileSystemWatcher::directoryChanged,
            this, [this]() { m_watchDebounce.start(); });

    m_watchDebounce.setSingleShot(true);
    m_watchDebounce.setInterval(400);
    connect(&m_watchDebounce, &QTimer::timeout, this, &MediaModel::onDirectoryChanged);

    m_cancelTimer.setSingleShot(true);
    m_cancelTimer.setInterval(0);
    connect(&m_cancelTimer, &QTimer::timeout, this, [this]() {
        for (const QString& p : std::as_const(m_cancelPending)) {
            const int row = rowForPath(p);
            if (row >= 0 && m_thumbState[row] == 1) continue;   // inzwischen da
            // Hat jemand im selben Durchlauf denselben Pfad angefordert, ist das die
            // uebernehmende Kachel - ihre Anforderung darf nicht weggeraeumt werden.
            if (m_thumbWanted.contains(p)) {
                if (kLogThumbs)
                    qInfo("[thumb] abbestellen VERWORFEN (uebernommen) %s",
                          qPrintable(QFileInfo(p).fileName()));
                continue;
            }
            if (kLogThumbs)
                qInfo("[thumb] abbestellen AUSGEFUEHRT %s",
                      qPrintable(QFileInfo(p).fileName()));
            m_loader.cancelThumbnail(p);
        }
        m_cancelPending.clear();
        m_thumbWanted.clear();
    });

    m_fillTimer.setSingleShot(false);
    m_fillTimer.setInterval(0);   // „sobald die Event-Loop atmet“ - kein Blockieren
    connect(&m_fillTimer, &QTimer::timeout, this, [this]() {
        feedChunk(/*firstChunk=*/false);
        if (!hasMoreToFill()) {
            m_fillTimer.stop();
            finishFill();
        }
    });

    // m_tagManager schluesselt nach Dateinamen: ein Unterordner bekaeme fremde Tags.
    // Nur echte Aenderungen melden, sonst baut der Proxy alle Kacheln neu.
    connect(&m_tagManager, &TagManager::tagsChanged, this, [this]() {
        if (m_items.isEmpty()) return;
        int laufAnfang = -1;
        const auto laufMelden = [this, &laufAnfang](int ende) {
            if (laufAnfang < 0) return;
            emit dataChanged(index(laufAnfang), index(ende), { TagsRole });
            laufAnfang = -1;
        };
        for (int r = 0; r < m_items.size(); ++r) {
            MediaItem& it = m_items[r];
            if (it.scope != 0 || it.isFolder()) { laufMelden(r - 1); continue; }
            const QStringList neu = m_tagManager.tagsForFile(it.fileName());
            if (neu == it.tags) { laufMelden(r - 1); continue; }
            it.tags = neu;
            if (laufAnfang < 0) laufAnfang = r;
        }
        laufMelden(m_items.size() - 1);
    });
}

// Der Zaehl-Pool wird hier geleert, nicht erst als Kind in ~QObject: Kinder
// sterben nach dem Rumpf, ein laufender Auftrag saehe einen halben Besitzer.
MediaModel::~MediaModel() {
    if (m_deepCancel) m_deepCancel->store(true);
    if (m_watchCancel) m_watchCancel->store(true);
    if (m_transferCancel) m_transferCancel->store(true);
    if (m_countPool) {
        m_countPool->clear();
        m_countPool->waitForDone();
    }
    if (m_transferPool) {
        m_transferPool->clear();
        m_transferPool->waitForDone();
    }
    if (m_deepPool) {
        m_deepPool->clear();
        m_deepPool->waitForDone();
    }
}

void MediaModel::rebuild(const QString& folderPath) {
    m_fillTimer.stop();
    m_pendingIt.reset();
    m_pendingScope = -1;
    m_scanQueue.clear();
    m_cancelTimer.stop();
    m_cancelPending.clear();
    m_thumbWanted.clear();
    //  Ein laufender Abgleich saehe den Stand vor diesem Neuaufbau.
    if (m_watchCancel) m_watchCancel->store(true);

    // Leeres Modell sofort publizieren, damit die UI ohne Verzoegerung rendert.
    beginResetModel();
    m_items.clear();
    m_thumbUrls.clear();
    m_thumbState.clear();
    m_selected.clear();
    recountSelection();
    m_pathToRow.clear();
    // m_expanded bleibt: daraus setzt sich der Unterbaum beim Einlesen wieder zusammen, ein Reload klappt nichts zu.
    m_scopes.clear();
    m_scopeOfPath.clear();
    qDeleteAll(std::exchange(m_scopeStorage, {}));      // ihr letztes Speichern meldet sich noch
    // Gezaehlte Staende sind nach einem Neuaufbau nicht mehr zu trauen.
    ++m_countGeneration;
    m_folderCounts.clear();
    m_countPending.clear();
    // Die Marken steigen nur - Zuruecksetzen koennte einen laufenden Auftrag
    // wieder gueltig machen.
    endResetModel();
    emit countChanged();

    //  Beim Fuellen mitgerechnet: ein eigener Durchgang blockierte grosse Ordner am Stueck.
    m_fingerAccu  = kFingerBasis;
    m_fingerValid = true;

    if (folderPath.isEmpty()) {
        m_fingerValid = false;
        return;
    }

    // Der Sidecar-Name gehoert zum BEREICH: jeder aufgeklappte Unterordner hat
    // seinen eigenen.
    FolderScope root;
    root.path      = folderPath;
    // Nicht QFileInfo::fileName: mit Trenner am Ende leer, und die Ordner-JSON stand als Kachel da.
    root.sidecar   = mg::folderSidecarName(folderPath);
    root.parent    = -1;
    root.depth     = 0;
    root.folderRow = -1;
    root.active    = true;
    m_scopes.append(root);
    m_scopeOfPath.insert(folderPath, 0);

    // Streamend lesen statt vorab als Liste: entryInfoList materialisierte den
    // ganzen Ordner, bevor die erste Kachel sichtbar wurde.
    m_pendingInvalidate = true;

    startScan(0);

    // Erste Charge synchron - der Viewport ist sofort gefuellt, kein Flackern.
    feedChunk(/*firstChunk=*/true);
    if (hasMoreToFill())
        m_fillTimer.start();
    else
        finishFill();
}

// Bei jedem Einlesen frisch gelesen, damit ein Umschalten nach dem naechsten
// Neuladen greift.
QDir::Filters MediaModel::hiddenFlag() {
    return AppSettings::instance().showHiddenFiles() ? QDir::Hidden : QDir::Filters();
}

// Verzeichnisse kommen mit - Unterordner sind jetzt Kacheln.
void MediaModel::startScan(int scope) {
    m_pendingIt.reset();
    m_pendingScope = -1;
    if (scope < 0 || scope >= m_scopes.size()) return;
    const QString path = m_scopes.at(scope).path;
    if (path.isEmpty()) return;
    m_pendingIt = std::make_unique<QDirIterator>(
        path, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | MediaModel::hiddenFlag(),
        QDirIterator::NoIteratorFlags);
    m_pendingScope = scope;

    //  Vorsortieren nur fuer den offenen Ordner, Unterordner kommen als eigene Bereiche nach.
    m_vorab.clear();
    m_vorabIndex = 0;
    if (m_fillOrder && scope == 0) {
        QElapsedTimer vorlauf;
        if (kLogFill) vorlauf.start();
        while (m_pendingIt->hasNext()) {
            m_pendingIt->next();
            const QFileInfo fi = m_pendingIt->fileInfo();
            VorabEintrag e;
            e.ordner  = fi.isDir();
            e.pfad    = fi.filePath();
            e.name    = anzeigeName(fi, e.ordner);
            e.msecs   = fi.lastModified(QTimeZone::UTC).toMSecsSinceEpoch();
            //  Die ECHTE Groesse, auch bei einem Ordner - der Fingerabdruck
            //  nimmt sie mit. In die Kachel geht dort trotzdem 0.
            e.groesse = fi.size();
            m_vorab.append(std::move(e));
        }
        //  Dieselbe Ordnung wie `MediaProxyModel::fieldLess`; weicht sie ab, kostet das nur eine Einfuegung in der Mitte.
        const int  feld = m_fillField;
        const bool ab   = m_fillDesc;
        const auto kleiner = [feld](const VorabEintrag& a, const VorabEintrag& b) {
            switch (feld) {
            case 1: {   // Name
                const int c = a.name.compare(b.name, Qt::CaseInsensitive);
                if (c != 0) return c < 0;
                break;
            }
            case 3:     // Groesse
                if (a.groesse != b.groesse) return a.groesse < b.groesse;
                break;
            default:    // Datum
                break;
            }
            if (a.msecs != b.msecs) return a.msecs < b.msecs;
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        };
        std::sort(m_vorab.begin(), m_vorab.end(),
                  [&](const VorabEintrag& a, const VorabEintrag& b) {
            if (a.ordner != b.ordner) return a.ordner;
            return ab ? kleiner(b, a) : kleiner(a, b);
        });
        m_pendingIt.reset();
        if (kLogFill)
            qInfo("[fill] Vorlauf: %lld Eintraege gelesen und geordnet in %.1f ms",
                  static_cast<long long>(m_vorab.size()), vorlauf.nsecsElapsed() / 1e6);
    }
}

bool MediaModel::hasMoreToFill() const {
    if (m_vorabIndex < m_vorab.size()) return true;
    return (m_pendingIt && m_pendingIt->hasNext()) || !m_scanQueue.isEmpty();
}

QString MediaModel::sidecarOfScope(int scope) const {
    return (scope >= 0 && scope < m_scopes.size()) ? m_scopes.at(scope).sidecar
                                                   : QString();
}

void MediaModel::feedChunk(bool firstChunk) {
    const int budget = firstChunk ? kFirstChunk : kChunk;
    QElapsedTimer dauer, teil;
    qint64 tLesen = 0, tEinfuegen = 0, tMelden = 0, tZaehler = 0, tUnter = 0;
    if (kLogFill) {
        dauer.start();
        teil.start();
        if (firstChunk) m_fillClock.restart();
    }

    // Ein Bereich je Charge: nur so gilt die Entscheidung ueber die Sidecar-Metadaten fuer die ganze Charge.
    if (m_vorabIndex >= m_vorab.size() && (!m_pendingIt || !m_pendingIt->hasNext())) {
        if (m_scanQueue.isEmpty()) return;
        startScan(m_scanQueue.takeFirst());
        if (!m_pendingIt && m_vorab.isEmpty()) return;
    }

    const int     scope   = m_pendingScope;
    const QString sidecar = sidecarOfScope(scope);

    QVector<MediaItem> batch;
    batch.reserve(budget);

    int produced = 0;
    while (produced < budget
           && (m_vorabIndex < m_vorab.size()
               || (m_pendingIt && m_pendingIt->hasNext()))) {
        //  Aus der Vorsortierung steht schon alles bereit - die Datei ein
        //  zweites Mal zu befragen waere ein zweiter `stat` (1,5 ms je Charge).
        QString pfad, anzeige;
        QStringView dateiName;
        bool    istOrdner = false;
        qint64  msecs = 0, groesse = 0;
        if (m_vorabIndex < m_vorab.size()) {
            const VorabEintrag& e = m_vorab.at(m_vorabIndex++);
            pfad = e.pfad; anzeige = e.name; istOrdner = e.ordner;
            msecs = e.msecs; groesse = e.groesse;
        } else {
            m_pendingIt->next();
            const QFileInfo fi = m_pendingIt->fileInfo();
            istOrdner = fi.isDir();
            pfad      = fi.filePath();
            anzeige   = istOrdner ? fi.fileName() : fi.completeBaseName();
            msecs     = fi.lastModified(QTimeZone::UTC).toMSecsSinceEpoch();
            groesse   = fi.size();
        }
        dateiName = mg::baseNameView(pfad);

        //  Nur der offene Ordner: der Watcher vergleicht auch nur ihn, mit denselben Eintraegen wie `ordnerFingerabdruck`.
        if (scope == 0 && m_fingerValid) {
            if (imFingerabdruck(istOrdner, dateiName, sidecar))
                m_fingerAccu += eintragsFinger(dateiName, groesse, msecs);
            else if (m_showAllFiles)
                m_fingerAccu += eintragsFinger(dateiName, 0, 0);
        }

        if (istOrdner) {
            MediaItem item;
            item.filePath = pfad;
            // Der ganze Name: ein Ordner "Urlaub 2025.alt" heisst so.
            item.displayName = anzeige;
            item.type        = MediaType::Folder;
            item.dateTime    = QDateTime::fromMSecsSinceEpoch(msecs, QTimeZone::UTC);
            item.fileSize    = 0;
            item.scope       = scope;
            batch.append(std::move(item));
            ++produced;
            continue;
        }

        // Die Regel steht in mg::isCompanionFile, damit der Dateiwaehler gleich filtert.
        if (!m_showAllFiles && mg::isCompanionFile(dateiName.toString(), sidecar))
            continue;

        // refineType schaut nur bei mehrdeutigen Endungen in die Datei (heute .ts).
        const MediaType t = mg::refineType(pfad, MediaItem::detectType(pfad));
        // Alle Dateien anzeigen heisst wirklich alle - sonst bliebe die .bak einer DOCX
        // unsichtbar, obwohl sie ausdruecklich gemeint war.
        if (t == MediaType::Unknown && !m_showAllFiles) continue;

        MediaItem item;
        item.filePath    = pfad;
        item.displayName = anzeige;
        item.fileSize    = groesse;
        item.type        = t;
        item.dateTime    = QDateTime::fromMSecsSinceEpoch(msecs, QTimeZone::UTC);
        item.scope       = scope;
        batch.append(std::move(item));
        ++produced;
    }

    if (batch.isEmpty())
        return;   // diese Runde enthielt nur übersprungene Einträge

    // Aus dem Sidecar DIESES Bereichs - nur so tragen die Dateien eines
    // Unterordners ihre echten Zuordnungen statt der eines Namensvetters.
    if (JsonStorage* st = storageForScope(scope)) {
        uebernehmeTags(*st, batch);
        for (auto& item : batch) {
            if (item.isFolder()) continue;
            const QString name = item.fileName();
            // Kein Datum aus dem Sidecar: es steht an der Datei.
            (void)name;
        }
    }

    const int first = m_items.size();
    const int last  = first + batch.size() - 1;
    if (kLogFill) { tLesen = teil.nsecsElapsed(); teil.restart(); }
    beginInsertRows(QModelIndex(), first, last);
    for (auto& item : batch) {
        m_pathToRow.insert(item.filePath, m_items.size());
        m_items.append(std::move(item));
        m_thumbUrls.append(QString());
        m_thumbState.append(0);
        m_selected.append(0);
    }
    if (kLogFill) { tEinfuegen = teil.nsecsElapsed(); teil.restart(); }
    endInsertRows();
    if (kLogFill) { tMelden = teil.nsecsElapsed(); teil.restart(); }
    emit countChanged();
    if (kLogFill) { tZaehler = teil.nsecsElapsed(); teil.restart(); }

    queueExpandedFolders(first);
    if (kLogFill) tUnter = teil.nsecsElapsed();

    if (kLogFill)
        qInfo("[fill] Charge: %.2f ms gesamt (lesen %.2f · einfuegen %.2f · endInsertRows %.2f "
              "· zaehler %.2f · unterordner %.2f), %lld Zeilen, %lld ms seit der ersten",
              dauer.nsecsElapsed() / 1e6, tLesen / 1e6, tEinfuegen / 1e6,
              tMelden / 1e6, tZaehler / 1e6, tUnter / 1e6,
              static_cast<long long>(m_items.size()),
              static_cast<long long>(m_fillClock.isValid() ? m_fillClock.elapsed() : 0));
}

// So stellt sich ein ganzer aufgeklappter Unterbaum nach einem reload() von
// selbst wieder her, Ebene fuer Ebene.
void MediaModel::queueExpandedFolders(int firstRow) {
    if (m_expanded.isEmpty()) return;
    for (int r = qMax(0, firstRow); r < m_items.size(); ++r) {
        const MediaItem& it = m_items.at(r);
        if (!it.isFolder()) continue;
        if (!m_expanded.contains(it.filePath)) continue;
        const int existing = m_scopeOfPath.value(it.filePath, -1);
        if (existing >= 0 && m_scopes.at(existing).active) continue;
        const int s = ensureScope(it.filePath, it.scope, r);
        if (s > 0) m_scanQueue.append(s);
    }
}

void MediaModel::finishFill() {
    //  Die Vorsortierung hat ihren Zweck erfuellt - der Speicher gehoert wieder
    //  dem Ordner, nicht der Liste.
    m_vorab.clear();
    m_vorab.squeeze();
    m_vorabIndex = 0;

    if (kLogFill && m_fillClock.isValid())
        qInfo("[fill] fertig nach %lld ms", static_cast<long long>(m_fillClock.elapsed()));

    m_pendingIt.reset();
    m_pendingScope = -1;

    // Nur mit MG_DEEPLOG=1: Dauer des Aufklappens nach einer Suche.
    if (m_deepFillTimer.isValid()) {
        qInfo("[MG_DEEPLOG] Aufklappen: %lld Zeilen im Modell nach %lld ms",
              qint64(m_items.size()), m_deepFillTimer.elapsed());
        m_deepFillTimer.invalidate();
    }

    //  Ohne gueltigen Sammler kam nur ein Unterordner dazu: am offenen Ordner hat sich nichts geaendert.
    if (m_fingerValid) {
        m_dirFinger   = m_fingerAccu;
        m_fingerValid = false;
    }

    // Jetzt stehen die Zeilen - jetzt kann die Ansicht ihre Miniaturen anfordern.
    if (m_pendingInvalidate) {
        m_pendingInvalidate = false;
        emit thumbnailsInvalidated();
    }

    // rebuild wirft die gezaehlten Staende weg; angefordert hat sie aber nur die
    // Kachel beim ersten Erscheinen - deshalb hier erneut anstossen.
    if (!m_countWanted.isEmpty()) {
        // Ueber eine Kopie laufen: ensureFolderCount traegt selbst in die Menge ein.
        const QStringList wanted(m_countWanted.cbegin(), m_countWanted.cend());
        for (const QString& folder : wanted) {
            if (rowForPath(folder) < 0) continue;   // in diesem Bestand nicht (mehr) da
            ensureFolderCount(folder);
        }
    }

    // Trim genau hier: der in loadFolder laeuft nach der ersten Charge, der alte Ordner ist dann noch nicht frei.
    mg::trimHeap();
}

int MediaModel::rowForPath(const QString& filePath) const {
    return m_pathToRow.value(filePath, -1);
}

int MediaModel::scopeDepthOf(int scope) const {
    return (scope > 0 && scope < m_scopes.size()) ? m_scopes.at(scope).depth : 0;
}

int MediaModel::scopeParentOf(int scope) const {
    if (scope <= 0 || scope >= m_scopes.size()) return -1;
    return m_scopes.at(scope).parent;
}

QString MediaModel::folderOfScope(int scope) const {
    if (scope < 0 || scope >= m_scopes.size()) return {};
    return m_scopes.at(scope).path;
}

const MediaItem* MediaModel::folderItemOfScope(int scope) const {
    if (scope <= 0 || scope >= m_scopes.size()) return nullptr;
    return itemAt(m_scopes.at(scope).folderRow);
}

int MediaModel::ensureScope(const QString& folderPath, int parentScope, int folderRow) {
    if (folderPath.isEmpty()) return -1;
    int idx = m_scopeOfPath.value(folderPath, -1);
    if (idx < 0) {
        FolderScope sc;
        sc.path    = folderPath;
        sc.sidecar = mg::folderSidecarName(folderPath);
        idx = m_scopes.size();
        m_scopes.append(sc);
        m_scopeOfPath.insert(folderPath, idx);
    }
    const int depth = scopeDepthOf(parentScope) + 1;
    FolderScope& sc  = m_scopes[idx];
    sc.parent    = parentScope;
    sc.depth     = depth;
    sc.folderRow = folderRow;
    sc.active    = true;
    return idx;
}

void MediaModel::collectDescendantScopes(int scope, QSet<int>& out) const {
    for (int i = 1; i < m_scopes.size(); ++i) {
        if (!m_scopes.at(i).active || i == scope) continue;
        for (int p = m_scopes.at(i).parent; p > 0; p = m_scopes.at(p).parent) {
            if (p == scope) { out.insert(i); break; }
        }
    }
}

// Die Bereiche selbst bleiben in der Tabelle stehen (s. FolderScope).
void MediaModel::removeRowsOfScopes(const QSet<int>& scopes) {
    if (scopes.isEmpty()) return;

    for (auto it = m_scanQueue.begin(); it != m_scanQueue.end(); ) {
        if (scopes.contains(*it)) it = m_scanQueue.erase(it);
        else                      ++it;
    }
    // Ein laufender Iterator muss sofort weg - sonst speist die naechste Charge
    // Zeilen in einen Bereich ein, den es nicht mehr gibt.
    if (m_pendingScope >= 0 && scopes.contains(m_pendingScope)) {
        m_pendingIt.reset();
        m_pendingScope = -1;
    }

    int removed = 0;
    int i = m_items.size() - 1;
    while (i >= 0) {
        if (!scopes.contains(m_items.at(i).scope)) { --i; continue; }
        const int last = i;
        while (i >= 0 && scopes.contains(m_items.at(i).scope)) --i;
        const int first = i + 1;
        const int n     = last - first + 1;
        beginRemoveRows(QModelIndex(), first, last);
        for (int r = first; r <= last; ++r)
            m_loader.cancelThumbnail(m_items.at(r).filePath);
        m_items.remove(first, n);
        m_thumbUrls.remove(first, n);
        m_thumbState.remove(first, n);
        m_selected.remove(first, n);
        endRemoveRows();
        removed += n;
        // Waren zugeklappte Zeilen ausgewaehlt, ist die Auswahl jetzt kleiner.
        recountSelection();
    }

    for (int s : scopes) {
        if (s <= 0 || s >= m_scopes.size()) continue;
        m_scopes[s].active    = false;
        m_scopes[s].folderRow = -1;
        // Ein Sidecar kann gross sein und wird beim Wiederaufklappen frisch gelesen.
        if (JsonStorage* st = m_scopeStorage.take(s)) {
            st->saveCurrentFolder();
            delete st;
        }
        const QString& p = m_scopes.at(s).path;
        if (m_watcher->directories().contains(p))
            m_watcher->removePath(p);
    }

    if (removed > 0) {
        rebuildPathIndex();
        emit countChanged();
    }
    if (!hasMoreToFill())
        m_fillTimer.stop();
}

void MediaModel::rebuildPathIndex() {
    m_pathToRow.clear();
    m_pathToRow.reserve(m_items.size());
    for (int i = 0; i < m_items.size(); ++i)
        m_pathToRow.insert(m_items.at(i).filePath, i);
    // Bereiche zeigen auf Zeilen - sonst klettert lessThan die Elternkette ins Leere.
    for (int s = 1; s < m_scopes.size(); ++s)
        m_scopes[s].folderRow = m_scopes.at(s).active
                                    ? m_pathToRow.value(m_scopes.at(s).path, -1)
                                    : -1;
}

bool MediaModel::expandFolder(const QString& folderPath) {
    const int row = rowForPath(folderPath);
    if (row < 0) return false;
    const MediaItem& it = m_items.at(row);
    if (!it.isFolder()) return false;
    if (m_expanded.contains(folderPath)) return false;

    // Schleifenschutz gegen Symlinks auf einen Vorfahren; nur hier, je Eintrag waere ein realpath() zu viel.
    const QString canon = QFileInfo(folderPath).canonicalFilePath();
    if (!canon.isEmpty()) {
        for (int s = it.scope; s >= 0; s = m_scopes.at(s).parent) {
            if (QFileInfo(m_scopes.at(s).path).canonicalFilePath() == canon)
                return false;
        }
    }

    m_expanded.insert(folderPath);
    const int scope = ensureScope(folderPath, it.scope, row);
    if (scope <= 0) { m_expanded.remove(folderPath); return false; }
    m_scanQueue.append(scope);
    if (!m_fillTimer.isActive())
        m_fillTimer.start();

    if (!m_watcher->directories().contains(folderPath))
        m_watcher->addPath(folderPath);

    emitRow(row, { ExpandedRole });
    emit expansionChanged();
    return true;
}

bool MediaModel::collapseFolder(const QString& folderPath) {
    // Nur dieser Ordner wird vergessen, die Enkel bleiben vorgemerkt.
    if (!m_expanded.remove(folderPath)) return false;

    const int scope = m_scopeOfPath.value(folderPath, -1);
    if (scope > 0 && m_scopes.at(scope).active) {
        QSet<int> gone;
        gone.insert(scope);
        collectDescendantScopes(scope, gone);
        removeRowsOfScopes(gone);
    }

    const int row = rowForPath(folderPath);
    if (row >= 0) emitRow(row, { ExpandedRole });
    emit expansionChanged();
    return true;
}

bool MediaModel::toggleFolder(const QString& folderPath) {
    return m_expanded.contains(folderPath) ? collapseFolder(folderPath)
                                           : expandFolder(folderPath);
}

void MediaModel::ensureFolderCount(const QString& folderPath) {
    if (folderPath.isEmpty()) return;
    // Der Wunsch wird gemerkt, BEVOR abgekuerzt wird: nach einem Neuaufbau stoesst
    // finishFill die Zaehlung daraus erneut an.
    m_countWanted.insert(folderPath);
    if (m_folderCounts.contains(folderPath)) return;   // schon gezaehlt
    if (m_countPending.contains(folderPath)) return;   // laeuft gerade
    const int row = rowForPath(folderPath);
    const MediaItem* it = itemAt(row);
    if (!it || !it->isFolder()) return;

    if (!m_countPool) {
        // Ein Thread: reine Platten-Arbeit, mehrere wuerden nur den Kopf hin- und herschicken.
        m_countPool = new QThreadPool(this);
        m_countPool->setMaxThreadCount(1);
    }
    m_countPending.insert(folderPath);
    const QString sidecar = mg::folderSidecarName(folderPath);
    m_countPool->start(new FolderCountTask(QPointer<MediaModel>(this), folderPath,
                                           sidecar, m_showAllFiles, m_countGeneration,
                                           m_countTicket.value(folderPath)));
}

// Ein Reload laeuft nicht immer - eine Verschiebung zwischen zwei aufgeklappten
// Unterordnern laesst den offenen Ordner unberuehrt.
void MediaModel::invalidateFolderCount(const QString& folderPath) {
    if (folderPath.isEmpty()) return;
    const bool known = m_folderCounts.contains(folderPath);
    const bool running = m_countPending.contains(folderPath);
    if (!known && !running) return;               // nie gezaehlt: nichts zu verwerfen
    m_folderCounts.remove(folderPath);
    // Die Marke steigt: das Ergebnis eines laufenden Auftrags faellt durch.
    ++m_countTicket[folderPath];
    m_countPending.remove(folderPath);
    const int row = rowForPath(folderPath);
    if (m_countWanted.contains(folderPath) && row >= 0) {
        ensureFolderCount(folderPath);            // sofort neu zaehlen
    } else if (row >= 0) {
        emitRow(row, { ChildCountRole });         // Zeile leeren (−1)
    }
}

void MediaModel::noteFolderCount(const QString& folderPath, int count, int generation,
                                 int ticket) {
    // Zuerst streichen: der Auftrag ist fertig, gleich ob sein Ergebnis noch gilt.
    m_countPending.remove(folderPath);
    // Veraltet heisst nicht aufgeben - der Wunsch besteht weiter, also gleich neu
    // zaehlen statt auf das naechste finishFill zu warten.
    if (generation != m_countGeneration                        // Neuaufbau
        || ticket != m_countTicket.value(folderPath)) {        // Inhalt geaendert
        if (m_countWanted.contains(folderPath) && rowForPath(folderPath) >= 0)
            ensureFolderCount(folderPath);
        return;
    }
    m_folderCounts.insert(folderPath, count);
    const int row = rowForPath(folderPath);
    if (row >= 0) emitRow(row, { ChildCountRole });
}

void MediaModel::collapseAll() {
    if (m_expanded.isEmpty()) return;
    m_expanded.clear();
    QSet<int> gone;
    for (int i = 1; i < m_scopes.size(); ++i)
        if (m_scopes.at(i).active) gone.insert(i);
    removeRowsOfScopes(gone);
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { ExpandedRole });
    emit expansionChanged();
}

// Ein leerer Zustand wird geloescht statt gespeichert - sonst wuechse die
// Tabelle mit jedem durchquerten Ordner.
void MediaModel::rememberExpansion(const QString& folderPath) {
    if (folderPath.isEmpty()) return;
    m_memoryOrder.removeAll(folderPath);
    if (m_expanded.isEmpty()) {
        m_expandedMemory.remove(folderPath);
        return;
    }
    m_expandedMemory.insert(folderPath, expandedFolders());
    m_memoryOrder.append(folderPath);
    while (m_memoryOrder.size() > kMaxFolderMemory)
        m_expandedMemory.remove(m_memoryOrder.takeFirst());
}

QStringList MediaModel::expandedFolders() const {
    QStringList list(m_expanded.begin(), m_expanded.end());
    // Sortiert, damit eine Momentaufnahme reproduzierbar ist (QSet hat keine Ordnung).
    list.sort();
    return list;
}

void MediaModel::setExpandedFolders(const QStringList& folderPaths) {
    const QSet<QString> want(folderPaths.begin(), folderPaths.end());
    if (want == m_expanded) return;
    m_expanded = want;

    // Welche der genannten Ordner es noch gibt, weiss erst das Einlesen.
    QSet<int> gone;
    for (int i = 1; i < m_scopes.size(); ++i)
        if (m_scopes.at(i).active) gone.insert(i);
    removeRowsOfScopes(gone);

    queueExpandedFolders(0);
    if (hasMoreToFill() && !m_fillTimer.isActive())
        m_fillTimer.start();

    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { ExpandedRole });
    emit expansionChanged();
}

void MediaModel::loadFolder(const QString& rawFolderPath) {
    // Einmal normalisieren: "…/ordner/" und "…/ordner" waren sonst zwei Ordner.
    const QString folderPath = mg::normalizedFolder(rawFolderPath);
    if (folderPath == m_folder && !m_items.isEmpty()) return;

    m_loader.cancelAll();

    const QStringList watched = m_watcher->directories();
    if (!watched.isEmpty())
        m_watcher->removePaths(watched);

    // Der Aufklapp-Zustand gilt nur unterhalb eines bestimmten Ordners; verlassen
    // und zurueckkehren soll ihn wiederbringen.
    rememberExpansion(m_folder);
    // Die Zaehl-Wuensche gehoeren zum verlassenen Ordner.
    m_countWanted.clear();
    m_folder = folderPath;
    // Der Undo-Stapel gehoert zum offenen Ordner - eine Ruecknahme anderswo waere
    // nicht nachvollziehbar.
    clearFileHistory();
    {
        // Die Liste muss zuerst in eine Variable: QHash::value liefert eine Kopie, und
        // begin() der einen mit end() der anderen zu paaren stuerzte reproduzierbar ab.
        const QStringList remembered = m_expandedMemory.value(folderPath);
        const QSet<QString> restored(remembered.begin(), remembered.end());
        if (restored != m_expanded) {
            m_expanded = restored;
            emit expansionChanged();
        }
    }
    rebuild(folderPath);

    // Ordnerwechsel ist eine grosse Freigabe - Heap aktiv ans OS zurueckgeben.
    // Bewusst nicht in reload(): gleicher Ordner, kleine Deltas.
    mg::trimHeap();

    if (!folderPath.isEmpty())
        m_watcher->addPath(folderPath);

    emit folderChanged();
}

void MediaModel::setFillOrder(bool aktiv, int feld, bool absteigend) {
    m_fillOrder = aktiv;
    m_fillField = feld;
    m_fillDesc  = absteigend;
}

void MediaModel::setShowAllFiles(bool v) {
    if (m_showAllFiles == v)
        return;
    m_showAllFiles = v;
    // Die Sichtbarkeit entscheidet sich beim Einlesen - ein Filter im Proxy muesste
    // die Regel ein zweites Mal kennen.
    reload();
}

void MediaModel::setPreviewKinds(bool pdf, bool image) {
    if (m_pdfPreview == pdf && m_imagePreview == image)
        return;
    m_pdfPreview   = pdf;
    m_imagePreview = image;
    //  Wie beim Wechsel der Zielgroesse: alles auf ausstehend, die Kacheln
    //  fordern neu an.
    invalidateThumbnails();
}

bool MediaModel::vorschauAus(int row) const {
    const MediaItem* it = itemAt(row);
    if (!it) return false;
    if (it->type == MediaType::Pdf)   return !m_pdfPreview;
    if (it->type == MediaType::Image) return !m_imagePreview;
    return false;
}

void MediaModel::reload() {
    if (m_folder.isEmpty()) return;
    m_loader.cancelAll();
    rebuild(m_folder);
}

void MediaModel::dropScopeSidecars() {
    if (m_scopeStorage.isEmpty()) return;
    qDeleteAll(std::exchange(m_scopeStorage, {}));     // bewusst OHNE saveCurrentFolder, s. Header
    reload();
}

int MediaModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : m_items.size();
}

QVariant MediaModel::data(const QModelIndex& index, int role) const {
    const int r = index.row();
    if (r < 0 || r >= m_items.size()) return {};
    const MediaItem& it = m_items[r];

    switch (role) {
    case FilePathRole:    return it.filePath;
    case FileNameRole:    return it.fileName();
    case DisplayNameRole: return it.displayName;
    case MediaTypeRole:   return static_cast<int>(it.type);
    case TypeLabelRole:   return typeLabel(it);
    case TagsRole:        return it.tags;
    // Gespeichert wird UTC, angezeigt Ortszeit. Die Umrechnung ruft tzset und
    // passiert deshalb je sichtbarer Zeile statt je Datei (1,54 -> 1,04 us).
    case DateTimeRole:    return it.dateTime.toLocalTime();
    case FileSizeRole:    return it.fileSize;
    case ThumbUrlRole:    return m_thumbUrls[r];
    case ThumbStateRole:  return m_thumbState[r];
    case OwnerFolderRole: return (it.scope >= 0 && it.scope < m_scopes.size())
                                     ? m_scopes.at(it.scope).path : QString();
    case DepthRole:       return scopeDepthOf(it.scope);
    case ExpandedRole:    return it.isFolder() && m_expanded.contains(it.filePath);
    case ChildCountRole:  return it.isFolder() ? m_folderCounts.value(it.filePath, -1) : -1;
    case SelectedRole:    return r < m_selected.size() && m_selected.at(r) != 0;
    default:              return {};
    }
}

QHash<int, QByteArray> MediaModel::roleNames() const {
    return {
        { FilePathRole,    "filePath"    },
        { FileNameRole,    "fileName"    },
        { DisplayNameRole, "displayName" },
        { MediaTypeRole,   "mediaType"   },
        { TypeLabelRole,   "typeLabel"   },
        { TagsRole,        "tags"        },
        { DateTimeRole,    "dateTime"    },
        { FileSizeRole,    "fileSize"    },
        { ThumbUrlRole,    "thumbUrl"    },
        { ThumbStateRole,  "thumbState"  },
        { OwnerFolderRole, "ownerFolder" },
        { DepthRole,       "depth"       },
        { ExpandedRole,    "expanded"    },
        { ChildCountRole,  "childCount"  },
        { SelectedRole,    "selected"    },
    };
}

QString MediaModel::typeLabel(const MediaItem& item) {
    switch (item.type) {
    case MediaType::Video: return item.extension().toUpper();
    case MediaType::Audio: return item.audioFormatLabel();
    case MediaType::Pdf:   return QStringLiteral("PDF");
    // Endungslose Textdateien haetten sonst kein Kuerzel - in der Liste steht dort
    // aber genau das statt einer Vorschau.
    case MediaType::Text: {
        const QString e = item.extension().toUpper();
        if (!e.isEmpty()) return e;
        const QString name = mg::baseNameView(item.filePath).toString().toUpper();
        return name.left(10);
    }
    // Nicht erkannte Typen waren an nichts zu erkennen: kein Thumbnail, kein Badge.
    case MediaType::Unknown: return item.extension().toUpper();
    // Beide brauchen ihr Kuerzel fuer die Listendarstellung und fuer den Fall
    // „Vorschau aus" - ohne Kuerzel blieb die Kachel dort leer.
    case MediaType::Docx:
    case MediaType::Image: {
        const QString e = item.extension().toUpper();
        return e.isEmpty() ? QString() : e;
    }
    default:               return {};
    }
}

void MediaModel::emitRow(int row, const QVector<int>& roles) {
    if (row < 0 || row >= m_items.size()) return;
    const QModelIndex idx = index(row);
    emit dataChanged(idx, idx, roles);
}

void MediaModel::emitRows(int first, int last, const QVector<int>& roles) {
    if (first < 0 || last < first || last >= m_items.size()) return;
    emit dataChanged(index(first), index(last), roles);
}

void MediaModel::refreshThumbnails() {
    if (m_items.isEmpty()) return;
    // In-flight-Ergebnisse der alten Zielgroesse verwerfen.
    m_loader.cancelAll();
    invalidateThumbnails();
}

void MediaModel::invalidateThumbnails() {
    if (m_items.isEmpty()) return;
    m_thumbUrls.fill(QString());
    m_thumbState.fill(0);
    emit dataChanged(index(0), index(m_items.size() - 1),
                     { ThumbUrlRole, ThumbStateRole });
    emit thumbnailsInvalidated();
}

void MediaModel::ensureThumbnail(const QString& filePath) {
    if (kLogThumbs)
        qInfo("[thumb] anfordern  %s (Zeile %d, Zustand %d)",
              qPrintable(QFileInfo(filePath).fileName()), rowForPath(filePath),
              rowForPath(filePath) >= 0 ? m_thumbState[rowForPath(filePath)] : -1);
    // Wer anfordert, hebt eine vorgemerkte Abbestellung auf - auch von anderer Kachel.
    m_cancelPending.remove(filePath);
    // Schuetzt gegen ein Abbestellen, das erst noch kommt: die abgebende Kachel
    // meldet sich nach der uebernehmenden.
    m_thumbWanted.insert(filePath);
    if (!m_cancelTimer.isActive())
        m_cancelTimer.start();
    const int row = rowForPath(filePath);
    if (row < 0) return;
    // Ordnerkacheln zeichnen sich selbst - der Loader kennt fuer sie keinen Erzeuger.
    if (m_items.at(row).isFolder()) return;
    if (m_thumbState[row] == 1) return;          // bereits geliefert
    //  Zustand 3 heisst „bewusst keine" - anders als 2 (fehlgeschlagen), das die
    //  Kachel als Fehler zeigt.
    if (vorschauAus(row)) {
        if (m_thumbState[row] != 3) {
            m_thumbState[row] = 3;
            emitRow(row, { ThumbStateRole });
        }
        return;
    }
    m_loader.requestThumbnail(filePath);          // Treffer/Miss klärt der Loader
}

void MediaModel::cancelThumbnail(const QString& filePath) {
    if (kLogThumbs)
        qInfo("[thumb] abbestellen %s", qPrintable(QFileInfo(filePath).fileName()));
    const int row = rowForPath(filePath);
    if (row >= 0 && m_thumbState[row] == 1) return;  // schon fertig -> nichts abbrechen
    // Nicht sofort: eine andere Kachel kann denselben Pfad im selben Durchlauf
    // uebernommen und schon angefordert haben.
    m_cancelPending.insert(filePath);
    if (!m_cancelTimer.isActive())
        m_cancelTimer.start();
}

void MediaModel::onThumbnailReady(const QString& filePath, const QString& thumbUrl) {
    const int row = rowForPath(filePath);
    if (kLogThumbs)
        qInfo("[thumb] geliefert  %s (Zeile %d)",
              qPrintable(QFileInfo(filePath).fileName()), row);
    if (row < 0) return;
    m_thumbUrls[row]  = thumbUrl;
    m_thumbState[row] = 1;
    emitRow(row, { ThumbUrlRole, ThumbStateRole });
}

void MediaModel::onThumbnailFailed(const QString& filePath) {
    const int row = rowForPath(filePath);
    if (kLogThumbs)
        qInfo("[thumb] FEHLGESCHLAGEN %s (Zeile %d)",
              qPrintable(QFileInfo(filePath).fileName()), row);
    if (row < 0) return;
    m_thumbState[row] = 2;
    emitRow(row, { ThumbStateRole });
}

// Alles Folgende arbeitet mit m_storage/m_tagManager - die gehoeren dem
// geoeffneten Ordner.
bool MediaModel::isFileRow(int row) const {
    const MediaItem* it = itemAt(row);
    return it && !it->isFolder();
}

bool MediaModel::isRootFileRow(int row) const {
    const MediaItem* it = itemAt(row);
    return it && it->scope == 0 && !it->isFolder();
}

JsonStorage* MediaModel::storageForScope(int scope) {
    if (scope <= 0) return &m_storage;
    if (scope >= m_scopes.size()) return &m_storage;
    const auto it = m_scopeStorage.constFind(scope);
    if (it != m_scopeStorage.constEnd()) return it.value();
    // Lazy, erst beim ersten Zugriff; this als Elternteil raeumt sie mit ab.
    auto* st = new JsonStorage(this);
    connect(st, &JsonStorage::folderWritten, this, &MediaModel::folderMetaWritten);
    st->loadFolder(m_scopes.at(scope).path);
    if (m_sammelSchreiben) st->setDeferredSaves(true);
    m_scopeStorage.insert(scope, st);
    return st;
}

JsonStorage* MediaModel::storageForFolder(const QString& folder) {
    if (folder.isEmpty()) return nullptr;
    if (folder == m_folder) return &m_storage;
    const int s = m_scopeOfPath.value(folder, -1);
    if (s > 0 && s < m_scopes.size() && m_scopes.at(s).active)
        return storageForScope(s);
    return nullptr;      // nicht offen -> kurzlebiger Weg (writeMetaToFolder)
}

void MediaModel::rereadFolderMeta(const QString& folderPath) {
    const int scope = m_scopeOfPath.value(folderPath, -1);
    JsonStorage* st = scope > 0 ? m_scopeStorage.value(scope, nullptr) : nullptr;
    if (!st) return;                     // noch nie gelesen: der erste Zugriff liest frisch
    st->loadFolder(folderPath);
    for (int r = 0; r < m_items.size(); ++r) {
        MediaItem& it = m_items[r];
        if (it.scope != scope || it.isFolder()) continue;
        const QStringList neu = st->getTags(it.fileName());
        if (neu == it.tags) continue;
        it.tags = neu;
        emitRow(r, { TagsRole });
    }
}

static QString categoryIdByName(const QList<TagCategory>& list, const QString& name) {
    for (const TagCategory& c : list) {
        if (c.name == name) return c.id;
        const QString sub = categoryIdByName(c.children, name);
        if (!sub.isEmpty()) return sub;
    }
    return {};
}

// Ueber Namen: die IDs eines anderen Ordners sind andere. Fehlt eine Kategorie, entsteht sie auf der Hauptebene.
QStringList MediaModel::categoryNamesOf(JsonStorage& st, const QString& fileName) {
    QStringList out;
    std::function<void(const QList<TagCategory>&)> walk =
        [&](const QList<TagCategory>& list) {
            for (const TagCategory& c : list) {
                if (c.files.contains(fileName) && !out.contains(c.name))
                    out.append(c.name);
                walk(c.children);
            }
        };
    walk(st.categoriesRef());
    return out;
}

void MediaModel::attachCategories(JsonStorage& st, const QString& fileName,
                                  const QStringList& names, QStringList* created) {
    if (names.isEmpty()) return;
    QList<TagCategory>& cats = st.categoriesRef();
    for (const QString& wanted : names) {
        TagCategory* found = nullptr;
        std::function<void(QList<TagCategory>&)> walk = [&](QList<TagCategory>& list) {
            for (TagCategory& c : list) {
                if (!found && c.name == wanted) { found = &c; return; }
                if (!found) walk(c.children);
            }
        };
        walk(cats);
        if (!found) {
            TagCategory fresh;
            fresh.id    = QUuid::createUuid().toString(QUuid::WithoutBraces);
            fresh.name  = wanted;
            fresh.color = QColor(0, 179, 161);
            cats.append(fresh);
            created->append(wanted);
            found = &cats.last();
        }
        if (!found->files.contains(fileName))
            found->files.append(fileName);
    }
}

void MediaModel::stripCategories(JsonStorage& st, const QString& fileName) {
    std::function<void(QList<TagCategory>&)> strip = [&](QList<TagCategory>& list) {
        for (TagCategory& c : list) {
            c.files.removeAll(fileName);
            strip(c.children);
        }
    };
    strip(st.categoriesRef());
}

void MediaModel::collectMetaAt(const QString& folder, const QString& fileName,
                               FileOp* op) const {
    if (folder == m_folder) { collectMeta(fileName, op); return; }
    auto* st = const_cast<MediaModel*>(this)->storageForFolder(folder);
    if (!st) return;
    op->tags          = st->getTags(fileName);
    op->tagColors.clear();
    // Die Farbe des offenen Ordners geht vor: sie steht an der Kachel.
    const QHash<QString, QColor> root = m_storage.tagColors();
    for (const QString& t : std::as_const(op->tags))
        op->tagColors.insert(t, root.contains(t) ? root.value(t) : st->tagColor(t));
    op->categoryIds.clear();                       // IDs gelten nur im eigenen Baum
    op->categoryNames = categoryNamesOf(*st, fileName);
    // Kein Datum: es haengt an der Datei und wandert mit ihr.
}

void MediaModel::attachMeta(JsonStorage& st, const QString& fileName, FileOp& op) {
    op.newTags.clear();
    op.newCategories.clear();
    if (!op.tags.isEmpty()) {
        QStringList tags = st.getTags(fileName);
        const QHash<QString, QColor> known = st.tagColors();
        for (const QString& t : std::as_const(op.tags)) {
            if (!tags.contains(t)) tags.append(t);
            // Kennt der Zielordner den Tag schon, behaelt er seine Farbe - sonst faerbte
            // eine hereingeschobene Datei alle Dateien mit diesem Tag um.
            if (known.contains(t)) continue;
            op.newTags.append(t);
            if (const QColor c = op.tagColors.value(t); c.isValid()) st.setTagColor(t, c);
        }
        st.setTags(fileName, tags);
    }
    attachCategories(st, fileName, op.categoryNames, &op.newCategories);
}

void MediaModel::detachMeta(JsonStorage& st, const QString& fileName, const FileOp* undone) {
    st.removeFile(fileName);
    stripCategories(st, fileName);
    // Ein Rueckweg nimmt nur weg, was der Vorgang selbst angelegt hat.
    if (undone) st.dropUnused(undone->newTags, undone->newCategories);
    else        st.dropDepartedIfEmpty();
}

void MediaModel::dropMetaAt(const QString& folder, const QString& fileName, const FileOp* undone) {
    if (folder == m_folder) { dropMeta(fileName, undone); return; }
    JsonStorage* st = storageForFolder(folder);
    if (!st) { removeMetaFromFolder(folder, fileName, undone); return; }
    detachMeta(*st, fileName, undone);
    st->saveCurrentFolder();
}

void MediaModel::restoreMetaAt(const QString& folder, const QString& fileName, FileOp& op) {
    if (folder == m_folder) { restoreMeta(fileName, op); return; }
    JsonStorage* st = storageForFolder(folder);
    if (!st) { writeMetaToFolder(folder, fileName, op); return; }
    attachMeta(*st, fileName, op);
    st->saveCurrentFolder();
}

// Ein Name, kein Pfad: `../x` legte Ordner anderswo an oder verschoebe die Datei aus dem Ordner.
static bool usableName(const QString& name) {
    const QString t = name.trimmed();
    if (t.isEmpty() || t == QStringLiteral(".") || t == QStringLiteral(".."))
        return false;
    return !t.contains(QLatin1Char('/')) && !t.contains(QLatin1Char('\\'));
}

void MediaModel::clearRefusals() {
    m_refusals.clear();
    m_heldByEditor.clear();
}

void MediaModel::refuse(const char* key, const QStringList& names) {
    const QString k = QLatin1String(key);
    const qsizetype at = m_refusals.indexOf(k);
    if (at < 0)                m_refusals << k << names.join(QStringLiteral(", "));
    else if (!names.isEmpty()) m_refusals[at + 1] += QStringLiteral(", ") + names.join(QStringLiteral(", "));
}

QStringList MediaModel::stillHeld(const QStringList& paths) {
    QStringList ask = paths;
    for (const QString& p : paths) {
        ask += mg::filegroup::companions(p, true);
        // Notizen gehören dem Editor ihrer Datei: der schriebe sie sonst wieder hin.
        if (const QString owner = mg::filegroup::notesOwner(p); !owner.isEmpty()) ask += owner;
    }
    QStringList held;
    // Eine laufende Kopie braucht Quelle und Ziel bis zum Schluss.
    for (const PendingTransfer& t : std::as_const(m_transferTargets))
        for (const QString& f : { t.op.path, t.op.movedTo })
            if (!f.isEmpty() && std::any_of(ask.cbegin(), ask.cend(), [&](const QString& p) {
                    return f == p || f.startsWith(p + QLatin1Char('/')); })) held.append(f);
    if (held.isEmpty()) held = mg::OpenDocument::vacate(ask);
    // Unter einem Ordner mit dem Weg dorthin, sonst sucht man die Datei in der falschen Ebene.
    for (QString& h : held) {
        QString name = QFileInfo(h).fileName();
        for (const QString& p : paths)
            if (h.startsWith(p + QLatin1Char('/'))) name = QFileInfo(p).fileName() + h.mid(p.size());
        h = name;
    }
    held.removeDuplicates();
    if (!held.isEmpty()) m_heldByEditor = held.join(QStringLiteral(", "));
    return held;
}

QString MediaModel::renameItem(const QString& filePath, const QString& newBaseName) {
    clearRefusals();
    if (!isFileRow(rowForPath(filePath))) return {};

    const QFileInfo fi(filePath);
    const QString oldName = fi.fileName();
    const auto stop = [&](const char* key, const QStringList& names) {
        refuse(key, names);
        emit fileActionRefused();
        return QString();
    };
    if (!usableName(newBaseName)) return stop("FileRenameInvalid", { oldName });
    const QString ext     = fi.suffix();
    const QString newName = newBaseName.trimmed() + (ext.isEmpty() ? QString() : QLatin1Char('.') + ext);
    if (newName == oldName) return filePath;

    const QString newPath = QDir(fi.absolutePath()).filePath(newName);
    if (mg::filegroup::occupied(newPath, true) || m_transferTargets.contains(newPath))
        return stop("FileRenameTaken", { newName });
    if (const QStringList held = stillHeld({ filePath }); !held.isEmpty()) return stop("FileRenameHeld", held);

    ++m_suppressWatch;
    const bool ok = mg::filegroup::Transfer(filePath, newPath, false, true).rename()
                    == mg::filegroup::Transfer::Result::Done;
    if (!ok) { --m_suppressWatch; return stop("FileRenameFailed", { oldName }); }

    const int row = rowForPath(filePath);
    // Im Sidecar des Ordners, dem die Datei gehoert.
    if (JsonStorage* st = storageForScope(m_items.at(row).scope)) {
        st->renameFile(oldName, newName);
        st->saveCurrentFolder();
    }
    --m_suppressWatch;

    renameRow(filePath, newPath);
    const QStringList von = mg::filegroup::companions(filePath, true), nach = mg::filegroup::companions(newPath, true);
    for (qsizetype i = 0; i < von.size(); ++i) renameRow(von.at(i), nach.at(i));
    followRename(filePath, newPath);
    return newPath;
}

void MediaModel::renameRow(const QString& oldPath, const QString& newPath) {
    const int row = rowForPath(oldPath);
    if (row < 0) return;
    MediaItem& it = m_items[row];
    m_pathToRow.remove(it.filePath);
    it.filePath    = newPath;
    it.displayName = QFileInfo(newPath).completeBaseName();
    m_pathToRow.insert(newPath, row);

    // Der Thumbnail-Cache-Key haengt am Pfad.
    m_thumbUrls[row]  = QString();
    m_thumbState[row] = 0;
    emitRow(row, { FilePathRole, FileNameRole, DisplayNameRole, ThumbUrlRole, ThumbStateRole });
}

// Die Schritte auf den Stapeln kennen nur Pfade. Vom neuesten zum ältesten: vor dem Löschen oder Verschieben der Datei
// hieß unter dem Namen etwas anderes oder lag sie woanders.
void MediaModel::followRename(QString from, QString to) {
    const QString start = from, ende = to;
    const auto moved = [&](QString& p) {
        if (p == from)                              p = to;
        else if (p.startsWith(from + QLatin1Char('/'))) p = to + p.mid(from.size());
        else if (const qsizetype i = mg::filegroup::companions(from, true).indexOf(p); i >= 0)
            p = mg::filegroup::companions(to, true).at(i);
    };
    for (auto op = m_undoOps.rbegin(); op != m_undoOps.rend(); ++op) {
        const bool self = op->movedTo == from;
        moved(op->movedTo);
        if (self || op->path == from || from.startsWith(op->path + QLatin1Char('/'))) break;
        moved(op->path);
        for (auto& e : op->extras) moved(e.first);
    }
    from = start;
    to   = ende;
    for (auto op = m_redoOps.rbegin(); op != m_redoOps.rend(); ++op) {
        const bool self = op->path == from;
        moved(op->path);
        if (op->kind != FileOp::Kind::Move) { if (self) break; continue; }
        if (!self) { moved(op->movedTo); continue; }
        from = op->movedTo;
        to   = QDir(QFileInfo(from).absolutePath()).filePath(QFileInfo(op->path).fileName());
        op->movedTo = to;
    }
}

namespace {
using Paare = QList<std::pair<QString, QString>>;

// Alle oder keines: scheitert eines, liegen die übrigen wieder am alten Ort.
std::error_code renameAll(const Paare& paare) {
    const auto rename = [](const QString& von, const QString& nach) {
        // Nicht QFile::rename: über eine Dateisystemgrenze kopierte das in diesem Faden.
        std::error_code ec;
        if (QFileInfo::exists(nach)) return std::make_error_code(std::errc::file_exists);
        std::filesystem::rename(QFileInfo(von).filesystemFilePath(), QFileInfo(nach).filesystemFilePath(), ec);
        return ec;
    };
    for (qsizetype i = 0; i < paare.size(); ++i) {
        const std::error_code ec = rename(paare.at(i).first, paare.at(i).second);
        if (!ec) continue;
        while (--i >= 0)
            if (rename(paare.at(i).second, paare.at(i).first))
                qWarning("Ruecknahme gescheitert, die Datei liegt weiter unter %s", qPrintable(paare.at(i).second));
        return ec;
    }
    return {};
}
}  // namespace

namespace {
// Darf das Original nicht weg, kopiert Qt es nur und meldet trotzdem Erfolg.
bool reallyTrash(const QString& path, QString* korb) {
    if (!QFile::moveToTrash(path, korb)) { korb->clear(); return false; }
    if (!QFileInfo::exists(path)) return true;
    if (QFileInfo(*korb).isFile()) QFile::remove(*korb);
    korb->clear();
    return false;
}
}  // namespace

// Vom Papierkorb zurück; eine dort inzwischen gelöschte Begleitdatei hält die Datei selbst nicht auf.
QList<std::pair<QString, QString>> MediaModel::wayBack(const FileOp& op) {
    Paare out{ { op.trashPath, op.path } };
    for (const auto& [pfad, korb] : op.extras)
        if (QFileInfo::exists(korb)) out.append({ korb, pfad });
    return out;
}

// Nur die Platte, alles oder nichts. Zeilen und Metadaten macht `bookTrash`.
bool MediaModel::trashOnDisk(FileOp& op, bool orForever) {
    op.trashPath.clear();
    op.extras.clear();
    const QStringList mit = op.kind == FileOp::Kind::Delete ? mg::filegroup::companions(op.path, true) : QStringList();
    // Watcher unterdruecken: das Loeschen loeste sonst einen ganzen Reload aus.
    ++m_suppressWatch;
    bool ok = reallyTrash(op.path, &op.trashPath);
    // Ohne Papierkorb gibt es keinen Rueckweg und damit kein Undo.
    const bool endgueltig = !ok && orForever;
    if (endgueltig) ok = QFile::remove(op.path);
    for (const QString& c : mit) {
        if (!ok || !QFileInfo::exists(c)) continue;
        QString korb;
        if (!endgueltig && reallyTrash(c, &korb)) { op.extras.append({ c, korb }); continue; }
        if (op.trashPath.isEmpty()) { QFile::remove(c); continue; }
        renameAll(wayBack(op));
        ok = false;
    }
    --m_suppressWatch;
    return ok;
}

void MediaModel::bookTrash(FileOp& op) {
    const QFileInfo info(op.path);
    if (op.kind == FileOp::Kind::Folder) {
        // Der Ordner ist weg - sein Aufklapp-Zustand auch.
        const QString prefix = op.path + QLatin1Char('/');
        m_expanded.removeIf([&](const QString& p) { return p == op.path || p.startsWith(prefix); });
        emit folderTrashed(op.path);
        return;
    }
    // In einer Gruppe kann der Ordner selbst schon mit weg sein; seine Ablage liegt dann im Papierkorb.
    if (op.kind == FileOp::Kind::Delete && info.dir().exists()) {
        ++m_suppressWatch;
        dropMetaAt(info.absolutePath(), info.fileName());
        --m_suppressWatch;
    }
    dropRowFor(op.path);
    for (const auto& e : std::as_const(op.extras)) dropRowFor(e.first);
    if (op.kind == FileOp::Kind::Delete) invalidateFolderCount(info.absolutePath());
}

// 0 fertig, 2 verloren, 3 die Kopie läuft, 4 geht jetzt nicht und nichts ist geändert.
int MediaModel::restoreTrashed(const QVector<FileOp>& batch) {
    QStringList names, lost, taken, paths;
    Paare paare;
    bool ordner = false;
    // Rückwärts: ein mitgelöschter Ordner muss vor den Dateien darin wieder stehen.
    for (auto op = batch.crbegin(); op != batch.crend(); ++op) {
        const QString name = QFileInfo(op->path).fileName();
        names << name;
        paths << op->path;
        if (op->trashPath.isEmpty() || !QFileInfo::exists(op->trashPath)) lost << name;
        const QString owner = op->kind == FileOp::Kind::Companion ? mg::filegroup::notesOwner(op->path) : QString();
        // Neue Notizen seit dem Löschen zählen auch, wenn sie im anderen Format liegen.
        const bool belegt = op->kind == FileOp::Kind::Delete
            ? mg::filegroup::occupied(op->path, true)
            : QFileInfo::exists(op->path)
              || (!owner.isEmpty() && (QFileInfo::exists(mg::editsidecar::pfad(owner))
                                       || QFileInfo::exists(mg::editsidecar::altPfad(owner))));
        if (belegt || m_transferTargets.contains(op->path)) taken << name;
        paare += wayBack(*op);
        ordner |= op->kind == FileOp::Kind::Folder;
    }
    if (!lost.isEmpty()) {
        refuse("FileUndoLost", lost);
        return lost.size() == batch.size() ? 2 : 4;
    }
    if (!taken.isEmpty()) { refuse("FileUndoTaken", taken); return 4; }
    if (const QStringList held = stillHeld(paths); !held.isEmpty()) { refuse("FileNotesHeld", held); return 4; }

    ++m_suppressWatch;
    const std::error_code ec = renameAll(paare);
    --m_suppressWatch;
    if (ec == std::errc::cross_device_link && !ordner) { startUndoCopy(batch, paare); return 3; }
    if (ec) { refuse("FileUndoFailed", names); return 4; }
    for (const FileOp& op : batch) {
        if (op.kind == FileOp::Kind::Folder) { emit folderRestored(op.path); continue; }
        bookUndo(op);
        adoptFile(op.path);
    }
    if (ordner) reload();
    return 0;
}

// Wie `restoreTrashed`, in die andere Richtung.
int MediaModel::trashAgain(QVector<FileOp>& batch) {
    QStringList lost, paths;
    bool nurNotizen = true;
    for (const FileOp& op : std::as_const(batch)) {
        if (!QFileInfo::exists(op.path)) lost << QFileInfo(op.path).fileName();
        paths << op.path;
        nurNotizen &= op.kind == FileOp::Kind::Companion;
    }
    if (!lost.isEmpty()) {
        refuse("FileRedoLost", lost);
        return lost.size() == batch.size() ? 2 : 4;
    }
    if (const QStringList held = stillHeld(paths); !held.isEmpty()) {
        refuse(nurNotizen ? "FileNotesHeld" : "FileDeleteHeld", held);
        return 4;
    }
    // Vor dem ersten Löschen: mit dem Ordner ginge die Ablage seiner Dateien.
    for (FileOp& op : batch)
        if (op.kind == FileOp::Kind::Delete)
            collectMetaAt(QFileInfo(op.path).absolutePath(), QFileInfo(op.path).fileName(), &op);
    for (qsizetype i = 0; i < batch.size(); ++i) {
        // Ein Wiederholen ohne Papierkorb wäre endgültig, der Schritt käme nie zurück.
        if (trashOnDisk(batch[i], false)) continue;
        refuse("FileDeleteFailed", { QFileInfo(batch.at(i).path).fileName() });
        ++m_suppressWatch;
        while (--i >= 0) renameAll(wayBack(batch.at(i)));
        --m_suppressWatch;
        return 4;
    }
    bool ordner = false;
    for (FileOp& op : batch) {
        bookTrash(op);
        ordner |= op.kind == FileOp::Kind::Folder;
    }
    if (ordner) reload();
    return 0;
}

// Ans Ende haengen - die Reihenfolge macht der Proxy.
void MediaModel::appendRowFor(const QString& filePath) {
    const QFileInfo fi(filePath);
    if (!fi.exists()) return;

    // Dieser Weg umgeht den Verzeichnis-Leser, also muss der Filter hier erneut stehen.
    if (fi.isHidden() && !AppSettings::instance().showHiddenFiles()) return;

    // Eine zurueckgeholte Begleitdatei darf nur als Kachel erscheinen, wenn der
    // Nutzer sie sehen will.
    const QString parent = fi.absolutePath();
    int scope = 0;
    if (parent != m_folder) {
        scope = m_scopeOfPath.value(parent, -1);
        if (scope <= 0 || scope >= m_scopes.size() || !m_scopes.at(scope).active)
            return;
    }

    // Der Sidecar-Name kommt aus dem Bereich - das Feld der laufenden Befuellung
    // war zu diesem Zeitpunkt laengst geleert.
    if (!m_showAllFiles && mg::isCompanionFile(fi.fileName(), sidecarOfScope(scope)))
        return;

    MediaItem item;
    item.filePath    = fi.filePath();
    item.displayName = fi.completeBaseName();
    item.fileSize    = fi.size();
    // refineType schaut nur bei mehrdeutigen Endungen in die Datei.
    item.type        = fi.isDir() ? MediaType::Folder
                                  : mg::refineType(fi.filePath(),
                                        MediaItem::detectType(fi.filePath()));
    item.dateTime    = fi.lastModified(QTimeZone::UTC);
    item.scope       = scope;
    if (item.isFolder()) {
        item.displayName = fi.fileName();      // nicht completeBaseName
        item.fileSize    = 0;
    }
    if (item.type == MediaType::Unknown && !m_showAllFiles) return;

    QVector<MediaItem> batch{ item };
    if (JsonStorage* st = storageForScope(scope)) {
        uebernehmeTags(*st, batch);
        const QString name = batch.first().fileName();
    }

    const int at = m_items.size();
    beginInsertRows(QModelIndex(), at, at);
    m_pathToRow.insert(batch.first().filePath, at);
    m_items.append(std::move(batch.first()));
    m_thumbUrls.append(QString());
    m_thumbState.append(0);
    m_selected.append(0);
    endInsertRows();
    emit countChanged();
}

// Pfad->Zeile-Hash neu aufbauen: alle nachfolgenden Indizes verschieben sich.
bool MediaModel::dropRowFor(const QString& filePath) {
    const int row = rowForPath(filePath);
    if (row < 0) return false;
    beginRemoveRows(QModelIndex(), row, row);
    m_items.removeAt(row);
    m_thumbUrls.removeAt(row);
    m_thumbState.removeAt(row);
    m_selected.removeAt(row);
    rebuildPathIndex();
    endRemoveRows();
    recountSelection();
    emit countChanged();
    return true;
}

void MediaModel::clearFileHistory() {
    if (m_undoOps.isEmpty() && m_redoOps.isEmpty()) return;
    m_undoOps.clear();
    m_redoOps.clear();
    emit fileHistoryChanged();
}

void MediaModel::collectMeta(const QString& fileName, FileOp* op) const {
    op->tags          = m_tagManager.tagsForFile(fileName);
    op->tagColors.clear();
    for (const QString& t : std::as_const(op->tags)) op->tagColors.insert(t, m_storage.tagColor(t));
    op->categoryIds   = m_tagManager.categoryIdsForFile(fileName);
}

void MediaModel::dropMeta(const QString& fileName, const FileOp* undone) {
    m_storage.removeFile(fileName);
    // Kategorien liegen nicht in den Datei-Metadaten, sondern in den Kategorien
    // selbst - ohne diesen Schritt bliebe der Name dort als Waise.
    for (const QString& id : m_tagManager.categoryIdsForFile(fileName))
        m_tagManager.removeFileFromCategory(id, fileName);
    const bool less = undone ? m_storage.dropUnused(undone->newTags, undone->newCategories)
                             : m_storage.dropDepartedIfEmpty();
    if (less) m_tagManager.notePersistedStateReloaded();     // Filterleiste und Seitenleiste
    m_storage.saveCurrentFolder();
}

void MediaModel::restoreMeta(const QString& fileName, FileOp& op) {
    op.newTags.clear();
    op.newCategories.clear();
    const QHash<QString, QColor> known = m_storage.tagColors();
    for (const QString& tag : std::as_const(op.tags)) {
        m_tagManager.addTagToFile(fileName, tag);
        if (known.contains(tag)) continue;
        op.newTags.append(tag);
        if (const QColor c = op.tagColors.value(tag); c.isValid()) m_storage.setTagColor(tag, c);
    }
    for (const QString& id : std::as_const(op.categoryIds))
        m_tagManager.addFileToCategory(id, fileName);
    if (op.categoryIds.isEmpty()) {
        for (const QString& name : std::as_const(op.categoryNames)) {
            QString id = categoryIdByName(m_tagManager.categories(), name);
            if (id.isEmpty()) {
                TagCategory fresh = TagCategory::create(name);
                fresh.color = QColor(0, 179, 161);
                m_tagManager.addCategory(fresh);
                op.newCategories.append(name);
                id = fresh.id;
            }
            m_tagManager.addFileToCategory(id, fileName);
        }
    }
    m_storage.saveCurrentFolder();
}

// Eigene, kurzlebige Instanz: die laufende JsonStorage gehoert dem offenen
// Ordner und darf nicht umgeschaltet werden.
void MediaModel::writeMetaToFolder(const QString& folder, const QString& fileName, FileOp& op) {
    if (op.tags.isEmpty() && op.categoryNames.isEmpty())
        return;
    JsonStorage dest;
    dest.loadFolder(folder);
    attachMeta(dest, fileName, op);
    dest.saveFolder(folder);
    emit folderMetaWritten(folder);
}

void MediaModel::removeMetaFromFolder(const QString& folder, const QString& fileName, const FileOp* undone) {
    JsonStorage dest;
    dest.loadFolder(folder);
    detachMeta(dest, fileName, undone);
    dest.saveFolder(folder);
    emit folderMetaWritten(folder);
}

namespace {
bool sameCriteria(const MediaProxyModel::FilterCriteria& a,
                  const MediaProxyModel::FilterCriteria& b) {
    return a.search == b.search && a.tags == b.tags && a.mode == b.mode
        && a.categoryActive == b.categoryActive
        && a.showImages == b.showImages && a.showVideos == b.showVideos
        && a.showAudio  == b.showAudio  && a.showPdfs   == b.showPdfs
        && a.showTexts  == b.showTexts;
}
}  // namespace

void MediaModel::applyDeepFilter(const MediaProxyModel::FilterCriteria& c,
                                 const QStringList& categoryNames) {
    if (!m_deepTimer.isSingleShot()) {
        m_deepTimer.setSingleShot(true);
        // Entprellt das Tippen: sonst sprangen die Treffer im Takt der Tastatur.
        m_deepTimer.setInterval(250);
        connect(&m_deepTimer, &QTimer::timeout, this, &MediaModel::startDeepScan);
    }

    if (c.isEmpty()) {
        // Filter weg: zurueck auf den Stand vor der Suche. Von Hand geoeffnete Ordner
        // bleiben offen, was die Suche aufklappte schliesst sich.
        m_deepTimer.stop();
        ++m_deepGeneration;
        if (m_deepCancel) m_deepCancel->store(true);
        if (m_deepActive) {
            m_deepActive = false;
            m_deepChain.clear();
            const QStringList back = m_deepSnapshot;
            m_deepSnapshot.clear();
            setExpandedFolders(back);
            // Der Proxy bewertet nur neu, was sich meldet.
            if (!m_items.isEmpty())
                emit dataChanged(index(0), index(m_items.size() - 1));
        }
        return;
    }

    if (!m_deepActive) {
        m_deepActive   = true;
        m_deepChain.clear();
        m_deepSnapshot = expandedFolders();     // Stand vor der Suche merken
        // Bis der Lauf Ergebnisse bringt, gehoert kein Ordner zum Ergebnis.
        if (!m_items.isEmpty())
            emit dataChanged(index(0), index(m_items.size() - 1));
    } else if (sameCriteria(m_deepCriteria, c)
               && m_deepCategoryNames == categoryNames) {
        return;                                  // nichts Neues zu suchen
    }
    m_deepCriteria      = c;
    m_deepCategoryNames = categoryNames;
    m_deepTimer.start();
}

void MediaModel::startDeepScan() {
    if (m_folder.isEmpty() || !m_deepActive) return;
    if (!m_deepPool) {
        // Ein Thread: die Suche ist Platten-Arbeit, ein Sidecar je Ordner.
        m_deepPool = new QThreadPool(this);
        m_deepPool->setMaxThreadCount(1);
    }
    // Ein laufender Lauf gehoert zu einem aelteren Suchtext.
    if (m_deepCancel) m_deepCancel->store(true);
    m_deepCancel = std::make_shared<std::atomic<bool>>(false);
    ++m_deepGeneration;
    m_deepPool->start(new DeepScanTask(QPointer<MediaModel>(this), m_folder,
                                       m_deepCriteria, m_deepCategoryNames,
                                       m_showAllFiles, m_deepGeneration, m_deepCancel));
}

void MediaModel::noteDeepMatches(const QStringList& folders, int generation) {
    if (generation != m_deepGeneration || !m_deepActive) return;
    // Kein frueher Ausstieg bei leerer Liste: ohne Treffer muss die Kette der
    // vorigen Suche verschwinden.
    if (qEnvironmentVariableIntValue("MG_DEEPLOG") >= 1 && !folders.isEmpty())
        m_deepFillTimer.start();

    // Jeder Treffer-Ordner UND seine Kette bis zum offenen Ordner - sonst waere der
    // Treffer aufgeklappt, aber nicht zu sehen.
    QSet<QString> chain;
    for (const QString& f : folders) {
        QString p = f;
        while (p.size() > m_folder.size() && p.startsWith(m_folder)) {
            chain.insert(p);
            const int cut = p.lastIndexOf(QLatin1Char('/'));
            if (cut <= 0) break;
            p = p.left(cut);
        }
    }
    m_deepChain = chain;

    const QSet<QString> next = m_expanded + chain;
    if (next != m_expanded)
        setExpandedFolders(QStringList(next.begin(), next.end()));
    // Auch ohne neue Zeilen muss die Sichtbarkeit neu bewertet werden.
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1));
}

QStringList MediaModel::visibleTags() const {
    QStringList out = m_storage.allTags();
    QSet<QString> seen(out.begin(), out.end());
    for (int scope = 1; scope < m_scopes.size(); ++scope) {
        if (!m_scopes.at(scope).active) continue;
        JsonStorage* st = m_scopeStorage.value(scope, nullptr);
        if (!st) continue;
        for (const QString& t : st->allTags())
            if (!seen.contains(t)) { seen.insert(t); out.append(t); }
    }
    // Deterministisch, sonst spraengen die Chips der Filterleiste bei jedem
    // Aufklappen umher.
    std::sort(out.begin() + m_storage.allTags().size(), out.end());
    return out;
}

QColor MediaModel::visibleTagColor(const QString& tag) const {
    // Nicht ueber JsonStorage::tagColor - das liefert fuer einen unbekannten Tag
    // eine Ersatzfarbe, und dann waere kennt ihn niemand nicht unterscheidbar.
    const QHash<QString, QColor> rootColors = m_storage.tagColors();
    const auto own = rootColors.constFind(tag);
    if (own != rootColors.constEnd()) return own.value();

    // Ueber den Bereichs-Index laufen, nicht ueber m_scopeStorage: dessen
    // QHash-Reihenfolge ist je Programmlauf anders ausgewuerfelt.
    for (int scope = 1; scope < m_scopes.size(); ++scope) {
        if (!m_scopes.at(scope).active) continue;
        JsonStorage* st = m_scopeStorage.value(scope, nullptr);
        if (!st) continue;
        const QHash<QString, QColor> cols = st->tagColors();
        const auto c = cols.constFind(tag);
        if (c != cols.constEnd()) return c.value();
    }
    return {};      // ungueltig = niemand im sichtbaren Baum kennt ihn
}

void MediaModel::fillCategoryFilesByScope(const QStringList& categoryNames,
                                          QHash<int, QSet<QString>>& out) const {
    if (categoryNames.isEmpty()) return;
    for (auto it = m_scopeStorage.constBegin(); it != m_scopeStorage.constEnd(); ++it) {
        const int scope = it.key();
        if (scope <= 0 || scope >= m_scopes.size() || !m_scopes.at(scope).active)
            continue;
        QSet<QString> files;
        std::function<void(const QList<TagCategory>&)> walk =
            [&](const QList<TagCategory>& list) {
                for (const TagCategory& c : list) {
                    if (categoryNames.contains(c.name))
                        for (const QString& f : c.files) files.insert(f);
                    walk(c.children);
                }
            };
        walk(it.value()->categoriesRef());
        out.insert(scope, files);
    }
}

bool MediaModel::isVisibleFolder(const QString& folderPath) const {
    if (folderPath.isEmpty()) return false;
    if (folderPath == m_folder) return true;
    const int s = m_scopeOfPath.value(folderPath, -1);
    return s > 0 && s < m_scopes.size() && m_scopes.at(s).active;
}

void MediaModel::remapExpanded(const QString& oldPath, const QString& newPath) {
    if (m_expanded.isEmpty() || oldPath.isEmpty()) return;
    const QString prefix = oldPath + QLatin1Char('/');
    QSet<QString> next;
    next.reserve(m_expanded.size());
    for (const QString& p : std::as_const(m_expanded)) {
        if (p == oldPath)                next.insert(newPath);
        else if (p.startsWith(prefix))   next.insert(newPath + p.mid(oldPath.size()));
        else                             next.insert(p);
    }
    m_expanded = next;
}

int MediaModel::createFolder(const QString& parentFolder, const QString& name) {
    const QString parent = parentFolder.isEmpty() ? m_folder : parentFolder;
    if (!isVisibleFolder(parent))    return 3;
    if (!usableName(name))     return 1;

    const QString target = QDir(parent).filePath(name.trimmed());
    // Ein gleichnamiger Eintrag jeder Art zaehlt als gibt es schon.
    if (QFileInfo::exists(target))   return 2;
    if (!QDir(parent).mkdir(name.trimmed())) return 3;

    reload();
    return 0;
}

int MediaModel::renameFolder(const QString& folderPath, const QString& newName) {
    clearRefusals();
    const int row = rowForPath(folderPath);
    const MediaItem* it = itemAt(row);
    if (!it || !it->isFolder())      return 3;
    if (!usableName(newName))  return 1;

    const QFileInfo fi(folderPath);
    const QString trimmed = newName.trimmed();
    if (trimmed == fi.fileName())    return 0;      // nichts zu tun
    const QString target = QDir(fi.absolutePath()).filePath(trimmed);
    if (QFileInfo::exists(target) || m_transferTargets.contains(target)) return 2;
    if (const QStringList held = stillHeld({ folderPath }); !held.isEmpty()) {
        refuse("FileRenameHeld", held);
        emit fileActionRefused();
        return 4;
    }

    ++m_suppressWatch;
    const bool ok = QDir().rename(folderPath, target);
    //  Zieht die Ablage nicht mit, liegt sie zwar noch da, passt aber nicht
    //  mehr zum Ordner - und der stuende ohne seine Tags da.
    if (ok) {
        const QString alt = QDir(target).filePath(mg::folderSidecarName(folderPath));
        const QString neu = QDir(target).filePath(mg::folderSidecarName(target));
        if (alt != neu && QFileInfo::exists(alt) && !QFileInfo::exists(neu))
            QFile::rename(alt, neu);
    }
    --m_suppressWatch;
    if (!ok) return 3;

    // Der Aufklapp-Zustand haengt an Pfaden - mitsamt Enkeln umhaengen.
    remapExpanded(folderPath, target);
    followRename(folderPath, target);
    reload();
    emit folderRenamed(folderPath, target);
    return 0;
}

bool MediaModel::deleteFolder(const QString& folderPath) {
    clearRefusals();
    const MediaItem* it = itemAt(rowForPath(folderPath));
    if (!it || !it->isFolder()) return false;
    const bool ok = deletePath(folderPath, 0);
    if (ok) reload();
    else    emit fileActionRefused();
    return ok;
}

qsizetype MediaModel::stepStart(const QVector<FileOp>& stack) {
    qsizetype i = stack.size() - 1;
    if (const int group = stack.last().group; group != 0)
        while (i > 0 && stack.at(i - 1).group == group) --i;
    return i;
}

void MediaModel::pushUndo(const FileOp& op, bool redo) {
    m_undoOps.push_back(op);
    // Ein Schritt ist auch eine Gruppe; ihr Anfang allein ließe sich nicht mehr im Ganzen zurücknehmen.
    const auto next = [this](qsizetype i) {
        const int group = m_undoOps.at(i++).group;
        while (group != 0 && i < m_undoOps.size() && m_undoOps.at(i).group == group) ++i;
        return i;
    };
    int steps = 0;
    for (qsizetype i = 0; i < m_undoOps.size(); i = next(i)) ++steps;
    if (steps > kMaxFileOps) m_undoOps.remove(0, next(0));
    if (!redo) m_redoOps.clear();          // neue Tat -> der Redo-Zweig ist überholt
    emit fileHistoryChanged();
}

template <typename Menge>
static QString freeTargetPath(const QString& destFolder, const QString& fileName,
                              const Menge& unterwegs) {
    const QFileInfo fi(fileName);
    const QString base = fi.completeBaseName();
    const QString suffix = fi.suffix().isEmpty() ? QString()
                                                 : QStringLiteral(".") + fi.suffix();
    QString candidate = QDir(destFolder).filePath(fileName);
    for (int n = 2; (mg::filegroup::occupied(candidate) || unterwegs.contains(candidate)) && n < 10000; ++n)
        candidate = QDir(destFolder).filePath(base + QStringLiteral(" (")
                                              + QString::number(n) + QStringLiteral(")") + suffix);
    return candidate;
}

QString MediaModel::transferTargetName(const QString& filePath,
                                       const QString& destFolder) const {
    const QString name = QFileInfo(filePath).fileName();
    if (name.isEmpty() || destFolder.isEmpty()) return {};
    return QFileInfo(freeTargetPath(destFolder, name, m_transferTargets)).fileName();
}

QStringList MediaModel::transferUnits(const QStringList& paths) const {
    return mg::filegroup::withoutCompanions(paths);
}

bool MediaModel::releaseEditors(const QString& filePath) {
    if (mg::OpenDocument::letGo(QStringList{ filePath } + mg::filegroup::companions(filePath))) return true;
    m_heldByEditor = QFileInfo(filePath).fileName();
    return false;
}

int MediaModel::transferToFolder(const QString& filePath, const QString& destFolder,
                                 bool move, int collision) {
    return startTransfer(filePath, destFolder, move, collision, false);
}

int MediaModel::startTransfer(const QString& filePath, const QString& destFolder,
                              bool move, int collision, bool redo) {
    m_heldByEditor.clear();
    if (!isFileRow(rowForPath(filePath))) return 2;     // fremde Datei / Ordner
    const QFileInfo src(filePath);
    if (!src.exists() || !QFileInfo(destFolder).isDir()) return 2;
    // Derselbe Ordner: Ersetzen wuerde die Datei mit sich selbst ueberschreiben.
    if (QFileInfo(src.absolutePath()).canonicalFilePath()
        == QFileInfo(destFolder).canonicalFilePath()) return 2;

    const QString name = src.fileName();
    QString target = QDir(destFolder).filePath(name);
    const bool unterwegs = m_transferTargets.contains(target);
    if (unterwegs || mg::filegroup::occupied(target)) {
        if (collision == 0) return 1;                 // Aufrufer fragt nach
        if (collision == 2) target = freeTargetPath(destFolder, name, m_transferTargets);
        else if (unterwegs) return 2;
    }
    const bool replace = collision == 1;
    // Auch die zu ersetzende: ihr Editor schriebe sonst über die neue.
    if ((move && !releaseEditors(filePath)) || (replace && !releaseEditors(target))) return 4;

    FileOp op;
    op.kind    = move ? FileOp::Kind::Move : FileOp::Kind::Delete;
    op.path    = filePath;
    op.movedTo = target;
    // Die Kategorien wandern ueber ihre Namen - vor dem Entfernen einsammeln.
    const QString srcFolder = src.absolutePath();
    collectMetaAt(srcFolder, name, &op);
    if (srcFolder == m_folder)
        op.categoryNames = m_tagManager.categoriesForFile(name);

    const QString ziel = mg::normalizedFolder(destFolder);
    const auto gruppe = std::make_shared<mg::filegroup::Transfer>(filePath, target, replace);
    if (move) {
        using Result = mg::filegroup::Transfer::Result;
        ++m_suppressWatch;
        const Result r = gruppe->rename();
        --m_suppressWatch;
        if (r == Result::Done) { bookTransfer(op, true, ziel, redo); return 0; }
        if (r == Result::Failed) return 2;
    }
    // Kopie oder anderes Dateisystem: das dauert so lange, wie die Platte braucht (500 MB auf einen Stick
    // rund 17 s), und stand vorher im GUI-Faden.
    ensureTransferPool();
    m_transferTargets.insert(target, PendingTransfer{ op, move, ziel, false, gruppe, replace, redo, 0, m_folder });
    m_transferPool->start(QRunnable::create(
        [owner = QPointer<MediaModel>(this), cancel = m_transferCancel, gruppe, target, move]() {
            // Beim Beenden: eine Kopie läuft zu Ende, eine Verschiebung bliebe ohne Tags doppelt liegen.
            const bool ok = gruppe->copy(move ? cancel.get() : nullptr);
            if (ok && !move) gruppe->accept();
            MediaModel* o = owner.data();
            if (!o || cancel->load(std::memory_order_relaxed)) return;
            QMetaObject::invokeMethod(o, [o, target, ok]() {
                o->finishTransfer(target, ok);
            }, Qt::QueuedConnection);
        }));
    return 3;
}

void MediaModel::ensureTransferPool() {
    if (m_transferPool) return;
    m_transferPool = new QThreadPool(this);
    m_transferPool->setMaxThreadCount(1);
    m_transferCancel = std::make_shared<std::atomic<bool>>(false);
}

void MediaModel::bookTransfer(FileOp op, bool move, const QString& destFolder, bool redo) {
    if (move) {
        const QFileInfo src(op.path);
        const QFileInfo dst(op.movedTo);
        ++m_suppressWatch;
        dropMetaAt(src.absolutePath(), src.fileName());
        //  Offenes Ziel: ins Gedaechtnis, sonst verwirft sein naechstes Speichern die Kategorien.
        restoreMetaAt(dst.absolutePath(), dst.fileName(), op);
        --m_suppressWatch;
        // Ohne Zeile ist der Ordner inzwischen verlassen, und der Rückweg gehört zum offenen Ordner.
        if (dropRowFor(op.path)) pushUndo(op, redo);
        for (const QString& c : mg::filegroup::companions(op.path)) dropRowFor(c);
        invalidateFolderCount(src.absolutePath());
    }
    // Auch beim Kopieren waechst der Zielordner.
    invalidateFolderCount(destFolder);
}

void MediaModel::finishTransfer(const QString& target, bool ok) {
    PendingTransfer lauf = m_transferTargets.take(target);
    for (const FileOp& o : std::as_const(lauf.batch)) m_transferTargets.remove(o.path);
    clearRefusals();
    if (lauf.undo) { finishUndo(lauf, ok); return; }
    FileOp& op = lauf.op;
    const bool move = lauf.move;
    // Die Kopie lief womöglich Sekunden; inzwischen kann jemand eine der beiden Dateien bearbeiten.
    const bool held = ok && move && (!releaseEditors(op.path) || (lauf.replace && !releaseEditors(op.movedTo)));
    if (held) { lauf.gruppe->rollback(); ok = false; }
    if (ok && move) {
        ++m_suppressWatch;
        ok = lauf.gruppe->removeSources();
        --m_suppressWatch;
    }
    if (ok) {
        // Während der Kopie vergebene Tags sollen mitwandern, solange der Quellordner noch offen ist.
        const QFileInfo src(op.path);
        if (move && storageForFolder(src.absolutePath())) {
            collectMetaAt(src.absolutePath(), src.fileName(), &op);
            if (src.absolutePath() == m_folder)
                op.categoryNames = m_tagManager.categoriesForFile(src.fileName());
        }
        bookTransfer(op, move, lauf.destFolder, lauf.redo);
    }
    if (lauf.redo && !ok) {
        if (held && m_folder == lauf.openFolder) m_redoOps.push_back(op);
        emit undoFinished(op.path, false);
        emit fileHistoryChanged();
    }
    emit transferFinished(op.path, op.movedTo, move, ok ? 0 : held ? 4 : 2);
}

void MediaModel::importFiles(const QStringList& sources, const QString& folder,
                             std::function<void(int, int)> done) {
    ensureTransferPool();
    m_importDone.append(std::move(done));
    m_transferPool->start(QRunnable::create(
        [owner = QPointer<MediaModel>(this), cancel = m_transferCancel, sources, folder]() {
            int copied = 0, skipped = 0;
            for (const QString& src : sources) {
                if (cancel->load(std::memory_order_relaxed)) break;
                const QFileInfo fi(src);
                if (!fi.exists() || fi.isDir()) continue;
                if (MediaItem::detectType(src) == MediaType::Unknown) continue;
                const QString dest = QDir(folder).filePath(fi.fileName());
                if (QFileInfo::exists(dest)) { ++skipped; continue; }
                if (QFile::copy(src, dest)) ++copied;
            }
            MediaModel* o = owner.data();
            if (!o || cancel->load(std::memory_order_relaxed)) return;
            // Der eine Faden arbeitet der Reihe nach, also gehört der vorderste Rückruf zu diesem Auftrag.
            QMetaObject::invokeMethod(o, [o, copied, skipped]() {
                const auto done = o->m_importDone.takeFirst();
                if (done) done(copied, skipped);
            }, Qt::QueuedConnection);
        }));
}

void MediaModel::adoptFile(const QString& filePath) {
    if (rowForPath(filePath) < 0) appendRowFor(filePath);
}

// Wahrheitsquelle ist m_selected, ein Byte je Zeile parallel zu m_items.

void MediaModel::noteSelectionChanged() {
    ++m_selRevision;
    emit selectionChanged();
}

void MediaModel::recountSelection() {
    int n = 0;
    for (const quint8 v : std::as_const(m_selected))
        if (v) ++n;
    if (n == m_selCount) return;
    m_selCount = n;
    noteSelectionChanged();
}

bool MediaModel::isSelected(const QString& filePath) const {
    const int row = rowForPath(mg::toLocalPath(filePath));
    return row >= 0 && row < m_selected.size() && m_selected.at(row) != 0;
}

void MediaModel::setSelected(const QString& filePath, bool on) {
    const int row = rowForPath(mg::toLocalPath(filePath));
    if (row < 0 || row >= m_selected.size()) return;
    const quint8 want = on ? 1 : 0;
    if (m_selected.at(row) == want) return;
    m_selected[row] = want;
    m_selCount += on ? 1 : -1;
    emitRow(row, { SelectedRole });
    noteSelectionChanged();
}

void MediaModel::toggleSelected(const QString& filePath) {
    setSelected(filePath, !isSelected(filePath));
}

void MediaModel::clearSelection() {
    if (m_selCount == 0) return;
    // In zusammenhaengenden Laeufen melden: 40 geleerte Kacheln waeren sonst 40
    // Signale, und jedes liesse das Zeilenmodell neu bauen.
    int runFirst = -1;
    for (int r = 0; r < m_selected.size(); ++r) {
        if (m_selected.at(r)) {
            m_selected[r] = 0;
            if (runFirst < 0) runFirst = r;
        } else if (runFirst >= 0) {
            emitRows(runFirst, r - 1, { SelectedRole });
            runFirst = -1;
        }
    }
    if (runFirst >= 0)
        emitRows(runFirst, m_selected.size() - 1, { SelectedRole });
    m_selCount = 0;
    noteSelectionChanged();
}

QStringList MediaModel::selectedPaths(bool filesOnly) const {
    QStringList out;
    out.reserve(m_selCount);
    for (int r = 0; r < m_selected.size() && r < m_items.size(); ++r) {
        if (!m_selected.at(r)) continue;
        if (filesOnly && m_items.at(r).isFolder()) continue;
        out.append(m_items.at(r).filePath);
    }
    return out;
}

QStringList MediaModel::selectedFileNames() const {
    QStringList out;
    out.reserve(m_selCount);
    for (int r = 0; r < m_selected.size() && r < m_items.size(); ++r) {
        if (!m_selected.at(r) || m_items.at(r).isFolder()) continue;
        out.append(m_items.at(r).fileName());
    }
    return out;
}

QStringList MediaModel::tagsOfSelection() const {
    QStringList out;
    bool first = true;
    for (int r = 0; r < m_selected.size() && r < m_items.size(); ++r) {
        if (!m_selected.at(r) || m_items.at(r).isFolder()) continue;
        const QStringList& t = m_items.at(r).tags;
        if (first) { out = t; first = false; continue; }
        for (int k = out.size() - 1; k >= 0; --k)
            if (!t.contains(out.at(k))) out.removeAt(k);
        if (out.isEmpty()) break;
    }
    return out;
}

void MediaModel::setTagOnSelection(const QString& tag, bool on) {
    // Ueber die Pfade statt die Zeilen - setTagOnRow schreibt in das Sidecar des
    // Ordners, dem die Zeile gehoert.
    const QStringList paths = selectedPaths(/*filesOnly=*/true);

    //  Die Ablage eines Unterordners schriebe sonst je Datei ganz neu, also quadratisch; gilt auch fuer neu entstehende.
    m_sammelSchreiben = true;
    for (auto it = m_scopeStorage.cbegin(); it != m_scopeStorage.cend(); ++it)
        it.value()->setDeferredSaves(true);

    for (const QString& path : paths) {
        const int row = rowForPath(path);
        if (row < 0) continue;
        const bool has = m_items.at(row).tags.contains(tag);
        if (has == on) continue;
        setTagOnRow(row, tag, on);
    }

    m_sammelSchreiben = false;
    for (auto it = m_scopeStorage.cbegin(); it != m_scopeStorage.cend(); ++it) {
        it.value()->flushPendingSave();
        it.value()->setDeferredSaves(false);
    }
}

QVector<int> MediaModel::selectedRows() const {
    QVector<int> out;
    out.reserve(m_selCount);
    for (int r = 0; r < m_selected.size(); ++r)
        if (m_selected.at(r)) out.append(r);
    return out;
}

void MediaModel::setSelectedRows(const QVector<int>& sortedRows) {
    // Gemeldet wird nur, was sich wirklich aendert - der Auswahlrahmen ruft das je
    // Mausbewegung.
    int k = 0;
    int n = 0;
    int lo = -1, hi = -1;
    for (int r = 0; r < m_selected.size(); ++r) {
        while (k < sortedRows.size() && sortedRows.at(k) < r) ++k;
        const quint8 want = (k < sortedRows.size() && sortedRows.at(k) == r) ? 1 : 0;
        if (want) ++n;
        if (m_selected.at(r) == want) continue;
        m_selected[r] = want;
        if (lo < 0) lo = r;
        hi = r;
    }
    // Eine Meldung ueber den ganzen Bereich: der Rahmen aendert in Ansichts-Ordnung, nicht in Modellordnung.
    if (lo >= 0)
        emitRows(lo, hi, { SelectedRole });
    m_selCount = n;
    // Gemeldet wird, sobald sich irgendetwas aendert - ein wandernder Rahmen kann
    // gleich viele, aber andere Kacheln treffen.
    if (lo >= 0)
        noteSelectionChanged();
}

int MediaModel::deleteSelected() {
    clearRefusals();
    // Erst Dateien, dann Ordner unter einer Gruppennummer.
    QStringList files, folders;
    for (int r = 0; r < m_selected.size() && r < m_items.size(); ++r) {
        if (!m_selected.at(r)) continue;
        if (m_items.at(r).isFolder()) folders.append(m_items.at(r).filePath);
        else                          files.append(m_items.at(r).filePath);
    }
    if (files.isEmpty() && folders.isEmpty()) return 0;

    const int group = (files.size() + folders.size() > 1) ? ++m_opGroup : 0;
    int done = 0, doneFolders = 0;
    for (const QString& path : std::as_const(files))   done += deletePath(path, group);
    for (const QString& path : std::as_const(folders)) doneFolders += deletePath(path, group);
    if (doneFolders > 0)
        reload();               // EINMAL, nicht je Ordner
    done += doneFolders;
    if (done > 0)
        recountSelection();
    return done;
}

bool MediaModel::deleteItem(const QString& filePath) {
    clearRefusals();
    if (!isFileRow(rowForPath(filePath)))
        return false;
    const bool ok = deletePath(filePath, 0);
    if (!ok) emit fileActionRefused();
    return ok;
}

bool MediaModel::deletePath(const QString& path, int group) {
    // Eine Begleitdatei in der Auswahl kann mit ihrer Datei schon weg sein.
    const MediaItem* it = itemAt(rowForPath(path));
    if (!it) return false;
    FileOp op;
    op.kind  = it->isFolder() ? FileOp::Kind::Folder : FileOp::Kind::Delete;
    op.path  = path;
    op.group = group;
    if (const QStringList held = stillHeld({ path }); !held.isEmpty()) {
        refuse("FileDeleteHeld", held);
        return false;
    }
    const bool file = op.kind == FileOp::Kind::Delete;
    if (file) collectMetaAt(QFileInfo(path).absolutePath(), QFileInfo(path).fileName(), &op);
    // Ein Ordner wird nie rekursiv geloescht: ohne Papierkorb gibt es keinen Rueckweg.
    if (!trashOnDisk(op, file)) {
        refuse(file ? "FileDeleteFailed" : "DeleteFolderNoTrash", { QFileInfo(path).fileName() });
        return false;
    }
    bookTrash(op);
    // Nur was im Papierkorb liegt, ist zurueckholbar.
    if (!op.trashPath.isEmpty()) pushUndo(op);
    else                         clearFileHistory();
    return true;
}

// Scheitert der Rueckweg, bleibt alles wie es ist.
int MediaModel::undoMove(const FileOp& op) {
    if (op.movedTo.isEmpty() || !QFileInfo::exists(op.movedTo)
        || !QFileInfo(QFileInfo(op.path).absolutePath()).isDir()) {
        refuse("FileUndoLost", { QFileInfo(op.path).fileName() });
        return 2;
    }
    if (mg::filegroup::occupied(op.path) || m_transferTargets.contains(op.path)) return 4;
    if (!releaseEditors(op.movedTo)) return 4;

    using Result = mg::filegroup::Transfer::Result;
    ++m_suppressWatch;
    const Result r = mg::filegroup::Transfer(op.movedTo, op.path, false).rename();
    --m_suppressWatch;
    if (r == Result::Failed) return 4;
    if (r == Result::NotRenamable) { startUndoCopy({ op }, {}); return 3; }
    bookUndo(op);
    appendRowFor(op.path);
    return 0;
}

void MediaModel::bookUndo(FileOp op) {
    const QFileInfo ziel(op.path);
    ++m_suppressWatch;
    if (op.kind == FileOp::Kind::Move)
        dropMetaAt(QFileInfo(op.movedTo).absolutePath(), QFileInfo(op.movedTo).fileName(), &op);
    restoreMetaAt(ziel.absolutePath(), ziel.fileName(), op);
    --m_suppressWatch;
    invalidateFolderCount(ziel.absolutePath());
    const bool move = op.kind == FileOp::Kind::Move;
    if (move) invalidateFolderCount(QFileInfo(op.movedTo).absolutePath());
    // Der Nachleser hilft hier nicht: nach dem Rückweg gleicht der Fingerabdruck wieder dem von vorher.
    if (!m_showAllFiles || m_fillTimer.isActive() || hasMoreToFill()) return;
    for (const QString& c : mg::filegroup::companions(op.path, !move)) adoptFile(c);
}

namespace {
// Erst alle Kopien, dann der Papierkorb: bis dahin fehlt dort nichts.
bool moveAcross(const Paare& paare, const std::atomic<bool>& cancel) {
    for (qsizetype i = 0; i < paare.size(); ++i) {
        const bool ok = QFile::copy(paare.at(i).first, paare.at(i).second);
        if (ok && !cancel.load(std::memory_order_relaxed)) continue;
        // Scheiterte die Kopie selbst, gehört eine Datei am Ziel jemand anderem.
        for (qsizetype k = ok ? i : i - 1; k >= 0; --k) QFile::remove(paare.at(k).second);
        return false;
    }
    for (const auto& p : paare) QFile::remove(p.first);
    return true;
}
}  // namespace

void MediaModel::startUndoCopy(const QVector<FileOp>& batch, const QList<std::pair<QString, QString>>& paare) {
    ensureTransferPool();
    const FileOp& op = batch.first();
    std::shared_ptr<mg::filegroup::Transfer> gruppe;
    if (op.kind == FileOp::Kind::Move)
        gruppe = std::make_shared<mg::filegroup::Transfer>(op.movedTo, op.path, false);
    PendingTransfer lauf{ op, true, m_folder, true, gruppe };
    lauf.stackPos = stepStart(m_undoOps);
    lauf.batch    = batch;
    // Jeder Name der Gruppe ist bis zum Ende vergeben.
    for (const FileOp& o : batch) {
        PendingTransfer platz;
        platz.op = o;
        m_transferTargets.insert(o.path, platz);
    }
    m_transferTargets.insert(op.path, lauf);
    m_transferPool->start(QRunnable::create(
        [owner = QPointer<MediaModel>(this), cancel = m_transferCancel, paare, gruppe, target = op.path]() {
            const bool ok = gruppe ? gruppe->copy(cancel.get()) : moveAcross(paare, *cancel);
            MediaModel* o = owner.data();
            if (!o || cancel->load(std::memory_order_relaxed)) return;
            QMetaObject::invokeMethod(o, [o, target, ok]() {
                o->finishTransfer(target, ok);
            }, Qt::QueuedConnection);
        }));
}

void MediaModel::finishUndo(const PendingTransfer& lauf, bool ok) {
    const FileOp& op = lauf.op;
    if (ok && lauf.gruppe) {
        ++m_suppressWatch;
        ok = releaseEditors(op.movedTo) && lauf.gruppe->removeSources();
        if (!ok) lauf.gruppe->rollback();
        --m_suppressWatch;
    }
    if (ok) {
        for (const FileOp& o : lauf.batch) {
            bookUndo(o);
            // Der Nachleser kann die Datei schon gebracht haben, ein laufendes Fuellen liest sie selbst.
            if (rowForPath(o.path) < 0 && !m_fillTimer.isActive() && !hasMoreToFill())
                appendRowFor(o.path);
        }
        // Der Stapel gehoert zum Ordner, der beim Start offen war.
        if (m_folder == lauf.destFolder) m_redoOps += lauf.batch;
    } else if (m_folder == lauf.destFolder && QFileInfo::exists(lauf.gruppe ? op.movedTo : op.trashPath)) {
        qsizetype at = qMin(lauf.stackPos, m_undoOps.size());
        for (const FileOp& o : lauf.batch) m_undoOps.insert(at++, o);
    }
    emit undoFinished(op.path, ok);
    emit fileHistoryChanged();
}

namespace {
QString companionPathOf(const QString& filePath, int kind) {
    if (kind == 1) {
        const QString neu = mg::editsidecar::pfad(filePath);
        return QFileInfo::exists(neu) ? neu : mg::editsidecar::altPfad(filePath);
    }
    if (kind == 2) return filePath + QStringLiteral(".bak");
    return QString();
}
}  // namespace

int MediaModel::companionKinds(const QString& filePath) const {
    const QString p = mg::toLocalPath(filePath);
    int mask = 0;
    if (QFileInfo::exists(companionPathOf(p, 1))) mask |= 1;
    if (QFileInfo::exists(companionPathOf(p, 2))) mask |= 2;
    return mask;
}

bool MediaModel::removeCompanion(const QString& filePath, int kind) {
    clearRefusals();
    const QString p  = mg::toLocalPath(filePath);
    if (!isFileRow(rowForPath(p)))
        return false;
    const QString cp = companionPathOf(p, kind);
    if (cp.isEmpty() || !QFileInfo::exists(cp))
        return false;

    FileOp op;
    op.kind = FileOp::Kind::Companion;
    op.path = cp;                       // die BEGLEITdatei ist hier der Vorgang
    const auto stop = [&](const char* key, const QStringList& names) {
        refuse(key, names);
        emit fileActionRefused();
        return false;
    };
    if (const QStringList held = stillHeld({ cp }); !held.isEmpty()) return stop("FileNotesHeld", held);
    if (!trashOnDisk(op, true)) return stop("FileDeleteFailed", { QFileInfo(cp).fileName() });
    bookTrash(op);
    // Nur was im Papierkorb liegt, ist zurueckholbar.
    if (!op.trashPath.isEmpty()) pushUndo(op);
    else                         clearFileHistory();
    return true;
}

bool MediaModel::undoFileOp() {
    clearRefusals();
    while (!m_undoOps.isEmpty()) {
        const qsizetype first = stepStart(m_undoOps);
        const QVector<FileOp> batch = m_undoOps.mid(first);
        // Verschiebungen stehen immer allein im Stapel.
        const int r = batch.first().kind == FileOp::Kind::Move ? undoMove(batch.first()) : restoreTrashed(batch);
        if (r == 4) return false;
        m_undoOps.resize(first);
        // Eine laufende Kopie kommt erst mit ihrem Ende auf den Redo-Stapel.
        if (r == 0) m_redoOps += batch;
        emit fileHistoryChanged();
        // Verloren: genannt ist der Schritt, der nächste ältere bleibt erreichbar.
        if (r != 2) return true;
    }
    return false;
}

bool MediaModel::redoFileOp() {
    clearRefusals();
    while (!m_redoOps.isEmpty()) {
        const qsizetype first = stepStart(m_redoOps);
        QVector<FileOp> batch = m_redoOps.mid(first);
        const FileOp op = batch.first();
        m_redoOps.resize(first);
        int r = 0;
        if (op.kind == FileOp::Kind::Move) {
            // Ueber denselben Weg wie beim ersten Mal, damit die Metadaten mitwandern; er legt auch selbst ab.
            r = startTransfer(op.path, QFileInfo(op.movedTo).absolutePath(), /*move=*/true, /*collision=*/2, /*redo=*/true);
            if (r == 1 || r == 2) { refuse("FileRedoLost", { QFileInfo(op.path).fileName() }); r = 2; }
        } else {
            r = trashAgain(batch);
            if (r == 0) for (const FileOp& o : std::as_const(batch)) pushUndo(o, true);
        }
        if (r == 4) { m_redoOps += batch; return false; }
        emit fileHistoryChanged();
        if (r != 2) return true;
    }
    return false;
}

QString MediaModel::undoFileOpName() const {
    return m_undoOps.isEmpty() ? QString()
                               : QFileInfo(m_undoOps.last().path).fileName();
}

QString MediaModel::redoFileOpName() const {
    return m_redoOps.isEmpty() ? QString()
                               : QFileInfo(m_redoOps.last().path).fileName();
}

// 1 bei Einzelvorgang, sonst die Gruppenlaenge - daran haengt das und N weitere.
int MediaModel::undoFileOpCount() const {
    return m_undoOps.isEmpty() ? 0 : int(m_undoOps.size() - stepStart(m_undoOps));
}

int MediaModel::redoFileOpCount() const {
    return m_redoOps.isEmpty() ? 0 : int(m_redoOps.size() - stepStart(m_redoOps));
}

// Fuer den offenen Ordner ueber den TagManager - nur so erfahren Seitenleiste
// und Filter davon; ein Unterordner hat keinen.
void MediaModel::setTagOnRow(int row, const QString& tag, bool on) {
    MediaItem& it = m_items[row];
    const QString name = it.fileName();

    // Die eigene Aenderung darf den Watcher nicht in ein reload() treiben.
    ++m_suppressWatch;
    if (it.scope == 0) {
        if (on) m_tagManager.addTagToFile(name, tag);
        else    m_tagManager.removeTagFromFile(name, tag);
        it.tags = m_tagManager.tagsForFile(name);
    } else if (JsonStorage* st = storageForScope(it.scope)) {
        QStringList tags = st->getTags(name);
        // Sidecar eines Unterordners, nicht ueber den TagManager: ausdruecklich in den Undo-Schritt aufnehmen.
        if (on != tags.contains(tag))
            m_tagManager.noteForeignFolder(st->folderPath(),
                mg::tagmark::mkCounted(on ? 1 : 0, on ? 0 : 1,
                                       mg::tagmark::Thing::Tag, tag, {}));
        bool changed = false;
        if (on && !tags.contains(tag)) {
            tags.append(tag);
            st->ensureTagRegistered(tag);
            const QHash<QString, QColor> colors = m_storage.tagColors();
            const auto c = colors.constFind(tag);
            if (c != colors.constEnd()) st->setTagColor(tag, c.value());
            changed = true;
        } else if (!on && tags.removeAll(tag) > 0) {
            changed = true;
        }
        if (changed) {
            st->setTags(name, tags);
            st->saveCurrentFolder();
        }
        it.tags = st->getTags(name);
    }
    --m_suppressWatch;

    emitRow(row, { TagsRole });
}

// nullptr, wenn die Datei nicht zur Ansicht gehoert; row liefert die Zeile mit.
JsonStorage* MediaModel::storageOfFile(const QString& filePath, int* row) {
    const int r = rowForPath(filePath);
    if (row) *row = r;
    if (!isFileRow(r)) return nullptr;
    return storageForScope(m_items.at(r).scope);
}

QStringList MediaModel::tagsOfFile(const QString& filePath) const {
    const int r = rowForPath(filePath);
    return isFileRow(r) ? m_items.at(r).tags : QStringList();
}

void MediaModel::removeTag(const QString& filePath, const QString& tag) {
    const int row = rowForPath(filePath);
    if (row < 0 || tag.isEmpty() || !isFileRow(row)) return;
    if (!m_items.at(row).tags.contains(tag)) return;
    setTagOnRow(row, tag, false);
}

// Beantwortet aus der Datei: weicht das Aenderungs- vom Erstellungsdatum ab,
// fuehrt Zuruecksetzen zu etwas. Kein Merker noetig.
bool MediaModel::hasCustomDate(const QString& filePath) const {
    const QFileInfo fi(mg::toLocalPath(filePath));
    const QDateTime born = fi.birthTime(QTimeZone::UTC);
    const QDateTime mod  = fi.lastModified(QTimeZone::UTC);
    return born.isValid() && mod.isValid() && born != mod;
}

QDateTime MediaModel::customDate(const QString& filePath) const {
    const int r = rowForPath(filePath);
    return isFileRow(r) ? m_items.at(r).dateTime.toLocalTime() : QDateTime();
}

void MediaModel::setCustomDate(const QString& filePath, const QDateTime& dt) {
    const int row = rowForPath(filePath);
    if (!isFileRow(row)) return;

    // Das Datum gehoert an die Datei und nur dorthin - dieselbe Angabe zweimal zu
    // fuehren hiesse nur, dass sie auseinanderlaeuft.
    ++m_suppressWatch;
    bool wroteFile = false;
    {
        QFile f(filePath);
        if (f.open(QIODevice::ReadWrite)) {
            wroteFile = f.setFileTime(dt, QFileDevice::FileModificationTime);
            f.close();
        }
    }
    --m_suppressWatch;

    if (!wroteFile) {
        // Schreibgeschuetzt oder fremdes Dateisystem: dann passiert nichts.
        emit fileDateNotWritten(QFileInfo(filePath).fileName());
        return;
    }

    // Zuruecklesen: manche Dateisysteme (FAT) runden auf zwei Sekunden.
    const QDateTime after = QFileInfo(filePath).lastModified(QTimeZone::UTC);
    m_items[row].dateTime = after.isValid() ? after : dt;
    emitRow(row, { DateTimeRole });
}

void MediaModel::clearCustomDate(const QString& filePath) {
    const int row = rowForPath(filePath);
    if (!isFileRow(row)) return;

    // Zurueck heisst auf das Erstellungsdatum - es aendert sich nie, man kommt also
    // immer an denselben Punkt zurueck.
    const QDateTime born = QFileInfo(filePath).birthTime(QTimeZone::UTC);
    if (!born.isValid()) {
        emit fileDateNotWritten(QFileInfo(filePath).fileName());
        return;
    }

    ++m_suppressWatch;
    bool wrote = false;
    {
        QFile f(filePath);
        if (f.open(QIODevice::ReadWrite)) {
            wrote = f.setFileTime(born, QFileDevice::FileModificationTime);
            f.close();
        }
    }
    --m_suppressWatch;

    if (!wrote) { emit fileDateNotWritten(QFileInfo(filePath).fileName()); return; }

    m_items[row].dateTime = QFileInfo(filePath).lastModified(QTimeZone::UTC);
    emitRow(row, { DateTimeRole });
}

QColor MediaModel::fileTextPdfColor(const QString& filePath) const {
    const QString p = mg::toLocalPath(filePath);
    const int r = rowForPath(p);
    if (!isFileRow(r)) return {};
    auto* self = const_cast<MediaModel*>(this);
    JsonStorage* st = self->storageForScope(m_items.at(r).scope);
    return st ? st->textPdfColor(m_items.at(r).fileName()) : QColor();
}

bool MediaModel::hasFileTextPdfColor(const QString& filePath) const {
    return fileTextPdfColor(filePath).isValid();
}

void MediaModel::setFileTextPdfColor(const QString& filePath, const QColor& c) {
    int row = -1;
    JsonStorage* st = storageOfFile(mg::toLocalPath(filePath), &row);
    if (!st) return;
    ++m_suppressWatch;
    st->setTextPdfColor(m_items.at(row).fileName(), c);
    st->saveCurrentFolder();
    --m_suppressWatch;
}

void MediaModel::clearFileTextPdfColor(const QString& filePath) {
    int row = -1;
    JsonStorage* st = storageOfFile(mg::toLocalPath(filePath), &row);
    if (!st) return;
    ++m_suppressWatch;
    st->clearTextPdfColor(m_items.at(row).fileName());
    st->saveCurrentFolder();
    --m_suppressWatch;
}

QVariantMap MediaModel::fileInfo(const QString& filePath) const {
    QVariantMap m;
    const QFileInfo fi(filePath);
    if (!fi.exists()) return m;

    m.insert(QStringLiteral("name"), fi.fileName());
    m.insert(QStringLiteral("path"), fi.absoluteFilePath());
    m.insert(QStringLiteral("folder"), fi.absolutePath());
    m.insert(QStringLiteral("isFolder"), fi.isDir());
    m.insert(QStringLiteral("bytes"), fi.isDir() ? qint64(-1) : fi.size());
    //  Nicht jedes Dateisystem kennt ein Erstelldatum; die Oberflaeche laesst
    //  die Zeile dann weg, statt etwas zu erfinden.
    m.insert(QStringLiteral("created"), fi.birthTime());
    m.insert(QStringLiteral("modified"), fi.lastModified());

    //  Derselbe Typname wie auf der Kachel; fuer Fremdpfade frisch bestimmt.
    const int row = rowForPath(filePath);
    if (const MediaItem* it = itemAt(row)) {
        m.insert(QStringLiteral("typeLabel"), typeLabel(*it));
        m.insert(QStringLiteral("mediaType"), int(it->type));
    } else {
        MediaItem tmp;
        tmp.filePath = filePath;
        tmp.type = fi.isDir() ? MediaType::Folder
                              : mg::refineType(filePath, MediaItem::detectType(filePath));
        m.insert(QStringLiteral("typeLabel"), typeLabel(tmp));
        m.insert(QStringLiteral("mediaType"), int(tmp.type));
    }
    return m;
}

void MediaModel::toggleTag(const QString& filePath, const QString& tag) {
    const int row = rowForPath(filePath);
    if (row < 0 || tag.isEmpty() || !isFileRow(row)) return;
    setTagOnRow(row, tag, !m_items.at(row).tags.contains(tag));
}

void MediaModel::addTag(const QString& filePath, const QString& tag) {
    const int row = rowForPath(filePath);
    if (row < 0 || tag.isEmpty() || !isFileRow(row)) return;
    if (m_items.at(row).tags.contains(tag)) return;   // schon dran
    setTagOnRow(row, tag, true);
}

quint64 MediaModel::ordnerFingerabdruck() const {
    if (m_folder.isEmpty()) return 0;
    const QString sidecar = mg::folderSidecarName(m_folder);
    quint64 h = kFingerBasis;
    //  Derselbe Hidden-Filter wie beim Fuellen. Ohne ihn saehen die beiden Wege
    //  verschiedene Eintraege, sobald versteckte Dateien gezeigt werden.
    QDirIterator it(m_folder,
                    QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | hiddenFlag());
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        if (imFingerabdruck(fi.isDir(), fi.fileName(), sidecar)) { mischeFinger(h, fi); continue; }
        //  Gezeigte Begleitdateien zaehlen mit, aber nur der Name: mit Datum loeste jede Tag-Aenderung einen Neubau aus.
        if (m_showAllFiles) h += eintragsFinger(fi.fileName(), 0, 0);
    }
    return h;
}

MediaModel::FolderListing MediaModel::scanFolder(const QString& folder, bool showAll,
                                                 QDir::Filters hidden,
                                                 const std::atomic<bool>& cancel) {
    FolderListing l;
    l.finger = kFingerBasis;
    const QString sidecar = mg::folderSidecarName(folder);
    QDirIterator it(folder, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | hidden);
    while (it.hasNext() && !cancel.load(std::memory_order_relaxed)) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        VorabEintrag e;
        e.ordner  = fi.isDir();
        e.pfad    = fi.filePath();
        e.name    = anzeigeName(fi, e.ordner);
        e.msecs   = fi.lastModified(QTimeZone::UTC).toMSecsSinceEpoch();
        e.groesse = fi.size();
        const QString name = fi.fileName();
        if (imFingerabdruck(e.ordner, name, sidecar))
            l.finger += eintragsFinger(name, e.groesse, e.msecs);
        else if (showAll)
            l.finger += eintragsFinger(name, 0, 0);
        else
            continue;
        l.entries.append(std::move(e));
    }
    return l;
}

//  Zeilen anfuegen, entfernen und auffrischen statt neu aufzubauen: Auswahl, Miniaturen und Rollstand bleiben.
void MediaModel::applyListing(const FolderListing& stand) {
    if (stand.finger == m_dirFinger) return;
    //  Mitten im Fuellen fehlen Zeilen, die nur noch nicht gelesen sind; dort bleibt der Neuaufbau.
    if (m_fingerValid || m_fillTimer.isActive() || hasMoreToFill()) {
        reload();
        emit folderContentsChanged();
        return;
    }
    m_dirFinger = stand.finger;

    const QString sidecar = sidecarOfScope(0);
    QBitArray gesehen(m_items.size());
    QVector<MediaItem> neu;
    QStringList neuLesen;      // aufgeklappte Unterordner mit geaendertem Inhalt
    for (const VorabEintrag& e : stand.entries) {
        const int row = m_pathToRow.value(e.pfad, -1);
        //  Der Stand kann aelter sein als eine eigene Dateiaktion, deshalb zaehlt bei jeder Abweichung die Platte.
        if (row < 0 || m_items.at(row).isFolder() != e.ordner) {
            MediaItem item;
            item.filePath    = e.pfad;
            item.displayName = e.name;
            item.dateTime    = QDateTime::fromMSecsSinceEpoch(e.msecs, QTimeZone::UTC);
            item.scope       = 0;
            if (e.ordner) {
                item.type = MediaType::Folder;
            } else {
                if (!m_showAllFiles && mg::isCompanionFile(mg::baseNameView(e.pfad).toString(), sidecar))
                    continue;
                item.type = mg::refineType(e.pfad, MediaItem::detectType(e.pfad));
                if (item.type == MediaType::Unknown && !m_showAllFiles) continue;
                item.fileSize = e.groesse;
            }
            if (QFileInfo::exists(e.pfad)) neu.append(std::move(item));
            continue;
        }
        gesehen.setBit(row);
        MediaItem& it = m_items[row];
        const qint64 groesse = e.ordner ? 0 : e.groesse;
        if (it.fileSize == groesse && it.dateTime.toMSecsSinceEpoch() == e.msecs) continue;
        it.fileSize = groesse;
        it.dateTime = QDateTime::fromMSecsSinceEpoch(e.msecs, QTimeZone::UTC);
        emitRow(row, {});
        if (e.ordner) {
            invalidateFolderCount(e.pfad);
            const int s = m_scopeOfPath.value(e.pfad, -1);
            if (s > 0 && m_scopes.at(s).active) neuLesen.append(e.pfad);
        } else if (m_thumbState.at(row) == 1 || m_thumbState.at(row) == 2) {
            //  Das alte Bild bleibt stehen, bis das neue geliefert ist.
            m_loader.requestThumbnail(e.pfad);
        }
    }

    //  Verschwundene Zeilen des offenen Ordners; ein aufgeklappter Unterordner nimmt seinen Unterbaum mit.
    QSet<int> bereiche;
    QVector<int> weg;
    for (int r = 0; r < gesehen.size(); ++r) {
        const MediaItem& it = m_items.at(r);
        if (it.scope != 0 || gesehen.testBit(r)) continue;
        const bool ordner = it.isFolder();
        if (QFileInfo::exists(it.filePath) && QFileInfo(it.filePath).isDir() == ordner) continue;
        weg.append(r);
        const int s = ordner ? m_scopeOfPath.value(it.filePath, -1) : -1;
        if (s > 0 && m_scopes.at(s).active) { bereiche.insert(s); collectDescendantScopes(s, bereiche); }
    }
    for (const QString& pfad : std::as_const(neuLesen)) {
        const int s = m_scopeOfPath.value(pfad);
        bereiche.insert(s);
        collectDescendantScopes(s, bereiche);
    }
    if (!bereiche.isEmpty()) {
        //  Die Zeilennummern in `weg` gelten nach dem Wegraeumen der Unterbaeume nicht mehr.
        QStringList pfade;
        for (int r : std::as_const(weg)) pfade.append(m_items.at(r).filePath);
        removeRowsOfScopes(bereiche);
        weg.clear();
        for (const QString& p : std::as_const(pfade)) weg.append(m_pathToRow.value(p));
        std::sort(weg.begin(), weg.end());
    }
    for (int i = weg.size() - 1; i >= 0; ) {
        const int last = weg.at(i);
        while (i > 0 && weg.at(i - 1) == weg.at(i) - 1) --i;
        const int first = weg.at(i--);
        const int n = last - first + 1;
        beginRemoveRows(QModelIndex(), first, last);
        for (int r = first; r <= last; ++r) m_loader.cancelThumbnail(m_items.at(r).filePath);
        m_items.remove(first, n);
        m_thumbUrls.remove(first, n);
        m_thumbState.remove(first, n);
        m_selected.remove(first, n);
        endRemoveRows();
    }
    if (!weg.isEmpty()) {
        rebuildPathIndex();
        recountSelection();
    }

    if (!neu.isEmpty()) {
        if (JsonStorage* st = storageForScope(0)) uebernehmeTags(*st, neu);
        const int first = m_items.size();
        beginInsertRows(QModelIndex(), first, first + neu.size() - 1);
        for (auto& item : neu) {
            m_pathToRow.insert(item.filePath, m_items.size());
            m_items.append(std::move(item));
            m_thumbUrls.append(QString());
            m_thumbState.append(0);
            m_selected.append(0);
        }
        endInsertRows();
    }
    if (!weg.isEmpty() || !neu.isEmpty()) emit countChanged();

    //  Geaenderte und neue aufgeklappte Unterordner lesen sich ueber den gewohnten Fuellweg wieder ein.
    queueExpandedFolders(0);
    if (hasMoreToFill()) {
        for (int s : std::as_const(m_scanQueue))
            if (!m_watcher->directories().contains(m_scopes.at(s).path)) m_watcher->addPath(m_scopes.at(s).path);
        m_fillTimer.start();
    }
    emit folderContentsChanged();
}

void MediaModel::onDirectoryChanged() {
    if (m_suppressWatch > 0) return;     // interne Mutation, kein Reload
    rescanChanges();
}

void MediaModel::rescanChanges() {
    if (m_folder.isEmpty()) return;
    if (!m_countPool) {
        m_countPool = new QThreadPool(this);
        m_countPool->setMaxThreadCount(1);
    }
    if (m_watchCancel) m_watchCancel->store(true);
    m_watchCancel = std::make_shared<std::atomic<bool>>(false);
    //  Der Durchgang liest Groesse und Datum jeder Datei; im GUI-Faden war das der laengste Block der Galerie.
    m_countPool->start(QRunnable::create(
        [owner = QPointer<MediaModel>(this), cancel = m_watchCancel, folder = m_folder,
         showAll = m_showAllFiles, hidden = hiddenFlag()]() {
            FolderListing stand = scanFolder(folder, showAll, hidden, *cancel);
            MediaModel* o = owner.data();
            if (!o || cancel->load(std::memory_order_relaxed)) return;
            QMetaObject::invokeMethod(o, [o, cancel, stand = std::move(stand)]() {
                if (!cancel->load(std::memory_order_relaxed)) o->applyListing(stand);
            }, Qt::QueuedConnection);
        }), 1);
}
