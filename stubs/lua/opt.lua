---@meta

lektra = lektra or {}
---Global options. Setting one changes the default for views created later and the current view; other open views keep their own values (see `View:opt()`). Like Vim's `:set`. `lektra.opt_global` only changes the default (`:setglobal`), `View:opt()` only one view (`:setlocal`).
lektra.opt = {}

--- A color: a string `"#RRGGBBAA"` or `"#RRGGBB"` (opaque), or an integer `0xRRGGBBAA` (red in the top byte, alpha in the lowest).
---@alias Color integer|string

---@class Screen
---@field description string Description of the screen/monitor (e.g. "desc:AU Optronics 0xE3AC").
---@field scale number Scale factor for the screen (e.g. 1.0 for standard DPI, 1.5 for HiDPI).

-- ── Enums ────────────────────────────────────────────────────────────────────
-- Note: enum tables live on `lektra`, not `lektra.opt`.

---@enum LayoutMode
lektra.LayoutMode = {
    Single     = 0,
    Horizontal = 1,
    Vertical   = 2,
    Book       = 3,
    Grid       = 4,
}

---@enum FitMode
lektra.FitMode = {
    Width       = 0,
    Height      = 1,
    Window      = 2,
    -- "Smart" fit modes ignore blank page margins and fit the tight
    -- content bounding box instead. See `fit_width_smart` / `fit_height_smart`.
    WidthSmart  = 3,
    HeightSmart = 4,
}

---@enum MouseButton
lektra.MouseButton = {
    Left   = 1,
    Right  = 2,
    Middle = 4,
}

---@enum Backend
lektra.Backend = {
    Auto = 0,
    Raster = 1,
    OpenGL = 2,
}

-- ── Section class definitions ─────────────────────────────────────────────────
-- Each section is a proxy table; fields are read/written directly as properties.
-- Color fields are packed 32-bit `Color`s (Qt format).

---@class OptPage
---@field bg? Color Background color
---@field fg? Color Foreground color
lektra.opt.page = {}

---@class OptSynctex
---@field editor_command? string Command used to open the source editor.
---@field enabled? boolean Whether SyncTeX support is active.
lektra.opt.synctex = {}

---@class OptSearch
---@field absolute_jump? boolean Jump to the match page even if already on it.
---@field highlight_matches? boolean Highlight all search matches.
---@field index_color? Color Color of the current match highlight (`Color`).
---@field match_color? Color Color of non-current match highlights (`Color`).
---@field incremental? boolean Search while typing in the search bar (default false). Enter keeps the match that is shown, Escape goes back to where you were.
---@field progressive? boolean Show the matches of a long search as they are found.
lektra.opt.search = {}

---@class OptAnnotationsGlow
---@field color? Color Glow color (`Color`).
---@field enabled? boolean Show the glow on hover.
---@field width? integer Width of the glow effect in pixels.

---@class OptAnnotationsComment
---@field font_size? integer Font size of the comment tooltip.
---@field latex? boolean Draw LaTeX formulas of the comment in the tooltip.
---@field marker? boolean Show the comment marker icon.
---@field tooltip? boolean Show the comment text in a tooltip on hover.

---@class OptAnnotationsPopupComment
---@field font_size? integer Font size of the comment tooltip.
---@field latex? boolean Draw LaTeX formulas of the comment in the tooltip.
---@field tooltip? boolean Show the comment text in a tooltip on hover.

---@class OptAnnotationsHighlight
---@field color? Color Highlight annotation color (`Color`).
---@field comment? OptAnnotationsComment The comment tooltip and marker.
---@field glow? OptAnnotationsGlow The glow shown around a highlight on hover.

---@alias UnderlineStyle "solid"|"dashed"|"dotted"

---@class OptAnnotationsUnderline
---@field color? Color Color of new underlines (`Color`).
---@field comment? OptAnnotationsComment The comment tooltip and marker.
---@field glow? OptAnnotationsGlow The glow shown around an underline on hover.
---@field offset? number How far above the bottom of the text the line is, as a fraction of the text height (default 0.14).
---@field style? UnderlineStyle Line style.
---@field thickness? number Thickness of the line, as a fraction of the text height (default 0.0625).

---@class OptAnnotationsRect
---@field color? Color Rectangle annotation color (`Color`).
---@field comment? OptAnnotationsComment The comment tooltip and marker.
---@field glow? OptAnnotationsGlow The glow shown around a rectangle on hover.

---@class OptAnnotationsPopup
-- Popup annotations inherit only from Base — they do NOT have a `color`
-- field (unlike Highlight and Rect).
---@field comment? OptAnnotationsPopupComment The comment tooltip.
---@field glow? OptAnnotationsGlow The glow shown around a popup on hover.

---@class OptAnnotationsRedact
---@field save_to_new_file? boolean After applying redactions, ask where to save the redacted copy instead of leaving the changes unsaved in the open file.

---@class OptAnnotations
---@field glow? OptAnnotationsGlow The glow of every annotation type that has not set its own.
---@field highlight? OptAnnotationsHighlight
---@field underline? OptAnnotationsUnderline
---@field rect? OptAnnotationsRect
---@field popup? OptAnnotationsPopup
---@field redact? OptAnnotationsRedact
lektra.opt.annotations = {
    ---@type OptAnnotationsGlow
    glow = {},
    ---@type OptAnnotationsHighlight
    highlight = {},
    ---@type OptAnnotationsUnderline
    underline = {},
    ---@type OptAnnotationsRect
    rect = {},
    ---@type OptAnnotationsPopup
    popup = {},
    ---@type OptAnnotationsRedact
    redact = {},
}

---@class OptThumbnailPanel
---@field page_numbers? boolean Show page numbers under thumbnails.
---@field panel_width? integer Width of the thumbnail panel in pixels.
lektra.opt.thumbnail_panel = {}

---@class OptPortal
---@field border_color? Color Portal border color (`Color`).
---@field border_width? integer Portal border width in pixels.
---@field dim_inactive? boolean Dim inactive portals.
---@field respect_parent? boolean Portal respects the parent view's zoom/fit.
---@field enabled? boolean Whether portals are enabled.
---@field split? "vertical"|"horizontal"|"smart" Where the portal opens: beside the document, below it, or whichever suits the shape of the view.
lektra.opt.portal = {}

---@class OptWindow
---@field bg? Color Window background color (`Color`).
---@field fullscreen? boolean Start in fullscreen mode.
---@field title_format? string Printf-style format string for the window title.
---@field initial_size? integer[] Two-element array `{width, height}` for the initial window size.
lektra.opt.window = {}

---@class OptLayout
---@field initial_fit? FitMode Fit mode applied when a document is first opened.
---@field auto_resize? boolean Automatically resize the view to fit when the window resizes.
---@field mode? LayoutMode Page layout mode (single, vertical, horizontal, book, grid).
---@field grid_columns? integer Pages per row in the grid layout, 1 to 32.
---@field spacing? integer Gap between pages in pixels.
lektra.opt.layout = {}

---@class OptStatusbarComponentMode
---@field icon? boolean Show the interaction mode as an icon.
---@field show? boolean Whether the interaction-mode indicator is shown at all.
---@field text? boolean Show the interaction mode as text (e.g. "Select", "Pan").

---@class OptStatusbarComponentPageNumber
---@field show? boolean Show the current page number.

---@class OptStatusbarComponentSession
---@field show? boolean Show the active session name.

---@class OptStatusbarComponentZoom
---@field show? boolean Show the current zoom level.

---@class OptStatusbarComponentFileName
---@field full_path? boolean Show the full file path instead of just the name.
---@field show? boolean Show the file name.

---@class OptStatusbarComponentProgress
---@field show? boolean Show the reading-progress bar.

---@class OptStatusbarComponents
---@field mode? OptStatusbarComponentMode
---@field pagenumber? OptStatusbarComponentPageNumber
---@field session? OptStatusbarComponentSession
---@field zoom? OptStatusbarComponentZoom
---@field filename? OptStatusbarComponentFileName
---@field progress? OptStatusbarComponentProgress

---@alias StatusbarModule "session"|"filename"|"page"|"zoom"|"progress"|"mode"|"portal"|"narrow"

---An item of the statusbar layout: a module name, `"|"` (a gap that takes all the free space), or a table. One of `module`, `text`, `spacer` or `stretch` says what it is; the others place it.
---@class StatusbarLayoutItem
---@field module? StatusbarModule The module to show.
---@field text? string A fixed piece of text, e.g. a separator.
---@field spacer? number A gap of this many pixels.
---@field stretch? number Share of the free space this item takes (default 0: its natural width). A gap with a stretch pushes what follows away from what precedes.
---@field min_width? integer Narrowest width in pixels.
---@field max_width? integer Widest width in pixels.
---@field margin? integer|integer[] Space around it: a number, or `{left, right}`.
---@field align? "left"|"center"|"right" Where it sits inside its slot when the slot is wider.
---@field at? number Place it at this position along the bar (0 to 1) instead of in the flow.
---@field anchor? "left"|"center"|"right" With `at`: which edge of the item is put at that position (default left).

---@alias StatusbarSection StatusbarModule|StatusbarLayoutItem|(StatusbarModule|"|"|StatusbarLayoutItem)[]

---The statusbar laid out in three sections, placed left, center, right. A section you leave out is empty.
---@class StatusbarSections
---@field left? StatusbarSection
---@field center? StatusbarSection
---@field right? StatusbarSection

---@class OptStatusbar
---@field layout? StatusbarSections|StatusbarSections[]|(StatusbarModule|"|"|StatusbarLayoutItem)[]|(StatusbarModule|"|"|StatusbarLayoutItem)[][] Which modules the statusbar shows and where. Example: `{left = {"session", "filename"}, center = "page", right = {"progress", "mode"}}`. A list of such tables is several rows. A flat list also works (items go left to right, `"|"` takes the free space).
---@field padding? integer|integer[] Padding in pixels: one number for all four sides, or a four-element array `{left, top, right, bottom}`. Reading it gives the array.
---@field show? boolean Whether the status bar is shown.
---@field components? OptStatusbarComponents Per-component visibility toggles.
lektra.opt.statusbar = {
    ---@type OptStatusbarComponents
    components = {
        ---@type OptStatusbarComponentMode
        mode = {},
        ---@type OptStatusbarComponentPageNumber
        pagenumber = {},
        ---@type OptStatusbarComponentSession
        session = {},
        ---@type OptStatusbarComponentZoom
        zoom = {},
        ---@type OptStatusbarComponentFileName
        filename = {},
        ---@type OptStatusbarComponentProgress
        progress = {},
    },
}

---@class OptMessageBar
---@field position? "top_left"|"top_right"|"bottom_left"|"bottom_right" Corner of the document area the floating popup is placed in.
---@field style? "floating"|"bar" How messages are shown: a small popup with a close button over the document, or a line above the status bar.
lektra.opt.message_bar = {}

---@class OptZoom
---@field anchor_to_mouse? boolean Zoom anchored to the mouse cursor position.
---@field factor? number Zoom step multiplier applied per scroll tick.
---@field level? number Current zoom level (1.0 = 100%).
lektra.opt.zoom = {}

---@class OptSelection
---@field color? Color Text selection highlight color (`Color`).
---@field copy_on_select? boolean Automatically copy selected text to clipboard.
---@field drag_threshold? integer Pixel distance before a drag is recognized.
lektra.opt.selection = {}

---@class OptCaret
---@field shape? "beam"|"block" Caret shape in caret mode: a thin line before the character, or a block over it.
lektra.opt.caret = {}

---@class OptSplitDimInactive
---@field enabled? boolean Dim the inactive split pane.
---@field opacity? number Opacity of the dimming (0.0–1.0).

---@class OptSplitFocusBorder
---@field color? Color Border color as an RRGGBBAA hex integer (e.g. 0x4FC3F7FF).
---@field enabled? boolean Draw a border around the currently focused split.
---@field width? integer Border thickness in pixels.

---@class OptSplitMaximizeIndicator
---@field color? Color Badge color as an RRGGBBAA hex integer (e.g. 0x2979FFCC).
---@field enabled? boolean Show a badge in the corner of the maximized split.

---@class OptSplit
---@field dim_inactive? OptSplitDimInactive Dimming of the splits that are not focused.
---@field focus_border? OptSplitFocusBorder The border around the focused split.
---@field focus_follows_mouse? boolean Focus a split pane when the mouse enters it.
---@field maximize_indicator? OptSplitMaximizeIndicator The badge shown on a maximized split.
---@field mouse_follows_focus? boolean Warp the mouse to the focused pane.
lektra.opt.split = {
    ---@type OptSplitDimInactive
    dim_inactive = {},
    ---@type OptSplitFocusBorder
    focus_border = {},
    ---@type OptSplitMaximizeIndicator
    maximize_indicator = {},
}

---@class OptScrollbars
---@field auto_hide? boolean Automatically hide scrollbars when idle.
---@field hide_timeout? number Seconds of inactivity before scrollbars hide.
---@field horizontal? boolean Show the horizontal scrollbar.
---@field search_hits? boolean Show search hit markers on the scrollbar track.
---@field only_with_hits? boolean Show the scrollbars only while there are search hits.
---@field size? integer Scrollbar track width in pixels.
---@field vertical? boolean Show the vertical scrollbar.
lektra.opt.scrollbars = {}

---@class OptMinimapViewport
---@field color? Color Outline color (RRGGBBAA).
---@field dim_color? Color Color laid over the part of the page outside the box (RRGGBBAA).
---@field fill? Color Fill color (RRGGBBAA, use a low alpha).
---@field width? number Outline width in pixels (0: no outline).

---@class OptMinimap
---@field animated? boolean Keep the minimap up to date while an animated image plays.
---@field border_color? Color Border color as an RRGGBBAA hex integer (e.g. 0x000000A0).
---@field border_width? integer Border width in pixels (0: no border).
---@field enabled? boolean Show the minimap while zoomed in.
---@field margin? integer Distance from the edges of the view in pixels.
---@field opacity? number Opacity of the minimap (0.0–1.0).
---@field only_focused? boolean Show the minimap only on the focused view, not on the other splits.
---@field position? "top_left"|"top_right"|"bottom_left"|"bottom_right" Corner of the view the minimap is placed in.
---@field render_page? boolean Draw the page in the minimap (off: a plain panel with only the visible area marked).
---@field size? integer Length of the longer side of the minimap in pixels.
---@field viewport? OptMinimapViewport The box marking the visible area.
lektra.opt.minimap = {
    ---@type OptMinimapViewport
    viewport = {},
}

---@class OptJumpMarker
---@field color? Color Jump marker color (`Color`).
---@field enabled? boolean Whether jump markers are shown.
---@field fade_duration? number Duration in seconds for the fade-out animation.
lektra.opt.jump_marker = {}

---@class OptLinksHoverPreview
---@field context? integer Points of the page kept above and below the entry or paragraph the link points at; 0 shows only the entry.
---@field delay? integer Milliseconds to hover before the preview shows.
---@field enabled? boolean Hovering an internal link shows a preview of its target, instead of the tooltip.
---@field height? integer Most height of the preview in pixels (a link to an entry shows just that, so it is often shorter).
---@field highlight? "block"|"line"|"marker"|"none" How the preview shows what the link points at: shade the paragraph there, a line, a square like the jump marker, or nothing (uses jump_marker.color).
---@field page_number? boolean Show the page number of the target under the preview.
---@field width? integer Width of the preview in pixels.

---@class OptLinks
---@field boundary? boolean Draw a boundary box around detected links.
---@field detect_urls? boolean Detect plain-text URLs as clickable links.
---@field enabled? boolean Whether link detection and navigation is active.
---@field hover_preview? OptLinksHoverPreview Preview shown when hovering over an internal link.
---@field url_regex? string Regular expression used to detect URLs (and DOIs by default).
lektra.opt.links = {
    ---@type OptLinksHoverPreview
    hover_preview = {},
}

---@class OptLinkHints
---@field charset? string Characters used to build link hints, e.g. `"asdfghjkl"` for letters (default `"0123456789"`).
---@field bg? Color Link hint background color (`Color`).
---@field fg? Color Link hint foreground/text color (`Color`).
---@field size? number Font size for link hint labels.
lektra.opt.link_hints = {}

---@alias TabsElideMode
---| '"right"'
---| '"left"'
---| '"middle"'
---| '"none"'

---@alias TabsLocation
---| '"top"'
---| '"bottom"'
---| '"left"'
---| '"right"'

---@alias TabsOpenPosition
---| '"end"'           # Append after all existing tabs (default).
---| '"start"'         # Insert at index 0.
---| '"after_current"' # Insert immediately after the current tab.

---@alias TabsCloseButtonMode
---| '"all"'     # Every tab shows its own close button (default).
---| '"current"' # Only the active tab shows a close button.
---| '"hidden"'  # No close buttons at all.

---@class OptTabs
---@field auto_hide? boolean Hide the tab bar when only one tab is open.
---@field close_button_mode? TabsCloseButtonMode When to show the tab close (x) button.
---@field elide_mode? TabsElideMode Where to elide long tab titles.
---@field full_path? boolean Display the full file path as the tab title.
---@field lazy_load? boolean Defer loading of background tabs until they are activated.
---@field location? TabsLocation Where the tab bar sits in the main window.
---@field max_width? integer Widest a tab may be, in pixels along the tab bar (0: no limit).
---@field min_width? integer Narrowest a tab may be, in pixels along the tab bar (0: no limit).
---@field movable? boolean Allow tabs to be dragged and reordered.
---@field open_position? TabsOpenPosition Where a newly opened tab is placed in the tab bar.
---@field scroll_text_on_hover? boolean Scroll a tab title that does not fit while the mouse is over the tab (tabs at the top or bottom).
---@field show? boolean Whether the tab bar is shown.
---@field sleep_after? integer Free the page pictures and caches of a tab that has not been shown for this many seconds; its pages are drawn again when it is shown (0: never).
lektra.opt.tabs = {}

---@class OptPickerHighlightMatches
---@field color? string|integer Color of the match highlight (0xRRGGBBAA or "#RRGGBBAA").
---@field enabled? boolean Highlight the typed text in matching rows.

---@class OptPickerShadow
---@field blur_radius? integer Shadow blur radius in pixels.
---@field enabled? boolean Draw a drop shadow behind the picker.
---@field offset_x? integer Horizontal shadow offset in pixels.
---@field offset_y? integer Vertical shadow offset in pixels.
---@field opacity? integer Shadow opacity (0–255).

---@alias PickerKeys string|string[] One key (`"Up"`) or a list of keys (`{"Up", "Ctrl+P"}`).

---@class OptPickerKeys
---@field accept? PickerKeys Accept the selected row.
---@field collapse? PickerKeys Collapse the selected row.
---@field dismiss? PickerKeys Close the picker.
---@field down? PickerKeys Move the selection down.
---@field expand? PickerKeys Expand the selected row.
---@field history_next? PickerKeys Next search in the picker history.
---@field history_prev? PickerKeys Previous search in the picker history.
---@field page_down? PickerKeys Move the selection a page down.
---@field page_up? PickerKeys Move the selection a page up.
---@field section_next? PickerKeys Jump to the next section.
---@field section_prev? PickerKeys Jump to the previous section.
---@field toggle_structure_mode? PickerKeys Switch between the tree and the flat list.
---@field up? PickerKeys Move the selection up.

---@class OptPicker
---@field width? number Picker widget width (as a fraction of the window or in pixels).
---@field height? number Picker widget height.
---@field border? boolean Draw a border around the picker.
---@field alternating_row_color? boolean Alternate row background colors in the picker list.
---@field show_header? boolean Show the column headers above the picker list.
---@field count_format? string Text shown at the right of the search box with the match count: the first `%s` is the number of matches, the second the total, e.g. `"%s/%s"`. Empty shows nothing.
---@field prompt? string Placeholder text shown in the picker's search box.
---@field scrolloff? integer Rows the selection keeps between itself and the top or bottom of the list while it moves.
---@field max_lines? integer Rows an `emacs` style picker is high, whatever it lists.
---@field style? "floating"|"emacs" Where pickers appear: a card in the middle of the window, or a full-width strip along the bottom (like the Emacs minibuffer; its height is `max_lines` rows).
---@field shadow? OptPickerShadow Drop-shadow sub-table.
---@field keys? OptPickerKeys Keys used in every picker (same actions as `[picker.keys]` in config.toml).
---@field highlight_matches? OptPickerHighlightMatches Highlighting of the typed text in matching picker rows.
lektra.opt.picker = {
    ---@type OptPickerShadow
    shadow = {},
    ---@type OptPickerKeys
    keys = {},
}

---@class OptOutline
---@field highlight_matches? OptPickerHighlightMatches Highlighting of the typed text in matching rows.
---@field width? number Picker widget width (as a fraction of the window or in pixels). Starts from `lektra.opt.picker`'s value.
---@field height? number Picker widget height. Starts from `lektra.opt.picker`'s value.
---@field border? boolean Draw a border around the picker. Starts from `lektra.opt.picker`'s value.
---@field alternating_row_color? boolean Alternate row background colors. Starts from `lektra.opt.picker`'s value.
---@field show_header? boolean Show the column headers above the list. Starts from `lektra.opt.picker`'s value.
---@field count_format? string Text with the match count next to the search box (`%s` = matches, then total). Starts from `lektra.opt.picker`'s value.
---@field shadow? OptPickerShadow Drop-shadow sub-table. Starts from `lektra.opt.picker`'s value.
---@field style? "floating"|"emacs" Where this picker appears: a card in the middle of the window, or a full-width strip along the bottom (like the Emacs minibuffer; its height follows `max_lines`). Starts from `lektra.opt.picker`'s value.
---@field scrolloff? integer Rows the selection keeps between itself and the top or bottom of the list. Starts from `lektra.opt.picker`'s value.
---@field max_lines? integer Rows an `emacs` style picker is high. Starts from `lektra.opt.picker`'s value.
---@field flat_menu? boolean Display the outline as a flat list instead of a tree.
---@field generate_heading_ratio? number Minimum font-size ratio (vs body text) for a line to be treated as a heading by `generate_outline`.
---@field generate_max_levels? integer Maximum number of heading tiers `generate_outline` will produce.
---@field indent_width? integer Pixels to indent each outline level.
---@field preload? boolean Load the outline in the background after a document opens (true), or the first time the outline picker is opened (false).
---@field prompt? string Placeholder text shown in the outline picker's search box.
---@field page_numbers? boolean Show the page number next to each outline entry.
lektra.opt.outline = {}

---@class OptFilePicker
---@field show_unsupported? boolean List files that Lektra does not support as well when the file picker opens (default false). Ctrl+H in the picker shows and hides them.
lektra.opt.file_picker = {}

---@class OptHighlightSearch
---@field highlight_matches? OptPickerHighlightMatches Highlighting of the typed text in matching rows.
---@field width? number Picker widget width (as a fraction of the window or in pixels). Starts from `lektra.opt.picker`'s value.
---@field height? number Picker widget height. Starts from `lektra.opt.picker`'s value.
---@field border? boolean Draw a border around the picker. Starts from `lektra.opt.picker`'s value.
---@field alternating_row_color? boolean Alternate row background colors. Starts from `lektra.opt.picker`'s value.
---@field show_header? boolean Show the column headers above the list. Starts from `lektra.opt.picker`'s value.
---@field count_format? string Text with the match count next to the search box (`%s` = matches, then total). Starts from `lektra.opt.picker`'s value.
---@field shadow? OptPickerShadow Drop-shadow sub-table. Starts from `lektra.opt.picker`'s value.
---@field style? "floating"|"emacs" Where this picker appears: a card in the middle of the window, or a full-width strip along the bottom (like the Emacs minibuffer; its height follows `max_lines`). Starts from `lektra.opt.picker`'s value.
---@field scrolloff? integer Rows the selection keeps between itself and the top or bottom of the list. Starts from `lektra.opt.picker`'s value.
---@field max_lines? integer Rows an `emacs` style picker is high. Starts from `lektra.opt.picker`'s value.
---@field flat_menu? boolean Display search results as a flat list.
---@field prompt? string Placeholder text shown in the highlight-search picker's search box.
lektra.opt.highlight_search = {}

---@class OptCommandPalette
---@field highlight_matches? OptPickerHighlightMatches Highlighting of the typed text in matching rows.
---@field width? number Picker widget width (as a fraction of the window or in pixels). Starts from `lektra.opt.picker`'s value.
---@field height? number Picker widget height. Starts from `lektra.opt.picker`'s value.
---@field border? boolean Draw a border around the picker. Starts from `lektra.opt.picker`'s value.
---@field alternating_row_color? boolean Alternate row background colors. Starts from `lektra.opt.picker`'s value.
---@field show_header? boolean Show the column headers above the list. Starts from `lektra.opt.picker`'s value.
---@field count_format? string Text with the match count next to the search box (`%s` = matches, then total). Starts from `lektra.opt.picker`'s value.
---@field shadow? OptPickerShadow Drop-shadow sub-table. Starts from `lektra.opt.picker`'s value.
---@field style? "floating"|"emacs" Where this picker appears: a card in the middle of the window, or a full-width strip along the bottom (like the Emacs minibuffer; its height follows `max_lines`). Starts from `lektra.opt.picker`'s value.
---@field scrolloff? integer Rows the selection keeps between itself and the top or bottom of the list. Starts from `lektra.opt.picker`'s value.
---@field max_lines? integer Rows an `emacs` style picker is high. Starts from `lektra.opt.picker`'s value.
---@field prompt? string Placeholder text shown in the command palette input.
---@field vscrollbar? boolean Show a vertical scrollbar in the command palette.
---@field shortcuts? boolean Show keyboard shortcuts next to commands.
---@field description? boolean Show command descriptions in the palette.
---@field sort_by_frequency? boolean Sort commands by how often you've picked them from the palette (most-used first, smex-style). Usage counts persist across sessions when persist_frequency is true.
---@field persist_frequency? boolean Persist command-palette usage counts to disk so sort_by_frequency ranking survives across restarts. When false, usage is still tracked for the current session but nothing is loaded/saved to disk.
lektra.opt.command_palette = {}

---@class OptLLMView
---@field api_key? string API key for the LLM endpoint (empty for local models).
---@field api_url? string Chat-completions URL of the LLM endpoint.
---@field auto_run? boolean Run the Lua the assistant writes as soon as its reply is complete, without pressing Run.
---@field dock_area? "left"|"right"|"top"|"bottom" Where the panel is docked.
---@field extra_body? table Extra fields merged into every request body.
---@field font_size? number Font size in points of the text in the panel; 0 uses the application's font size.
---@field max_history_messages? integer Only send the last N of your messages (with the replies after them) to the model; 0 sends the whole chat.
---@field model? string Model name sent with each request.
---@field save_history? boolean Save chats to disk so they can be reopened from the History menu.
---@field separate_window? boolean Show the panel in a separate window.
---@field at_startup? boolean Open the LLM panel when Lektra starts.
---@field timeout? integer Seconds to wait for the LLM server without any data from it; 0 waits forever.
---@field tools? boolean Let the assistant use tools (run_command, run_lua, lookup_api) and look up the Lua API on demand instead of receiving all of it with every request. Turn off for models without tool calling.
lektra.opt.llm_view = {}

---@class OptMenubar
---@field show? boolean Show the menu bar.
---@field icons? boolean Show standard icons next to menubar items (toggles Qt::AA_DontShowIconsInMenus).
lektra.opt.menubar = {}

---@class OptLaserPointerTrail
---@field enabled? boolean Draw a fading trail while the left mouse button is held.
---@field fade_ms? integer How long the trail takes to fade, in milliseconds.

---@class OptLaserPointer
---@field color? string|integer Laser pointer color (0xRRGGBBAA or "#RRGGBBAA").
---@field size? integer Laser pointer size in pixels.
---@field trail? OptLaserPointerTrail The fading trail of the laser pointer.
lektra.opt.laser_pointer = {
    ---@type OptLaserPointerTrail
    trail = {},
}

---@class OptPresentation
---@field hide_cursor_ms? integer Hide the mouse cursor after it has been idle for this many milliseconds (0 to never hide it).
---@field fullscreen? boolean Go fullscreen when presentation mode starts.
---@field fit_mode? FitMode Page fit mode used in presentation mode.
---@field layout? LayoutMode|nil Page layout used in presentation mode; nil keeps the current layout.
---@field show_statusbar? boolean Keep the statusbar visible in presentation mode.
---@field laser_on_start? boolean Turn the laser pointer on when presentation mode starts.
---@field allowed_actions? string[] Extra actions that stay usable in presentation mode, besides navigation.
lektra.opt.presentation = {}

---@class OptReflow
---@field font_family? string Font family for reflowable documents (installed font, serif, sans-serif or monospace); empty keeps the document's own.
---@field font_size? number Font size in points.
---@field line_spacing? number Line spacing as a multiple of the font size; 0 keeps the document's own.
lektra.opt.reflow = {}

---@class OptRenderingAntialiasing
---@field adaptive? boolean Draw slow pages without antialiasing while zooming or scrolling, then sharpen them once the view settles.
---@field adaptive_threshold_ms? integer Render time in milliseconds above which a page is drawn without antialiasing while the view is changing.
---@field bits? integer How many bits of antialiasing MuPDF uses when drawing pages (0, 2, 4, 6 or 8; 0 turns it off, other values are rounded).
---@field enabled? boolean Enable antialiasing for page rendering.

---@class OptRenderingPageShadow
---@field color? Color Color of the shadow as an RRGGBBAA hex integer (e.g. 0x00000030); the alpha is how strong it is at the edge of the page.
---@field enabled? boolean Draw a shadow under each page.
---@field offset_y? integer How far the shadow is dropped below the page, in pixels.
---@field radius? integer How far the shadow reaches around the page, in pixels.

---@class OptRendering
---@field antialiasing? OptRenderingAntialiasing Antialiasing of the rendered pages.
---@field page_shadow? OptRenderingPageShadow The soft shadow under each page.
---@field text_antialiasing? boolean Enable text-specific antialiasing.
---@field smooth_pixmap_transform? boolean Use smooth (bilinear) scaling for pixmaps.
---@field checkerboard? boolean Draw a checkerboard behind the transparent parts of an image file (default true). Copies, exports and prints do not have it.
---@field backend? Backend Rendering backend
---@field dpr? number|table<string, number> Device pixel ratio: a single number for every screen, or a table keyed by screen name (e.g. `{ ["eDP-1"] = 1.5, ["HDMI-A-1"] = 1.0 }`). 0 (the default) uses the ratio the screen reports.
lektra.opt.rendering = {
    ---@type OptRenderingAntialiasing
    antialiasing = {},
    ---@type OptRenderingPageShadow
    page_shadow = {},
}

---@class OptBehaviorHighContrast
---@field black_point? integer Pixel value ≤ this becomes pure black (0-255).
---@field enabled? boolean High-contrast tone stretch applied after tint / invert (accessibility).
---@field white_point? integer Pixel value ≥ this becomes pure white (0-255).

---@class OptBehaviorTextWeight
---@field enabled? boolean Thicken page text slightly while rendering (helps thin serif text when zoomed out or inverted).
---@field only_inverted? boolean Only thicken text while colours are inverted.
---@field strength? number Extra stroke width added to text, in screen pixels.

---@class OptBehavior
---@field auto_reload? boolean Automatically reload the document when the file changes on disk.
---@field auto_scroll? boolean Scroll to keep an out-of-view text selection visible.
---@field smooth_scroll? boolean Glide when scrolling with the mouse wheel or the scroll and half page commands.
---@field kinetic_scroll? boolean Touchscreen: scroll by dragging a finger, and keep moving after a flick (off: a finger selects text).
---@field keep_view? boolean Keep the same part of the page in view when going to the next or previous page (off: center the view on the new page).
---@field save_mode? "overwrite"|"ask"|"suffix" Where saving writes: into the open file, or to a new file (asked for, or `name_annotated.ext`) that the view then follows.
---@field cache_pages? integer Number of rendered pages to keep in the page cache.
---@field text_cache_size? integer Number of pages whose extracted text is kept in memory (search and text selection).
---@field stext_page_cache_size? integer Number of structured text pages kept in memory for text selection and the caret.
---@field message_log_size? integer Number of messages kept for the messages tab (the `messages` command); the oldest are dropped first.
---@field cache_password? boolean Keep the password for encrypted PDFs in memory so auto-reload can re-authenticate.
---@field close_on_last_tab? boolean Quit LEKTRA when the last tab is closed (confirm_on_quit still applies).
---@field confirm_on_quit? boolean Show a confirmation dialog before quitting.
---@field dont_invert_images? boolean Exclude images from colour inversion and high-contrast stretch.
---@field high_contrast? OptBehaviorHighContrast High-contrast tone stretch applied after tint / invert (accessibility).
---@field text_weight? OptBehaviorTextWeight Synthetic bolding of page text.
---@field invert_mode? boolean Start with colour inversion enabled.
---@field max_image_size_mb? integer Maximum size of an image to load, in MB; larger images are not loaded. 0 means no limit.
---@field mupdf_store_size? integer Maximum size of MuPDF's internal decoded-image / glyph store, in MB.
---@field num_recent_files? integer Maximum number of recent files to list (negative for no limit). 0 also forgets the last visited pages.
---@field open_last_visited? boolean Reopen the last visited document on startup.
---@field page_history_limit? integer Number of positions kept in each view for going back and forward (default 25); a jump can take two. The TOML key is `page_history`.
---@field preload_pages? integer Number of pages to pre-render ahead of the current page.
---@field recent_files? boolean Track recently opened files.
---@field remember_last_visited? boolean Remember and restore the last visited page.
---@field single_instance? boolean Enforce a single application instance.
---@field undo_limit? integer Maximum number of undo steps.
lektra.opt.behavior = {
    ---@type OptBehaviorHighContrast
    high_contrast = {},
    ---@type OptBehaviorTextWeight
    text_weight = {},
}

---@class OptPreviewSizeRatio
---@field width? number Width of the preview as a fraction of the window width.
---@field height? number Height of the preview as a fraction of the window height.

---@class OptPreview
---@field size_ratio? OptPreviewSizeRatio Table with `width` and `height` ratio fields.
---@field border_radius? integer Corner radius of the preview popup in pixels.
---@field close_on_click_outside? boolean Close the preview when clicking outside it.
---@field opacity? number Opacity of the preview popup (0.0–1.0).
lektra.opt.preview = {}

---@class OptUpdates
---@field check? boolean Check once a day, in the background, whether a newer release is available. The check_for_updates command works whatever this is.
---@field whats_new? boolean After an update, show a banner that opens the list of changes.
lektra.opt.updates = {}

---@class OptDonate
---@field reminders? boolean Now and then show a small banner saying that Lektra can be supported (rarely, and "Don't ask again" turns it off).
lektra.opt.donate = {}

---@class OptMisc
---@field color_dialog_colors? string[] Preset colours shown in the colour picker (e.g. `"#FF112233"`).
lektra.opt.misc = {}

-- ###########################################################
-- The options of one view (`View:opt()`)

--- The sections of the options that a view has of its own: the ones that make
--- sense for a single view. The others (tabs, statusbar, window, pickers, ...)
--- belong to the application and only exist in `lektra.opt`.
---@class ViewOptions
---@field page OptPage
---@field search OptSearch
---@field annotations OptAnnotations
---@field layout OptLayout
---@field reflow OptReflow
---@field zoom OptZoom
---@field selection OptSelection
---@field split OptSplit
---@field scrollbars OptScrollbars
---@field minimap OptMinimap
---@field jump_marker OptJumpMarker
---@field links OptLinks
---@field link_hints OptLinkHints
---@field rendering OptRendering
---@field behavior OptBehavior

-- ###########################################################
-- The global defaults only (`lektra.opt_global`)

--- Every section of the options, as in `lektra.opt`. Writing one here changes the
--- default for views created later, and not the current view (Vim's `:setglobal`;
--- `lektra.opt` is `:set`, and `View:opt()` is `:setlocal`).
---@class GlobalOptions
---@field page? OptPage
---@field synctex? OptSynctex
---@field search? OptSearch
---@field annotations? OptAnnotations
---@field thumbnail_panel? OptThumbnailPanel
---@field portal? OptPortal
---@field window? OptWindow
---@field layout? OptLayout
---@field statusbar? OptStatusbar
---@field reflow? OptReflow
---@field zoom? OptZoom
---@field selection? OptSelection
---@field split? OptSplit
---@field scrollbars? OptScrollbars
---@field minimap? OptMinimap
---@field jump_marker? OptJumpMarker
---@field links? OptLinks
---@field link_hints? OptLinkHints
---@field tabs? OptTabs
---@field picker? OptPicker
---@field outline? OptOutline
---@field highlight_search? OptHighlightSearch
---@field command_palette? OptCommandPalette
---@field rendering? OptRendering
---@field behavior? OptBehavior
---@field preview? OptPreview
---@field updates? OptUpdates
---@field file_picker? OptFilePicker
---@field donate? OptDonate
---@field misc? OptMisc
---@field llm_view? OptLLMView
---@field menubar? OptMenubar
---@field laser_pointer? OptLaserPointer
---@field presentation? OptPresentation

---@type GlobalOptions
lektra.opt_global = {}
