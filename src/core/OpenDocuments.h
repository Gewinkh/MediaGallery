#pragma once
//  Welche Datei ein Editor offen hält und ob dort noch etwas zu schreiben ist. Wer eine Datei bewegt, fragt hier
//  vorher; sonst schreibt der Editor später an den alten Ort. Alles im GUI-Faden, nur `writing` darf überall enden.
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>

namespace mg {

class OpenDocument {
public:
    // `close` gehört der Kachel: danach darf kein Eintrag mehr auf dem Pfad stehen. `exporting` liest die Datei nur
    // noch und zählt deshalb allein für `vacate`.
    explicit OpenDocument(std::function<bool()> pending, std::function<void()> close = {},
                          std::function<bool()> exporting = {});
    ~OpenDocument();
    OpenDocument(const OpenDocument&) = delete;
    OpenDocument& operator=(const OpenDocument&) = delete;

    void setPath(const QString& path);      // leer = nichts offen
    bool isOpen() const { return !m_key.isEmpty(); }
    // `vacate` lässt sie offen; Ungespeichertes hält trotzdem fest.
    void setStays(bool on) { m_stays = on; }
    static bool renamesWhileOpen();
    static void setRenamesWhileOpen(bool on);

    // Hält einen Schreibvorgang im Arbeitsfaden fest, auch wenn sein Editor schon weg ist.
    static std::shared_ptr<void> writing(const QString& path);
    // Schließt, was fertig gespeichert ist. false: es ist noch etwas zu schreiben, dann bleibt alles offen.
    static bool letGo(const QStringList& paths);
    // Wie `letGo` vor Umbenennen und Löschen; ein Ordner steht für alles darunter. Liefert die Dateien, die noch
    // festgehalten werden: dann ist keine Kachel zugegangen. Leer = alles frei.
    static QStringList vacate(const QStringList& paths);

private:
    struct Area;
    static bool pending(const QStringList& keys);
    static QStringList holding(const Area& area);
    static void closeWhere(const std::function<bool(const OpenDocument*)>& affected);

    std::function<bool()> m_pending;
    std::function<void()> m_close;
    std::function<bool()> m_exporting;
    QString m_path;
    QString m_key;
    bool    m_stays = false;
};

// Dasselbe für Flächen, deren Zustand in QML liegt.
class OpenDocumentHandle : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString path READ path WRITE setPath NOTIFY pathChanged)
    Q_PROPERTY(bool pending MEMBER m_pending NOTIFY pendingChanged)
    Q_PROPERTY(bool exporting MEMBER m_exporting NOTIFY exportingChanged)
    Q_PROPERTY(bool renamesWhileOpen READ renamesWhileOpen CONSTANT)
public:
    explicit OpenDocumentHandle(QObject* parent = nullptr);
    QString path() const { return m_path; }
    void setPath(const QString& p);
    bool renamesWhileOpen() const { return OpenDocument::renamesWhileOpen(); }
    Q_INVOKABLE void setStays(bool on) { m_document.setStays(on); }

signals:
    void pathChanged();
    void pendingChanged();
    void exportingChanged();
    void closeRequested();

private:
    QString m_path;
    bool    m_pending = false;
    bool    m_exporting = false;
    OpenDocument m_document;
};

}  // namespace mg
