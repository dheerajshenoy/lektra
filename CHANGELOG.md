# LEKTRA CHANGELOG

# 0.9.0 (02-01-2027)

### Breaking Changes

- Lua: `view:open(file)` now opens the file in that view, in place of its document (asking about unsaved changes first), as documented; before, it opened a new tab. Use `lektra.cmd.execute("file_open_tab", { file })` for a new tab
- Lua: the callback of `view:region_select()` now gets the page and the rectangle in page points, `{ page, x, y, w, h }`, or nil if the selection is not on a page; before, it got a rectangle in the internal coordinates of the canvas. The region can be given to `view:render_region()` and `view:add_highlight()` as it is
- A vertical split is now always side by side and a horizontal one always one above the other, as with `split_vertical` and `split_horizontal`. These did the opposite: `file_open_vsplit` and `file_open_hsplit`, `--vsplit` and `--hsplit`, File > Open File In VSplit/HSplit, "Open in Split" on links, `tabs_merge_vertical` and `tabs_merge_horizontal`, and `portal.split`. Portals therefore open beside the document by default, and `"smart"` picks the right direction
- The startup page is gone, with its `show_startup_widget` command and the `window.startup_tab` option; remove that line from your `config.toml`. It only listed the recent files, which are in `files_recent` (`Alt+Shift+O`) and File > Recent Files. Closing the last tab now leaves an empty window
- The selection and annotation modes are now on `Ctrl+1` to `Ctrl+7` instead of `1` to `7`, because digits now start a count (see below). To get an old key back, bind it under `[keybindings]`, e.g. `annot_highlight_mode = "2"`; a digit you bind yourself works as before, but cannot start a count

### New Features

- Type a number before a key to repeat its command: `5j` scrolls five times, `10J` goes ten pages forward, `42G` goes to page 42. `.` repeats the last command with its count, and `Esc` cancels a count. Commands for which repeating makes no sense ignore it
- Lua: the callback of `lektra.cmd.register` gets the count as its second argument (`nil` if there is none)
- Smooth scrolling with the mouse wheel, the scroll keys and the half page commands: `behavior.smooth_scroll` (off by default)
- EPUB: the first page is shown right away, before the pages of the whole book are counted. Until then the page total is not final, and jumps and searches wait for it
- `file_reload` is now on `R` by default
- Add `center_view` (default `z,z`): centers the current page in the window or, in caret mode, scrolls the caret's line to the middle like `zz` in vim
- Touchscreens: drag a finger to scroll, and flick to keep the page moving. Set `behavior.kinetic_scroll = false` to select text with a finger as before
- Lua: `view:open()` now takes the options `fit` and `zoom`, e.g. `view:open(file, { fit = "width" })`; they were ignored before
- `lektra -` opens a document piped to stdin, e.g. `curl -s URL | lektra -`
- Exporting pages no longer freezes the window; a longer export shows its progress and can be cancelled. The `export_pages` command now returns before the files are written
- Lua: `view:export_pages()` takes a callback to write the files in the background
- Add `lektra.quit()` to the Lua API
- Lua: add `lektra.fs` to look at files and folders (`list_dir`, `exists`, `is_dir`, `stat`) and to work with paths (`join`, `dirname`, `basename`, `ext`). `list_dir` takes a callback to read a slow folder in the background
- Add optional text thickening (`behavior.text_weight`, toggle with `:text_weight`) to keep thin text readable when zoomed out or inverted
- Add a Window menu (splits and tabs) and many more actions to the menubar: search, copy, rotate/flip, zoom reset, reload, bookmarks, presentation mode and more
- Add `behavior.max_image_size_mb` to limit the size of images that get loaded (default 4096 MB, 0 for no limit)
- `rendering.dpr` now defaults to the screen's own pixel ratio (`0`), so pages are sharp on HiDPI screens without setting it by hand
- `behavior.page_history` now defaults to 25 positions (was 5), so you can go back further after following references
- `behavior.mupdf_store_size` now defaults to 256 MB (was 64 MB) so image-heavy pages re-render faster
- The link hover preview (`links.hover_preview.enabled`) is now on by default
- DOIs (such as `10.1000/xyz` or `doi:10.1000/xyz`) are now detected as links to doi.org when `links.detect_urls` is on; URL detection is now on by default (`links.detect_urls = false` turns it off)
- Add `rendering.antialiasing.adaptive` to draw slow pages without antialiasing while zooming or scrolling and sharpen them once the view settles (off by default)
- DjVu: text can now be searched, selected and copied, also with the keyboard (caret mode), if the file has a text layer
- LLM panel: a request now fails after 5 minutes without any data from the server instead of waiting forever; change it with `llm_view.timeout` (seconds, 0 for no limit)
- Very large images now stay sharp at any zoom and no longer lag or run out of memory: only the visible part is rendered
- Large and high-DPI pages render faster by drawing horizontal bands in parallel across CPU cores
- Images with transparent parts are shown on a checkerboard; `rendering.checkerboard = false` turns it off
- SVGs stay sharp when zooming in and when printed: they are drawn again for each zoom, in the background
- List the files attached to a PDF and save one or all of them: `picker_attachments`, or File > Attachments
- List the open tabs and switch to one of them: `picker_tabs` (default `Shift+T`), or Window > Tabs > List Tabs
- Tabs with unsaved changes are marked with a circle, also if only one of the splits has them
- Hovering over a tab shows the path and size of its file, or of each file if it is split
- Tabs in the background use less memory: 30 seconds after a tab is hidden, most of its decoded images are freed (see `behavior.mupdf_store_size`)
- Tabs in the background can free their memory after a while: set `tabs.sleep_after` (seconds, 0 for never, the default). The document stays open and the pages are drawn again when you come back
- Screen readers now read out the buttons that only show an icon or a symbol: the search bar, closing a tab or notice, the colors, the mode in the status bar and the LLM panel
- Notices such as "No matches found", "Page 99 is out of range" or "This document has no outline" are shown in the message bar instead of a dialog that has to be closed
- Add `search.incremental` to search while typing in the search bar: `Enter` keeps the match that is shown, `Esc` goes back to where you were (off by default)
- The file picker starts in the folder of the current document instead of the home folder, and hides files that Lektra does not support; `Ctrl+H` shows them, and so does `file_picker.show_unsupported = true` from the start
- `F1` opens the tutorial, which is now a short starter guide: how to get around, the everyday features, first steps with the configuration, and all important keys on one page. If it is open already, `F1` and `show_tutorial_file` go to it
- Messages are now shown in a small popup with a close button at the bottom left of the document, which no longer moves when one appears. `message_bar.position` puts it in another corner, and `message_bar.style = "bar"` brings back the line above the status bar
- Commands that wait for you now say what to do in the message bar until you have done it: selecting a region (`narrow_to_region`, `zoom_to_selection`, attaching a region to the chat, `view:region_select()`), picking a color, link hints, and `f`/`F` in caret mode. The drawing and markup modes show a short hint when they start, and the mouse pointer is a crosshair where something is drawn or selected, and a text cursor where text is marked
- Drawing a rectangle, ellipse, polygon, inline note or redaction now shows the shape itself in its color and line width while you draw it, instead of a selection rectangle. A polygon also has a line from its last corner to the mouse pointer. `Esc` cancels the shape
- `Esc` cancels a region selection that a command asked for, and the mode from before comes back after it
- `Esc` closes the message in the message bar; the new `message_dismiss` command does the same and can be bound to another key
- A new message no longer waits until all earlier ones have had their full time: they are cut short, and the oldest are dropped when several queue up. All of them can still be read in the Messages tab (`messages`), which now also lists messages it left out before
- "Save As" suggests the path of the current file and goes on with the new one: later saves go there, and the original stays as it was last saved
- `file_save_as` takes a path, e.g. `file_save_as ~/copy.pdf`; it asks before replacing another file
- Lua: add `view:save_as(path)`
- Lua: add `lektra.json` with `encode` and `decode`
- Lua: add the events `OnRotationChanged`, `OnLayoutChanged` and `OnFitChanged`
- Lua: add the event `OnTextYank` for when text of the document is copied, with the text and where it is on the page
- Lua: `lektra.keymap.set(keys, fn, { desc = ... })` binds keys to a function, without registering a command first
- Lua: add `view:render_region(pageno, rect, opts, callback)`: a part of a page (or all of it) as PNG or JPEG, as bytes or a temporary file. Takes `dpi`, `format`, `quality` and `file`, and draws in the background if it gets a callback
- Lua: add `lektra.clipboard.has_image()` and `lektra.clipboard.get_image()`, which gives the image on the clipboard as PNG bytes
- Lua: add `view:find_text(query, opts, callback)`: the matches of a text with their page, position and line, without the search bar. Takes `regex`, `case_sensitive`, `whole_word`, `pages` and `limit`, and searches in the background if it gets a callback
- Lua: add `view:is_animated()`, `view:is_reflowable()` and `view:is_encrypted()`, and document `view:is_image()`
- More in the right click menu of a tab: copy its path, open its folder, reload it, duplicate it, and close the other tabs or those to the right

### Bug Fixes

- EPUB: links inside the book now go to the right page; most of them went to a page near the start
- EPUB, FB2 and other text documents: long ones open several times faster, because fonts that are not installed are looked up only once
- `search`, `search_regex`, `search_below` and `search_above` now search for the full multi-word query, and CLI/IPC `--command` strings support quoting and escaping for arguments with spaces or `;`
- Toggling None mode no longer turns on visual line mode
- `behavior.open_last_visited` now opens the last visited file and restores its page when launching Lektra without file or session arguments
- Zooming a document rotated 90° or 270° no longer flickers or shifts the page
- Selecting text: the last lines of a page or paragraph are no longer left out when the selection goes on to the next page, or ends beside or below a short line. The same goes for highlighting, underlining and commenting a selection
- Copying a selection always copies the text that is shown as selected; in pages with columns it could be different text
- The number of splits is shown on the tab that has them; with the tabs at the top or bottom it was always on the first tab
- Caret mode: `caret_doc_start`, `caret_doc_end` and `caret_locate` no longer scroll to the wrong place, such as the last page, when the caret's page is not drawn yet
- Caret mode: selecting text from the edge of a page works with trimmed margins (`trim_margins`); nothing was selected before
- Adding a split no longer flickers: the document already shown fits its new size right away, and the jump marker no longer appears in the new split. The loading spinner only shows when a file takes a moment to open
- Visual line mode: clicking a line in a page with several columns now selects that line, not the one at the same height in the first column
- "Save As" into the file that is open no longer risks damaging it, and one that fails leaves an existing file as it was
- Reloading a document with unsaved changes no longer leaves it marked as modified: the changes are gone
- The tab shows the new file name after saving to a new file (`behavior.save_mode`)
- Starting a search while another one is running no longer mixes in matches of the old one
- Fix a crash when opening a file in a split while the messages or a tab that is not loaded yet is shown; the file now opens in a new tab
- Opening files in a running instance: `--page` now also works with several files, `--command` waits until the file has loaded, and the first of several files is shown, as when starting Lektra
- `file_open_window` opens every chosen file, as tabs of one new window, instead of only the first, and its dialog offers all supported formats instead of only PDF. It also takes several paths
- An unknown command given with `--command` is now also reported in the message bar, and no longer ignored by a running instance
- The document properties, the "Save as" dialog and parts of the pickers can now be translated
- Reloading a document, finding out the type of a file that is opened, generating an outline and listing folders in the file picker no longer freeze the window, e.g. with large files or slow network folders. The old document stays usable until the reloaded one is ready
- An edit made while a document is reloaded after saving it is kept. While a file changed by another program is reloaded, saving is refused so that it cannot overwrite the change
- Opening a file while another one is still loading in the same view no longer ends up showing the other one
- Changing the font or line spacing of an open EPUB or other reflowable document (`reflow`) now takes effect; before, it only did when the document was opened again
- A SyncTeX forward search now focuses the split it moves, and uses the current split if it shows the PDF
- A message is shown if the editor for a SyncTeX jump cannot be started
- `--synctex-forward` only replaces a `~` at the start of a path with the home folder, so files and folders with a `~` in their name work
- A SyncTeX forward search that fails now says why in the message bar, also in an instance that is already running
- Images can be dragged out of pages that also have text again; only pressing on the text itself selects text
- "Insert Image Here..." is only in the right click menu in annotation edit mode, no longer while reading or selecting text
- Moving the window to a screen with another scale now updates all tabs, splits and thumbnail panels, not only the current view
- The status bar and search bar only show the current document: other tabs no longer change them, clicking the mode no longer changes it in every open document, and each tab and split shows its own search again when you go back to it
- Jumping to a global mark in another tab now switches to that tab (and split), and no longer renames the tab that was shown
- "Open Containing Folder" opens the folder of the document instead of the working directory
- `window.title_format` now works. With the default, the window title is `file.pdf - lektra` instead of `file.pdf`, with a `*` after the name for unsaved changes; window manager rules that match the whole title may need a change
- Search hits are searched again when a document is reloaded, without moving the page, instead of staying where they were in the old file
- `search` turns off the regex mode that `search_regex` turned on
- A search match over several lines is highlighted line by line instead of as one large box
- A region selection that a command asked for no longer stays waiting after the mode is changed, when the next selected region was used for it
- Searching a narrowed page range or section now also finds matches on pages that have not been shown yet
- Tabs that were not loaded yet (`tabs.lazy_load`) are no longer lost when a session is saved, or when tabs are moved to a new window or merged into a split; the splits of those tabs are kept too
- Cancelling "Load Session", "Goto Mark" or "Delete Mark" no longer loads the first session, or goes to or deletes the first mark, and cancelling "Set Mark" or "Set DPR" no longer shows an error
- Bookmarks are saved as soon as they change, so a crash no longer loses them
- Several open windows no longer overwrite each other's recent files, bookmarks and command usage
- The page you were on is now remembered for the last 1000 files, not only for the `behavior.num_recent_files` that are listed (0 still forgets both)
- Encrypting a document asks for the password twice, and decrypting says when the password is wrong
- `behavior.auto_reload` no longer gives up, with a message box, when a file takes longer to write or is gone for a while (e.g. a LaTeX build): it is reloaded once it is there again
- The message bar no longer has a stripe at its left edge, and its text no longer sticks to the edge
- A narrowed region or page range has a shadow around it, like a page
- Images with an embedded color profile (e.g. Display P3 or Adobe RGB photos) are now shown in the right colors
- Fix printing an image file always failing, and reloading one still showing the old picture
- Fix memory use growing by hundreds of MB, up to more than 1 GB, while scrolling through a long document without a pause, and not going down afterwards (#92)
- Fix the memory of a page drawing not being freed when the drawing was cancelled, and smaller leaks after a part of a document could not be read
- Fix misleading `UNHANDLED EXCEPTION!` messages in the log
- Searching, selecting and copying no longer find text that was removed by applying redactions (the saved file was already right)
- Searching or starting caret mode in a long scanned document no longer freezes the window while it is checked for text, and a page that cannot be read no longer makes the document count as having none
- Moving the caret past many pages without text (caret mode) no longer freezes the window while the next page with text is looked for
- Searching for an invalid regular expression now says what is wrong with it instead of showing the search as running forever
- Pages that show many parts of one huge image (e.g. a grid of panels cut from it) render several times faster, also when zooming and printing
- Searching a document again and grepping are faster: the text of its pages stays in memory (up to `behavior.text_cache_size` pages)
- Closing a tab, split or file with unsaved changes now asks to save them, however it is closed; it stays open if you cancel or the save fails (also when quitting)
- Opening another file after closing one in the same view no longer inherits its undo history and unsaved state
- Fix Lektra freezing after a page could not be read or a file could not be saved
- Fix a crash when a document is closed or reloaded while the comment or highlight picker is still loading
- Fix a possible crash when opening another file while one is still loading
- Fix a crash or freeze when a document is closed, reloaded or replaced just as a page starts rendering
- Fix a possible crash when a tab is closed while a file is still opening or its password is being checked
- Fix a use of freed memory every time a tab or split with a document is closed, which could crash
- A crash or full disk while saving no longer destroys the existing session or bookmarks file, and a failed save, export or import is now reported
- A bookmarks file that cannot be read is kept as `bookmarks.json.bak` instead of being overwritten
- Fix a crash at startup when an entry in the bookmarks file has an invalid location; such entries are skipped
- Fix a freeze when searching on a single-core machine, or in many tabs at once
- Selecting, highlighting or underlining a lot of text on a dense page no longer leaves out the end of it
- Fix links and annotations disappearing when the zoom is set to what it already is
- URLs detected in the text are looked for once per page instead of after every zoom step, and no longer show up twice or in the wrong place when zooming quickly
- Documents with pages of different sizes no longer shift while scrolling: all pages of a PDF are measured when it is opened, those of other documents in the background, and your place on the page is kept
- Fix pages covering part of the next page after rotating, and pages next to the current one staying blank after a jump until you scroll
- `trim_margins` no longer freezes the window in long documents: the margins are found in the background, starting with the page you are on, and your place on the page is kept
- Trimmed margins (`trim_margins`): links, text selection, search hits, annotations and jumps are no longer off by the size of the margin, pages are cropped correctly on HiDPI screens, and zooming in deep only renders the visible part
- PDFs that are damaged and had to be repaired when opened can now be saved
- Fix saving a PDF twice damaging the file and losing annotations when it was not reloaded in between (`behavior.auto_reload = false`, or a password-protected file)
- A crash while saving a redacted file can no longer leave you without the file, and its permissions are kept
- Fix the view drifting when going through pages with next/previous page
- Scrolling no longer renders preloaded pages again when nothing changed
- Lua: `OnTabRemoved` is now also sent when a tab is closed with the `tab_close` or `file_close` command, from the menus or from Lua
- Closing a tab with the `tab_close` or `file_close` command, from the menus or from Lua now remembers its page and adds it to the recent files, as its close button does
- Opening or closing a file no longer hangs because another recent file is on a network mount that is gone
- Animated images (GIF, WebP, APNG, JPEG XL) open faster and play without holding up the window: the frames are decoded in the background
- An animated GIF or WebP that plays a set number of times stays on its last frame when you come back to its tab
- A TIFF with several pages now shows its first page instead of its last
- An export that fails or is cancelled no longer destroys the file it was going to replace
- File properties open faster for long PDFs with signatures, which are now listed in the order of the form fields
- Opening an image no longer loads djvulibre, or reports it as missing when it is not installed
- Windows: files whose names have characters outside the system's code page (e.g. Japanese names on a Western system) can now be opened from the command line or Explorer, and Lektra starts, and reports crashes, from a folder with such a name
- Windows: `config.toml` and `init.lua` are now loaded from folders with such names too, e.g. when the user name has them
- Windows: command line arguments with quotes or a trailing backslash are no longer split up or merged
- LLM panel: scripts written by the assistant can no longer replace functions of the Lua API for your own scripts, and precompiled Lua code is refused. They can also no longer set `synctex.editor_command`, which is run as a program
- LLM panel: streamed replies now work with servers that end lines with `\r\n`, the end of a reply is no longer lost when the server leaves out the last blank line, and the server's error message is shown when a streamed request fails
- Lua: the methods of views, tabs, containers, timers and jobs are no longer reachable as `object.__index`; use `getmetatable(object).__index`
- DjVu: zooming in deep only renders the visible part, which is faster, uses far less memory and no longer leaves the page blank at very high zoom
- DjVu: rotating a page now turns it the right way; clockwise and counter-clockwise were swapped
- DjVu: any page can now be exported, at the resolution asked for, not only the current one as it is on screen
- Fix password-protected files staying blank after the password is entered, and edits to them not being saved
- Fix encrypting a document: it did nothing, without saying so, and later saves of the document failed too
- Decrypting a document now accepts passwords with any characters, no longer puts the file at risk if it is interrupted, and reports when it fails
- Fix pages of a password-protected file staying blank after opening its properties or entering a wrong password when decrypting it
- Fix edits made right after a save being lost
- Fix pages and new annotations no longer being drawn after a save with `behavior.auto_reload = false`, after a failed save and after applying redactions
- Fix the reload command doing nothing
- Fix "Save As Session" failing when an existing file is replaced. It now saves the tabs that are open instead of the last saved ones, and adds `.json` to the name when it is missing
- Fix the save session dialog opening again and again when the current session is saved under its own name
- Fix the picker history keys (`history_prev` and `history_next`) doing nothing
- Fix crashes when a document is closed or reloaded while grep or URL detection is still running, and missing results when it is reloaded during a grep or search
- Fix a crash when searching, or changing a display setting, while URL detection, grep or a text selection is reading a page
- Fix missing text and freezes when page text is copied or read from Lua while pages are being drawn
- A damaged document no longer ends the program when its password is entered, its properties or outline are shown, or a word in it is selected
- Regex search no longer misses most matches, or crashes on patterns that can match nothing such as `x*`
- Fix a crash when going to the next or previous search hit with `search.absolute_jump` on and no hits
- A damaged file that cannot be opened now shows an error instead of a blank tab
- SyncTeX: clicking in the PDF now opens the right source line at any zoom level and rotation, and opens the editor only once
- Fix a crash when clicking the mode colour in the statusbar with no document open
- The comment picker no longer keeps showing the comments of the first document it was opened on, and lists new comments without pressing Refresh
- Generating an outline no longer ends the program when a page is damaged; that page is skipped
- Fix a crash when an annotation's colour or comment is changed while a page is being drawn
- Rectangle annotations no longer have a second outline around them on screen, which made them look thicker than they are in the file
- Undoing the deletion of a rectangle, ellipse, polygon or note now restores its own colour and opacity, not the configured ones
- Fix wrong colours, and a possible crash, with annotations whose colour is stored as gray or CMYK
- Fit width, fit height and fit window no longer scroll the page; the view stays where you were
- Search no longer misses hits when `behavior.text_cache_size` is small, or when pages are drawn during the search
- `behavior.text_cache_size` is no longer ignored when a document is opened or reloaded
- Fix blank pages with `behavior.cache_pages = 0`; at least one page is now kept
- Lua: `view:extract_text()` and `view:page_text()` no longer treat `formatted` the wrong way round. Without it they now return plain text on one line, as documented; scripts that need the line breaks have to pass `true`
- "Copy Unformatted Text" now joins words split by a hyphen at the end of a line
- Fix pages staying turned or mirrored the wrong way when they are rotated or flipped while being drawn
- DjVu: fix pages staying at the wrong size, and blurry, after zooming while they are being drawn
- DjVu: inverted pages with `behavior.high_contrast` on now look the same as in other documents; the high contrast was applied before inverting instead of after
- Fix wrong characters in the document properties and signature details of PDFs that store accented text in PDF's own encoding
- Plain search now finds characters such as emoji and mathematical letters (`𝐀`); before, only regex search did
- Fix the view drifting to one side with every zoom step; the point under the cursor now stays in place
- Zooming an image with the mouse wheel or a pinch now stops at the zoom limits (1% to 10,000%), as it does for other documents
- Fix files and commands sent to a running instance sometimes getting lost, mostly with long file lists; if they cannot be sent, Lektra now prints an error and exits with status 1
- Windows: `--help`, `--version`, `--list-commands` and argument errors now print to the terminal
- Lua: `view:set_rotation()` now turns the pages at once instead of at the next redraw, and raises an error for angles that are not a multiple of 90
- Lua: `view:close()` now closes the document, asking about unsaved changes first; before, it only hid the view
- The minimap no longer holds up scrolling and zooming on slow pages, and no longer shows an outdated page after an annotation, colour or flip change or when another file is opened
- Fix stutter when scrolling to a slow page while zoomed in: the preview shown around the sharp part is now drawn in the background
- Fix the preview of a zoomed page still showing the page as it was before an annotation was added, changed or removed
- Fix blurry text appearing while scrolling quickly: pages are now rendered in full up to a much larger size, and the preview shown while a zoomed page sharpens is clearer
- URLs that wrap across lines are now detected as a single link, and URL detection no longer misplaces links after non-BMP characters
- Prevent fit mode from scrolling the page
- Fix a search in a large document moving on to the next match, or back to an earlier one, once the whole document has been searched
- Fix the page jumping by a few pixels when a search ends
- Pages with many images render faster with inverted colours or high contrast when `behavior.dont_invert_images` is on, and `behavior.text_weight` now also applies to text over images.
- Fix a build error with Qt 6.2, e.g. on Ubuntu 22.04

### Core

- Abort the first rendering of a PDF page when you scroll or zoom away from it
- Large-format PDF pages (such as big maps) now render only the visible part, so they open and zoom faster
- Zooming now cancels renders at the old zoom instead of finishing and discarding them
- Large-format PDF pages open faster: resizing or zooming while the page is being read no longer reads it again
- Zooming no longer renders a page that is not on screen, and pages are not rendered again when a resize changes nothing
- Update MuPDF to 1.28.7
- Fix bug in text selection not working above 1400% zoom with OpenGL backend

# 0.8.2

### New Features

- Windows builds can now be cross-compiled from Linux with MinGW-w64, and a Windows installer can be built with `cpack -G NSIS`.
- The macOS app now gets its icon, and a Homebrew formula can build it.

### Bug Fixes

- Fixed a build error on macOS.

# 0.8.1

### Breaking Changes

- Hover preview options moved into their own table: `links.hover_preview` is now `links.hover_preview.enabled`, and `hover_preview_delay`, `hover_preview_width` and `hover_preview_height` are now `delay`, `width` and `height` inside it (Lua: `lektra.opt.links.hover_preview.enabled`, ...). The old names are ignored.
- More options moved into sub-tables, with `enabled` for the on/off switch (the old names are ignored; in Lua it is the same path, e.g. `lektra.opt.split.focus_border.width`):
    - `split.dim_inactive`, `split.focus_border` and `split.maximize_indicator` (was `dim_inactive`, `dim_inactive_opacity`, `focus_border_color`, ...)
    - `annotations.<type>.glow` (was `hover_glow`, `glow_width`, `glow_color`) and `annotations.<type>.comment` (was `comment`, `comment_marker`, `comment_font_size`; now `tooltip`, `marker`, `font_size`)
    - `behavior.high_contrast`, `laser_pointer.trail` and `rendering.antialiasing` (was `high_contrast_black_point`, `trail_fade_ms`, `antialiasing_bits`, ...)
    - `highlight_matches` of `picker`, `outline`, `command_palette` and `highlight_search` (was `highlight_matches` and `highlight_matches_color`)
- The statusbar's `filename` module now shows only the file name, not the whole path. Set `statusbar.components.filename.full_path = true` to get the path back.
- Lua: event callbacks now receive one table, `event`, instead of separate arguments: use `event.view` (was the view argument), `event.index`, `event.name`, `event.bookmark`, `event.screen`, `event.link`, and so on.

### New Features

- `--sync-views` syncs zoom and scroll of the opened splits, e.g. `lektra --vsplit --sync-views a.pdf a.pdf`. `--command` now also runs with `--vsplit` and `--hsplit` (it was skipped before).
- `annotations.glow` (`enabled`, `color`, `width`) sets the hover glow of every annotation type at once; `annotations.<type>.glow` still overrides it for one type.
- `llm_view.max_history_messages` sends only the last N of your messages (with the replies after them) to the model; the chat itself stays complete.
- Markdown files show the images next to them (`![](pic.png)`).
- `picker.style = "emacs"` shows pickers as a full-width strip along the bottom of the window, like the Emacs minibuffer, `picker.max_lines` rows high. The default, `"floating"`, is the card in the middle. `picker.scrolloff` keeps some rows between the selection and the edge of the list.
- `links.hover_preview.page_number = false` hides the page number under the link hover preview, and its frame is tighter around the picture.
- The link hover preview now shows just the entry or paragraph the link points at (a reference, say), not the text around it; `links.hover_preview.height` is the most it shows and `links.hover_preview.context` (default 12 points) keeps a little above and below, and a short entry is centred in at least 40% of the height.
- `show_header = false` hides the column headers of pickers. Set it in `picker` for all of them, or in `outline`, `highlight_search` or `command_palette` for just that one.
- `count_format` shows how many rows match next to the picker's search box: the first `%s` is the number of matches, the second the total, so `"%s/%s"` shows `12/340`. Same places as `show_header`; empty (the default) shows nothing.
- `caret.shape` sets the caret in caret mode: a block over the character (`"block"`, the default) or a thin line before it (`"beam"`).
- `grep` command: lists the lines of the document that match a regular expression (smart-case) and jumps to the one you pick. `grep PATTERN` starts with the pattern typed.
- The default `layout.spacing` (gap between pages) is now 12 pixels instead of 10, to leave room for the page shadow.
- Pages have a soft shadow. Tune or turn it off with `rendering.page_shadow` (`enabled`, `radius`, `offset_y`, `color`).
- Lua: `view:search_hits()` now returns the location of each search hit (it returned nothing before).
- `rendering.antialiasing.bits` now takes effect: it sets how smooth MuPDF draws pages (0 turns antialiasing off).
- The message bar is tinted by level: blue for info, amber for warnings, red for errors. `lektra.ui.message` takes an optional `level`.
- Updated bundled MuPDF to 1.28.6.
- `--no-config` starts lektra with the default configuration, ignoring `config.toml` and `init.lua`.
- Link hints can use letters: set `link_hints.charset` (e.g. `"asdfghjkl"`).
- Lua: `view:link_hints("pick", callback)` gives the chosen link to a script, and `view:follow_link()` accepts it.
- Lua: `OnLinkClicked` gives the followed link as `event.link`.
- Lua: `view:preview(target)`, `view:open_portal(target)` and `view:close_portal()`.
- New options `behavior.text_cache_size` and `behavior.stext_page_cache_size` set how many pages of text are kept in memory for search and text selection.
- Printing: the new `print` command (`Ctrl+P`, File ▸ Print…) prints the document, or a range of its pages, to a printer or a PDF file. Lua: `view:print(opts, callback)`.
- config.toml and Lua now accept the same options. New in config.toml: `prompt` for every picker, `outline.generate_heading_ratio`, `outline.generate_max_levels` and `behavior.open_last_visited`. New in Lua: `width`, `height`, `border`, `alternating_row_color` and `shadow` of `outline`, `highlight_search` and `command_palette`.
- Unknown keys in config.toml are now reported, as are enum values that are not one of the choices (they used to fall back to the default silently).
- Lua: writing an option a value of the wrong type, or an option that does not exist, now shows a warning and leaves the option unchanged (it used to be turned into `false` or `0`). Enum options such as `layout.mode` also accept their name, e.g. `"book"`.
- New `messages` command opens a Messages tab listing every message shown so far, including config.toml problems and Lua errors, so you can read them after they disappear. `behavior.message_log_size` (default 1000) sets how many are kept. Lua: `lektra.ui.messages()`.
- The link hover preview now marks what the link points at: it shades the paragraph or reference entry there and dims the rest, and shows the full width of the column the target is in (lines used to be cut off on the right). `links.hover_preview.highlight` picks `block` (default), `line`, `marker` (a square like the jump marker) or `none`; the color is `jump_marker.color`.

### Bug Fixes

- Fix a page sitting off-centre after zooming far out with the mouse wheel in the vertical layouts, which also made synced views drift apart.
- Fix the colors of `split.focus_border`, `split.maximize_indicator` and `portal.border_color` being read in the wrong order: they now take `#RRGGBB` or `#RRGGBBAA` like every other color. The default portal border is now the translucent white it was meant to be.
- Fix a zoomed-in page staying blank after panning sideways in the vertical layouts (or up/down in the horizontal one).
- A zoomed-in page now shows a blurry preview of the part that is still rendering instead of a blank area.
- Pressing Enter on a directory in the file picker now opens it instead of closing the picker.
- Fix a long delay before the first window when a recent file is on an unreachable network mount.
- Dropping several files onto the window now respects `tabs.lazy_load` instead of opening them all.
- Fix a possible crash when a document is closed while it is still opening (slow EPUBs in particular).
- Fix the minimap becoming wider and fatter right after changing page.
- Fix a crash with a document that has no pages, such as a PDF that is still being written. It is no longer opened, and a reload keeps the current document.
- Closing the last tab no longer leaves "Start Page" or "Messages" in the statusbar.
- Fix lektra freezing when selecting text in highlight mode on an EPUB. Text markup is only available for PDFs.
- The `bookmark_remove` command now lists your bookmarks and deletes the one you pick (it did nothing before).
- Fix the Nix flake failing with "MuPDF source not found". Use `git+https://github.com/dheerajshenoy/lektra?submodules=1` as the flake URL.
- `preview.size_ratio` now accepts fractions such as `0.6` (only whole numbers were read).
- Fix `lektra.opt.picker.keys.<action> = ...` writing to the wrong memory while a document was open.

## 0.8.0

### Breaking Changes

Some options were renamed to be consistent. The old names are ignored, so update your `config.toml` and Lua scripts:

| Old | New |
| --- | --- |
| `window.menubar` | `menubar.show` |
| `window.show_menu_icons` | `menubar.icons` |
| `statusbar.visible` | `statusbar.show` |
| `tabs.visible` | `tabs.show` |
| `thumbnail.show_page_numbers` | `thumbnail.page_numbers` |
| `outline.show_page_numbers` | `outline.page_numbers` |
| `command_palette.show_shortcuts` | `command_palette.shortcuts` |
| `llm_view.show_at_startup` | `llm_view.at_startup` |

The `window.accent` option was removed; it did nothing.

### New Features

#### Lua scripting

- New Lua `View` functions: `history_stack()` (the jump locations of a view), `set_mark(char)` and `goto_mark(char)` (marks, like the `mark_set` and `mark_goto` commands), `image_metadata()` (size, format, resolution and EXIF of an image), and `scene_to_page(x, y)` / `page_to_scene(pageno, x, y)` (between a point of the canvas and a point of a page).
- New `OnSynctexJumpRequested` Lua event: called with the view, the source file, the line and the column when a SyncTeX jump from the PDF to its LaTeX source is requested.
- New `OnPresentationStarted` and `OnPresentationEnded` Lua events, called when presentation mode is entered or left.
- The Lua type stubs are now installed on Windows too (`share\lektra\lua` in the install folder), for completion when editing `init.lua`.
- New `OnSelectionChanged` and `OnFileReloaded` Lua events: the first is called when the text selection changes or is cleared (`OnTextSelected` only when text is selected), the second after a view reloads its file from disk.

#### Options

- New `behavior.keep_view` option (on by default): going to the next or previous page keeps the same part of the page in view, e.g. when zoomed into a region, instead of centering on the new page. Turn it off for the old behavior.
- New `laser_pointer.trail` option: with the laser pointer, drawing with the left button leaves a trail that fades from its oldest end, like Excalidraw (`trail_fade_ms` sets the duration).
- New `outline.preload` option: load the outline in the background after a document opens, instead of the first time the outline picker is opened (the default).
- The picker keys can now be set from Lua: `lektra.opt.picker.keys.down = {"Down", "Ctrl+N"}` (the same actions as `[picker.keys]`).
- Options of a view now work as in Vim: `lektra.opt.<section>.<key>` is `:set` (the default and the current view), the new `lektra.opt_global` is `:setglobal` (only the default), `view:opt()` is `:setlocal` (only that view), and the new `view:opt_reset([section])` is `:setlocal opt<` (back to what a new view would have). A new split still starts with a copy of the options of the view it was made from.
- New `scrollbars.only_with_hits` option: show the scrollbars only while there are search hits.
- LaTeX in annotation comments: formulas such as `$x^2$` (inline) and `$$...$$` or `\[...\]` (on their own line) are drawn in the comment tooltip; the comment itself stays plain text. Turn it off with `annotations.<type>.comment.latex`. New `WITH_MICROTEX` build option (on by default); the LLM panel needs it too.

#### Presentation mode

- Presentation mode now works with clickers: `PgDown`, `Space` and the arrow keys go to the next page, `PgUp` and the arrow keys to the previous one (the arrows still move the caret in caret mode), `F5` starts it and `Esc` leaves it. All other keys are disabled while it is on.
- New `[presentation]` options: `hide_cursor_ms`, `fullscreen`, `fit_mode`, `layout`, `show_statusbar`, `laser_on_start` and `allowed_actions`. The fit mode is applied once the window is fullscreen.

#### Minimap

- New minimap: while zoomed in on a page (a document or an image), a small overview of that page appears in a corner of the view with the visible area marked; click or drag in it to move there. The new `[minimap]` options set `enabled`, `position` (`top_left`, `top_right`, `bottom_left`, `bottom_right`), `size`, `margin`, `opacity`, `border_color`, `border_width`, the `[minimap.viewport]` table (`color`, `width`, `fill`, `dim_color`) for the box marking the visible area, `render_page` and `animated` (keep it updated while an animated image plays), and the `toggle_minimap` command shows or hides it.
- New `minimap.only_focused` option: show the minimap only on the focused view, not on the other splits.

#### Images

- New `color_eyedrop` command: a small color circle follows the pointer and shows the color under it and its hex value; click to copy the hex, `Esc` to cancel.
- JPEG XL (`.jxl`) images, including animated ones, can now be opened if `libjxl` is installed on the system.
- PSD (Photoshop, the flattened image), JPEG 2000 (`.jp2`, `.j2k`, `.jpx`) and PAM images can now be opened. They are found by their contents, not the extension.
- Optional libraries (`librsvg`, `libexif`, `djvulibre`, `libjxl`) are now found under any installed version. If one isn't found, set `LEKTRA_LIB_RSVG`, `LEKTRA_LIB_CAIRO`, `LEKTRA_LIB_EXIF`, `LEKTRA_LIB_DJVU` or `LEKTRA_LIB_JXL` to its path.

#### Tabs and views

- New `bibtex` command copies the BibTeX entry of the paper you are reading to the clipboard. It finds the DOI in the PDF's metadata or first two pages (or an arXiv number) and fetches the entry with curl in the background.

- New text underline mode (`annot_underline_mode` command, key `6`, Tools → Mode → Text Underline): select text with the mouse and it is underlined when you release, like text highlight mode. The context menu of a selection has "Underline Text" too.
- New ellipse (`annot_ellipse_mode`), polygon (`annot_polygon_mode`) and inline note (`annot_note_mode`) annotation modes (no default keys; the annotation edit mode is on `7`). Drag for an ellipse or an inline note (text written on the page); click the corners of a polygon and double click, or click the first corner, to finish. Rectangle annotations are now outlines instead of filled.
- Double clicking an annotation enters annotation edit mode with it selected (in the normal reading mode).
- New image annotations: the `annot_image` command (`annot_image [path]`, asks for the file if no path is given) places an image in the middle of the view, and "Insert Image Here..." in the right click menu of annotation edit mode places it at the pointer. In annotation edit mode an image can be moved, resized (corners keep the proportions, hold Shift to stretch) and turned with the handle above it (hold Shift to turn in steps of 15°). All of it can be undone and redone.
- In annotation edit mode a selected rectangle, ellipse, polygon, inline note or popup can now be moved by dragging it, and all but the popup resized by its handles (hold Shift on a corner to keep the proportions). It can be undone.
- New text squiggly underline (`annot_squiggly_mode`, `squiggly_selection`) and text strikeout (`annot_strikeout_mode`, `strikeout_selection`) annotations, made like highlights and underlines (Tools → Mode, or the context menu of a selection). They have no default keys; both are red unless you change the mode's color.
- New redaction: `annot_redact_mode` (Tools → Mode, no default key) marks areas by dragging, and `redact_apply` permanently removes the text, images and drawings under the marks, after a confirmation. Applying cannot be undone, but nothing is written until you save; with `annotations.redact.save_to_new_file` (default on) you are asked where to save a redacted copy and the original file is left alone. Saving a redacted file always rewrites it completely, so the removed content is not kept in the file.
- New `behavior.save_mode` option: `overwrite` (default) saves into the open file as before; `ask` asks for a new file on the first save, and `suffix` saves to `name_annotated.ext` next to the original (asking if that exists). The original is left alone, the view follows the new file and later saves go there.
- New `comment_selection` command highlights the selected text and asks for a comment to attach to it.
- New `underline_selection` command underlines the selected text. PDF has no setting for how an underline looks and MuPDF always draws it the same, so Lektra writes the underline's appearance itself: `[annotations.underline]` sets its `color`, `thickness`, `offset` (how far above the text) and `style` (`solid`, `dashed` or `dotted`). Underlines made by other programs are now also shown with hover and comments like highlights.
- New grid layout: pages are laid out in rows of several columns (`layout.mode = "grid"`, `--layout grid`, the `layout_grid` command or View → Layout → Grid). `layout.grid_columns` (default 3) sets the pages per row, and the `grid_columns` command changes it (`grid_columns 4`, `grid_columns +1`). Fit width fits the whole row, and next/previous page move by row.
- New `behavior.drag_image_out` option (default on): set it to false to turn off dragging an image out of the page, if it gets in the way of selecting text. Text over an image (a scan with an OCR layer) can now be selected without turning it off.
- New `tabs.min_width` and `tabs.max_width` options set the narrowest and widest a tab may be, in pixels (0: no limit); a longer title is shortened to fit.
- New `tabs.scroll_text_on_hover` option: while the mouse is over a tab whose title does not fit, the title scrolls back and forth so all of it can be read (tabs at the top or bottom).
- New `split_to_windows` and `split_to_tabs` commands move the splits of a tab (or of the selected tabs) into windows or tabs of their own, keeping the first split in place; "Move Splits to Separate Windows" is also in the tab menu. Lua: `lektra.tabs.split_to_windows()`, `lektra.tabs.split_to_tabs()` and, for one split, `view:detach_to_window()` / `view:detach_to_tab()`.
- Tab indices in Lua are now 1-based everywhere, like pages and Lua tables (`Tab:index()`, `lektra.tabs.close/rename/select/selected/get_id`, the `indices` lists, `lektra.view.list(tab)`); `lektra.tabs.goto` is now `lektra.tabs.switch`, because `goto` is a reserved word in Lua and could not be called as `lektra.tabs.goto(...)`.

#### Documentation

- The documentation is now on [Read the Docs](https://lektra.readthedocs.io/en/latest/): installation, an example `config.toml`, and the commands, options and Lua API, generated from the sources so they match each release.

### Bug Fixes

- In single-instance mode, the window is now flagged as needing attention (urgent) when a file is opened in it from the command line, since the window manager may not bring it to the front.
- In single-instance mode, dragging a tab out of the window (and the other "new window" actions) now opens a new window instead of reopening the file in the same one.
- In single-instance mode, files given with a relative path (and the `--synctex-forward` paths) now open in the running instance.
- Fit width going to the last page of the document
- Fix an image drifting up and to the left when zooming in or out, until the view settled.
- Color options set from Lua (`lektra.opt` and `view:opt()`) now accept a hex string such as `"#1e1e2e"`, like `config.toml` does; before, only `page.bg` and `page.fg` did and the others needed an integer.
- Fix scrollbars that are turned off (`scrollbars.vertical` / `scrollbars.horizontal`) showing up when zooming or resizing.
- Scrolling no longer asks for a new render of pages that are already rendered on every small scrollbar movement.
- Statusbar layout: a mistyped module or key is reported with a suggestion, an all-invalid layout falls back to the default one, and items placed with `at` no longer draw on top of each other.
- Improved rendering performance when scrolling
- Pages render faster: a pass over every page that changed nothing with the default page colours is skipped, and page colours, dark mode and high contrast are applied in one pass.
- Fast scrolling and zooming waste less work: renders that are no longer needed stop early, pages are not preloaded while scrolling fast, and the page you land on is drawn first.
- Fix a small memory leak when a page was dropped from the cache while it was being rendered.
- Opening many files from the command line (`lektra ~/Downloads/*.pdf`) now only loads the first one and the others when you switch to them, as `tabs.lazy_load` says; before, every file was loaded at once.
- Single-instance mode now works when it is turned on from `init.lua` (`lektra.opt.behavior.single_instance`), not only from `config.toml` or `--single-instance`, and a second instance no longer takes the socket away from a running one.
- Right-clicking an annotation now shows its own menu instead of "Insert Image Here...".
- Right-clicking a link now shows the link menu instead of "Insert Image Here...".
- Fix a crash when closing the window with a portal open.
- Fix the layout not updating after rotating or flipping a page, or toggling trimmed margins.
- Auto-reload now says when the file was moved, renamed or deleted, instead of a generic "Could not reload the document".
- Next/previous search match (with `search.absolute_jump` off) now works like vim: after scrolling, it jumps to the first match below the top of the view, or the last one above it, instead of skipping matches on the current page.
- Options that were accepted but ignored now work: `behavior.page_history_limit`, `selection.drag_threshold`, `jump_marker.enabled`, `links.boundary`, `annotations.popup.comment.tooltip`, `tabs.elide_mode`, `zoom.level` (set before `layout.initial_fit`) and `llm_view.dock_area` / `llm_view.separate_window`.
- Fix a page going soft after fitting it a second time (e.g. `fit_height_smart` twice), until the zoom changed.
- The LLM panel no longer sends the list of all commands with every message (about 14 KB, slow to read for a small or local model, even for "Hi"). The model finds commands with a new `list_commands` tool when it needs one. With `llm_view.tools` off, the list is still sent.
- Fix formulas in the LLM panel (and in comment tooltips) coming out washed out when they were drawn while the window had no focus.
- Fix the LLM panel showing a reply with formulas in a different (smaller) font than the other messages, ignoring `llm_view.font_size`.

## 0.7.9.1 (2026-10-05)

### Bug Fixes

- Fix split focus change not updating tab title.
- Fix `zoom_in` and `zoom_out` moving to another page when the mouse is not over a page (in a margin, between pages, or outside the window).

## 0.7.9 (2026-10-5)

### New Features

#### LLM assistant (experimental)

- The LLM panel now knows Lektra's Lua API and can drive the app: ask it to do something and it replies with a Lua script you run with the Run button, or automatically with `llm_view.auto_run = true`. Scripts run in a restricted environment (no `io`, `os.execute`, `require`, `load` or `ffi`) with a time limit, and the result is passed back to the model with your next message. Lua code in replies is syntax highlighted, and every code block can be collapsed by clicking its header.
- LLM chat: images can be attached to a message (paste, drop, an image file, the current page, or a region of the page) and are sent to vision models such as Gemini. Chats are now saved and can be reopened from the new History menu; "New chat" starts a fresh one. Turn saving off with `llm_view.save_history = false`.
- LLM chat: the assistant now acts through tools (run a command, run a Lua script, look up the Lua API on demand) instead of receiving the whole API with every request, which makes requests much smaller. Each action asks for confirmation unless `llm_view.auto_run` is on. For models without tool support, set `llm_view.tools = false` to get the old behaviour.
- LLM chat: LaTeX math in replies is rendered (`$...$` inline, `$$...$$` on its own line), using the bundled MicroTeX library.
- LLM chat: hovering a message shows a Copy button that copies it as written, with LaTeX and code blocks as source.
- LLM chat: you can stop a reply while it is coming in. The Send button turns into a Stop button (or press `Esc`), and what had arrived stays in the chat.
- New `llm_view.font_size` option sets the text size of the messages in the LLM panel.
- New `llm_view.show_at_startup` option opens the LLM panel when Lektra starts. It replaces `llm_view.enabled`, which was read but had no effect.

#### Lua scripting

- Lua scripting now uses a bundled LuaJIT, linked statically and enabled by default on Linux, macOS and Windows, so no Lua installation is needed to build or run Lektra. Scripts run as Lua 5.1 with LuaJIT's extensions: `goto` and the `bit` library are available, but Lua 5.3+ features such as integer division `//`, `utf8` and `string.pack` are not.
- New `lektra.async(function() ... end)` lets a script wait for slow things and still read from top to bottom: inside it, `lektra.job.await(command)`, `lektra.sleep(seconds)` and the general `lektra.await(function(resume) ... end)` pause it while the window stays responsive. Callbacks that a script hands to timers, jobs, dialogs, `view:region_select` and the like now also work when they were set up from inside such a function.
- New `lektra.job.async(command, options, callback)` runs a command in the background and calls you back with its exit code and output when it finishes, so a slow command no longer freezes the window. It supports `cwd`, `env`, `stdin`, `timeout`, live `on_stdout`/`on_stderr`, and `job:cancel()`.
- New Lua functions `lektra.paths.config()`, `data()` and `cache()` return Lektra's folders (and create them if missing), so scripts do not have to guess `~/.config/lektra`.
- New Lua API: `lektra.clipboard.get()`/`set()`, `view:page_text(pageno)` for the text of any page, and `lektra.bookmarks.add()`. New events `OnModeChanged`, `OnSessionLoaded`, `OnBookmarkAdded` and `OnFileSaved`.
- `lektra.ui.file_dialog` can now choose several files (`"open_multiple"`) or a folder (`"directory"`) as well as open and save, and takes `title`, `directory`, `filename`, `filters` (a list or text), `selected_filter`, `default_suffix` and `confirm_overwrite`; it returns `nil` when cancelled and the chosen filter as a second value. The documented `title`, `directory` and `filter` options used to be ignored. Existing calls keep working.
- Lua scripts can now work with annotations: `view:annotations(page)` lists them (type, position, colour, comment and, for highlights, the text), `view:add_highlight`, `view:add_note` and `view:add_rect` create them (with undo), and `view:set_annotation` and `view:remove_annotation` change or remove them.
- Lua scripts can add their own pieces to the statusbar with `lektra.statusbar.register(name, function)` (refreshed when the page, zoom or file changes, or every few seconds) and `lektra.statusbar.set(name, text)`. Name the segment in `statusbar.layout` to place it, otherwise it goes to the right end.
- New Lua `View` functions: `links`, `follow_link`, `link_hints`, `select_range`, `select_region`, `scroll`, `scroll_to`, `scroll_position`, `visible_pages`, `page_size` and `page_sizes`.
- New Lua APIs: `lektra.tabs.rename` and `Tab:rename`; `View:container()` now works, with `vsplit`, `hsplit`, `views`, `focus`, `close_view`, `close_others` and more; `lektra.sessions` (`list`, `exists`, `load`, `delete`), `lektra.recent_files.list` and `lektra.window.open`.

#### Tabs and views

- Multi-select tabs with Ctrl+click (toggle) and Shift+click (range); selected tabs are highlighted.
- Right-clicking a selected tab opens a menu for the group: close, merge into a vertical or horizontal split, move to a new window, or save as a session.
- Tabs with splits get a "Move Splits to Separate Tabs" menu item, which keeps the first split in place and opens the others as tabs at their current page.
- New tab commands: `tabs_select_toggle`, `tabs_select_all`, `tabs_select_clear`, `tabs_close_selected`, `tabs_merge_vertical`, `tabs_merge_horizontal`, `tabs_split_out`, `tabs_move_to_window`, `tabs_save_session [name]`. Operations act on the selected tabs, or the current tab when nothing is selected.
- New `lektra.tabs` Lua functions mirroring these: `selected`, `select`, `select_all`, `clear_selection`, `close_selected`, `merge`, `split_out`, `move_to_window`, `save_session`.
- New `tab_rename` command to give a tab a custom title.
- New `sync_view` command links views of a tab so that zooming, scrolling, rotating and fitting (width, height, window) one of them does the same in the others: numbers are drawn on the views, press them to choose, `Enter` to link, `Esc` to cancel. `sync_view_all` links all views of the tab and `sync_view_stop` ends it. Lua: `lektra.view.sync(ids)`, `lektra.view.unsync()` and `lektra.view.pick_views()`, which lets the user pick views and returns their ids.

#### Reading and selection

- New **caret mode** (`caret_mode` command, default `F7`) — a keyboard-driven text cursor for character-by-character navigation, cf. Firefox/Okular "caret browsing". Left/Right/Up/Down (also `hjkl`), Home/End, and Shift+movement (also vim-style `H`/`J`/`K`/`L`) to extend a selection; the existing yank command now has a default binding (`y`) to copy it. Vim motions work too: `w`/`b`/`e` move by word, `gg`/`G` go to the start or end of the text, `v` starts a visual selection and `Shift+V` a linewise one (`Esc` or `y` ends it). Ctrl+Left/Right and Ctrl+Home/End do the same (add Shift to select), `caret_highlight` (`Ctrl+H`) highlights the selection, and `caret_locate` (`F8`) scrolls to a lost caret and pulses a ring around it. The caret starts at the first visible text, moves across pages in every layout and follows search hits.
- Hover preview for internal links: with `links.hover_preview = true`, resting the cursor on a link shows a picture of what it points at (page, figure or reference) instead of the tooltip. Size and delay are `hover_preview_width`, `hover_preview_height` and `hover_preview_delay`.
- Click-and-drag an image out of a document (PDF) onto another app or a file manager to save or paste it as a PNG. The drag saves what the page shows in that area, including text on scanned/stencil pages, at the image's native resolution, with the current invert, tint and high-contrast settings applied. Anything else the page draws inside that rectangle is included too.

#### Statusbar

- New statusbar layout: `[statusbar].layout` (also `lektra.opt.statusbar.layout`) places the modules freely instead of in three fixed groups. Items go left to right and `"|"`, `{ stretch = 2 }` and `{ spacer = 12 }` are gaps; `{ module = "page", at = 0.25, anchor = "center" }` pins a module at a position along the bar; modules take `min_width`, `max_width`, `margin` and `align`; `{ text = "•" }` adds a separator; a list of lists makes several rows. `[statusbar].padding` also takes a single number for all four sides. The layout can be given as `left`, `center` and `right` sections: `{ left = {"session", "filename"}, center = "page", right = {"progress", "mode"} }`.
- New `zoom` statusbar module showing the current zoom level (e.g. `150%`); previously `[statusbar.components.zoom]` existed but nothing was shown.

#### Documents and export

- New `export_pages` command and Lua `view:export_pages(names, pages, opts)`: export a range of pages (`1-5,8,10-`, `all`, `odd`, `even`, `current`...) as images (PNG by default, or JPEG, WebP, BMP, TIFF), as one PDF, or as SVG, text, HTML, CBZ, DOCX or ODT, chosen by the file extension. Exporting a PDF as PDF keeps the original pages, so the text stays searchable. The command asks for the pages and format (with a checkbox for one file or one file per page, for the formats where that is a choice) and then the location, or takes them as arguments (`:export_pages /tmp/p.png 3-5 200`, add `split` for one file per page); the Lua function does not overwrite existing files unless `overwrite = true`.
- Open `.cbr` (RAR) and `.cb7` (7z) comic books, in addition to `.cbz` and `.cbt`.
- New `[reflow]` options `font_family`, `font_size` and `line_spacing` for EPUB and other reflowable documents. Any installed font can be used.

#### Commands and command line

- Add `--new-window` CLI flag to open file(s) in a new window even when `single_instance` is on.
- New `run_last_command` command (default key `.`) repeats the last command that was run, with the same arguments.

#### Configuration and updates

- Per-view options, like Vim's window-local options: each view and split keeps its own copy of the view settings (page colours, zoom, layout, rendering, scrollbars, selection, search, annotations, links, behaviour). `view:opt()` changes one view; `lektra.opt` now sets the global default and the current view, instead of every view. Splits inherit the options of the view they were split from.
- Per-file-type options in `config.toml`: `[filetype.pdf.behavior]`, `[filetype.epub.layout]` and so on override the view settings for documents of that type.
- The config file now reports settings with the wrong type (or an invalid colour) in a dialog with the line number, instead of ignoring them silently.
- A JSON Schema for `config.toml` (`schema/lektra-config.schema.json`, installed to `share/lektra/`): with a TOML language server such as Taplo it gives completion, option descriptions on hover, and warnings for typos and wrong values. `default_config.toml` now points at it.
- Lektra now checks once a day whether a newer release is available and says so in a small banner (one request to the GitHub releases API, nothing about you is sent). Turn it off with `[updates] check = false`. The `check_for_updates` command (and Help ▸ Check for Updates) checks on demand.
- New "What's new" list of changes for the running version (`whats_new` command, Help ▸ What's New). With `[updates] whats_new = true`, a banner also offers it after an update (off by default).
- A rare, dismissible banner reminds that Lektra can be supported: only after a few weeks of use, at most twice a year, and "Don't ask again" ends it. `[donate] reminders = false` turns it off.

### Bug Fixes

- Fixed double and triple click selection: a double click counted as a single click (so the word was only selected on the third click), and a slight movement of the mouse afterwards replaced the selected word or line with a character range. The text of a double or triple click selection (copy, `view:selection_text()`) could also come from the wrong place and contain far more than the selected word.
- Fixed colour of note annotations: reading or changing it failed ("Text annotations have no IC property").
- Animated PNG (APNG) files now play. Qt only reads the first frame of an APNG, so Lektra decodes the animation itself, one frame at a time, following the file's frame delays, blend and dispose settings and loop count.
- Fix crash (SIGSEGV) on quit when the command palette had been opened and Lua commands were registered via `lektra.cmd.register`: `CommandPicker` stores a by-value copy of the commands vector, whose `Command` lambdas hold `shared_ptr<LuaRefGuard>` refs. Because `CommandPicker` is a child widget of `Lektra`, Qt destroyed it inside `~QWidget()` — after `lua_close()` had already freed the Lua state. The `LuaRefGuard` destructor then called `luaL_unref` on the dead state and segfaulted. Fixed by explicitly deleting `m_command_picker` at the start of `Lektra::~Lektra()`, before `lua_close()`.
- Fix deep zoom being very slow: in single-page layout the page is now rescaled while zooming and re-rendered sharp once you stop, and very large pages are only rendered where they are visible.
- Fix the `url_regex` string in the default_config.toml file
- Fix scrolling through image-heavy/scanned documents re-rendering every visible page on each scroll tick, even when nothing changed; pages already rendered with identical settings are now left alone.
- Fix `remember_last_visited` not restoring the last page on large documents (e.g. thousands of pages), and not restoring it at all when a file is opened from the command line. The saved page is now applied once the document's layout is ready, and `--command` steps run after it.
- Fix the macOS `build_dmg.sh` failing when Homebrew's Qt tools aren't on `PATH` or the unversioned `qtpaths` symlink is missing; it now resolves and fixes both automatically.
- Fix diagonal colour stripes and blotches on scanned pages when `behavior.dont_invert_images` is enabled together with `invert_mode` or `high_contrast`. Images are now restored exactly as they render normally, so a scanned page that is entirely one image is left un-inverted while that option is on.
- Fix crash reports being useless on a normal (Release) build — no debug info was kept and the app's own functions weren't even resolvable by name. Crash reports now include a properly symbolized stack trace (function names + file/line) alongside the raw one.
- Search on a document with no text layer (e.g. a scanned PDF) now shows an information box explaining that it can't be searched, instead of silently finding nothing.
- Fix a crash when reading the selected text while nothing is selected (for example `view:selection_text()` from Lua).

## 0.7.8 (2026-09-29)

### New Features

- Updated bundled MuPDF to 1.28.5.
- New optional AI chat panel (opt-in `WITH_LLM_SUPPORT` build flag) for talking to a local/remote OpenAI-compatible LLM (e.g. Ollama) from a dock widget; configurable via `lektra.opt.llm_view` / `[llm_view]` in `config.toml`. Messages now render as messenger-style chat bubbles, Shift+Return sends, and a connection status indicator shows whether the configured endpoint is currently reachable.
- Recognize Adobe Illustrator (`.ai`) files — they're PDF-compatible and already opened fine, but now show up in the Open File dialog and are labelled "AI" (not generic "PDF") in File Properties.
- New `[tabs].close_button_mode` config (`all`/`current`/`hidden`) controlling when tab close buttons are shown; also exposed to Lua.
- Document links (and keyboard link-hints) with a `file://` URI now open the target as a local document in a new tab, if it's a format Lektra can open, instead of always handing it to the OS/browser.
- Added support for opening HTML/XHTML, Markdown, and plain text files, plus DOCX/XLSX/PPTX.
- New `view:region_select_image(callback)` Lua API — like `region_select`, but the callback receives the selected region as a base64-encoded PNG image instead of just the rect.
- New `zoom_to_selection` command and "Zoom to Selection" region-selection context menu entry — select a region and zoom in to fill the viewport with it, without cropping the rest of the document out of view like Narrow to Region does.
- New `llm_view` command to toggle the LLM chat panel.
- New `file_open_no_history` command — opens a file without adding it to the recent-files list.
- New `files_recent_clean` command — removes recent-files entries whose file no longer exists on disk.
- New `trim_margins` command — hides the blank margins around each page's content, detected as pages are shown.
- A file that fails to open now keeps its own tab instead of vanishing — the tab title shows in red and the tab itself shows a centered error message, instead of a blocking "file not found" dialog with no trace of the attempt afterward.
- File Properties for PDFs now shows digital signature info (signer, date, reason, location) when the document has signature fields — this reports what the signature claims, not whether it's cryptographically valid.
- File Properties for images now also shows DPI. For CBZ/CBT it now shows the image count and the list of image files inside the archive (previously just page count).
- **Text reflow for EPUB/FB2/MOBI**, via new `font_size_increase`/`font_size_decrease`/`font_size_reset` commands — re-paginates the document at a larger or smaller text size without changing the page dimensions or affecting `zoom_in`/`zoom_out` (which stay pure raster scaling). Opt-in only; pagination never changes on its own. No default keybinding.
- Menu icons switched to `QStyle` system icons only, for a consistent look across all platforms (previously mixed with Freedesktop theme icons that only rendered well on some Linux setups).
- Recent Files entries now show real per-file-type icons from the OS instead of one generic glyph.
- New accessibility feature: high-contrast tone stretch (`behavior.high_contrast`, with `high_contrast_black_point`/`high_contrast_white_point`) — cleans up muddy scanned-page backgrounds and sharpens low-contrast text.
- `lektra.opt.page.bg`/`.fg` now accept hex-colour strings, not just integers.
- ~50 menu actions across the app now have icons; toggle them off with `[window].show_menu_icons`.
- `Auto Fit` moved into the `View → Fit` submenu.
- New `bookmark_export`/`bookmark_import` commands, with merge-on-import so re-importing the same file is safe.
- `lektra.opt` fully audited against the TOML config — every config key is now reachable and settable from Lua (previously about half were missing or silently broken due to internal sort-order/casting bugs).
- New `[tabs].open_position` config (`end`/`start`/`after_current`) for where new tabs land.
- New `[behavior].close_on_last_tab` to quit when the last tab closes.
- Presentation mode is now fully implemented (previously a stub).
- New smart fit-to-width/height (`fit_width_smart`/`fit_height_smart`) that ignores blank page margins.
- `file_open_window`/`open_file_new_window` command is now actually registered.
- `default_config.toml` rewritten to match the real parser and defaults.
- Tutorial PDF audited and corrected against the real commands/keybindings.
- Command palette can now sort entries by how often you've picked them (most-used first, smex-style), via `[command_palette].sort_by_frequency` (default on). Usage history persists across restarts unless `persist_frequency` is turned off. Both are also exposed to Lua.
- `lektra.event.register`/`.once`/`.unregister`/`.count`/`.clear` now accept a plain string event name (`lektra.event.register("OnPageChanged", fn)`) instead of requiring the full `lektra.event.EventType.OnPageChanged` path — the old enum form still works. The stub's callback-argument typing was also switched to string-literal overloads, which editors resolve reliably (the previous enum-value overloads didn't).

### Bug Fixes

- Fix command in CONTRIBUTING.md file
- Fix most Lua document/view events (`OnFileOpen`, `OnReady`, `OnFileClose`, `OnPageChanged`, `OnZoomChanged`, `OnLinkClicked`, `OnTextSelected`, `OnSearchStarted`/`Finished`/`Cancelled`, and both context-menu-requested events) never reaching listeners registered globally via `lektra.event.register`/`.once` — they only ever reached listeners registered per-view via `view:register`. A script like `init.lua` that hooks `OnFileOpen` before any document is open (so it has no view to call `:register` on) silently never fired.
- Wire up two previously-unimplemented Lua events, `OnTabAdded` and `OnViewChanged` (fires on split-pane focus changes too, not just tab switches).
- Fix `OnZoomChanged` not firing for the zoom paths most people actually use — mouse wheel, pinch, and Zoom In/Out with the default `zoom.anchor_to_mouse = true` all bypassed the code path that dispatched it; only `zoom_set`/`zoom_reset` fired it.
- Fix `lektra.event.clear` being documented but never actually implemented — calling it did nothing.
- Fix EPUB outline entries not navigating anywhere on double-click.
- Fix a crash (perceived as a freeze) double- or triple-clicking to select a word/line in a DjVu file — word/line/paragraph selection didn't check file type before touching MuPDF-only state DjVu doesn't have, now bails out cleanly instead.
- Fix detaching a tab to another window sometimes also spawning a spurious new window/process with the same document, caused by an unreliable window-focus heuristic instead of using Qt's own drag-result signal.
- Fix the statusbar (page number, mode, portal/narrow badges, etc.) not updating — or updating to the wrong state — when a window's last tab is closed or detached.
- Fix images rendering as diagonal coloured stripes when `behavior.dont_invert_images` was enabled.
- Fix `[page].bg`/`.fg` being ignored for DjVu files.
- Fix duplicate default keybindings when a `[keybindings]` block was present in the config.
- Fix two memory-safety bugs in the Lua config bridge that could read/write past object bounds.
- Fix focus mode not remembering the pre-toggle menubar/statusbar/tabbar visibility.
- Fix "Open File in VSplit/HSplit" always opening the first file in a new tab instead of splitting.
- Fix optional runtime libraries (djvulibre, rsvg, cairo) not loading on Debian/Ubuntu without the matching `-dev` package installed.
- Fix a crash opening a file via VSplit/HSplit.
- Fix DjVu silently accepting a failed/corrupt decode job instead of reporting an error.
- Fix heap corruption rendering DjVu pages with zero DPI or oversized dimensions.
- Fix several null-deref crashes in DjVu message handling and during document swap.
- Fix a crash destroying an animated image mid-playback.
- Fix a crash in preview navigation when the window closes mid-timer.
- Fix a null-deref on IPC connection handling.
- Fix an infinite rotation loop from a malformed cross-window tab drop.
- Fix DjVu files with non-ASCII paths failing to open on Windows.
- Fix "Open Containing Folder" doing nothing.
- Fix stale search results/popups reappearing after cancelling or re-searching.
- Fix multi-file CLI open running `--command` before any file had actually loaded.
- Fix zoom visibly jumping/snapping in continuous, horizontal, and book layout modes (mouse wheel, touchpad pinch, and keyboard zoom) — it now stays smoothly anchored under the cursor, matching single-page mode.
- Fix internal link (TOC/page-jump) hover tooltips showing a raw internal destination string instead of something meaningful — they now show "Go to page N".
- Fix a race that could double-fire the open-finished handler on rapid consecutive opens.
- Fix File Properties freezing on a DjVu file with a broken annotation job.
- Fix `lektra.opt.<section> = {...}` whole-table assignment silently discarding the real config instead of applying it — this affected every `opt` section, including nested ones like `picker.shadow`.
- Fix CBZ files failing to open — content-based file-type detection can't distinguish a CBZ from a plain zip, so it's now recognized by extension like MuPDF itself does.
- Fix a long-standing bug where a failed or password-protected open could silently go nowhere: `openAsync()` disconnects and never reconnects the signals that report those outcomes back to the view, on every single open attempt (not just retries).
- Fix the total page count shown in the statusbar not updating after changing font size in a reflowable document (EPUB/FB2/MOBI), even though the number of pages actually changes when text re-paginates.
- Fix a brief blank view (just scrollbars, no page) right after a document finishes opening — the loading spinner now stays up until the first page has actually rendered, instead of stopping as soon as the document's metadata finished parsing.
- Fix scrollbars briefly flashing in the wrong spot (top-left corner) instead of staying hidden when a file fails to open.

---

## 0.7.7 (2026-09-10)

### New Features

- Updated MuPDF to 1.28.2.
- EXIF metadata now shown in File Properties for image files (via optional libexif).
- New Donate/Support dialog (Help menu, shown once on first run).
- New crash reporter: on crash, shows the log with a one-click "Report on GitHub" button.

### Bug Fixes

- Fix a crash cancelling the file dialog opened from "Open File in VSplit/HSplit".
- Fix page gaps appearing after scrolling in PDFs whose first page differs in size from the rest.
- Fix a related crash opening files in vsplit/hsplit from the menu.

---

## 0.7.6 (2026-08-13)

### New Features

- New `narrow_to_section` command — narrow the view to one outline section.
- New `narrow_to_pages` command — narrow to an inclusive page range.
- New `search_below`/`search_above` commands — scope search to before/after the current page.
- Search now respects an active narrow region or page range instead of scanning the whole document.
- `open_config` now handles both `config.toml` and `init.lua`, prompting when both exist.
- Narrow-region indicator badge added to the statusbar.
- Major rendering performance improvement: at high zoom, only the visible viewport region is rasterised instead of the whole page.
- Region selection and its context menu now work in image mode too.
- New `generate_outline` command — builds a heuristic outline from text font sizes when a PDF has none.
- New `export_outline`/`load_outline` commands for saving/loading an outline as JSON.

### Removed

- `--check-config` CLI flag removed (its validator had drifted out of sync with the real config schema).

### Bug Fixes

- Fix search bar close button leaving highlights on the page.
- Fix Visual Line mode not activating from the statusbar mode label.
- Fix narrow-region mode defaulting to the wrong selection mode for images.
- Fix narrow region breaking after document rotation or flip.
- Fix text highlight not applying for short adjacent-line selections.

---

## 0.7.5 (2026-06-30)

### New Features

- Right-click context menu for internal PDF links (open in new tab, preview, portal, split, copy address).

### Improvements

- Reduced default memory usage significantly: smaller MuPDF cache, dropped the unused alpha channel on rendered pages, disabled unnecessary OpenGL MSAA/background caching, and switched the default rendering backend from OpenGL to Raster (OpenGL remains available via config).
- Removed redundant work in the render cycle (duplicate scene-rect updates, redundant cache lookups).

### Bug Fixes

- Fix pages rendering slanted after zoom with RGB pixmaps.
- Fix a redundant full-page image copy happening on every render.
- Fix pages appearing blank during fast scrolling.
- Fix the viewport jumping to the wrong page during Ctrl+scroll zoom in multi-page layout.
- Fix pages disappearing off-screen after zoom in multi-page layout.

## 0.7.4 (2026-06-08)

### New Features

- New **Narrow to Region** (Emacs-style) — constrain the viewport to a rubber-band-selected rectangle; `widen_region` restores the full view.
- New horizontal/vertical page flip (`flip_horizontal`/`flip_vertical`).
- New `view:region_select(callback)` Lua API for custom region-selection workflows.
- New "Copy Region as Image (Custom DPI)" context menu action.
- New `lektra.timer` Lua module backed by `QTimer`.
- Rotation methods added to the Lua view API.
- SyncTeX forward search (editor → Lektra) now actually works (previously a stub) and reuses an already-open tab.
- New `--socket <path>` and `--single-instance` CLI flags.
- New **split maximize** (`split_maximize`) and a configurable split focus-border.
- New `portal.split` config option, including a `"smart"` auto-direction mode.
- New `FilePicker` — an Emacs-style find-file picker (`file_picker`, default `Ctrl+Shift+O`).

### Bug Fixes

- Fix highlight annotation hover effect triggering outside the actual highlighted text.
- Fix background colour reverting to the system palette on scroll/zoom.
- Fix thumbnail panel defaulting to single-page layout instead of vertical.
- Fix stale text-selection and page-highlight artifacts in the thumbnail panel.
- Fix Back/Forward history navigation being broken by a malformed condition.
- New `behavior.cache_password` option controlling whether a password persists across auto-reloads.
- Fix auto-reload from disk being unreliable (premature "file stable" detection, duplicate reload chains, watcher not always re-armed after a bad reload).
- Fix `--single-instance` not actually forwarding to an existing instance.
- Fix SyncTeX IPC tab reuse missing PDFs open in split panes.
- Fix a window-title formatting warning.
- Fix a crash on exit caused by Lua cleanup ordering.
- Numerous smaller internal correctness fixes across `Model`/`DocumentView`/`DocumentContainer` (colour rounding, inverted null-guards, memory leaks, crash guards around malformed PDFs).

## 0.7.3 (2026-05-20)

### New Features

- New **Comment** action on text selection — highlight and add a comment in one step.
- New **Copy Text** action on highlight annotations.
- The file dialog can now open multiple files at once into a new tab/vsplit/hsplit.
- Lua: new `OnShutdown` event; several event callbacks now receive typed data instead of a raw pointer.

### Bug Fixes

- Save File menu action now only enabled when there are actually unsaved changes.
- File Properties now available for all file types, not just PDF.
- Back/Forward history actions now correctly enabled/disabled based on whether there's somewhere to go.
- Invert Colour menu checkbox now stays in sync across tab switches.
- Fix annotation comment edits not being tracked by undo/redo.
- Fix Save being offered again after a save → undo → redo cycle.
- Fix a zoom glitch and text-selection breakage while scrolling in multi-page mode.
- Fix fit mode not working for images/DjVu after rotating.
- Fix pickers leaking keyboard shortcuts to the document view while open.
- Multi-line highlight annotations now render as separate quads per line instead of one box spanning the gap between them.

## 0.7.2 (2026-05-12)

### New Features

- New Lua API `view:export_highlights(path)` — export all highlight annotations to JSON.
- SVG files now render via librsvg + Cairo when available (falls back to Qt's renderer), fixing several rendering gaps.
- DjVu support is now detected at runtime instead of requiring a compile-time flag.

### Bug Fixes

- Fix a crash right-clicking the overlay scrollbar.
- Fix animated GIF frames being skipped and playing back too fast.
- Fix image files always rendering blurry, including after zoom.
- Animated GIF memory usage reduced from holding every frame in memory to one frame at a time.

### Breaking Changes

- Removed the ImageMagick dependency.
- Removed the unused `lektra.capabilities` Lua table.

## 0.7.1 (2026-05-10)

### New Features

- Auto-scroll to keep the text selection in view while selecting with mouse or keyboard.
- Experimental Lua scripting support added (`lektra.opt`, `.cmd`, `.ui`, `.tabs`, `.event`, `.keymap`, `.mousemap`, and more — see `LUA-WIKI.md`).
- Vim/Emacs-style search-hit index navigation (`search.absolute_jump = false`).
- New bookmarks support (`bookmark_add`, `bookmark_remove`, `bookmarks` picker).
- Image rotation support.
- `single_instance` now actually works — new files open in the existing instance.

### Bug Fixes

- Fix a crash right-clicking the overlay scrollbar.
- Fix a crash on click-to-select in single-page layout mode.
- Fix wrong text selection after zoom in single-page layout mode.
- Fix fit mode not working for images.
- Fix a memory leak in text extraction.
- Fix non-ASCII file paths failing to open on Windows.
- Fix numerous bugs across the new Lua `view`/`event`/`cmd` APIs (stack leaks, wrong argument counts, dead code paths, reference leaks) — the scripting API was new this release and got a thorough shakeout.
- Numerous smaller fixes: visual line mode navigation, tab context menu, opening files into an already-populated container, session loading, a crash in page-cache building, SyncTeX initialization, image zoom anchoring.

### Performance

- New Lua `view:outline()` API.
- Major animated-GIF playback overhaul: two-pass open (shows the first frame immediately, decodes the rest in the background), removed dead code, eliminated redundant per-frame copies, fixed playback timing drift.
- Various hot-path optimizations in rendering and keybinding setup.

### Breaking Changes

- Removed `placeholder_text` from `[command_palette]`; added a common `prompt` option to `[picker]` instead.
- Renamed `always_open_in_new_window` to `single_instance`.
- Minimum C++ standard lowered to C++20 for wider compiler/platform support.

## 0.7.0 (2026-04-25)

### Features

- SyncTeX is now bundled instead of relying on a system install.
- Optional ImageMagick support for more image formats, including animated GIF/WEBP/AJPG.
- Menu bar now hides actions irrelevant to the currently open file type.
- Windows support added.
- New `pan` mouse action (drag to pan the page).
- New picker keybindings for hierarchy expand/collapse and section navigation.
- New default mouse bindings for pan/preview/portal/synctex-jump.
- Search now starts from the current location instead of the beginning of the document.

### Bug Fixes

- ImageMagick added to the About dialog's library list.
- Animated image playback now pauses when its tab isn't visible.
- Statusbar mode/colour/progress info hidden for unsupported file types.
- Fix Invert Colour menu button not working.
- Search behavior made more vim/emacs-like.
- Picker navigation fixed in hierarchical mode and while the search bar is open.
- Fix `--check-config` not covering `[keybindings]`/`[mousebindings]`.
- Fix statusbar item padding and `ColorDialog` button rendering.
- `Esc` now closes open pickers.

### Breaking Changes

- Removed the now-redundant `search_from_here` command.
- Sessions and recent-pages data moved to the platform's standard app-data location.
- LLM support removed (to be reintroduced later with a better implementation).
- Removed unimplemented shell-scripts support.
- `[statusbar]` components reorganized into their own `[statusbar.component.*]` subsections.
- Color Dialog swatches are now configurable via `[misc].color_dialog_colors`.

## 0.6.9 (2026-04-05)

### Features

- Add some more spanish translations.
- Absolute vs Relative search hit jump
- Thumbnail panel for quick navigation and visual overview of the document pages. The thumbnail panel can be toggled with
the `thumbnail_panel` command and will show a scrollable list of page thumbnails on the side of the window.
Clicking on a thumbnail will navigate to that page in the main view.

- Default keybindings added for the following:
  - `split_horizontal` => `Ctrl+W,s`
  - `split_vertical` => `Ctrl+W,v`
  - `split_focus_left` => `Ctrl+W,h`
  - `split_focus_right` => `Ctrl+W,l`
  - `split_focus_up` => `Ctrl+W,k`
  - `split_focus_down` => `Ctrl+W,j`
  - `split_close` => `Ctrl+W,c`

- Add `--check-config` command line argument to check the validity of the config file and print any errors or warnings without launching the application.

### Config Options

- `flat_menu` option for `[outline]`, `[highlight_search]` picker. If `true`, the picker will
show all entries in a flat list without indentation, otherwise it will show entries in a
clickable node structure

- Ability to set `width` and `height` of pickers (outline, highlight search, recent files etc.)
    - These take either absolute pixel values (integers > 1) or fractional values in the range (0.0, 1.0] to
    size the picker relative to the window dimensions. These options apply globally to all picker
    types (outline, highlight, search, etc.); each picker type can override them individually in its own configuration section.

    For example:
    ```toml
    [picker]
    width = 0.3 # 30% of the window width
    height = 400 # 400 pixels height

    [outline]
    width = 0.25 # 25% of the window width for the outline picker
    ```

    Here, the default width for all pickers is set to 30% of the window width, but the outline picker specifically
    overrides this to be 25% of the window width. The height for all pickers is set to 400 pixels.

- Move synctex settings to their own section `[synctex]` for better organization and maintainability of the config file
    - `enabled` (bool): Enable/Disable synctex support
    - `editor_command` (string): Command to open the editor for synctex jump (e.g. `code --goto {file}:{line}:{column}`)
- `[thumbnail_panel]` section for thumbnail panel related settings
    - `show_page_number` (bool): Whether to show page numbers on the thumbnails
    - `panel_width` (float): Width of the thumbnail panel as a ratio of the main window width (e.g. 0.2 for 20% of the main window width)
- Ability to define multiple keybindings for same action using [TOML array](https://toml.io/en/v1.0.0#array)

Example:
```toml
[picker.keys]
up = [ "Ctrl+k", "Up" ]
down = [ "Ctrl+j", "Down" ]

[keybindings]
command_palette = [ ":", "Ctrl+P" ]
```

> [!NOTE]
> Notice that multiple keybindings use `[]` square brackets and not `{}` curly braces,
> which have a different meaning in [TOML](https://toml.io/en/v1.0.0#inline-table)

### Breaking Changes

- Removed `synctex_editor_command` from `[behavior]` section and moved it to `[synctex]` section as `editor_command`
- `dim_inactive` is now disabled by default (which was enabled previously out of the box)
- `confirm_on_quit` is now false by default (I feel it was annoying).
- Renamed config options:
    - `window_title` -> `title_format` in `[window]` section

### Bug Fixes

- Delete Annotation Command now remembers the annotation color (if set) or defaults to the current color.
- Fix `setZoom` and `setZoomAnchored` recursive calls which caused stack overflow and crashing when zooming in/out rapidly.
- **Fix memory leak due to not clearing up the `tracker` custom image device in MuPDF after rendering,
  which caused memory usage to grow indefinitely when navigating through pages.**
- **Fix memory leak due to wrong usage of `QFutureSynchronizer` which caused huge memory usage and
  slowdown when scrolling through pages.**
- Don't count thumbnail view in a container as a regular split when showing the total count of the splits in a container
- Fix file properties not working
- Fix crash when trying to save file after adding annotation.

### Core Changes

- Replaced Qt's `QColorDialog` with a custom color picker dialog for annotation color selection.
- Moved `Translations` directory to the root of the project (preivously it was in `src` directory).
- Moved `.hpp` header files into `include` directory (previously they were in `src` directory) for better organization
  of the codebase and to follow common C++ project structure conventions.
- Renamed `CommandPalette.shortcuts` to `CommandPalette.show_shortcuts` for better clarity of what the option does.

## 0.6.8 (2026-03-20)

### Features
- Add **progressive searching** for search results. When a search query is entered, the search results will start showing up immediately as they are found, instead of waiting for the entire search to complete before showing any results. **This is enabled by default**.
- Annotation color change is now **undo-able**.

### Config Option
- `progressive` (bool) option in the `[search]` section of the config to enable/disable progressive searching.
- `highlight_matches` (bool) option in the `[search]` section of the config to enable/disable highlighting of search matches in the document. When enabled, all search matches will be highlighted in the document, otherwise only the current search match will be highlighted.
- `load_defaults` (bool) in `[keybindings]` section to load default keybindings. This allows users to choose whether they want to start with the default keybindings or start with an empty keybindings configuration, which can be useful for users who want to fully customize their keybindings without having to override the defaults.

### Command line argument:
- `--command` to execute one or more commands directly from the command line when launching LEKTRA. This allows users to quickly perform specific actions or set up their workspace with predefined commands without having to open the command palette after launch. Multiple commands can be executed by separating them with a semicolon (e.g. `lektra --command="toggle_fullscreen;search 'hello'"` to launch in fullscreen mode and open the config file immediately).
- `--list-commands` command line argument now prints the lektra commands in sorted order
- `--version` and `--list-commands` now output to stdout instead of stderr to be more consistent with standard command line tool behavior and to allow for easier parsing of the output when using these commands in scripts or other command line workflows.
- Lektra can now accept arguments directly from the command line when using `--command` argument, allowing for more flexible and powerful command execution. For example, you can now execute a command with specific arguments directly from the command line like this: `lektra --command="page_goto 5;"` to go to page 5 immediately after launching LEKTRA.

### Commands:
- `open_config` command to open the config file in the default text editor for easy editing and customization of settings.
- `scroll_down_half_page`, `scroll_up_half_page`, commands for more precise scrolling control, allowing users to scroll by half a page in the specified direction for better navigation through documents.
- `search_from_here` to start a search from the current page and position instead of the beginning of the document, which is useful for long documents when you want to search for something that appears after your current location without having to scroll all the way back to the beginning to start the search.
- `search_cancel` to cancel an ongoing search operation

### Optimizations

### Bug Fixes

- Fix page scrolling stuttering because of the `visual_line_mode` fix
- Fix file drag and drop not working
- Fix `visual_line_mode` rect offset when zooming in/out, which caused the visual line selection rectangle to be misaligned with the text when zoom level changes.
- Fix current search highlight not updating properly when zooming in/out or resizing the window, which caused the highlight to be in the wrong position or not visible after zooming or resizing.
- Fix picker hide on mainwindow with no tabs open. It caused no shortcuts to work because the mainwindow was no longer focused after the picker was shown once and then hidden.
- For real this time, fix the statusbar 0 padding

### Core Changes

- Make different types of Picker (e.g. outline picker, search highlights picker, recent files picker, etc.) inherit **configuration** options from the common base `Picker` class **configuration** to reduce code duplication and improve maintainability of the codebase.
- Make the same inheriting structure for `Annotation` **configuration**

## 0.6.7 (2026-03-12)

### Features

- `OutlinePicker` now highlights the current page in the outline for better visual feedback on the current location in the document when navigating with the outline.
- Add `--list-commands` command line argument to print the list of available commands with their descriptions to the console and exit.
- Added `fade_duration` to `[jump_marker]` config section to configure the duration of the fade out effect for the jump marker in seconds.
- Finally added `Ctrl + Mouse Wheel` zooming!
- Config option for `[zoom]` to choose whether zoom should be anchored at mouse position or center of the viewport. This can be configured with the `anchor_to_mouse` option. Otherwise, zoom will be anchored to the center of the viewport as it was before.
- Added macOS support for LEKTRA. Check out [installation](https://dheerajshenoy.github.io/lektra/installation.html) instructions for more details. (Thanks to [@budingZou](https://codeberg.org/budingZou) for the PR!)
- Added custom input dialog with text wrapping for annotation comment input, which allows for better user experience when adding comments to annotations, especially for longer comments that require more space. The dialog will automatically adjust its size based on the content and provide a more comfortable interface for entering annotation comments.

### Bug Fixes

- Fix dismiss key not working in Pickers
- Don't allow searching in unsearchable file type (e.g. DJVU)
- Fix `selection_last` not working properly.
- Handle failed to open file properly by showing an error message and closing the tab cleanly.
- Fix file not focusing when opened from the recent files picker.
- Fix viewport center anchor zoom not centering on the actual center of the viewport. (Feels more natural now)
- Now pinch-zoom respects the mouse position anchor instead of the center of the viewport
- Fix spawning multiple instances of `AboutDialog`

### Core Changes

- Add man pages for command line usage documentation `man lektra`
- Rename `panel` to `statusbar`

## 0.6.6 (2026-03-08)

### Features

- Add ability to not invert images in invert mode (valid in PDF, EPUB, MOBI, XPS, FB2) . Useful for users who want to use the invert mode for dark mode but don't want their images to be inverted. This can be configured in the settings with the `dont_invert_images` option under the `[behavior]` section of the config.
- Add search history to the search bar, allowing users to easily access their previous search queries and results. The search history can be navigated using the `up` and `down` arrow keys when the search bar is focused, and selecting a previous search query from the history will re-run that search and show the results.
- Ability to "preview" links by executing a mouse binding (Alt+LeftClick by default) on a link to open a temporary view of the link target without actually navigating to it in the current view in a floating window.

<p align="center">
  <img src="./images/preview.gif" alt="Preview Demo" width="600">
</p>

- "preview" config section
```toml
[preview]
size_ratio = {0.5, 0.5} # width and height ratio of the preview window compared to the main window
border_radius = 8 # border radius of the preview window in pixels
close_on_click_outside = true # whether to close the preview window when clicking outside of it
```
- Add `preview` command, which shows the preview window (if it was created already) for the current link target. The preview window will be created on the fly when the mouse binding is executed on a link for the first time, and will be reused for subsequent previews of the same link target.

- Add mousebindings to allow users to configure mouse interactions (e.g. mouse click, double click, right click, mouse wheel, etc.) with different modifiers (e.g. Ctrl, Shift, Alt) to trigger different mouse related commands.
    **Mouse commands**:
    - `portal` - open link in portal (ctrl + click on link)
    - `syntex_jump` - jump to source location in synctex enabled PDFs

- Add `backend` option in `[rendering]` section of the config to choose between "auto", "opengl" and "raster" rendering backends. The "auto" option will choose the best available backend based on the system capabilities, with a preference for OpenGL when available for better performance.

```toml
[rendering]
backend = "auto" # "auto", "opengl", "raster"
```

- Add `--tutorial` command line argument to open the tutorial PDF file directly from the command line without having to open the command palette and search for the command. This is useful for new users who want to quickly access the tutorial file and learn how to use LEKTRA.
- Add touchpad gesture support for zooming (pinch to zoom)

### Optimizations

- **Splitting view now takes you to the same page and location in the new split instead of the first page, which provides a more seamless experience when splitting the view to reference different parts of the same document side by side.**
- Improved text selection. Text selection is now more responsive and accurate, especially for multi-columned layouts. It should now be less jumpy and more stable when selecting text across columns and pages.

### Bug Fixes

- Fix Outline picker not going to the correct page and position when selecting an entry (if target location has NaN, then default to the center of the page)
- Fix portals and preview docs appearing blurry due to not using the correct DPR for rendering
- Fix remove item 0 warning in QGraphicsScene when closing document
- Fix double memory free crash on DJVU files
- Fix link hints mode not intercepting key presses properly
- Add all supported file types to the file open dialog filter
- Fix the QPainterPath pixel max limit error when text selection is too large by using page local coordinates instead of viewport coordinates for the selection path, which should allow for larger selections without hitting the pixel limit.
- Fix opening tutorial file not working due to wrong file path
- Fix djvu code under non-djvu builds causing compilation errors
- Fix optional dependency locator in `CMakeLists.txt`

### Breaking Changes

- Removed `grid` option from `[command_palette]` section of the config as it was not implemented.

## 0.6.5 (2026-03-05)

### End User Features

- Add support for language translation and localization
- Support for running shell scripts
- Support for DJVU files (limited, only basic rendering and navigation, no text selection and searching)
- New command line argument `--layout` to specify the default layout mode on file open (e.g. `--layout=book` to open in book layout mode)
- Support for adding comments to annotations in LEKTRA. (After creating an annotation, you can add a note to it by right clicking on the annotation and selecting "Comment" from the context menu. This will open a dialog where you can enter your comment. Once added, the comment will be associated with the annotation.
**Note: These comments do not exist in the undo/redo stack, which means that if you change comment of an annotation and then undo, the comment change will not be undone. This is to do with limitations in the way the annotation data is stored and handled in the current implementation, but it might be improved in the future by integrating note changes into the undo/redo stack.**
- Annotations with comments _optionally_ can show a marker (e.g. an icon) to indicate that there's a note associated with the annotation, and hovering over the annotation will show the note as a tooltip (configurable in settings).
- Annotations have an _optional_ hover glow effect to provide visual feedback when hovering over annotations, making it easier to identify and interact with them.

### Core Features

- Picker widget now supports n columns
- `CommandManager` class to manage commands instead of general hash map, which allows for better organization and management of commands, as well as support for command descriptions, useful for documentation and purpose.

### Config Option

#### `[outline]`
    - `show_page_number` (bool)
    - `indent_width` (int)
### `dim_inactive` in `[portal]` - Dim inactive for portal views too
### `description` in `[command_palette]` - Show command description in the command palette if available
### New interaction mode `initial_mode="none"` in `[behavior]`, doesn't do anything.

### `[annotations]` - annotation related settings (common for all supported annotation types)
NOTE: This is just a convenience table to increase the readability of the config, it has no effect on its own, the actual annotation type tables (e.g. `[annotations.highlight]`, `[annotations.popup]`, etc.) still need to be configured separately for their respective annotation types.

### `[annotations.highlight]` - highlight annotation related settings
    - `hover_glow` (bool) to enable/disable hover glow effect on highlight annotation
    - `comment` (bool) to show the comment of the highlight annotation as tooltip on hover (if the annotation has a comment)
    - `comment_marker` (bool) to show a marker (e.g. an icon) on the annotation if it has a comment, to indicate that there's a comment associated with the annotation
    - `glow_width` (int) to set the width of the hover glow effect on highlight annotation
    - `glow_color` (RGBA hex value) to set the color of the hover glow effect on highlight annotation
    - `comment_font_size` (int) to set the font size of the comment tooltip for highlight annotations

### `[annotations.popup]` - popup annotation related settings
    - `hover_glow` (bool) to enable/disable hover glow effect on popup annotation
    - `glow_width` (int) to set the width of the hover glow effect on popup annotation
    - `glow_color` (RGBA hex value) to set the color of the hover glow effect on popup annotation

### `[annotations.rect]` - rectangle annotation related settings
    - `glow_width` (int) to set the width of the hover glow effect on rect annotation
    - `hover_glow` (bool) to enable/disable hover glow effect on rect annotation
    - `comment` (bool) to show the comment of the rect annotation as tooltip on hover (if the annotation has a comment)
    - `comment_marker` (bool) to show a marker (e.g. an icon) on the annotation if it has a comment, to indicate that there's a comment associated with the annotation
    - `glow_color` (RGBA hex value) to set the color of the hover glow effect on rect annotation
    - `comment_font_size` (int) to set the font size of the comment tooltip for highlight annotations

- `enabled` option in `[links]` to enable/disable links
### `[search]` for search related settings
    - `match_color` (RGBA hex value) to set the color of the search hit highlights
    - `index_color` (RGBA hex value) to set the color of the current search hit highlight

### Optimizations

- Pass `struct` const reference of only the respective members instead of the whole `Config` struct.

### New Commands

- `toggle_annot_comment_marker` - Toggle the comment marker on annotations that have comments (e.g. show/hide the icon indicating that there's a comment associated with the annotation)
- `none_mode` - Switch to none interaction mode where no interaction mode is active
- `picker_annot_comment_search` - Open the picker with the list of annotations that have comments, and searching by the comment text. Selecting an entry will jump to the annotation location.

### Breaking Changes

- Rename `LEFT_TO_RIGHT` layout to `horizontal` and `TOP_TO_BOTTOM` layout to `vertical` for better clarity and intuitiveness.
- Renamed `layout_left_to_right` command to `layout_horizontal` and `layout_top_to_bottom` command to `layout_vertical` to reflect the renamed layout modes.
- Command palette is now opened with ":" key by default instead of "Ctrl + Shift + P" to stay close to the Vim way of opening command palette and also because it's more ergonomic to open with a single key press.
- Renamed `[markers]` to `[jump_marker]`
- Removed `[color]` section from config and moved all colors to thier respective sections (e.g. annotation colors are now in `[annotations]` section, search hit colors are now in `[search]` section, etc.) for better organization and maintainability of the config file.


### Bug Fix

- Fix last page number loading
- Fix `[links]` section causing pages to not render in non-link supported files
- Fix page stride when zooming in DJVU files
- Fix zoom locking on the center of the viewport instead of the actual location
- Fix user shortcuts fighting with default shortcuts
- Fix zoom jumping to different page after zooming in/out.
- Fix annotation comment tooltip going off screen
- Fix color setting in the wrong format (ARGB instead of RGBA)
- Fix not able to save after adding comment
- Fix search results not clearing when searching for empty string
- Fix `-p,--page` command line argument not working
- Fix non-exsistent files trying to be opened
- Fix document reload causing unnecessary popup of message box saying it couldn't reload document
- Fix crash when reloading after file changes on disk
- Fix crash and infinite loop when trying to reload after file save
- Fix layout changing at runtime not working properly
- Fix crash due to zero image size in BOOK layout mode

## 0.6.4 (2026-02-25)

### Bug Fix

- Fix memory leaks due to not freeing up the cloned MuPDF `fz_context`
- Fix `search` not working because of recent changes to page text caching
- Fix page getting cut off in layout modes other than BOOK
- Fix search navigation being all jumpy and causing head-ache (literally!)
- Fix SINGLE layout
- Fix LEFT_TO_RIGHT and TOP_TO_BOTTOM layout
- Fix highlighting crash due to context removal
- Fix split focus
- Fix `page_goto` dialog defaulting to page number 1 instead of current page number
- Fix `page_goto` requesting render even when the dialog is closed without input
- Fix multi click text selection

### Features

- Implement batch searching for faster search result fetching as soon as few searches are encountered.
- Regex searching
- Book (two-page) layout `[layout] { mode = "book" }`
- Ability to select text across page boundaries in layout modes with multiple pages visible
- Visual Line Mode
    - Added visual line mode for text selection that can be toggled with `visual_line_mode` command. In this mode, when you select a line of text, the selection will automatically extend to the beginning and end of the line, making it easier to select whole lines of text without having to precisely click at the start or end of the line.
    - Snaps when moving to different pages
    - mouse click in visual line mode to select the line

### New Commands

- Ability to set marks to locations in the document (both local and global level). Local marks are marks that are local to the document, whereas global marks are associated with particular document and when called will switch focus and go to the mark location in that document.
  - `mark_goto` - Ask user for the mark key and go to the location if key is valid
  - `mark_set` - Ask user for key to set the mark (local mark key start with lowercase letter or word and global starts with uppercase)
  - `mark_delete` - Ask user for the mark key to delete and delete if the key is valid
- `search_regex` - Opens searchbar with regex enabled
- `layout_book` - Book layout mode (Two-page layout)
- `mouse_follows_focus` - when enabled, the mouse will automatically move to the center of the focused view when switching focus between splits or portals. This is useful for users who want to keep their hands on the keyboard and avoid having to move mouse manually to the view they just focused.

### New Config Options

- `[portal]`
  - `enabled` (bool) : Enable portal (ctrl + click on link behavior)
  - `respect_parent` (bool): Close portal when the source view is closed
  - `border_width` (int): Width of the border around the view signifying that the view is a portal

### Optimizations

- Don't pass QPointF and QRectF as const references as it's useless.
- Cache `fz_stext_page*` (performance boost)

### Breaking Changes

- Renamed command:
  - `portal_focus` -> `portal`
  - Commands that begun with `toggle_` are renamed to just the action they do without the toggle prefix (e.g. `toggle_command_palette` -> `command_palette`, `toggle_fullscreen` -> `fullscreen`, etc.) because it's more intuitive to have the command name reflect the action it does rather than the implementation (i.e. whether it toggles or shows/hides explicitly)

- `startup_tab` widget is not enabled by default anymore

## 0.6.3 (2026-02-21)

### Features

- Centralised `picker` widget for both `outline` and `search highlights` (and potentially other similar widgets in the future). This allows us to reuse the code for both features and also allows us to easily add new features that require a similar UI in the future.
- Orderless, space-aware searching ability for pickers by default (e.g. "open file", "file open" both will match "file_open" command)
- Add recent files picker (command: `files_recent`) to quickly access recently opened files
- Per page dimension support (instead of using the dimensions of the first page for the entire document, which causes issues with documents that have pages of different sizes)
- New config option
    - `[window]`
        - `initial_size` (array of 2 ints): Initial window size in pixels (width, height)
    - `[rendering]`
        - `antialiasing` (bool): Enable/Disable antialiasing for rendering (default: true)
        - `text_antialiasing` (bool): Enable/Disable antialiasing for text rendering (default: true)
        - `smooth_pixmap_transform` (bool): Enable/Disable smooth pixmap transformation when scaling (default: true)
    - `[behavior]`
        - `preload_pages` (int): Number of pages to preload before and after the current page for smoother navigation (default: 5)
    - `[selection]`
        - `copy_on_select` (bool): Copies selection to clipboard when text is selected (default: false)
- Moved the tab split count to the beginning of the tab instead of it being near the close button of the tab

### Optimizations

- Fix MessageBar's showMessage causing resizeEvent of GraphicsView causing re-rendering of displayed pages
- Make `text_cache` an LRU cache to reduce memory usage on large documents (used for text searching)
- Use page dimension cache (instead of repeatedely querying the document for dimension) for `toPDFSpace` and `toPixelSpace` functions to improve performance when converting coordinates between PDF space and pixel space, especially for documents with many pages or varying page sizes.
- Memory efficient QImage for page rendering and avoiding conversion to QPixmap. (Huge performance boost)

### Breaking Changes

- Remove `[outline]` and `[search_highlight]` sections from the config.
- Rename `[overlays]` to `[picker]` which is a more accurate name for what it does.
- Add `[picker.keys]` section for keybindings related to the picker navigation keys (which applies to all picker widgets like outline, search highlights, recent files, etc.)
- Removed panel settings from `[outline]` and `[search_highlight]` section as overlays are the only variant supported for now.
- Removed `config_auto_reload` from `[behavior]` as it was never supported.
- Removed `icc_color_profile` from `[rendering]` as it was never supported.

#### Renamed commands

- `yank` -> `selection_copy`
- `cancel_selection` -> `selection_cancel`
- `reselect_last_selection` -> `selection_last`
- `first_page` -> `page_first`
- `last_page` -> `page_last`
- `next_page` -> `page_next`
- `prev_page` -> `page_prev`
- `goto_page` -> `page_goto`
- `prev_location` -> `location_prev`
- `next_location` -> `location_next`
- `close_split` -> `split_close`
- `focus_split_left` -> `split_focus_left`
- `focus_split_right` -> `split_focus_right`
- `focus_split_up` -> `split_focus_up`
- `focus_split_down` -> `split_focus_down`
- `close_other_splits` -> `split_close_others`
- `focus_portal` -> `portal_focus`
- `save_session` -> `session_save`
- `save_as_session` -> `session_save_as`
- `load_session` -> `session_load`
- `text_select_mode` -> `selection_mode_text`
- `region_select_mode` -> `selection_mode_region`
- `open_file_tab` -> `file_open_tab`
- `open_file_vsplit` -> `file_open_vsplit`
- `open_file_hsplit` -> `file_open_hsplit`
- `open_file_dwim` -> `file_open_dwim`
- `close_file` -> `file_close`
- `reload` -> `file_reload`
- `encrypt` -> `file_encrypt`
- `save` -> `file_save`
- `save_as` -> `file_save_as`
- `tab1` -> `tab_1`
- `tab2` -> `tab_2`
- `tab3` -> `tab_3`
- `tab4` -> `tab_4`
- `tab5` -> `tab_5`
- `tab6` -> `tab_6`
- `tab7` -> `tab_7`
- `tab8` -> `tab_8`
- `tab9` -> `tab_9`
- `about` -> `show_about`
- `outline` -> `picker_outline`
- `highlight_annot_search` -> `picker_highlight_search`
- `command_palette` -> `toggle_command_palette`
- `tutorial_file` -> `show_tutorial_file`
- `show_startup` -> `show_startup_widget`
- `fullscreen` -> `toggle_fullscreen`
- `auto_resize` -> `fit_auto`
- `text_highlight_current_selection` -> `highlight_selection`

### New commands

- `reopen_last_closed_file` - Reopens the recently closed file in a new tab
- `copy_page_image` - Copy the current page as image to clipboard
- `file_decrypt` - Decrypt the current PDF file
- `annot_popup_mode` - Enter popup annotation creation mode
- `reshow_jump_marker` - Reshow the jump marker at the current location (useful if it was hidden after timeout)

### Optimizations

- Optimize `pageSceneAtPos` function to use a more efficient way of finding the page at a given position, which should improve performance when clicking on links or navigating to specific locations in the document.
- Maintain a vector for `LinkHint` pointers for efficient access and management of link hints, which should improve performance when showing and hiding link hints.
- Optimize `clearDocumentItems` function to efficiently clear all items related to a document when it's closed, which should improve performance and reduce memory usage when closing documents.

### Bug Fixes

- Fix tabs not respecting the `tabs.position` config option
- Fix for tab title not updated when closing split
- Fix for tab title not updated which changing current split focus

## 0.6.2 (2026-02-17)

### Features
- Ability to create portals:
    - A portal is a view of the same document but viewing different page or location in the document. Portals are useful for referencing different parts of the same document side by side, for example when reading a research paper and wanting to view the references at the same time. (Ctrl + click on a link to open the target in a new portal)
- Ability to move tabs with mouse drag and drop within the tab bar and detach to new window if dropped outside
- Ability to split the view into multiple panes to view different pages of the same document (or different) side by side
- Ability to focus split with direction

- New flags for opening files in `vsplit` or `hsplit` directly from the command line
    - `--vsplit` - Open file in a vertically split pane
    - `--hsplit` - Open file in a horizontally split pane
- New config options for splits
    - `[split]`
        - `focus_follows_mouse` (bool): Whether to focus split pane on mouse hover
        - `dim_inactive` (bool): Whether to dim inactive split panes
        - `dim_inactive_opacity` (float, 0-1): Opacity level for dimming inactive panes (default: 0.5)
- New commands for splits
    - `split_horizontal` - Split the current view horizontally
    - `split_vertical` - Split the current view vertically
    - `close_split` - Close the current split pane
    <!-- - `focus_split_left`, `focus_split_right`, `focus_split_up`, `focus_split_down` - Move focus between split panes in the specified direction -->
    - `focus_split_left`, `focus_split_right`, `focus_split_up`, `focus_split_down` - Move focus between split panes in the specified direction (if no pane in that direction, do nothing)
    - `open_file_vsplit` - Open a file in a vertically split pane
    - `open_file_hsplit` - Open a file in a horizontally split pane
- New command for opening file
    - `open_file_dwim` - Open file with "Do What I Mean" behavior: if there's a tab open with no splits, open the file in new tab, if there's a tab open with splits, open the file in current split.

### Bug Fixes

- Fix tab drop opening new window instead of moving tab when dropped within the same window
- Fix window focus changing the dimmed state of split panes
- Fix crashing on splitting with huge documents.
- Remove filepath hash to keep track of already opened files, instead use the file path directly which should fix many other issues related to file opening and session restore
- Fix session loading layout restoration to work with the new splits system
- Fix `open_file_dwim` not working properly in some cases
- Fix callback not being called after file open in some cases (due to async file opening)
- Fix panel and tab not showing file info properly on file single file open
- Hide scrollbars when the entire document is visible in the viewport
- Fix not using config zoom factor
- Fit incorrect zoom on file open
- Fix rendering bug when there's no value for DPR set in the config
- Fix TabWidget logo font
- Fix zoom clamp range

### Breaking Changes
- Removed `ui` table in config and moved all options to their respective sections
    - `[ui.command_palette]` -> `[command_palette]`
    - `[ui.scrollbars]` -> `[scrollbars]`
    - `[ui.statusbar]` -> `[statusbar]`
    - `[ui.tabs]` -> `[tabs]`
    - `[ui.outline]` -> `[outline]`
    - `[ui.search_highlight]` -> `[search_highlight]`
    - `[ui.llm_widget]` -> `[llm_widget]`
    - `[ui.overlays]` -> `[overlays]`

## 0.6.1 (2026-01-25) [Lektra Update]
#### Renamed project name from `dodo` to `lektra`

### Features
- Add support for other MuPDF compatible file types: EPUB, XPS, CBZ, MOBI, FB2, SVG
- New Commands
    - `tab_move_left`, `tab_move_right` - move tabs in the tabBar left/right
- History navigation improvements
    - Forward/next-location history navigation with `next_location`
    - Preserve link source/target locations so jump markers land correctly
- Add `--about` command line argument to show about dialog

### Bug Fixes
- Disable access to annotation mode when not in PDF file (for other file formats)
- Remove PDF word from the file properties window title
- Fix text selection context menu takes precedence over annotation highlights when both apply
- Fix scrollbar auto-hide timer ignoring configured hide timeout after mouse leave
- Fix recent files page restore to open the stored page without adding history entries

### Breaking Changes

- Remove `close_file` command as it was redundant with `tab_close` (which does the same thing)
- Rename `bar_position` to `location` in `[ui.tabs]`

## 0.6.0 (2026-01-21)

### Features

- Add ability to copy unformatted text (removes hyphenation and joins lines)
- Add delete annotations implementation when in `annot_select_mode`
- Increased rendering performance.
- Add `tutorial_file` command to show a tutorial PDF file
- Added `role.txt` system prompts for the LLM
- Implement LRU (Least Recently Used) cache for reduced memory usage
    - Respect `behavior.cache_pages` config option for this
- Add frame border around the overlay widgets
- Replace `setdpr` command with `set_dpr`. This command now opens a popup input dialog asking for the new Device Pixel Ratio (DPR) value.
- Drag-drop file handling
    - Hold `Shift` while dropping a file onto the main view to open in a new window
- Improved Startup Page
- `goto_page` command now registers current location for history navigation back to the page from where the command was called.

### Config options
- Page foreground and background color config option
    - `[colors]`
        - `page_foreground` (RGBA hex value)
        - `page_background` (RGBA hex value)
- Tab close commands `[keybindings]`
    - `tabs_close_left` - close all tabs to the left of the current tab
    - `tabs_close_right` - close all tabs to the right of the current tab
    - `tabs_close_others` - close all tabs except the current tab
- New options for tabs `[ui.tabs]`
    - Lazy loading `lazy_load` (bool) - loads only when switching to the tab (useful when loading lots of papers)
    - File path in tab `[ui.tabs]`
        - `full_path` - whether to show full path in the tab
- Overlay frame config `[ui.overlays]`
    - `border` - show border around overlay frames
    - `shadow` table
        - `enabled` - toggle shadow on overlay frames
        - `blur_radius` - shadow blur radius in pixels
        - `offset_x` - horizontal shadow offset
        - `offset_y` - vertical shadow offset
        - `opacity` - shadow opacity (0-255)

### Optimizations

- Set optimization flag and CacheMode for QGraphicsView
- Colors are now stored as packed RGBA ints and parsed from hex config values

### Breaking Changes

**NOTE**: You might have to change few things in the config

- Command `first_tab`, `last_tab` renamed to `tab_first`, `tab_last`
- Remove `Fit None` from the fit menu
- Moved `Auto Resize` checkbox to the view menu instead of fit menu

### Bug Fixes

- Fix startup page layout
- Fix orderless completion not working in the command palette
- Rename startup tab to `Startup Page`
- Fix double free in document cleanup
- Fix link hover cursor change
- Fix link navigation when target page is not yet rendered
- Hide the command palette before executing the command
- Fix command pallette showing only set keybound commands
- Fix tab close commands not working as expected
- Fix cursor not changing when hovering over link
- Fix right click context menu on tabs
- Command palette orderless matching consider underscore as literal when entered.
- Cancel page rendering request when starting to scroll
- Placeholder page items are just upscale pixmaps to reduce cpu and memory usage
- Render visible pages instead of just reloading single page when file changes in disk
- Don't cache `fz_stext_page` (very memory intensive)
- LLM Widget
    - Disable send button in the LLM widget when there's no query
    - Message when provider server is not found to be running
- Fix scroll commands not triggering scrollbar visibility (for auto_hide = true)
- Fix document not reloading even when `[behavior.auto_reload]` is set to true
- Hide searchbar when the search term is empty
- Fix loading default config when error is found in config
- Fix highlights search overlay hiding after selecting entry

## 0.5.6 (2026-01-16)

### Bug Fixes

- Fix dodo not compiling without synctex

## 0.5.5 (2026-01-15)

### Features

- Change color of selected annotations
- Allow editing popup annotations (also called text annotations)
- Visual feedback when hovering over popup annotation icons
- Statusbar config option
    - `[ui.statusbar]`
        - `visible` (bool): Show/Hide statusbar
        - `padding` (array of 4 ints): Padding around the statusbar (top, right, bottom, left)
        - `show_session_name` (bool): Show session name in statusbar
        - `file_name_only` (bool): Show only file name instead of full path
        - `show_file_info` (bool): Show file info (size, number of pages) in statusbar
        - `show_page_number` (bool): Show current page number in statusbar
        - `show_mode` (bool): Show current mode (e.g. selection mode) in statusbar
        - `show_progress` (bool): Show reading progress in statusbar
- Percentage progress indicator in statusbar

### Bug Fixes

- Fix rect annotation creation
- Fix popup annotation creation

## 0.5.4 (2026-01-12)

### Features

- **Command palette improvements**
    - Sort commands alphabetically
    - Right-align shortcuts and optionally hide them (`[ui.command_palette].show_shortcuts`)

- **Overlay scrollbars**: Scrollbars now appear as floating overlays that don't shift the layout
    - Auto-hide after configurable timeout (default 1500ms)
    - Scrollbars remain visible while dragging or hovering over them
    - Scrollbars flash on zoom in/out/reset
    - New config options in `[ui.scrollbars]`:
        - `auto_hide` (bool): Auto hide scrollbar when not in use
        - `size` (int): Scrollbar width/height in pixels (default: 12)
        - `hide_timeout` (int): Milliseconds before hiding after inactivity (default: 1500)

- **Detach from terminal** - By default dodo will now detach from the terminal when launched from a terminal. This can be disabled by using the `--foreground` command line argument.

- **Add LLM support \[OPTIONAL\]**
    - LLM (Large Language Model) integration is entirely optional and can be disabled completely from the code by the compile flag `ENABLE_LLM_SUPPORT`.
    - Integrate with local LLM models to provide AI-powered assistance
    - Config options:
        - `[llm]`
            - `enabled` (bool): Enable/Disable LLM assistance
            - `model_path` (string): Path to the local LLM model
            - `temperature` (float): Sampling temperature for response generation
            - `max_tokens` (int): Maximum tokens in the generated response

- **Region Selection context menu**
    - Right click context menu when in region selection mode
        - Copy text in region to clipboard
        - Copy region as image to clipboard
        - Save region as image to file
        - Open region as image externally


### Bug Fixes

- Fix scrollbar disappearing while actively dragging
- Fix scrollbar hiding when quickly changing scroll direction
- Fix scrollbar handle size not updating after zoom
- Add visual feedback to current keypress in the link hinting mode
- Hide non-matching link hints as keys are entered and dim the typed digits
- Fix config color parsing to treat 8-digit hex values as RGBA
- Add orderless, space-aware command palette search

## 0.5.3 (2026-01-09)


### Features


- **Cross-window tab drag and drop**: Tabs can now be dragged between windows or detached to create new windows.
- Change cursor when selecting or highlighting text
- Searchable text highlights
- Outline widget and Search Highlight widget types - "dialog", "side_panel", "overlay" (configurable in settings)
    - UI
        `[ui.outline]` - `type=<value>` where value = `dialog`, `side_panel`, `overlay`
        `[ui.search_highlight]` - `type=<value>` where value = `dialog`, `side_panel`, `overlay`
- Detection of non-link URL pdf object in the PDF and making them clickable links (optional, configurable in settings)
    - [ui.links]
        - `detect_urls` - Enable/Disable non-link URL detection and linkification
        - `url_regex` - Custom regex for URL detection (default is a standard URL regex)

- New options in `[behavior]`:
    - `cache_pages` (int): Maximum number of pages to keep cached per document. Default is `20`.
    - `always_open_in_new_window` (bool): If true, files will always open in a new window instead of a new tab. Default is `false`.



### Bug Fixes
- Remove stray return causing panel update issues
- Fix prompting for password protected documents
- Fix session loading not opening files properly - files now load correctly with their saved state (page, zoom, fit mode, invert color)
- Fix session page restoration using wrong page index (1-indexed vs 0-indexed)
- Fix early return in `openFileFinished` callback that prevented the callback from being executed for documents with outlines
- Fix context menu not showing at the right position
- Fix fit width not working properly in some cases
- Fix startup Page widget not respecting fit mode from config
- Fix scrolling to specific position and center it in the viewport
- Fix zoom changing the viewport position unexpectedly
- Show highlight search overlay properly
- Fix double memory free crash on exit when there's more than one tab
- Show information if no outline is present in the document instead of empty outline panel
- Fix crash when rendering link/annotation items from background threads

## 0.5.2 (2026-01-05)

- Add runtime layout switching
- Link hinting mode for keyboard link navigation
- Updated organized configuration settings (check config.toml)
- Fix first page and last page offset in LEFT_TO_RIGHT and TOP_TO_BOTTOM layouts
- Make scrollbar handle transparent to allow search hits marker visibility
- Show placeholder page when pages are loading
- Use queue for managing threads while rendering instead of spawning threads for each render request
- Make asynchronous to avoid UI blocking on large documents
- Add min and max zoom levels
- Add Link Keyboard hinting mode
- Show loading spinner when loading huge documents
- Add rotation support
- Fix annotation deleting
- Fix panel name modified status not updating properly
- Fix annotation select at point and rectangle selection
- Fix highlight annotation rendering issues
- Fix highlight annotation coordinate mismatch

### Bug Fixes

- Fix invert color not reloading already visible pages
- Fix LEFT_TO_RIGHT layout not showing vertical scrollbar
- Fix link clicking
- Fix context menu positioning


## 0.5.1

### Features
- Search hits marker on the scrollbar
- Config option to enable/disable search hits marker on scrollbar
    - UI
    `search_hits_on_scrollbar`
- Search is now smart case by default (i.e. case insensitive unless uppercase letters are used in the search query)
- Search Bar improvements
    - Show only icons and not text in the search bar buttons
- Close file in tab
- Preload next and previous pages for faster navigation (configurable in settings)
    - Rendering
        `preload_adjacent_pages`
        `num_preloaded_pages`
- Layouts
    - Single Page
    - Left to Right
    - Top to Bottom
- Config option to set default layout on file open
    - UI
        `layout` - values: `single`, `left-to-right`, `top-to-bottom`

### Bug Fixes

- Click on links not working properly in some cases
- Fix navigation from menu
- Fix synctex to work with new rendering system
- Significantly improved rendering performance by optimizing memory copying from MuPDF to Qt
- Fix go back history not working properly
- Single page layout issues
    - Link item deletion
    - Page navigation
- History navigation issues
## 0.5.0

### Features
- Switch from single view rendering to tile based rendering like sane PDF viewers
- Huge rewrite of the rendering system
    - Asynchronous rendering
    - Improved performance


### Bug Fixes
- Fix annotation rendering issues
- Fix annotation position issues on zoom and pan

## 0.4.3
- Zoom render debounce to improve performance
- Make fit window, fit width, fit height work properly with the new debounce logic

## 0.4.2
- Add popup annotation menu item
- Edit last pages widget disable when no entries exist
- Don't render highlight annotations as it's done by MuPDF
- Merge highlight annotations on overlapping areas


## 0.4.1 (2025-12-16)
- Remove padding around the document view
- Fix installation script
- Fix build issues
- Fix .desktop file installation
- Fix skinny statusbar
- Fix panel file name display (absolute vs relative path)
- Fix session file overwriting without prompt
- Fix session path to file
- Add session button to panel
- Fix session button label
- Fix synctex not working after reloading file
- Update session files if in session on application exit
- Fix loading session opening second window on launch

## 0.4.0

- Implement document reloading on external changes
- Remove command bar
- Implement clean search bar UI

## 0.3.1

### Features

- Undo/Redo support for annotations
    - Rect annotations
    - Text highlight annotations
    - Delete annotations
- Multi-click text selection (double, triple, quadruple click for word, line, paragraph)
- Page rotation (clockwise and counter-clockwise)
- Editable page number in panel (click to edit and navigate)
- Tab navigation keybindings (tab_next, tab_prev, tab1-tab9)
- Config options:
    - Behavior
        - `undo_limit` - Maximum number of undo operations to keep

### Bug Fixes

- Jump marker fading animation fix
- Fix unsaved changes being asked multiple times
- Centralized unsaved handling

## 0.3.0

### Features

- Fix copy text popup when no text is selected
- Wonky selection handling
- Fix scaling problem in single monitor systems
- Multi-monitor user defined scaling support
- Region select mode
    - Copy text from selected region to clipboard
    - Copy selected region as image to clipboard
    - Save selected region as jpeg/png etc. image
    - Open selected region externally
- Image right click context menu
    - Copy image to clipboard
    - Save image as jpeg/png/psd
    - Open image externally
- Display Pixel Ratio user config option (fix blurry text on high DPI screens)
- Outline widget as a sidebar option
- Outline widget page numbers displayed properly
- Outline hierarchy search support
- Config options:
    - UI
        - `outline_as_side_panel`
        - `outline_panel_width`
        - `link_hint_size`
    - Rendering
        - `dpr`
- Popup annotations improved

### Bug Fixes

- Fix buggy selection behavior after clicking
- Fix blurry text on high DPI screens
- Fix popup annotation not deleting properly

## 0.2.4

- Fix drag and drop not opening files
- Popup Annotation support
- Page navigation menu disable unintended buttons

## 0.2.3

- Fix startup tab on launch with files
- Vim-like search in commandbar
- Goto page from commandbar
- Fix goto page
- Fix link clicking mouse release event
- Fix recent files addition
- Fix panel and other actions updating on tab switching

## 0.2.2

- Tabs support
- Sessions support

## 0.2.1

- Bug fixes

## 0.2.0

- Page visit history
- Link visit
    - http/https links
    - Page links
    - XYZ links
- Browse links implemented (URL)
- Basic rectangle annotations
- Search
- Table of Contents
- File properties
- Keyboard link navigation


## 0.1.0

- Render
- Navigation
- Panel
