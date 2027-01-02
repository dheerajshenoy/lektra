# TODO

Things I want to add or fix, in no fixed order.

## HIGH PRIORITY

- [ ] Clickable DOI
- [ ] Implement an MCP for lektra
- [ ] Version diffing
- [ ] Auto-reload discards unsaved annotations when the file changes on disk (`DocumentView::onFileReloadRequested`, `Model::reloadDocument`). Ask first when the document is modified. The undo stack is not cleared either, so old undo steps then refer to objects of the new file.
- [ ] `relayoutForViewport` (EPUB and other reflowable formats, `Reflow.cpp`) is not waited for on close, reload or destruction, so it can use a freed document. Its result is also applied without checking that the same document is still open, so an old page count can end up on a new file. `fz_layout_document` cannot be interrupted. Measure how long it takes on a large EPUB first, then either:
    + Wait for it (`Model::trackWork`) and drop the result if the document changed. Small change, but closing a large book during a layout pauses. Preferred if the pause is short.
    + Let it finish in the background with its own reference (`fz_keep_document`). Never pauses, but the document is freed later, on another thread.
- [ ] The crash handler has no alternate signal stack, so stack overflows are not reported; `backtrace()` is also not guaranteed safe there. It exits with `_exit(1)`, so no core dump is made.
- [ ] Limit the page cache by bytes rather than page count.
- [ ] Render ahead in the scroll direction instead of a fixed 3x3 window area, which is large on 4K screens.
- [ ] Try link-time optimisation for release builds.
- [ ] CAD Engineering drawing line width support
- [ ] Search options: whole word, ignore accents, match across line breaks and hyphens

### Bugs

- [ ] Searching a narrowed page range misses pages that are not loaded (`filterHitsToNarrow` needs the page item; use the page size from the layout).
- [ ] "Change Color" for selected annotations cannot be undone, and reads the old colour from the current page rather than the annotation's page. Use `AnnotColorCommand` in an undo macro.

### Performance and memory

- [ ] Every open document has its own MuPDF store of up to 256 MB (`behavior.mupdf_store_size`), and `tabs.sleep_after` is off by default. Use one budget for all documents, or shrink the stores of hidden tabs.
- [x] Take the last file access off the GUI thread: opening the SyncTeX file (`initSynctex`) and checking the file before a reload (`tryReloadLater`) still hold up the window on a slow network folder.
- [ ] Render only the visible part of large pages sooner. Pages up to 16 megapixels (`MAX_FULL_PAGE_PIXELS`, `Render.cpp`) are drawn whole, e.g. a 2927x5191 DjVu page at about 2x zoom. Check that scrolling while zoomed in does not get worse, as the rest then has to be rendered on the way.
- [ ] Read the text for a search on several threads. `Model::search` reads the pages one after the other (`textCharsForPage`) and only the matching is parallel; reading takes nearly all of the time in a large PDF. MuPDF needs `m_doc_mutex` for a document, so this needs several open copies of it, or display lists built under the lock and turned into text outside it.
- [ ] Search from the current page outwards instead of from page 1, so the first hit shows sooner in large documents.
- [ ] Defer full-resolution image extraction in `drag_image_out` (`GraphicsView.cpp`, `Model::imageAt`). A left-click synchronously replays the display list twice on the GUI thread and rasterizes the image at native pixel size before a drag starts; defer rasterization until drag threshold is crossed.
- [ ] Reuse a single `thread_local` (or per-device) `fz_stroke_state` in `text_weight::fill_text` (`Render.cpp`) instead of calling `fz_new_stroke_state` / `fz_drop_stroke_state` on every `fill_text` call.
- [ ] Cache shared-image detection in `PageCacheEntry` during `buildPageCache` instead of running `preload_shared_images` (`Render.cpp`) as an extra display-list replay on every render, `renderPtsRegion`, and `renderPageForPrint`.
- [x] Combine rotation, flip, and scale into a single transform pass in `Model::requestImageRender` (`Render.cpp`), instead of calling `.transformed(...).scaled(...)`. Use `FastTransformation` / `flipped()` for exact 90/180/270° rotations and flips in `orientImage`.
- [ ] Reuse the fused `pixmap_post` LUT pass in `renderPtsRegion` and `imageAt` (`Render.cpp`) instead of separate `fz_tint_pixmap`, `fz_invert_pixmap`, and `applyHighContrastSamples` passes, and render directly into caller-owned memory in `renderPtsRegion` to avoid `.copy()`.
- [ ] Fuse `tintQImageRGB` (replacing per-pixel `/ 255` division) and `applyHighContrastQImage` into a single 3x256 LUT pass in `DjVu.cpp`.
- [ ] Hoist `QRegularExpression` out of `DjvuTextReader::text()` (`DjVu.cpp`) so it is not recompiled on every text node, and use `appendRune` + `reserve()` in `getTextInPage` for DjVu (`Text.cpp`) instead of `QString::fromUcs4(&rune, 1)` per rune.
- [ ] Release `m_doc_mutex` before calling `applyDjvuColors(image)` in `renderDjvuPage` (`DjVu.cpp`) so per-pixel color post-processing does not block page decoding and text extraction.
- [ ] Reuse per-worker cloned `fz_context*` instances across band renders (`Render.cpp`, `renderPageWithExtrasAsync`), and evaluate raising `kMinBandPixels` or skipping banding for vector-heavy pages where full display-list replay per band adds overhead.
- [ ] Replace unconditional 200 µs per-page sleeps in `measurePagesAsync` (`PageCache.cpp`), `checkTextLayer`, and `findTextPage` (`Text.cpp`) with batching or contention-aware yielding so large PDFs do not incur hundreds of ms of artificial delay.
- [ ] Binary-search the spread row index in `DocumentView::getVisiblePages()` for `BOOK` layout (`Rendering.cpp`), matching `GRID`, instead of scanning linearly from page 0.
- [ ] Replace `QPainterPath::subtracted()` in `Minimap::paintEvent` (`Minimap.cpp`) with four `fillRect()` strips (top, bottom, left, right) around the viewport rectangle to avoid path allocations on every scroll/drag frame.
- [ ] Speed up `Model::searchHelper` (`Text.cpp`): avoid the naive O(N*M) nested loop with per-character `charEqual()` (e.g., fold the pattern once and use a skip-table search or cached lowercase flat string).
- [ ] Avoid unconditional `chars.shrink_to_fit()` after `chars.reserve(4096)` in `Model::textCharsForPage` (`Text.cpp`), which forces a reallocation and copy on every page under 4096 characters; only shrink when capacity is significantly larger than size.
- [ ] Optimize `LRUCache` (`LRUCache.hpp`): eliminate double hashing in `put()` (use `emplace` directly) and the extra lookup in `evict()` (store the map iterator in the list node), or consider a flat index structure for small capacities.
- [ ] Replace `std::set<int>` with a sorted `std::vector<int>` for `m_visible_pages_cache` (`Rendering.cpp`), and avoid repeated `line_length(line)` linked-list walks in `find_closest_in_page` / `find_closest_in_line` (`Text.cpp`).

## MEDIUM PRIORITY

- [ ] Compare two splits: pixel diff, onion skin or wipe, on top of `sync_view_all`
- [ ] Reading ruler: a horizontal guide, or dim everything but the current line or paragraph
- [ ] Show and hide PDF layers (optional content groups)
- [ ] Book layout: option to pair pages without a separate cover. Page 0 is always a cover now.
- [ ] Right-to-left page order for manga and Arabic/Hebrew books, for the spreads and for `page_next`/`page_prev`
- [ ] Page labels (iv, xii, A-1) in the statusbar and `page_goto`, from `fz_page_label`
- [ ] HEIC, AVIF and camera RAW (DNG, CR2, NEF, ARW)
- [ ] ICC profiles: convert images to the color space of the display. `decodeMuPdfImage` uses `fz_default_color_params`, and `QImageReader` images are not converted.
- [ ] Checkerboard behind transparent images
- [ ] Images with several pages or sizes (TIFF, ICO)
- [ ] Custom key modes from Lua: `lektra.input.create_mode(name, keymap)`, `enter_mode(name)`, `exit_mode()`. E.g. an annotation mode with `h` to highlight and `u` to underline, or a leader key.
- [ ] Annotation save as temp file and auto-save on exit
- [ ] Macros
- [ ] Search all open documents, hits in a picker (file, page, snippet)
    + Go through `DocumentContainer::getAllViews()` of each tab, and search each `filePath()` only once
    + Use `Model::search` directly so the highlights of the tabs stay as they are. Tabs not loaded yet (`tabs.lazy_load`) need a temporary `Model`.
    + `Model::SearchHit` has no text, needs a snippet
    + `GlobalSearchPicker`, like `HighlightSearchPicker`. Show results as they come, cancel on a new query. Enter goes to a split that shows the file, the focused one first.
    + `search_all` command and `lektra.search.all(query, opts)`. Open tabs first, a folder later.
    + Skip password-protected files and say so. No reflow views at first.
- [ ] Text hints: label words or lines like link hints, to select, yank or start caret mode there
- [ ] Run commands or Lua in a running instance from the shell, e.g. `lektra --eval '...'`
- [ ] Remember zoom, fit mode, narrowed region, layout and marks for each file
- [ ] More Lua events: `OnAnnotationChanged` (edits, not just add/remove), `OnKeyPressed`
- [ ] Several commands in one binding or at the command prompt, e.g. `zoom_set 150; page_goto 1`
- [ ] Zotero: look up and open references
- LLM View
    - [ ] File attachment
    - [ ] Summarize old messages when the history gets too long
    - [ ] Page Range

- [ ] Pin Tabs
- [ ] Duplicating a tab should keep the page, zoom and scroll position
- [ ] OCR for scanned pages
- [ ] Encryption dialog with owner password and permissions
- [ ] Validate digital signatures, not just list them

### Reading and searching

- [ ] Keep the search history between runs, without duplicates, and start from the newest entry each time
- [ ] Copy selected text to the primary selection on X11 and Wayland (middle-click paste)
- [ ] Accept percentages in the zoom dialog, over the full 1% to 10000% range (now factors 0.1 to 10)
- [ ] Keep the screen on in presentation mode
- [ ] Export highlights and comments as Markdown or plain text, with page numbers, to a path given as argument (now JSON only)

### Tabs, windows and sessions

- [ ] Remember window size, position and dock layout
- [ ] Switch to the tab that already shows a file instead of opening it again (option). `findOpenView` already exists.
- [ ] Reopen closed tabs in order, with page and zoom. `reopen_last_closed_file` now takes the newest recent file, which may still be open.
- [ ] Sessions: save them regularly so they survive a crash, store the active tab, load tabs lazily, and set the session name when loading into the current window
- [ ] Moving tabs to a new window or merging them as splits should keep page, zoom and rotation
- [ ] Raise the window on Wayland when a file is opened from outside (activation token)

### Privacy

- [ ] Allow the LLM API key to come from an environment variable or a command, not only as plain text in the config
- [ ] Ask before the first update check. `updates.check` is on by default and contacts GitHub at startup.
- [ ] Do not show the donation dialog on the very first start

## LOW PRIORITY

- [ ] Reading statistics (time per document, pages read) exposed to Lua, e.g. for status bar widgets
- [ ] Use `djvudec` for DjVu rendering (https://github.com/kjk/djvudec)
- [ ] Citation preview for plain-text references
- [ ] Bookmarks, history and sessions store `PageLocation{pageno,x,y}`, which is wrong after an EPUB relayout. The page is only clamped to the new page count. Store chapter, URI fragment and y fraction instead, as the outline does (`Model::resolveOutlineNode`), so the position survives a new font size.
- [ ] HDR and 16-bit images: decode JXL, PNG and TIFF to `QImage::Format_RGBA64` with their `QColorSpace`, and use a wide-gamut `QSurfaceFormat` with OpenGL (`rendering.hdr`). Check that `Model::renderImage` keeps 16 bits. Depends on the compositor.
- [ ] Continuous flow for EPUB. `fz_layout_document` cuts each chapter into pages of the height we pass (`Model::layoutHeightPts()`), and `layout.spacing = 0` only hides the gaps. A much larger height gives one page per chapter, but that can be a very tall bitmap: clipped rendering only starts at 2.5x zoom. Extend it or cap the height.
- [ ] Add CI: build on Linux and Windows, run the config schema test and `tests/pixmap_post_test.cpp`.
- [ ] Add tests for saving, encryption, search and annotations, including corrupt, repaired and CMYK files, and run them with ASan and TSan.
- [ ] Add one RAII-safe wrapper for "lock, `fz_try`, catch" and use it everywhere.
- [ ] Read aloud (text-to-speech)
- [ ] Fill in PDF forms

### Code design

- [ ] Ship debug information separately. Release builds use `-g`, and most of the 220 MB binary is debug sections; the crash reports need the symbols kept somewhere.
- [ ] Read CBR and CB7 pages on demand instead of keeping the whole archive in memory

## Lua API

- [ ] `lektra.toml.parse`
- [ ] `view:add_overlay(pageno, rect, style)` and `view:clear_overlays()`, grouped by namespace: rectangles, lines, text and masks that are only drawn, and do not modify the document. Should work for images too.
- [ ] `view:caret_position()`: page, rect, line text, word under the caret
- [ ] Keymaps for one mode (caret, image, presentation) or file type, and `lektra.keymap.list()`, e.g. for a which-key picker
- [ ] `OnLinkClicked` (return `false` to cancel), `OnBeforeCommand`, `OnKeyPress`
- [ ] `lektra.ui.popover`: Markdown popup at the cursor or a place on the page, e.g. for a dictionary or BibTeX
- [ ] `on_highlight` callback for pickers, to preview the current row
- [ ] `on_click` callback for statusbar segments
- [ ] `lektra.clipboard`: `has_image()`, `get_image()`, `set_image()`
- [ ] `lektra.window`: list and focus windows, fullscreen, geometry
