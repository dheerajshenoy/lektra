#pragma once

#include "AttachmentPicker.hpp"
#include "BookmarkManager.hpp"
#include "BookmarkPicker.hpp"
#include "ColorEyedrop.hpp"
#include "CommandManager.hpp"
#include "CommandPicker.hpp"
#include "CommentSearchPicker.hpp"
#include "Config.hpp"
#include "DocumentView.hpp"
#include "FilePicker.hpp"
#include "GrepPicker.hpp"
#include "HighlightSearchPicker.hpp"
#include "LaserTrail.hpp"
#include "MarkManager.hpp"
#include "KeyCount.hpp"
#include "MessageBar.hpp"
#include "MessageLog.hpp"
#include "MessagesWidget.hpp"
#include "NoticeBar.hpp"
#include "OpenRequest.hpp"
#include "OutlinePicker.hpp"
#include "PageExport.hpp"
#include "PrintJob.hpp"
#include "RecentFilesPicker.hpp"
#include "RecentFilesStore.hpp"
#include "SearchBar.hpp"
#include "Statusbar.hpp"
#include "TabBar.hpp"
#include "TabWidget.hpp"
#include "TabsPicker.hpp"
#include "argparse.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileSystemWatcher>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenuBar>
#include <QShortcut>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>
#include <functional>

#ifdef WITH_LUA
    #include "DispatchType.hpp"
    #include "LuaCallback.hpp"
    #include "LuaCompat.hpp"
#endif

#ifdef WITH_LLM_SUPPORT
    #include "LLMView.hpp"
#endif

class QNetworkAccessManager;
class Lektra : public QMainWindow
{
    Q_OBJECT

public:
    using CallbackFn = std::function<void(void *)>;

    Lektra() noexcept;
    Lektra(const QString &sessionName,
           const QJsonArray &sessionArray) noexcept; // load from session
    ~Lektra() noexcept override;

    // Lua option bridge: the config an option table writes to (global for
    // view id -1, else that view's local copy; nullptr if the view is gone),
    // and view:opt().
    Config *luaOptConfig(int viewId) noexcept;
    DocumentView *get_view_by_id(const DocumentView::Id) const noexcept;
#ifdef WITH_LUA
    void pushViewOptTable(lua_State *L, DocumentView *view) noexcept;
    // Sets the options of a view (all of them, or the sections `section`) back
    // to what a new view would start with, like Vim's ":setlocal opt<". False
    // if `section` is not a section a view has.
    bool resetViewOptions(DocumentView *view, const QString &section) noexcept;
#endif

    // Gives a tab a title of its own, kept until it is cleared (empty title).
    void renameTab(int index, const QString &title) noexcept;
    // Asks what to do with the unsaved changes of views that are about to be
    // closed. False if they must stay open: the user cancelled, or a save
    // failed. Call it before closing or replacing a view.
    // `closesViews`: false when the views stay and only their file is
    // replaced, so their portals stay too.
    [[nodiscard]] bool confirmClose(const QList<DocumentView *> &views,
                                    bool closesViews = true) noexcept;
    // The same for every view of these tabs.
    [[nodiscard]] bool confirmCloseTabs(const QList<int> &indices) noexcept;
    // Records the files of a tab, and their pages, before it is closed.
    void rememberTabPages(int index) noexcept;
    // Refreshes a tab's split count after its splits changed.
    void syncTabSplits(DocumentContainer *container) noexcept;
    // Marks the tab if any of its splits has unsaved changes.
    void syncTabModified(DocumentContainer *container) noexcept;

    DocumentView *currentDocument() const noexcept
    {
        return m_doc;
    }

    // Marks of a view, as the mark_set and mark_goto commands do for the
    // current one: a-z belong to the view, A-Z are global (a jump to one can
    // change the current view). False if the key is empty / the mark is
    // unknown.
    bool setMarkFor(DocumentView *view, const QString &key) noexcept;
    bool gotoMarkIn(DocumentView *view, const QString &key) noexcept;

    Statusbar *statusbar() const noexcept
    {
        return m_statusbar;
    }

    CommandManager *commandManager() noexcept
    {
        return m_command_manager.get();
    }

    // Public so DocumentView can dispatch to global lektra.event
    // listeners (e.g. OnFileOpen) for a view that isn't necessarily
    // m_doc — mirrors the DocumentView::dispatchLuaEvent per-view path.
    void dispatchLuaEvent(DispatchType type, void *arg = nullptr) noexcept;
    [[nodiscard]] bool hasEventListener(DispatchType type) const noexcept
    {
        const auto it = m_lua_event_dispatcher.find(type);
        return it != m_lua_event_dispatcher.end() && !it->second.empty();
    }

    // Shows a message in the message bar and adds it to the messages tab.
    void showMessage(const QString &message, float duration = 2.0f,
                     MessageLog::Level level
                     = MessageLog::Level::Info) noexcept
    {
        MessageLog::instance().add(level, message);
        // init.lua runs before the message bar exists; show its messages
        // once the bar is created.
        if (m_message_bar)
            m_message_bar->showMessage(message, duration, level);
        else
            m_pending_messages.append({message, duration, level});
    }

    // As everywhere in Lektra (and in Vim), a vertical split (VSplit) puts the
    // views side by side, with a vertical divider between them, and a
    // horizontal one (HSplit) one above the other. The orientation of a
    // QSplitter is the other way around: Qt::Horizontal is side by side.
    DocumentView *VSplit(DocumentView::Id id = -1) noexcept;
    DocumentView *HSplit(DocumentView::Id id = -1) noexcept;
    void applyWindowBackground() noexcept;
    // Shows messages as `message_bar` in the config says.
    void applyMessageBarStyle() noexcept;
    void applyMessageLogSize() noexcept
    {
        MessageLog::instance().setLimit(m_config.behavior.message_log_size);
    }
    // For when tabs.sleep_after has changed.
    void applyTabSleep() noexcept;
    // Places the statusbar's modules again after [statusbar].layout changed.
    void applyStatusbarLayout() noexcept;
    void OpenConfigFile() noexcept;
    void Create_or_focus_portal() noexcept;
    void Close_split() noexcept;
    void Close_other_splits() noexcept;
    void ToggleSplitMaximize() noexcept;
    void Focus_split_up() noexcept;
    void Focus_split_down() noexcept;
    void Focus_split_left() noexcept;
    void Focus_split_right() noexcept;
    void Read_args_parser(const argparse::ArgumentParser &argparser) noexcept;
    void Search(const QStringList &args = {}) noexcept;
    void SearchRegex(const QStringList &args = {}) noexcept;
    void SearchDirectional(const QStringList &args,
                           DocumentView::SearchScope scope) noexcept;
    void SearchInPage(const QStringList &args = {}) noexcept;
    void Show_highlight_search() noexcept;
    void Show_annot_comment_search() noexcept;
    void Grep(const QStringList &args = {}) noexcept;
    void Show_command_picker() noexcept;
    void Show_bookmark_picker() noexcept;
    void Show_attachment_picker() noexcept;
    void ToggleCommentMarkers() noexcept;
    void ToggleMinimap() noexcept;
    void ToggleNoneMode() noexcept;
    void ToggleVisualLineMode() noexcept;
    void TogglePresentationMode() noexcept;
    void startPresentationCursorHide() noexcept;
    void stopPresentationCursorHide() noexcept;
    void ToggleThumbnailPanel() noexcept;
    void ToggleTrimMargins() noexcept;
    void ToggleCaretMode() noexcept;
    void ToggleColorEyedrop() noexcept;
    void CaretLeft() noexcept;
    void CaretRight() noexcept;
    void CaretUp() noexcept;
    void CaretDown() noexcept;
    void CaretLineStart() noexcept;
    void CaretLineEnd() noexcept;
    void CaretSelectLeft() noexcept;
    void CaretSelectRight() noexcept;
    void CaretSelectUp() noexcept;
    void CaretSelectDown() noexcept;
    void CaretWordNext() noexcept;
    void CaretWordPrev() noexcept;
    void CaretDocStart() noexcept;
    void CaretDocEnd() noexcept;
    void CaretSelectWordNext() noexcept;
    void CaretSelectWordPrev() noexcept;
    void CaretSelectDocStart() noexcept;
    void CaretSelectDocEnd() noexcept;
    void CaretHighlight() noexcept;
    void CaretWordEnd() noexcept;
    void CaretVisual() noexcept;
    void CaretVisualLine() noexcept;
    void CaretLocate() noexcept;
    void CaretFindChar() noexcept;
    void CaretFindCharBack() noexcept;
    void CaretFindRepeat() noexcept;
    void CaretFindRepeatReverse() noexcept;
#ifdef WITH_LLM_SUPPORT
    void ToggleLLMView() noexcept;
#endif
    void ToggleAutoResize() noexcept;
    void ToggleFocusMode() noexcept;
    void ToggleMenubar() noexcept;
    void ToggleTabBar() noexcept;
    void ToggleStatusbar() noexcept;
    void ToggleFullscreen() noexcept;
    void ToggleTextSelection() noexcept;
    void ToggleTextHighlight() noexcept;
    void ToggleTextUnderline() noexcept;
    void ToggleTextSquiggly() noexcept;
    void ToggleTextStrikeOut() noexcept;
    void ToggleRegionSelect() noexcept;
    void NarrowToRegion() noexcept;
    void ZoomToSelection() noexcept;
    void NarrowToPages(int startPage1, int endPage1) noexcept;
    void NarrowToSection(const QStringList &args) noexcept;
    void WidenRegion() noexcept;
    void ToggleAnnotRect() noexcept;
    void ToggleAnnotRedact() noexcept;
    void ApplyRedactions() noexcept;
    void ToggleAnnotEllipse() noexcept;
    void ToggleAnnotPolygon() noexcept;
    void ToggleAnnotNote() noexcept;
    void AddImageAnnotation(const QStringList &args) noexcept;
    void ToggleAnnotSelect() noexcept;
    void ToggleAnnotPopup() noexcept;
    void FileProperties() noexcept;
    void SaveFile(const QString &filename = {}) noexcept;
    void SaveAsFile(const QString &filename = {}) noexcept;
    void CloseFile(const QString &filename = {}) noexcept;
    // Closes the document (asking about unsaved changes) but keeps its view.
    void CloseFile(DocumentView::Id doc_id) noexcept;
    void Fit_width() noexcept;
    void Fit_height() noexcept;
    void Fit_page() noexcept;
    void Fit_width_smart() noexcept;
    void Fit_height_smart() noexcept;
    void ShowOutline() noexcept;
    void GenerateOutline() noexcept;
    // For the current document; `outline` is null if no headings were found
    void showGeneratedOutline(fz_outline *outline, float ratio) noexcept;
    OutlinePicker *outlinePicker() noexcept;
    void launchOutlinePicker() noexcept;
    bool requirePdf(const QString &message = {}) noexcept;
    void ExportOutline() noexcept;
    // Print the current document, asking for the printer and the pages.
    void Print() noexcept;
    // Print `view` as `request` says. `done` gets the outcome once it is over
    // (an empty message if it was cancelled); without it a failure is shown
    // in a message box.
    void printDocument(DocumentView *view, const PrintRequest &request,
                       std::function<void(bool, const QString &)> done
                       = nullptr) noexcept;
    void LoadOutline() noexcept;
    void InvertColor() noexcept;
    void ToggleHighContrast() noexcept;
    void ToggleTextWeight() noexcept;
    void TextSelectionMode() noexcept;
    void GoBackHistory() noexcept;
    void GoForwardHistory() noexcept;
    void LastPage() noexcept;
    void NextPage() noexcept;
    void OpenContainingFolder() noexcept;
    void openFolderOf(const QString &file) noexcept;
    void Bibtex() noexcept;
    // Opens a file in the view `on_doc_id` in place of its document (asking
    // about unsaved changes), or in a new tab if there is no such view.
    DocumentView *
    OpenFile(const QString &filename, int on_doc_id = -1,
             const CallbackFn &callback = {},
             const DocumentView::OpenOptions &options = {}) noexcept;
    bool OpenFileDWIM(const QString &filename    = {},
                      const CallbackFn &callback = {}) noexcept;
    bool OpenFileInContainer(DocumentContainer *container,
                             const QString &filename    = {},
                             const CallbackFn &callback = {},
                             DocumentView *targetView   = nullptr) noexcept;
    void OpenFilesInVSplit(const QStringList &files = {},
                         const std::function<void()> &onDone = {}) noexcept;
    void OpenFilesInHSplit(const QStringList &files = {},
                         const std::function<void()> &onDone = {}) noexcept;

    void OpenFiles(const QStringList &filenames = {}) noexcept;
    void OpenFilesInNewTab(const QStringList &files = {},
                           const std::vector<CallbackFn> &callbacks
                           = {}) noexcept;
    DocumentView *OpenFileInNewTab(const QString &filename    = {},
                                   const CallbackFn &callback = {},
                                   bool noHistory             = false) noexcept;
    // Starts a new window (a process of its own, even in single-instance mode)
    // with a file, at the 1-based page `page` (-1: where it was left).
    bool startNewWindow(const QString &file, int page = -1) noexcept;
    // Starts one new window with the files as tabs. Asks for the files if there
    // are none. False if it was cancelled or a file could not be opened.
    bool OpenFilesInNewWindow(QStringList files = {}) noexcept;
    DocumentView *OpenFileVSplit(const QString &filename    = {},
                                 const CallbackFn &callback = {});
    DocumentView *OpenFileHSplit(const QString &filename    = {},
                                 const CallbackFn &callback = {});
    void PrevPage() noexcept;
    void TurnPages(int turns) noexcept;
    void CaretMoveOrTurnPages(void (Lektra::*move)(), int count,
                              bool forward) noexcept;
    void gotoPageNumber(int pageno) noexcept;
    void FirstPage() noexcept;
    void Selection_copy() noexcept;
    void Selection_cancel() noexcept;
    void VisitLinkKB() noexcept;
    void CopyLinkKB() noexcept;
    // Hint mode that hands the chosen link to `callback` (nullptr when it is
    // cancelled) instead of opening or copying it. False if it didn't start.
    bool PickLinkKB(std::function<void(const Model::LinkInfo *)> callback)
        noexcept;
    // The preview overlay, showing `target` of the document of `view`
    void showPreviewAt(DocumentView *view, PageLocation target) noexcept;
    // `target` in the portal of `view` (created if needed); null if none
    DocumentView *openPortalAt(DocumentView *view,
                               PageLocation target) noexcept;
    void closePortal(DocumentView *view) noexcept;
    void RotateClock() noexcept;
    void RotateAnticlock() noexcept;
    void FlipH() noexcept;
    void FlipV() noexcept;
    void ScrollDown() noexcept;
    void ScrollUp() noexcept;
    void ScrollDown_HalfPage() noexcept;
    void ScrollUp_HalfPage() noexcept;
    void CenterView() noexcept;
    void ScrollLeft() noexcept;
    void ScrollRight() noexcept;
    void NextHit() noexcept;
    void GotoHit(int index) noexcept;
    void PrevHit() noexcept;
    void ZoomReset() noexcept;
    void ZoomIn() noexcept;
    void ZoomOut() noexcept;
    void ReflowFontSizeIncrease() noexcept;
    void ReflowFontSizeDecrease() noexcept;
    void ReflowFontSizeReset() noexcept;
    void Zoom_set(const QStringList &args = {}) noexcept;
    void Goto_page(const QStringList &args = {}) noexcept;
    void GotoLocation(int pageno, float x, float y) noexcept;
    void GotoLocation(const PageLocation &loc) noexcept;
    void LoadSession(QString name = QString()) noexcept;
    void SaveSession() noexcept;
    void SaveAsSession(const QString &name = QString()) noexcept;
    void Tab_goto(int index = -1) noexcept;
    void Tab_last() noexcept;
    void Tab_first() noexcept;
    void Tab_close(int tabno = -1) noexcept;
    void Tab_next() noexcept;
    void Tab_prev() noexcept;
    void TabMoveRight() noexcept;
    void TabMoveLeft() noexcept;
    void ReselectLastTextSelection() noexcept;
    void SetLayoutMode(DocumentView::LayoutMode mode) noexcept;
    // Pages per row of the grid layout: a number, +N / -N to change it, or
    // asked for when there is no argument. Switches to the grid layout.
    void SetGridColumns(const QStringList &args) noexcept;
    void SetMark(const QStringList &args = {}) noexcept;
    void GotoMark(const QStringList &args = {}) noexcept;
    void DeleteMark(const QStringList &args = {}) noexcept;
    void EncryptDocument() noexcept;
    void DecryptDocument() noexcept;
    void Undo() noexcept;
    void Redo() noexcept;
    void ShowAbout() noexcept;
    void ShowDonate() noexcept;
    void TextHighlightCurrentSelection() noexcept;
    void TextCommentCurrentSelection() noexcept;
    void TextUnderlineCurrentSelection() noexcept;
    void TextSquigglyCurrentSelection() noexcept;
    void TextStrikeOutCurrentSelection() noexcept;
    void TabsCloseLeft() noexcept;
    // Of the tab at `index` (default: the current one)
    void TabsCloseRight(int index = -1) noexcept;
    void TabsCloseOthers(int index = -1) noexcept;
    void Reshow_jump_marker() noexcept;
    void Show_recent_files_picker() noexcept;
    void Show_file_picker() noexcept;
    void Show_tabs_picker() noexcept;
    void Copy_page_image() noexcept;
    // export_pages [path] [pages] [dpi] [split]: without arguments asks which
    // pages, the format and where to save them.
    void ExportPages(const QStringList &args) noexcept;
    // Writes a planned export of `view` in the background; `done` gets the
    // outcome, later. With `showProgress` a dialog shows how far it is.
    void exportInBackground(
        DocumentView *view, PageExport plan, bool showProgress,
        std::function<void(const PageExportResult &)> done) noexcept;
    void Reopen_last_closed_file() noexcept;
    void AddBookmark() noexcept;
    // Adds a bookmark and tells the OnBookmarkAdded listeners.
    void addBookmark(const Bookmark &bookmark) noexcept;
    bool saveBookmarkChanges() noexcept;
    void RemoveBookmark() noexcept;
    void ensureBookmarkPicker() noexcept;
    void saveAttachment(const Model::EmbeddedFile &file) noexcept;
    void saveAllAttachments(
        const std::vector<Model::EmbeddedFile> &files) noexcept;
    // Write the current bookmark set to a JSON file. Empty path opens a
    // save-file dialog. Format matches the on-disk bookmarks.json layout so
    // exports can be moved to another machine and dropped into place.
    void BookmarkExport(const QString &file_path = {}) noexcept;
    // Load bookmarks from a JSON file and merge into the current set.
    // Bookmarks whose id already exists locally are skipped so re-importing
    // is idempotent. Empty path opens an open-file dialog.
    void BookmarkImport(const QString &file_path = {}) noexcept;
    void setupKeybinding(const QString &action,
                         const QStringList &keys) noexcept;
    void unsetKeybinding(const QString &action) noexcept;
    void setupMousebinding(const QString &action,
                           const QString &trigger) noexcept;
    void unsetMousebinding(const QString &action) noexcept;
    QStringList getKeybindings(const QString &cmdname) const noexcept;

    void SplitsToWindows() noexcept;
    void SplitsToTabs() noexcept;
    void ToggleLaserPointerCursor() noexcept;
    // Keeps `px` free at the bottom of the window, for a picker shown as a
    // strip there (0: gives the space back)
    Q_INVOKABLE void setBottomInset(int px) noexcept;
    // Gives the keyboard focus to the current document view (a picker that
    // closes has nothing else to hand it back to)
    Q_INVOKABLE void focusDocument() noexcept;
    // Settings shared by every picker
    const Config::Picker &pickerConfig() const noexcept
    {
        return m_config.picker;
    }
    Picker::Keybindings &pickerKeybindings() noexcept
    {
        return m_picker_keybinds;
    }

protected:
    void resizeEvent(QResizeEvent *event) override;
    bool event(QEvent *event) override;
    void closeEvent(QCloseEvent *e) override;
    bool eventFilter(QObject *object, QEvent *event) override;
    bool dismissMessageWithEscape() noexcept;
    // Shows what the user is asked to do now, if anything, in the message bar.
    // To be called when one of the things that wait for the user starts or ends.
    void updatePrompt() noexcept;
    void dropEvent(QDropEvent *event) noexcept override;
    void dragEnterEvent(QDragEnterEvent *event) noexcept override;

private slots:
    void onNewIPCConnection();
    void handleIPCMessage(const QByteArray &data);

private:
    void setLaserPointerCursor(bool state) noexcept;
    enum class LinkHintMode
    {
        None = 0,
        Visit,
        Copy,
        Pick
    };

    bool validTabIndex(int index) const noexcept
    {
        return m_tab_widget && index >= 0 && index < m_tab_widget->count();
    }

    void ToggleSearchBar() noexcept
    {
        m_search_bar->setVisible(!m_search_bar->isVisible());
        if (m_search_bar->isVisible())
            m_search_bar->focusSearchInput();
    }

#ifdef WITH_SYNCTEX
    void synctexForward(const QString &arg) noexcept;
#endif
    void startIPCServer(const QString &name);
    // Opens the files; the commands run once they have loaded
    void openRequested(const OpenRequest &request) noexcept;
    void runRequestedCommands(const OpenRequest &request) noexcept;

    void restoreSplitNode(DocumentContainer *container,
                          DocumentView *targetView, const QJsonObject &node,
                          const CallbackFn &callback) noexcept;
    void focusSplitHelper(DocumentContainer::Direction direction) noexcept;
    DocumentView *splitHelper(DocumentView::Id id,
                              Qt::Orientation orientation) noexcept;
    DocumentView *openFileSplitHelper(const QString &filename    = {},
                                      const CallbackFn &callback = {},
                                      Qt::Orientation orientation
                                      = Qt::Horizontal);

    void setCurrentDocumentView(DocumentView *view) noexcept;
    void updateSearchBar() noexcept;
    void updateWindowTitle() noexcept;

    // Insert a newly opened tab at the position dictated by
    // m_config.tabs.open_position (End / Start / AfterCurrent) and return
    // the actual inserted index. The messages tab uses plain addTab
    // directly and does not go through this helper.
    int insertNewTab(QWidget *page, const QString &title) noexcept;
    // When >= 0, the next insertNewTab() puts its tab at exactly this index
    // (used when a lazy tab is opened in the place of its placeholder).
    int m_tab_insert_index = -1;
    // A tab for `file` that is only opened when it is first shown
    // (tabs.lazy_load).
    void insertLazyTab(const QString &file) noexcept;
    void centerMouseInDocumentView(DocumentView *view) noexcept;
    DocumentView *findOpenView(const QString &path) const noexcept;
    void construct() noexcept;
    void SetDPR() noexcept;
    void initDB() noexcept;
#ifdef WITH_LLM_SUPPORT
    void initLLMView() noexcept;
    #ifdef WITH_LUA
    // For the LLM panel: the instructions and Lua API reference sent to the
    // model, and running a script it wrote in the restricted environment.
    QString llmSystemPrompt() const noexcept;
    LLMScriptResult runLLMScript(const QString &code) noexcept;
    LLMScriptResult runLLMCommand(const QString &name,
                                  const QStringList &args) noexcept;
    // The documentation of the Lua API that matches a query (the lookup_api
    // tool).
    QString llmLookupApi(const QString &query) const noexcept;
    QString llmListCommands(const QString &query) const noexcept;
    #endif
#endif
    void initMenubar() noexcept;
    void initGui() noexcept;
    // Banners for a newer release, what changed after an update, and a rare
    // reminder that Lektra can be supported (Notices.cpp).
    void initNotices(bool firstRun) noexcept;
    void loadAppState() noexcept;
    void saveAppState() noexcept;
    void checkForUpdates(bool manual) noexcept;
    void showWhatsNew() noexcept;
    void initConfig() noexcept;
    void initDefaultKeybinds() noexcept;
    void initDefaultMousebinds() noexcept;
    void warnShortcutConflicts() noexcept;
    void populateRecentFiles() noexcept;
    void populateBookmarks() noexcept;
    void updateUiEnabledState() noexcept;
    void editLastPages() noexcept;
    void openLastVisitedFile() noexcept;
    void initConnections() noexcept;
    void initTabConnections(DocumentView *) noexcept;
    void initCommands() noexcept;
    void trimRecentFilesDatabase() noexcept;
    // Drops recent-files entries whose file no longer exists on disk.
    void cleanRecentFilesDatabase() noexcept;
    void reloadDocument() noexcept;
    void handleScreenChange(QScreen *screen) noexcept;
    // The DPR to render at on `screen`: the configured value, or the one the
    // screen reports when none is configured (or 0).
    [[nodiscard]] float effectiveDpr(QScreen *screen) const noexcept;
    void handleTabDataRequested(int index, TabBar::TabData *outData) noexcept;
    void handleTabFilesRequested(int index, QStringList *outFiles) noexcept;
    void handleTabCloseRequested(int index) noexcept;
    void handleTabDropReceived(const TabBar::TabData &data) noexcept;
    void handleTabDetached(int index, const QPoint &globalPos) noexcept;
    void handleTabDetachedToNewWindow(int index,
                                      const TabBar::TabData &data) noexcept;
    void handleCtrlLinkClickRequested(DocumentView *view,
                                      const BrowseLinkItem *linkItem) noexcept;
    void handleLinkPreviewRequested(DocumentView *view,
                                    const BrowseLinkItem *linkItem) noexcept;
    void handleLinkOpenInNewTab(DocumentView *view,
                                const BrowseLinkItem *linkItem) noexcept;
    void handleLinkOpenVSplit(DocumentView *view,
                              const BrowseLinkItem *linkItem) noexcept;
    void handleLinkOpenHSplit(DocumentView *view,
                              const BrowseLinkItem *linkItem) noexcept;
    // A document link's External URI (click or keyboard hint-follow) — if
    // it's a file:// URI pointing at something Lektra can open locally
    // (Model::getFileType() recognizes it), opens it as a new tab instead
    // of handing it to the OS/browser.
    void handleExternalLinkRequested(const QString &uri) noexcept;

    void gotoPage(int pageno) noexcept;
    void setFocusMode(bool state) noexcept;
    void search(const QString &term = {}, bool use_regex = false) noexcept;
    void searchInPage(const int pageno, const QString &term = {}) noexcept;
    void searchFromHere(const QString &term = {},
                        bool use_regex      = false) noexcept;
    void searchCancel() noexcept;
    QJsonObject tabToJson(int index) const noexcept;
    QJsonArray sessionToJson() const noexcept;
    void writeSessionToFile() noexcept;

#ifndef NDEBUG
    void debug_command() noexcept;
#endif

    void handleFileNameChanged(const QString &name) noexcept;
    void handleCurrentTabChanged(int index) noexcept;
    void updateStatusbar() noexcept;
    QStringList getSessionFiles() noexcept;
    void insertFileToDB(const QString &fname, int pageno) noexcept;
    void clearKBHintsOverlay() noexcept;
    void handleFSFileChanged(const QString &filePath) noexcept;
    void onFileReloadTimer() noexcept;
    void showMessagesTab() noexcept;
    void updatePageNavigationActions() noexcept;
    void updateHistoryNavigationActions() noexcept;
    void updateSelectionModeActions() noexcept;
    void updateTabbarVisibility() noexcept;
    void setSessionName(const QString &name) noexcept;
    void openSessionFromArray(const QJsonArray &sessionArray) noexcept;
    void modeColorChangeRequested(const GraphicsView::Mode mode) noexcept;
    void handleEscapeKeyPressed() noexcept;
    void showTutorialFile() noexcept;
    void setMark(const QString &key, const int pageno,
                 const PageLocation location) noexcept;
    void gotoMark(const QString &key) noexcept;
    void deleteMark(const QString &key) noexcept;
    bool handleLinkHintEvent(QEvent *event) noexcept;
    bool handleCaretFindEvent(QEvent *event) noexcept;
    void handleTabContextMenu(int index, const QPoint &globalPos) noexcept;
    // Reloads all splits of the tab. Asks about unsaved changes first.
    void reloadTab(int index) noexcept;
    // Opens the file of the tab again, in a new tab next to it that looks the
    // same.
    void duplicateTab(int index) noexcept;
    void showMultiTabMenu(const QList<int> &indices,
                          const QPoint &globalPos) noexcept;
    QStringList tabFilePaths(const QList<int> &indices) noexcept;
    QString lazyTabPath(int index) const noexcept;
    // Asks about unsaved changes once for all the tabs, and closes none of
    // them if that is cancelled.
    bool closeTabs(const QList<int> &indices) noexcept;
    // These two do not ask.
    void closeTabsNow(QList<int> indices) noexcept;
    void closeTabNow(int index) noexcept;
    void mergeTabsAsSplits(const QList<int> &indices, bool vertical) noexcept;
    void moveTabsToNewWindow(const QList<int> &indices) noexcept;
    // Deletes a saved session by name. False if it doesn't exist.
    bool deleteSession(const QString &name) noexcept;
    bool sessionExists(const QString &name) const noexcept;
    void saveTabsAsSession(const QList<int> &indices,
                           const QString &name = {}) noexcept;
    QList<int> targetTabs() const noexcept;
    QList<DocumentView *> splitsToMove(const QList<int> &indices) const noexcept;
    // Both return how many splits were moved, or -1 if the user cancelled.
    int splitTabsIntoTabs(const QList<int> &indices) noexcept;
    int splitTabsToWindows(const QList<int> &indices) noexcept;
    void applyCommandLineOverrides(
        const argparse::ArgumentParser &argparser) noexcept;
    DocumentView *create_portal(DocumentView *sourceView,
                                const QString &filePath) noexcept;
    void SelectViews() noexcept;
    void SyncViews() noexcept;
    void StopSyncViews() noexcept;
    bool sync_views(const std::vector<DocumentView::Id> &ids) noexcept;
    QDir m_config_dir, m_session_dir, m_app_data_dir;
    Statusbar *m_statusbar                      = nullptr;
    QMenuBar *m_menuBar                         = nullptr;
    QMenu *m_fitMenu                            = nullptr;
    QMenu *m_recentFilesMenu                    = nullptr;
    QMenu *m_navMenu                            = nullptr;
    QMenu *m_toggleMenu                         = nullptr;
    QMenu *m_viewMenu                           = nullptr;
    QMenu *m_layoutMenu                         = nullptr;
    QAction *m_actionCommandPicker              = nullptr;
    QAction *m_actionBookmarkPicker             = nullptr;
    QAction *m_actionShowTutorialFile           = nullptr;
    QAction *m_actionLayoutSingle               = nullptr;
    QAction *m_actionLayoutLeftToRight          = nullptr;
    QAction *m_actionLayoutTopToBottom          = nullptr;
    QAction *m_actionLayoutBook                 = nullptr;
    QAction *m_actionLayoutGrid                 = nullptr;
    QAction *m_actionEncrypt                    = nullptr;
    QAction *m_actionDecrypt                    = nullptr;
    QMenu *m_modeMenu                           = nullptr;
    QAction *m_actionUndo                       = nullptr;
    QAction *m_actionRedo                       = nullptr;
    QAction *m_actionToggleTabBar               = nullptr;
    QAction *m_actionFullscreen                 = nullptr;
    QAction *m_actionZoomIn                     = nullptr;
    QAction *m_actionInvertColor                = nullptr;
    QAction *m_actionHighContrast               = nullptr;
    QAction *m_actionFileProperties             = nullptr;
    QAction *m_actionAttachments                = nullptr;
    QAction *m_actionOpenContainingFolder       = nullptr;
    QAction *m_actionSaveFile                   = nullptr;
    QAction *m_actionSaveAsFile                 = nullptr;
    QAction *m_actionPrint                      = nullptr;
    QAction *m_actionCloseFile                  = nullptr;
    QAction *m_actionZoomOut                    = nullptr;
    QAction *m_actionFitWidth                   = nullptr;
    QAction *m_actionFitHeight                  = nullptr;
    QAction *m_actionFitWindow                  = nullptr;
    QAction *m_actionAutoresize                 = nullptr;
    QAction *m_actionToggleMenubar              = nullptr;
    QAction *m_actionNoneMode                   = nullptr;
    QAction *m_actionVisualLineMode             = nullptr;
    QAction *m_actionToggleStatusbar            = nullptr;
    QAction *m_actionToggleOutline              = nullptr;
    QAction *m_actionToggleHighlightAnnotSearch = nullptr;
    QAction *m_actionGotoPage                   = nullptr;
    QAction *m_actionFirstPage                  = nullptr;
    QAction *m_actionPrevPage                   = nullptr;
    QAction *m_actionNextPage                   = nullptr;
    QAction *m_actionLastPage                   = nullptr;
    QAction *m_actionPrevLocation               = nullptr;
    QAction *m_actionNextLocation               = nullptr;
    QAction *m_actionAbout                      = nullptr;
    QAction *m_actionDonate                     = nullptr;
    QAction *m_actionTextHighlight              = nullptr;
    QAction *m_actionTextUnderline              = nullptr;
    QAction *m_actionTextSquiggly = nullptr;
    QAction *m_actionTextStrikeOut = nullptr;
    QAction *m_actionAnnotRect                  = nullptr;
    QAction *m_actionAnnotRedact                = nullptr;
    QAction *m_actionAnnotEllipse = nullptr;
    QAction *m_actionAnnotPolygon = nullptr;
    QAction *m_actionAnnotNote = nullptr;
    QAction *m_actionAnnotPopup                 = nullptr;
    QAction *m_actionTextSelect                 = nullptr;
    QAction *m_actionRegionSelect               = nullptr;
    QAction *m_actionAnnotEdit                  = nullptr;
    QAction *m_actionSessionLoad                = nullptr;
    QAction *m_actionSessionSave                = nullptr;
    QAction *m_actionSessionSaveAs              = nullptr;
    QAction *m_actionSetMark                    = nullptr;
    QAction *m_actionGotoMark                   = nullptr;
    QAction *m_actionDeleteMark                 = nullptr;
    Config m_config;
    float m_dpr = 1.0f;
    QMap<QString, float> m_screen_dpr_map; // DPR per screen
    QString m_config_file_path, m_bookmarks_file_path;
    // Overrides the default `<config_dir>/init.lua` path when --config was
    // given a .lua file instead of a .toml file. Empty means "use default".
    QString m_init_file_path;
    // When --config is given, only that file is loaded — the other config
    // type is skipped entirely rather than falling back to its default
    // location.
    bool m_skip_toml_config = false;
    bool m_skip_lua_config  = false;
    QString m_lockedInputBuffer; // Used for link hints and waiting input event
                                 // like for marks etc.
    bool m_link_hint_mode = false;
    bool isDigitBound(int digit) const noexcept;
    KeyCount *m_key_count = nullptr; // the number typed before a key
    // Caret mode f / F: waiting for the character to find
    bool m_caret_find_pending = false;
    // Whether the last press of Escape closed a message
    bool m_escape_dismissed_message = false;
    bool m_caret_find_forward = true;
    bool m_focus_mode     = false;

    // Focus mode: like presentation, save the exact chrome state on enter so
    // exiting restores what the user had — not the config-file baseline
    // (which loses any manual bar toggles the user did before entering).
    struct FocusModeSaved
    {
        bool menubar_visible   = true;
        bool statusbar_visible = true;
        bool tabbar_visible    = true;
    } m_focus_saved;

    // Presentation mode: saves the pre-presentation UI state so exiting
    // restores exactly what the user had. `active` gates the toggle.
    struct PresentationSaved
    {
        bool active            = false;
        bool was_fullscreen    = false;
        bool menubar_visible   = true;
        bool statusbar_visible = true;
        bool tabbar_visible    = true;
        DocumentView::LayoutMode layout_mode
            = DocumentView::LayoutMode::VERTICAL;
        DocumentView::FitMode fit_mode = DocumentView::FitMode::Width;
        bool laser_pointer_enabled     = false;
        bool fullscreen_applied        = false;
        bool fit_pending               = false; // waiting for fullscreen
        bool cursor_hidden             = false;
        QTimer *cursor_timer           = nullptr;
    } m_presentation;
    LaserTrail *m_laser_trail             = nullptr;
    ColorEyedrop *m_color_eyedrop         = nullptr;
    MessagesWidget *m_messages_widget     = nullptr;
    LinkHintMode m_link_hint_current_mode = LinkHintMode::None;
    QMap<QString, Model::LinkInfo> m_link_hint_map;
    std::function<void(const Model::LinkInfo *)> m_link_hint_pick_cb;
    void cancelLinkHintPick() noexcept;
    DocumentView *m_doc     = nullptr;
    TabWidget *m_tab_widget = nullptr;
    QVBoxLayout *m_layout   = nullptr;
    int m_layout_bottom_margin = -1;
    QClipboard *m_clipboard = QGuiApplication::clipboard();
    RecentFilesStore m_recent_files_store;
    QString m_session_name;
    MessageBar *m_message_bar = nullptr;
    struct PendingMessage
    {
        QString message;
        float duration;
        MessageLog::Level level;
    };
    QList<PendingMessage> m_pending_messages;
    // What the export dialog was last set to.
    QString m_export_format   = QStringLiteral("png");
    bool m_export_split       = false;
    NoticeBar *m_notice_bar   = nullptr;
    QJsonObject m_app_state; // see Notices.cpp
    QNetworkAccessManager *m_update_net = nullptr;
    SearchBar *m_search_bar             = nullptr;
    Picker::Keybindings m_picker_keybinds;

    OutlinePicker *m_outline_picker                  = nullptr;
    CommandPicker *m_command_picker                  = nullptr;
    HighlightSearchPicker *m_highlight_search_picker = nullptr;
    CommentSearchPicker *m_comment_search_picker     = nullptr;
    GrepPicker *m_grep_picker                        = nullptr;
    QPointer<DocumentView> m_grep_view;
    PageLocation m_grep_origin = {-1, 0, 0};
    RecentFilesPicker *m_recent_file_picker          = nullptr;
    FilePicker *m_file_picker                        = nullptr;
    BookmarkPicker *m_bookmark_picker                = nullptr;
    TabsPicker *m_tabs_picker                        = nullptr;
    AttachmentPicker *m_attachment_picker            = nullptr;
    QPointer<DocumentView> m_attachment_view; // whose files are listed

    BookmarkManager m_bookmark_manager;

    int m_prev_tab_index = -1; // For remembering last active tab when switching
                               // to system tabs like recent files, outline etc.
    DocumentView *m_preview_view = nullptr; // For link preview (Alt+click)
    QWidget *m_preview_overlay   = nullptr; // Overlay for link preview

    // Used for lifetime management of portal-source
    struct PortalPair
    {
        DocumentView *source = nullptr;
        DocumentView *portal = nullptr;
    };

    bool readSingleInstanceFromConfig() noexcept;

    std::unique_ptr<MarkManager> m_marks_manager;
    std::unique_ptr<CommandManager> m_command_manager;

#ifdef WITH_LUA
    void loadLuaConfig() noexcept;

    void initLua() noexcept;

    void initLuaLektra() noexcept;

    void initLuaOpt() noexcept;

    void initLuaCmd() noexcept;

    void initLuaUI() noexcept;

    void initLuaTabs() noexcept;

    // lektra.sessions, lektra.recent_files, lektra.window
    void initLuaSessions() noexcept;

    // Container (the splits of a tab) userdata type
    void initLuaContainer() noexcept;

    void initLuaEventDispatcher() noexcept;

    void initLuaView() noexcept;

    void initLuaDocumentView() noexcept;

    void initLuaKeymaps() noexcept;

    void initLuaMousemaps() noexcept;

    void initLuaUtils() noexcept;
    void initLuaClipboard() noexcept;
    void initLuaPaths() noexcept;
    void initLuaFs() noexcept;
    void initLuaJson() noexcept;
    void initLuaJob() noexcept;
    void initLuaAsync() noexcept;
    void initLuaStatusbar() noexcept;
    void killLuaStatusbar() noexcept;
    void applyLuaStatusbar() noexcept;
    void killLuaJobs() noexcept;

    void initLuaBookmarks() noexcept;

    void initLuaTimer() noexcept;

    bool removeLuaEventCallback(DispatchType type, int callbackRef) noexcept;
    void clearLuaEventCallbacks(DispatchType type) noexcept;
    void executeLuaCode(const QString &code) noexcept;

    lua_State *m_L = nullptr;

    std::unordered_map<DispatchType, std::vector<LuaCallback<void>>>
        m_lua_event_dispatcher;

    #ifdef WITH_LUA
    void addEventListener(DispatchType type, int handle, bool is_once,
                                 CallbackFn callback) noexcept
    {
        m_lua_event_dispatcher[type].push_back(
            {.ref = handle, .invoker = callback, .is_once = is_once});
    }

    void removeEventListeners(DispatchType type) noexcept
    {
        m_lua_event_dispatcher[type].clear();
    }
    #endif

    #ifdef WITH_LLM_SUPPORT
    LLMView *m_llm_view = nullptr;
    #endif
#endif
};
