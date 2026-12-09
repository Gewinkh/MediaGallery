#include "app/FrameClock.h"

#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScreen>
#include <algorithm>
#include <cmath>

FrameClock& FrameClock::instance() {
    static FrameClock takt;
    return takt;
}

FrameClock::FrameClock() {
    m_takt.setTimerType(Qt::PreciseTimer);
    connect(&m_takt, &QTimer::timeout, this, [this] { advance(); });
}

int FrameClock::wirksam(int gewuenscht, int schirmHz) {
    const int schirm = schirmHz > 0 ? schirmHz : 60;
    return gewuenscht > 0 ? std::min(gewuenscht, schirm) : schirm;
}

QList<int> FrameClock::stufen(int schirmHz) {
    static constexpr int kStufen[] = {30, 60, 75, 90, 120, 144, 165, 170, 180, 240, 300, 360, 480, 500};
    const int schirm = schirmHz > 0 ? schirmHz : 60;
    QList<int> l;
    for (int s : kStufen)
        if (s < schirm) l.append(s);
    l.append(schirm);
    return l;
}

void FrameClock::attach(QQuickWindow* w) {
    if (!w || m_fenster == w) return;
    m_fenster = w;
    m_software = w->rendererInterface()->graphicsApi() == QSGRendererInterface::Software;
    connect(w, &QWindow::screenChanged, this, [this] { schirmFolgen(); });
    schirmFolgen();
}

void FrameClock::setWanted(int hz) {
    hz = std::max(0, hz);
    if (hz == m_gewuenscht) return;
    m_gewuenscht = hz;
    anwenden();
}

void FrameClock::schirmFolgen() {
    disconnect(m_rate);
    if (QScreen* s = m_fenster ? m_fenster->screen() : nullptr)
        m_rate = connect(s, &QScreen::refreshRateChanged, this, [this] { anwenden(); });
    anwenden();
}

void FrameClock::anwenden() {
    QScreen* s = m_fenster ? m_fenster->screen() : nullptr;
    m_schirmHz = s && s->refreshRate() > 0 ? int(std::lround(s->refreshRate())) : 60;
    m_hz = wirksam(m_gewuenscht, m_schirmHz);
    //  Bei 60 bleibt Qts eigene Uhr: ein 60-Hz-Schirm kostet damit genau so viel CPU wie vorher.
    const bool eigen = m_software && m_hz != 60;
    if (eigen) m_takt.setInterval(std::max(1, int(std::lround(1000.0 / m_hz))));
    if (eigen != m_installiert) {
        m_installiert = eigen;
        if (eigen) install();
        else uninstall();
    }
    emit changed();
}

void FrameClock::start() {
    m_uhr.start();
    QAnimationDriver::start();
    m_takt.start();
}

void FrameClock::stop() {
    m_takt.stop();
    QAnimationDriver::stop();
}
