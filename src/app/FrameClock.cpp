#include "app/FrameClock.h"

#include <QGuiApplication>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScreen>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace {
constexpr int kMinHz = 20;

QtMessageHandler g_melder = nullptr;

//  Qts Render-Schleife meldet beim Entstehen, dass schon ein Treiber steht; genau das ist hier gewollt.
void ohneTreiberzeile(QtMsgType art, const QMessageLogContext& ort, const QString& text) {
    if (!text.startsWith(u"QUnifiedTimer: animation driver already installed") && g_melder) g_melder(art, ort, text);
}
}  // namespace

FrameClock& FrameClock::instance() {
    static FrameClock takt;
    return takt;
}

FrameClock::FrameClock() {
    m_uhr.start();
    m_wecker.setSingleShot(true);
    m_wecker.setTimerType(Qt::PreciseTimer);
    connect(&m_wecker, &QChronoTimer::timeout, this, [this] {
        if (isRunning()) takt(false, true);
    });
}

int FrameClock::wirksam(int gewuenscht, int schirmHz) {
    const QList<int> l = stufen(schirmHz);
    if (gewuenscht <= 0) return l.back();
    int r = l.front();
    for (int s : l)
        if (s <= gewuenscht) r = s;
    return r;
}

QList<int> FrameClock::stufen(int schirmHz) {
    const int schirm = schirmHz > 0 ? schirmHz : 60;
    QList<int> l;
    for (int k = schirm / kMinHz; k > 1; --k)
        if (schirm % k == 0) l.append(schirm / k);
    l.append(schirm);
    return l;
}

bool FrameClock::preparable(int api, const QString& plattform, bool ueberschrieben) {
    return api == QSGRendererInterface::Vulkan && plattform.startsWith(u"wayland") && !ueberschrieben;
}

void FrameClock::prepare() {
    //  Diese Variablen waehlen das Backend erst mit dem Fenster; die Abfrage davor kennt sie nicht.
    const bool ueberschrieben = qEnvironmentVariableIsSet("QT_QUICK_BACKEND") || qEnvironmentVariableIsSet("QMLSCENE_DEVICE")
                                || qEnvironmentVariableIsSet("QSG_RHI_BACKEND");
    if (m_installiert || !preparable(QQuickWindow::graphicsApi(), QGuiApplication::platformName(), ueberschrieben)) return;
    install();
    m_aktiv = m_installiert = true;
    //  Ein Wegwerf-Fenster laesst die Schleife jetzt entstehen, damit nur ihre eine Zeile verschluckt wird.
    g_melder = qInstallMessageHandler(ohneTreiberzeile);
    { QQuickWindow schleife; }
    qInstallMessageHandler(g_melder);
}

void FrameClock::attach(QQuickWindow* w) {
    if (!w || m_fenster == w) return;
    m_fenster = w;
    const bool software = w->rendererInterface()->graphicsApi() == QSGRendererInterface::Software;
    //  Ohne Qts Treiber (prepare) muss diese Uhr weiterlaufen, sonst bliebe nur die 16-ms-Uhr.
    m_aktiv = software || m_installiert;
    m_renderFaden = !software;
    //  Nur Wayland liefert Bildanforderungen im Takt des Compositors; offscreen, X11 und Windows nach 5 ms. Dort lief
    //  die Zeit je Bild eine Periode voraus (dreifach bei 60 Hz), also treibt der Wecker auf den Periodengrenzen.
    m_ungetaktet = !QGuiApplication::platformName().startsWith(u"wayland");
    connect(w, &QWindow::screenChanged, this, [this] { schirmFolgen(); });
    if (m_aktiv) {
        w->installEventFilter(this);
        //  Mit Render-Faden kommt frameSwapped erst, wenn schon der naechste Tick gerechnet sein kann: die Marken
        //  gelten dem Bild, das gleich abgeglichen wird, und fallen deshalb davor.
        if (!software)
            connect(w, &QQuickWindow::afterAnimating, this, [this] { m_getickt = m_eingabe = m_dringend = false; });
        //  Nach jeder Uebergabe ein Bild anfordern: Wayland liefert es erst mit dem Rueckruf des Compositors.
        //  Unter dem Schirmtakt nur bis zur ersten Phase, sonst kostete jedes uebersprungene Bild einen leeren Lauf.
        connect(w, &QQuickWindow::frameSwapped, this, [this, software] {
            if (software) m_getickt = m_eingabe = m_dringend = false;
            if (!isRunning() || (m_k > 1 && m_gerastet) || !m_fenster || m_ungetaktet) return;
            m_wartet = true;
            if (m_k == 1) {
                //  Den naechsten Stand rechnen, waehrend der Compositor zeigt: am Rueckruf bleibt nur das Zeichnen.
                //  Erst am Rueckruf gerechnet verpasste die Galerie bei ~1 Periode Arbeit jedes zweite Bild.
                m_vorziehen = true;
                m_nochmal = false;
                QMetaObject::invokeMethod(this, [this] { vorziehen(); }, Qt::QueuedConnection);
            }
            m_fenster->requestUpdate();
        });
    }
    schirmFolgen();
}

void FrameClock::setWanted(int hz) {
    hz = std::max(0, hz);
    if (hz == m_gewuenscht) return;
    m_gewuenscht = hz;
    applyScreenRate(m_schirmRate);
}

void FrameClock::schirmFolgen() {
    disconnect(m_rate);
    if (QScreen* s = m_fenster ? m_fenster->screen() : nullptr)
        m_rate = connect(s, &QScreen::refreshRateChanged, this, [this] { anwenden(); });
    anwenden();
}

void FrameClock::anwenden() {
    QScreen* s = m_fenster ? m_fenster->screen() : nullptr;
    applyScreenRate(s ? s->refreshRate() : 0.0);
}

void FrameClock::applyScreenRate(double hz) {
    m_schirmRate = hz > 0 ? hz : 60.0;
    m_schirmHz = int(std::lround(m_schirmRate));
    m_hz = wirksam(m_gewuenscht, m_schirmHz);
    m_k = std::max(1, m_schirmHz / m_hz);
    const double periode = 1000.0 / m_schirmRate;
    //  Neue Periode mitten in einer Animation: Zeit ab dem letzten Stand weiterzaehlen, nie zurueck.
    if (periode != m_periode && isRunning()) {
        m_basis = m_ms;
        m_n = 0;
        m_t0 = jetzt();
        m_gerastet = false;
    }
    m_periode = periode;
    nachholen();
    if (m_aktiv && !m_installiert) {
        m_installiert = true;
        install();
    }
    emit changed();
}

void FrameClock::vorziehen() {
    if (!m_vorziehen || !isRunning()) return;
    //  Eine Eingabe seit dem Einreihen startet ihre Animation selbst erst eingereiht: einmal nachreihen, sonst liefe
    //  der Schritt ohne sie, das Bild bliebe leer und wartete auf den Wecker (zwei Perioden verpasst).
    if (m_nochmal) {
        m_nochmal = false;
        QMetaObject::invokeMethod(this, [this] { vorziehen(); }, Qt::QueuedConnection);
        return;
    }
    m_vorziehen = false;
    //  Mit Render-Faden kommen nach einem gesperrten Abgleich zwei Uebergaben auf einmal: ein Schritt je Bild.
    if (m_renderFaden && m_getickt) return;
    //  Nie mehr als zwei Perioden vor der Wanduhr, falls Rueckrufe schneller kaemen als der Schirm.
    if (double(m_n + 1) > std::floor((jetzt() - m_t0) / m_periode) + 2) return;
    m_vorgezogen = true;
    schritt(m_n + 1);
}

bool FrameClock::eventFilter(QObject* o, QEvent* e) {
    if (o == m_fenster && e->isInputEvent()) {
        if (m_vorziehen) m_nochmal = true;
        m_eingabe = true;
    }
    if (e->type() == QEvent::UpdateRequest && o == m_fenster && isRunning()) {
        const bool gepaced = m_wartet;
        if (!m_ungetaktet) {
            m_wartet = false;
            takt(gepaced, false);
        }
        //  Unter dem Schirmtakt bis zum naechsten Tick warten, was weder Tick noch Eingabe angestossen hat (fertige
        //  Vorschaubilder, PDF-Seiten): sonst zeigte es ein eigenes Bild zwischen zwei Ticks. Auch am eigenen
        //  Rueckruf ohne Schritt: das Rasten ist oben getan, zeichnen wuerde nur solcher Inhalt.
        if (m_k > 1 && !m_getickt && !m_eingabe && !m_dringend) {
            m_aufgeschoben = true;
            return true;
        }
    }
    return QAnimationDriver::eventFilter(o, e);
}

void FrameClock::takt(bool gepaced, bool wecker) {
    const double t = jetzt();
    const double p = m_periode;
    m_vorziehen = false;
    if (gepaced) {
        //  Dieser Rueckruf gehoert zum vorgezogenen Stand, sonst zum Bild nach dem letzten.
        const qint64 erwartet = m_vorgezogen ? m_n : m_n + 1;
        if (!m_gerastet) {
            m_t0 = t - double(erwartet) * p;
            m_gerastet = true;
        } else {
            //  Nur langsam nachziehen: ein einzelner verspaeteter Rueckruf soll die Phase nicht verschieben.
            m_t0 += (t - (m_t0 + double(std::llround((t - m_t0) / p)) * p)) / 4;
        }
    }
    //  Mit Render-Faden belegt jedes gezeichnete Bild einen Bildwechsel, der Rueckruf kommt aber oft vor der Phase:
    //  gerundet stuende das Bild, das naechste spraenge doppelt. Hoechstens zwei Perioden vor der Wanduhr, wie oben.
    const bool pflicht = !wecker && m_renderFaden && m_k == 1 && !m_getickt
                         && double(m_n + 1) <= std::floor((t - m_t0) / p) + 2;
    m_vorgezogen = false;
    //  Der Wecker kommt mit Absicht eine halbe Periode spaet: abrunden, sonst taete jeder Tick zwei Schritte.
    const qint64 m = wecker ? std::max(qint64(std::floor((t - m_t0) / p)), m_n + m_k)
                            : std::max(qint64(std::llround((t - m_t0) / p)), pflicht ? m_n + 1 : m_n);
    if (m >= m_n + m_k) schritt(m_n + (m - m_n) / m_k * m_k);
    else wecken();
}

void FrameClock::schritt(qint64 n) {
    m_n = n;
    m_ms = m_basis + std::llround(double(m_n) * m_periode);
    m_getickt = true;
    advance();
    nachholen();
    wecken();
}

void FrameClock::nachholen() {
    if (!m_aufgeschoben) return;
    m_aufgeschoben = false;
    if (m_fenster) m_fenster->update();
}

void FrameClock::wecken() {
    if (!isRunning()) return;
    //  Rueckfall, falls kein Bild kommt (nichts Sichtbares bewegt sich); unter dem Schirmtakt der eigentliche Takt.
    //  Millisekunden-Zeitgeber wichen bis 1,3 ms ab und verfehlten die Periode, deshalb Nanosekunden.
    const double p = m_periode;
    const double ziel = m_ungetaktet  ? m_t0 + double(m_n + m_k) * p
                        : m_vorgezogen ? m_t0 + double(m_n) * p + p / 2
                                       : m_t0 + double(m_n + m_k) * p + (m_k == 1 ? p / 2 : 0.5);
    //  Der Abgleich mit dem Render-Faden sperrt bis zu einer Periode; ohne den Zuschlag taete der Wecker danach den
    //  zweiten Schritt in dasselbe Bild.
    const double zuschlag = m_renderFaden && m_k == 1 ? p : 0.0;
    m_wecker.setInterval(std::chrono::nanoseconds(std::max<qint64>(0, qint64((ziel + zuschlag - jetzt()) * 1e6))));
    m_wecker.start();
}

void FrameClock::start() {
    m_basis = 0;
    m_n = 0;
    m_ms = 0;
    m_t0 = jetzt();
    m_gerastet = false;
    m_wartet = false;
    m_vorziehen = false;
    m_vorgezogen = false;
    QAnimationDriver::start();
    m_wecker.setInterval(std::chrono::nanoseconds(0));
    m_wecker.start();
}

void FrameClock::stop() {
    m_wecker.stop();
    m_wartet = false;
    m_vorziehen = false;
    QAnimationDriver::stop();
    nachholen();
}
