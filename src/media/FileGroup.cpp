//  Zusagen bei einem Fehler oder Abbruch:
//   - Die Quelle bleibt vollständig, bis die ganze Gruppe am Ziel steht.
//   - Eine zu ersetzende Gruppe wird nur beiseite gelegt und erst nach dem Gelingen gelöscht.
//   - Überschrieben wird nie; was im Weg liegt, lässt den Vorgang scheitern.
//  Stirbt der Prozess mittendrin, steht die Gruppe trotzdem auf einer Seite vollständig (ohne harte Verweise im
//  Dateisystem nicht zugesagt). Es können versteckte `.mgmove-*` bleiben: `part` ist eine unfertige Kopie, `old`
//  eine beiseite gelegte Datei samt ihrem Namen.
#include "media/FileGroup.h"
#include "core/EditSidecar.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTimeZone>
#include <QUuid>
#include <filesystem>
#include <system_error>

namespace mg::filegroup {

namespace {

// Nicht QFile::rename: das kopiert über eine Dateisystemgrenze selbst, und zwar im rufenden Faden.
bool renameFree(const QString& from, const QString& to) {
    if (QFileInfo::exists(to)) return false;          // std::filesystem::rename überschriebe es
    std::error_code ec;
    std::filesystem::rename(QFileInfo(from).filesystemFilePath(),
                            QFileInfo(to).filesystemFilePath(), ec);
    return !ec;
}

QString hiddenName(const QString& path, QLatin1String role) {
    const QFileInfo fi(path);
    const QString name = fi.fileName();
    QString h = fi.absolutePath() + QLatin1String("/.mgmove-")
              + QUuid::createUuid().toString(QUuid::Id128).left(12) + QLatin1Char('-') + role;
    // Ein Dateiname fasst meist 255 Byte.
    if (name.toUtf8().size() <= 220) h += QLatin1Char('-') + name;
    return h;
}

}  // namespace

QStringList companions(const QString& file, bool pages) {
    QStringList out{ mg::editsidecar::pfad(file), mg::editsidecar::altPfad(file), file + QStringLiteral(".bak") };
    // Ursprüngliche Seiten, deren Notizen und eingefügte Seiten: nur zusammen lässt sich der Stand wiederherstellen.
    if (pages) {
        const QString orig = file + QStringLiteral(".mgorig");
        out << orig << mg::editsidecar::pfad(orig) << file + QStringLiteral(".mgpages.pdf");
    }
    return out;
}

bool occupied(const QString& target, bool pages) {
    if (QFileInfo::exists(target)) return true;
    for (const QString& c : companions(target, pages))
        if (QFileInfo::exists(c)) return true;
    return false;
}

QString notesOwner(const QString& path) {
    for (const char* end : { ".mgorig.mgedit", ".mgedit", ".mgedit.json", ".mgorig", ".mgpages.pdf" })
        if (path.endsWith(QLatin1String(end))) return path.chopped(qsizetype(qstrlen(end)));
    return {};
}

QStringList withoutCompanions(const QStringList& paths) {
    QSet<QString> mit;
    for (const QString& p : paths)
        for (const QString& c : companions(p)) mit.insert(c);
    QStringList out;
    for (const QString& p : paths)
        if (!mit.contains(p)) out.append(p);
    return out;
}

Transfer::Transfer(QString from, QString to, bool replace, bool pages)
    : m_from(std::move(from)), m_to(std::move(to)), m_replace(replace), m_pages(pages) {}

QList<Transfer::Member> Transfer::members() const {
    QList<Member> out;
    const QStringList von = QStringList{ m_from } + companions(m_from, m_pages);
    const QStringList nach = QStringList{ m_to } + companions(m_to, m_pages);
    for (qsizetype i = 0; i < von.size(); ++i) {
        const QFileInfo fi(von.at(i));
        if (fi.isFile())
            out.append({ von.at(i), nach.at(i), fi.size(),
                         fi.lastModified(QTimeZone::UTC).toMSecsSinceEpoch() });
        else if (i == 0)
            return {};
    }
    return out;
}

bool Transfer::setAside(const QString& path) {
    const QString versteckt = hiddenName(path, QLatin1String("old"));
    if (!renameFree(path, versteckt)) return false;
    m_aside.append({ path, versteckt });
    return true;
}

bool Transfer::clearTarget() {
    if (!m_replace) return !occupied(m_to, m_pages);
    for (const QString& p : QStringList{ m_to } + companions(m_to, m_pages)) {
        const QFileInfo fi(p);
        if (!fi.exists()) continue;
        // Ein Ordner dieses Namens ist keine ersetzbare Datei.
        if (fi.isDir() || !setAside(p)) return false;
    }
    return true;
}

Transfer::Result Transfer::rename() {
    m_members = members();
    if (m_members.isEmpty() || !clearTarget()) { rollback(); return Result::Failed; }
    // Eine Datei allein wechselt in einem Schritt; bei mehreren stünde die Gruppe nach einem Absturz sonst geteilt da.
    if (m_members.size() > 1 && moveByLinks()) { accept(); return Result::Done; }
    // Die Datei zuerst: an ihr zeigt sich die Dateisystemgrenze, bevor etwas anderes bewegt ist.
    for (const Member& m : std::as_const(m_members)) {
        if (renameFree(m.from, m.to)) { m_renamed.append({ m.from, m.to }); continue; }
        const bool datei = m_renamed.isEmpty();
        rollback();
        return datei ? Result::NotRenamable : Result::Failed;
    }
    accept();
    return Result::Done;
}

// Erst alle Namen am Ziel anlegen, dann die alten löschen: eine Seite ist immer vollständig.
// Scheitert auf Dateisystemen ohne harte Verweise; dann ist nichts bewegt.
bool Transfer::moveByLinks() const {
    qsizetype da = 0;
    for (; da < m_members.size(); ++da) {
        const QFileInfo von(m_members.at(da).from);
        std::error_code ec;
        // Nicht jedes System verweist auf die Verknüpfung selbst statt auf ihr Ziel.
        if (von.isSymLink()) break;
        std::filesystem::create_hard_link(von.filesystemFilePath(),
                                          QFileInfo(m_members.at(da).to).filesystemFilePath(), ec);
        if (ec) break;
    }
    bool ok = da == m_members.size();
    // Die Datei zuletzt: bricht es hier ab, bleibt höchstens ein sichtbares Doppel und keine Waise.
    for (qsizetype i = m_members.size() - 1; ok && i >= 0; --i)
        ok = QFile::remove(m_members.at(i).from);
    if (ok) return true;
    for (qsizetype i = 0; i < da; ++i) {
        const Member& m = m_members.at(i);
        if (QFileInfo::exists(m.from)) QFile::remove(m.to);
        else if (!renameFree(m.to, m.from))
            qWarning("Ruecknahme gescheitert, die Datei liegt weiter unter %s (gehoert nach %s)",
                     qPrintable(m.to), qPrintable(m.from));
    }
    return false;
}

bool Transfer::copy(const std::atomic<bool>* cancel) {
    m_members = members();
    bool ok = !m_members.isEmpty();
    // Unter verstecktem Namen: das Ziel bleibt unberührt, bis die ganze Gruppe drüben liegt.
    for (qsizetype i = 0; ok && i < m_members.size(); ++i) {
        const QString part = hiddenName(m_members.at(i).to, QLatin1String("part"));
        ok = QFile::copy(m_members.at(i).from, part);
        if (ok) m_parts.append(part);
        if (cancel && cancel->load(std::memory_order_relaxed)) ok = false;
    }
    ok = ok && clearTarget();
    for (qsizetype i = 0; ok && i < m_members.size(); ++i) {
        ok = renameFree(m_parts.constFirst(), m_members.at(i).to);
        if (ok) { m_parts.removeFirst(); m_copied.append(m_members.at(i).to); }
    }
    if (!ok) rollback();
    return ok;
}

bool Transfer::removeSources() {
    // Während der Kopie gespeicherte Notizen fehlen drüben; dann gilt die Quelle.
    bool ok = members() == m_members;
    // Die Begleitdateien nur beiseite: bis die Datei selbst gelöscht ist, lässt sich alles zurücknehmen.
    for (qsizetype i = 1; ok && i < m_members.size(); ++i)
        ok = setAside(m_members.at(i).from);
    ok = ok && QFile::remove(m_from);
    if (ok) accept();
    else    rollback();
    return ok;
}

void Transfer::accept() {
    for (const Paar& a : std::as_const(m_aside))
        if (!QFile::remove(a.second))
            qWarning("Beiseite gelegte Datei liess sich nicht loeschen: %s", qPrintable(a.second));
    m_aside.clear();
    m_copied.clear();
    m_renamed.clear();
}

void Transfer::rollback() {
    // Hat jemand die Quelle inzwischen entfernt, ist die fertige Kopie die letzte Fassung.
    if (!m_copied.isEmpty() && m_parts.isEmpty() && !QFileInfo::exists(m_from)) { accept(); return; }
    for (const QString& p : std::as_const(m_parts))  QFile::remove(p);
    for (const QString& p : std::as_const(m_copied)) QFile::remove(p);
    // Rückwärts, und die beiseite gelegten zuletzt: erst dann sind ihre Namen wieder frei.
    const auto zurueck = [](QList<Paar>& liste) {
        for (auto it = liste.crbegin(); it != liste.crend(); ++it)
            if (!renameFree(it->second, it->first))
                qWarning("Ruecknahme gescheitert, die Datei liegt weiter unter %s (gehoert nach %s)",
                         qPrintable(it->second), qPrintable(it->first));
        liste.clear();
    };
    zurueck(m_renamed);
    zurueck(m_aside);
    m_parts.clear();
    m_copied.clear();
}

}  // namespace mg::filegroup
