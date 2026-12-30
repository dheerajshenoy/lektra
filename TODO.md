# TODO

## This is a list of features and improvements that I want to implement in the future. The list is not exhaustive and is subject to change based on user feedback and my own priorities.

## HIGH PRIORITY

- [ ] Clickable DOI
- [ ] Implement an MCP for lektra
- [ ] Version diffing
- [ ] Auto-reload discards unsaved annotations when the file changes on disk (`DocumentView::onFileReloadRequested`, `Model::reloadDocument`). Ask first when the document is modified. The undo stack is not cleared either, so old undo steps then refer to objects of the new file.
- [ ] `relayoutForViewport` (EPUB and other reflowable formats, `Reflow.cpp`) is not waited for on close, reload or destruction, so it can use a freed document. Its result is also applied without checking that the same document is still open, so an old page count can end up on a new file. `fz_layout_document` cannot be interrupted. Measure how long it takes on a large EPUB first, then either:
    + Wait for it: track it with `Model::trackWork`, and ignore the result if the document changed meanwhile. Small change, but closing a large book during a layout pauses until it is done. Preferred if the pause is short.
    + Let it finish in the background: the layout keeps its own reference to the document (`fz_keep_document`). Closing never pauses, but the document is then freed later, on another thread.
- [ ] The crash handler has no alternate signal stack, so stack overflows are not reported; `backtrace()` is also not guaranteed safe there. It exits with `_exit(1)`, so no core dump is made.
- [ ] Limit the page cache by bytes rather than page count.
- [ ] Render ahead in the scroll direction instead of a fixed 3x3 window area, which is large on 4K screens.
- [ ] Try link-time optimisation for release builds.
- [ ] CAD Engineering drawing line width support
- [ ] Search options: whole word, ignore accents, match across line breaks and hyphens

### Data loss and wrong actions

- [x] Tabs that were never loaded (`tabs.lazy_load`) are lost. They have no `DocumentContainer`, so `sessionToJson` and `saveTabsAsSession` skip them, and `moveTabsToNewWindow` and `mergeTabsAsSplits` close them without opening them again (`tabFilePaths` returns nothing for them).
- [x] Cancelling a dialog still acts: `LoadSession` loads the first session, `GotoMark` jumps to the first mark and `DeleteMark` deletes it. `QInputDialog::getItem` returns the current item on cancel, so `ok` must be checked. Cancelling `SetMark` or `SetDPR` shows an error.
- [x] Write bookmarks when they change. They are only saved in `closeEvent`, so a crash loses them.
- [x] Several windows (separate processes) overwrite each other's recent files, bookmarks and command usage, as each loads the file once and rewrites it whole. Lock and merge on write. `command_usage.json` is also not written atomically.
- [x] Do not tie the saved reading position to the recent files list: with `num_recent_files = 10`, the 11th file loses its page.
- [x] Encrypting asks for the password only once and then rewrites the file in place, so a typo locks the user out. Ask twice. Decrypting should say that the password was wrong instead of just asking again.
- [x] Auto-reload gives up after about 1.5 s with a modal box, and the file may then no longer be watched, so a longer LaTeX build ends auto-reload. Keep watching (also the folder), and show a notice instead of a box.

### Bugs

- [ ] Views in background tabs drive the shared status bar and search bar (`initTabConnections`: page number, mode, narrow, colour, search count and index). Clicking the mode in the status bar changes the mode of every open document. Only the current view should be connected.
- [ ] The search bar does not follow the current tab, so its text and count can belong to another document.
- [ ] Jumping to a global mark in another tab does not switch to that tab, and renames the visible tab to the other file (`gotoMarkIn`, `setCurrentDocumentView`).
- [ ] `OpenContainingFolder` uses `fileName()` (no folder), so it opens the working directory. Use `filePath()` and `QUrl::fromLocalFile`.
- [ ] `behavior.open_last_visited` does nothing: its only call is inside the branch for files given on the command line, after it is set to false.
- [ ] `ToggleNoneMode` turns on visual line mode.
- [ ] `window.title_format` is not applied to the main window.
- [ ] Search hits are not cleared or searched again after a reload, so they can point to the wrong places.
- [ ] Searching a narrowed page range misses pages that are not loaded (`filterHitsToNarrow` needs the page item; use the page size from the layout).
- [ ] `search`, `search_regex`, `search_below` and `search_above` only use their first word. Commands from the CLI and IPC have no quoting, so an argument cannot contain a space or `;`.
- [ ] `search_regex` turns the regex button on, and `search` never turns it off.
- [ ] A match over several lines is highlighted as one large box. Keep one quad per line.
- [ ] "Change Color" for selected annotations cannot be undone, and reads the old colour from the current page rather than the annotation's page. Use `AnnotColorCommand` in an undo macro.
- [ ] Moving to a screen with another scale only updates the current view; other tabs and splits stay blurry or oversized (`handleScreenChange`).
- [ ] SyncTeX replaces every `~` in a path with the home folder, not only a leading one. Forward search failures are only logged; show them.
- [ ] Temporary PNG files from dragging an image out, or opening a region in a viewer, are never deleted.

### Performance and memory

- [ ] Every open document has its own MuPDF store of up to 256 MB (`behavior.mupdf_store_size`), and `tabs.sleep_after` is off by default. Use one budget for all documents, or shrink the stores of hidden tabs.
- [ ] Take slow work off the GUI thread: `reloadDocument` (opens the file, decodes images), `generateOutline` (reads the text of every page), file type detection in `openAsync` (slow on network folders), and listing folders in the file picker.
- [ ] Search from the current page outwards instead of from page 1, so the first hit shows sooner in large documents.

## MEDIUM PRIORITY

- [ ] Dynamic Modal Input Engine
    + View:bind_key handles static keymaps, but full modal keybinding state transitions are missing.
    + Missing APIs: `lektra.input.create_mode(mode_name, keymap_table)`
    + `lektra.input.enter_mode(mode_name)`
    + `lektra.input.exit_mode()`
    + Use Case: Entering custom sub-modes (e.g., an "Annotation Mode" where h highlights, u underlines, and d deletes the target under cursor, or a Leader-key chord system like <Leader>f).
- [ ] Annotation save as temp file and auto-save on exit
- [ ] Macros
- [ ] Multi-Document / Workspace Search
    + Search every open document at once and show the hits in a picker (file, page, snippet).
    + Walk each tab's `DocumentContainer::getAllViews()`: a tab can hold several splits, each its own `DocumentView` and `Model`. Search each distinct `filePath()` once, so two splits of the same file don't give duplicate hits.
    + Search through the models directly (`Model::search`) so no tab's own search highlights are touched. A tab that was never loaded (`tabs.lazy_load`) needs a temporary headless `Model`.
    + `Model::SearchHit` has no text; add a snippet around each match.
    + New `GlobalSearchPicker` (like `HighlightSearchPicker`), results streaming in per document, cancelled on a new query. Accepting a row goes to the focused split if it shows that file, else the first split with it, else loads the tab.
    + `search_all` command and a Lua `lektra.search.all(query, opts)`. Start with open tabs; a folder scope can follow.
    + Skip password-protected files and say so; skip reflow views at first.
- [ ] Count prefixes and repeat: `5j`, `3<C-d>`, and `.` to repeat the last action
- [ ] Text hints: label words or lines like link hints, to select, yank or start caret mode there
- [ ] CLI / headless control: run commands or Lua in a running instance (e.g. `lektra --eval '...'`), for shell, window manager and editor integration
- [ ] Per-document persistent state: zoom, fit mode, narrowed region, layout and marks saved per file
- [ ] More Lua events: `OnAnnotationChanged` (edits, not just add/remove), `OnKeyPressed`
- [ ] Command pipelines: chain commands in one binding or at the command prompt (e.g. `zoom_set 150; page_goto 1`)
- [ ] Zotero Integration & Reference Inspection
- LLM View
    - [ ] File attachment
    - [ ] Summarization — when history exceeds a threshold, ask the model to summarize the conversation and replace old messages with the summary

- [ ] Pin Tabs
- [ ] Duplicating a tab keep the page, zoom and scroll position of the original tab.
- [ ] OCR for scanned pages
- [ ] Encryption dialog with owner password and permissions
- [ ] Toggle PDF layers (optional content)
- [ ] Validate digital signatures, not just list them

### Reading and searching

- [ ] Incremental search: show hits while typing, and return to the old position on Escape
- [ ] Keep the search history between runs, without duplicates, and start from the newest entry each time
- [ ] Show "No matches", "page out of range", "no outline" and similar notices in the message bar instead of modal boxes. Let a key dismiss a message, and drop old ones when several queue up.
- [ ] Turn the page when scrolling past its edge in single page layout
- [ ] Smooth scrolling (optional), and kinetic scrolling on touchscreens
- [ ] Copy selected text to the primary selection on X11 and Wayland (middle-click paste)
- [ ] Accept percentages in the zoom dialog, over the full 1% to 10000% range (now factors 0.1 to 10)
- [ ] Raise the default `behavior.page_history_limit`: 5 jumps is little when following references
- [ ] Keep the screen on in presentation mode
- [ ] Export highlights and comments as Markdown or plain text, with page numbers, to a path given as argument (now JSON only)

### Tabs, windows and sessions

- [ ] Remember window size, position and dock layout
- [ ] Switch to the tab that already shows a file instead of opening it again (option). `findOpenView` already exists.
- [ ] Reopen closed tabs in order, with page and zoom. `reopen_last_closed_file` now takes the newest recent file, which may still be open.
- [ ] More in the tab context menu: copy path, open folder, reload, duplicate, close others, close to the right
- [ ] Mark tabs with unsaved changes
- [ ] Sessions: save them regularly so they survive a crash, store the active tab, load tabs lazily, and set the session name when loading into the current window
- [ ] Moving tabs to a new window or merging them as splits should keep page, zoom and rotation
- [ ] Raise the window on Wayland when a file is opened from outside (activation token)

### Files

- [ ] Start the file picker in the folder of the current document, and hide hidden and unsupported files by default
- [ ] "Save As" should suggest the current path and go on with the new file. `file_save_as` should accept a path.
- [ ] "Open in new window" should offer all supported formats and open every chosen file
- [ ] Startup page: open the selected file with Enter, and treat the search text as plain text rather than a regular expression
- [ ] Print DjVu documents

### Privacy

- [ ] Allow the LLM API key to come from an environment variable or a command, not only as plain text in the config
- [ ] Ask before the first update check. `updates.check` is on by default and contacts GitHub at startup.
- [ ] Do not show the donation dialog on the very first start

## LOW PRIORITY

- [ ] Reading statistics (time per document, pages read) exposed to Lua, e.g. for status bar widgets
- [ ] Your reading position is saved as a chapter bookmark, so it survives font-size changes. (For reflowable documents, the bookmark is anchored to the chapter and a y-fraction of the chapter's height, so it survives font-size changes. For fixed-layout documents, the bookmark is anchored to the page number.)
- [ ] Use `djvudec` for DjVu rendering (https://github.com/kjk/djvudec)
- [ ] Citation preview for plain-text references
- [ ] Bookmarks/history/sessions store raw `PageLocation{pageno,x,y}` (`include/PageLocation.hpp`), which an EPUB/reflowable-document relayout invalidates. Short-term (already shipped alongside reflow): clamp to new page count on load (approximately right page, not exact position). Real fix — anchoring EPUB bookmarks to `(chapter, uri-fragment, y-fraction)` like the outline now does (see `Model::resolveOutlineNode`) — is a `PageLocation`/`BookmarkManager` schema change and belongs in its own follow-up.
- [ ] HDR / high bit depth image support: `rendering.hdr` config option, 16-bit decode (JXL, PNG, TIFF) into `QImage::Format_RGBA64` with its `QColorSpace`, and a wide-gamut/HDR `QSurfaceFormat` (scRGB or Rec.2020 PQ) on the OpenGL backend. Needs `Model::renderImage` checked to keep 16-bit through transform/scale, and real HDR output only works where the platform/compositor supports it.
- [ ] EPUB/reflowable documents render as discrete book-like pages instead of a genuinely continuous flow (unlike mupdf). Root cause: `fz_layout_document(w, h, em)` chops each chapter's continuous flowed content into pages by dividing total flow height by `h` (`epub-doc.c`'s `ceilf(layout.b / page_h)`) — Lektra always passes a physical-page-sized `h` (`Model::layoutHeightPts()`), so every chapter gets fragmented into many short pages with hard breaks; `layout.spacing = 0` only hides the gap between items, it doesn't remove the underlying pagination. Fix: pass a much larger `h` for reflowable documents so each chapter becomes one continuous page. Tradeoff to resolve first: a chapter then renders as one potentially very tall bitmap — the existing viewport-clipped rendering (0.7.5) only applies above 2.5x zoom, so it may need extending to cover this case (or the height capped at some large-but-bounded value as a middle ground) to avoid rendering a whole long chapter in one shot at normal zoom.
- [ ] Add CI: build on Linux and Windows, run the config schema test and `tests/pixmap_post_test.cpp`.
- [ ] Add tests for saving, encryption, search and annotations, including corrupt, repaired and CMYK files, and run them with ASan and TSan.
- [ ] Add one RAII-safe wrapper for "lock, `fz_try`, catch" and use it everywhere.
- [ ] Read aloud (text-to-speech)
- [ ] Fill in PDF forms

### Code design

- [ ] Rename the split functions so they match the commands: `split_horizontal` calls `VSplit` and `split_vertical` calls `HSplit`
- [ ] `openFileSplitHelper` can throw while its callers are `noexcept`, which ends the program. Return an error instead.
- [ ] Put repeated code in one place: creating the outline picker (3 times), finding the link under the cursor (3 times in `Links.cpp`), the "not a PDF" check in every annotation toggle, and parsing arguments for CLI and IPC
- [ ] Remove includes left over from splitting up the large files; many are unused or repeated
- [ ] Move the DjVu code out of `PageCache.cpp` into its own file
- [ ] Remove dead code: the "doc" role in `closeTabNow`, `openInExplorerForIndex`
- [ ] Ship debug information separately. Release builds use `-g`, and most of the 220 MB binary is debug sections; the crash reports need the symbols kept somewhere.
- [ ] Translate the remaining fixed strings (startup page, document properties, "Save As" title)
- [ ] Set accessible names on widgets that only show an icon
- [ ] Read CBR and CB7 pages on demand instead of keeping the whole archive in memory
