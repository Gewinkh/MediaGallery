#include "core/OpenDocuments.h"
#include "core/PathUtils.h"

#include <QFileInfo>
#include <QMutex>
#include <QSet>
#include <algorithm>

namespace mg {

namespace {

struct Write {
    QString key, path;
    bool operator==(const Write&) const = default;
};

struct Register {
    QList<OpenDocument*> documents;
    QMutex               lock;          // nur für `writes`: ein Vorgang endet im Arbeitsfaden
    QList<Write>         writes;
};

Register& reg() {
    static Register r;
    return r;
}

// Beide Hälften können denselben Ordner über verschiedene Wege offen haben. Den Namen nicht auflösen: verschoben
// wird die Verknüpfung, nicht ihr Ziel.
QStringList keysOf(const QStringList& paths) {
    QStringList keys;
    QString asked, real;                // Datei und Begleitdateien liegen im selben Ordner
    for (const QString& p : paths) {
        if (p.isEmpty()) continue;
        const QFileInfo fi(p);
        const QString dir = fi.absolutePath();
        if (dir != asked) {
            asked = dir;
            real  = QFileInfo(dir).canonicalFilePath();
            if (real.isEmpty()) real = dir;
        }
        keys.append(real + QLatin1Char('/') + fi.fileName());
    }
    return keys;
}

bool nothingOpen() {
    Register& r = reg();
    const QMutexLocker l(&r.lock);
    return r.writes.isEmpty()
        && std::none_of(r.documents.cbegin(), r.documents.cend(), [](const OpenDocument* d) { return d->isOpen(); });
}

}  // namespace

// Dateien nach Schlüssel, Ordner mit allem darunter - auf jedem Weg, auch über eine Verknüpfung.
struct OpenDocument::Area {
    QStringList keys;                   // Dateien und die Ordner selbst
    QStringList folders;                // aufgelöst; eine umbenannte Verknüpfung rührt ihr Ziel nicht an

    explicit Area(const QStringList& paths) : keys(keysOf(paths)) {
        for (const QString& p : paths)
            if (const QFileInfo fi(p); fi.isDir() && !fi.isSymLink()) folders.append(fi.canonicalFilePath());
    }
    bool covers(const QString& key, const QString& path) const {
        if (keys.contains(key)) return true;
        for (QString d = QFileInfo(path).absolutePath();;) {
            const QFileInfo fi(d);
            const QString real = fi.canonicalFilePath();
            if (keys.contains(keysOf({ d }).value(0))
                || std::any_of(folders.cbegin(), folders.cend(), [&](const QString& f) {
                       return real == f || real.startsWith(f + QLatin1Char('/')); })) return true;
            const QString up = fi.absolutePath();
            if (up == d) return false;
            d = up;
        }
    }
};

OpenDocument::OpenDocument(std::function<bool()> pending, std::function<void()> close, std::function<bool()> exporting)
    : m_pending(std::move(pending)), m_close(std::move(close)), m_exporting(std::move(exporting)) {
    reg().documents.append(this);
}

namespace {
#ifdef Q_OS_WIN
bool s_renamesWhileOpen = false;
#else
bool s_renamesWhileOpen = true;
#endif
}  // namespace

bool OpenDocument::renamesWhileOpen() { return s_renamesWhileOpen; }
void OpenDocument::setRenamesWhileOpen(bool on) { s_renamesWhileOpen = on; }

OpenDocument::~OpenDocument() { reg().documents.removeOne(this); }

void OpenDocument::setPath(const QString& path) {
    m_path = path;
    m_key  = keysOf({ path }).value(0);
}

std::shared_ptr<void> OpenDocument::writing(const QString& path) {
    Register& r = reg();
    const Write w{ keysOf({ path }).value(0), path };
    const QMutexLocker l(&r.lock);
    r.writes.append(w);
    return std::shared_ptr<void>(&r, [w](void*) {
        Register& r = reg();
        const QMutexLocker l(&r.lock);
        r.writes.removeOne(w);
    });
}

bool OpenDocument::pending(const QStringList& keys) {
    Register& r = reg();
    if (std::any_of(r.documents.cbegin(), r.documents.cend(), [&](const OpenDocument* d) {
            return d->isOpen() && keys.contains(d->m_key) && d->m_pending && d->m_pending();
        })) return true;
    const QMutexLocker l(&r.lock);
    return std::any_of(r.writes.cbegin(), r.writes.cend(),
                       [&](const Write& w) { return keys.contains(w.key); });
}

void OpenDocument::closeWhere(const std::function<bool(const OpenDocument*)>& affected) {
    QSet<const OpenDocument*> asked;
    // Jede Kachel reißt beim Schließen weitere Einträge mit, deshalb nach jeder von vorn.
    for (;;) {
        const auto& docs = reg().documents;
        const auto it = std::find_if(docs.cbegin(), docs.cend(), [&](const OpenDocument* d) {
            return d->m_close && d->isOpen() && !asked.contains(d) && affected(d);
        });
        if (it == docs.cend()) break;
        asked.insert(*it);
        const auto close = (*it)->m_close;
        close();
    }
}

bool OpenDocument::letGo(const QStringList& paths) {
    if (nothingOpen()) return true;
    const QStringList keys = keysOf(paths);
    if (pending(keys)) return false;
    closeWhere([&](const OpenDocument* d) { return keys.contains(d->m_key); });
    return !pending(keys) && std::none_of(reg().documents.cbegin(), reg().documents.cend(),
                        [&](const OpenDocument* d) { return d->isOpen() && keys.contains(d->m_key); });
}

QStringList OpenDocument::holding(const Area& area) {
    Register& r = reg();
    QStringList held;
    for (const OpenDocument* d : std::as_const(r.documents))
        if (d->isOpen() && ((d->m_pending && d->m_pending()) || (d->m_exporting && d->m_exporting()))
            && area.covers(d->m_key, d->m_path)) held.append(d->m_path);
    const QMutexLocker l(&r.lock);
    for (const Write& w : std::as_const(r.writes))
        if (area.covers(w.key, w.path)) held.append(w.path);
    held.removeDuplicates();
    return held;
}

QStringList OpenDocument::vacate(const QStringList& paths) {
    if (nothingOpen()) return {};
    const Area area(paths);
    if (const QStringList held = holding(area); !held.isEmpty()) return held;
    closeWhere([&](const OpenDocument* d) { return !d->m_stays && area.covers(d->m_key, d->m_path); });
    QStringList held = holding(area);
    for (const OpenDocument* d : std::as_const(reg().documents))
        if (d->isOpen() && !d->m_stays && area.covers(d->m_key, d->m_path)) held.append(d->m_path);
    held.removeDuplicates();
    return held;
}

OpenDocumentHandle::OpenDocumentHandle(QObject* parent)
    : QObject(parent)
    , m_document([this] { return m_pending; }, [this] { emit closeRequested(); }, [this] { return m_exporting; }) {}

void OpenDocumentHandle::setPath(const QString& p) {
    const QString local = mg::toLocalPath(p);
    if (local == m_path) return;
    m_path = local;
    m_document.setPath(local);
    emit pathChanged();
}

}  // namespace mg
