#pragma once
//  Eine Datei und ihre Begleitdateien (Notizen, Notizen im alten Format, Sicherungskopie) als EINE Einheit
//  verschieben oder kopieren. Nur Dateisystem: Tags, Zeilen und Rückweg-Stapel gehören dem Modell.
//  Die Zusagen bei Fehler, Abbruch und Absturz stehen in der .cpp.
#include <QList>
#include <QString>
#include <QStringList>
#include <atomic>
#include <utility>

namespace mg::filegroup {

// Mögliche Namen, ohne Blick auf die Platte. `pages`: auch die Seitensicherung eines PDFs, die beim Umbenennen und
// Löschen mitgeht, beim Verschieben aber nicht.
QStringList companions(const QString& file, bool pages = false);
bool        occupied(const QString& target, bool pages = false);   // Datei ODER verwaiste Begleitdatei
QString     notesOwner(const QString& path);          // Datei zu ihren Notizen oder ihrer Seitensicherung, sonst leer
QStringList withoutCompanions(const QStringList& paths);

class Transfer {
public:
    enum class Result { Done, NotRenamable, Failed };

    Transfer(QString from, QString to, bool replace, bool pages = false);
    ~Transfer() { rollback(); }
    Transfer(const Transfer&) = delete;
    Transfer& operator=(const Transfer&) = delete;

    // NotRenamable: nichts bewegt, etwa ein anderes Dateisystem; `copy` ist der Ausweg.
    Result rename();
    // Danach stehen beide Gruppen; entweder `accept` (Kopie) oder `removeSources` (Verschieben).
    bool copy(const std::atomic<bool>* cancel);
    bool removeSources();
    void accept();
    void rollback();

private:
    struct Member {
        QString from, to;
        qint64  size = 0, msecs = 0;
        bool operator==(const Member&) const = default;
    };
    using Paar = std::pair<QString, QString>;

    QList<Member> members() const;
    bool setAside(const QString& path);
    bool clearTarget();
    bool moveByLinks() const;

    QString       m_from, m_to;
    bool          m_replace, m_pages;
    QList<Member> m_members;
    QStringList   m_parts;
    QStringList   m_copied;
    QList<Paar>   m_renamed;
    QList<Paar>   m_aside;      // Name -> versteckter Name
};

}  // namespace mg::filegroup
