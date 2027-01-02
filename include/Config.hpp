#pragma once

#include "DocumentView.hpp"
#include "GraphicsView.hpp"

#include <QColor>
#include <QHash>
#include <Qt>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

struct Config
{
    struct MouseBinding
    {
        Qt::MouseButton button           = Qt::NoButton;
        Qt::KeyboardModifiers modifiers  = Qt::NoModifier;
        GraphicsView::MouseAction action = GraphicsView::MouseAction::None;

        bool isValid() const noexcept
        {
            return button != Qt::NoButton;
        }
    };

    QHash<QString, QStringList> keybinds;
    std::vector<MouseBinding> mousebinds{
#ifdef WITH_SYNCTEX
        {Qt::LeftButton, Qt::ShiftModifier,
         GraphicsView::MouseAction::SynctexJump},
#endif
        {Qt::LeftButton, Qt::ControlModifier,
         GraphicsView::MouseAction::Portal},
    };

    // @section page
    // @section_desc Page options struct
    // @section_type struct
    // @section_added 0.6.4
    struct Page
    {
        // @desc Page background color
        // @type str
        // @default "#FFFFFFFF"
        // @added 0.6.4
        uint32_t bg = 0xFFFFFFFF;

        // @desc Page foreground color
        // @type str
        // @default "#000000FF"
        // @added 0.6.4
        uint32_t fg = 0x000000FF;
    } page;
    // @endsection

#ifdef WITH_SYNCTEX
    // @section synctex
    // @section_desc Synctex options struct
    // @section_type struct
    // @section_added 0.6.9
    struct Synctex
    {
        // @desc Enable synctex support
        // @type bool
        // @default true
        // @added 0.6.9
        bool enabled = true;

        // @desc Synctex editor command
        // @type str
        // @default ""
        // @added 0.3.0
        QString editor_command = QString();
    } synctex;
    // @endsection
#endif

    // @section search
    // @section_desc Search options struct
    // @section_type struct
    // @section_added 0.6.0
    struct Search
    {

        // @desc Search match count color
        // @type str
        // @default "#55500033"
        // @added 0.6.5
        uint32_t match_color = 0x55500033;

        // @desc Search match index color
        // @type str
        // @default "#55FF0055"
        // @added 0.6.5
        uint32_t index_color = 0x55FF0055;

        // @desc {
        // Progressive search (renders results progressively when enabled,
        // which can speed up search on large documents)
        // }
        // @type bool
        // @default true
        // @added 0.6.8
        bool progressive = true;

        // @desc {
        // Highlight all search matches (if false, only the current match
        // is highlighted)
        // }
        // @type bool
        // @default true
        // @added 0.6.8
        bool highlight_matches = true;

        // @desc {
        // When true, the "next" match is always the next index in the results
        // list. When false, like in vim, "next" and "previous" are relative to
        // where you are: once you have scrolled away from the current match,
        // they go to the first match after the top of the view, or the last
        // one before it.
        // }
        // @type bool
        // @default false
        // @added 0.6.9
        bool absolute_jump = false;

        // @desc {
        // Search while typing in the search bar. Enter keeps the match that is
        // shown, Escape goes back to where you were
        // }
        // @type bool
        // @default false
        // @added 0.9.0
        bool incremental = false;

    } search;
    // @endsection

    // @section annotations
    // @section_desc Annotation options struct
    // @section_type struct
    // @section_added 0.6.5
    struct Annotations
    {
        // @section Annotations.[Type]
        // @section_desc {
        // Base annotation options struct (common to all annotation types)
        // }
        // @section_type struct
        // @section_added 0.6.5
        struct Base
        {
            // @section Annotations.[Type].glow
            // @section_desc The glow shown around an annotation on hover
            // @section_type struct
            // @section_added 0.8.1
            struct Glow
            {
                // @desc Enable hover effect (e.g., glow on highlight)
                // @type bool
                // @default true
                // @added 0.8.1
                bool enabled = true;

                // @desc Glow color (on hover)
                // @type str
                // @default "#FF5000AA"
                // @added 0.8.1
                uint32_t color = 0xFF5000AA;

                // @desc Glow width in pixels
                // @type int
                // @default 5
                // @added 0.8.1
                int width = 5;
            } glow;

            // @section Annotations.[Type].comment
            // @section_desc {
            // The comment of an annotation: its tooltip and its marker
            // }
            // @section_type struct
            // @section_added 0.8.1
            struct Comment
            {
                // @desc { Show comment text in tooltip on hover (if comment
                // exists) }
                // @type bool
                // @default true
                // @added 0.8.1
                bool tooltip = true;

                // @desc {
                // Show marker in the corner of the annotation (if comment
                // exists). Popup annotations have no marker
                // }
                // @type bool
                // @default true
                // @added 0.8.1
                bool marker = true;

                // @desc {
                // Draw LaTeX formulas of the comment in the tooltip: `$x^2$`
                // inline, `$$...$$` or `\[...\]` on a line of their own.
                // Needs a build with MicroTeX (`WITH_MICROTEX`)
                // }
                // @type bool
                // @default true
                // @added 0.8.1
                bool latex = true;

                // @desc Font size for the comment tooltip (in points)
                // @type int
                // @default 12
                // @added 0.8.1
                int font_size = 12;
            } comment;
        };
        // @endsection

        // The glow every annotation type starts from; annotations.<type>.glow
        // overrides it (see Config.cpp)
        Base::Glow glow;

        // @section annotations.popup
        // @section_desc Popup annotation options struct
        // @section_type struct
        // @section_added 0.6.5
        struct Popup : public Base
        {
        } popup;
        // @endsection

        // @section Annotations.Rect
        // @section_desc Rect annotation options struct
        // @section_type struct
        // @section_added 0.6.5
        struct Rect : public Base
        {
            // @desc Fill color for rect annotations
            // @type str
            // @default "#55FF5588"
            // @added 0.6.5
            uint32_t color = 0x55FF5588;
        } rect;
        // @endsection

        // @section annotations.highlight
        // @section_desc Highlight annotation options struct
        // @section_type struct
        // @section_added 0.6.5
        struct Highlight : public Base
        {
            // @desc Fill color for rect annotations
            // @type str
            // @default "#55FF5588"
            // @added 0.6.5
            uint32_t color = 0x55FF5588;
        } highlight;
        // @endsection

        // @section annotations.underline
        // @section_desc {
        // Underline annotation options struct. PDF has no setting for how an
        // underline looks, so Lektra draws the ones it creates itself, as set
        // here
        // }
        // @section_type struct
        // @section_added 0.8.0
        struct Underline : public Base
        {
            // @desc Color of new underlines
            // @type str
            // @default "#E53935FF"
            // @added 0.8.0
            uint32_t color = 0xE53935FF;

            // @desc {
            // Thickness of the line, as a fraction of the height of the
            // underlined text (0.0625 is what Acrobat and MuPDF draw)
            // }
            // @type float
            // @default 0.0625
            // @added 0.8.0
            float thickness = 0.0625f;

            // @desc {
            // How far above the bottom of the underlined text the line is, as
            // a fraction of its height (Acrobat and MuPDF use 0.14, which sits close to the text)
            // }
            // @type float
            // @default 0.05
            // @added 0.8.0
            float offset = 0.05f;

            // @desc Line style
            // @type str
            // @choice solid, dashed, dotted
            // @default solid
            // @added 0.8.0
            enum class Style
            {
                Solid = 0,
                Dashed,
                Dotted
            };
            Style style = Style::Solid;
        } underline;
        // @endsection

        // @section annotations.redact
        // @section_desc Redaction options struct
        // @section_type struct
        // @section_added 0.8.0
        struct Redact
        {
            // @desc {
            // After applying redactions, ask where to save the redacted copy
            // (offering `name_redacted.pdf`) instead of leaving the changes
            // unsaved in the open file, so the original is never overwritten
            // by mistake
            // }
            // @type bool
            // @default true
            // @added 0.8.0
            bool save_to_new_file = true;
        } redact;
        // @endsection

    } annotations;
    // @endsection

    // @section thumbnail_panel
    // @section_desc Thumbnail panel options struct
    // @section_type struct
    // @section_added 0.6.9
    struct ThumbnailPanel
    {
        // @desc Show page number below page thumbnail
        // @type bool
        // @default true
        // @added 0.6.9
        bool page_numbers = true;

        // @desc {
        // Relative width of the thumbnail panel (compared to the main
        // view)
        // }
        // @type float
        // @default 0.15
        // @added 0.6.9
        float panel_width = 0.15f;

        // @desc {
        // Font size (in points) for page number labels in the thumbnail
        // panel
        // }
        // @type int
        // @default 10
        // @added 0.7.4
        int font_size = 10;

        // @desc {
        // Highlight the thumbnail of the currently visible page with a
        // border
        // }
        // @type bool
        // @default true
        // @added 0.7.4
        bool highlight_current_page = true;

        // @desc {
        // Automatically scroll the thumbnail panel to keep the
        // currently visible page's thumbnail in view as pages change
        // }
        // @type bool
        // @default true
        // @added 0.7.8
        bool sync_scroll = true;
    } thumbnail;
    // @endsection

    // @section portal
    // @section_desc Portal options struct
    // @section_type struct
    // @section_added 0.6.4
    struct Portal
    {
        // @desc Portal border color
        // @type str
        // @default "#FFFFFFAA"
        // @added 0.6.4
        uint32_t border_color = 0xFFFFFFAA;

        // @desc Enable portal ability
        // @type bool
        // @default true
        // @added 0.6.4
        bool enabled = true;

        // @desc Portal border width
        // @type int
        // @default 5
        // @added 0.6.4
        int border_width = 5;

        // @desc {
        // Respect parent's destruction (if parent closes, close the
        // portal too)
        // }
        // @type bool
        // @default true
        // @added 0.6.4
        bool respect_parent = true;

        // @desc Dim inactive for portal views too
        // @type bool
        // @default false
        // @added 0.6.5
        bool dim_inactive = false;

        // @desc {
        // Where the portal view opens: "vertical" (beside the document),
        // "horizontal" (below it) or "smart" (beside it when the view is
        // wider than tall, below it otherwise)
        // }
        // @type str
        // @default "vertical"
        // @added 0.7.4
        QString split = "vertical";
    } portal;
    // @endsection

    // @section window
    // @section_desc Window options struct
    // @section_type struct
    // @section_added 0.3.0
    struct Window
    {
        // @desc Background color
        // @type str
        // @default "#00000000"
        // @added 0.3.0
        uint32_t bg = 0x00000000;

        // @desc Set the window fullscreen
        // @type bool
        // @default false
        // @added 0.3.0
        bool fullscreen = false;

        // @desc Title format for the window title
        // @type str
        // @default "%1 - lektra"
        // @added 0.3.0
        QString title_format = "%1 - lektra";

        // Required for documentation parsing, do not remove
        using WindowSize = std::array<int, 2>;

        // @desc Initial size of the window
        // @type table
        // @default 600,400
        // @added 0.6.3
        WindowSize initial_size = {600, 400}; // width, height; -1 for default
    } window;
    // @endsection

    // @section layout
    // @section_desc Layout options struct
    // @section_type struct
    // @section_added 0.5.1
    struct Layout
    {

        // @desc Initial page layout mode
        // @type str
        // @choice vertical, horizontal, single, book, grid
        // @default vertical
        // @added 0.5.1
        DocumentView::LayoutMode mode = DocumentView::LayoutMode::VERTICAL;

        // @desc Initial page fit mode
        // @default width
        // @choice width, height, window
        // @added 0.5.1
        DocumentView::FitMode initial_fit = DocumentView::FitMode::Width;

        // @desc Apply auto fit when resizing window
        // @type bool
        // @default false
        // @added 0.5.1
        bool auto_resize = false;

        // @desc Page spacing in pixels
        // @type int
        // @default 12
        // @added 0.5.1
        int spacing = 12;

        // @desc {
        // Pages per row in the grid layout (layout.mode = "grid"), from 1 to
        // 32
        // }
        // @type int
        // @default 3
        // @added 0.8.0
        int grid_columns = 3;
    } layout;
    // @endsection

    // @section statusbar
    // @section_desc Statusbar options struct
    // @section_type struct
    // @section_added 0.5.5
    struct Statusbar
    {
        // @desc Show statusbar
        // @type bool
        // @default true
        // @added 0.5.5
        bool show = true;

        using Padding   = std::array<int, 4>;
        // @desc Padding
        // @type table
        // @note { Order is left, top, right, down. A single number sets all
        // four }
        // @default [2, 2, 2, 2]
        // @added 0.5.5
        Padding padding = {2, 2, 2, 2};

        // @desc {
        // Which modules the statusbar shows and where. A list of items is one
        // row, a list of lists is several rows. The modules are session,
        // filename, page, zoom, progress, mode, portal and narrow. Items are
        // placed from left to right, and the free space goes to the gaps: "|"
        // is a gap that takes all of it, { stretch = 2 } a gap that takes
        // twice the share of another, { spacer = 12 } a gap of 12 px. A module
        // can also be a table, { module = "filename", stretch = 1,
        // min_width = 80, max_width = 400, margin = 4, align = "right" }, and
        // with at (0 to 1, the position along the bar) and anchor ("left",
        // "center" or "right", the edge of the item put there) it is placed
        // at a fixed position instead: { module = "page", at = 0.5, anchor =
        // "center" }. { text = "|" } shows a piece of text, for example a
        // separator. A module that is not listed is not shown. An item placed with at
        // that would overlap another item is moved right or left out of the way,
        // or left out if there is no room
        // }
        // @type list
        // @default { left = ["session", "filename", "portal", "narrow"],
        // center = "page", right = ["progress", "mode"] }
        // @added 0.7.9
        QList<QVariant> layout = {QVariantMap{
            {"left", QVariantList{"session", "filename", "portal", "narrow"}},
            {"center", "page"},
            {"right", QVariantList{"progress", "mode"}}}};

        // @section statusbar.component
        // @section_desc {
        // Statusbar component options struct. These are individual component
        // in the statusbar that can be toggled on/off independently of the
        // entire statusbar visibility.
        // }
        // @section_type struct
        // @section_added 0.7.0
        struct component
        {
            struct Session
            {
                // @desc Show session name in the statusbar (if in session)
                // @type bool
                // @default true
                // @added 0.7.0
                bool show = true;
            } session;

            // @section statusbar.component.filename
            // @section_desc File name component options struct
            // @section_type struct
            // @section_added 0.7.0
            struct FileName
            {
                // @desc Show file info
                // @type bool
                // @default true
                // @added 0.7.0
                bool show = true;

                // @desc Show the full path instead of just the file name
                // @type bool
                // @default false
                // @added 0.7.0
                bool full_path = false;
            } filename;
            // @endsection

            // @section statusbar.component.pagenumber
            // @section_desc Page number component options struct
            // @section_type struct
            // @section_added 0.7.0
            struct PageNumber
            {
                // @desc Show page number
                // @type bool
                // @default true
                // @added 0.7.0
                bool show = true;

            } pagenumber;
            // @endsection

            // @section statusbar.component.zoom
            // @section_desc Zoom component options struct
            // @section_type struct
            // @section_added 0.7.0
            struct Zoom
            {
                // @desc Show page number
                // @type bool
                // @default true
                // @added 0.7.0
                bool show = true;

            } zoom;
            // @endsection

            // @section statusbar.component.progress
            // @section_desc Page progress component options struct
            // @section_type struct
            // @section_added 0.7.0
            struct Progress
            {
                // @desc Show page progress
                // @type bool
                // @default true
                // @added 0.7.0
                bool show = true;

            } progress;
            // @endsection

            // @section statusbar.component.mode
            // @section_desc Interaction mode options struct
            // @section_type struct
            // @section_added 0.7.0
            struct Mode
            {
                // @desc Show interaction mode in the statusbar
                // @type bool
                // @default true
                // @added 0.7.0
                bool show = true;

                // @desc Show interaction mode in text (e.g., "Select", "Pan")
                // @type bool
                // @default true
                // @added 0.7.0
                bool text = true;

                // @desc Show interaction mode as an icon
                // @type bool
                // @default false
                // @added 0.7.0
                bool icon = true;
            } mode;

        } component;

    } statusbar;
    // @endsection

    // @section message_bar
    // @section_desc Message bar options struct
    // @section_type struct
    // @section_added 0.9.0
    struct MessageBar
    {
        // @desc {
        // How messages are shown: `floating` is a small popup with a close
        // button over the document, `bar` is a line above the status bar
        // }
        // @type str
        // @choice floating, bar
        // @default floating
        // @added 0.9.0
        enum class Style
        {
            Floating = 0,
            Bar
        };
        Style style = Style::Floating;

        // @desc Corner of the document area the floating popup is placed in
        // @type str
        // @choice top_left, top_right, bottom_left, bottom_right
        // @default bottom_left
        // @added 0.9.0
        enum class Position
        {
            TopLeft = 0,
            TopRight,
            BottomLeft,
            BottomRight
        };
        Position position = Position::BottomLeft;
    } message_bar;
    // @endsection

    // @section zoom
    // @section_desc Zoom options struct
    // @section_type struct
    // @section_added 0.3.0
    struct Zoom
    {

        // @desc { Zoom level a document starts at, set before
        // `layout.initial_fit` is applied }
        // @type float
        // @default 0.5f
        // @added 0.3.0
        float level = 0.5f;

        // @desc Zoom factor
        // @type float
        // @default 1.25f
        // @added 0.3.0
        float factor = 1.25f;

        // @desc Anchor zoom to mouse position (instead of center of the view)
        // @type bool
        // @default true
        // @added 0.6.7
        bool anchor_to_mouse = true;

    } zoom;
    // @endsection

    // @section reflow
    // @section_desc Text style for reflowable documents (EPUB, FB2, MOBI)
    // @section_type struct
    // @section_added 0.7.9
    struct Reflow
    {
        // @desc {
        // Font family for the text (any installed font, or serif,
        // sans-serif, monospace). Empty uses the document's own fonts
        // }
        // @type str
        // @default ""
        // @added 0.7.9
        QString font_family = QString();

        // @desc Font size in points
        // @type float
        // @default 11.0f
        // @added 0.7.9
        float font_size = 11.0f;

        // @desc {
        // Line spacing as a multiple of the font size (e.g. 1.4). 0 uses
        // the document's own spacing
        // }
        // @type float
        // @default 0.0f
        // @added 0.7.9
        float line_spacing = 0.0f;

    } reflow;
    // @endsection

    // @section selection
    // @section_desc Selection options struct
    // @section_type struct
    // @section_added 0.5.1
    struct Selection
    {
        // @desc Threshold in pixels before actually starting the selection
        // @type int
        // @default 50
        // @added 0.5.1
        int drag_threshold = 50;

        // @desc Copy on text selection
        // @type bool
        // @default false
        // @added 0.6.3
        bool copy_on_select = false;

        // @desc Selection color
        // @type str
        // @default "#0000FF55"
        // @added 0.5.1
        uint32_t color = 0x0000FF55;

    } selection;
    // @endsection

    // @section caret
    // @section_desc Caret mode options struct
    // @section_type struct
    // @section_added 0.8.1
    struct Caret
    {
        // @desc {
        // Shape of the caret: `beam` is a thin line before the character,
        // `block` covers the character it is on
        // }
        // @type str
        // @choice beam, block
        // @default block
        // @added 0.8.1
        enum class Shape
        {
            Beam = 0,
            Block
        };
        Shape shape = Shape::Block;
    } caret;
    // @endsection

    // @section split
    // @section_desc Split options struct
    // @section_type struct
    // @section_added 0.6.2
    struct Split
    {
        // @desc Focus of split follows the mouse
        // @type bool
        // @default true
        // @added 0.6.2
        bool focus_follows_mouse = true;

        // @desc Moving mouse changes the focus
        // @type bool
        // @default true
        // @added 0.6.2
        bool mouse_follows_focus = true;

        // @desc Gap between splits in pixels
        // @type int
        // @default 4
        // @added 0.7.9.1
        int gap = 4; // gap between splits in pixels

        // @section split.dim_inactive
        // @section_desc Dimming of the splits that are not focused
        // @section_type struct
        // @section_added 0.8.1
        struct DimInactive
        {
            // @desc Dims splits that are not currently focused
            // @type bool
            // @default false
            // @added 0.8.1
            bool enabled = false;

            // @desc Opacity of the dimming [0-1] (0 is no dim, 1 is fully
            // dimmed)
            // @type float
            // @default 0.5f
            // @added 0.8.1
            float opacity = 0.5f;
        } dim_inactive;

        // @section split.focus_border
        // @section_desc The border around the focused split
        // @section_type struct
        // @section_added 0.8.1
        struct FocusBorder
        {
            // @desc Show a border around the focused split
            // @type bool
            // @default false
            // @added 0.8.1
            bool enabled = false;

            // @desc Color of the border
            // @type str
            // @default "#4FC3F7FF"
            // @added 0.8.1
            uint32_t color = 0x4FC3F7FF;

            // @desc Width of the border in pixels
            // @type int
            // @default 2
            // @added 0.8.1
            int width = 2;
        } focus_border;

        // @section split.maximize_indicator
        // @section_desc The badge shown on a maximized split
        // @section_type struct
        // @section_added 0.8.1
        struct MaximizeIndicator
        {
            // @desc Show a badge in the corner of a maximized split
            // @type bool
            // @default true
            // @added 0.8.1
            bool enabled = true;

            // @desc Color of the badge
            // @type str
            // @default "#2979FFCC"
            // @added 0.8.1
            uint32_t color = 0x2979FFCC;
        } maximize_indicator;
    } split;
    // @endsection

    // @section scrollbars
    // @section_desc Scrollbars options struct
    // @section_type struct
    // @section_added 0.5.1
    struct Scrollbars
    {
        // @desc Show the horizontal scrollbar
        // @type bool
        // @default true
        // @added 0.5.4
        bool horizontal = true;

        // @desc Show the vertical scrollbar
        // @type bool
        // @default true
        // @added 0.5.4
        bool vertical = true;

        // @desc Show the search hits in scrollbar
        // @type bool
        // @default true
        // @added 0.5.1
        bool search_hits = true;

        // @desc { Show the scrollbars only while there are search hits
        // (`vertical` and `horizontal` still apply) }
        // @type bool
        // @default false
        // @added 0.8.1
        bool only_with_hits = false;

        // @desc Auto hide after timeout
        // @type bool
        // @default true
        // @added 0.5.4
        bool auto_hide = true;

        // @desc Size of the scrollbar in pixels
        // @type int
        // @default 12
        // @added 0.5.4
        int size = 12;

        // @desc Inactive timeout after which to hide the scrollbar
        // @type float
        // @default 1.5
        // @added 0.5.4
        float hide_timeout = 1.5; // seconds of inactivity before hiding
    } scrollbars;
    // @endsection

    // @section minimap
    // @section_desc {
    // A small overview of the current page in a corner of the view, shown
    // while zoomed in so that the page does not fit. It marks the visible
    // area; click or drag in it to move there. Works for documents and images
    // }
    // @section_type struct
    // @section_added 0.8.0
    struct Minimap
    {
        // @desc Show the minimap while zoomed in
        // @type bool
        // @default true
        // @added 0.8.0
        bool enabled = true;

        // @desc Show the minimap only on the focused view, not on the other
        // splits
        // @type bool
        // @default false
        // @added 0.8.0
        bool only_focused = false;

        // @desc Corner of the view the minimap is placed in
        // @type str
        // @choice top_left, top_right, bottom_left, bottom_right
        // @default bottom_right
        // @added 0.8.0
        enum class Position
        {
            TopLeft = 0,
            TopRight,
            BottomLeft,
            BottomRight
        };
        Position position = Position::BottomRight;

        // @desc Length of the longer side of the minimap in pixels
        // @type int
        // @default 240
        // @added 0.8.0
        int size = 240;

        // @desc Distance from the edges of the view in pixels
        // @type int
        // @default 12
        // @added 0.8.0
        int margin = 12;

        // @desc Draw the page in the minimap. Off: a plain panel with only the
        // visible area marked, and the page is not rendered for it
        // @type bool
        // @default true
        // @added 0.8.0
        bool render_page = true;

        // @desc Border color of the minimap
        // @type str
        // @default "#000000A0"
        // @added 0.8.0
        uint32_t border_color = 0x000000A0;

        // @desc Border width of the minimap in pixels (0: no border)
        // @type int
        // @default 1
        // @added 0.8.0
        int border_width = 1;

        // @desc Opacity of the minimap (0.0 to 1.0)
        // @type float
        // @default 0.85
        // @added 0.8.0
        float opacity = 0.85;

        // @desc {
        // Keep the minimap up to date while an animated image plays. It is
        // redrawn up to 30 times a second, which costs some CPU; turn it off
        // to freeze the minimap during an animation
        // }
        // @type bool
        // @default true
        // @added 0.8.0
        bool animated = true;

        // @section minimap.viewport
        // @section_desc The box marking the visible area in the minimap
        // @section_type struct
        // @section_added 0.8.0
        struct Viewport
        {
            // @desc Outline color
            // @type str
            // @default "#3DAEE9FF"
            // @added 0.8.0
            uint32_t color = 0x3daee9FF;

            // @desc Outline width in pixels (0: no outline)
            // @type float
            // @default 1.5
            // @added 0.8.0
            float width = 1.5f;

            // @desc Fill color (use a low alpha)
            // @type str
            // @default "#3DAEE928"
            // @added 0.8.0
            uint32_t fill = 0x3daee928;

            // @desc Color laid over the part of the page outside the box
            // @type str
            // @default "#0000005A"
            // @added 0.8.0
            uint32_t dim_color = 0x0000005A;
        } viewport;
    } minimap;
    // @endsection

    // @section jump_marker
    // @section_desc Jump marker options struct
    // @section_type struct
    // @section_added 0.3.1
    struct JumpMarker
    {
        // @desc Show the jump marker
        // @type bool
        // @default true
        // @added 0.3.1
        bool enabled = true;

        // @desc Jump marker color
        // @type str
        // @default "#FF0000FF"
        // @added 0.3.1
        uint32_t color = 0xFF0000FF;

        // @desc Jump marker fade duration in seconds
        // @type float
        // @default 1.0
        // @added 0.6.7
        float fade_duration = 1.0f;

    } jump_marker;
    // @endsection

    // @section links
    // @section_desc Links options struct
    // @section_type struct
    // @section_added 0.3.1
    struct Links
    {
        // @desc Enable link support (both pdf links and detected URLs)
        // @type bool
        // @default true
        // @added 0.6.5
        bool enabled = true;

        // @desc Show the rect boundary for links
        // @type bool
        // @default false
        // @added 0.3.1
        bool boundary = false;

        // @desc Detect non-pdf link objects that are valid links
        // @type bool
        // @default true
        // @added 0.5.3
        bool detect_urls = true;

        // @desc {
        // Valid regular expression that detects URLs. The default also
        // detects DOIs (with or without a `doi:` prefix) and links them to
        // https://doi.org/.
        // }
        // @type str
        // @default R"((https?://|www\.)[^\s<>()\"']+|(?:(?i:doi):\s*)?10\.\d{4,9}/[^\s<>\"']+)"
        // @added 0.5.3
        QString url_regex = R"((https?://|www\.)[^\s<>()\"']+|(?:(?i:doi):\s*)?10\.\d{4,9}/[^\s<>\"']+)";

        // @section links.hover_preview
        // @section_desc Preview shown when hovering over an internal link
        // @section_type struct
        // @section_added 0.8.1
        struct HoverPreview
        {
            // @desc {
            // Show a small preview of where an internal link goes when
            // hovering over it, instead of the plain tooltip
            // }
            // @type bool
            // @default true
            // @added 0.8.1
            bool enabled = true;

            // @desc Milliseconds to hover over a link before its preview shows
            // @type int
            // @default 350
            // @added 0.8.1
            int delay = 350;

            // @desc Show the page number of the target under the preview
            // @type bool
            // @default true
            // @added 0.8.1
            bool page_number = true;

            // @desc Width of the preview in pixels
            // @type int
            // @default 480
            // @added 0.8.1
            int width = 480;

            // @desc {
            // Height of the preview in pixels. A link to an entry or
            // paragraph shows just that, so the preview is often shorter;
            // this is the most it shows
            // }
            // @type int
            // @default 240
            // @added 0.8.1
            int height = 240;

            // @desc {
            // Points of the page kept above and below the entry or paragraph
            // a link points at, for a little context. A short entry is
            // shown with more than this, centred, so the preview is not a thin
            // strip. 0 shows only the entry (and the least height)
            // }
            // @type int
            // @default 12
            // @added 0.8.1
            int context = 12;

            // @desc {
            // How the preview shows what the link points at: block shades
            // the paragraph or entry there (a line where there is no text),
            // line draws a line at the target, marker draws a square like the
            // jump marker, none shows nothing. Uses jump_marker.color.
            // }
            // @type str
            // @choice block, line, marker, none
            // @default block
            // @added 0.8.1
            enum class Highlight
            {
                Block = 0,
                Line,
                Marker,
                None
            };
            Highlight highlight = Highlight::Block;
        } hover_preview;
    } links;
    // @endsection

    // @section link_hints
    // @section_desc Link hint options struct
    // @section_type struct
    // @section_added 0.3.0
    struct Link_hints
    {
        // @desc Size of the link hint rects
        // @type float
        // @default 0.5f
        // @added 0.3.0
        float size = 0.5f;

        // @desc Link hint background color
        // @type str
        // @default "#000000FF"
        // @added 0.6.4
        uint32_t bg = 0x000000FF;

        // @desc Link hint foreground color
        // @type str
        // @default "#ea3ee9FF"
        // @added 0.6.4
        uint32_t fg = 0xea3ee9FF;

        // @desc { Characters used to build link hints, e.g. "asdfghjkl" for
        // letters. At least two distinct characters are needed, otherwise
        // digits are used. }
        // @type str
        // @default "0123456789"
        // @added 0.8.1
        QString charset = "0123456789";

    } link_hints;
    // @endsection

    // @section tabs
    // @section_desc Tab options struct
    // @section_type struct
    // @section_added 0.3.0
    struct Tabs
    {
        // @desc Show tabs
        // @type bool
        // @default true
        // @added 0.3.0
        bool show = true;

        // @desc Auto hide tabs when tab count equals 1
        // @type bool
        // @default false
        // @added 0.3.0
        bool auto_hide = false;

        // @desc When to show the tab close (x) button
        // @type str
        // @choice all, current, hidden
        // @default all
        // @added 0.3.0
        enum class CloseButtonMode
        {
            All = 0, // every tab shows its own close button (default)
            Current, // only the active tab shows a close button
            Hidden   // no close buttons at all
        };
        CloseButtonMode close_button_mode = CloseButtonMode::All;

        // @desc Tabs can be rearranged
        // @type bool
        // @default true
        // @added 0.3.0
        bool movable = true;

        // @desc Text elide mode when text can't fit in the tab fully
        // @type str
        // @choice right, left, middle, none
        // @default right
        // @added 0.3.0
        Qt::TextElideMode elide_mode = Qt::TextElideMode::ElideRight;

        // @desc Location of the tabs in the window
        // @type str
        // @choice top, bottom, left, right
        // @default top
        // @added 0.3.0
        QTabWidget::TabPosition location = QTabWidget::TabPosition::North;

        // @desc Show full file path
        // @type bool
        // @default false
        // @added 0.3.0
        bool full_path = false;

        // @desc Lazy load tabs
        // @type bool
        // @default true
        // @added 0.6.0
        bool lazy_load = true;

        // @desc Where a newly opened tab is placed in the tab bar
        // @type str
        // @choice end, start, after_current
        // @default end
        // @added 0.7.8
        enum class OpenPosition
        {
            End = 0,     // append after all existing tabs (default)
            Start,       // insert at index 0
            AfterCurrent // insert immediately after the current tab
        };
        OpenPosition open_position = OpenPosition::End;

        // @desc {
        // Scroll the title of a tab whose text does not fit while the mouse
        // is over it, so the whole title can be read. Only for tabs at the
        // top or bottom
        // }
        // @type bool
        // @default false
        // @added 0.8.0
        bool scroll_text_on_hover = false;

        // @desc {
        // Narrowest a tab may be, in pixels (along the tab bar, so the height
        // of a tab in a tab bar on the left or right). 0 means no limit
        // }
        // @type int
        // @default 0
        // @added 0.8.0
        int min_width = 0;

        // @desc {
        // Widest a tab may be, in pixels (along the tab bar). A longer title
        // is shortened to fit. 0 means no limit
        // }
        // @type int
        // @default 0
        // @added 0.8.0
        int max_width = 0;

        // @desc {
        // Free the memory of a tab that has not been shown for this many
        // seconds: its page pictures and caches. The document stays open and
        // the pages are drawn again when the tab is shown. 0 means never
        // }
        // @type int
        // @default 0
        // @added 0.9.0
        int sleep_after = 0;
    } tabs;
    // @endsection

    // @section picker
    // @section_desc Picker options struct
    // @section_type struct
    // @section_added 0.6.0
    struct Picker
    {
        // @desc {
        // Width of picker in pixels (if greater than 1) or relative
        // to the window width (0.0 - 1.0, if float)
        // }
        // @type int
        // @default 600
        // @added 0.6.9
        float width = 600;

        // @desc {
        // Height of picker in pixels (if greater than 1) or relative
        // to the window height (0.0 - 1.0, if float)
        // }
        // @type int
        // @default 400
        // @added 0.6.9
        float height = 400;

        // @desc Show stylish border around picker
        // @type bool
        // @default true
        // @added 0.6.0
        bool border = true;

        // @desc Enable alternating row colors in the picker list
        // @type bool
        // @default true
        // @added 0.6.8
        bool alternating_row_color = true;

        // @desc Show the column headers above the picker list
        // @type bool
        // @default true
        // @added 0.8.1
        bool show_header = true;

        // @desc {
        // Text shown at the right of the search box with the number of rows
        // that match the typed text. The first `%s` becomes that number, the
        // second the number of rows in all, e.g. `"%s/%s"` shows "12/340". An
        // empty string shows nothing
        // }
        // @type str
        // @default ""
        // @added 0.8.1
        QString count_format = QString();

        // @desc {
        // How pickers are placed: `floating` is a card in the middle of the
        // window, `emacs` is a full-width strip along the bottom, like the
        // Emacs minibuffer (its height is `max_lines` rows)
        // }
        // @type str
        // @choice floating, emacs
        // @default floating
        // @added 0.8.1
        enum class Style
        {
            Floating = 0,
            Emacs
        };
        Style style = Style::Floating;

        // @desc {
        // Rows the selection keeps between itself and the top or bottom edge
        // of the list while it moves (like vim's scrolloff)
        // }
        // @type int
        // @default 0
        // @added 0.8.1
        int scrolloff = 0;

        // @desc {
        // Rows an `emacs` style picker is high, whatever it lists
        // }
        // @type int
        // @default 10
        // @added 0.8.1
        int max_lines = 10;

        // @desc Prompt text for the picker
        // @type str
        // @default ""
        // @added 0.7.1
        // Note: if prompt is empty, the prompt label will be hidden and the
        // search box will take the full width of the picker
        QString prompt = QString();

        // @section picker.highlight_matches
        // @section_desc Highlighting of the typed text in the picker list
        // @section_type struct
        // @section_added 0.8.1
        struct HighlightMatches
        {
            // @desc Highlight matches in the picker list
            // @type bool
            // @default true
            // @added 0.8.1
            bool enabled = true; // highlight matches in the list

            // @desc Color for highlighted matches in the picker list
            // @type str
            // @default "#4FC3F7FF"
            // @added 0.8.1
            uint32_t color = 0x4FC3F7FF; // 0xRRGGBBAA
        } highlight_matches;

        // clang-format off
        // @section Picker.Keys
        // @section_type struct
        // @section_added 0.6.0
        // @section_desc {
        //   <p>Picker keyboard binding options struct.</p>
        // <p> Valid actions are:</p>
        // <ul>
        // <li><code class="inline">up</code></li>
        // <li><code class="inline">down</code></li>
        // <li><code class="inline">select</code></li>
        // <li><code class="inline">dismiss</code></li>
        // </ul>
        //   <p>Example:</p>
        //   <pre><code class="language-toml">[picker.keys]<br>
        //   # Format: command_name = "KeyCombination"
        //   # Single key
        //   up = "Up"
        //   # Multiple keys
        //   down = ["j", "Down"] # Added in 0.6.9
        //   </code></pre>
        //
        // }
        //
        // @desc up
        // @type str
        //
        // @endsection
        // clang-format on

        // @section picker.shadow
        // @section_desc Picker shadow struct
        // @section_type struct
        // @section_added 0.6.0
        struct shadow
        {
            // @desc Enable shadow
            // @type bool
            // @default true
            // @added 0.6.0
            bool enabled = true;

            // @desc Blur radius of shadow in pixels
            // @type int
            // @default 18
            // @added 0.6.0
            int blur_radius = 18;

            // @desc X-offset of the shadow
            // @type int
            // @default 0
            // @added 0.6.0
            int offset_x = 0;

            // @desc Y-offset of the shadow
            // @type int
            // @default 6
            // @added 0.6.0
            int offset_y = 6;

            // @desc Opacity of the shadow
            // @type int
            // @default 120
            // @added 0.6.0
            int opacity = 120;
        } shadow;
    } picker;
    // @endsection

    // @section outline
    // @section_desc Outline options struct
    // @section_type struct
    // @section_added 0.5.3
    struct Outline : public Picker
    {
        // @desc Indent width
        // @type int
        // @default 10
        // @added 0.6.5
        int indent_width = 10;

        // @desc Show page numbers
        // @type bool
        // @default true
        // @added 0.6.5
        bool page_numbers = true;

        // @desc {
        // if true, show the outline in a flat menu instead of a hierarchical
        // one
        // }
        // @type bool
        // @default true
        // @added 0.6.9
        bool flat_menu = true;

        // @desc prompt text for the outline picker
        // @type str
        // @default "Outline"
        // @added 0.7.1
        QString prompt = "Outline";

        // @desc {
        // Minimum font size ratio relative to the body text size for a line to
        // be considered a heading when generating an outline. E.g. 1.2 means
        // the line must be at least 20%% larger than the modal body font size.
        // }
        // @type float
        // @default 1.2
        // @added 0.7.7
        float generate_heading_ratio = 1.2f;

        // @desc Maximum number of distinct heading levels to generate
        // @type int
        // @default 3
        // @added 0.7.7
        int generate_max_levels = 3;

        // @desc {
        // When to load the outline. If true it is loaded in the background
        // right after a document opens, so the outline picker opens
        // instantly. If false it is loaded the first time the outline picker
        // is opened, which saves work for documents whose outline you never
        // use
        // }
        // @type bool
        // @default false
        // @added 0.8.0
        bool preload = false;

    } outline;
    // @endsection

    // @section highlight_search
    // @section_desc Highlight Search options struct
    // @section_type struct
    // @section_added 0.5.3
    struct HighlightSearch : public Picker
    {
        // @desc {
        // if true, show the outline in a flat menu instead of a hierarchical
        // one
        // }
        // @type bool
        // @default true
        // @added 0.6.9
        bool flat_menu = true;

        // @desc prompt text for the highlight search picker
        // @type str
        // @default "Search Highlights"
        // @added 0.7.1
        QString prompt = "Search Highlights";

    } highlight_search;
    // @endsection

    // @section file_picker
    // @section_desc File picker options struct
    // @section_type struct
    // @section_added 0.9.0
    struct FilePicker
    {
        // @desc {
        // List files that Lektra does not support as well when the file picker
        // opens. Ctrl+H in the picker shows and hides them
        // }
        // @type bool
        // @default false
        // @added 0.9.0
        bool show_unsupported = false;

    } file_picker;
    // @endsection

    // @section command_palette
    // @section_desc Command Palette options struct
    // @section_type struct
    // @section_added 0.5.4
    struct CommandPalette : public Picker
    {
        // @desc prompt text for the command palette
        // @type str
        // @default "Command"
        // @added 0.7.1
        QString prompt = "Command";

        // @desc Show the vertical scrollbar in the picker
        // @type bool
        // @default true
        // @added 0.5.4
        bool vscrollbar = true;

        // @desc Show shortcuts
        // @type bool
        // @default true
        // @added 0.5.4
        bool shortcuts = true;

        // @desc Show command description
        // @type bool
        // @default false
        // @added 0.6.5
        bool description = false;

        // @desc {
        // Sort commands by how often you've picked them from the
        // command palette (most-used first), smex-style. Usage counts
        // persist across sessions when persist_frequency is on.
        // }
        // @type bool
        // @default true
        // @added 0.7.8
        bool sort_by_frequency = true;

        // @desc {
        // Persist command-palette usage counts to disk
        // (command_usage.json in the app data directory) so
        // sort_by_frequency ranking survives across restarts. When off,
        // usage is still tracked in-memory for the current session (so
        // sort_by_frequency still works within one run) but nothing is
        // loaded or saved to disk, and any previously saved history file
        // is left untouched.
        // }
        // @type bool
        // @default true
        // @added 0.7.8
        bool persist_frequency = true;
    } command_palette;
    // @endsection

    // @section rendering
    // @section_desc Rendering options struct
    // @section_type struct
    // @section_added 0.3.0
    struct Rendering
    {
        // @desc Rendering backend
        // @type string ("auto", "opengl", "raster")
        // @default "auto"
        // @added 0.7.3
        enum class Backend
        {
            Auto   = 0,
            Raster = 1,
            OpenGL = 2
        };
        Backend backend = Backend::Raster;

        using DPR = std::variant<float, QMap<QString, float>>;
        // @desc {
        // Device pixel ratio pages are rendered at: a single number for
        // every screen, or a table keyed by screen name. 0 (the default)
        // uses the ratio the screen reports, so pages stay sharp on HiDPI
        // screens.
        // }
        // @type float or table
        // @default 0 (automatic)
        // @added 0.3.0
        DPR dpr   = 0.0f;

        // @desc Enable text antialiasing
        // @type bool
        // @default true
        // @added 0.6.3
        bool text_antialiasing = true;

        // @desc Smooth pixmap transform
        // @type bool
        // @default true
        // @added 0.6.3
        bool smooth_pixmap_transform = true;

        // @desc {
        // Draw a checkerboard behind the transparent parts of an image file,
        // instead of the background of the window. It is only shown: copies,
        // exports and prints do not have it
        // }
        // @type bool
        // @default true
        // @added 0.9.0
        bool checkerboard = true;

        // @section rendering.antialiasing
        // @section_desc Antialiasing of the rendered pages
        // @section_type struct
        // @section_added 0.8.1
        struct Antialiasing
        {
            // @desc Enable Antialiasing
            // @type bool
            // @default true
            // @added 0.8.1
            bool enabled = true;

            // @desc {
            // How many bits of antialiasing MuPDF uses when drawing pages (0,
            // 2, 4, 6 or 8; 0 turns it off, other values are rounded). Higher
            // is smoother but slower.
            // }
            // @type int
            // @default 8
            // @added 0.8.1
            int bits = 8;

            // @desc {
            // Draw slow pages without antialiasing while you zoom or scroll,
            // then sharpen them once the view settles. A page counts as slow
            // when its last render took longer than `adaptive_threshold_ms`.
            // Helps with very large or complex pages.
            // }
            // @type bool
            // @default false
            // @added 0.9.0
            bool adaptive = false;

            // @desc {
            // Render time in milliseconds above which a page is drawn
            // without antialiasing while the view is changing (see `adaptive`).
            // }
            // @type int
            // @default 200
            // @added 0.9.0
            int adaptive_threshold_ms = 200;
        } antialiasing;

        // @section rendering.page_shadow
        // @section_desc The soft shadow under each page
        // @section_type struct
        // @section_added 0.8.1
        struct PageShadow
        {
            // @desc Draw a shadow under each page
            // @type bool
            // @default true
            // @added 0.8.1
            bool enabled = true;

            // @desc How far the shadow reaches around the page, in pixels
            // @type int
            // @default 12
            // @added 0.8.1
            int radius = 12;

            // @desc How far the shadow is dropped below the page, in pixels
            // @type int
            // @default 3
            // @added 0.8.1
            int offset_y = 3;

            // @desc Color of the shadow; the alpha is how strong it is at the edge of the page
            // @type str
            // @default "#00000030"
            // @added 0.8.1
            uint32_t color = 0x00000030;
        } page_shadow;
    } rendering;
    // @endsection

    // @section behavior
    // @section_desc Behavior options struct
    // @section_type struct
    // @section_added 0.3.0
    struct Behavior
    {
        // @desc {
        // Maximum image size in megabytes to load. Images larger than
        // this are not loaded, to avoid running out of memory. 0 means no limit.
        // }
        // @type int
        // @default 4096
        // @added 0.9.0
        int max_image_size_mb = 4096; // 4 GB

        // @desc Confirm before quitting
        // @type bool
        // @default false
        // @added 0.3.0
        bool confirm_on_quit = false;

        // @desc Auto scroll when selecting text that is out of view
        // @type bool
        // @default true
        // @added 0.7.1
        bool auto_scroll = true;

        // @desc {
        // Glide to the new position when scrolling with the mouse wheel or the
        // scroll and half page commands, instead of jumping there
        // }
        // @type bool
        // @default false
        // @added 0.9.0
        bool smooth_scroll = false;

        // @desc {
        // On a touchscreen, scroll by dragging a finger, and keep moving after
        // a flick. When false, dragging a finger selects text like the mouse.
        // }
        // @type bool
        // @default true
        // @added 0.9.0
        bool kinetic_scroll = true;

        // @desc {
        // Keep the same part of the page in view when going to the next or
        // previous page, e.g. when zoomed into a region. Off: the view is
        // centered on the new page
        // }
        // @type bool
        // @default true
        // @added 0.8.0
        bool keep_view = true;

        // @desc {
        // Drag an image of the page out of the window by pressing on it and
        // moving the mouse (to drop it into another program). Turn it off if
        // that gets in the way of selecting text.
        // }
        // @type bool
        // @default true
        // @added 0.8.0
        bool drag_image_out = true;

        // @desc {
        // Where saving writes. `overwrite` saves into the open file. `ask`
        // asks for a new file on the first save of a file and `suffix` saves
        // to `name_annotated.ext` next to it (asking if that exists); either
        // way the original is left alone, the view follows the new file and
        // later saves go there.
        // }
        // @type str
        // @choice overwrite, ask, suffix
        // @default overwrite
        // @added 0.8.0
        enum class SaveMode
        {
            Overwrite = 0,
            Ask,
            Suffix
        };
        SaveMode save_mode = SaveMode::Overwrite;

        // @desc {
        // Quit LEKTRA when the last open tab is closed. When false (the
        // default), an empty window remains. `confirm_on_quit` still applies.
        // }
        // @type bool
        // @default false
        // @added 0.7.8
        bool close_on_last_tab = false;

        // @desc Undo limit
        // @type int
        // @default 25
        // @added 0.3.1
        int undo_limit = 25;

        // @desc Number of rendered pages to keep in the page cache (at least 1)
        // @type int
        // @default 5
        // @added 0.5.3
        int cache_pages = 5;

        // @desc {
        // Number of pages whose extracted text is kept in memory (used for
        // search and text selection). Increase for faster search on large
        // documents; reduce to save memory.
        // }
        // @type int
        // @default 512
        // @added 0.8.1
        int text_cache_size = 512;

        // @desc {
        // Number of structured text pages kept in memory for text selection
        // and the caret. Increase if selecting text on many pages is slow;
        // reduce to save memory.
        // }
        // @type int
        // @default 10
        // @added 0.8.1
        int stext_page_cache_size = 10;

        // @desc {
        // Number of messages kept for the messages tab (the `messages`
        // command). The oldest are dropped first. 0 keeps none.
        // }
        // @type int
        // @default 1000
        // @added 0.8.1
        int message_log_size = 1000;

        // @desc {
        // Maximum size of MuPDF's internal store in megabytes. The store
        // holds decoded embedded images, fonts, and glyph bitmaps. Reduce
        // this if memory usage is too high; increase if you notice slow
        // re-renders after scrolling through image-heavy documents. Each
        // open document has its own store; that of a tab that has been hidden
        // for 30 seconds is reduced to about an eighth of this size.
        // }
        // @type int
        // @default 256
        // @added 0.8.0
        int mupdf_store_size = 256;

        // @desc Preload pages
        // @type int
        // @default 1
        // @added 0.6.3
        int preload_pages = 1;

        // @desc Auto-reload file upon detecting file change
        // @type bool
        // @default true
        // @added 0.3.0
        bool auto_reload = true;

        // @desc {
        // Cache the password for password-protected files so that auto-reload
        // can re-authenticate without prompting. Disable if you prefer the
        // password not to persist in memory beyond initial unlock.
        // }
        // @type bool
        // @default true
        // @added 0.7.4
        bool cache_password = true;

        // @desc Invert color mode (aka dark mode)
        // @type bool
        // @default false
        // @added 0.3.0
        bool invert_mode = false;

        // @desc {
        // Preserve images when in invert color mode. When enabled, images in
        // the PDF will retain their original colors even when invert mode is
        // active. This prevents photos and diagrams from appearing inverted.
        // }
        // @type bool
        // @default true
        // @added 0.6.6
        bool dont_invert_images = true;

        // @desc Open last visited file when launching new instance
        // @type bool
        // @default false
        // @added 0.3.0
        bool open_last_visited = false;

        // @desc {
        // Allow only a single instance of the application (opening a new
        // file will open in the same instance)
        // }
        // @type bool
        // @default false
        // @added 0.7.1
        bool single_instance = false;

        // @desc Remembers last visited page number
        // @type bool
        // @default true
        // @added 0.3.0
        bool remember_last_visited = true;

        // @desc Keep track of recent files
        // @type bool
        // @default true
        // @added 0.3.0
        bool recent_files = true;

        // @desc {
        // Max number of recent files to list (negative for no limit). The page
        // a file was left on is remembered for more files than that; 0 forgets
        // both
        // }
        // @type int
        // @default 10
        // @added 0.3.0
        int num_recent_files = 10;

        // @desc {
        // Number of positions kept in each view for going back and forward
        // (location_prev, location_next). A jump can take two: where it
        // started and where it went
        // }
        // @type int
        // @default 25
        // @added 0.3.0
        int page_history_limit = 25;

        // @desc Initial interaction mode
        // @type str
        // @choice {
        // text_selection, region_selection, annot_rect, annot_popup,
        // annot_highlight
        // }
        // @default text_selection
        // @added 0.3.0
        GraphicsView::Mode initial_mode = GraphicsView::Mode::TextSelection;

        // @section behavior.high_contrast
        // @section_desc High-contrast tone stretch of the rendered pages
        // @section_type struct
        // @section_added 0.8.1
        struct HighContrast
        {
            // @desc {
            // High-contrast tone stretch applied after tint / invert. Pixels
            // darker than black_point become pure black, lighter than
            // white_point become pure white, midtones stretched linearly. On
            // scanned or grayish pages this cleans up the paper background
            // and sharpens text; on already-black-on-white PDFs it is a near
            // no-op. Toggle at runtime with :high_contrast.
            // }
            // @type bool
            // @default false
            // @added 0.8.1
            bool enabled = false;

            // @desc {
            // Pixel value (0-255) below which high-contrast pushes to pure
            // black.
            // }
            // @type int
            // @default 40
            // @added 0.8.1
            int black_point = 40;

            // @desc {
            // Pixel value (0-255) above which high-contrast pushes to pure
            // white.
            // }
            // @type int
            // @default 220
            // @added 0.8.1
            int white_point = 220;
        } high_contrast;

        // @section behavior.text_weight
        // @section_desc Synthetic bolding of page text
        // @section_type struct
        // @section_added 0.9.0
        struct TextWeight
        {
            // @desc {
            // Thicken page text slightly while rendering, which helps thin
            // serif text stay readable when zoomed out or inverted. Toggle at
            // runtime with :text_weight.
            // }
            // @type bool
            // @default false
            // @added 0.9.0
            bool enabled = false;

            // @desc {
            // Extra stroke width added to text, in screen pixels. It stays
            // the same on screen at any zoom level. Around 0.2-0.6 is
            // usually enough.
            // }
            // @type float
            // @default 0.3
            // @added 0.9.0
            float strength = 0.3f;

            // @desc Only thicken text while colours are inverted.
            // @type bool
            // @default false
            // @added 0.9.0
            bool only_inverted = false;
        } text_weight;
    } behavior;
    // @endsection

    // Just for documentation parsing, do not remove

    // clang-format off
    // @section mousebindings
    // @section_type struct
    // @section_added 0.6.6
    // @section_desc {
    // Mouse binding options struct.
    //
    // <p>Valid commands are:
    //
    // <ul>
    // <li><code class="inline">preview</code> - Shows a preview of the link location in a floating window</li>
    // <li><code class="inline">synctex_jump</code> - Takes to the source code if opened in SyncTeX mode</li>
    // <li><code class="inline">portal</code> - Opens a portal pointing to the clicked link</li>
    // </ul>
    //
    // <p><b>Example</b>:</p>
    // <pre><code class="language-toml">[mousebindings]
    // # Format: mouse_command_name = "Modifier(s)+MouseButton"
    // synctex_jump = "Shift+LeftButton"
    //
    // </code></pre>
    // }
    // @endsection
    // clang-format on

    // clang-format off
    // @section keybindings
    // @section_type struct
    // @section_added 0.3.0
    // @section_desc {
    //   <p>Keyboard binding options struct.</p>
    //
    //   <p>By default, Lektra loads the default keybindings. You can disable this
    //   by setting <code class="inline">load_defaults</code> to
    //   <code class="inline">false</code> in the config file.</p>
    //
    //   <p>Example:</p>
    //   <pre><code class="language-toml">[keybindings]<br>
    //   # Format: command_name = "KeyCombination"
    //   # Single key
    //   open_outline = "Ctrl+O"
    //   # Multiple keys
    //   scroll_down = ["j", "Down"] # Added in 0.6.9
    //   </code></pre>
    //
    //   Commands can be viewed via:
    //   <ul>
    //     <li>The <code class="inline">--list-commands</code> command line option</li>
    //     <li>The <a href="https://dheerajshenoy.github.io/lektra/commands">Commands Reference</a></li>
    //     <li>The command palette inside Lektra</li>
    //   </ul>
    // }
    // @endsection
    // clang-format on

    // @section preview
    // @section_desc Preview options struct
    // @section_type struct
    // @section_added 0.6.6
    struct Preview
    {

        // Required for documentation parsing, do not remove
        using WindowRatio = std::array<float, 2>;

        // @desc {
        // Size of the preview window as a ratio of the main window size
        // (width, height)
        // }
        // @type table
        // @default { width = 0.6, height = 0.7 }
        // @added 0.6.6
        WindowRatio size_ratio = {0.6f, 0.7f};

        // @desc Border radius of the preview window in pixels
        // @type int
        // @default 8
        // @added 0.6.6
        int border_radius = 8;

        // @desc Close the preview window when clicking outside of it
        // @type bool
        // @default true
        // @added 0.6.6
        bool close_on_click_outside = true;

        // @desc Opacity of the preview window (0.0 to 1.0)
        // @type float
        // @default 0.95
        // @added 0.6.6
        float opacity = 0.95f;

    } preview;
    // @endsection

    // @section misc
    // @section_desc Misc options struct (for options that don't fit in other
    // categories)
    // @section_type struct
    // @section_added 0.7.0
    struct Misc
    {
        // @desc {
        // Colors shown in the color dialog
        // }
        // @type list[str]
        // @default {
        // ["#FFFF0080", "#FFA50080", "#FF000080", "#00FF0080",
        // "#00C8FF80", "#8000FF80", "#FF69B480", "#0000FF80", "#FFFFFF80"]
        // }
        // @added 0.7.0
        std::vector<QColor> color_dialog_colors = {
            {255, 255, 0, 128},   // Yellow
            {255, 165, 0, 128},   // Orange
            {255, 0, 0, 128},     // Red
            {0, 255, 0, 128},     // Green
            {0, 200, 255, 128},   // Cyan
            {128, 0, 255, 128},   // Purple
            {255, 105, 180, 128}, // Pink
            {0, 0, 255, 128},     // Blue
            {255, 255, 255, 128}, // White
        };
    } misc;
    // @endsection

    // @section updates
    // @section_desc Update checking and release notes
    // @section_type struct
    // @section_added 0.7.9
    struct Updates
    {
        // @desc {
        // Once a day, check in the background whether a newer Lektra release
        // is available and say so in a banner. This is one request to the
        // GitHub releases API: nothing about you or your documents is sent.
        // The check_for_updates command works whatever this is set to
        // }
        // @type bool
        // @default true
        // @added 0.7.9
        bool check = true;

        // @desc {
        // After Lektra has been updated, show a banner that opens the list of
        // changes. The list is always available from Help > What's New
        // }
        // @type bool
        // @default false
        // @added 0.7.9
        bool whats_new = false;
    } updates;
    // @endsection

    // @section menubar
    // @section_desc Menubar options struct
    // @section_type struct
    // @section_added 0.8.0
    struct Menubar
    {
        // @desc Show the menubar
        // @type bool
        // @default true
        // @added 0.8.0
        bool show = true;

        // @desc {
        // Show standard-style icons next to menu items in the menubar.
        // Turn off for a text-only menu; icons are set on every action
        // regardless so this flag toggles their visibility at runtime.
        // }
        // @type bool
        // @default true
        // @added 0.8.0
        bool icons = true;
    } menubar;
    // @endsection

    // @section laser_pointer
    // @section_desc Laser pointer options struct
    // @section_type struct
    // @section_added 0.8.0
    struct LaserPointer
    {

        // @desc Laser pointer color
        // @type str
        // @default "#FF0000FF"
        // @added 0.8.0
        uint32_t color = 0xFF0000FF;

        // @desc Laser pointer size in pixels
        // @type int
        // @default 20
        // @added 0.8.0
        int size = 20; // @desc Laser pointer size in pixels

        // @section laser_pointer.trail
        // @section_desc The fading trail of the laser pointer
        // @section_type struct
        // @section_added 0.8.1
        struct Trail
        {
            // @desc Draw a trail while the left mouse button is held, fading
            // from its oldest end like Excalidraw's laser pointer
            // @type bool
            // @default false
            // @added 0.8.1
            bool enabled = false;

            // @desc How long the trail takes to fade away, in milliseconds
            // @type int
            // @default 1000
            // @added 0.8.1
            int fade_ms = 1000;
        } trail;
    } laser_pointer;
    // @endsection

    // @section presentation
    // @section_desc Presentation mode options struct
    // @section_type struct
    // @section_added 0.8.0
    struct Presentation
    {
        // @desc Hide the mouse cursor after it has been idle for this many milliseconds (0 to never hide it)
        // @type int
        // @default 0
        // @added 0.8.0
        int hide_cursor_ms = 0;

        // @desc Go fullscreen when presentation mode starts
        // @type bool
        // @default true
        // @added 0.8.0
        bool fullscreen = true;

        // @desc Page fit mode used in presentation mode
        // @default window
        // @choice width, height, window
        // @added 0.8.0
        DocumentView::FitMode fit_mode = DocumentView::FitMode::Window;

        // @desc Page layout used in presentation mode
        // @type str
        // @choice vertical, horizontal, single, book, grid, keep
        // @default single
        // @added 0.8.0
        std::optional<DocumentView::LayoutMode> layout
            = DocumentView::LayoutMode::SINGLE; // nullopt = keep

        // @desc Keep the statusbar visible in presentation mode
        // @type bool
        // @default false
        // @added 0.8.0
        bool show_statusbar = false;

        // @desc Turn the laser pointer on when presentation mode starts
        // @type bool
        // @default false
        // @added 0.8.0
        bool laser_on_start = false;

        // @desc Extra actions that stay usable in presentation mode, besides navigation
        // @type list[str]
        // @default []
        // @added 0.8.0
        QStringList allowed_actions;
    } presentation;
    // @endsection

    // @section donate
    // @section_desc Support reminders
    // @section_type struct
    // @section_added 0.7.9
    struct Donate
    {
        // @desc {
        // Now and then show a small banner saying that Lektra can be
        // supported. It appears only after a few weeks of use, at most twice
        // a year, and "Don't ask again" turns it off for good
        // }
        // @type bool
        // @default true
        // @added 0.7.9
        bool reminders = true;
    } donate;
    // @endsection

    // @section llm_view
    // @section_desc LLM View options struct
    // @section_type struct
    // @section_added 0.7.8
    struct LLMView
    {
        // @desc Show the LLM view when Lektra starts
        // @type bool
        // @default false
        // @added 0.7.9
        bool at_startup = false;

        // @desc {
        // Run the Lua script the assistant writes as soon as its reply is
        // complete, instead of waiting for you to press Run. The script gets
        // the same access to Lektra as your init.lua, in a restricted
        // environment (no io, os.execute, require, load or ffi)
        // }
        // @type bool
        // @default false
        // @added 0.7.9
        bool auto_run = false;

        // @desc {
        // Let the assistant act through tools (run_command, run_lua and
        // lookup_api) and look up the Lua API only when it needs it, which
        // keeps every request small. Turn this off for models that do not
        // support tool calling (many local models): the whole Lua API is then
        // sent with every request and the assistant replies with Lua code
        // blocks that you run with the Run button
        // }
        // @type bool
        // @default true
        // @added 0.7.9
        bool tools = true;

        // @desc {
        // Save LLM chats to disk so earlier conversations can be reopened from
        // the History menu of the panel. Chats are stored as plain JSON files
        // in Lektra's data folder (llm_chats)
        // }
        // @type bool
        // @default true
        // @added 0.7.9
        bool save_history = true;

        // @desc {
        // Font size (in points) of the text in the LLM panel: messages,
        // code and math. 0 uses the application's font size
        // }
        // @type float
        // @default 0.0f
        // @added 0.7.9
        float font_size = 0.0f;

        // @desc Show the LLM view in a separate window
        // @type bool
        // @default false
        // @added 0.7.8
        bool separate_window = false;

        // @desc Location of the LLM view when not in a separate window
        // @type str
        // @choice left, right, top, bottom
        // @default right
        // @added 0.7.8
        QString dock_area = "right"; // "left", "right", "top", "bottom"

        // @desc Model to use for LLM view
        // @type str
        // @default "qwen-9b-chat"
        // @added 0.7.8
        QString model = "qwen-9b-chat";

        // @desc API key for the LLM model (empty for local models)
        // @type str
        // @default ""
        // @added 0.7.8
        QString api_key = QString();

        // @desc API URL for the LLM model
        // @type str
        // @default ""
        // @added 0.7.8
        QString api_url = "http://localhost:11434/v1/chat/completions";

        // @desc Extra body to send in the API request (JSON format)
        // @type map
        // @default ""
        // @added 0.7.8
        QVariantMap extra_body = {};

        // @desc {
        // Only send the last N of your messages (and the replies and tool
        // calls that follow them) to the model; older ones are dropped from
        // each request. The chat on screen and in the History menu stays
        // complete. 0 sends the whole conversation
        // }
        // @type int
        // @default 0
        // @added 0.8.1
        int max_history_messages = 0;

        // @desc {
        // Stop waiting for the LLM server after this many seconds without any
        // data from it. When replies are not streamed, nothing arrives until
        // the whole reply is written, which can take minutes on a slow local
        // model. 0 waits forever
        // }
        // @type int
        // @default 300
        // @added 0.9.0
        int timeout = 300;

    } llm_view;
    // @endsection

    // Per-file-type option overrides from [filetype.<type>.*] in the config
    // file, keyed by lower-case type ("pdf", "epub", ...). Each one applies
    // the view-scoped options onto a Config. Shared, so views copy it cheaply.
    std::shared_ptr<const std::map<std::string, std::function<void(Config &)>>>
        filetype_overrides;
};
