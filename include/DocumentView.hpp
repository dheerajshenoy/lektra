#pragma once

#include "AboutDialog.hpp"
#include "Annotation.hpp"
#include "ColorDialog.hpp"
#include "GraphicsImageItem.hpp"
#include "GraphicsScene.hpp"
#include "GraphicsView.hpp"
#include "JumpMarker.hpp"
#include "LinkHint.hpp"
#include "LinkHoverPreview.hpp"
#include "MessageLog.hpp"
#include "Model.hpp"
#include "PageExport.hpp"
#include "PageLocation.hpp"
#include "ScrollBar.hpp"
#include "SearchState.hpp"
#include "WaitingSpinnerWidget.hpp"

#ifdef WITH_SYNCTEX
extern "C"
{
    #include "synctex_parser.h"
    #include "synctex_parser_utils.h"
    #include "synctex_version.h"
}
#endif

#include "DispatchType.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QGraphicsEllipseItem>
#include <QVariantAnimation>
#include <optional>
#include <functional>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QGraphicsItem>
#include <QHash>
#include <QPointer>
#include <QQueue>
#include <QScrollBar>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <memory>
#include <qevent.h>
#include <set>
#include <unordered_map>
#include <algorithm>
#include <vector>

#ifdef WITH_LUA
    #include "LuaCallback.hpp"
#endif

// Z-values for various overlay items
static constexpr int ZVALUE_PAGE            = 0;
static constexpr int ZVALUE_ANNOTATION      = 5;
static constexpr int ZVALUE_LINK            = 10;
static constexpr int ZVALUE_JUMP_MARKER     = 15;
static constexpr int ZVALUE_SEARCH_HITS     = 20;
static constexpr int ZVALUE_KB_LINK_OVERLAY = 25;
static constexpr int ZVALUE_TEXT_SELECTION  = 30;

static constexpr double MIN_ZOOM_FACTOR = 0.01;
static constexpr double MAX_ZOOM_FACTOR = 100.0;

// Bounds/step/default for ReflowFontSizeIncrease()/Decrease(), in points
// (MuPDF's layout_em). 11pt is FZ_DEFAULT_LAYOUT_EM.
static constexpr float kReflowFontSizeMin     = 6.0f;
static constexpr float kReflowFontSizeMax     = 36.0f;
static constexpr float kReflowFontSizeStep    = 1.0f;
static constexpr float kReflowFontSizeDefault = 11.0f;

struct Config;
class DocumentContainer;
class QMenu;
class Minimap;

class DocumentView : public QWidget
{
    Q_OBJECT
public:
    // Called with the view and the event's payload (see pushLuaEvent): the
    // view itself for most events, a LinkClickedEvent for OnLinkClicked.
    using CallbackFn          = std::function<void(DocumentView *, void *)>;
    using LektraCallbackFn    = std::function<void(void *)>;
    using Id                  = int;
    using SelectedAnnotations = std::vector<std::pair<int, Annotation *>>;

    // `config` is the global config (kept by reference). The view's local
    // options start as a copy of `inheritFrom` if given (e.g. the view a
    // split was made from, like vim's :split), else of `config`.
    DocumentView(const Config &config, const float dpr = 1.0f,
                 QWidget *parent = nullptr, bool thumbnailMode = false,
                 const Config *inheritFrom = nullptr) noexcept;

    DocumentView(const DocumentView &)            = delete;
    DocumentView &operator=(const DocumentView &) = delete;
    DocumentView(DocumentView &&)                 = delete;
    DocumentView &operator=(DocumentView &&)      = delete;
    DocumentView(DocumentView *sourceView)        = delete;

    ~DocumentView() noexcept override;

    Id id() const noexcept
    {
        return m_id;
    }

    enum class LayoutMode
    {
        SINGLE = 0,
        HORIZONTAL,
        VERTICAL,
        BOOK,
        GRID,
        COUNT
    };

    enum class FitMode
    {
        Width = 0,
        Height,
        Window,
        // "Smart" fit modes ignore blank page margins: the tight content
        // bounding box (returned by Model::contentBBox for PDFs) is fit to
        // the viewport instead of the raw page rectangle, and the view is
        // centred on the content region so the margins get pushed off-screen.
        WidthSmart,
        HeightSmart,
        COUNT
    };

    // This view's local options: a copy of the global config taken when the
    // view is created, so changing it only affects this view. Model,
    // GraphicsView and the annotation items read from it too.
    const Config &config() const noexcept
    {
        return m_config;
    }

    Config &localConfig() noexcept
    {
        finishProbe(); // sets the options for the type of the file
        return m_config;
    }

    const Config &globalConfig() const noexcept
    {
        return m_global;
    }

    // Applies a change to this view's local options. `section` is the
    // top-level config section that changed (e.g. "page", "scrollbars");
    // several changes in one event-loop tick are applied together.
    void localConfigChanged(const QString &section) noexcept;
    // After openAsync() the type of the file is found out in the background.
    // This waits for it, for who needs the type or the options set for it.
    void finishProbe() noexcept;

    void cancelAllRenders() noexcept;
    // Starts the times after which a hidden view shrinks MuPDF's store and
    // sleeps (tabs.sleep_after) again; stops them if the view is shown, and the
    // latter if it never sleeps.
    void startSleepTimer() noexcept;

    // The options a new view of this file type would start with: the global
    // ones, with the overrides of [filetype.<type>] on top.
    Config freshLocalConfig() const noexcept;

    // Pages per row of the grid layout; re-lays the pages out if it is shown.
    void setGridColumns(int columns) noexcept;
    int gridColumns() const noexcept
    {
        return m_grid_columns;
    }

    void setSpacing(int spacing) noexcept
    {
        m_spacing = spacing;
    }

    int spacing() const noexcept
    {
        return m_spacing;
    }

    Model *model() const noexcept
    {
        return m_model;
    }

    GraphicsView *graphicsView() const noexcept
    {
        return m_gview;
    }

    GraphicsScene *graphicsScene() const noexcept
    {
        return m_gscene;
    }

    float rotation() const noexcept
    {
        return m_model->rotation();
    }
    FitMode fitMode() const noexcept
    {
        return m_fit_mode;
    }

    GraphicsView::Mode selectionMode() const noexcept
    {
        return m_gview->mode();
    }

    int pageNo() const noexcept
    {
        return m_pageno;
    }

    int numPages() const noexcept
    {
        return m_model->numPages();
    }

    Model::FileType fileType() const noexcept
    {
        return m_model->m_filetype;
    }

    QString fileName() const noexcept
    {
        return QFileInfo(m_model->filePath()).fileName();
    }

    const QString &filePath() const noexcept
    {
        return m_model->filePath();
    }

    float dpr() const noexcept
    {
        return m_model->DPR();
    }

    bool invertColor() const noexcept
    {
        return m_model->invertColor();
    }

    bool fileOpenedSuccessfully() const noexcept
    {
        return m_model->success();
    }

    bool autoReload() const noexcept
    {
        return m_auto_reload;
    }

    void setAutoResize(bool state) noexcept
    {
        m_auto_resize = state;
    }

    bool autoResize() const noexcept
    {
        return m_auto_resize;
    }

    void Undo() noexcept
    {
        if (m_model && m_model->undoStack()->canUndo())
            m_model->undoStack()->undo();
    }

    void Redo() noexcept
    {
        if (m_model && m_model->undoStack()->canRedo())
            m_model->undoStack()->redo();
    }

    double zoom() noexcept
    {
        return m_current_zoom;
    }

    bool isModified() const noexcept
    {
        return m_is_modified;
    }

    bool canGoBack() const noexcept
    {
        return m_loc_history_index > 0;
    }

    bool canGoForward() const noexcept
    {
        return m_loc_history_index >= 0
               && m_loc_history_index + 1 < (int)m_loc_history.size();
    }

    LayoutMode layoutMode() const noexcept
    {
        return m_layout_mode;
    }

    void setContainer(DocumentContainer *container) noexcept
    {
        m_container = container;
    }

    DocumentContainer *container() const noexcept
    {
        return m_container;
    }

    // Moves this split out of its tab, at the page it shows: into a window of
    // its own or into a tab of its own. False if there was nothing to move
    // (it is the only split of the tab, or it has no file) or it failed.
    // `confirm`: ask about unsaved changes first (off when the caller already
    // has).
    bool detachToWindow(bool confirm = true) noexcept;
    bool detachToTab(bool confirm = true) noexcept;

    void set_source(DocumentView *source) noexcept
    {
        m_source_view = source;
    }

    DocumentView *source() const noexcept
    {
        return m_source_view;
    }

    void clear_source() noexcept
    {
        m_source_view = nullptr;
    }

    bool is_portal() const noexcept
    {
        return m_source_view != nullptr;
    }

    // When set, this view is never recorded in the recent-files history
    // (checked alongside is_portal() everywhere a tab close/window close
    // would otherwise call insertFileToDB()).
    void setNoHistory(bool state) noexcept
    {
        m_no_history = state;
    }

    bool noHistory() const noexcept
    {
        return m_no_history;
    }

    DocumentView *portal() const noexcept
    {
        return m_portal_view;
    }

    void setActive(bool state) noexcept
    {
        m_gview->setActive(state);
        m_gview->update();
        updateMinimap();
    }

    bool isActive() const noexcept
    {
        return m_gview->isActive();
    }

    void setSplitMaximized(bool state) noexcept
    {
        m_gview->setSplitMaximized(state);
        m_gview->update();
    }

    bool isSplitMaximized() const noexcept
    {
        return m_gview->isSplitMaximized();
    }

    bool visual_line_mode() const noexcept
    {
        return m_visual_line_mode;
    }

    bool caretMode() const noexcept
    {
        return m_caret_mode;
    }

    bool isThumbnailView() const noexcept
    {
        return m_thumbnail_mode;
    }

    // Reads the file again, right away
    void reloadFile() noexcept;

    bool hasTextSelection() const noexcept
    {
        return (!m_selection_start.isNull() && m_selection_start_page >= 0
                && m_selection_end_page >= 0);
    }

    QString extractText(bool formatted) const noexcept
    {
        return pageText(m_pageno, formatted);
    }

    // The text of any page (0-based), "" if it has none.
    QString pageText(int pageno, bool formatted) const noexcept
    {
        return QString::fromStdString(
            m_model->getTextInPage(pageno, formatted));
    }

#ifdef WITH_LUA
    struct ViewEventCallback
    {
        int ref;
        CallbackFn invoker;
        bool is_once = false;
    };

    void addEventListener(DispatchType type, int handle, bool is_once,
                                 CallbackFn callback) noexcept
    {
        m_lua_event_dispatcher[type].push_back(
            {.ref = handle, .invoker = callback, .is_once = is_once});
    }

    void clearEventListeners(DispatchType type) noexcept
    {
        m_lua_event_dispatcher[type].clear();
    }

    // Whether a script listens, to this view or to all
    [[nodiscard]] bool hasEventListener(DispatchType type) const noexcept;

    enum class ContextMenuType
    {
        TextSelection = 0,
        RegionSelection
    };

    using MenuCallbackFn = std::function<void(DocumentView *, QMenu *)>;

    struct MenuCallback
    {
        int ref;
        MenuCallbackFn invoker;
        bool is_once = false;
    };

    void addContextMenuListener(ContextMenuType type, int handle,
                                       bool is_once,
                                       MenuCallbackFn callback) noexcept
    {
        m_lua_context_menu_dispatcher[type].push_back(
            {.ref = handle, .invoker = callback, .is_once = is_once});
    }

    void clearContextMenuListeners(ContextMenuType type) noexcept
    {
        m_lua_context_menu_dispatcher[type].clear();
    }

    void removeEventListener(DispatchType type, int handle) noexcept;
    void removeContextMenuListener(ContextMenuType type, int handle) noexcept;
#endif

#ifdef WITH_SYNCTEX
    void synctexLocateInDocument(const char *fileName, int line) noexcept;
    void synctexForwardSearch(const QString &texPath, int line,
                              int col) noexcept;
#endif

    void startGifPlayback() noexcept;
    void stopGifPlayback() noexcept;

    void setAutoReload(bool state) noexcept;
    void setDPR(float dpr) noexcept;
    // Like setDPR(), but a hidden view is only drawn again when it is shown
    void updateDPR(float dpr) noexcept;
    QString selectionText(bool formatted = false,
                          const std::string &page_separator
                          = "\n") const noexcept;

    // The jump locations of this view (what GoBackHistory and GoForwardHistory
    // walk through), and the index of the current one (-1: none).
    const std::vector<PageLocation> &locationHistory() const noexcept
    {
        return m_loc_history;
    }
    int locationHistoryIndex() const noexcept
    {
        return m_loc_history_index;
    }
    // Between a point of the canvas (scene) and a point of a page, in page
    // points from the top left of the page. The second one needs the page to
    // be shown, that is among the pages that are loaded.
    bool scenePosToPage(QPointF scenePos, int &pageno,
                        QPointF &pagePoint) const noexcept;
    bool pagePosToScene(int pageno, QPointF pagePoint,
                        QPointF &scenePos) const noexcept;

    bool pageAtScenePos(QPointF scenePos, int &outPageIndex,
                        GraphicsImageItem *&outPageItem) const noexcept;
    void setPortal(DocumentView *portal) noexcept;
    void clearPortal() noexcept;
    // Drops the portal pointer without touching the portal (it is gone).
    void forgetPortal() noexcept
    {
        m_portal_view = nullptr;
    }
    void set_visual_line_mode(bool state) noexcept;

    // Caret mode (accessibility feature, cf. Firefox/Okular "caret
    // browsing"): a keyboard-driven, character-granularity text cursor.
    // Movement/select-extend are separate commands (mirroring
    // scroll_left/right/up/down) so they get independent keybindings.
    void ToggleCaretMode() noexcept;
    void caretMoveLeft() noexcept;
    void caretMoveRight() noexcept;
    void caretMoveUp() noexcept;
    void caretMoveDown() noexcept;
    void caretMoveLineStart() noexcept;
    void caretMoveLineEnd() noexcept;
    void caretSelectLeft() noexcept;
    void caretSelectRight() noexcept;
    void caretSelectUp() noexcept;
    void caretSelectDown() noexcept;
    void caretMoveWordNext() noexcept;
    void caretMoveWordPrev() noexcept;
    void caretMoveDocStart() noexcept;
    void caretMoveDocEnd() noexcept;
    void caretSelectWordNext() noexcept;
    void caretSelectWordPrev() noexcept;
    void caretSelectDocStart() noexcept;
    void caretSelectDocEnd() noexcept;
    void caretMoveWordEnd() noexcept;
    // vim f / F: move to the next / previous occurrence of a character on
    // the line. Repeat is vim's ; (same way) and , (the other way).
    void caretFindChar(uint32_t rune, bool forward) noexcept;
    void caretRepeatFind(bool reverse) noexcept;
    // Vim-style visual mode: while on, every caret movement extends the
    // selection from where it was turned on.
    // "Find my cursor": scrolls the caret into view and pulses a shrinking
    // ring around it.
    void caretLocate() noexcept;
    void caretToggleVisual() noexcept;
    // Linewise (vim V): the selection is always whole lines.
    void caretToggleVisualLine() noexcept;
    void caretExitVisual() noexcept;
    bool caretVisual() const noexcept
    {
        return m_caret_visual;
    }
    // Highlights the caret-mode selection and drops it, keeping the caret.
    void caretHighlightSelection() noexcept;
    void FollowLink(const Model::LinkInfo &info) noexcept;
    void setInvertColor(bool invert) noexcept;
    // How to show a document when it opens, instead of layout.initial_fit and
    // zoom.level. A zoom wins over a fit.
    struct OpenOptions
    {
        std::optional<FitMode> fit;
        std::optional<double> zoom;
        // Show the first page before all pages of a document with chapters
        // (EPUB) are counted. Only if nothing asks for another page or zoom
        // as soon as the file is open.
        bool first_page_early = false;
    };
    void openAsync(const QString &filePath) noexcept
    {
        openAsync(filePath, OpenOptions{});
    }
    void openAsync(const QString &filePath,
                   const OpenOptions &options) noexcept;
    // Page to jump to once the file's first layout and render are done (see
    // handleOpenFileFinished()). GotoPage() can't be used earlier: on large
    // documents the page offsets it depends on are not cached yet.
    // For a file that was just given to openAsync(), see OpenOptions
    void disableEarlyFirstPage() noexcept
    {
        m_open_options.first_page_early = false;
    }
    // While the pages are still being counted, runs `fn` once they are and
    // returns true.
    bool waitForPageCount(std::function<void()> fn) noexcept;
    void setPendingPage(int pageno) noexcept
    {
        m_pending_page = pageno;
    }
    bool EncryptDocument() noexcept;
    bool DecryptDocument() noexcept;
    void ReselectLastTextSelection() noexcept;
    // Where the top left corner of a page is in the scene, also if the page
    // is not loaded.
    [[nodiscard]] QPointF pageScenePos(int pageno) const noexcept;
    void positionPageItem(GraphicsImageItem *pageItem, int pageno) noexcept;
    void createAndAddPageItem(int pageno, QImage image, QSize fullSize = {},
                              QRect region = {}) noexcept;
    void renderImage() noexcept;
    // Shows the SVG at once, stretched if need be, and has it drawn for the
    // current zoom in the background.
    void renderSvg() noexcept;
    [[nodiscard]] bool svgIsCurrent() const noexcept;
    void renderPages() noexcept;
    // Refresh once scrolling or zooming settles: like renderPages(), but leaves
    // alone the pages that are already rendered with identical settings.
    void refreshVisiblePages() noexcept;
    void renderPagesImpl(bool skipCurrent) noexcept;
    void renderPage() noexcept;
    void renderPageImpl(bool skipCurrent) noexcept;
    void handleTextHighlightRequested() noexcept;
    void handleTextUnderlineRequested() noexcept;
    void handleTextSquigglyRequested() noexcept;
    void handleTextStrikeOutRequested() noexcept;
    void markSelectedText(Model::TextMarkup kind) noexcept;
    void handleTextCommentRequested() noexcept;
    // keepPosition keeps the centre of the view in place; without it the view
    // moves to the current page.
    void setFitMode(FitMode mode, bool keepPosition = true) noexcept;
    void GotoPage(int pageno) noexcept;
    // showMarker: point out the target with the jump marker
    void GotoLocation(const PageLocation &targetlocation,
                      bool showMarker = true) noexcept;
    // Fits the document to the current size now, instead of once a resize
    // has settled.
    void refitNow() noexcept;
    void CenterOnLocation(const PageLocation &targetlocation) noexcept;
    void GotoPageWithHistory(int pageno) noexcept;
    void GotoLocationWithHistory(const PageLocation &targetlocation) noexcept;
    // GotoPage() for a next/previous page change: keeps the part of the page
    // in view when behavior.keep_view is on.
    void gotoPageKeepingView(int pageno) noexcept;
    // `count` turns of the page: a spread in book layout, a row in grid layout
    void GotoNextPage(int count = 1) noexcept;
    void GotoPrevPage(int count = 1) noexcept;
    void GotoFirstPage() noexcept;
    void GotoLastPage() noexcept;
    void setZoom(double factor, bool restoreLocation = true) noexcept;
    // Show, move or hide the minimap for the current view and options.
    void updateMinimap() noexcept;
    // The cheap update for scrolling: moves the marker, and falls back to
    // updateMinimap() when more than that has changed.
    void updateMinimapMarker() noexcept;
    void setZoomAnchored(double factor, QPointF anchorScenePos) noexcept;
    enum class SearchScope
    {
        All,
        Below,
        Above,
    };
    void Search(const QString &term, bool useRegex) noexcept;
    void SearchInPage(int pageno, const QString &term) noexcept;
    void SearchCancel() noexcept;
    // Searching while typing (search.incremental). The view shows the first
    // match after where the typing began, or that place if there is none.
    void searchTyped(const QString &term, bool useRegex) noexcept;
    // Enter: keeps the match that is shown. Searches as usual if nothing was
    // typed before.
    void acceptTypedSearch(const QString &term, bool useRegex) noexcept;
    // Escape: goes back to the old position and the old search
    void cancelTypedSearch() noexcept;
    // The user went on elsewhere: the view stays where it is
    void leaveTypedSearch() noexcept;
    [[nodiscard]] SearchState searchState() const noexcept;
    void setSearchScope(SearchScope scope) noexcept
    {
        m_search_scope = scope;
    }
    void ZoomIn() noexcept;
    void ZoomOut() noexcept;
    void ZoomReset() noexcept;

    // Text-size commands for reflowable documents (EPUB/FB2/MOBI): drive
    // MuPDF's layout_em, which actually re-paginates the document (more
    // text per page = fewer pages), unlike ZoomIn/ZoomOut which stay pure
    // raster scaling. No-op when Model::supports_reflow() is false.
    void ReflowFontSizeIncrease() noexcept;
    void ReflowFontSizeDecrease() noexcept;
    void ReflowFontSizeReset() noexcept;
    void NextHit() noexcept;
    void PrevHit() noexcept;
    void GotoHit(int index) noexcept;
    // Where each hit of the last search is (top-left corner of the match, in
    // the order of NextHit()). Empty until the search has finished.
    [[nodiscard]] std::vector<PageLocation> searchHitLocations() const noexcept;
    void ScrollLeft() noexcept;
    void ScrollRight() noexcept;
    void ScrollUp() noexcept;
    void ScrollDown() noexcept;
    void ScrollDown_HalfPage() noexcept;
    // Scrolls by (dx, dy) pixels, or to an absolute scroll position.
    void ScrollBy(int dx, int dy) noexcept;
    void ScrollTo(int x, int y) noexcept;
    [[nodiscard]] QPoint scrollPosition() const noexcept;
    [[nodiscard]] QPoint scrollMaximum() const noexcept;
    // Pages (0-based) currently on screen, in order.
    [[nodiscard]] std::vector<int> VisiblePages() noexcept;
    // Selects the text from `from` to `to` (page-space points), reading
    // order. Both pages must be rendered (visible or preloaded); returns
    // false otherwise, or if the format has no selectable text.
    bool SelectTextRange(const PageLocation &from,
                         const PageLocation &to) noexcept;
    void ScrollUp_HalfPage() noexcept;
    // Like vim's zz: in caret mode, scrolls the caret's line to the middle of
    // the view. Otherwise centers the current page.
    void CenterView() noexcept;
    void RotateClock() noexcept;
    // Turns the pages to `degrees`, a multiple of 90 (e.g. 0, 270 or -90).
    void setRotation(int degrees) noexcept;
    void RotateAnticlock() noexcept;
    void FlipH() noexcept;
    void FlipV() noexcept;
    // Lets the user drag out a rectangle, once, and gives it to `cb`; the mode
    // from before comes back. `prompt` says what the rectangle is for, and is
    // shown until then. `cancelled` is called instead of `cb` if the user
    // cancels, changes the mode or starts another selection.
    void startRegionSelect(std::function<void(QRectF)> cb,
                           const QString &prompt           = {},
                           std::function<void()> cancelled = {}) noexcept;
    // Returns whether a selection was waiting.
    bool cancelRegionSelect() noexcept;
    // What the user is asked to select now, or empty.
    QString regionPrompt() const noexcept
    {
        return m_region_select_cb ? m_region_prompt : QString();
    }
    // The page under the middle of a scene rectangle, and the part of the
    // rectangle that is on it in page points. False if no page is there.
    bool regionToPage(QRectF area, int &pageno, QRectF &rect) const noexcept;
    // Crops the already-rendered page pixmap to the given scene-space region
    // and returns it as a standalone QImage (empty if the region doesn't map
    // onto a rendered page). Shared by CopyRegionAsImage() and the Lua
    // region_select_image() API.
    QImage regionImage(QRectF area) noexcept;
    // The current page rendered as an image (about 150 dpi), for attaching to
    // a chat message. Null if it cannot be rendered.
    QImage currentPageImage() noexcept;
    // Writes pages (0-based, in the given order) to files.
    //  * Pictures (png, jpg, webp, bmp, tif, ...): one file per page, rendered
    //    at `dpi`. One name is a pattern (%d or %03d is the page number, or
    //    "-<number>" is put before the extension); several names are one for
    //    each page. The format is the extension, png when there is none.
    //  * pdf, text (txt), html, xhtml, cbz, docx, odt: one file with all the
    //    pages (one name). svg: one file per page.
    // With `split`, the formats that make one file for all the pages make one
    // file per page instead, named like pictures. Images and DjVu can only
    // be written as pictures or pdf. Nothing is
    // written unless everything is valid and, without `overwrite`, no file
    // exists: then `existing` (if given) is set. `written` gets the files.
    bool exportPages(const QStringList &names, const std::vector<int> &pages,
                     int dpi = 150, bool overwrite = true,
                     QStringList *written = nullptr, QString *error = nullptr,
                     bool *existing = nullptr, bool split = false) noexcept;
    // The first half of exportPages(): checks everything and collects what is
    // needed from the view. The plan can then be written on another thread,
    // see ExportJob.
    bool planExport(const QStringList &names, const std::vector<int> &pages,
                    int dpi, bool overwrite, bool split, PageExport *plan,
                    QString *error, bool *existing = nullptr) noexcept;
    // Decoded embedded image (native resolution) at a scene position, or a
    // null QImage if there isn't one there. Used to drag an image out of the
    // document (GraphicsView::setImageDragProvider()).
    QImage imageAt(QPointF scenePos) noexcept;
    QMap<QString, Model::LinkInfo> LinkKB() noexcept;
    void ClearTextSelection() noexcept;
    void YankSelection(bool formatted = true) noexcept;
    void FileProperties() noexcept;
    // True if there is nothing left to save: false if saving failed or the
    // user cancelled choosing a file.
    bool SaveFile() noexcept;
    // Saves into `path` (asked for if empty) and goes on with that file. False
    // if it was not saved.
    bool SaveAsFile(const QString &path = {}) noexcept;
    // behavior.save_mode: saves into a new file instead, and follows it.
    // Original: the user chose the open file itself, so save into it.
    enum class NewFileSave
    {
        Saved,
        Cancelled,
        Original
    };
    NewFileSave saveToNewFile() noexcept;
    bool saveAndFollow(const QString &target) noexcept;
    bool saveInPlace() noexcept;
    void CloseFile() noexcept;
    void ToggleCommentMarkers() noexcept;
    void ToggleThumbnailPanel() noexcept;
    [[nodiscard]] GraphicsImageItem *pageItemAt(int pageno) const noexcept;
    void ToggleAutoResize() noexcept;
    // Crops every rendered page to its tight content bounding box (see
    // Model::contentBBox), hiding blank margins entirely rather than just
    // fitting zoom to the content region like the *Smart fit modes do.
    void ToggleTrimMargins() noexcept;
    bool isTrimMargins() const noexcept
    {
        return m_trim_margins;
    }
    void ToggleTextHighlight() noexcept;
    void ToggleTextUnderline() noexcept;
    void ToggleTextSquiggly() noexcept;
    void ToggleTextStrikeOut() noexcept;
    void ToggleRegionSelect() noexcept;
    void ToggleAnnotRect() noexcept;
    void ToggleAnnotRedact() noexcept;
    // Permanently removes what is under the redaction marks, after asking
    void ApplyRedactions() noexcept;
    void ToggleAnnotEllipse() noexcept;
    void ToggleAnnotPolygon() noexcept;
    void ToggleAnnotNote() noexcept;
    // Places an image on the page: at `scenePos`, or in the middle of the
    // view. Asks for the file if `path` is empty.
    void AddImageAnnotation(const QString &path = {},
                            std::optional<QPointF> scenePos = {}) noexcept;
    void ToggleAnnotSelect() noexcept;
    void ToggleAnnotPopup() noexcept;
    void ToggleTextSelection() noexcept;
    void NarrowToRegion() noexcept;
    void NarrowToPages(int startPage1, int endPage1) noexcept;
    void NarrowToSectionByTitle(const QString &title) noexcept;
    void WidenRegion() noexcept;
    // Zooms so `sceneRect` fills the viewport as closely as possible and
    // centers on it — unlike NarrowToRegion(), the rest of the page/document
    // stays reachable by scrolling, nothing is cropped out of view.
    void ZoomToRegion(QRectF sceneRect) noexcept;
    // Starts region selection; once the user drags out a rect, zooms to it
    // via ZoomToRegion().
    void ZoomToSelection() noexcept;
    bool isNarrowed() const noexcept
    {
        return m_is_narrow;
    }
    void GoBackHistory() noexcept;
    void GoForwardHistory() noexcept;
    void ClearKBHintsOverlay() noexcept;
    void UpdateKBHintsOverlay(const QString &input) noexcept;
    void NextSelectionMode() noexcept;
    void NextFitMode() noexcept;
    void setLayoutMode(const LayoutMode &mode) noexcept;
    void addToHistory(const PageLocation &location) noexcept;
    PageLocation CurrentLocation() noexcept;
    void Reshow_jump_marker() noexcept;
    void Copy_page_image() noexcept;
    void rotateHelper() noexcept;
signals:
    void openFileInNewTabRequested(const QString &filePath,
                                   const LektraCallbackFn &cb);
    void allRendersFinished();
    void linkPreviewRequested(DocumentView *view,
                              const BrowseLinkItem *linkItem);
    void ctrlLinkClickRequested(DocumentView *view,
                                const BrowseLinkItem *linkItem);
    void linkOpenInNewTabRequested(DocumentView *view,
                                   const BrowseLinkItem *linkItem);
    void linkOpenVSplitRequested(DocumentView *view,
                                 const BrowseLinkItem *linkItem);
    void linkOpenHSplitRequested(DocumentView *view,
                                 const BrowseLinkItem *linkItem);
    // Fired for an External link's URI (from a click or from keyboard
    // link-hint following) — the receiver (Lektra) decides whether it's a
    // file:// URI pointing at something openable locally, falling back to
    // QDesktopServices::openUrl otherwise.
    void externalLinkRequested(const QString &uri);
    void requestFocus(DocumentView *view);
    void openFileFailed(DocumentView *doc);
    void openFileFinished(DocumentView *doc, Model::FileType filetype);
    // The first page is about to be shown, but openFileFinished() has to wait
    // until all pages are counted, see OpenOptions::first_page_early
    void openFileStarted(DocumentView *doc);
    void searchBarSpinnerShow(bool state);
    void pageChanged(int pageno);
    void zoomChanged(double factor);
    void fitModeChanged(FitMode mode);
    void rotationChanged(float angle);
    void selectionModeChanged(GraphicsView::Mode mode);
    void regionPromptChanged();
    void statusbarNameChanged(const QString &name);
    void fileNameChanged(const QString &name);
    void searchCountChanged(int count);
    void searchIndexChanged(int index);
    void searchTermChanged(const QString &term, bool regex);
    void searchClearRequested();
    void totalPageCountChanged(int total);
    void clipboardContentChanged(const QString &content);
    void insertToDBRequested(const QString &filepath, int pageno);
    void highlightColorChanged(const QColor &color);
    void autoResizeActionUpdate(bool state);
    void currentPageChanged(int pageno);
    void modifiedChanged(bool modified);
    void narrowModeChanged(bool narrowed);
    void narrowPageRangeChanged(int from1, int to1, int total);
    void historyChanged();
    void closed();

private slots:
    void handle_password_required() noexcept;
    void handle_wrong_password() noexcept;
    bool finishEncryptionChange(bool saved) noexcept;
    BrowseLinkItem *linkAtScenePos(QPointF scenePos) const noexcept;
    void handleLinkCtrlClickRequested(QPointF scenePos) noexcept;
    void handleLinkPreviewRequested(QPointF scenePos) noexcept;
    void handleLinkMiddleClickRequested(QPointF scenePos) noexcept;
    void handleTextSelection(QPointF start, QPointF end) noexcept;
    void handleClickSelection(int clickType, QPointF scenePos) noexcept;
    void
    handleSearchResults(const QMap<int, std::vector<Model::SearchHit>> &results,
                        qint64 id) noexcept;
    void handlePartialSearchResults(
        const QMap<int, std::vector<Model::SearchHit>> &results,
        qint64 id) noexcept;
    void handleAnnotSelectRequested(QRectF area) noexcept;
    void handleAnnotSelectRequested(QPointF area) noexcept;
    void handleAnnotSelectClearRequested() noexcept;
    // Moving and resizing of the selected annotation (annot select mode).
    bool grabAnnotation(QPointF scenePos) noexcept;
    Qt::CursorShape annotationCursor(QPointF scenePos) noexcept;
    void dragAnnotation(QPointF scenePos, bool keepAspect) noexcept;
    void dropAnnotation(QPointF scenePos) noexcept;
    void cancelAnnotationDrag() noexcept;
    void handleRegionSelectRequested(QRectF area) noexcept;
    void handleAnnotRectRequested(QRectF area) noexcept;
    // How the shape drawn in `mode` looks, for its preview while drawing
    GraphicsView::ShapeStyle shapeStyle(GraphicsView::Mode mode) const;
    void handleAnnotRedactRequested(QRectF area) noexcept;
    void handleAnnotEllipseRequested(QRectF area) noexcept;
    void handleAnnotPolygonRequested(const QVector<QPointF> &points) noexcept;
    void handleAnnotNoteRequested(QRectF area) noexcept;
    void handleAnnotPopupRequested(QPointF scenePos) noexcept;
    void handleHScrollValueChanged(int value) noexcept;
    void handleVScrollValueChanged(int value) noexcept;
    void handleReloadRequested(int pageno = -1) noexcept;
    void handleReloadPasswordRequired() noexcept;
    void handleDeferredResize() noexcept;
    // The spinner only appears if loading takes a moment, so that it does not
    // flash for files that open quickly.
    void startSpinner() noexcept;
    void stopSpinner() noexcept;
    void handleDocumentRelayouted() noexcept;

#ifdef WITH_SYNCTEX
    void handleSynctexJumpRequested(QPointF scenePos) noexcept;
#endif
    void handleOpenFileFinished() noexcept;
    void handlePagesCounted() noexcept;
    void finishOpening() noexcept;
    void handleOpenFileFailed() noexcept;

protected:
    void handleContextMenuRequested(const QPoint &globalPos,
                                    bool *handled) noexcept;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void enterEvent(QEnterEvent *event) override;

private:
    // What is on screen of a page; null if nothing has been drawn yet.
    [[nodiscard]] QImage screenImage(int pageno) const noexcept;
    [[nodiscard]] QPointF hitSceneCenter(int page,
                                         const Model::SearchHit &hit) const noexcept;

    struct HitRef
    {
        int page;
        int indexInPage;
    };

    enum Direction
    {
        LEFT = 0,
        RIGHT,
        UP,
        DOWN
    };

    // Total scene-axis extent across all pages
    double totalPageExtent() const noexcept
    {
        return m_page_offsets.empty() ? 0.0 : m_page_offsets.back();
    }

    double pageXOffset(int pageno, double pageW, double sceneW) const noexcept;
    // Grid layout: the first page of the row `pageno` is in, and the page
    // after its last (the document's page count at most).
    int gridRowStart(int pageno) const noexcept;
    int gridRowEnd(int pageno) const noexcept;
    double pageOffset(int pageno) const noexcept;
    double pageStride(int pageno) const noexcept;
    void CopyTextFromRegion(QRectF area) noexcept;
    void CopyRegionAsImage(QRectF area) noexcept;
    void CopyRegionAsImageAtDPI(QRectF area) noexcept;
    void SaveRegionAsImage(QRectF area) noexcept;
    void OpenRegionInViewer(QRectF area,
                            bool withDefaultViewer = false) noexcept;
    void applyNarrow(QRectF sceneRect) noexcept;
    void refreshNarrowVisuals() noexcept;
    void remapNarrowForRotation(bool clockwise) noexcept;
    QRectF narrowSceneRect() const noexcept;
    struct ReloadFileInfo
    {
        bool exists = false;
        qint64 size = 0;
        QDateTime lastModified;
        QString fileName;
    };

    void onFileReloadRequested(const QString &path) noexcept;
    void tryReloadLater(int attempt) noexcept;
    void handleReloadStat(int attempt, quint64 generation,
                          const ReloadFileInfo &info) noexcept;
    void startReload(bool ownSave) noexcept;
    void handleReloadFinished(bool reloaded) noexcept;
    // Whether the document may be saved now. If not, says why.
    [[nodiscard]] bool canSaveNow() noexcept;
    void watchFile() noexcept;
    void onFolderChanged() noexcept;
    void noteOwnSave() noexcept;
    bool isOwnSave(const ReloadFileInfo &file) const noexcept;

    void initGui() noexcept;
    void setModified(bool state) noexcept;
    void requestPageRender(int pageno, bool force = false,
                           bool visible = true) noexcept;
    void startNextRenderJob() noexcept;
    void clearLinksForPage(int pageno) noexcept;
    void clearAnnotationsForPage(int pageno) noexcept;
    void clearSearchItemsForPage(int pageno) noexcept;
    void clearVisibleAnnotations() noexcept;
    void clearVisiblePages() noexcept;
    void clearVisibleLinks() noexcept;
    // `keepOldPicture`: the page's current picture shows the same thing at
    // another zoom, so it can stand in for the backdrop until that is drawn.
    void renderPageFromImage(int pageno, QImage image, QSize fullSize = {},
                             QRect region = {},
                             bool keepOldPicture = false) noexcept;
    // Tells the render job which part of the page is on screen, so a page that
    // is too big to render whole is only rendered where it is looked at.
    void setRenderClip(Model::RenderJob &job) const noexcept;
    // Keeps a small picture of the whole page under a partially rendered page
    // (see GraphicsImageItem::setBackdrop), so the part that is not rendered
    // yet shows a blurry page instead of a blank one while the view moves.
    // The picture is drawn in the background, one page at a time.
    void updatePageBackdrop(int pageno) noexcept;
    void startNextBackdrop() noexcept;
    void cancelBackdrops() noexcept;
    // What a backdrop of the page depends on: how the page is shown, and (key
    // only) which revision of its content.
    [[nodiscard]] QString backdropLook(int pageno) const noexcept;
    [[nodiscard]] QString backdropKey(int pageno) const noexcept;
    // True when a partially rendered page no longer covers what is visible.
    bool regionNeedsRefresh(int pageno) const noexcept;
    bool preloadRegionNeedsRefresh(int pageno) const noexcept;
    void keepCurrentPage(int pageno) noexcept;
    void renderLinks(int pageno, const std::vector<Model::RenderLink> &links,
                     bool append = false) noexcept;
    void renderAnnotations(
        const int pageno,
        const std::vector<Model::RenderAnnotation> &annots) noexcept;
    void buildFlatSearchHitIndex() noexcept;
    int getClosestHitIndex(bool above = false, bool wrap = true) noexcept;
    // Page numbers, sorted and without duplicates: cheaper to build and search
    // than a std::set for the handful of pages involved on every scroll tick.
    using PageList = std::vector<int>;
    static bool inPageList(const PageList &pages, int pageno) noexcept
    {
        return std::binary_search(pages.begin(), pages.end(), pageno);
    }
    void removeUnusedPageItems(const PageList &visiblePages) noexcept;
    PageList pagesToKeep() noexcept;
    void dropScrolledPages() noexcept;
    void clearDocumentItems() noexcept;
    void ensureVisiblePagePlaceholders() noexcept;
    void updateCurrentPage() noexcept;
    void updateCurrentHitHighlight() noexcept;
    void scrollToCurrentHit() noexcept;
    void zoomHelper(const PageLocation &loc = {-1, 0, 0}) noexcept;
    void repositionPages();
    // Restores the viewport position after a synchronous zoom relayout: finds
    // where the page-local point (relX, relY) on anchorPage now sits in the
    // scene and centers the view so it lands back at viewportRatio's
    // position in the viewport. Used by setZoomAnchored() for both the
    // SINGLE and multi-page layout branches so zoom-anchoring behaves
    // identically across layout modes.
    void restoreZoomAnchor(int anchorPage, double relX, double relY,
                           const QPointF &viewportRatio) noexcept;
    // The page whose slot along the scrolling direction holds the point, even
    // when the point is in a margin or a gap (-1 if there are no pages yet).
    int nearestPageToScenePos(QPointF scenePos) const noexcept;
    // Where the zoom commands zoom around: the mouse cursor if it is over the
    // view (and zoom.anchor_to_mouse is on), the centre of the view otherwise.
    QPointF zoomCommandAnchor() const noexcept;
    void cachePageStride() noexcept;
    void updateSceneRect() noexcept;
    // For reflowable documents (EPUB/FB2/MOBI), re-paginate to the current
    // viewport size at the given font size (layout_em) — saving the
    // current reading position as a fraction (m_relayout_saved_fraction)
    // so handleDocumentRelayouted() can restore roughly the same place
    // once the new pagination is live. Only called from
    // ReflowFontSizeIncrease()/Decrease(); no-op for non-reflowable
    // formats (Model::supports_reflow() gates it).
    void applyReflow(float em) noexcept;
    void initConnections() noexcept;
    void resetConnections() noexcept;
    // openFileFailed/passwordRequired/wrongPassword — connected once in the
    // constructor, but resetConnections() (called by CloseFile(), which
    // openAsync() runs before every open attempt, including the very first)
    // does a blanket m_model->disconnect(this) that severs them. Re-run
    // right after CloseFile() in openAsync() so a failed/password-protected
    // open still reaches DocumentView instead of silently going nowhere.
    void connectModelFailureSignals() noexcept;
    QGraphicsPathItem *ensureSearchItemForPage(int pageno) noexcept;

    PageList getPreloadPages(const std::set<int> &visiblePages) noexcept;
    const std::set<int> &getVisiblePages() noexcept;
    void invalidateVisiblePagesCache() noexcept;
    void showScrolledPages() noexcept;
    void finishZoomScroll() noexcept;
    void removePageItem(int pageno) noexcept;
    void createAndAddPlaceholderPageItem(int pageno) noexcept;
    void prunePendingRenders(const PageList &visiblePages) noexcept;
    void renderSearchHitsForPage(int pageno) noexcept;
    void renderSearchHitsInScrollbar() noexcept;
    void clearSearchHits() noexcept;
    void setSearchBusy(bool busy) noexcept;
    void setSearchTerm(const QString &term, bool regex) noexcept;
    void startSearch(const QString &term, bool useRegex) noexcept;
    void dispatchSearch() noexcept;
    void beginTypedSearch() noexcept;
    void returnToTypedSearchStart() noexcept;
    int firstHitAfterTypedSearchStart() const noexcept;
    void showNoHits() noexcept;
    void repeatSearch() noexcept;
    void showRepeatedSearch() noexcept;
    QPainterPath searchHitPath(const Model::SearchHit &hit,
                               const QTransform &toScene) const noexcept;
    void filterHitsToNarrow(
        QMap<int, std::vector<Model::SearchHit>> &results) const noexcept;
    QGraphicsPathItem *m_current_search_hit_item{nullptr};
    QSizeF pageSceneSize(int pageno) const noexcept;
    // Full page dims, or (m_trim_margins) the tight content-bbox dims —
    // points, pre-scale/rotation. Drop-in replacement for
    // Model::page_dimension_pts() at every layout site so trimmed pages are
    // actually laid out smaller, not just rendered smaller and stretched
    // back up.
    Model::PageDimension pageDimensionsPts(int pageno) const noexcept;
    // The box a page is trimmed to; empty if it is shown whole, also while its
    // box is not known yet.
    Model::ContentBBox trimBox(int pageno) const noexcept;
    // The trim box as fractions of the page as it is shown (rotated and
    // flipped), for GraphicsImageItem::setCrop(). Null if shown whole.
    QRectF pageCropFraction(int pageno) const noexcept;
    // How far the shown part is from the top left corner of the whole page, in
    // logical pixels at the current zoom.
    QPointF pageCropOffset(int pageno) const noexcept;
    std::vector<Annotation *> annotationsInArea(int pageno,
                                                QRectF area) noexcept;
    Annotation *annotationAtPoint(int pageno, QPointF point) noexcept;
    SelectedAnnotations getSelectedAnnotations() noexcept;
    void stopPendingRenders() noexcept;
    // Frees the page pictures and the caches of a hidden view. The page items
    // stay, with their size, so that positions and selections still work.
    // Drawing the pages again (renderPages()) ends it.
    void sleep() noexcept;
    void endSleep() noexcept;
    void shrinkHiddenStore() noexcept;
    void updateCheckerboard() noexcept;
    int pageAtAxisCoord(double coord) const noexcept;
    void updatePageLabels(int pageno, qreal xPos, qreal yPos, qreal pageW,
                          qreal pageH) noexcept;
    void visual_line_move(Direction direction) noexcept;
    void snapVisualLine(bool centerView = true) noexcept;

    // Caret mode internals. A "caret index" i is the gap before
    // m_caret_chars[i] (i in [0, m_caret_chars.size()]); the synthetic '\n'
    // entries textCharsForPage() inserts at each line break are
    // skipped over automatically by the move helpers so every stop is a
    // real, visually distinct position.
    void ensureCaretCharsLoaded() noexcept;
    bool caretIsValidStop(int index) const noexcept;
    void caretLineRange(int index, int &lineStart, int &lineEnd) const noexcept;
    double caretCharCenterX(int charIndex) const noexcept;
    // Scene-space rect (thin sliver) for the caret at m_caret_index: left
    // edge of m_caret_chars[index] if that's a real character, otherwise the
    // right edge of the previous one (end-of-line / end-of-text). Empty if
    // it can't be resolved (no page item, empty page, etc).
    QRectF caretSceneRect(const std::vector<Model::CachedTextChar> &chars,
                          int pageno, int index) const noexcept;
    // The rect the caret is drawn in: caretSceneRect() for a beam, the
    // character's box for a block
    QRectF caretDrawRect(const std::vector<Model::CachedTextChar> &chars,
                         int pageno, int index) const noexcept;
    // Page-point rect -> scene rect on the page's item.
    QRectF pagePointsToScene(int pageno,
                             const QRectF &pagePts) const noexcept;
    // Scene point inside the character at (or after, skipping line breaks)
    // `index`: a stable point for the selection engine, which picks the
    // closest character (unlike a caret edge, which sits between two).
    bool caretSelectionPoint(const std::vector<Model::CachedTextChar> &chars,
                             int pageno, int index,
                             QPointF &out) const noexcept;
    int caretIndexNear(const std::vector<Model::CachedTextChar> &chars,
                       int pageno, QPointF scenePos) const noexcept;
    // Makes `pageno` the caret page and loads its characters; scrolls to it
    // only when it is not already laid out (or in single-page layout).
    void caretEnterPage(int pageno) noexcept;
    // Brings back the caret's page if it was left (a jump from search,
    // outline, goto...). Returns false if it is not drawn yet; `retry` is then
    // called once it is, unless another page is gone to first.
    bool caretReturnToPage(std::function<void()> retry) noexcept;
    // Nearest page in that direction that has text; false if there is none.
    bool caretEnterAdjacentTextPage(bool next) noexcept;
    void caretPlaceInitial() noexcept;
    // The page that caretPlaceInitial() puts the caret on
    int caretInitialPage() const noexcept;
    // The nearest page with text, from `first` on in the direction `step`; -1
    // if there is none, or if finding out takes long. In that case it is looked
    // for in the background, and the caret motion going on is run again after
    // that (see caretWaitForPage()).
    int caretTextPageFrom(int first, int step) noexcept;
    void caretWaitForPage(std::function<void()> motion) noexcept;
    void handleTextPageFound(int first, int step, int page,
                             quint64 generation) noexcept;
    void handleTextLayerChecked(bool found) noexcept;
    // Shows a message in the message bar of the window
    void showNotice(const QString &message, float duration,
                    MessageLog::Level level = MessageLog::Level::Info) noexcept;
    void showNoTextForCaret() noexcept;
    void showNoTextForSearch() noexcept;
    void caretWordNext() noexcept;
    void caretWordPrev() noexcept;
    void caretWordEnd() noexcept;
    // Moves the caret to a search hit (called when a hit is jumped to).
    void caretFollowSearchHit(int pageno, const fz_quad &quad) noexcept;
    // Sets or drops the selection anchor for a motion; returns whether the
    // motion extends the selection (asked for, or visual mode is on).
    bool caretBeginMotion(bool extend) noexcept;
    void caretVerticalMotion(bool up, bool extend) noexcept;
    void caretToDocEdge(bool end) noexcept;
    // Runs `motion`, extending the selection from the anchor or collapsing it.
    void caretRunMotion(const std::function<void()> &motion,
                        bool extend) noexcept;
    // Pure index-stepping, shared by the plain move and select-extend
    // commands: crosses a page boundary (updating m_caret_pageno/
    // m_caret_chars) but does not touch the selection anchor or render
    // anything — callers do that afterwards.
    void caretStepLeft() noexcept;
    void caretStepRight() noexcept;
    void caretMoveVertical(bool up) noexcept;
    void renderCaret() noexcept;
    void hideCaret() noexcept;
    void updateCaretSelection() noexcept;

#ifdef WITH_SYNCTEX
    void initSynctex() noexcept;
#endif

    // Declaration order matters: m_local_config is copied from m_global, and
    // m_config is bound to *m_local_config. Held through a pointer because
    // Config.hpp includes this header (for LayoutMode/FitMode).
    const Config &m_global;
    std::unique_ptr<Config> m_local_config;
    Config &m_config;
    QSet<QString> m_pending_config_sections;
    void applyLocalConfigChanges() noexcept;
    // Applies the [filetype.<type>] overrides of the opened document.
    void applyFiletypeOverrides(const Model::FileProbe &file) noexcept;
    void openProbed(const Model::FileProbe &file) noexcept;
    void applyReflowStyle(bool atOpen) noexcept;
    QString m_reflow_style_key;
    std::string m_override_type;
    Id m_id               = 0;
    Model *m_model        = nullptr;
    GraphicsView *m_gview = nullptr;
    std::function<void(QRectF)> m_region_select_cb;
    std::function<void()> m_region_cancelled_cb;
    QString m_region_prompt;
    GraphicsView::Mode m_region_previous_mode = GraphicsView::Mode::None;
    bool dropRegionSelect() noexcept;
    void changeMode(GraphicsView::Mode mode) noexcept;
    void showModeHint(GraphicsView::Mode mode) noexcept;
    GraphicsScene *m_gscene      = nullptr;
    Minimap *m_minimap           = nullptr;
    QTimer *m_minimap_timer      = nullptr;
    int m_minimap_page           = -1;
    QSize m_minimap_viewport;
    // While the minimap is dragged no page is rendered; one render follows
    // when the button is released.
    bool m_minimap_dragging = false;
    // The whole page, rendered small, for when the page item only holds the
    // part near the view; `m_minimap_whole_key` says what it was rendered for.
    // It is drawn in the background: m_minimap_cancel is set meanwhile.
    QImage m_minimap_whole;
    QString m_minimap_whole_key;
    std::shared_ptr<RenderCancel> m_minimap_cancel;
    void requestMinimapPicture(int pageno, double dpi) noexcept;
    void cancelMinimapPicture() noexcept;
    FitMode m_fit_mode           = FitMode::COUNT;
    // What the scripts were last told of, see reportViewState()
    struct ViewState
    {
        float rotation    = 0.0f;
        LayoutMode layout = LayoutMode::VERTICAL;
        FitMode fit       = FitMode::COUNT;
    };
    ViewState m_reported_state;
    bool m_applying_initial_state = false;
    // Fires OnRotationChanged, OnLayoutChanged and OnFitChanged for what is
    // different since the last call. What a file opens with is not a change.
    void reportViewState() noexcept;
    int m_pageno                 = -1;
    int m_spacing                = 10;
    // Pages per row in the grid layout (layout.grid_columns), at least 1.
    int m_grid_columns           = 3;
    double m_current_zoom        = MIN_ZOOM_FACTOR;
    bool m_auto_resize           = false;
    bool m_trim_margins          = false;
    // Trimmed margins. The boxes are worked out in the background, one page at
    // a time, the page nearest the current one first. The layout only goes by
    // m_trim_boxes; new boxes wait in m_new_trim_boxes until
    // applyTrimBoxes() lays the pages out again, a few times a second.
    QHash<int, Model::ContentBBox> m_trim_boxes;
    QHash<int, Model::ContentBBox> m_new_trim_boxes;
    std::set<int> m_trim_todo;
    int m_trim_generation = -1; // Model::contentBBoxGeneration()
    std::shared_ptr<RenderCancel> m_trim_cancel; // set while one is running
    QTimer *m_trim_timer = nullptr;
    void startNextTrimBox() noexcept;
    void cancelTrimBoxes() noexcept;
    void applyTrimBoxes() noexcept;
    // Pages turned out to have another size than the layout has for them, see
    // Model::pageSizesChanged(). Laid out again when the timer runs out.
    bool m_page_sizes_changed  = false;
    QTimer *m_page_sizes_timer = nullptr;
    void handlePageSizesChanged() noexcept;
    void applyPageSizes() noexcept;
    // Lays the pages out again after their sizes or shown parts changed (not
    // the zoom).
    // What is in the middle of the view stays there.
    void relayoutKeepingView() noexcept;
    // Where a selection between two scene positions starts and ends on page
    // `p`, in the coordinates of the page's item. Nothing if that is on an
    // earlier or a later page: then it is the start or end of this page.
    std::pair<std::optional<QPointF>, std::optional<QPointF>>
    selectionEnds(int p, QPointF start, QPointF end, int startPage,
                  int endPage) const noexcept;
    // The lines selected between two scene positions on page `p`, which is one
    // of these pages, in the coordinates of the page's item
    std::vector<QPolygonF> selectionQuads(int p, QPointF start, QPointF end,
                                          int startPage,
                                          int endPage) const noexcept;
    // Document text was copied: fires OnTextYank. `rects` are the places it
    // came from, by page in page points; only called if a script listens.
    using PageRects = std::vector<std::pair<int, QRectF>>;
    void reportYank(const QString &text, const char *source,
                    const std::function<PageRects()> &rects) noexcept;
    void reportSelectionYank(const QString &text) noexcept;
    // selection.copy_on_select copies all the time while the mouse selects,
    // which is reported once at the end
    bool m_yank_pending = false;
    void updateSelectionPath(QPointF start, QPointF end, int startPage,
                             int endPage) noexcept;
    int m_pending_page           = -1;
    OpenOptions m_open_options; // of the file being opened
    void applyInitialZoom() noexcept;
    bool m_awaiting_first_render = false;
    std::vector<std::function<void()>> m_after_page_count;
    // Zooming moves the scrollbars several times until the view is in place.
    // Their handlers wait for finishZoomScroll().
    bool m_zoom_settling = false;

    // Hover preview of internal links (see Config::Links::hover_preview).
    struct HoverRequest
    {
        int page = -1;
        float x  = 0.0f;
        float y  = 0.0f;
        QPoint globalPos;
        quint64 generation = 0;
    };
    LinkHoverPreview *m_hover_preview = nullptr;
    QTimer *m_hover_timer             = nullptr;
    QFutureWatcher<QImage> m_hover_watcher;
    HoverRequest m_hover_pending;  // waiting for the delay / a free worker
    HoverRequest m_hover_inflight; // being rendered
    bool m_has_hover_pending   = false;
    quint64 m_hover_generation = 0;
    void showLinkHoverPreview(const BrowseLinkItem *link,
                              const QPoint &globalPos) noexcept;
    void hideLinkHoverPreview() noexcept;
    void startHoverRender() noexcept;
    void ensureHoverSetup() noexcept;

    bool m_auto_reload                        = false;
    ScrollBar *m_hscroll                      = nullptr;
    ScrollBar *m_vscroll                      = nullptr;
    JumpMarker *m_jump_marker                 = nullptr;
    QTimer *m_scroll_page_update_timer        = nullptr;
    // Frees the pages scrolled past. Unlike the timer above, more scrolling
    // does not put it off.
    QTimer *m_scroll_drop_timer               = nullptr;
    QTimer *m_resize_timer                    = nullptr;
    QTimer *m_spinner_timer                   = nullptr;
    QTimer *m_sleep_timer                     = nullptr;
    QTimer *m_store_timer                     = nullptr;
    bool m_asleep                             = false;
    bool m_dpr_outdated                       = false; // drawn at another DPR
    // Reading position (as a fraction of the page count) saved just before
    // Model::relayoutForViewport() is kicked off, consumed by
    // handleDocumentRelayouted() to restore roughly the same place under
    // the new pagination. See applyReflow().
    double m_relayout_saved_fraction          = 0.0;
    // Current font size (layout_em, points) for reflowable documents; only
    // meaningful once ReflowFontSizeIncrease()/Decrease() has been called
    // at least once. Reset to the default on every new document open.
    float m_reflow_em                         = kReflowFontSizeDefault;
    PageLocation m_pending_jump               = {-1, 0, 0};
    bool m_pending_jump_marker                = true;
    int m_search_index                        = -1;
    SearchScope m_search_scope                = SearchScope::All;
    int m_cached_hit_index                    = -2;
    GraphicsImageItem *m_cached_hit_page_item = nullptr;
    int m_selection_start_page                = -1;
    int m_selection_end_page                  = -1;
    int m_last_selection_page                 = -1;
    QGraphicsPathItem *m_selection_path_item  = nullptr;
    QTimer *m_hq_render_timer                 = nullptr;
    int m_loc_history_index                   = -1;
    bool m_is_modified                        = false;
    LayoutMode m_layout_mode                  = LayoutMode::VERTICAL;
    WaitingSpinnerWidget *m_spinner           = nullptr;
    bool m_visible_pages_dirty                = true;
    bool m_page_layout_stale                  = false;
    bool m_deferred_fit                       = false;
    bool m_scroll_to_hit_pending              = false;
    QFileSystemWatcher *m_file_watcher        = nullptr;
    bool m_reload_pending                     = false;
    quint64 m_reload_generation               = 0;
    // The file was gone when it was to be reloaded. The watcher cannot tell: it
    // still lists a deleted file for as long as the document has it open.
    bool m_file_gone                          = false;
    // Saved into a new file (behavior.save_mode, Save As); saves go there from now on
    bool m_save_redirected = false;
    qint64 m_last_reload_observed_size        = -1;
    // The reload going on was started by a change of the file, not asked for
    bool m_reload_automatic = false;
    // The file is being read again in the background (Model::reloadAsync())
    bool m_reload_running = false;
    bool m_reload_own     = false; // because of our own save, see isOwnSave()
    bool m_reload_again   = false; // the file changed meanwhile
    // The file as our last save left it (size -1: not saved), to tell that
    // save from a change made by another program
    qint64 m_own_save_size = -1;
    QDateTime m_own_save_time;
    bool m_own_save_reloaded = false;
    DocumentContainer *m_container            = nullptr;
    // max cross-axis page size, cached by cachePageStride()
    double m_max_page_cross_extent            = 0.0;
    // thumbnail label height, cached by cachePageStride() to avoid recreating
    // QFont/QFontMetricsF on every zoom change
    double m_thumbnail_label_height           = 0.0;
    // Portal
    DocumentView *m_source_view               = nullptr;
    DocumentView *m_portal_view               = nullptr;
    bool m_no_history                         = false;
    // Narrow to region / pages. m_narrow_page is the first page; for a
    // region-narrow (single page) m_narrow_page_end == m_narrow_page and
    // m_narrow_local_normalized holds the local rect fractions. For a
    // pages-narrow, m_narrow_page_end > m_narrow_page and
    // m_narrow_local_normalized is (0,0,1,1) — full page on every page in
    // the range.
    bool m_is_narrow                          = false;
    int m_narrow_page                         = -1;
    int m_narrow_page_end                     = -1;
    QRectF m_narrow_local_normalized;
    QRectF
        m_layout_scene_rect; // full scene rect, unaffected by narrow override
    // Visual Line Mode
    QGraphicsPathItem *m_visual_line_item = nullptr;
    int m_visual_line_index               = -1;
    bool m_visual_line_mode               = false;
    // Caret Mode
    bool m_caret_mode                     = false;
    // Caret mode starts once the document is found to have text
    bool m_caret_waiting                  = false;
    // The answer of the last Model::findTextPage()
    struct TextPageAnswer
    {
        int first          = 0;
        int step           = 0; // 0 for none
        int page           = -1;
        quint64 generation = 0;
    };
    TextPageAnswer m_caret_text_page;
    // Set by caretTextPageFrom() when the motion going on has to wait, and the
    // motion to run once the page is known
    bool m_caret_page_wanted = false;
    std::function<void()> m_caret_waiting_motion;
    bool m_caret_visual                   = false;
    bool m_caret_visual_line              = false;
    uint32_t m_caret_find_rune            = 0;
    bool m_caret_find_forward             = true;
    // The caret's page is not laid out or not drawn yet;
    // redo it when that page has rendered.
    bool m_caret_render_pending           = false;
    // Waiting for the caret's page to be drawn, see caretReturnToPage()
    std::function<void()> m_caret_page_drawn;
    int m_caret_pageno                    = -1;
    int m_caret_index                     = -1;
    // Sticky horizontal column (page-point space) used by Up/Down, like a
    // text editor: unset (-1) until the first vertical move, then held
    // across moves until a horizontal move/click resets it.
    double m_caret_pref_x                 = -1.0;
    // Set only while extending a selection (Shift+caret move); -1 otherwise.
    int m_caret_anchor_index              = -1;
    int m_caret_anchor_pageno             = -1;
    Model::PageChars m_caret_chars;
    QGraphicsPathItem *m_caret_item  = nullptr;
    QTimer *m_caret_blink_timer      = nullptr;
    QGraphicsEllipseItem *m_caret_locate_item = nullptr;
    QVariantAnimation *m_caret_locate_anim    = nullptr;
    bool m_thumbnail_mode            = false;
    // Zoom of the pixels currently shown for an image (it is rendered at the
    // zoom, then only scaled by the item until the next render).
    double m_image_rendered_zoom     = 1.0;
    int m_thumbnail_highlighted_page = -1;
#ifdef WITH_SYNCTEX
    synctex_scanner_p m_synctex_scanner = nullptr;
    quint64 m_synctex_generation        = 0;
#endif

#ifdef WITH_LUA
    std::unordered_map<DispatchType, std::vector<ViewEventCallback>>
        m_lua_event_dispatcher;
    void dispatchLuaEvent(DispatchType type, void *arg = nullptr) noexcept;
    bool removeLuaEventCallback(DispatchType type, int callbackRef) noexcept;
    std::unordered_map<ContextMenuType, std::vector<MenuCallback>>
        m_lua_context_menu_dispatcher;
    void applyLuaContextMenu(ContextMenuType type, QMenu *menu) noexcept;
#endif

    QHash<int, GraphicsImageItem *> m_page_items_hash;
    QHash<int, std::vector<BrowseLinkItem *>> m_page_links_hash;
    QHash<int, std::vector<Annotation *>> m_page_annotations_hash;

    struct AnnotDrag
    {
        QPointer<Annotation> annot;
        int pageno = -1;
        Annotation::Handle handle{Annotation::Handle::None};
        QPointF startPos; // in the item's coordinates
        QRectF startRect;
        QRectF rect;
        qreal startAngle = 0; // degrees, clockwise
        qreal angle      = 0;
    };
    // Where a rectangle of the page, turned by `angle`, is (page space).
    [[nodiscard]] Model::AnnotGeometry frameOf(int pageno, const QRectF &rect,
                                               qreal angle) const noexcept;
    AnnotDrag m_annot_drag;
    // Selected again once its page is drawn anew after a move.
    int m_reselect_pageno = -1;
    int m_reselect_objnum = -1;
    QSet<int> m_pending_renders;
    QQueue<int> m_visible_render_queue;
    QQueue<int> m_render_queue;
    // Renders currently running on the model's pool, with their cancel token.
    QHash<int, std::shared_ptr<RenderCancel>> m_inflight_renders;
    // Backdrops still to be drawn, and the one being drawn. m_backdrop_cancel
    // is set until that one has returned, even if it was cancelled.
    QSet<int> m_backdrop_queue;
    int m_backdrop_pageno = -1;
    QString m_backdrop_key;
    std::shared_ptr<RenderCancel> m_backdrop_cancel;
    // How often a page's content has changed (e.g. its annotations).
    QHash<int, int> m_page_revisions;
    // Pool slots held by running tasks (cancelled ones included, until they
    // actually return).
    int m_render_slots_used = 0;
    // How fast the view is being scrolled (px per ms, smoothed), to hold back
    // preloading while it is.
    QElapsedTimer m_scroll_clock;
    qint64 m_last_scroll_ms   = -1;
    int m_last_scroll_value   = 0;
    double m_scroll_speed     = 0;
    void noteScrollMotion(int value) noexcept;
    [[nodiscard]] bool isScrollingFast() const noexcept;
    // Drops queued and running renders for pages that are no longer wanted.
    void pruneRendersForScroll() noexcept;
    // LEKTRA_RENDER_TRACE: start of the current burst of render requests (-1
    // when idle) and how many were made in it.
    double m_trace_burst_start = -1;
    int m_trace_requests       = 0;
    void traceRenderResult(int pageno, const char *outcome, double cbStartMs,
                           const Model::PageRenderResult &result) noexcept;
    QSet<int> m_placeholder_pages;

    // Render settings a page's current GraphicsImageItem was rendered with;
    // lets scroll refreshes skip pages whose pixels would come out identical.
    struct PageRenderKey
    {
        double zoom          = 0.0;
        float rotation       = 0.0f;
        float dpr            = 0.0f;
        uint32_t fg          = 0;
        uint32_t bg          = 0;
        bool flip_h          = false;
        bool flip_v          = false;
        bool invert          = false;
        bool high_contrast   = false;
        bool text_weight     = false;
        float text_strength  = 0.0f;
        bool dont_invert_img = false;

        bool operator==(const PageRenderKey &) const = default;
    };
    PageRenderKey currentPageRenderKey() const noexcept;
    bool pageRenderIsCurrent(int pageno,
                             const PageRenderKey &key) const noexcept;
    QHash<int, PageRenderKey> m_page_render_keys;
    // What the SVG on screen was drawn for, and from which file contents. One
    // is drawn at a time; when it is done and something else is wanted by
    // then, that is drawn next.
    PageRenderKey m_svg_key;
    std::weak_ptr<SvgSource> m_svg_shown;
    bool m_svg_rendering = false;
    // The point relayoutKeepingView() held on to last, and the view it left.
    // The view scrolls by whole pixels, so measuring the point again for every
    // one of a series of updates would add up to a drift.
    struct LayoutAnchor
    {
        int pageno = -1;
        QPointF point; // in the coordinates of the page item
        QPoint scroll;
        QSize viewport;
        LayoutMode layout = LayoutMode::VERTICAL;
        PageRenderKey look; // zoom, rotation, ...
    };
    LayoutAnchor m_layout_anchor;
    // Pages that must be rendered again even with unchanged settings: a render
    // was asked for and has not been applied yet (it may have been cancelled),
    // or repositionPages() removed their links and annotations.
    QSet<int> m_needs_render;
    // Adaptive antialiasing (rendering.antialiasing.adaptive): how long the
    // last full-quality render of each page took, the pages currently drawn
    // without antialiasing, and the ones about to be redrawn at full quality.
    QHash<int, double> m_page_render_ms;
    QSet<int> m_fast_aa_pages;
    QSet<int> m_full_aa_pages;
    QTimer *m_aa_refine_timer = nullptr;
    void refineFastAaPages() noexcept;
    QSet<int> m_preload_pages;
    QMap<int, std::vector<Model::SearchHit>> m_search_hits;
    std::vector<HitRef> m_search_hit_flat_refs;
    QHash<int, QGraphicsPathItem *> m_search_items;
    // Bumped by clearSearchHits() and for each search, which gets it as its id
    // (kept in m_search_dispatched_gen); the result
    // handlers drop batches of another search or once it was bumped again, so
    // late partials from a superseded search cannot repopulate m_search_hits
    // and stale "No matches" popups from cancelled searches never fire.
    qint64 m_search_gen            = 0;
    qint64 m_search_dispatched_gen = 0;
    // A search found nothing, and which message to show depends on whether the
    // document has text at all. Reset by clearSearchHits().
    bool m_search_waiting = false;
    // The search whose hits are shown, to repeat it once the file changed.
    // No term: there is none.
    QString m_search_term;
    bool m_search_regex   = false;
    int m_search_from     = 0;
    int m_search_to       = -1; // -1: the last page
    int m_search_one_page = -1; // only this page (SearchInPage())
    bool m_search_busy    = false;
    // The search is a repeated one: it does not move the view or say anything
    bool m_search_quiet     = false;
    HitRef m_search_old_hit = {-1, 0}; // the current hit before that
    // A search while typing
    struct TypedSearch
    {
        bool active = false; // still typing: no notices and no Lua events
        // Where the view was
        int pageno  = -1;
        QPoint scroll;
        QPointF topLeft; // in the scene
        PageLocation location{-1, 0, 0};
        double zoom       = 0.0;
        LayoutMode layout = LayoutMode::VERTICAL;
        SearchScope scope = SearchScope::All;
        // The search before it, as in m_search_*
        QString old_term;
        bool old_regex   = false;
        int old_from     = 0;
        int old_to       = -1;
        int old_one_page = -1;
        HitRef old_hit   = {-1, 0};
    };
    TypedSearch m_typed_search;
    // The hits are looked for from the start of m_typed_search. Stays on after
    // Enter, for results that are still to come.
    bool m_search_from_typed = false;
    QPointF m_selection_start, m_selection_end;
    QPointF m_last_selection_start, m_last_selection_end;
    std::vector<PageLocation> m_loc_history;
    QFutureWatcher<void> m_open_future_watcher;
    // The first part of an open: finding out what kind of file it is
    QFutureWatcher<Model::FileProbe> m_probe_watcher;
    bool m_probing = false;
    std::vector<LinkHint *> m_kb_link_hints;
    std::vector<double> m_page_offsets;
    std::set<int> m_visible_pages_cache;
    PageLocation m_old_jump_marker_loc = {-1, 0, 0};
    std::vector<Model::VisualLineInfo> m_visual_lines;
};

#ifdef WITH_LUA
// The payload of OnTextYank.
struct TextYankEvent
{
    DocumentView *view = nullptr;
    QString text;
    const char *source = "";
    std::vector<std::pair<int, QRectF>> rects; // page and page points
};

// The payload of OnLinkClicked.
struct LinkClickedEvent
{
    DocumentView *view = nullptr;
    Model::LinkInfo info;
};
#endif

