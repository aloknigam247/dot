import QtQuick
import Dot 1.0

// Dockable chat panel. Long-lived item (never a Repeater delegate) so its
// focus, the ChatBackend instance and its transcript model, and per-delegate
// state survive nvim window churn. Owns one ChatBackend (creatable
// QML_ELEMENT). Focus-handoff protocol:
// open() takes focus for the input; requestClose() emits closed() so the host
// (Main.qml) can hand focus back to the long-lived baseGrid — otherwise
// keystrokes would stop reaching nvim.
Rectangle {
    id: panel
    objectName: "chatPanel"
    clip: true
    color: colors.paneBackground
    opacity: colors.paneValid ? 1 : 0
    radius: metrics.paneCornerRadius
    visible: false

    readonly property ColorPalette colors: $connector.colorPalette

    // Public surface for bindings and tests.
    property alias model: chatBackend.model
    property alias inputField: input

    required property DesktopMetrics metrics

    // Acceptance clears the input only when the draft is unchanged since the send.
    property bool draftEdited: false

    signal closed()

    function open() {
        // visible MUST be set before forceActiveFocus(): focusing a hidden
        // item is a no-op.
        visible = true
        input.forceActiveFocus()
    }

    function requestClose() {
        visible = false
        closed()
    }

    function sendInput(text) {
        if (visible && colors.paneValid && chatBackend.send(text))
            draftEdited = input.inputMethodComposing
    }

    ChatBackend {
        id: chatBackend

        onSendAccepted: {
            if (!panel.draftEdited)
                input.clear()
        }
    }

    Column {
        anchors.fill: parent
        anchors.margins: panel.metrics.nestedGap

        ListView {
            id: list
            objectName: "chatTranscript"
            width: parent.width
            height: Math.max(0, parent.height - inputRow.height)
            model: chatBackend.model
            clip: true
            spacing: 6
            topMargin: 6
            bottomMargin: 6
            // Follow the newest message until the user scrolls away from the end. Delegate
            // heights settle after rows arrive and after width or font changes, so follow on
            // layout changes rather than on count changes.
            property bool following: true
            function follow() {
                if (following && !moving)
                    positionViewAtEnd()
            }
            onContentHeightChanged: Qt.callLater(follow)
            onHeightChanged: Qt.callLater(follow)
            onMovementEnded: following = atYEnd

            delegate: Item {
                id: block
                required property string author
                required property string text

                width: ListView.view ? ListView.view.width : 0
                height: bubble.height + 4

                Rectangle {
                    id: bubble
                    x: 8
                    y: 2
                    width: Math.max(0, parent.width - 2 * x)
                    height: msg.implicitHeight + 12
                    radius: 6
                    color: block.author === "user" ? "#0e4429"
                         : block.author === "system" ? panel.colors.resting
                         : "#333333"

                    Text {
                        id: msg
                        objectName: "chatMessage"
                        x: Math.max(0, Math.min(6, (parent.width - panel.metrics.cellWidth) / 2))
                        y: 6
                        width: parent.width - 2 * x
                        text: block.text
                        // Plain text only — never interpret user input as rich
                        // text / HTML.
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: block.author === "system" ? panel.colors.text : panel.colors.primaryText
                        font.family: $connector.guifontFamily
                        font.pointSize: $connector.guifontSize
                    }
                }
            }
        }

        Rectangle {
            id: inputRow
            objectName: "chatInputRow"
            width: parent.width
            height: Math.max(0, Math.min(panel.metrics.rowHeight + 2 * panel.metrics.padding, parent.height))
            radius: panel.metrics.cornerRadius
            color: panel.colors.resting
            border.color: input.activeFocus ? panel.colors.accent : panel.colors.raised
            border.width: 1

            TextInput {
                id: input
                objectName: "chatInput"
                anchors.fill: parent
                padding: panel.metrics.padding
                verticalAlignment: TextInput.AlignVCenter
                color: panel.colors.primaryText
                clip: true
                selectByMouse: true
                font: panel.metrics.textFont
                Accessible.name: qsTr("Chat input")

                onAccepted: panel.sendInput(text)
                onInputMethodComposingChanged: {
                    if (inputMethodComposing)
                        panel.draftEdited = true
                }
                onTextChanged: panel.draftEdited = true
                // Escape hands focus back to the grid via requestClose().
                Keys.onEscapePressed: panel.requestClose()
            }
        }
    }
}
