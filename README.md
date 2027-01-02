# dot

dot runs Neovim in its own Windows window with Copilot chat beside it. Keep your Neovim setup and ask Copilot about
your project without leaving the editor.

## Features

- **Your Neovim, in its own window:** dot runs your Neovim, so your plugins, settings and colorscheme load as usual.
- **Copilot chat beside the editor:** send prompts to the GitHub Copilot CLI from a pane next to your code.
- **Images between your text:** plugins can show PNG images in the editor with `vim.ui.img`.
- **A command panel for `:` commands:** Neovim's command line opens in its own panel over the editor.
- **Colors from your colorscheme:** the window frame and chat follow your Neovim highlight groups.
- **Follow chats on your phone:** the Android companion shows and continues Copilot chats through cptower.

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

## Usage

### Open a file or folder

Pass it to `dot.exe` as you would to `nvim`. Use `-` to open text piped from another command. In these examples the
ZIP was extracted to `C:\tools\dot`:

```ps1
C:\tools\dot\bin\dot.exe notes.md
git diff | C:\tools\dot\bin\dot.exe -
```

### Ask Copilot about your project

Start dot from your project's folder, because chat works in the folder dot started in. Click the chat button at the
top right, type a prompt, and press Enter. See [chat usage](docs/chat/usage.md) for drafts and failures.

### Resize or hide the chat

Drag the divider between the editor and chat. Click the chat button again to hide the chat; your draft stays.

### Run a command

Type `:` as usual. The command line opens in the command panel, and Neovim handles the editing.

### Change the font or corners

Set `guifont`, for example `:set guifont=Cascadia_Code:h12`. To draw chosen highlight groups with rounded corners, see
[rounded highlights](docs/configuration.md#rounded-highlights).

### Show an image from a plugin

Call `vim.ui.img.set` with PNG bytes and a screen position. See [images](docs/images.md).

### Go full screen

Press F11. Press it again to return.

### Follow a chat on your phone

Install the Android companion and connect it to your cptower endpoint. See the [Android companion](android/README.md).

## More

- [Chat usage](docs/chat/usage.md): sending prompts, drafts, and failures.
- [Configuration](docs/configuration.md): settings, colors, and the cursor.
- [Images](docs/images.md): showing PNG images with `vim.ui.img`.
- [Android companion](android/README.md): setup and use on a phone.
- [Build from source](SETUP.md): prerequisites, build, and tests.
- To change dot, start with [AGENTS.md](AGENTS.md).
