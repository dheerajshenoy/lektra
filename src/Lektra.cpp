#include "Lektra.hpp"

#include "DispatchType.hpp"
#include "DocumentContainer.hpp"
#include "DocumentView.hpp"
#include "GraphicsView.hpp"
#include "SearchBar.hpp"
#include "SynctexTarget.hpp"
#include "TabBar.hpp"
#include "toml.hpp"

#include <QDebug>
#include <QFile>
#include <QGuiApplication>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMenu>
#include <QMessageBox>
#include <QObject>
#include <QScreen>
#include <QWindow>
#include <array>
#include <memory>
#include <variant>

Lektra::Lektra() noexcept
{
    setAttribute(Qt::WA_NativeWindow,
                 true); // This is necessary for DPI updates
    setAcceptDrops(true);

    m_config_dir = QDir(
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));

    if (m_config_file_path.isEmpty())
        m_config_file_path = m_config_dir.filePath("config.toml");
}

Lektra::Lektra(const QString &sessionName,
               const QJsonArray &sessionArray) noexcept
{
    m_config_dir = QDir(
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));

    if (m_config_file_path.isEmpty())
        m_config_file_path = m_config_dir.filePath("config.toml");

    setAttribute(Qt::WA_NativeWindow); // This is necessary for DPI updates
    setAcceptDrops(true);
    construct();
    openSessionFromArray(sessionArray);
    setSessionName(sessionName);
    m_statusbar->setSessionName(sessionName);
#ifdef WITH_LUA
    QString loadedName = sessionName;
    dispatchLuaEvent(DispatchType::OnSessionLoaded, &loadedName);
#endif
}

Lektra::~Lektra() noexcept
{
    // Child sockets are closed after this destructor has run, and closing one
    // would hand its unfinished message to this half-destroyed object.
    for (QLocalSocket *socket : findChildren<QLocalSocket *>())
        socket->disconnect(this);

    if (m_command_manager && m_config.command_palette.persist_frequency)
        m_command_manager->saveUsageCounts(
            m_app_data_dir.filePath("command_usage.json"));

    // CommandPicker stores a by-value copy of the commands vector, which holds
    // LuaRefGuard shared_ptrs. It is parented to this QWidget, so Qt would
    // normally destroy it in ~QWidget() — after lua_close(). Delete it
    // explicitly here so its Command copies are destroyed while m_L is alive.
    delete m_command_picker;
    m_command_picker = nullptr;

#ifdef WITH_LUA
    // Jobs that are still running must not call back into Lua once it is
    // closed.
    killLuaJobs();
    killLuaStatusbar();
#endif

    // Commands registered from Lua hold LuaRefGuard shared_ptrs that call
    // luaL_unref in their destructor. Reset before lua_close so the Lua state
    // is still alive when those destructors run.
    m_command_manager.reset();

}

// On-demand construction of `Lektra` (for use with argparse)
void
Lektra::construct() noexcept
{
    initCommands();
    m_key_count = new KeyCount(this); // the keybindings use it
    // initDefaultKeybinds() is now called from initConfig() so that
    // `[keybindings].load_defaults = false` can actually skip defaults.
    // Previously the outer call here plus the one inside initConfig()
    // produced duplicate QShortcuts (and duplicated entries in
    // m_config.keybinds[action]) whenever a user had a [keybindings] block.
    initDefaultMousebinds();
    initConfig();
#ifdef WITH_LUA
    initLua();
#endif
    initGui();
    initDB();
    trimRecentFilesDatabase();
    populateRecentFiles();
    populateBookmarks();
    initConnections();
    updateUiEnabledState();
    setMinimumSize(200, 150);
#ifdef WITH_LLM_SUPPORT
    // Created before the window is first shown so the dock is part of the
    // initial layout instead of appearing after it.
    if (m_config.llm_view.at_startup)
        initLLMView();
#endif
    this->show();
    resize(m_config.window.initial_size[0], m_config.window.initial_size[1]);
    installEventFilter(this);

    bool firstRun = false;
    {
        const QString sentinel = m_app_data_dir.filePath(".first_run_done");
        if (!QFile::exists(sentinel))
        {
            firstRun = true;
            QFile f(sentinel);
            (void)f.open(QIODevice::WriteOnly);
            QTimer::singleShot(500, this, [this]() { ShowDonate(); });
        }
    }
    initNotices(firstRun);

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnAppReady, this);
#endif
}

void
Lektra::initDB() noexcept
{
    QString recentf = m_app_data_dir.filePath("last_pages.json");
    m_recent_files_store.setFilePath(recentf);
    m_recent_files_store.setRecentLimit(m_config.behavior.num_recent_files);
    if (!m_recent_files_store.load())
        qWarning() << "Failed to load recent files store";

    if (m_command_manager && m_config.command_palette.persist_frequency)
        m_command_manager->loadUsageCounts(
            m_app_data_dir.filePath("command_usage.json"));
}
#ifdef WITH_LLM_SUPPORT

void
Lektra::initLLMView() noexcept
{
    m_llm_view = new LLMView(m_config, this);
    m_llm_view->setHistoryFolder(m_app_data_dir.filePath("llm_chats"));
    #ifdef WITH_LUA
    // The model is told about the Lua API, and its scripts can be run.
    m_llm_view->setSystemPromptProvider([this] { return llmSystemPrompt(); });
    m_llm_view->setScriptRunner([this](const QString &code)
    { return runLLMScript(code); });
    m_llm_view->setCommandRunner(
        [this](const QString &name, const QStringList &args)
    { return runLLMCommand(name, args); });
    m_llm_view->setApiLookup([this](const QString &query)
    { return llmLookupApi(query); });
    m_llm_view->setCommandLookup([this](const QString &query)
    { return llmListCommands(query); });
    #endif
    // "Attach page" / "Attach region" in the chat use the open document.
    LLMView::ImageSources sources;
    sources.currentPage = [this]() -> QImage
    {
        return m_doc ? m_doc->currentPageImage() : QImage();
    };
    sources.pickRegion = [this](std::function<void(const QImage &)> done)
    {
        if (!m_doc)
            return;
        QPointer<DocumentView> view = m_doc;
        m_doc->startRegionSelect([view, done](QRectF area)
        {
            if (view)
                done(view->regionImage(area));
        }, tr("Drag to select the region to attach (Esc to cancel)"));
        m_doc->graphicsView()->setFocus(); // for Escape
    };
    m_llm_view->setImageSources(std::move(sources));
    Qt::DockWidgetArea area = Qt::RightDockWidgetArea;
    const QString where     = m_config.llm_view.dock_area.toLower();
    if (where == "left")
        area = Qt::LeftDockWidgetArea;
    else if (where == "top")
        area = Qt::TopDockWidgetArea;
    else if (where == "bottom")
        area = Qt::BottomDockWidgetArea;
    this->addDockWidget(area, m_llm_view);
    if (m_config.llm_view.separate_window)
        m_llm_view->setFloating(true);
}
#endif

void
Lektra::initGui() noexcept
{
    QWidget *widget = new QWidget(this);
    this->setCentralWidget(widget);
    m_layout = new QVBoxLayout(widget);
    m_layout->setContentsMargins(0, 0, 0, 0);
    widget->setLayout(m_layout);
    widget->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);

    m_menuBar    = this->menuBar();
    m_tab_widget = new TabWidget(centralWidget());

    m_statusbar = new Statusbar(m_config.statusbar, this);
    m_statusbar->setPageInfoVisible(true);
    m_statusbar->setMode(GraphicsView::Mode::TextSelection);
    m_statusbar->setSessionName("");
#ifdef WITH_LUA
    applyLuaStatusbar(); // the segments init.lua registered before the bar
                         // existed
#endif
    m_search_bar = new SearchBar(m_config.search, this);
    m_search_bar->setVisible(false);
    m_message_bar = new MessageBar(centralWidget());
    for (const auto &[message, duration, level] :
         std::as_const(m_pending_messages))
        m_message_bar->showMessage(message, duration, level);
    m_pending_messages.clear();
    connect(m_key_count, &KeyCount::changed, this, [this](int count)
    {
        m_message_bar->setPendingInput(count > 0 ? QString::number(count)
                                                 : QString());
    });
    m_notice_bar  = new NoticeBar(this);
    m_tab_widget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    m_layout->addWidget(m_tab_widget, 1);

    m_tab_widget->setCloseButtonMode(
        static_cast<TabBar::CloseButtonMode>(m_config.tabs.close_button_mode));
    m_tab_widget->setMovable(m_config.tabs.movable);
    m_tab_widget->tabBar()->setTabWidthLimits(m_config.tabs.min_width,
                                              m_config.tabs.max_width);
    m_tab_widget->tabBar()->setScrollTextOnHover(
        m_config.tabs.scroll_text_on_hover);
    m_tab_widget->setTabPosition(m_config.tabs.location);
    m_tab_widget->tabBar()->setElideMode(m_config.tabs.elide_mode);

    m_layout->addWidget(m_search_bar);
    m_layout->addWidget(m_notice_bar);
    m_layout->addWidget(m_statusbar);
    applyMessageBarStyle();

    m_tab_widget->setTabBarAutoHide(m_config.tabs.auto_hide);
    m_statusbar->setVisible(m_config.statusbar.show);
    m_menuBar->setVisible(m_config.menubar.show);
    m_tab_widget->tabBar()->setVisible(m_config.tabs.show);

    initMenubar();

    m_marks_manager = std::make_unique<MarkManager>(this);

    m_layout->setContentsMargins(0, 0, 0, 0);
    setContentsMargins(0, 0, 0, 0);
}

void
Lektra::initConnections() noexcept
{
    connect(m_statusbar, &Statusbar::modeColorChangeRequested, this,
            [&](GraphicsView::Mode mode) { modeColorChangeRequested(mode); });

    connect(m_statusbar, &Statusbar::pageChangeRequested, this,
            &Lektra::gotoPage);

    QList<QScreen *> outputs = QGuiApplication::screens();
    connect(m_tab_widget, &TabWidget::currentChanged, this,
            &Lektra::handleCurrentTabChanged);

    connect(m_tab_widget, &TabWidget::tabAdded, this, [this](int index)
    {
#ifdef WITH_LUA
        dispatchLuaEvent(DispatchType::OnTabAdded, &index);
#endif
    });

    // Tab drag and drop connections for cross-window tab transfer
    connect(m_tab_widget, &TabWidget::tabDataRequested, this,
            &Lektra::handleTabDataRequested);
    connect(m_tab_widget, &TabWidget::tabFilesRequested, this,
            &Lektra::handleTabFilesRequested);
    connect(m_tab_widget, &TabWidget::tabDropReceived, this,
            &Lektra::handleTabDropReceived);
    connect(m_tab_widget, &TabWidget::tabDetached, this,
            &Lektra::handleTabDetached);
    connect(m_tab_widget, &TabWidget::tabDetachedToNewWindow, this,
            &Lektra::handleTabDetachedToNewWindow);
    connect(m_tab_widget, &TabWidget::contextMenuRequested, this,
            &Lektra::handleTabContextMenu);

    QWindow *win = window()->windowHandle();

    m_dpr = effectiveDpr(win->screen());

    connect(win, &QWindow::screenChanged, this, &Lektra::handleScreenChange);

    connect(m_search_bar, &SearchBar::searchRequested, this,
            [this](const QString &term, bool useRegex)
    {
        if (m_doc)
            m_doc->acceptTypedSearch(term, useRegex);
    });
    connect(m_search_bar, &SearchBar::termTyped, this,
            [this](const QString &term, bool useRegex)
    {
        if (m_doc)
            m_doc->searchTyped(term, useRegex);
    });
    connect(m_search_bar, &SearchBar::typingCancelled, this, [this]()
    {
        if (m_doc)
            m_doc->cancelTypedSearch();
    });
    connect(m_search_bar, &SearchBar::typingLeft, this, [this]()
    {
        if (m_doc)
            m_doc->leaveTypedSearch();
    });

    connect(m_search_bar, &SearchBar::searchIndexChangeRequested, this,
            &Lektra::GotoHit);
    connect(m_search_bar, &SearchBar::nextHitRequested, this, &Lektra::NextHit);

    connect(m_statusbar, &Statusbar::modeChangeRequested, this, [this]()
    {
        if (m_doc)
            m_doc->NextSelectionMode();
    });
    connect(m_statusbar, &Statusbar::fitModeChangeRequested, this, [this]()
    {
        if (m_doc)
            m_doc->NextFitMode();
    });
    connect(m_search_bar, &SearchBar::prevHitRequested, this, &Lektra::PrevHit);

    connect(m_tab_widget, &TabWidget::tabCloseRequested, this,
            &Lektra::handleTabCloseRequested);

    connect(m_navMenu, &QMenu::aboutToShow, this,
            &Lektra::updatePageNavigationActions);
}

void
Lektra::closeEvent(QCloseEvent *e)
{
    // Update session file if in session
    if (!m_session_name.isEmpty())
        writeSessionToFile();

    QList<DocumentView *> views;
    for (int i = 0; i < m_tab_widget->count(); i++)
    {
        DocumentContainer *container = m_tab_widget->container(i);
        if (!container)
            continue;

        for (DocumentView *doc : container->getAllViews())
        {
            if (!doc)
                continue;

            if (m_config.behavior.remember_last_visited && !doc->is_portal()
                && !doc->noHistory())
            {
                const int page = doc->pageNo() + 1;
                insertFileToDB(doc->filePath(), page > 0 ? page : 1);
            }
            views.append(doc);
        }
    }

    if (!confirmClose(views))
    {
        e->ignore();
        return;
    }

    if (m_config.behavior.confirm_on_quit)
    {
        int ret = QMessageBox::question(
            this, tr("Confirm Quit"),
            tr("Are you sure you want to quit Lektra?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

        if (ret == QMessageBox::No)
        {
            e->ignore();
            return;
        }
    }

    // Only what could not be saved right away
    if (!saveBookmarkChanges())
        QMessageBox::warning(
            this, tr("Bookmarks"),
            tr("Could not save bookmarks to %1").arg(m_bookmarks_file_path));

    e->accept();

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnAppShutdown);
#endif
}

// Cancels the region selection that is waiting or the shape that is being
// drawn, or else closes the message on screen, unless Escape is for something
// on top of the document. Returns whether there was any.
bool
Lektra::dismissMessageWithEscape() noexcept
{
    if (m_preview_view && m_preview_view->isVisible())
        return false;

    const auto pickers = findChildren<Picker *>();
    for (const Picker *picker : pickers)
        if (picker->isVisible())
            return false;

    if (m_doc
        && (m_doc->cancelRegionSelect()
            || m_doc->graphicsView()->cancelShape()))
        return true;

    return m_message_bar->dismiss();
}

void
Lektra::updatePrompt() noexcept
{
    QString prompt;
    if (m_color_eyedrop && m_color_eyedrop->isActive())
        prompt = tr("Click a color to copy it (Esc to cancel)");
    else if (m_link_hint_mode)
        prompt = m_link_hint_current_mode == LinkHintMode::Copy
                     ? tr("Type the letters of the link to copy "
                          "(Esc to cancel)")
                     : tr("Type the letters of a link (Esc to cancel)");
    else if (m_caret_find_pending)
        prompt = m_caret_find_forward
                     ? tr("f: type a character to go to (Esc to cancel)")
                     : tr("F: type a character to go back to "
                          "(Esc to cancel)");
    else if (m_doc)
        prompt = m_doc->regionPrompt();
    m_message_bar->setPrompt(prompt);
}

// The key events that arrive here are those that neither a text field nor
// eventFilter() has taken.
bool
Lektra::event(QEvent *event)
{
    if (m_key_count
        && (event->type() == QEvent::ShortcutOverride
            || event->type() == QEvent::KeyPress))
    {
        const int digit = KeyCount::digitOf(static_cast<QKeyEvent *>(event));
        if (m_key_count->handleEvent(event, digit >= 0 && isDigitBound(digit)))
            return true;
    }
    return QMainWindow::event(event);
}

// Whether a keybinding starts with the digit
bool
Lektra::isDigitBound(int digit) const noexcept
{
    const int key = Qt::Key_0 + digit;
    for (const QStringList &keys : m_config.keybinds)
        for (const QString &text : keys)
        {
            const QKeySequence sequence(text);
            if (!sequence.isEmpty()
                && sequence[0] == QKeyCombination::fromCombined(key))
                return true;
        }
    return false;
}

// Event filter to capture key events for link hints mode and
// other events
bool
Lektra::eventFilter(QObject *object, QEvent *event)
{
    const QEvent::Type type = event->type();

    if (type == QEvent::MouseMove && m_presentation.active
        && m_presentation.cursor_timer)
    {
        if (m_presentation.cursor_hidden)
        {
            m_presentation.cursor_hidden = false;
            if (!m_presentation.laser_pointer_enabled)
                unsetCursor();
        }
        m_presentation.cursor_timer->start();
    }

    if (m_link_hint_mode)
    {
        return handleLinkHintEvent(event);
    }

    if (m_caret_find_pending)
    {
        return handleCaretFindEvent(event);
    }

    // A message is dismissed on key press: the release may belong to a press
    // that closed a dialog, which would take a message that just appeared
    // with it. Only keys that nothing else has used arrive at the window.
    if (type == QEvent::KeyPress && object == this
        && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape
        && !static_cast<QKeyEvent *>(event)->isAutoRepeat())
    {
        m_escape_dismissed_message = dismissMessageWithEscape();
        if (m_escape_dismissed_message)
        {
            event->accept();
            return true;
        }
    }

    // Escape dismisses the topmost thing: presentation mode, then the link
    // preview, then the first visible picker, then caret visual mode.
    if (type == QEvent::KeyRelease
        && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape)
    {
        if (m_presentation.active)
        {
            // The first Escape only closed the message
            if (m_escape_dismissed_message)
            {
                if (!static_cast<QKeyEvent *>(event)->isAutoRepeat())
                    m_escape_dismissed_message = false;
                return true;
            }
            TogglePresentationMode();
            return true;
        }

        if (m_preview_view && m_preview_view->isVisible())
        {
            m_preview_overlay->hide();
            return true;
        }

        QWidget *const pickers[]
            = {m_command_picker, m_outline_picker, m_highlight_search_picker,
               m_comment_search_picker, m_grep_picker, m_recent_file_picker};
        for (QWidget *picker : pickers)
        {
            if (picker && picker->isVisible())
            {
                picker->hide();
                return true;
            }
        }

        // Esc leaves caret visual mode, like vim
        if (m_doc && m_doc->caretVisual())
            m_doc->caretExitVisual();

        return true;
    }

    // Close preview when clicking outside the inner container
    if (m_preview_overlay && m_preview_overlay->isVisible()
        && m_config.preview.close_on_click_outside)
    {
        if (type == QEvent::MouseButtonPress)
        {
            {
                // Check if click is on the overlay background (not the
                // inner container)
                if (object == m_preview_overlay)
                {
                    QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);
                    QWidget *innerContainer
                        = m_preview_overlay->findChild<QWidget *>(
                            "linkPreviewInner");
                    if (innerContainer)
                    {
                        QPoint posInOverlay = mouseEvent->pos();
                        QRect innerRect     = innerContainer->geometry();
                        if (!innerRect.contains(posInOverlay))
                        {
                            m_preview_overlay->hide();
                            return true;
                        }
                    }
                }
            }
        }
    }

    return QObject::eventFilter(object, event);
}

void
Lektra::updateStatusbar() noexcept
{
    if (m_doc)
    {
        Model *model = m_doc->model();
        if (!model)
            return;

        m_statusbar->setFilePath(m_doc->filePath());
        m_statusbar->setPortalMode(m_doc->portal());
        m_statusbar->setNarrowMode(m_doc->isNarrowed());
        m_statusbar->setMode(m_doc->selectionMode());
        m_statusbar->setHighlightColor(model->highlightAnnotColor());
        m_statusbar->setZoom(m_doc->zoom());

        const int numPages = model->numPages();

        const bool isImage = model->isImage();
        if (numPages > 0)
        {
            m_statusbar->setPageInfoVisible(isImage);
            m_statusbar->setTotalPageCount(numPages);
            m_statusbar->setPageNo(m_doc->pageNo() + 1);
        }
        else
        {
            // File still loading — hide until openFileFinished fires
            m_statusbar->setPageInfoVisible(!isImage);
        }
    }
    else
    {
        // setPageInfoVisible's `state` param means "hide" despite the
        // name (see the two call sites above: setPageInfoVisible(isImage)
        // hides page info for images) — pass true here to actually hide
        // the stale page/total-page/mode/progress labels rather than
        // leaving them showing the just-closed document's last values.
        m_statusbar->setPageInfoVisible(true);
        m_statusbar->setFilePath("");
        m_statusbar->setHighlightColor("");
        m_statusbar->setPortalMode(false);
        m_statusbar->setNarrowMode(false);
        m_statusbar->setZoom(0);
    }
}

// The messages tab: every message Lektra has shown or reported. There is
// only ever one; showing it again switches to it.
void
Lektra::showMessagesTab() noexcept
{
    if (m_messages_widget)
    {
        const int index = m_tab_widget->indexOf(m_messages_widget);
        if (index != -1)
        {
            m_tab_widget->setCurrentIndex(index);
            return;
        }
    }

    m_messages_widget = new MessagesWidget(m_tab_widget);
    const int index   = m_tab_widget->addTab(m_messages_widget, tr("Messages"));
    m_tab_widget->setCurrentIndex(index);
    m_statusbar->setFilePath(tr("Messages"));
}

void
Lektra::Undo() noexcept
{
    if (m_doc && m_doc->model())
    {
        auto undoStack = m_doc->model()->undoStack();
        if (undoStack->canUndo())
            undoStack->undo();
    }
}

void
Lektra::Redo() noexcept
{
    if (m_doc && m_doc->model())
    {
        auto redoStack = m_doc->model()->undoStack();
        if (redoStack->canRedo())
            redoStack->redo();
    }
}

void
Lektra::SetDPR() noexcept
{
    if (m_doc)
    {
        QInputDialog id;
        bool ok;
        float dpr
            = id.getDouble(this, tr("Set DPR"),
                           tr("Enter the Device Pixel Ratio (DPR) value: "),
                           1.0, 0.0, 10.0, 2, &ok);
        if (ok)
            m_doc->setDPR(dpr);
    }
}

void
Lektra::modeColorChangeRequested(const GraphicsView::Mode mode) noexcept
{
    if (!m_doc)
        return;

    ColorDialog colorDialog(m_config.misc.color_dialog_colors, QColor(), this);
    colorDialog.setWindowTitle(tr("Select Color"));

    // The document can be closed while the dialog is open
    if (colorDialog.exec() == QDialog::Accepted && m_doc)
    {
        QColor color = colorDialog.selectedColor();
        auto model   = m_doc->model();
        if (mode == GraphicsView::Mode::AnnotRect
            || mode == GraphicsView::Mode::AnnotEllipse
            || mode == GraphicsView::Mode::AnnotPolygon)
            model->setAnnotRectColor(color);
        else if (mode == GraphicsView::Mode::TextHighlight)
            model->setHighlightColor(color);
        else if (mode == GraphicsView::Mode::TextUnderline)
            model->setUnderlineColor(color);
        else if (mode == GraphicsView::Mode::TextSquiggly)
            model->setSquigglyColor(color);
        else if (mode == GraphicsView::Mode::TextStrikeOut)
            model->setStrikeOutColor(color);
        else if (mode == GraphicsView::Mode::TextSelection)
            model->setSelectionColor(color);
        else if (mode == GraphicsView::Mode::AnnotPopup)
            model->setPopupColor(color);

        m_statusbar->setHighlightColor(color);
    }
}

// Handle Escape key press for the entire application
void
Lektra::handleEscapeKeyPressed() noexcept
{
#ifndef NDEBUG
    qDebug() << "Escape key pressed handled";
#endif

    m_lockedInputBuffer.clear();

    if (m_link_hint_mode)
    {
        m_doc->ClearKBHintsOverlay();
        m_link_hint_map.clear();
        m_link_hint_mode = false;
        updatePrompt();
        cancelLinkHintPick();
    }
}

void
Lektra::setCurrentDocumentView(DocumentView *view) noexcept
{
    if (m_doc == view)
        return;

    if (m_doc)
    {
        m_doc->setActive(false);
        m_doc->leaveTypedSearch();
    }

    // Clear the picker so it doesn't hold a stale pointer from the previous doc
    if (m_outline_picker)
        m_outline_picker->clearOutline();

    m_doc = view;
    updatePrompt();

    if (!view)
    {
        // No tabs left in this window (e.g. the last/only tab was just
        // closed or detached to another window) — still have to refresh
        // the statusbar/UI-enabled state to the empty-document state,
        // not just bail out, or they stay stuck showing the closed
        // document.
        updateUiEnabledState();
        updatePageNavigationActions();
        updateStatusbar();
        updateSearchBar();
        updateWindowTitle();
        return;
    }

    view->setActive(true);

    // The tab of the view, which need not be the one that is shown
    DocumentContainer *container = view->container();
    const int tabIndex = container ? m_tab_widget->indexOf(container) : -1;
    if (tabIndex == -1)
        return;

    m_tab_widget->tabBar()->setTabText(tabIndex, m_config.tabs.full_path
                                                     ? m_doc->filePath()
                                                     : m_doc->fileName());
    updateUiEnabledState();
    updatePageNavigationActions();
    updateStatusbar();
    updateSearchBar();
    updateWindowTitle();
}

// Shows the search of the current view in the search bar.
void
Lektra::updateSearchBar() noexcept
{
    m_search_bar->showSearch(m_doc ? m_doc->searchState() : SearchState{});
}

// The window title after `window.title_format`, with a * for unsaved changes.
void
Lektra::updateWindowTitle() noexcept
{
    QString name = m_doc ? m_doc->fileName() : QString();
    if (name.isEmpty()) // messages, or a file that failed to open
        name = m_tab_widget->tabText(m_tab_widget->currentIndex());
    if (name.isEmpty())
    {
        setWindowTitle(QString()); // only the name of the application
        return;
    }
    if (m_doc && m_doc->isModified())
        name += '*';

    setWindowTitle(QString(m_config.window.title_format).replace("%1", name));
}

void
Lektra::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);

    if (m_preview_overlay && m_preview_overlay->isVisible())
    {
        m_preview_overlay->resize(size());

        QWidget *innerContainer
            = m_preview_overlay->findChild<QWidget *>("linkPreviewInner");
        if (innerContainer)
        {
            const QSize innerSize(width() * m_config.preview.size_ratio[0],
                                  height() * m_config.preview.size_ratio[1]);
            innerContainer->setFixedSize(innerSize);
        }
    }
}
#ifdef WITH_LLM_SUPPORT

void
Lektra::ToggleLLMView() noexcept
{
    if (!m_llm_view)
    {
        initLLMView();
        return;
    }

    m_llm_view->setVisible(!m_llm_view->isVisible());
}
#endif

void
Lektra::onNewIPCConnection()
{
    QLocalServer *server = qobject_cast<QLocalServer *>(sender());
    if (!server)
        return;
    QLocalSocket *clientSocket = server->nextPendingConnection();
    if (!clientSocket)
        return;

    // A message can arrive in several pieces: collect them until the newline
    // that ends it.
    auto buffer = std::make_shared<QByteArray>();

    const auto readMessages = [this, clientSocket, buffer]()
    {
        constexpr qsizetype MAX_MESSAGE_SIZE = 16 * 1024 * 1024;

        buffer->append(clientSocket->readAll());

        // Handling a message can run an event loop, in which more data may
        // arrive or the socket may go away: take the messages out first, and
        // do not touch the socket afterwards.
        QList<QByteArray> messages;
        qsizetype start = 0;
        for (qsizetype end; (end = buffer->indexOf('\n', start)) >= 0;
             start          = end + 1)
            messages.append(buffer->mid(start, end - start));
        buffer->remove(0, start);

        if (buffer->size() > MAX_MESSAGE_SIZE)
        {
            qWarning() << "IPC: message too long, closing the connection";
            buffer->clear();
            clientSocket->abort();
        }

        for (const QByteArray &message : std::as_const(messages))
            handleIPCMessage(message);
    };

    connect(clientSocket, &QLocalSocket::readyRead, this, readMessages);
    connect(clientSocket, &QLocalSocket::disconnected, this,
            [this, clientSocket, buffer]()
    {
        clientSocket->deleteLater();
        // Older versions do not end their message with a newline.
        buffer->append(clientSocket->readAll());
        const QList<QByteArray> messages = buffer->split('\n');
        buffer->clear();
        for (const QByteArray &message : messages)
            handleIPCMessage(message);
    });
}

// Handles one message (a JSON object) sent by another instance.
void
Lektra::handleIPCMessage(const QByteArray &data)
{
    if (data.trimmed().isEmpty())
        return;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &err);

    if (err.error != QJsonParseError::NoError || !doc.isObject())
    {
        qWarning() << "IPC: ignoring an invalid message:"
                   << (err.error != QJsonParseError::NoError
                           ? err.errorString()
                           : QStringLiteral("not a JSON object"));
        return;
    }

    const QJsonObject msg     = doc.object();
    const OpenRequest request = OpenRequest::fromJson(msg);
    openRequested(request);

#ifdef WITH_SYNCTEX
    const QString synctexArg = msg["synctex_forward"].toString();
    if (!synctexArg.isEmpty())
        synctexForward(synctexArg);
#endif

    // With files, the commands run once those have loaded
    if (request.files.isEmpty() && request.hasCommands())
        runRequestedCommands(request);

    this->raise();
    this->activateWindow();
    // Window managers often refuse to move the focus; flag the window as
    // needing attention so the user notices what was opened.
    if (!isActiveWindow())
        QApplication::alert(this, 0);
}

#ifdef WITH_SYNCTEX
// Goes to the place in a PDF that belongs to a line of its source, in the view
// that shows the PDF already, or else in a new tab.
void
Lektra::synctexForward(const QString &arg) noexcept
{
    const auto target = SynctexTarget::parse(arg);
    if (!target)
    {
        showMessage(tr("SyncTeX: expected file.pdf#file.tex:line:column, got "
                       "\"%1\"")
                        .arg(arg),
                    6.0f, MessageLog::Level::Warning);
        return;
    }

    const QFileInfo pdfInfo(target->pdfPath);
    const auto showsPdf = [&pdfInfo](const DocumentView *view)
    { return view && QFileInfo(view->filePath()) == pdfInfo; };

    // The current view if it can be, as the PDF may be open more than once
    if (showsPdf(m_doc))
    {
        m_doc->synctexForwardSearch(target->texPath, target->line,
                                    target->column);
        return;
    }

    for (int i = 0; i < m_tab_widget->count(); ++i)
    {
        DocumentContainer *c = m_tab_widget->container(i);
        if (!c)
            continue;
        for (DocumentView *v : c->getAllViews())
        {
            if (showsPdf(v))
            {
                m_tab_widget->setCurrentIndex(i);
                c->focusView(v); // the right split of the tab
                setCurrentDocumentView(v);
                v->synctexForwardSearch(target->texPath, target->line,
                                        target->column);
                return;
            }
        }
    }

    // Pass as callback so remember_last_visited doesn't override the synctex
    // jump position (callback presence suppresses savedPage).
    OpenFileInNewTab(target->pdfPath, [target = *target](void *ptr)
    {
        auto *lektra = static_cast<Lektra *>(ptr);
        if (auto *view = lektra->currentDocument())
            view->synctexForwardSearch(target.texPath, target.line,
                                       target.column);
    });
}
#endif

void
Lektra::startIPCServer(const QString &name)
{
#ifndef NDEBUG
    qDebug() << "Starting IPC server with name:" << name;
#endif

    // Another instance may already be listening on this name; do not take the
    // socket away from it. A stale socket file left by a crash does not answer.
    {
        QLocalSocket probe;
        probe.connectToServer(name);
        if (probe.waitForConnected(300))
            return;
    }

    auto *server = new QLocalServer(this);
    // Remove existing socket file if it crashed previously
    QLocalServer::removeServer(name);

    if (server->listen(name))
    {
        connect(server, &QLocalServer::newConnection, this,
                &Lektra::onNewIPCConnection);
    }
}

// TODO: Don't do this hacky stuff, refactor the argument parsing logic to
// be more flexible and not require this
bool
Lektra::readSingleInstanceFromConfig() noexcept
{
    // Read with Qt: toml++ cannot open every path on Windows
    QFile file(m_config_file_path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray text = file.readAll();

    try
    {
        const toml::table tbl = toml::parse(
            std::string_view(text.constData(), size_t(text.size())));
        if (auto v = tbl["behavior"]["single_instance"].value<bool>())
            return *v;
    }
    // NOLINTNEXTLINE(bugprone-empty-catch)
    catch (const toml::parse_error &)
    {
        // Unparseable config: single instance stays off.
    }
    return false; // default off if config missing/unparseable
}

QStringList
Lektra::getKeybindings(const QString &cmdname) const noexcept
{
    for (const auto &cmd : m_command_manager->const_commands())
    {
        if (cmd.name == cmdname)
            return m_config.keybinds[cmdname];
    }

    return {};
}
#ifdef WITH_LUA

void
Lektra::loadLuaConfig() noexcept
{
    if (m_skip_lua_config)
        return;

    const QString init_file = m_init_file_path.isEmpty()
                                  ? m_config_dir.filePath("init.lua")
                                  : m_init_file_path;
    if (QFile::exists(init_file))
    {
        const std::string config_path
            = m_config_dir.absolutePath().toStdString();
        const std::string path_snippet = "package.path = \"" + config_path
                                         + "/?.lua;" + config_path
                                         + "/?/init.lua;\" .. package.path";
        luaL_dostring(m_L, path_snippet.c_str());

        const bool hl_before = m_config.picker.highlight_matches.enabled;
        const bool header_before = m_config.picker.show_header;
        const QString count_before = m_config.picker.count_format;
        const QString derived_count_before[]
            = {m_config.outline.count_format,
               m_config.highlight_search.count_format,
               m_config.command_palette.count_format};
        const bool derived_header_before[]
            = {m_config.outline.show_header,
               m_config.highlight_search.show_header,
               m_config.command_palette.show_header};
        const uint32_t hl_color_before
            = m_config.picker.highlight_matches.color;
        const auto derived_before = std::array{
            std::pair{m_config.outline.highlight_matches.enabled,
                      m_config.outline.highlight_matches.color},
            std::pair{m_config.highlight_search.highlight_matches.enabled,
                      m_config.highlight_search.highlight_matches.color},
            std::pair{m_config.command_palette.highlight_matches.enabled,
                      m_config.command_palette.highlight_matches.color},
        };

        // Read with Qt: Lua cannot open every path on Windows. The "@" tells
        // Lua that the name is a file, for error messages.
        const auto runInitFile = [&]() -> bool
        {
            QFile file(init_file);
            if (!file.open(QIODevice::ReadOnly))
            {
                lua_pushstring(m_L, QStringLiteral("cannot open %1: %2")
                                        .arg(init_file, file.errorString())
                                        .toUtf8()
                                        .constData());
                return false;
            }
            const QByteArray code = file.readAll();
            const QByteArray name = '@' + init_file.toUtf8();
            return luaL_loadbuffer(m_L, code.constData(),
                                   static_cast<size_t>(code.size()),
                                   name.constData())
                       == LUA_OK
                   && lua_pcall(m_L, 0, LUA_MULTRET, 0) == LUA_OK;
        };
        if (!runInitFile())
        {
            qWarning() << "Failed to execute init.lua:"
                       << lua_tostring(m_L, -1);
            logError(QStringLiteral("lua: ")
                     + QString::fromUtf8(lua_tostring(m_L, -1)));
            QMessageBox::critical(nullptr, "Lua Error",
                                  "Failed to execute init.lua:\n"
                                      + QString(lua_tostring(m_L, -1)));
            lua_pop(m_L, 1);
        }

        // outline / highlight_search / command_palette are copies of [picker]
        // made at load; carry lektra.opt.picker.highlight_* over to the ones
        // the script did not set itself.
        Config::Picker *derived[] = {&m_config.outline,
                                     &m_config.highlight_search,
                                     &m_config.command_palette};
        for (size_t i = 0; i < std::size(derived); ++i)
        {
            if (m_config.picker.count_format != count_before
                && derived[i]->count_format == derived_count_before[i])
                derived[i]->count_format = m_config.picker.count_format;
            if (m_config.picker.show_header != header_before
                && derived[i]->show_header == derived_header_before[i])
                derived[i]->show_header = m_config.picker.show_header;
            if (m_config.picker.highlight_matches.enabled != hl_before
                && derived[i]->highlight_matches.enabled
                       == derived_before[i].first)
                derived[i]->highlight_matches.enabled
                    = m_config.picker.highlight_matches.enabled;
            if (m_config.picker.highlight_matches.color != hl_color_before
                && derived[i]->highlight_matches.color
                       == derived_before[i].second)
                derived[i]->highlight_matches.color
                    = m_config.picker.highlight_matches.color;
        }
    }
}
#endif

float
Lektra::effectiveDpr(QScreen *screen) const noexcept
{
    const float reported
        = screen ? static_cast<float>(screen->devicePixelRatio()) : 1.0f;
    if (const auto *v = std::get_if<float>(&m_config.rendering.dpr))
        return *v > 0.0f ? *v : reported;
    return m_screen_dpr_map.value(screen ? screen->name() : QString(),
                                  reported);
}

void
Lektra::handleScreenChange(QScreen *screen) noexcept
{
    m_dpr = effectiveDpr(screen);

    // Every split of every tab, the thumbnail panels and the link preview
    for (DocumentView *view : findChildren<DocumentView *>())
        view->updateDPR(m_dpr);

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnScreenChanged, screen);
#endif
}

void
Lektra::applyStatusbarLayout() noexcept
{
    if (m_statusbar)
        m_statusbar->rebuildLayout();
}

void
Lektra::applyTabSleep() noexcept
{
    if (!m_tab_widget)
        return;
    for (int i = 0; i < m_tab_widget->count(); ++i)
        if (DocumentContainer *container = m_tab_widget->container(i))
            for (DocumentView *view : container->getAllViews())
                if (view)
                    view->startSleepTimer();
}

void
Lektra::applyMessageBarStyle() noexcept
{
    if (!m_message_bar)
        return; // initGui() does it

    const bool floating
        = m_config.message_bar.style == Config::MessageBar::Style::Floating;
    const bool inLayout = m_layout->indexOf(m_message_bar) >= 0;
    if (floating && inLayout)
        m_layout->removeWidget(m_message_bar);
    else if (!floating && !inLayout)
        m_layout->insertWidget(m_layout->indexOf(m_notice_bar), m_message_bar);

    m_message_bar->setStyle(floating ? m_tab_widget->contentArea() : nullptr,
                            m_config.message_bar.position);
}

void
Lektra::applyWindowBackground() noexcept
{
    if (!m_tab_widget)
        return;
    for (int i = 0; i < m_tab_widget->count(); ++i)
    {
        DocumentContainer *container = m_tab_widget->container(i);
        if (!container)
            continue;
        for (DocumentView *view : container->getAllViews())
        {
            if (view)
                view->graphicsView()->viewport()->update();
        }
    }
}
