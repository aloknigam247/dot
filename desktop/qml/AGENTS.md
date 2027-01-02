# Desktop QML

## Purpose

The desktop app fits chat alongside the Neovim grid. During resizing the draft must survive and keys must
reach the focused pane, which can be the grid even while chat is visible.

## Decisions

- Transcript rows are raw until an issue implements the [approved presentation](../../docs/design/implementation.md).
  Don't format them as a side effect of other work.
- Keep the user's preferred chat width in view state, not saved window settings. A temporary squeeze isn't a
  request to change it. Use the same cell fit for a window resize and a size requested by Neovim.
- The command panel is part of every attach, including a restart, independently of completion popups.
  Don't add a setting for it, even one that is on by default.
- Neovim edits the command, not a second QML editor.

## Where to look

### Entry points

- [ChatPanel.qml](ChatPanel.qml): dot-native transcript UI; creates `ChatBackend` and exposes its transcript model and
  the input surface.
- [DesktopMetrics.qml](DesktopMetrics.qml): geometry derived from grid metrics.
- [Main.qml](Main.qml): window readiness, startup-error presentation, title/chrome wiring, and chat visibility.
- [Shell.qml](Shell.qml): long-lived `baseGrid`, `ImageItem`, `CursorItem`, and `focusGrid()`.

QML registration lives in [CMakeLists.txt](../CMakeLists.txt).
Use the [design index](../../docs/AGENTS.md) for geometry and color bindings instead of copying tokens into this guide.

## Rules for changes

Build through the [desktop guide](../AGENTS.md#build-and-deployment); select validation from the
[test guide](../tests/AGENTS.md#required-evidence).

### Binding and focus contract

- **Context:** [main.cpp](../src/main.cpp) supplies the application-owned context objects. Do not shadow a registered
  `QML_ELEMENT` with `setContextProperty`; expose bindable C++ state through `Q_PROPERTY` with NOTIFY.
- **Cursor:** keep the cursor overlay unfocused and above the grid. Bind its font and cell metrics to `baseGrid`;
  do not duplicate metric calculations.
- **Focus:** editor focus belongs to the long-lived `baseGrid`, never a Repeater delegate. Return focus through
  `Shell.focusGrid()` when chat closes. `Component.onCompleted` cannot restore focus after an item is destroyed.
- **Notifications:** use `Connections` and property bindings for updates, not imperative polling of the connector.
- **Reactive delegates:** when a per-ID model needs field updates, expose a stable QObject proxy with NOTIFY properties.
  Never refresh a Repeater with `model = null; model = list`; preserve identity, focus, caches, and blink phase.
- **Readiness:** preserve `Main.qml`'s palette-validity and startup-error gates when changing visibility or layout.
