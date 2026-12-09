#pragma once
#include <QAnimationDriver>
#include <QElapsedTimer>
#include <QList>
#include <QPointer>
#include <QTimer>

class QQuickWindow;

// Takt der Animationen auf dem Software-Backend. Dessen Render-Schleife laesst Qts 16-ms-Uhr stehen, die auch auf
// einem 144-Hz-Schirm nur ~60 Bilder/s anstoesst; OpenGL/Vulkan takten selbst mit dem Schirm und bleiben unberuehrt.
class FrameClock : public QAnimationDriver {
    Q_OBJECT
public:
    static FrameClock& instance();

    // 0 = Rate des Schirms; nie ueber dem Schirm, dort zeigte der Compositor die Bilder ohnehin nicht.
    static int wirksam(int gewuenscht, int schirmHz);
    // Waehlbare Stufen bis zur Rate des Schirms, die selbst immer dabei ist.
    static QList<int> stufen(int schirmHz);

    void attach(QQuickWindow* w);
    void setWanted(int hz);
    int wanted() const { return m_gewuenscht; }
    int screenHz() const { return m_schirmHz; }
    int effectiveHz() const { return m_hz; }
    bool applies() const { return m_software; }

signals:
    void changed();

protected:
    qint64 elapsed() const override { return m_uhr.elapsed(); }
    void start() override;
    void stop() override;

private:
    FrameClock();
    void schirmFolgen();
    void anwenden();

    QPointer<QQuickWindow> m_fenster;
    QMetaObject::Connection m_rate;
    QTimer m_takt;
    QElapsedTimer m_uhr;
    int m_gewuenscht = 0;
    int m_schirmHz = 60;
    int m_hz = 60;
    bool m_software = false;
    bool m_installiert = false;
};
