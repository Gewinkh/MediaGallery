#pragma once
#include <QAnimationDriver>
#include <QChronoTimer>
#include <QElapsedTimer>
#include <QList>
#include <QPointer>

class QQuickWindow;

// Takt der Animationen auf dem Software-Backend und auf Vulkan unter Wayland. Software: Qts 16-ms-Uhr stiesse auch auf
// einem 144-Hz-Schirm nur ~60 Bilder/s an. Vulkan: Qts Treiber zeigt Eingaben etwa doppelt so spaet. OpenGL und alles
// uebrige behalten Qts Takt; dort waere die eigene Uhr ungleichmaessiger.
// Getickt wird an den Bildanforderungen des Compositors, die Zeit springt um ganze Perioden: gleicher Schritt je Bild.
class FrameClock : public QAnimationDriver {
    Q_OBJECT
public:
    static FrameClock& instance();

    // 0 = Rate des Schirms; sonst die groesste Stufe nicht ueber dem Wunsch, nie eine, die den Schirm nicht teilt.
    static int wirksam(int gewuenscht, int schirmHz);
    // Ganzzahlige Teiler der Schirmrate ab 20 Hz, aufsteigend; die Schirmrate selbst ist immer dabei.
    static QList<int> stufen(int schirmHz);

    // Vor dem ersten QQuickWindow rufen: dessen Render-Schleife setzt sonst ihren eigenen Treiber, unabloesbar.
    void prepare();
    static bool preparable(int api, const QString& plattform, bool ueberschrieben);
    void attach(QQuickWindow* w);
    void setWanted(int hz);
    // Nimmt eine neue Schirmrate an; der gemerkte Wunsch bleibt, nur die wirksame Rate wird neu bestimmt.
    void applyScreenRate(double hz);
    int wanted() const { return m_gewuenscht; }
    int screenHz() const { return m_schirmHz; }
    int effectiveHz() const { return m_hz; }
    int skip() const { return m_k; }
    double periodMs() const { return m_periode; }
    bool applies() const { return m_aktiv; }
    // Das naechste Bild nie bis zum Tick aufschieben (Videobilder): sie haben ihren eigenen Takt.
    void dringend() { m_dringend = true; }

    bool eventFilter(QObject* o, QEvent* e) override;
    qint64 elapsed() const override { return m_ms; }

signals:
    void changed();

protected:
    void start() override;
    void stop() override;

private:
    FrameClock();
    void schirmFolgen();
    void anwenden();
    void vorziehen();
    void takt(bool gepaced, bool wecker);
    void schritt(qint64 n);
    void wecken();
    void nachholen();
    double jetzt() const { return m_uhr.nsecsElapsed() / 1e6; }

    QPointer<QQuickWindow> m_fenster;
    QMetaObject::Connection m_rate;
    QChronoTimer m_wecker;
    QElapsedTimer m_uhr;
    double m_schirmRate = 60;
    double m_periode = 1000.0 / 60;
    double m_t0 = 0;
    qint64 m_n = 0;
    qint64 m_basis = 0;
    qint64 m_ms = 0;
    int m_gewuenscht = 0;
    int m_schirmHz = 60;
    int m_hz = 60;
    int m_k = 1;
    bool m_aktiv = false;
    bool m_renderFaden = false;
    bool m_installiert = false;
    bool m_gerastet = false;
    bool m_wartet = false;
    bool m_vorziehen = false;
    bool m_nochmal = false;
    bool m_vorgezogen = false;
    bool m_ungetaktet = false;
    bool m_getickt = false;
    bool m_eingabe = false;
    bool m_dringend = false;
    bool m_aufgeschoben = false;
};
