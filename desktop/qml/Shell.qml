import QtQuick
import Dot 1.0

Item {
    id: root
    clip: true
    focus: true

    property alias cellWidth:  baseGrid.cellWidth
    property alias cellHeight: baseGrid.cellHeight
    property alias metrics: desktopMetrics
    property bool commandPanelVisible: false

    // Global grid (id=1) backs the whole shell.
    GridItem {
        id: baseGrid
        anchors.fill: parent
        connector: $connector
        gridId: 1
        focus: true
    }

    DesktopMetrics {
        id: desktopMetrics
        grid: baseGrid
    }

    ImageItem {
        grid: baseGrid
        model: $connector.images
        objectName: "imageLayer"
    }

    // Cursor overlay. Sibling of baseGrid so its texture composites on top of
    // the grid. Cursor
    // blink and cursor moves invalidate only the previous + current cell on
    // this item — the grid item never repaints for cursor activity. Bound to
    // baseGrid's metrics so font/linespace changes propagate through Shell
    // without a separate signal hop.
    CursorItem {
        anchors.fill: baseGrid
        visible: !root.commandPanelVisible
        z: 99
        connector:    $connector
        cellWidth:    baseGrid.cellWidth
        cellHeight:   baseGrid.cellHeight
        cellBaseline: baseGrid.cellBaseline
        fontName:     baseGrid.fontName
        fontSize:     baseGrid.fontSize
        cornerRadius: desktopMetrics.cursorCornerRadius
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.NoButton  // GridItem handles mouse
        onWheel: function(wheelEvent) { wheelEvent.accepted = false }
        propagateComposedEvents: true
        z: -1
    }

    // Hands focus back to the long-lived baseGrid (the item that owns focus).
    // Used by Main.qml when the chat panel closes.
    function focusGrid() { baseGrid.forceActiveFocus() }

    Component.onCompleted: baseGrid.forceActiveFocus()
}
