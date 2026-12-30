#include "InputHandler.h"

#include <utility>
#include <QHash>

namespace dot {

static const QHash<int, QString> &specialKeyMap() {
    static const QHash<int, QString> keyNames = {
        { Qt::Key_Escape, "Esc" },
        { Qt::Key_Tab, "Tab" },
        { Qt::Key_Backtab, "Tab" },
        { Qt::Key_Backspace, "BS" },
        { Qt::Key_Return, "CR" },
        { Qt::Key_Enter, "CR" },
        { Qt::Key_Space, "Space" },
        { Qt::Key_Delete, "Del" },
        { Qt::Key_Insert, "Insert" },
        { Qt::Key_Home, "Home" },
        { Qt::Key_End, "End" },
        { Qt::Key_PageUp, "PageUp" },
        { Qt::Key_PageDown, "PageDown" },
        { Qt::Key_Up, "Up" },
        { Qt::Key_Down, "Down" },
        { Qt::Key_Left, "Left" },
        { Qt::Key_Right, "Right" },
        { Qt::Key_F1, "F1" },
        { Qt::Key_F2, "F2" },
        { Qt::Key_F3, "F3" },
        { Qt::Key_F4, "F4" },
        { Qt::Key_F5, "F5" },
        { Qt::Key_F6, "F6" },
        { Qt::Key_F7, "F7" },
        { Qt::Key_F8, "F8" },
        { Qt::Key_F9, "F9" },
        { Qt::Key_F10, "F10" },
        { Qt::Key_F11, "F11" },
        { Qt::Key_F12, "F12" },
    };
    return keyNames;
}

QString InputHandler::modString(Qt::KeyboardModifiers mods) {
    QString prefix;
    if(mods & Qt::ShiftModifier) prefix += QStringLiteral("S-");
    if(mods & Qt::ControlModifier) prefix += QStringLiteral("C-");
    if(mods & Qt::AltModifier) prefix += QStringLiteral("M-");
    if(mods & Qt::MetaModifier) prefix += QStringLiteral("D-");
    return prefix;
}

QString InputHandler::keyToNvim(QKeyEvent *ev) {
    const int key = ev->key();
    const Qt::KeyboardModifiers mods = ev->modifiers();

    // Ignore bare modifier presses.
    if(key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
       key == Qt::Key_Meta || key == Qt::Key_CapsLock) {
        return {};
    }

    const auto &special = specialKeyMap();
    const auto it = special.find(key);
    if(it != special.end()) {
        const QString &name = it.value();
        return QStringLiteral("<%1%2>").arg(modString(mods), name);
    }

    QString text = ev->text();
    if(text.isEmpty()) return {};

    if(text.size() == 1) {
        const QChar character = text.at(0);

        // Control characters (< 0x20). Map Ctrl+letter to <C-letter>.
        if(character.unicode() < 0x20) {
            if((mods & Qt::ControlModifier) && key >= Qt::Key_A && key <= Qt::Key_Z) {
                const QChar letter = QChar('a' + (key - Qt::Key_A));
                // Shift is never encoded by a control character, so it must
                // survive into the prefix — otherwise <C-S-i> is
                // indistinguishable from <C-i> (which is also <Tab>).
                return QStringLiteral("<%1%2>").arg(modString(mods), letter);
            }
            return {};
        }

        if(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
            // Ctrl+Shift+<letter>: Qt may deliver the uppercase character, which
            // case-folds to the same keycode as plain Ctrl+letter, so Shift is
            // the only distinguishing information and must be kept. Alt/Meta are
            // excluded because AltGr (= Ctrl+Alt on Windows) legitimately
            // produces composed text that must not be replaced by the raw letter.
            const bool ctrlShiftLetter = (mods & Qt::ControlModifier) &&
                                         (mods & Qt::ShiftModifier) &&
                                         !(mods & (Qt::AltModifier | Qt::MetaModifier)) &&
                                         key >= Qt::Key_A && key <= Qt::Key_Z;

            Qt::KeyboardModifiers prefixModifiers = mods;
            // Shift is already encoded by uppercase when text reflects it; strip it.
            if(!ctrlShiftLetter) prefixModifiers.setFlag(Qt::ShiftModifier, false);

            // Inside a <...> token the angle brackets themselves must be
            // referred to by name, otherwise the keycode is ambiguous
            // (e.g. <C-<lt>> would nest brackets; <C->> would terminate early).
            QString keyPart;
            // Lowercase so both Qt deliveries of Ctrl+Shift+letter agree.
            if(ctrlShiftLetter) keyPart = QChar('a' + (key - Qt::Key_A));
            else if(character == QChar('<')) keyPart = QStringLiteral("lt");
            else if(character == QChar('>')) keyPart = QStringLiteral("gt");
            else if(character == QChar(' ')) keyPart = QStringLiteral("Space");
            else if(character == QChar('|')) keyPart = QStringLiteral("Bar");
            else keyPart = QString(character);
            return QStringLiteral("<%1%2>").arg(modString(prefixModifiers), keyPart);
        }

        if(character == QChar('<')) return QStringLiteral("<lt>");
        return text;
    }

    return text;
}

InputHandler::MouseInput InputHandler::mouseFor(QMouseEvent *ev, QEvent::Type type) {
    MouseInput input;
    // Qt sets ev->button() only on press/release transitions; during a drag
    // (QEvent::MouseMove) it's Qt::NoButton and only ev->buttons() carries
    // the held set. Derive the logical button from the held set on drag,
    // otherwise the drag would silently drop on the floor and visual-mode
    // selection would only enter on mouse release.
    Qt::MouseButton button = Qt::NoButton;
    if(type == QEvent::MouseMove) {
        const Qt::MouseButtons held = ev->buttons();
        if(held & Qt::LeftButton) button = Qt::LeftButton;
        else if(held & Qt::MiddleButton) button = Qt::MiddleButton;
        else if(held & Qt::RightButton) button = Qt::RightButton;
        else return input; // hover, nothing to send
    } else {
        button = ev->button();
    }

    switch(button) {
        case Qt::LeftButton:
            input.button = QStringLiteral("left");
            break;
        case Qt::RightButton:
            input.button = QStringLiteral("right");
            break;
        case Qt::MiddleButton:
            input.button = QStringLiteral("middle");
            break;
        default:
            return input;
    }

    switch(type) {
        case QEvent::MouseButtonPress:
            input.action = QStringLiteral("press");
            break;
        case QEvent::MouseButtonRelease:
            input.action = QStringLiteral("release");
            break;
        case QEvent::MouseMove:
            input.action = QStringLiteral("drag");
            break;
        default:
            return input;
    }

    QString modifier;
    const Qt::KeyboardModifiers mods = ev->modifiers();
    if(mods & Qt::ShiftModifier) modifier += QStringLiteral("S-");
    if(mods & Qt::ControlModifier) modifier += QStringLiteral("C-");
    if(mods & Qt::AltModifier) modifier += QStringLiteral("M-");
    input.modifier = std::move(modifier);
    input.valid = true;
    return input;
}

InputHandler::MouseInput InputHandler::wheelFor(int deltaX, int deltaY,
                                                Qt::KeyboardModifiers mods) {
    MouseInput input;
    if(deltaX == 0 && deltaY == 0) return input;

    input.button = QStringLiteral("wheel");
    // Widen before qAbs: qAbs(INT_MIN) is undefined and asserts in debug Qt.
    if(qAbs(static_cast<qint64>(deltaX)) > qAbs(static_cast<qint64>(deltaY))) {
        input.action = deltaX > 0 ? QStringLiteral("left") : QStringLiteral("right");
    } else {
        input.action = deltaY > 0 ? QStringLiteral("up") : QStringLiteral("down");
    }

    input.modifier = modString(mods);
    input.valid = true;
    return input;
}

} // namespace dot
