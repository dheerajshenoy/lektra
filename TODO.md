# TODO

## This is a list of features and improvements that I want to implement in the future. The list is not exhaustive and is subject to change based on user feedback and my own priorities.

## HIGH PRIORITY

- [ ] Clickable DOI
- [ ] Implement an MCP for lektra
- [ ] Version diffing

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
- [x] Telescope / FZF-style Fuzzy Text Search Across Document
- [ ] Zotero Integration & Reference Inspection
- LLM View
    - [x] Chat History
    - [x] Image attachment
    - [ ] File attachment
    - [x] Lua code block syntax highlighting
    - [x] Lua API code block execution
    - [x] latex math rendering
    - [x] `llm_view.max_history_messages` — sliding window: only send the last N message pairs to the model, drop oldest beyond that
    - [ ] Summarization — when history exceeds a threshold, ask the model to summarize the conversation and replace old messages with the summary
    - [x] `llm_view.extra_body` passthrough for Ollama options (e.g. `{ options = { num_ctx = 8192 } }`) to increase local model context window beyond the 2048 default

- [ ] Make tab sizes fixed while closing tabs rapidly (like Chrome) instead of shrinking them to fit
- [ ] Pin Tabs
- [ ] Duplicating a tab keeps the page, zoom and scroll position of the original tab.
- [ ] Slow render of pages that draw one huge image many times (e.g. `Single Frequency CMB Foreground Removal with Inter-scale Machine Learning.pdf`, page 18: a grid of 30 panels cut from one 10437x4584 image takes ~1.7 s to render, and again on every zoom change)
    + Cause: MuPDF decodes only the clipped part of the image for each draw and caches each tile under its own key, so the 30 draws share nothing and the 3.5 MB stream is inflated about 30 times (~90% of the time is zlib inflate; ICC, store size and the zlib version make no difference).
    + Plan: before each `fz_run_display_list` that draws a page (`Model::render*` in `src/model/Render.cpp`), run the display list through a small device that handles only `fill_image`; for each image of 4 Mpx or more call `fz_get_pixmap_from_image(ctx, image, NULL, &ctm, ...)` once and drop the pixmap, so MuPDF has a whole-image tile in its store that every draw of that image then uses. Only when the image is shown at half its size or smaller (otherwise it would decode the whole 143 MB image).
    + In a standalone MuPDF test this took the page from ~1.7 s to 0.76 s the first time and 0.16-0.38 s on later zoom changes. Still to check in the app: the real pipeline (display lists, viewport-clipped tiles at high zoom), memory use, and why the first render is still ~0.8 s (probably panels with slightly different transforms getting different cache keys).

## LOW PRIORITY

- [ ] Reading statistics (time per document, pages read) exposed to Lua, e.g. for status bar widgets
- [ ] Your reading position is saved as a chapter bookmark, so it survives font-size changes. (For reflowable documents, the bookmark is anchored to the chapter and a y-fraction of the chapter's height, so it survives font-size changes. For fixed-layout documents, the bookmark is anchored to the page number.)
- [ ] Clickable Plain text DOIs in PDF text
- [ ] Use `djvudec` for DjVu rendering (https://github.com/kjk/djvudec)
- [ ] Citation preview for plain-text references
- [ ] Bookmarks/history/sessions store raw `PageLocation{pageno,x,y}` (`include/PageLocation.hpp`), which an EPUB/reflowable-document relayout invalidates. Short-term (already shipped alongside reflow): clamp to new page count on load (approximately right page, not exact position). Real fix — anchoring EPUB bookmarks to `(chapter, uri-fragment, y-fraction)` like the outline now does (see `Model::resolveOutlineNode`) — is a `PageLocation`/`BookmarkManager` schema change and belongs in its own follow-up.
- [ ] HDR / high bit depth image support: `rendering.hdr` config option, 16-bit decode (JXL, PNG, TIFF) into `QImage::Format_RGBA64` with its `QColorSpace`, and a wide-gamut/HDR `QSurfaceFormat` (scRGB or Rec.2020 PQ) on the OpenGL backend. Needs `Model::renderImage` checked to keep 16-bit through transform/scale, and real HDR output only works where the platform/compositor supports it.
- [ ] Add support for embedded files in PDFs
- [ ] EPUB/reflowable documents render as discrete book-like pages instead of a genuinely continuous flow (unlike mupdf). Root cause: `fz_layout_document(w, h, em)` chops each chapter's continuous flowed content into pages by dividing total flow height by `h` (`epub-doc.c`'s `ceilf(layout.b / page_h)`) — Lektra always passes a physical-page-sized `h` (`Model::layoutHeightPts()`), so every chapter gets fragmented into many short pages with hard breaks; `layout.spacing = 0` only hides the gap between items, it doesn't remove the underlying pagination. Fix: pass a much larger `h` for reflowable documents so each chapter becomes one continuous page. Tradeoff to resolve first: a chapter then renders as one potentially very tall bitmap — the existing viewport-clipped rendering (0.7.5) only applies above 2.5x zoom, so it may need extending to cover this case (or the height capped at some large-but-bounded value as a middle ground) to avoid rendering a whole long chapter in one shot at normal zoom.

### Bugs: data loss

- [ ] Auto-reload discards unsaved annotations when the file changes on disk (`DocumentView::onFileReloadRequested`, `Model::reloadDocument`). Ask first when the document is modified. The undo stack is not cleared either, so old undo steps then refer to objects of the new file.

### Bugs: saving and encryption

- [ ] Encrypting a document always fails but reports success. `encrypt()` calls `SaveChanges()`, which forces an incremental save, and MuPDF refuses to change encryption incrementally. The setting stays in `m_pdf_write_options`, so later saves fail too.
    + `owner_password`, `perm_flags` and `enc_level` of `EncryptInfo` are ignored; the owner password is set to the user password.
- [ ] `DecryptDocument` passes the password as Latin-1, so passwords with other characters are rejected (`Connections.cpp:1201`). `decrypt()` also writes without holding `m_doc_mutex`.

### Bugs: hangs and crashes

- [ ] `relayoutForViewport` (EPUB and other reflowable formats, `Reflow.cpp`) is not waited for on close, reload or destruction, so it can use a freed document. Its result is also applied without checking that the same document is still open, so an old page count can end up on a new file. `fz_layout_document` cannot be interrupted. Measure how long it takes on a large EPUB first, then either:
    + Wait for it: track it with `Model::trackWork`, and ignore the result if the document changed meanwhile. Small change, but closing a large book during a layout pauses until it is done. Preferred if the pause is short.
    + Let it finish in the background: the layout keeps its own reference to the document (`fz_keep_document`). Closing never pauses, but the document is then freed later, on another thread.
- [ ] The crash handler has no alternate signal stack, so stack overflows are not reported; `backtrace()` is also not guaranteed safe there. It exits with `_exit(1)`, so no core dump is made.

### Bugs: wrong behaviour

- [ ] Selections stop at 1024 quads without saying so.
- [ ] LLM streaming: responses using `\r\n\r\n` separators never stream, a last event without a blank line is lost, and requests have no timeout (`src/llm/HTTPClient.cpp`).
- [ ] Lua sandbox: it accepts precompiled bytecode, and scripts can modify the real nested `lektra.*` tables because only the top level is copied.
- [ ] Windows: paths with non-ANSI characters fail when detaching and in the crash handler (`CreateProcessA`).
- [ ] Remove the leftover `LEKTRA_T` self-test, which adds annotations to the open document (`Connections.cpp:281`, `Links.cpp:1787`).

### Performance and efficiency

- [ ] The page backdrop is rendered on the GUI thread, so slow pages stutter (`updatePageBackdrop`).
- [ ] Trim margins runs every page of the document on the GUI thread to find its content box, and turns off viewport clipping, so deep zoom renders whole pages. Compute boxes in the background, nearest pages first.
- [ ] Searching or starting caret mode in a scanned document freezes the window while every page is checked for text (`hasTextLayer`).
- [ ] Inverted colours with images kept: the whole page is drawn again for each image, and cannot be cancelled (`Render.cpp:504`). Merge the areas and pass the cookie.
- [ ] Only the first page is measured at open, so documents with mixed page sizes shift while scrolling. Measure the rest in the background.
- [ ] Search and grep copy every page's characters (36 bytes each); share them instead. Evicting a page also drops its text, so repeated searches extract it again. Grep uses one thread.
- [ ] URL detection runs again after every render, including zoom steps. Cache the result per page.
- [ ] DjVu renders the full page at every zoom (up to 2 GB) and clears its cache; add partial rendering and keep decoded pages.
- [ ] Limit the page cache by bytes rather than page count.
- [ ] Render ahead in the scroll direction instead of a fixed 3x3 window area, which is large on 4K screens.
- [ ] Try 32-bit images for pages: `RGB888` may be converted on every paint. Measure first.
- [ ] Load SyncTeX data on the first jump instead of at open.
- [ ] Move page export, writer export and signature lookup off the GUI thread, with progress and cancel.
- [ ] The recent files store resolves every stored path on each update, which is slow with network mounts.
- [ ] Opening a plain image loads djvulibre first (`getFileType`); animated JXL files are decoded twice.
- [ ] Try link-time optimisation for release builds.

### Maintainability

- [ ] Add CI: build on Linux and Windows, run the config schema test and `tests/pixmap_post_test.cpp`.
- [ ] Add tests for saving, encryption, search and annotations, including corrupt, repaired and CMYK files, and run them with ASan and TSan.
- [ ] Add one RAII-safe wrapper for "lock, `fz_try`, catch" and use it everywhere.
- [ ] Share the DjVu loader (three copies: `Model.cpp`, `PageCache.cpp`, `Lifecycle.cpp`) and the duplicated colour, transform and selection helpers.

### Feature ideas

- [ ] Fill in PDF forms
- [ ] Page operations: reorder, delete, extract, merge
- [ ] Search options: whole word, ignore accents, match across line breaks and hyphens
- [ ] Encryption dialog with owner password and permissions
- [ ] DjVu text search and selection
- [ ] Toggle PDF layers (optional content)
- [ ] OCR for scanned pages
- [ ] Validate digital signatures, not just list them
- [ ] Re-render SVGs at each zoom so they stay sharp
- [ ] Read aloud (text-to-speech)
