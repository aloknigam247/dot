#pragma once

#include <private/qhighdpiscaling_p.h>
#include <qpa/qwindowsysteminterface.h>
#include <QWindow>

namespace dot::test {

inline void deliverPlatformGeometry(QWindow *window, const QRect &rect) {
    window->setGeometry(rect);
    QWindowSystemInterface::handleGeometryChange<QWindowSystemInterface::SynchronousDelivery>(
        window, QHighDpi::toNativeWindowGeometry(rect, window));
}

// QTest's window mouse helpers take integer positions, which cannot probe fractional cell edges.
inline void sendMouse(QWindow *window, QEvent::Type type, QPointF local, Qt::MouseButtons buttons,
                      Qt::MouseButton button) {
    static ulong timestamp = 1UL << 30;
    timestamp += 10000;
    QWindowSystemInterface::handleMouseEvent<QWindowSystemInterface::SynchronousDelivery>(
        window, timestamp, QHighDpi::toNativeLocalPosition(local, window),
        QHighDpi::toNativeGlobalPosition(window->mapToGlobal(local), window), buttons, button,
        type);
}

inline void pressAt(QWindow *window, QPointF local) {
    sendMouse(window, QEvent::MouseButtonPress, local, Qt::LeftButton, Qt::LeftButton);
}

inline void moveTo(QWindow *window, QPointF local, Qt::MouseButtons held = Qt::LeftButton) {
    sendMouse(window, QEvent::MouseMove, local, held, Qt::NoButton);
}

inline void releaseAt(QWindow *window, QPointF local) {
    sendMouse(window, QEvent::MouseButtonRelease, local, Qt::NoButton, Qt::LeftButton);
}

} // namespace dot::test
