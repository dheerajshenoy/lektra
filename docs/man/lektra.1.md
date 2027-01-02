% LEKTRA(1) lektra 0.8.1 | User Manual
% Dheeraj Vittal Shenoy
% October 2026

# NAME

**lektra** — a high-performance, keyboard-driven document and image viewer that prioritizes screen space and control.

# SYNOPSIS

```
lektra [OPTIONS] [FILE_PATH(s)...]
```

# DESCRIPTION

**lektra** is a fast, keyboard-driven document and image viewer. By default, it detaches from
the terminal immediately after, so your shell prompt returns right away.
Use `--foreground` to suppress this and keep lektra attached to the terminal
— useful for debugging or capturing log output.

Supported file formats:

Documents
: PDF (and Adobe Illustrator `.ai`), XPS and OpenXPS, EPUB, FictionBook 2
  (`.fb2`, `.fbz`), MOBI, DjVu (only if compiled with djvu support), and the
  comic book archives CBZ, CBR, CB7 and CBT (CBR and CB7 need libarchive).
  HTML, Markdown, plain text (`.txt`, `.log`), and Microsoft Office
  DOCX, XLSX and PPTX files are laid out like an e-book.

Images
: JPEG, PNG, APNG, BMP, GIF, WebP, TIFF, ICO, TGA, SVG, PPM, PGM, PBM, PAM,
  PSD (Photoshop, the flattened image) and JPEG 2000 (`.jp2`, `.j2k`, `.jpx`).
  JPEG XL (`.jxl`) needs libjxl. Which of the formats Qt reads (all but PAM,
  PSD and JPEG 2000, which MuPDF reads) depends on the installed Qt image
  plugins.

Multiple files may be opened at once, optionally arranged in a split-view
layout.

A file path of `-` reads a document from standard input, for example
`curl -s URL | lektra -`. lektra reads all of the input before detaching and
saves it to a temporary file, which is deleted when lektra quits. Such documents
are not added to recent files or sessions; use "Save As" to keep one. The type
is detected from the content, so Markdown is shown as plain text.

Command line options are described below:

`-h`, `--help`
: Print a short usage summary and exit.

`-v`, `--version`
: Print the version string and exit.

`FILE_PATH(s)`
: One or more documents to open on startup.

`--list-commands`
: Print a list of all available commands and exit.

`-p PAGE_NUMBER`, `--page PAGE_NUMBER`
: Jump to the given page number immediately after opening the file.
  Defaults to `-1` (no override; reopen at last remembered position).

`--layout LAYOUT`
: Set the initial view layout. Valid values:

| Value        | Description                        |
|--------------|------------------------------------|
| `single`     | One document pane                  |
| `vertical`   | Two panes side-by-side (default)   |
| `horizontal` | Two panes stacked top-to-bottom    |
| `book`       | Two-page book spread               |
| `grid`       | Pages arranged in a grid           |

`--vsplit`
: Open the supplied file(s) in a **vertical** split view, side by side.

`--hsplit`
: Open the supplied file(s) in a **horizontal** split view, one above the
  other.

`--sync-views`
: Sync zoom and scroll of all views of the tab once the files are open.
  Meant for `--vsplit` or `--hsplit` with the same file twice.

`-s SESSION_NAME`, `--session SESSION_NAME`
: Load a named session on startup.
  See **lektra-config(5)** for how sessions are stored.

`-c CONFIG_PATH`, `--config CONFIG_PATH`
: Path to an alternative `config.toml` or `init.lua` file, selected by
  extension. Only that file is loaded: a `.toml` path loads just that
  configuration (compiled-in defaults otherwise, no `init.lua`), a `.lua`
  path loads just that script (no `config.toml`).
  See **lektra-config(5)** for the full configuration reference.

`--no-config`
: Start with the default configuration, loading neither `config.toml` nor
  `init.lua`. Cannot be combined with `-c`.

`--about`
: Show the *About Lektra* dialog and exit.

`--tutorial`
: Open with the built-in starter guide loaded. `F1` (the `show_tutorial_file`
  command) opens it in a running **lektra**.

`-n`, `--new-window`
: Open the file(s) in a separate window, even if single-instance mode is on.

`--single-instance`
: Force single-instance mode for this invocation: if lektra is already
  running, the files are opened in that instance.

`--socket SOCKET_PATH`
: Listen on the given socket path instead of the default IPC socket.

`--foreground`
: Do **not** detach from the terminal. The process stays in the foreground,
  which is useful for capturing stdout/stderr or running under a debugger.

`--synctex-forward {pdf-file}#{src-file}:{line}:{col}`
: Perform a SyncTeX forward search, jumping to the location in the PDF that
  corresponds to the given source position. A `~` at the start of a path stands
  for the home folder. If the search fails, the message bar says why.

    **Only available when lektra is compiled with synctex support.**

`--command`
: Specify one or more valid lektra commands (see `--list-commands`) chained together by ; (semicolon). The commands are executed left to right.

## STARTUP BEHAVIOUR

On launch, lektra performs a **double-fork** so that the grandchild process is
fully detached from the calling TTY and the parent shell returns immediately.
The re-executed grandchild always receives the implicit `--foreground` flag, so
the detach logic runs exactly once.

Pass `--foreground` explicitly to skip the fork entirely — useful when running
lektra from a compositor script, systemd user unit, or test harness.

## TEXT WEIGHT

Thin text, especially serif fonts in inverted mode, can be hard to read when
zoomed out. The `behavior.text_weight` options thicken page text while
rendering:

`enabled`
: Turn the effect on (default `false`). Toggle at runtime with the
  `text_weight` command.

`strength`
: Extra stroke width in screen pixels (default `0.3`). It looks the same at any
  zoom level.

`only_inverted`
: Only thicken text while colours are inverted (default `false`).

## IMAGE SIZE LIMIT

The `behavior.max_image_size_mb` option sets the maximum size, in megabytes, of
an image that lektra will load. Larger images are not loaded, which avoids
running out of memory. The default is `4096` (4 GB); `0` means no limit.

## TRANSPARENT IMAGES

With `rendering.checkerboard` enabled (default `true`), a checkerboard is drawn
behind the transparent parts of an image file. It is dark while colors are
inverted. Copies, exports and prints do not have it. Disable the option to see
the background of the window instead.

## ADAPTIVE ANTIALIASING

Very large or complex pages can be slow to redraw while zooming or scrolling.
With `rendering.antialiasing.adaptive` enabled (default `false`), a page whose
last render took longer than `rendering.antialiasing.adaptive_threshold_ms`
(default `200`) is drawn without antialiasing while the view is changing, and
redrawn at the normal `rendering.antialiasing.bits` quality once it settles.
Pages that render quickly are not affected.

## PIXEL RATIO AND MEMORY

`rendering.dpr` sets the device pixel ratio pages are rendered at: a number for
every screen, or a table keyed by screen name. The default, `0`, uses the ratio
each screen reports, which keeps text sharp on HiDPI screens.

`behavior.mupdf_store_size` is the size, in megabytes, of MuPDF's cache of
decoded images, fonts and glyphs (default `256`). Lower it to save memory. Each
open document has its own cache; that of a tab that has been hidden for 30
seconds is reduced to about an eighth of this size.

Each document also keeps recently used pages in memory. `behavior.cache_pages`
is the number of pages kept ready for drawing (default `5`),
`behavior.text_cache_size` the number of pages whose text is kept for search
and text selection (default `512`), and `behavior.stext_page_cache_size` the
number of structured text pages kept for text selection and the caret (default
`10`). At least one page is kept in each. Lowering a value while a document is
open frees the pages that no longer fit.

## TAB SLEEP

`tabs.sleep_after` is the number of seconds after which a tab that is not shown
frees its page pictures and caches (default `0`, never). The document stays
open, with its position, search results, selection and unsaved changes, and the
pages are drawn again when the tab is shown. This saves the most memory with
scanned documents. Images and animations do not sleep, and a tab that is still
searching or exporting sleeps later.

## LINK HOVER PREVIEW

With `links.hover_preview.enabled` (default `true`), hovering over an internal
link shows a small preview of its target after `links.hover_preview.delay`
milliseconds (default `350`), instead of the plain tooltip.

## URL DETECTION

With `links.detect_urls` enabled (default `true`), plain-text URLs that are not
already PDF links become clickable, including URLs that wrap across lines. The
default `links.url_regex` also detects DOIs, with or without a `doi:` prefix,
and links them to `https://doi.org/`. Set `links.url_regex` to change what is
detected.

## FILE PICKER

The file picker (`file_picker`) starts in the folder of the current document, or
in the home folder without one. It lists folders and the files whose extension
Lektra supports. `Ctrl+H` in the picker shows and hides the other files. Set
`file_picker.show_unsupported` to `true` (default `false`) to list them from the
start.

## INCREMENTAL SEARCH

With `search.incremental` enabled (default `false`), the document is searched
while you type in the search bar, and the view moves to the first match after
where you were. `Enter` keeps the match that is shown. `Esc` goes back to where
you were and to the search before, if there was one.

## SCROLLING

With `behavior.smooth_scroll` enabled (default `false`), the view glides to the
new position when you scroll with the mouse wheel, the scroll keys or the half
page commands, instead of jumping there.

On a touchscreen, drag a finger to scroll and flick to keep the page moving
(`behavior.kinetic_scroll`, default `true`). This works in the modes for reading
and selecting text; in the others, such as region selection and drawing
annotations, a finger works like the mouse. Disable the option to select text
with a finger.

## COUNTS

A number typed before a key is a count for its command: `5j` scrolls down five
times, `10J` goes ten pages forward, and `42G`, `42gg` or `42` and `Ctrl+G` go to
page 42. It is shown in the message bar while you type it. `Esc`, a click or a
key without a command cancels it.

Scrolling, turning pages, caret motions, search results, zooming, location
history, undo and redo, and switching or moving tabs repeat; `tab_goto` goes to
the tab with that number. `run_last_command` (`.`) repeats the last command with
its count, or with a new one. Other commands ignore the count.

A digit that is bound to a command in `[keybindings]` runs that command and
cannot start a count, but can follow another digit. By default only `0`
(`zoom_reset`) is bound. The selection and annotation modes are on `Ctrl+1` to
`Ctrl+7`.

## LOCATION HISTORY

The `behavior.page_history` option sets how many positions each view keeps for
going back and forward with `location_prev` and `location_next` (default `25`).
A jump, such as following a link, can take two: where it started and where it
went.

## MESSAGE BAR

Short notices, such as a search without matches or a page number that is out of
range, are shown for a few seconds in a small popup over the document. Its close
button or `Esc` closes the message, and so does the `message_dismiss` command,
which can be bound to another key. When several messages arrive at once, each is shown for a shorter
time and the oldest waiting ones are dropped; the `messages` command lists all
of them.

The `message_bar.style` option is `floating` (default) for the popup, or `bar`
for a line above the status bar. `message_bar.position` is the corner of the
popup: `top_left`, `top_right`, `bottom_left` (default) or `bottom_right`.

## LLM REQUEST TIMEOUT

The `llm_view.timeout` option sets how many seconds the LLM panel waits for the
server without receiving any data before it gives up (default `300`). When
replies are not streamed, nothing arrives until the whole reply is written, so
raise it for a slow local model. `0` waits forever.

## FILES

`$XDG_CONFIG_HOME/lektra/config.toml`
: Default user configuration file. See **lektra-config(5)**.

`$XDG_CONFIG_HOME/lektra/init.lua`
: Optional Lua script, run at startup for scripting and options.

`$XDG_DATA_HOME/lektra/sessions/`
: Directory where named sessions are persisted.

`$XDG_DATA_HOME/lektra/bookmarks.json`
: Saved bookmarks.

`share/lektra/lua/`, `share/lektra/lektra-config.schema.json`
: Installed Lua type stubs and the JSON Schema for `config.toml`, for
  completion in editors and language servers.

## EXAMPLES

Open a single file:

```
lektra document.pdf
```

Open at page 42:

```
lektra -p 42 document.pdf
```

Open two files side-by-side:

```
lektra --vsplit file1.pdf file2.pdf
```

Open with a custom config and a specific layout:

```
lektra --config ~/dotfiles/lektra.toml --layout book thesis.pdf
```

Run in the foreground (e.g. to see log output):

```
lektra --foreground document.pdf
```

Load a saved session:

```
lektra --session research
```

Open a file in a new window, even if lektra is already running:

```
lektra --new-window document.pdf
```

Open files in a grid layout:

```
lektra --layout grid page1.png page2.png page3.png page4.png
```

Use a Lua script as the only configuration:

```
lektra --config ~/dotfiles/init.lua document.pdf
```

Jump to a position in a PDF from a LaTeX source (SyncTeX):

```
lektra --synctex-forward "paper.pdf#paper.tex:120:1"
```

Run commands after opening a file

```
lektra --command "fullscreen; search hello; page_goto 4" document.pdf
```

## SEE ALSO

Configuration options and the Lua API are documented at <https://dheerajshenoy.github.io/lektra/configuration>

## BUGS

Please report bugs at: <https://github.com/dheerajshenoy/lektra/issues> or <https://codeberg.org/lektra/lektra/issues>.

## AUTHOR

Dheeraj Vittal Shenoy <dheerajshenoy22@gmail.com>
