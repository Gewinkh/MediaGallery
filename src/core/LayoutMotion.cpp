#include "core/LayoutMotion.h"

LayoutMotion& LayoutMotion::instance() {
    static LayoutMotion l;
    return l;
}

LayoutMotion::LayoutMotion() {
    m_ruhe.setSingleShot(true);
    m_ruhe.setInterval(kRuheMs);
    connect(&m_ruhe, &QTimer::timeout, this, &LayoutMotion::settle);
}

void LayoutMotion::poke() {
    m_ruhe.start();
    if (!m_bewegt.exchange(true)) emit movingChanged(true);
}

void LayoutMotion::settle() {
    m_ruhe.stop();
    if (m_bewegt.exchange(false)) emit movingChanged(false);
}
