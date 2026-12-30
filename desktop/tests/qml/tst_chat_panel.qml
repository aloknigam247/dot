import QtQuick
import QtTest
import Dot 1.0

// Tier 3 — ChatPanel / ChatModel in isolation. Each test gets a fresh panel via
// createTemporaryObject so model state never leaks between cases.
TestCase {
    name: "ChatPanel"
    width: 400
    height: 500
    visible: true
    when: windowShown

    Component {
        id: panelComp
        ChatPanel {
            anchors.fill: parent
            metrics: DesktopMetrics { grid: GridItem {} }
        }
    }

    Component {
        id: mainComp
        Main { visible: true }
    }

    Component {
        id: fontSpyComp
        SignalSpy { signalName: "fontChanged" }
    }

    SignalSpy {
        id: closedSpy
        signalName: "closed"
    }

    function make() {
        var p = createTemporaryObject(panelComp, this)
        verify(p !== null)
        return p
    }

    function makeMain() {
        const main = createTemporaryObject(mainComp, null)
        verify(main !== null)

        const panel = findChild(main, "chatPanel")
        const shell = findChild(main, "shell")
        const toggle = findChild(main, "chatToggle")
        verify(panel !== null && shell !== null && toggle !== null)
        verify(shell.metrics !== null && shell.metrics.grid !== null)

        return {
            grid: shell.metrics.grid,
            handle: findChild(main, "chatResizeHandle"),
            icon: findChild(main, "chatIcon"),
            input: panel.inputField,
            metrics: shell.metrics,
            panel: panel,
            shell: shell,
            toggle: toggle,
            window: main
        }
    }

    function init() {
        failOnWarning(/TypeError|ReferenceError|Binding loop|Unable to assign/)
        $connector.onOptionSet("linespace", 0)
    }

    // The newest row's text is shown and lies wholly inside the transcript viewport.
    function newestVisible(list) {
        const newest = list.model.textAt(list.count - 1)
        for (const block of list.contentItem.children) {
            const message = findChild(block, "chatMessage")
            if (message === null || message.text !== newest || !message.visible)
                continue
            const rect = message.mapToItem(list, 0, 0, message.width, message.height)
            return rect.width > 0 && rect.y >= 0 && rect.y + rect.height <= list.height
        }
        return false
    }

    // Long unspaced JSON, like the CLI's raw SDK items, so rows wrap to many lines.
    function rawRow(size, seed) {
        let text = ""
        for (let i = 0; text.length < size; ++i)
            text += `{"k${seed}":"v${i}x${i * 7919}"},`
        return text.slice(0, size)
    }

    function test_hidden_by_default() {
        var p = make()
        verify(!p.visible)
        compare(p.model.count, 0)
    }

    function test_chat_allocation_boundaries() {
        const metrics = make().metrics
        const minEditor = metrics.editorMinimumExtent
        const minChat = metrics.chatMinimumAllocation
        const minPair = metrics.pairMinimumWidth
        compare(metrics.preferredChatAllocation, 360)

        for (const width of [minPair - 1, minPair, minPair + 1, 1200]) {
            const maxChat = width - minEditor
            for (const preferred of [minChat - 1, minChat, minChat + 1, maxChat - 1, maxChat, maxChat + 1, 360]) {
                metrics.preferredChatAllocation = preferred
                const expected = width < minPair ? 0 : preferred < minChat ? minChat
                                 : preferred > maxChat ? maxChat : preferred
                compare(metrics.chatAllocation(width, true), expected, `width ${width} preference ${preferred}`)
                compare(metrics.chatAllocation(width, false), 0)
            }
        }

        for (const preferred of [minChat - 1, minChat, minChat + 1, 360, 1000]) {
            metrics.preferredChatAllocation = preferred
            const chat = Math.max(preferred, minChat)
            for (const extent of [minEditor - 1, minEditor, minEditor + 1, metrics.editorExtent(40)]) {
                compare(metrics.windowWidthForPaneExtent(extent, false), extent)
                const width = Math.max(extent, minEditor) + chat
                compare(metrics.windowWidthForPaneExtent(extent, true), width)
                if (extent >= minEditor)
                    compare(width - metrics.chatAllocation(width, true), extent)
            }

            for (let cols = 1; cols < 12; ++cols) {
                const size = metrics.windowSizeForGrid(cols, 3, true)
                compare(size.width, minEditor + chat)
                compare(metrics.cellsForWindow(size.width, size.height, true).width, 12)
            }
        }

        for (let cols = 12; 1200 - metrics.editorExtent(cols) >= minChat; ++cols) {
            const allocation = metrics.chatAllocationForEditorColumns(1200, cols)
            metrics.preferredChatAllocation = allocation
            compare(metrics.cellsForWindow(1200, 780, true).width, cols)
        }
        for (const size of [Qt.size(0, 0), Qt.size(10, 10),
                            metrics.windowSizeForGrid(11, 2, false), metrics.windowSizeForGrid(12, 3, false)]) {
            compare(metrics.cellsForWindow(size.width, size.height, false), Qt.size(12, 3))
        }
        compare(metrics.grid.cellsForSize(Qt.size(19 * metrics.cellWidth - 1e-9, 5 * metrics.rowHeight - 1e-9)),
                Qt.size(19, 5))

        function roundTrip(cols, rows, visible) {
            const size = metrics.windowSizeForGrid(cols, rows, visible)
            compare(metrics.cellsForWindow(size.width, size.height, visible), Qt.size(cols, rows))
        }
        metrics.preferredChatAllocation = 360
        for (let cols = 12; cols < 300; ++cols) roundTrip(cols, 3, false)
        for (let rows = 3; rows < 100; ++rows) {
            roundTrip(12, rows, false)
            roundTrip(12, rows, true)
        }
        for (const preferred of [minChat, 360, 1000]) {
            metrics.preferredChatAllocation = preferred
            for (let cols = 12; cols < 300; ++cols) roundTrip(cols, 3, true)
        }
    }

    function test_open_focuses_input_close_hides() {
        var p = make()
        closedSpy.clear()
        closedSpy.target = p

        p.open()
        verify(p.visible)
        tryVerify(function() { return p.inputField.activeFocus })

        p.requestClose()
        verify(!p.visible)
        compare(closedSpy.count, 1)

        const ui = makeMain()
        verify(!ui.toggle.activeFocusOnTab)
        verify(!ui.toggle.selected)
        ui.toggle.activate()
        verify(ui.panel.visible)
        verify(ui.toggle.selected)
        compare(ui.toggle.Accessible.name, "Close chat")
        tryVerify(function() { return ui.input.activeFocus })

        ui.panel.requestClose()
        verify(!ui.panel.visible)
        verify(!ui.toggle.selected)
        compare(ui.toggle.Accessible.name, "Open chat")
        tryVerify(function() { return ui.grid.activeFocus })
        verify(!ui.toggle.activeFocus)
    }

    function test_resize_handle_paint() {
        const ui = makeMain()
        verify(ui.handle !== null)
        verify(!ui.handle.visible)
        ui.toggle.activate()
        tryVerify(function() { return ui.input.activeFocus })
        tryVerify(function() { return ui.handle.visible })
        const colors = $connector.colorPalette
        const allocation = ui.window.width - ui.panel.x
        const preference = ui.metrics.preferredChatAllocation
        const x = ui.handle.width / 2
        const y = ui.handle.height / 2
        const content = ui.window.contentItem
        const center = ui.panel.x - ui.metrics.frameGap / 2
        const grip = ui.handle.grip
        const gripHeight = grip.height
        const gripTop = (ui.handle.height - gripHeight) / 2
        compare(gripHeight, Math.min(48, ui.handle.height))
        const offsets = [-1.5, -0.5, 0.5, 1.5]
        const points = []
        const samples = []
        function addPoint(dx, dy, kind) {
            points.push(Qt.point(center + dx, ui.panel.y + dy))
            samples.push(kind)
        }
        for (const dy of [1, gripTop - 1, ui.handle.height / 2, gripTop + gripHeight + 1,
                          ui.panel.height - 2]) {
            const insideGrip = dy >= gripTop && dy < gripTop + gripHeight
            for (const dx of offsets)
                addPoint(dx, dy, insideGrip && Math.abs(dx) < 1 ? "filled" : "outside")
        }
        for (const dy of [gripTop + 2, gripTop + gripHeight - 2]) {
            addPoint(0, dy, "filled")
            if ($expectedScaleFactor > 1) {
                const cornerY = dy < ui.handle.height / 2 ? gripTop + 0.25
                                                          : gripTop + gripHeight - 0.25
                addPoint(-0.75, cornerY, "rounded")
                addPoint(0.75, cornerY, "rounded")
            }
        }
        function stripePixels() {
            const pixels = $cmdlineFixture.grabPixels(content, points)
            compare(pixels.length, points.length)
            return pixels
        }
        mouseMove(ui.panel, ui.panel.width / 2, ui.panel.height / 2)
        tryVerify(function() { return !ui.handle.containsMouse })
        ui.handle.opacity = 0
        const resting = stripePixels()
        ui.handle.opacity = 1
        function checkStripe(highlighted) {
            const pixels = stripePixels()
            for (let i = 0; i < pixels.length; ++i) {
                if (!highlighted || samples[i] === "outside")
                    compare(pixels[i], resting[i])
                else if (samples[i] === "filled")
                    compare(pixels[i], colors.text)
                else {
                    // The item capture has a transparent gap; antialiased edge pixels are premultiplied.
                    compare(resting[i].a, 0)
                    const edge = pixels[i]
                    verify(edge.a < 1)
                    for (const channel of ["r", "g", "b"])
                        fuzzyCompare(edge[channel], colors.text[channel] * edge.a, 1 / 255)
                }
            }
        }
        compare(grip.radius, grip.width / 2)
        checkStripe(false)
        mouseMove(ui.handle, x, y)
        tryVerify(function() { return ui.handle.containsMouse })
        compare(ui.handle.cursorShape, Qt.SplitHCursor)
        checkStripe(true)
        compare(ui.window.width - ui.panel.x, allocation)
        mousePress(ui.handle, x, y)
        verify(ui.handle.pressed)
        mouseMove(ui.handle, x, -1)
        verify(ui.handle.pressed && !ui.handle.containsMouse)
        checkStripe(true)
        mouseRelease(ui.handle, x, -1)
        verify(!ui.handle.pressed)
        checkStripe(false)
        compare(ui.window.width - ui.panel.x, allocation)
        compare(ui.metrics.preferredChatAllocation, preference)
        tryVerify(function() { return ui.input.activeFocus })
    }

    function test_resize_grip_short_height() {
        const ui = makeMain()
        ui.toggle.activate()
        tryVerify(function() { return ui.handle.visible })
        ui.handle.height = 12
        compare(ui.handle.gripHeight, ui.handle.height)
        compare(ui.handle.grip.height, 12)
        mouseMove(ui.handle, ui.handle.width / 2, ui.handle.height / 2)
        tryVerify(function() { return ui.handle.containsMouse })
        const center = ui.panel.x - ui.metrics.frameGap / 2
        const point = Qt.point(center, ui.panel.y + ui.handle.height / 2)
        const pixels = $cmdlineFixture.grabPixels(ui.window.contentItem, [point])
        compare(pixels.length, 1)
        compare(pixels[0], $connector.colorPalette.text)
    }

    function test_resize_handle_ignores_non_left_drag() {
        const ui = makeMain()
        ui.toggle.activate()
        tryVerify(function() { return ui.input.activeFocus && ui.handle.visible })
        const allocation = ui.window.width - ui.panel.x
        const preference = ui.metrics.preferredChatAllocation
        const x = ui.handle.width / 2
        const y = ui.handle.height / 2
        const target = x - 2 * ui.metrics.cellWidth
        for (const button of [Qt.MiddleButton, Qt.RightButton]) {
            mousePress(ui.handle, x, y, button)
            verify(!ui.handle.pressed)
            mouseMove(ui.handle, target, y, -1, button)
            mouseRelease(ui.handle, target, y, button)
            compare(ui.window.width - ui.panel.x, allocation)
            compare(ui.metrics.preferredChatAllocation, preference)
        }
    }

    function test_minimum_chat_allocation_fits_transcript_glyph() {
        const ui = makeMain()
        const savedFont = $connector.guifont
        try {
            $connector.onOptionSet("guifont", "Cascadia Code:h1")
            verify(ui.metrics.cellWidth <= 2)
            ui.toggle.activate()
            ui.panel.model.appendBlock("system", "M")
            tryVerify(() => findChild(ui.panel, "chatMessage") !== null)
            const message = findChild(ui.panel, "chatMessage")
            const bubble = message.parent
            function checkGaps(expected) {
                compare(message.x, expected)
                compare(bubble.width - message.x - message.width, expected)
            }
            const normal = ui.metrics.preferredChatAllocation
            const outerInsets = ui.panel.width - bubble.width
            checkGaps(6)
            ui.metrics.preferredChatAllocation = ui.metrics.chatMinimumAllocation
            compare(ui.window.width - ui.panel.x, ui.metrics.chatMinimumAllocation)
            compare(bubble.width, ui.panel.width - outerInsets)
            verify(message.width >= ui.metrics.cellWidth,
                   `message width ${message.width}, cell ${ui.metrics.cellWidth}`)
            ui.metrics.preferredChatAllocation = normal
            checkGaps(6)

            const partial = ui.metrics.cellWidth + 4
            ui.panel.width = outerInsets + partial
            compare(bubble.width, partial)
            compare(message.width, ui.metrics.cellWidth)
            checkGaps(2)
            ui.panel.width = outerInsets - 1
            compare(bubble.width, 0)
            compare(message.width, 0)
            checkGaps(0)
        } finally {
            $connector.onOptionSet("guifont", savedFont)
        }
    }

    function test_toggle_paint_follows_selection() {
        const ui = makeMain()
        const background = findChild(ui.toggle, "background")
        verify(background !== null)
        const colors = $connector.colorPalette
        verify(Qt.colorEqual(background.color, "transparent"))
        verify(Qt.colorEqual(ui.icon.tint, colors.text))

        ui.toggle.activate()
        verify(Qt.colorEqual(background.color, colors.selection))
        verify(Qt.colorEqual(ui.icon.tint, colors.selectedText))

        ui.panel.requestClose()
        verify(Qt.colorEqual(background.color, "transparent"))
        verify(Qt.colorEqual(ui.icon.tint, colors.text))
    }

    function test_append_block_adds_external_messages() {
        var p = make()
        p.model.appendBlock("user", "hello")
        p.model.appendBlock("assistant", "reply")

        compare(p.model.count, 2)
        compare(p.model.authorAt(0), "user")
        compare(p.model.textAt(0), "hello")
        compare(p.model.authorAt(1), "assistant")
        compare(p.model.textAt(1), "reply")
    }

    function test_empty_append_block_is_ignored() {
        var p = make()
        p.model.appendBlock("assistant", "")
        compare(p.model.count, 0)
    }

    function test_geometry_does_not_track_font() {
        const ui = makeMain()
        verify(ui.icon !== null)
        for (const size of [6, 12, 24]) {
            ui.grid.fontSize = size
            compare(ui.metrics.cornerRadius, 4)
            compare(ui.metrics.padding, 4)
            compare(ui.input.padding, 4)
            compare(ui.input.parent.radius, 4)
            compare(ui.toggle.cornerRadius, 4)
            compare(ui.toggle.padding, 4)
            compare(ui.icon.cornerRadius, 4)
            compare(ui.icon.padding, 4)
            compare(ui.icon.x, 0)
            compare(ui.icon.y, 0)
            compare(ui.icon.width, ui.toggle.width)
            compare(ui.icon.height, ui.toggle.height)
            compare(ui.icon.strokeWidth, 1.5)
            verify(ui.icon.symbolSize > 0)
            verify(ui.icon.symbolSize <= ui.icon.width - 2 * ui.icon.padding)
            verify(ui.icon.symbolSize <= ui.icon.height - 2 * ui.icon.padding)
        }
        compare(ui.window.screen.devicePixelRatio, $expectedScaleFactor)
    }

    function test_metrics_survive_detach_and_reattach() {
        const ui = makeMain()
        const fontSpy = createTemporaryObject(fontSpyComp, this, {target: ui.grid})
        verify(fontSpy !== null)
        const rowHeight = ui.metrics.rowHeight
        const cellWidth = ui.metrics.cellWidth
        const parent = ui.grid.parent

        ui.grid.parent = null
        compare(fontSpy.count, 0)
        compare(ui.metrics.rowHeight, rowHeight)
        compare(ui.metrics.cellWidth, cellWidth)
        compare(ui.panel.metrics, ui.metrics)
        compare(ui.toggle.metrics, ui.metrics)

        ui.grid.parent = parent
        verify(fontSpy.count > 0)
        compare(ui.metrics.rowHeight, rowHeight)
        compare(ui.metrics.cellWidth, cellWidth)
        compare(ui.metrics.grid, ui.grid)
    }

    function test_shared_row_tracks_font() {
        const ui = makeMain()
        compare(ui.panel.metrics, ui.metrics)
        compare(ui.toggle.metrics, ui.metrics)
        ui.grid.fontSize = 12
        const initialRow = ui.metrics.rowHeight

        for (const size of [12, 24]) {
            ui.grid.fontSize = size
            compare(ui.input.font.family, ui.grid.fontName)
            compare(ui.input.font.pointSize, size)
            compare(ui.input.font.letterSpacing, ui.metrics.textFont.letterSpacing)
            compare(ui.input.height - 2 * ui.input.padding, ui.grid.cellHeight)
            compare(ui.toggle.height - 2 * ui.toggle.padding, ui.grid.cellHeight)
            compare(ui.toggle.width, ui.toggle.height)
            compare(ui.metrics.cellWidth, ui.grid.cellWidth)
            compare(ui.metrics.cellBaseline, ui.grid.cellBaseline)
            verify(ui.metrics.iconSize <= ui.toggle.width - 2 * ui.toggle.padding)
            compare(ui.icon.symbolSize, ui.metrics.iconSize)
        }
        verify(ui.metrics.rowHeight > initialRow)
        const fontRow = ui.metrics.rowHeight
        $connector.onOptionSet("linespace", 6)
        verify(ui.metrics.rowHeight > fontRow)
        compare(ui.input.height - 2 * ui.input.padding, ui.grid.cellHeight)
        compare(ui.toggle.height - 2 * ui.toggle.padding, ui.grid.cellHeight)
        compare(ui.input.font.pointSize, 24)
        $connector.onOptionSet("linespace", 0)
        compare(ui.metrics.rowHeight, fontRow)
    }

    function test_startup_metrics_match_window_dpr() {
        const ui = makeMain()
        const cellWidth = ui.metrics.cellWidth
        const fontSize = ui.grid.fontSize
        const rowHeight = ui.metrics.rowHeight
        compare(ui.window.screen.devicePixelRatio, $expectedScaleFactor)
        verify(cellWidth > 0 && rowHeight > 0)
        verify(ui.input.height > 0 && ui.toggle.width > 0 && ui.toggle.height > 0)

        ui.grid.fontSize = fontSize + 1
        ui.grid.fontSize = fontSize
        compare(ui.metrics.cellWidth, cellWidth)
        compare(ui.metrics.rowHeight, rowHeight)
        compare(ui.input.height - 2 * ui.input.padding, rowHeight)
        compare(ui.toggle.height - 2 * ui.toggle.padding, rowHeight)
    }

    function test_teardown_keeps_bindings_valid() {
        const ui = makeMain()
        ui.window.close()
        ui.window.destroy()
        wait(0)
    }

    function test_system_bubble_uses_message_palette() {
        const p = make()
        p.open()
        p.model.appendBlock("system", "raw SDK item")
        tryVerify(function() { return findChild(p, "chatMessage") !== null })
        const message = findChild(p, "chatMessage")
        verify(Qt.colorEqual(message.parent.color, p.colors.resting))
        verify(Qt.colorEqual(message.color, p.colors.text))
    }

    function test_transcript_follows_newest_data() {
        return ["flicking", "hidden", "open", "resized", "resized_scrolled_away", "scrolled_away", "wheel"]
            .map(tag => ({ tag: tag }))
    }

    function test_divider_drag_rewraps_without_following_newest() {
        const ui = makeMain()
        ui.toggle.activate()
        tryVerify(() => ui.handle.visible && ui.input.activeFocus)
        const list = findChild(ui.panel, "chatTranscript")
        verify(list !== null)
        for (let i = 0; i < 20; ++i)
            list.model.appendBlock("system", i + " " + "wrapping reply ".repeat(20))
        list.model.appendBlock("system", "newest")
        tryVerify(() => newestVisible(list))

        list.flickDeceleration = 200000
        list.maximumFlickVelocity = 200000
        list.flick(0, 200000)
        tryVerify(() => !list.moving && list.atYBeginning)
        verify(!newestVisible(list))
        function firstLines() {
            const first = list.itemAtIndex(0)
            const message = first ? findChild(first, "chatMessage") : null
            return message ? message.lineCount : 0
        }
        const before = firstLines()
        verify(before > 1)
        const content = ui.window.contentItem
        const grip = ui.handle.mapToItem(content, ui.handle.width / 2, ui.handle.height / 2)
        const target = grip.x - 12 * ui.metrics.cellWidth
        mousePress(content, grip.x, grip.y)
        verify(ui.handle.pressed)
        mouseMove(content, target, grip.y, -1, Qt.LeftButton)
        mouseRelease(content, target, grip.y)
        tryVerify(() => firstLines() > 0 && firstLines() < before)
        list.forceLayout()
        wait(0)
        verify(!list.atYEnd)
        verify(!newestVisible(list))
    }

    function test_transcript_follows_newest(data) {
        const ui = makeMain()
        const list = findChild(ui.panel, "chatTranscript")
        verify(list !== null)
        const model = ui.panel.model
        if (data.tag !== "hidden") {
            ui.toggle.activate()
            tryVerify(function() { return ui.input.activeFocus })
        }
        // Run follow-ups queued while the window was built, so only the steps below move the view.
        wait(0)
        // Uniform rows have exact heights, so only the resize or the user's scroll moves the view.
        const uniform = ["flicking", "resized", "resized_scrolled_away", "scrolled_away", "wheel"]
            .includes(data.tag)
        for (let i = 0; i < (uniform ? 40 : 10); ++i)
            model.appendBlock("system", uniform ? "row " + i : rawRow(i === 3 ? 50000 : 4000, i))
        model.appendBlock("system", "newest")
        if (data.tag === "hidden") {
            verify(!newestVisible(list))
            ui.toggle.activate()
            tryVerify(function() { return ui.input.activeFocus })
        }
        tryVerify(function() { return newestVisible(list) })
        if (data.tag === "flicking") {
            // A slow flick is still moving when the next row arrives.
            list.flickDeceleration = 150
            list.flick(0, 300)
            tryVerify(function() { return list.moving })
            model.appendBlock("system", "unread")
            tryVerify(function() { return !list.moving }, 10000)
            verify(!list.atYEnd)
            verify(!newestVisible(list))
            const contentY = list.contentY
            model.appendBlock("system", "later")
            wait(200)
            compare(list.contentY, contentY)
        } else if (data.tag === "resized") {
            const contentHeight = list.contentHeight
            const height = list.height
            ui.panel.height -= 200
            compare(list.height, height - 200)
            tryVerify(function() { return newestVisible(list) })
            compare(list.contentHeight, contentHeight)
        } else if (data.tag === "resized_scrolled_away") {
            list.flickDeceleration = 200000
            list.maximumFlickVelocity = 200000
            list.flick(0, 200000)
            tryVerify(function() { return !list.moving })
            verify(!newestVisible(list))
            const contentY = list.contentY
            const height = list.height
            ui.panel.height -= 200
            compare(list.height, height - 200)
            wait(0)
            compare(list.contentY, contentY)
            verify(!newestVisible(list))
        } else if (data.tag === "scrolled_away") {
            // Let one flick reach either end of the transcript.
            list.flickDeceleration = 200000
            list.maximumFlickVelocity = 200000
            list.flick(0, 200000)
            tryVerify(function() { return !list.moving })
            verify(!newestVisible(list))
            const contentY = list.contentY
            model.appendBlock("system", "unread")
            wait(200)
            compare(list.contentY, contentY)
            verify(!newestVisible(list))
            list.flick(0, -200000)
            tryVerify(function() { return !list.moving && list.atYEnd })
            model.appendBlock("system", "caught up")
            tryVerify(function() { return newestVisible(list) })
        } else if (data.tag === "wheel") {
            const x = list.width / 2
            const y = list.height / 2
            for (let i = 0; i < 20 && newestVisible(list); ++i) {
                mouseWheel(list, x, y, 0, 120)
                tryVerify(function() { return !list.moving }, 10000)
            }
            verify(!newestVisible(list))
            const contentY = list.contentY
            model.appendBlock("system", "unread")
            wait(200)
            compare(list.contentY, contentY)
            verify(!newestVisible(list))
            for (let i = 0; i < 40 && !list.atYEnd; ++i) {
                mouseWheel(list, x, y, 0, -120)
                tryVerify(function() { return !list.moving }, 10000)
            }
            verify(list.atYEnd)
            model.appendBlock("system", "caught up")
            tryVerify(function() { return newestVisible(list) })
        }
    }
}
