import QtQuick
import QtQuick.Window
import Dot 1.0

Window {
    id: window
    width: 1200
    height: 780
    // Start hidden. main.cpp fires nvim_ui_attach(80, 24) before this engine
    // is constructed, so the very first redraw flush paints at the 80x24
    // placeholder size. We flip visible=true only after the post-attach
    // tryResize has reached the real geometry — otherwise the user sees the
    // window pop up at 80x24 and visibly jump to 1200x780 a moment later.
    visible: false
    title: $connector.title || "dot"
    color: _startupFailed ? systemPalette.window : $connector.colorPalette.frame

    SystemPalette {
        id: systemPalette
    }

    // Keep the first frame hidden until Neovim flushes the current startup target.
    property int _requestedCols: 0
    property int _requestedRows: 0
    property bool _shown: false
    property bool _showSafetyExpired: false
    readonly property bool _startupFailed: $connector.startupError.length > 0
    readonly property bool chatFits: width >= shell.metrics.pairMinimumWidth

    onChatFitsChanged: {
        if (!chatFits && chatPanel.visible) chatPanel.requestClose()
    }

    Component.onCompleted: {
        if (_startupFailed) {
            _syncTitleBar()
            Qt.callLater(function() { window._showStartupFailure() })
        } else {
            _recomputeTarget()
            _maybeResize()
            _syncTitleBar()
        }
    }

    // Recompute target (cols, rows) from the current window and cell dimensions.
    // Called at startup and again if guifont changes before the window is shown.
    function _recomputeTarget() {
        const cells = shell.metrics.cellsForWindow(window.width, window.height, chatPanel.visible)
        _requestedCols = cells.width
        _requestedRows = cells.height
    }

    // main.cpp fires nvim_ui_attach(80, 24) early (before this engine is
    // constructed) so the handshake overlaps with QML cold load. By the time
    // this runs `$connector.attached` is usually true; if it isn't yet (slow
    // RPC, or a test that didn't pre-attach), fall back to attachUi here.
    // The onAttachedChanged Connections below re-runs this when attach lands
    // late, which fires tryResize against an already-attached UI.
    property bool _attachIssued: false
    function _maybeResize() {
        if (_startupFailed) return
        if (_requestedCols === 0 || _requestedRows === 0) return

        if ($connector.attached) {
            $connector.tryResize(_requestedCols, _requestedRows)
            _showSafetyTimer.restart()
        } else if (!_attachIssued) {
            _attachIssued = true
            $connector.attachUi(_requestedCols, _requestedRows)
        }
    }

    function _showIfReady() {
        if (_shown) return
        if (_startupFailed) return
        if (!$connector.colorPalette.chromeValid || !$connector.colorPalette.paneValid) return
        if (_requestedCols === 0 || _requestedRows === 0) return

        const editorGrid = $connector.grid
        const cols = editorGrid.gridCols(1)
        const rows = editorGrid.gridRows(1)
        if (cols > 0 && rows > 0 && (_showSafetyExpired || (cols === _requestedCols && rows === _requestedRows))) {
            _shown = true
            _applyNvimSize(cols, rows)
            window.visible = true
        }
    }

    function _showStartupFailure() {
        if (_shown || !_startupFailed) return
        _showSafetyTimer.stop()
        _shown = true
        window.visible = true
    }

    // Invert the pane fit rather than adding the current chat width: the current
    // width may be clamped below the preferred width.
    function _applyNvimSize(cols, rows) {
        if (!_shown) return
        const size = shell.metrics.windowSizeForGrid(cols, rows, chatPanel.visible)
        window.width = size.width
        window.height = size.height
    }

    function _toggleFullScreen() {
        if (window.visibility === Window.FullScreen) {
            window.visibility = Window.Windowed
            return
        }

        // Fit Neovim in parallel with the OS fullscreen transition.
        const currentScreen = window.screen
        if (currentScreen) {
            const cells = shell.metrics.cellsForWindow(currentScreen.width, currentScreen.height, chatPanel.visible)
            $connector.tryResize(cells.width, cells.height)
        }
        window.visibility = Window.FullScreen
    }

    Connections {
        target: $connector
        function onStartupErrorChanged() {
            _syncTitleBar()
            if ($connector.startupError.length > 0) {
                Qt.callLater(function() { window._showStartupFailure() })
            }
        }
        // When attach lands after Component.onCompleted (engine cold-loaded
        // faster than nvim handshake), fire the deferred tryResize — but only
        // during the initial boot show. attachedChanged also fires on a :restart
        // re-attach (which already re-attaches at the live size); re-running the
        // boot resize there would clobber it with the stale boot-time request.
        function onAttachedChanged() { if (!_shown) _maybeResize() }
        // The first flush whose grid 1 matches the requested geometry is
        // the cue: at this point nvim has resized AND repainted at the real
        // size, so the very first frame Qt swaps will be correct.
        function onFlush() { _showIfReady() }
        // nvim resized grid 1 itself (e.g. :set columns/lines) — match the
        // window client area to it. NvimConnector only emits this for sizes it
        // didn't request, so GUI-drag acks never reach here.
        function onNvimRequestedResize(cols, rows) { _applyNvimSize(cols, rows) }
    }

    // React to cellWidthChanged (not guifontChanged) because GridItem
    // re-measures AFTER the guifontChanged signal — at that moment
    // shell.cellWidth is still the old value.
    Connections {
        target: shell
        function onCellWidthChanged() {
            if (_shown) return
            _recomputeTarget()
            _maybeResize()
        }
    }

    Timer {
        id: _showSafetyTimer
        interval: 1000
        repeat: false
        onTriggered: {
            _showSafetyExpired = true
            _showIfReady()
        }
    }

    function _syncTitleBar() {
        if (typeof $windowChrome === "undefined") return
        if (_startupFailed) {
            $windowChrome.applyToWindow(window, systemPalette.window)
            return
        }
        if (!$connector.colorPalette.chromeValid) return
        $windowChrome.applyToWindow(window, $connector.colorPalette.frame)
    }

    Connections {
        target: $connector.colorPalette
        function onPaletteChanged() {
            _syncTitleBar()
            _showIfReady()
        }
    }

    Loader {
        id: startupErrorLoader
        anchors.fill: parent
        active: window._startupFailed
        z: 200

        sourceComponent: Component {
            Rectangle {
                color: systemPalette.window

                Flickable {
                    id: startupErrorFlickable
                    anchors.fill: parent
                    anchors.margins: 32
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true
                    contentHeight: startupErrorText.implicitHeight
                    contentWidth: width

                    Text {
                        id: startupErrorText
                        objectName: "startupErrorText"
                        width: startupErrorFlickable.width
                        color: systemPalette.windowText
                        font.pixelSize: 16
                        text: $connector.startupError
                        textFormat: Text.PlainText
                        wrapMode: Text.WrapAnywhere

                        Accessible.name: text
                        Accessible.role: Accessible.StaticText
                    }
                }
            }
        }
    }

    Rectangle {
        id: editorPane
        objectName: "editorPane"
        readonly property rect bounds: shell.metrics.editorPaneRect(window.width, window.height, chatPanel.visible)
        x: bounds.x
        y: bounds.y
        width: bounds.width
        height: bounds.height
        color: $connector.colorPalette.paneBackground
        opacity: $connector.colorPalette.paneValid ? 1 : 0
        radius: shell.metrics.paneCornerRadius
        visible: !window._startupFailed
    }

    Shell {
        id: shell
        objectName: "shell"
        readonly property rect bounds: metrics.gridRectForWindow(window.width, window.height, chatPanel.visible)
        x: bounds.x
        y: bounds.y
        width: bounds.width
        height: bounds.height
        commandPanelVisible: commandPanel.visible
        enabled: visible
        opacity: $connector.colorPalette.paneValid ? 1 : 0
        visible: !window._startupFailed
    }

    CommandPanel {
        id: commandPanel
        objectName: "commandPanel"
        connector: $connector
        metrics: shell.metrics
        paneBounds: editorPane.bounds
        paneVisible: editorPane.visible
    }

    ChatPanel {
        id: chatPanel
        readonly property rect bounds: metrics.chatPaneRect(window.width, window.height, chatPanel.visible)
        x: bounds.x
        y: bounds.y
        width: bounds.width
        height: bounds.height
        enabled: !window._startupFailed
        metrics: shell.metrics
        visible: false
        onClosed: shell.focusGrid()
    }

    MouseArea {
        id: chatResizeHandle
        objectName: "chatResizeHandle"
        readonly property bool available: chatPanel.visible && chatPanel.enabled && window.chatFits
                                          && $connector.colorPalette.paneValid && $connector.colorPalette.chromeValid
        property bool canceling: false
        readonly property int displayedAllocation: window.width - chatPanel.x
        readonly property real gripHeight: Math.min(48, height)
        property real grabOffset: 0
        property alias grip: resizeGrip
        readonly property int hi: window.width - shell.metrics.editorMinimumExtent
        readonly property int lo: shell.metrics.chatMinimumAllocation
        x: chatPanel.x - shell.metrics.frameGap - shell.metrics.textInset
        y: chatPanel.y
        width: shell.metrics.frameGap + shell.metrics.textInset + shell.metrics.nestedGap
        height: chatPanel.height
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.SplitHCursor
        enabled: available
        hoverEnabled: true
        preventStealing: true
        visible: available && !canceling

        Accessible.description: qsTr("Chat width %1 pixels, minimum %2, maximum %3")
                                    .arg(chatPanel.width)
                                    .arg(lo - shell.metrics.frameGap)
                                    .arg(hi - shell.metrics.frameGap)
        Accessible.name: qsTr("Resize chat")
        Accessible.role: Accessible.Grip

        function cancelDrag() {
            if (!pressed) return
            // Hiding removes the grab; the button stays inert until a fresh press.
            canceling = true
            Qt.callLater(function() { chatResizeHandle.canceling = false })
        }

        function setChatAllocation(candidate: real) {
            const allocation = shell.metrics.clampChatAllocation(window.width, candidate)
            if (allocation !== displayedAllocation) shell.metrics.preferredChatAllocation = allocation
        }

        onPressed: (mouse) => {
            grabOffset = mapToItem(null, mouse.x, 0).x - chatPanel.x
        }
        onPositionChanged: (mouse) => {
            if (!pressed) return

            const edge = mapToItem(null, mouse.x, 0).x - grabOffset
            // Physical limits come first: the minimum fitted columns can leave unused pixels.
            if (edge <= window.width - hi) {
                setChatAllocation(hi)
            } else if (edge >= window.width - lo) {
                setChatAllocation(lo)
            } else {
                const targetCols = shell.metrics.cellsForWindow(edge, window.height, false).width
                const currentCols = shell.metrics.grid.cellsForSize(Qt.size(shell.width, shell.height)).width
                if (targetCols !== currentCols)
                    setChatAllocation(shell.metrics.chatAllocationForEditorColumns(window.width, targetCols))
            }
        }

        Connections {
            target: window
            function onWidthChanged() { chatResizeHandle.cancelDrag() }
            function onXChanged() { chatResizeHandle.cancelDrag() }
        }

        Connections {
            target: shell.metrics.grid
            function onFontChanged() { chatResizeHandle.cancelDrag() }
        }

        Rectangle {
            id: resizeGrip
            x: shell.metrics.textInset + (shell.metrics.frameGap - shell.metrics.nestedGap) / 2
            width: shell.metrics.nestedGap
            height: parent.gripHeight
            anchors.verticalCenter: parent.verticalCenter
            radius: width / 2
            color: chatResizeHandle.containsMouse || chatResizeHandle.pressed ? $connector.colorPalette.text
                                                                              : "transparent"
        }
    }

    NeutralButton {
        id: chatToggle
        objectName: "chatToggle"
        Accessible.name: chatPanel.visible ? qsTr("Close chat") : qsTr("Open chat")
        activeFocusOnTab: false
        enabled: visible && (chatPanel.visible || window.chatFits)
        iconOnly: true
        implicitHeight: metrics.topBandHeight
        metrics: shell.metrics
        selectable: true
        selected: chatPanel.visible
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.rightMargin: metrics.frameGap
        visible: !window._startupFailed
        z: 150

        onActivated: {
            if (chatPanel.visible) chatPanel.requestClose()
            else chatPanel.open()
        }

        Canvas {
            id: chatIcon
            objectName: "chatIcon"
            anchors.fill: parent
            property color tint: chatToggle.foreground
            readonly property real cornerRadius: chatToggle.cornerRadius
            readonly property real padding: chatToggle.padding
            readonly property real strokeWidth: Math.min(1.5, symbolSize)
            readonly property real symbolSize: Math.max(0, Math.min(width - 2 * padding, height - 2 * padding,
                                                                   chatToggle.metrics.iconSize))

            onHeightChanged: requestPaint()
            onSymbolSizeChanged: requestPaint()
            onTintChanged: requestPaint()
            onWidthChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.clearRect(0, 0, width, height)
                ctx.strokeStyle = tint
                ctx.lineJoin = "round"
                ctx.lineWidth = strokeWidth

                const inset = strokeWidth / 2
                const left = (width - symbolSize) / 2 + inset
                const top = (height - symbolSize) / 2 + inset
                const bodyWidth = Math.max(0, symbolSize - strokeWidth)
                const tailHeight = Math.min(chatToggle.padding, bodyWidth / 3)
                const bodyHeight = Math.max(0, bodyWidth - tailHeight)
                const radius = Math.min(cornerRadius, bodyWidth / 2, bodyHeight / 2)
                const tailWidth = Math.min(chatToggle.padding, Math.max(0, bodyWidth - 2 * radius))
                const tailX = Math.min(bodyWidth - radius - tailWidth, Math.max(radius, bodyWidth / 3))

                ctx.beginPath()
                ctx.moveTo(left + radius, top)
                ctx.lineTo(left + bodyWidth - radius, top)
                ctx.arcTo(left + bodyWidth, top, left + bodyWidth, top + radius, radius)
                ctx.lineTo(left + bodyWidth, top + bodyHeight - radius)
                ctx.arcTo(left + bodyWidth, top + bodyHeight, left + bodyWidth - radius, top + bodyHeight, radius)

                ctx.lineTo(left + tailX + tailWidth, top + bodyHeight)
                ctx.lineTo(left + tailX, top + bodyHeight + tailHeight)
                ctx.lineTo(left + tailX, top + bodyHeight)

                ctx.lineTo(left + radius, top + bodyHeight)
                ctx.arcTo(left, top + bodyHeight, left, top + bodyHeight - radius, radius)
                ctx.lineTo(left, top + radius)
                ctx.arcTo(left, top, left + radius, top, radius)
                ctx.closePath()
                ctx.stroke()
            }
        }
    }

    Shortcut {
        sequence: "F11"
        context: Qt.WindowShortcut
        onActivated: window._toggleFullScreen()
    }
}
