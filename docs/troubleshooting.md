# Troubleshooting

## DjVu files don't open

Lektra loads `libdjvulibre.so.21` when it runs. Install `libdjvulibre21` on
Debian and Ubuntu, or `djvulibre` on Arch and Fedora, and start Lektra again.

## SVGs look blurry or wrong

Lektra prefers `librsvg` and `libcairo` for SVGs. If either is missing it uses
Qt's own SVG renderer, which supports less of the format. Install `librsvg2`
(`.so.2`) for full quality.

## No EXIF metadata in the file properties of images

Install `libexif` (`.so.12`) and start Lektra again.

## LaTeX and SyncTeX

Lektra reloads a PDF when it changes and keeps your page and zoom
(`behavior.auto_reload`, on by default). `:file_reload` reloads it by hand.

If the PDF was compiled with SyncTeX (`-synctex=1` for `pdflatex`, `xelatex` and
`lualatex`, or the same option of `latexmk`), you can also jump both ways:

- **From the editor to the PDF:** let the editor run
  `lektra --synctex-forward=file.pdf#file.tex:line:column`. The
  [homepage](https://dheerajshenoy.github.io/lektra/) has snippets for Neovim,
  VS Code, Emacs and TeXstudio.
- **From the PDF to the editor:** `Shift`+click the text. Lektra runs the command
  set in [`synctex.editor_command`](reference/toml_configuration.md) and
  replaces `%f` in it with the source file and `%l` with the line, e.g.
  `code --goto %f:%l`.

## Where Lektra keeps its files

On Linux and macOS:

| Path | What is in it |
| --- | --- |
| `~/.config/lektra/` | `config.toml`, `init.lua` |
| `~/.local/share/lektra/` | recent files, bookmarks |
| `~/.local/share/lektra/sessions/` | sessions (JSON) |
| `~/.local/share/lektra/crashes/` | crash logs (`crash_latest.log`) |
| `~/.local/share/lektra/llm_chats/` | saved chats of the AI assistant (JSON) |
| `~/.local/share/lektra/app_state.json` | when Lektra was first used, how often it was started, and which banners were shown |
| `~/.cache/lektra/microtex/` | fonts for the maths in replies of the assistant (safe to delete) |

On Windows (`%APPDATA%` is usually `C:\Users\<user>\AppData\Roaming`):

| Path | What is in it |
| --- | --- |
| `%APPDATA%\lektra\` | `config.toml`, `init.lua`, recent files, bookmarks |
| `%APPDATA%\lektra\sessions\` | sessions (JSON) |
| `%TEMP%\lektra_crash.log` | the latest crash log |

## Lektra crashed

A dialog shows the log, with a button that starts a report on GitHub. You can
also copy the log from there, or find it later in the folder above.

Debug and `RelWithDebInfo` builds have function names and line numbers in the
log. Release builds only have addresses; `addr2line -e /usr/bin/lektra` resolves
them if the program was not stripped.
