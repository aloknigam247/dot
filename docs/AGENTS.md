# Documentation

## Index

- [Chat architecture](chat/architecture.md): chat components, request correlation, and connection lifecycle.
- [Chat usage](chat/usage.md): sending prompts, transcript rows, draft behavior, and failures.
- [Configuration](configuration.md): `g:dot_*` settings, colors, and cursor.
- [Copilot CLI bridge](chat/bridge.md): bridge discovery, limits, and protocol records.
- [Design language](design/DESIGN.md): shared Surfaces rules, metrics, profiles, palette, and change control.
- [Desktop architecture](design/architecture.md): redraw and input paths, layout geometry, colors, images, and session
  cache.
- [Images](images.md): placing PNG images with `vim.ui.img`.
- [Implementation target](design/implementation.md): approved dot composition and native color bindings.
- [Reference images](design/images): visual specifications linked from the design documents.

## Editing

Keep shared rules in `DESIGN.md` and product-specific mappings in `implementation.md`; link rather than duplicate.
Reference images describe the approved target, not proof that the native applications implement it.
The design is not a claim of native implementation parity.
Verify implementation claims against the [Android](../android/AGENTS.md) or [desktop](../desktop/AGENTS.md) entrypoints.
Follow the design language's change-control policy before changing its rules or profiles.

Build prerequisites belong in [SETUP.md](../SETUP.md); repository layout belongs in the root
[Layout](../AGENTS.md#layout) table.
