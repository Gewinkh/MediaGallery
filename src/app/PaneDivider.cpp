#include "app/PaneDivider.h"

void PaneDivider::moveTo(qreal split) {
    m_ziel = split;
    m_offen = true;
    polish();
}

void PaneDivider::updatePolish() {
    if (!m_offen) return;
    m_offen = false;
    emit stepped(m_ziel);
}

void PaneDivider::drop() {
    updatePolish();
    emit dropped();
}
