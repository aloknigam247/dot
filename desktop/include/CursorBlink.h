#ifndef CURSORBLINK_H
#define CURSORBLINK_H

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <qqmlregistration.h>
#include <QTimer>

#include "CursorBlinkState.h"
#include "ModeInfo.h"

namespace dot {

// Blinks a QML caret with the current mode's guicursor timings, like CursorItem's grid cursor.
class CursorBlink : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(dot::ModeInfo *mode READ mode WRITE setMode NOTIFY modeChanged)
    Q_PROPERTY(bool shown READ shown NOTIFY shownChanged)

public:
    explicit CursorBlink(QObject *parent = nullptr);

    bool active() const { return m_active; }
    void setActive(bool active);
    ModeInfo *mode() const { return m_mode; }
    void setMode(ModeInfo *mode);
    bool shown() const { return m_shown; }

    // Shows the caret and restarts the solid period after it moves or its content changes.
    Q_INVOKABLE void notifyActivity();

signals:
    void activeChanged();
    void modeChanged();
    void shownChanged();

private:
    void applyMode();
    void refresh();

    bool m_active = false;
    bool m_shown = true;
    CursorBlinkState m_blink;
    QElapsedTimer m_clock;
    QPointer<ModeInfo> m_mode;
    QTimer m_timer;
};

} // namespace dot

#endif
