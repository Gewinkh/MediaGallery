#include "core/OpenDocuments.h"
#include "core/PathUtils.h"

#include <QFileInfo>
#include <QMutex>
#include <QSet>
#include <algorithm>

namespace mg {

namespace {

struct Register {
    QList<OpenDocument*> documents;
    QMutex               lock;          // nur für `writes`: ein Vorgang endet im Arbeitsfaden
    QStringList          writes;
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

OpenDocument::OpenDocument(std::function<bool()> pending, std::function<void()> close)
    : m_pending(std::move(pending)), m_close(std::move(close)) {
    reg().documents.append(this);
}

OpenDocument::~OpenDocument() { reg().documents.removeOne(this); }

void OpenDocument::setPath(const QString& path) { m_key = keysOf({ path }).value(0); }

std::shared_ptr<void> OpenDocument::writing(const QString& path) {
    Register& r = reg();
    const QString key = keysOf({ path }).value(0);
    const QMutexLocker l(&r.lock);
    r.writes.append(key);
    return std::shared_ptr<void>(&r, [key](void*) {
        Register& r = reg();
        const QMutexLocker l(&r.lock);
        r.writes.removeOne(key);
    });
}

bool OpenDocument::pending(const QStringList& keys) {
    Register& r = reg();
    if (std::any_of(r.documents.cbegin(), r.documents.cend(), [&](const OpenDocument* d) {
            return d->isOpen() && keys.contains(d->m_key) && d->m_pending && d->m_pending();
        })) return true;
    const QMutexLocker l(&r.lock);
    return std::any_of(r.writes.cbegin(), r.writes.cend(),
                       [&](const QString& k) { return keys.contains(k); });
}

bool OpenDocument::letGo(const QStringList& paths) {
    if (nothingOpen()) return true;
    const QStringList keys = keysOf(paths);
    if (pending(keys)) return false;
    QSet<const OpenDocument*> asked;
    // Jede Kachel reißt beim Schließen weitere Einträge mit, deshalb nach jeder von vorn.
    for (;;) {
        const auto& docs = reg().documents;
        const auto it = std::find_if(docs.cbegin(), docs.cend(), [&](const OpenDocument* d) {
            return d->m_close && d->isOpen() && keys.contains(d->m_key) && !asked.contains(d);
        });
        if (it == docs.cend()) break;
        asked.insert(*it);
        const auto close = (*it)->m_close;
        close();
    }
    return !pending(keys) && std::none_of(reg().documents.cbegin(), reg().documents.cend(),
                        [&](const OpenDocument* d) { return d->isOpen() && keys.contains(d->m_key); });
}

OpenDocumentHandle::OpenDocumentHandle(QObject* parent)
    : QObject(parent)
    , m_document([this] { return m_pending; }, [this] { emit closeRequested(); }) {}

void OpenDocumentHandle::setPath(const QString& p) {
    const QString local = mg::toLocalPath(p);
    if (local == m_path) return;
    m_path = local;
    m_document.setPath(local);
    emit pathChanged();
}

}  // namespace mg
