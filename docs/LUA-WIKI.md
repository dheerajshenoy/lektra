# lektra Lua API

All Lua APIs live under the global `lektra` table.

---

## lektra.view

Document view helpers and per-document actions.

### Types

**`View`** — opaque userdata returned by view functions.

**`Location`** — three separate return values, not a table:
- `pageno: integer` — 1-based page number.
- `x: number` — X coordinate on the page.
- `y: number` — Y coordinate on the page.

**`OutlineEntry`** — one node in the document outline tree:
- `title: string` — Entry text.
- `pageno: integer | nil` — 1-based destination page; `nil` for external or destination-less links.
- `x: number` — X jump coordinate on the destination page.
- `y: number` — Y jump coordinate on the destination page.
- `children: OutlineEntry[]` — Child entries (empty table for leaf nodes).

**`PageLink`** — a link on a page. The same table everywhere a link appears: `view:links()`, the
`view:link_hints("pick", cb)` callback and `event.link` of `OnLinkClicked`. A link carries everything
needed to follow it, so it can be stored and passed to `view:follow_link()`, `view:preview()` or
`view:open_portal()` later.
- `page: integer` — 1-based page the link is on.
- `uri: string` — The link's address.
- `type: string` — `"page"`, `"section"`, `"fit_v"`, `"fit_h"`, `"location"` or `"external"`.
- `target_page: integer | nil`, `target_x: number | nil`, `target_y: number | nil` — Where an internal link goes.
- `source_x: number | nil`, `source_y: number | nil` — Where the link is on its page.
- `index: integer | nil`, `rect: table | nil` — Position in the page's link list and its box (`x0`, `y0`, `x1`, `y1`, in page points). Only in `view:links()`.

### View methods

| Method | Returns | Description |
|---|---|---|
| `view:pageno()` | `integer` | Current page number (1-based). |
| `view:page_count()` | `integer` | Total pages. |
| `view:goto_page(n)` | — | Go to page `n` (1-based). |
| `view:goto_location(n, x, y)` | — | Jump to page `n` at coordinates `x`, `y`. |
| `view:location()` | `pageno, x, y` | Current location (three return values). |
| `view:history_back()` | — | Go back in navigation history. |
| `view:history_forward()` | — | Go forward in navigation history. |
| `view:zoom()` | `number` | Current zoom level (1.0 = 100%). |
| `view:set_zoom(z)` | — | Set zoom level. |
| `view:fit()` | `integer` | Current fit mode (see `lektra.opt.FitMode`). |
| `view:set_fit(mode)` | — | Set fit mode integer. |
| `view:rotation()` | `number` | Rotation in degrees. |
| `view:set_rotation(r)` | — | Set rotation in degrees (a multiple of 90). |
| `view:region_select(callback)` | — | Enter rubber-band selection mode. When the user draws a rectangle the callback fires with `{ page, x, y, w, h }` (page points, cut off at the edge of the page; nil if it is not on a page) and the view returns to normal. The region can be given to `view:render_region()` and `view:add_highlight()`. Bypasses the default context menu. |
| `view:narrow_to_region()` | — | Enter rubber-band selection mode and narrow the view to the drawn rectangle. If the view is already narrowed, widens it instead (toggle). |
| `view:narrow_to_pages(start, end)` | — | Narrow the view to an inclusive 1-indexed page range (e.g. `5, 10`). Scrolling, rendering focus, and search are all limited to pages in the range. |
| `view:widen_region()` | — | Exit narrow mode and restore the full document view. No-op if not narrowed. |
| `view:narrow_to_section(title)` | — | Narrow to the section matching `title` from the document outline (exact then substring match). The region extends from the section's start page through the page where the next non-descendant section begins, so overflow content is always included. Requires the document to have an outline (embedded, generated, or loaded). |
| `view:is_narrowed()` | `boolean` | Whether the view is currently in narrow mode. |
| `view:rotate_clock()` | — | Rotate the page 90° clockwise. |
| `view:rotate_anticlock()` | — | Rotate the page 90° counter-clockwise. |
| `view:flip_horizontal()` | — | Toggle horizontal flip. |
| `view:flip_vertical()` | — | Toggle vertical flip. |
| `view:layout()` | `integer` | Current layout mode (see `lektra.opt.LayoutMode`). |
| `view:set_layout(mode)` | — | Set layout mode integer. |
| `view:dpr()` | `number` | Device pixel ratio. |
| `view:set_dpr(r)` | — | Set device pixel ratio. |
| `view:spacing()` | `number` | Page spacing in pixels. |
| `view:is_invert()` | `boolean` | Whether colour inversion is active. |
| `view:set_invert(b)` | — | Enable or disable colour inversion. |
| `view:is_modified()` | `boolean` | Whether the document has unsaved changes. |
| `view:is_active()` | `boolean` | Whether this view is the focused split. |
| `view:set_active(b)` | — | Set focus state. |
| `view:is_image()` | `boolean` | Whether the open file is an image. |
| `view:is_portal()` | `boolean` | Whether this view is a portal clone. |
| `view:is_visual_line_mode()` | `boolean` | Whether visual-line mode is on. |
| `view:set_visual_line_mode(b)` | — | Enable or disable visual-line mode. |
| `view:is_thumbnail_view()` | `boolean` | Whether this is a thumbnail panel view. |
| `view:id()` | `integer` | Stable unique ID for this view. |
| `view:file_path()` | `string` | Path of the open document. |
| `view:file_type()` | `string` | File type string (`"pdf"`, `"epub"`, …). |
| `view:open(path, opts?)` | — | Open a file in this view, in place of its document (asks about unsaved changes). `opts`: `fit` (`"width"`, `"height"`, `"window"`, `"width_smart"`, `"height_smart"`) and `zoom` (1.0 = 100%; wins over `fit`). |
| `view:close()` | — | Close the document in this view (asks about unsaved changes). The empty view stays. |
| `view:reload()` | — | Reload the file from disk. |
| `view:save()` | — | Save the document. |
| `view:save_as(path)` | `boolean` | Save to another file (PDF only) and go on with it; the original stays as it was last saved. Asks before replacing an existing file. `false` if it was not saved. |
| `view:undo()` | — | Undo the last action. |
| `view:redo()` | — | Redo the last undone action. |
| `view:extract_text(formatted)` | `string` | Text of the current page: plain text on one line, or with its line breaks if `formatted` is true. |
| `view:export_pages(names, pages?, opts?, callback?)` | `string[]?, string?` | Save pages to files: pictures (png, jpg, webp, bmp, tif; one per page, `%d` in the name is the page number), or pdf, svg, txt, html, cbz, docx, odt. `pages`: a number, a list, or text like `"1-5,8"`, `"all"`, `"odd"` (default: current page). `opts`: `dpi` (default 150), `overwrite` (default `false`), `split` (make one file per page instead of one file, for pdf, txt, html, ...). Returns the files written, or `nil` and a reason. With `callback(files, err)` it returns `true` at once and writes the files in the background; `err` is `"cancelled"` if the document was closed or reloaded meanwhile. |
| `view:detach_to_window()` | `boolean` | Move this split into a window of its own, at the page it shows (zoom and position are not kept) and close it here. `false` if it is the only split of its tab. |
| `view:detach_to_tab()` | `boolean` | Move this split into a tab of its own, at the page it shows. `false` if it is the only split of its tab. |
| `view:opt()` | `ViewOptions` | The options of this view only (see `lektra.opt`). |
| `view:opt_reset(section?)` | `boolean` | Put the local options of this view (or one section of them) back to what a new view would have. |
| `view:history_stack()` | `HistoryLocation[], integer` | The jump locations of the view, oldest first, as `{ pageno, x, y }` (page numbers are 1-based), and the position of the current one in the list (0 if none). What `history_back` and `history_forward` walk through. |
| `view:set_mark(char)` | `boolean` | Mark the current location. `a`-`z` belong to this view, `A`-`Z` are global. Same as the `mark_set` command. |
| `view:goto_mark(char)` | `boolean` | Go to a mark; `false` if there is no such mark. A global mark can switch to another view. |
| `view:image_metadata()` | `table?, string?` | For an image: `{ width, height, format, animated, frames, dpi_x, dpi_y, exif }` (`dpi_*` only if the file stores it, `exif` maps tag names to values). `nil` and a message for other documents. |
| `view:scene_to_page(x, y)` | `pageno, page_x, page_y` | A point of the canvas as a point of a page, in page points from the top left (like `page_size` and annotations). `nil` if it is not on a page. |
| `view:page_to_scene(pageno, x, y)` | `scene_x, scene_y` | The opposite. Works for the pages that are loaded (the visible ones and their neighbours); `nil` and a message for another page. |
| `view:annotations([page])` | `Annotation[]?, string?` | The annotations of a page (1-based), or of the whole document without `page` (PDF only). Each is a table `{ id, page, type, x, y, w, h, color, opacity, comment }`; `type` is `"highlight"`, `"rect"`, `"note"` or `"other"`; a highlight also has `text` (the text under it) and `rects` (one `{ x, y, w, h }` per line). Positions are page points, with the origin at the top left. |
| `view:add_highlight(page, rects, opts?)` | `integer?, string?` | Highlight one `{ x, y, w, h }` or a list of them (one per line) on `page`. `opts`: `color` (`"#rrggbb"`, a colour name), `comment`. Returns the id of the annotation. Can be undone. |
| `view:add_note(page, x, y, text)` | `integer?, string?` | Add a sticky note at `x, y`. Returns the id. Can be undone. |
| `view:add_rect(page, rect, opts?)` | `integer?, string?` | Add a rectangle `{ x, y, w, h }`. `opts`: `comment`. Returns the id. Can be undone. |
| `view:set_annotation(page, id, opts)` | `boolean` | Change `comment` and/or `color` of an annotation. `false` if there is no such annotation. Cannot be undone. |
| `view:remove_annotation(page, id)` | `boolean` | Remove an annotation. `false` if there is no such annotation. Can be undone. |
| `view:has_selection()` | `boolean` | Whether text is selected. |
| `view:selection_text(formatted)` | `string` | Selected text; `formatted` as in `extract_text`. |
| `view:clear_selection()` | — | Clear the current selection. |
| `view:search(query, regex?)` | — | Search the document. |
| `view:search_below(query, regex?)` | — | Search from the current page forward (inclusive). Narrow region still takes precedence. |
| `view:search_above(query, regex?)` | — | Search from page 0 through the current page (inclusive). Narrow region still takes precedence. |
| `view:search_hit_next()` | — | Jump to next search hit. |
| `view:search_hit_prev()` | — | Jump to previous search hit. |
| `view:search_cancel()` | — | Cancel search and clear highlights. |
| `view:search_hit_count()` | `integer` | Number of current search hits. |
| `view:mode()` | `integer` | Current selection/interaction mode. |
| `view:set_mode()` | — | *(Not yet implemented — raises an error.)* |
| `view:outline()` | `OutlineEntry[]` | Document outline (table of contents) as a tree. Returns an empty table if the document has no outline. |
| `view:links(pageno?)` | `PageLink[]` | Links on a page (default: the current page). |
| `view:follow_link(link)` | `boolean` | Follow a link as if it had been clicked. Also `view:follow_link(pageno, index)`. |
| `view:link_hints(mode?, cb?)` | `boolean` | Start link hint mode: `"visit"` (default), `"copy"` or `"pick"`, which calls `cb(link)` with the chosen `PageLink` (`nil` if cancelled). |
| `view:preview(target)` | — | Show the preview overlay for a `PageLink` or a `{ page, x, y }` location. |
| `view:open_portal(target)` | `View \| nil` | Open a `PageLink` or `{ page, x, y }` location in this view's portal. |
| `view:close_portal()` | — | Close the portal. |

#### Per-view event listeners

`event` is an event name (`"OnPageChanged"`) or a `lektra.event.EventType` value. Callbacks get the
same event table as `lektra.event.register` (see [Event reference](#event-reference)).

- `view:register(event, callback) -> integer`
  Register a callback for a view-level event. Returns a handle for later removal.

- `view:unregister(event, handle: integer)`
  Remove a previously registered callback by handle.

- `view:register_once(event, callback)`
  Register a one-shot callback that fires once then removes itself.

- `view:clear_listeners(event)`
  Remove all callbacks for a view-level event.

#### Context menu listeners

- `view:register_context_menu(type: string, callback: function) -> integer`
  `type` is `"TextSelection"` or `"RegionSelection"`.
  Callback receives `(view, menu)`. `menu` supports `menu:add_item(label, fn)`.

- `view:unregister_context_menu(type: string, handle: integer)`
  Remove a context menu callback by handle.

### Module functions

- `lektra.view.current() -> View | nil`
  Active view, or `nil` if no document is open.

- `lektra.view.get(id: integer) -> View | nil`
  Look up a view by its stable ID.

- `lektra.view.list(tab?: integer) -> View[]`
  All views in a given tab (by 1-based tab index; the current tab if omitted).

### Example

```lua
local v = lektra.view.current()
if v then
    print(v:file_path(), v:pageno(), v:page_count())
    v:goto_page(1)
    v:set_zoom(1.5)
end
```

#### Narrow to region example

```lua
-- Toggle narrow mode on the current view
lektra.cmd.register("toggle_narrow", function()
    local v = lektra.view.current()
    if not v then return end
    if v:is_narrowed() then
        v:wide_region()
    else
        v:narrow_to_region()
    end
end, "Narrow view to selected region (toggle)")
```

#### Region selection example

```lua
-- Ask the user to draw a rectangle, then report its dimensions
local v = lektra.view.current()
if v then
    v:region_select(function(region)
        if not region then return end -- not on a page
        lektra.ui.message(
            string.format("Page %d: x=%.1f y=%.1f  %dx%d pt",
                region.page, region.x, region.y, region.w, region.h), 3)
    end)
end

-- Save the selected region as a picture at 600 DPI
lektra.cmd.register("save_region_600dpi", function()
    local v = lektra.view.current()
    if not v then return end
    v:region_select(function(region)
        if not region then return end
        v:render_region(region.page, region, { dpi = 600 }, function(png, err)
            if not png then
                lektra.ui.message("Failed: " .. err, 3)
                return
            end
            local path = lektra.fs.join(lektra.paths.data(), "region.png")
            local f = assert(io.open(path, "wb"))
            f:write(png)
            f:close()
            lektra.ui.message("Saved " .. path, 3)
        end)
    end)
end, "Save selected region at 600 DPI (example)")
```

---

## lektra.ui

UI helpers.

### Functions

- `lektra.ui.messagebox(title, message, type?)`
  Blocking dialog. `type` is `"info"`, `"warning"`, or `"error"` (default `"info"`).

- `lektra.ui.message(message, duration?)`
  Status-bar toast. `duration` is seconds (default 3).

- `lektra.ui.input(title, prompt) -> string | nil`
  Text input dialog. Returns `nil` if cancelled.

- `lektra.ui.file_dialog(mode?, options?) -> path | paths | nil, filter?`
  File dialog. `mode` is `"open"` (one file, the default), `"open_multiple"` (a list of files),
  `"save"` (a file name) or `"directory"` (a folder). The options can also be the only
  argument, with `mode` in them. Returns `nil` if cancelled; the second value is the filter
  that was selected (not for `"directory"`).
  `options` table (all optional): `title`, `directory` (where to start; `default_path` is the
  older name), `filename` (suggested for `"save"`, selected for `"open"`), `filters` (a list
  such as `{"PDF (*.pdf)", "All files (*)"}`, or one text with `;;` between them),
  `selected_filter` (the one to start with), `default_suffix` (`"save"`: added to a name typed
  without an extension), `confirm_overwrite` (`"save"`: ask before replacing; default `true`).

- `lektra.ui.color_dialog(colors: string[]) -> string | nil`
  Colour picker seeded with a list of colour strings.
  Returns selected colour as `#AARRGGBB`, or `nil` if cancelled.

- `lektra.ui.picker(prompt, items, options?) -> string | nil`
  General-purpose picker widget.
  `options` table: `flat` (boolean), `columns` (string[]), `on_accept` (fn), `on_cancel` (fn).

- `lektra.ui.menu(items) -> Menu`
  Create a popup menu. Each item: `{ label, callback, submenu?, icon? }`.
  `menu:show()` — display the menu at the cursor.
  `menu:add_item(label, callback)` — add an item dynamically.

### Example

```lua
local file = lektra.ui.file_dialog("open", { filters = { "PDF (*.pdf)", "All files (*)" } })
if file then
    lektra.ui.message("Opened: " .. file, 3)
end

-- several files, or a folder
local files = lektra.ui.file_dialog("open_multiple", { title = "Pick some PDFs", filters = "PDF (*.pdf)" })
local folder = lektra.ui.file_dialog("directory", { directory = "/home" })

-- a file name to save to
local target = lektra.ui.file_dialog({ mode = "save", filename = "notes.txt", default_suffix = "txt" })
```

---

## lektra.cmd

Register and execute commands. Registered commands appear in the command palette.

### Functions

- `lektra.cmd.register(name, callback, desc?)`
  Positional form. `desc` is shown in the command palette. The callback gets the
  command's arguments and the count typed before the key (5 in `5j`, or `nil`).

- `lektra.cmd.register({ name=, callback=, desc= })`
  Table form.

- `lektra.cmd.unregister(name)`
  Remove a previously registered command. Frees the Lua function reference.

- `lektra.cmd.execute(name, args?) -> boolean`
  Run a command by name. `args` is a string array. Returns `true` on success.

- `lektra.cmd.list() -> { name: string, desc: string }[]`
  All registered commands.

- `lektra.cmd.alias(alias, target)`
  Create an alias that calls an existing command.

### Example

```lua
lektra.cmd.register("word_count", function(args)
    local v = lektra.view.current()
    if v then
        local text = v:extract_text(false)
        local words = select(2, text:gsub("%S+", ""))
        lektra.ui.message("Words: " .. words, 3)
    end
end, "Count words on current page")
```

---

## lektra.event

Global (app-level) event subscriptions. `event` arguments are an event name (`"OnPageChanged"`,
recommended: editors infer the callback's `event` type from it) or a `lektra.event.EventType` value.

### EventType constants

```lua
lektra.event.EventType.OnAppReady
lektra.event.EventType.OnReady
lektra.event.EventType.OnFileOpen
lektra.event.EventType.OnFileClose
lektra.event.EventType.OnPageChanged
lektra.event.EventType.OnZoomChanged
lektra.event.EventType.OnLinkClicked
lektra.event.EventType.OnTextSelected
lektra.event.EventType.OnTabChanged
lektra.event.EventType.OnSearchStarted
lektra.event.EventType.OnSearchFinished
lektra.event.EventType.OnSearchCancelled
lektra.event.EventType.OnAnnotationAdded
lektra.event.EventType.OnAnnotationRemoved
lektra.event.EventType.OnRegionSelectionContextMenuRequested
lektra.event.EventType.OnTextSelectionContextMenuRequested
lektra.event.EventType.OnTabAdded
lektra.event.EventType.OnTabRemoved
lektra.event.EventType.OnViewChanged
lektra.event.EventType.OnScreenChanged
lektra.event.EventType.OnAppShutdown
lektra.event.EventType.OnModeChanged
lektra.event.EventType.OnSessionLoaded
lektra.event.EventType.OnBookmarkAdded
lektra.event.EventType.OnFileSaved
lektra.event.EventType.OnSynctexJumpRequested
lektra.event.EventType.OnPresentationStarted
lektra.event.EventType.OnPresentationEnded
lektra.event.EventType.OnSelectionChanged
lektra.event.EventType.OnFileReloaded
lektra.event.EventType.OnRotationChanged
lektra.event.EventType.OnLayoutChanged
lektra.event.EventType.OnFitChanged
lektra.event.EventType.OnTextYank
```

### Functions

- `lektra.event.register(event, callback) -> integer`
  Register a persistent callback. Returns a handle for `unregister`.
  The callback receives one event table: `event.type` (the event name), `event.view`
  (the view it came from, for view events) and the event's own fields — see
  [Event reference](#event-reference).

- `lektra.event.unregister(event, handle)`
  Remove a callback by the handle returned from `register`.

- `lektra.event.once(event, callback) -> integer`
  Register a one-shot callback. Automatically removed after first dispatch.

- `lektra.event.count(event) -> integer`
  Number of registered callbacks for an event.

- `lektra.event.clear(event)`
  Remove all registered callbacks for an event.

### Example

```lua
local ET = lektra.event.EventType

lektra.event.once(ET.OnAppReady, function()
    lektra.ui.message("Lektra is ready", 2)
end)

lektra.event.register(ET.OnPageChanged, function(event)
    lektra.ui.message("Page " .. event.view:pageno(), 1)
end)
```

> **Note:** `view:register(...)` takes the same event names and `EventType` values, but only for
> events that happen in a view, and only for callbacks on that one view.

---

## lektra.bookmarks

Read the global bookmark list.

### Types

Each entry returned by `list()` is a table with:

| Field | Type | Description |
|---|---|---|
| `id` | `string` | Unique bookmark ID. |
| `file_path` | `string` | Path to the bookmarked file. |
| `pageno` | `integer` | 1-based page number. |
| `x` | `number` | X coordinate on the page. |
| `y` | `number` | Y coordinate on the page. |
| `created` | `string` | Creation timestamp (human-readable). |

### Functions

- `lektra.bookmarks.list() -> Bookmark[]`
  Return all bookmarks across all documents.

### Example

```lua
for _, bm in ipairs(lektra.bookmarks.list()) do
    print(bm.file_path, bm.pageno)
end
```

> **Tip:** To add or remove bookmarks use `lektra.cmd.execute("bookmark_add")` and
> `lektra.cmd.execute("bookmark_remove")`.

---

## lektra.tabs

Tab management.

### Tab object methods

`lektra.tabs.current()` and similar functions return a **Tab** object with these methods:

| Method | Returns | Description |
|---|---|---|
| `tab:id()` | `integer \| nil` | Stable tab ID, or `nil` if invalid. |
| `tab:index()` | `integer \| nil` | Current positional index (1-based), or `nil`. |
| `tab:title()` | `string \| nil` | Tab title text, or `nil`. |
| `tab:view()` | `View \| nil` | The primary view in this tab, or `nil`. |
| `tab:close()` | — | Close this tab. |

> **Note:** `tab:index()` is positional and can become stale if tabs are reordered or
> closed. Use `tab:id()` for stable identity.

### Module functions

| Function | Returns | Description |
|---|---|---|
| `lektra.tabs.current()` | `Tab \| nil` | Currently active tab. |
| `lektra.tabs.list()` | `Tab[]` | All open tabs as Tab objects. |
| `lektra.tabs.count()` | `integer` | Number of open tabs. |
| `lektra.tabs.get_id(index)` | `integer \| nil` | Tab ID for a given index (1-based). |
| `lektra.tabs.switch(index)` | — | Switch to tab at index (1-based). |
| `lektra.tabs.close(index?)` | — | Close tab at index (current tab if omitted). |
| `lektra.tabs.next()` | — | Switch to next tab. |
| `lektra.tabs.prev()` | — | Switch to previous tab. |
| `lektra.tabs.first()` | — | Switch to first tab. |
| `lektra.tabs.last()` | — | Switch to last tab. |
| `lektra.tabs.move_left()` | — | Move current tab left. |
| `lektra.tabs.move_right()` | — | Move current tab right. |
| `lektra.tabs.split_to_tabs(indices?)` | `integer` | Move the splits of tabs into tabs of their own, keeping the first split of each in place. Defaults to the selected tabs, else the current tab. Returns how many splits were moved. Also named `split_out`. |
| `lektra.tabs.split_to_windows(indices?)` | `integer` | The same, but each split gets a window of its own, opened at the page it showed (the zoom and position are not kept). |

### Example

```lua
-- Print all open tab titles
for _, tab in ipairs(lektra.tabs.list()) do
    print(tab:index(), tab:title())
end

-- Get the view from the current tab
local tab = lektra.tabs.current()
if tab then
    local v = tab:view()
    if v then
        print(v:file_path())
    end
end
```

---

## lektra.keymap

Keyboard binding helpers.

### Functions

- `lektra.keymap.set(command, keys: string[])`
  Set the key sequence(s) for a command. `keys` is a table of key strings.

- `lektra.keymap.set(keys: string | string[], fn, { desc = ... })`
  Bind keys to a function, without registering a command. `fn` gets the count
  typed before the key, or nil. The mapping is listed in the command palette
  under its first key, which is also its name for `unset` and `get`.

- `lektra.keymap.unset(command)`
  Remove all key bindings for a command, or the mapping of a function (by its
  first key).

- `lektra.keymap.get(command) -> string[]`
  Return the current key bindings for a command.

### Example

```lua
lektra.keymap.set("zoom_in",  { "Ctrl++", "=" })
lektra.keymap.set("zoom_out", { "Ctrl+-", "-" })
print(lektra.keymap.get("zoom_in")[1])  -- "Ctrl++"

lektra.keymap.set("Ctrl+Shift+O", function(count)
    lektra.ui.message("Hello " .. (count or 1), 2)
end, { desc = "Say hello" })
lektra.keymap.unset("Ctrl+Shift+O")
```

---

## lektra.mousemap

Mouse binding helpers.

### Functions

- `lektra.mousemap.set(action, trigger: string)`
  Bind an action to a mouse trigger string (e.g. `"Ctrl+LeftButton"`).

- `lektra.mousemap.unset(action)`
  Remove the mouse binding for an action.

- `lektra.mousemap.get(action) -> string`
  Return the current trigger for an action.

### Default action names

| Action | Description |
|---|---|
| `pan` | Pan / scroll the document. |
| `preview` | Show hover preview. |
| `portal` | Create or focus a portal. |
| `synctex_jump` | SyncTeX source jump. |

### Example

```lua
lektra.mousemap.set("pan", "Alt+LeftButton")
```

---

## lektra.opt

Read and write configuration options at runtime. All options are under
`lektra.opt.<section>.<key>`.

**Global and local options** work as in Vim. Each view has its own copy of the view
options, and a new split starts with a copy of the one it was made from.

| Lua | Vim | Changes |
|---|---|---|
| `lektra.opt.<section>.<key> = v` | `:set` | the global default and the current view |
| `lektra.opt_global.<section>.<key> = v` | `:setglobal` | only the global default |
| `view:opt().<section>.<key> = v` | `:setlocal` | only that view |
| `view:opt_reset([section])` | `:setlocal opt<` | puts that view back to the defaults |

`view:opt_reset()` gives the view what a new view of its file type would start with:
the global options, with the `[filetype.<type>]` overrides on top.

A **color** option takes a string, `"#RRGGBBAA"` or `"#RRGGBB"` (opaque), as in
`config.toml`, or an integer `0xRRGGBBAA`. Reading one returns the integer.
For example `lektra.opt.page.bg = "#1e1e2e"` or `lektra.opt.window.bg = 0x1E1E2EFF`.

### Example

```lua
lektra.opt.zoom.level = 1.5               -- the default zoom, and this view's
print(lektra.opt.zoom.level)

-- Dark mode in only the view you are in (the others and the default stay as they are)
lektra.cmd.register("dark_here", function()
    local behavior = lektra.view.current():opt().behavior
    behavior.invert_mode = not behavior.invert_mode
end, "Toggle dark mode in this view only")

-- Back to the default
lektra.cmd.register("dark_reset", function()
    lektra.view.current():opt_reset("behavior")
end, "This view follows the default again")
```

`dark_here` and `dark_reset` are in the [example plugins](examples.md), with `dark_default`
to try the three levels side by side.

Enum tables available under `lektra.opt`:

- `lektra.opt.FitMode` — `WIDTH`, `HEIGHT`, `WINDOW`
- `lektra.opt.LayoutMode` — `SINGLE`, `HORIZONTAL`, `VERTICAL`, `BOOK`
- `lektra.opt.MouseButton` — `LEFT`, `RIGHT`, `MIDDLE`

---

## lektra.timer

Lua-accessible `QTimer` wrapper. Timers are parented to the main window, so they are
always cleaned up on shutdown even if `destroy()` is never called. The `__gc` metamethod
additionally releases the timer and its callback as soon as the Lua userdata is
garbage-collected.

### Constructor

- `lektra.timer.new(interval_ms: integer, callback: function, single_shot?: boolean) -> Timer`
  Create a new timer. `interval_ms` is the period in milliseconds. `single_shot` defaults
  to `false` (repeating). The timer is **not** started automatically — call `t:start()`.

### Timer methods

| Method | Returns | Description |
|---|---|---|
| `t:start()` | — | Start (or restart) the timer. |
| `t:stop()` | — | Stop the timer without destroying it. |
| `t:set_interval(ms)` | — | Change the interval. Takes effect on the next `start()`. |
| `t:set_single_shot(b)` | — | Set whether the timer fires once (`true`) or repeats (`false`). |
| `t:is_active()` | `boolean` | Whether the timer is currently running. |
| `t:is_single_shot()` | `boolean` | Whether the timer is configured as single-shot. |
| `t:interval()` | `integer` | Current interval in milliseconds. |
| `t:destroy()` | — | Stop and delete the timer immediately. Safe to call multiple times. |

### Example

```lua
-- Repeating timer: print the current page every 5 seconds
local t = lektra.timer.new(5000, function()
    local v = lektra.view.current()
    if v then
        print("Current page:", v:pageno())
    end
end)
t:start()

-- One-shot: show a message 2 seconds after a file opens
local ET = lektra.event.EventType
lektra.event.register(ET.OnFileOpen, function()
    local reminder = lektra.timer.new(2000, function()
        lektra.ui.message("Don't forget to bookmark your page!", 3)
    end, true)
    reminder:start()
end)

-- Stop and clean up eagerly
t:stop()
t:destroy()
```

---

## lektra.job

Run a command in the background without freezing the window. `lektra.job.async` returns at
once; the callback is called later, when the command has finished. Not available to the
LLM assistant's scripts.

- `lektra.job.async(command, [options], callback) -> Job`
  `command` is a string (run by the shell, `sh -c`) or a list `{"program", "arg", ...}` (run
  directly, nothing to quote). `callback(result)` can also be given as `options.on_done`.

### Options

| Option | Description |
|---|---|
| `cwd` | Folder to run in. |
| `env` | Table of environment variables to add or change. |
| `stdin` | Text given to the command's standard input (closed afterwards; without it, closed at once). |
| `timeout` | Seconds after which the command is stopped. |
| `on_stdout`, `on_stderr` | `function(chunk)` called with the output as it arrives. |
| `on_done` | Same as the `callback` argument. |

### Result

`{ ok, code, stdout, stderr, timed_out, cancelled, error }` — `ok` is true only for exit code 0;
`code` is -1 if the command could not start or was killed; `error` says why when it did not
simply exit ("timed out", "cancelled", "could not start: ...").

### Job methods

| Method | Description |
|---|---|
| `j:cancel()` | Stop the command and what it started. The callback is still called, with `cancelled = true`. |
| `j:running()` | Whether it is still running. |
| `j:pid()` | Process id while running, otherwise `nil`. |

Jobs still running when Lektra quits are killed and their callbacks are not called.

### Example

```lua
lektra.job.async({"tesseract", "page.png", "out", "-l", "eng"}, { timeout = 60 }, function(r)
    if r.ok then
        lektra.ui.message("OCR done")
    else
        lektra.ui.message("OCR failed: " .. (r.error or r.stderr))
    end
end)
```

---

## lektra.paths

The folders Lektra keeps its files in. Each function returns an absolute path without a
trailing slash, and creates the folder if it is missing. Not available to the LLM
assistant's scripts.

| Function | Description |
|---|---|
| `lektra.paths.config()` | Configuration files (`init.lua`, `config.toml`). |
| `lektra.paths.data()` | Data Lektra keeps (history, bookmarks, sessions); a good place for a script's own files. |
| `lektra.paths.cache()` | Files that can be thrown away and made again. |

```lua
local notes = lektra.paths.data() .. "/my-notes.txt"
```

---

## lektra.statusbar

Pieces of text a script puts in the statusbar. A segment is a module like `page` or `zoom`:
it goes where `statusbar.layout` names it (`"mysegment"`, or with options such as
`{ module = "mysegment", stretch = 1 }`), or to the right end if the layout does not.
Not available to the LLM assistant's scripts.

| Function | Description |
|---|---|
| `lektra.statusbar.register(name, provider, opts?)` | Add a segment. `provider` is a `function(view)` called with the current view (or `nil`) when the statusbar changes (page, zoom, file, mode...) and every `opts.interval` seconds if given. It returns the text, a table `{ text =, tooltip = }`, or `nil` to hide the segment. A string instead of a function is a fixed text. `opts`: `interval` (seconds, at least 0.1), `tooltip`, `on_click` (`function()`). Registering a name again replaces it. |
| `lektra.statusbar.set(name, text, opts?)` | Show `text` in a segment, without a provider (use it from callbacks, e.g. job progress). `nil` or `""` hides it. `opts`: `tooltip`, `on_click`. |
| `lektra.statusbar.update(name?)` | Ask the provider of a segment, or of all segments, again now. |
| `lektra.statusbar.unregister(name)` | Remove a segment. Returns `false` if there was none. |

The built-in names (`session`, `filename`, `page`, `zoom`, `progress`, `mode`, `portal`,
`narrow`) cannot be used. A layout may name a segment before the script has registered it:
it is shown once it exists. An error in a provider is printed once and hides the segment.

```lua
lektra.statusbar.register("words", function(view)
    if not view then return nil end
    local n = 0
    for _ in view:page_text():gmatch("%S+") do n = n + 1 end
    return n .. " words"
end, { tooltip = "Words on this page" })

lektra.statusbar.register("clock", function() return os.date("%H:%M") end, { interval = 30 })
```

---

## lektra.async

Write several slow steps in a row without nesting callbacks. A function run with
`lektra.async` is a coroutine: at an `await` it pauses, and the rest runs later, from the
event loop, while the window stays responsive. Not available to the LLM assistant's scripts.

| Function | Description |
|---|---|
| `lektra.async(fn, ...)` | Run `fn(...)` as a coroutine. It starts at once and goes on until its first wait; returns the coroutine. An error inside is printed and ends only that task. Tasks can run side by side. |
| `lektra.job.await(command, opts?)` | `lektra.job.async`, waited for: returns the result table (`ok`, `code`, `stdout`, `stderr`, ...). |
| `lektra.sleep(seconds)` | Wait. |
| `lektra.await(starter)` | Wait for any callback-based function. `starter(resume)` starts it; the task continues when `resume(...)` is called and `await` returns what it was given. Only the first call of `resume` counts. |

`await` and `sleep` raise an error outside `lektra.async`. Dialogs such as `lektra.ui.file_dialog`
already wait by themselves and can be used in a task as they are.

```lua
lektra.async(function()
    local r = lektra.job.await({"tesseract", png, base, "-l", "eng"}, { timeout = 120 })
    if not r.ok then
        lektra.ui.message("OCR failed: " .. (r.error or r.stderr))
        return
    end
    lektra.sleep(1)
    lektra.ui.message("OCR done")
end)

-- any callback API:
local region = lektra.await(function(resume) view:region_select(resume) end)
```

---

## lektra.json

Reading and writing JSON text.

### Functions

- `lektra.json.decode(text, { keep_null = false }) -> value | nil, err`
  A field that is `null` is left out, unless `keep_null` is set. In an array it
  becomes `lektra.json.null`.

- `lektra.json.encode(value, { pretty = false }) -> string | nil, err`
  An empty table is written as `{}`.

- `lektra.json.array(table?) -> table`
  Marks a table as an array, so that it is written as `[]` when it is empty.

- `lektra.json.null`
  Stands for `null`.

### Example

```lua
local data, err = lektra.json.decode('{"title": "Notes", "pages": [1, 2]}')
if not data then
    lektra.ui.message("Not valid: " .. err, 3)
    return
end
print(data.pages[2])  -- 2
print(lektra.json.encode(data, { pretty = true }))
```

---

## lektra.utils

General utilities.

### Functions

- `lektra.utils.print(...)`
  Pretty-print any values to stdout, including nested tables.

- `lektra.utils.open_url(url)`
  Open a URL in the system default browser.

- `lektra.utils.platform() -> string`
  Returns the current platform: `"linux"`, `"windows"`, or `"macos"`.

### Example

```lua
if lektra.utils.platform() == "linux" then
    lektra.utils.open_url("https://example.com")
end

lektra.utils.print({ key = "value", nested = { 1, 2, 3 } })
```

---

## Event reference

Every callback receives a single table:

| Field | Description |
|---|---|
| `event.type` | The event name, e.g. `"OnLinkClicked"`. |
| `event.view` | The view the event came from. Present for events that happen in a view. |
| other fields | Depend on the event, see the table below. |

```lua
lektra.event.register("OnLinkClicked", function(event)
    print(event.link.uri, "clicked in", event.view:file_path())
end)
```

| Name | Fired when | Fields | `view:register` |
|---|---|---|---|
| `OnAppReady` | Application fully initialized. | | no |
| `OnAppShutdown` | Application is shutting down. | | no |
| `OnReady` | A document view is ready. | `view` | yes |
| `OnFileOpen` | A file is opened in a view. | `view` | yes |
| `OnFileClose` | A file is closed. | `view` | yes |
| `OnFileSaved` | A file is saved. | `view` | yes |
| `OnFileReloaded` | The file was reloaded from disk (by the `file_reload` command, auto-reload when it changed on disk, or after a save). | `view` | yes |
| `OnPageChanged` | Current page changes. | `view` | yes |
| `OnZoomChanged` | Zoom level changes. | `view` | yes |
| `OnRotationChanged` | The rotation changes (`view:rotation()`). | `view` | yes |
| `OnLayoutChanged` | The page layout changes (`view:layout()`). | `view` | yes |
| `OnFitChanged` | The fit mode changes (`view:fit()`). Zooming by hand keeps the fit mode, so it does not fire this. | `view` | yes |
| `OnModeChanged` | The interaction mode changes. | `view` | yes |
| `OnLinkClicked` | A link in the document is followed. | `view`, `link` (a `PageLink`) | yes |
| `OnTextSelected` | Text is selected (fires again while the selection is dragged). | `view` | yes |
| `OnSelectionChanged` | The text selection changes: a new selection, a changed one, or cleared. Use `view:has_selection()` to tell which. | `view` | yes |
| `OnTextYank` | Text of the document is copied (see below). | `view`, `text`, `source`, `rects` | yes |
| `OnSearchStarted` | A search is started. | `view` | yes |
| `OnSearchFinished` | A search completes. | `view` | yes |
| `OnSearchCancelled` | A search is cancelled. | `view` | yes |
| `OnRegionSelectionContextMenuRequested` | Region-selection context menu opens. | `view` | yes |
| `OnTextSelectionContextMenuRequested` | Text-selection context menu opens. | `view` | yes |
| `OnViewChanged` | The active view changes. | `view` | no |
| `OnTabChanged` | The active tab changes. | `index` | no |
| `OnTabAdded` | A tab is added. | `index` | no |
| `OnTabRemoved` | A tab is removed. | `index` | no |
| `OnScreenChanged` | The window moves to another screen. | `screen` (`name`, `dpr`, `logical_dpi`, `physical_dpi`, `refresh_rate`, `geometry`) | no |
| `OnSessionLoaded` | A session is loaded. | `name` | no |
| `OnBookmarkAdded` | A bookmark is added. | `bookmark` | no |
| `OnSynctexJumpRequested` | A SyncTeX jump to the LaTeX source is requested (see below). | `view`, `source_file`, `line`, `col` | no |
| `OnPresentationStarted` | Presentation mode starts. | | no |
| `OnPresentationEnded` | Presentation mode ends. | | no |

`OnRotationChanged`, `OnLayoutChanged` and `OnFitChanged` are not fired for what a file opens with.

`OnAnnotationAdded` and `OnAnnotationRemoved` exist as names but are not fired yet.

### `OnTextYank`

Fired when text of the document has been copied to the clipboard, before the selection is
cleared. Not fired for `lektra.clipboard.set()`, nor for links, images and other things that are
copied. With `selection.copy_on_select` it is fired once, when the mouse button is released.
In the visual mode of the caret, copying clears the selection right after the event.

| Field | Description |
|---|---|
| `view` | The view the text is from. |
| `text` | The text. |
| `source` | `"selection"`, `"region"` ("Copy Text from Region") or `"annotation"` (the text of a highlight). |
| `rects` | Where the text is: a list of `{ page, x, y, w, h }` in page points, one per line. |

```lua
-- Flash the selection when it is copied
local flashing = false
lektra.event.register("OnTextYank", function(e)
    if flashing or e.source ~= "selection" then return end
    flashing = true
    local selection = e.view:opt().selection
    local color = selection.color
    selection.color = "#FF990099"
    lektra.async(function()
        lektra.sleep(0.15)
        selection.color = color
        flashing = false
    end)
end)
```

### `OnSynctexJumpRequested`

Fired when the user asks to jump from a SyncTeX PDF to its LaTeX source (by default
Shift + left click on the page; the `synctex_jump` mouse binding). The callback gets
an event with these fields:

| Field | Description |
|---|---|
| `event.view` | The view that was clicked. |
| `event.source_file` | The source file, as SyncTeX recorded it. |
| `event.line` | The line in that file. |
| `event.col` | The column, or `-1` if SyncTeX does not know it. |

It is fired once for each source location found, just before the editor command
(`synctex.editor_command`) runs, which still happens. It is a global event: register it
with `lektra.event.register`, not `view:register`. Only available when Lektra is built with
SyncTeX support.

```lua
lektra.event.register("OnSynctexJumpRequested", function(event)
    lektra.ui.message(("Jumping to %s:%d"):format(event.source_file, event.line))
end)
```

---

## Full example — context menu with page-change tracking

```lua
local ET = lektra.event.EventType
local registered = {}

local function attach(view)
    if not view then return end
    local id = view:id()
    if registered[id] then return end
    registered[id] = true

    view:register_context_menu("TextSelection", function(v, menu)
        menu:add_item("Copy Uppercase", function()
            local text = v:selection_text(false)
            lektra.utils.print(text:upper())
        end)
    end)

    view:register("OnPageChanged", function(e)
        lektra.ui.message("Page " .. e.view:pageno() .. " / " .. e.view:page_count(), 1)
    end)
end

lektra.event.once(ET.OnAppReady, function()
    local tab = lektra.tabs.current()
    if tab then attach(tab:view()) end
end)

lektra.event.register(ET.OnTabChanged, function()
    attach(lektra.view.current())
end)

lektra.event.register(ET.OnFileOpen, function(event)
    attach(event.view)
end)
```
