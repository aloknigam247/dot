#include "CursorBlink.h"

#include <algorithm>

namespace dot {

CursorBlink::CursorBlink(QObject *parent) : QObject(parent) {
    m_clock.start();
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &CursorBlink::refresh);
}

void CursorBlink::setActive(bool active) {
    if(m_active == active) return;
    m_active = active;
    emit activeChanged();
    notifyActivity();
}

void CursorBlink::setMode(ModeInfo *mode) {
    if(m_mode == mode) return;
    if(m_mode) disconnect(m_mode, nullptr, this, nullptr);
    m_mode = mode;
    if(m_mode) connect(m_mode, &ModeInfo::currentChanged, this, &CursorBlink::applyMode);
    emit modeChanged();
    applyMode();
}

void CursorBlink::notifyActivity() {
    m_blink.notifyActivity(m_clock.elapsed());
    refresh();
}

void CursorBlink::applyMode() {
    if(m_mode) {
        m_blink.setBlinkParams(m_mode->blinkWait(), m_mode->blinkOn(), m_mode->blinkOff());
    } else {
        m_blink.setBlinkParams(0, 0, 0);
    }
    notifyActivity();
}

void CursorBlink::refresh() {
    const qint64 now = m_clock.elapsed();
    const qint64 next = m_active ? m_blink.nextChangeMs(now) : CursorBlinkState::kNoChange;
    const bool shown = !m_active || m_blink.isOn(now);
    if(next == CursorBlinkState::kNoChange) {
        m_timer.stop();
    } else {
        m_timer.start(static_cast<int>(std::max<qint64>(1, next - now)));
    }
    if(m_shown == shown) return;
    m_shown = shown;
    emit shownChanged();
}

} // namespace dot
