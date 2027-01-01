# Desktop architecture

## Purpose

dot is a thin, reactive layer over Neovim: Neovim owns all editing state and emits a redraw event
stream, and dot's job is to turn that stream into pixels and to turn user input back into nvim
keycodes.

The desktop client is written in C++23 / Qt / QML. It drives an embedded
`nvim --embed` process and talks to it over msgpack-rpc. The user-facing shell is QML, the text grid
uses independent Qt Quick background/text scene-graph layers, and keyboard input is translated from Qt key events into nvim
keycodes. It is currently Windows-only; build requirements are in [SETUP.md](../../SETUP.md).

## Boundaries

The [load-bearing invariants](../../desktop/AGENTS.md#load-bearing-invariants) must hold for every change below.

## Decisions

The component paths below are relative to `desktop\`.

The Neovim-side dot bootstrap lives in [`lua/dot_backend.lua`](../../desktop/lua/dot_backend.lua).

### Redraw pipeline (nvim → screen)

The redraw path is the [desktop data flow](../../desktop/AGENTS.md#data-flow).

The chat toggle sits in a band above the panes. A frame gap surrounds and separates them. The editor grid sits
at the text inset inside its pane (both in [Metrics](DESIGN.md#4-metrics)), with its left and top edges rounded up to
a whole device pixel. The grid fits as many whole
font cells as that rectangle holds, with a 12-column, 3-row minimum; smaller windows clip the grid. Neovim-requested
sizes resize the window to fit. Cell edges also align to device pixels at display scales where
cell sizes snap, including 125%, 150%, and 175%.

[`ColorPalette`](../../desktop/include/ColorPalette.h) resolves `HighlightTable` and `ModeInfo` into content-color pairs
and a Neovim-owned chrome snapshot that QML and `CursorItem` read. When it publishes, and how missing values and
restart behave, is the [color-binding contract](implementation.md#color-bindings), with its documented contrast
limitations.

The cursor snaps to Neovim's position with no movement-animation option. Blink timing follows `guicursor`.

`ImageModel` owns PNG resources and projected placements received through image RPC requests. `ImageItem` manages
independent per-image texture items stacked within the grid by `zindex`. Image-only changes do not repaint
the text grid.

The session cache uses dot's Qt application-data location; caches from other application identities are not imported.

### Input path (keyboard → nvim)

```
Qt key event on GridItem
    ▼
InputHandler::keyToNvim   QKeyEvent → well-bracketed nvim keycode string
    ▼
NvimConnector::input()    forwards the keycode to nvim
    ▼
MsgpackRpc                writes it over msgpack-rpc
    ▼
nvim --embed
```

`GridItem` owns the Qt input event and calls `InputHandler` — QML never invokes `InputHandler`
directly.
