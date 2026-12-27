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
    // `close` gehört der Kachel: danach darf kein Eintrag mehr auf dem Pfad stehen.
    explicit OpenDocument(std::function<bool()> pending, std::function<void()> close = {});
    ~OpenDocument();
    OpenDocument(const OpenDocument&) = delete;
    OpenDocument& operator=(const OpenDocument&) = delete;

    void setPath(const QString& path);      // leer = nichts offen
    bool isOpen() const { return !m_key.isEmpty(); }

    // Hält einen Schreibvorgang im Arbeitsfaden fest, auch wenn sein Editor schon weg ist.
    static std::shared_ptr<void> writing(const QString& path);
    // Schließt, was fertig gespeichert ist. false: es ist noch etwas zu schreiben, dann bleibt alles offen.
    static bool letGo(const QStringList& paths);

private:
    static bool pending(const QStringList& keys);

    std::function<bool()> m_pending;
    std::function<void()> m_close;
    QString m_key;
};

// Dasselbe für Flächen, deren Zustand in QML liegt.
class OpenDocumentHandle : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString path READ path WRITE setPath NOTIFY pathChanged)
    Q_PROPERTY(bool pending MEMBER m_pending NOTIFY pendingChanged)
public:
    explicit OpenDocumentHandle(QObject* parent = nullptr);
    QString path() const { return m_path; }
    void setPath(const QString& p);

signals:
    void pathChanged();
    void pendingChanged();
    void closeRequested();

private:
    QString m_path;
    bool    m_pending = false;
    OpenDocument m_document;
};

}  // namespace mg
