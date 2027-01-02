# Configuration

Neovim exposes `g:dot` when running in this GUI.
Dot-specific settings use the `g:dot_*` and `--dot-*` application prefixes.
Globals are read atomically on attach and restart; missing values return to defaults without overriding CLI values.

## Rounded highlights

Set `g:dot_rounded_highlights` to select rounded highlight groups:

```lua
vim.g.dot_rounded_highlights = { "FloatBorder", "NormalFloat" }
```

## Colors

Desktop colors come from Neovim. The default [`Dot*` highlights](design/implementation.md#dot-owned-chrome-roles)
link to standard highlight groups after startup; muted text and selection prefer the matching MiniStatusline groups when
available. Override or relink any public `Dot*` group in your Neovim configuration or colorscheme:

```lua
vim.api.nvim_set_hl(0, "DotAccent", { link = "Function" })
```

## Cursor

Neovim's `guicursor` controls cursor shape, bar/underline percentage, and blink timing, including live changes.
The cursor uses the shared [design corners](design/DESIGN.md#4-metrics), clamped to its actual shape.
Its colors follow the [color-binding contract](design/implementation.md#color-bindings).
