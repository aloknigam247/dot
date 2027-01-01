# dot

dot is a Neovim GUI client for Windows with built-in Copilot chat. Edit in Neovim with a chat pane beside it.
The editor and its AI harness share the dot name.

dot follows your Neovim setup: its colors come from your highlight groups, `g:dot_*` globals configure it, and plugins
can place PNG images in the editor. An [Android companion](android/README.md) mirrors Copilot chat sessions on a phone.

## Start

Install [Neovim nightly on PATH](SETUP.md#neovim-nightly-on-path), then download the Windows x64 ZIP from
[GitHub Releases](https://github.com/aloknigam247/dot/releases). Extract the entire archive and run:

```ps1
.\bin\dot.exe
```

If Neovim cannot start, dot keeps its main window open and shows the attempted executable and native launch error.

Keep `bin\dot_copilot_bridge.exe`, the runtime directories, and the `third_party` notices with `dot.exe`.
The bridge's dependency notices are in `third_party\rust`.

Chat uses the GitHub Copilot CLI already installed on your `PATH`; dot never downloads or bundles a CLI.
Open the chat pane with the chat toggle above the editor, type a prompt, and press Enter.
Chat works in the folder dot started in, not Neovim's current directory. To chat about a project, start dot from that
project's folder by the full path to `dot.exe`; see [workspace](docs/chat/usage.md#workspace).

## More

- [Chat usage](docs/chat/usage.md): sending prompts, drafts, and failures.
- [Configuration](docs/configuration.md): settings, colors, and the cursor.
- [Images](docs/images.md): showing PNG images with `vim.ui.img`.
- [Android companion](android/README.md): setup and use on a phone.
- [Build from source](SETUP.md): prerequisites, build, and tests.
- To change dot, start with [AGENTS.md](AGENTS.md).
