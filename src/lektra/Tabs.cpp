#include "DispatchType.hpp"
#include "DocumentContainer.hpp"
#include "DocumentView.hpp"
#include "GraphicsView.hpp"
#include "Lektra.hpp"
#include "PageLocation.hpp"
#include "SearchBar.hpp"
#include "TabBar.hpp"

#include <QCursor>
#include <QDebug>
#include <QDesktopServices>
#include <QGridLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSplitter>
#include <QUndoStack>

// Asks what to do with the unsaved changes of views that are about to be
// closed. Every path that closes a view goes through here first.
bool
Lektra::confirmClose(const QList<DocumentView *> &views,
                     bool closesViews) noexcept
{
    // The dialogs run an event loop, in which a view may go away
    QList<QPointer<DocumentView>> modified;
    const auto add = [&modified](DocumentView *view)
    {
        if (view && view->isModified() && !modified.contains(view))
            modified.append(view);
    };
    for (DocumentView *view : views)
    {
        add(view);
        // A portal closes along with its source
        if (view && closesViews && m_config.portal.respect_parent)
            add(view->portal());
    }

    bool saveAll = false;
    for (qsizetype i = 0; i < modified.size(); ++i)
    {
        if (!modified.at(i))
            continue;

        if (!saveAll)
        {
            QMessageBox::StandardButtons buttons = QMessageBox::Save
                                                   | QMessageBox::Discard
                                                   | QMessageBox::Cancel;
            if (i + 1 < modified.size())
                buttons |= QMessageBox::SaveAll;

            const auto reply = QMessageBox::warning(
                this, tr("Unsaved Changes"),
                tr("File %1 has unsaved changes. Do you want to save them?")
                    .arg(modified.at(i)->fileName()),
                buttons, QMessageBox::Save);

            if (reply == QMessageBox::Discard)
                continue;
            if (reply == QMessageBox::SaveAll)
                saveAll = true; // this one and those after it
            else if (reply != QMessageBox::Save)
                return false;
        }

        if (modified.at(i) && !modified.at(i)->SaveFile())
            return false;
    }
    return true;
}

bool
Lektra::confirmCloseTabs(const QList<int> &indices) noexcept
{
    QList<DocumentView *> views;
    for (int index : indices)
        if (DocumentContainer *container = m_tab_widget->container(index))
            views += container->getAllViews();
    return confirmClose(views);
}

// Records the files of a tab and the pages they are on in the recent files.
// For when the tab is about to be closed.
void
Lektra::rememberTabPages(int index) noexcept
{
    DocumentContainer *container = m_tab_widget->container(index);
    if (!m_config.behavior.remember_last_visited || !container)
        return;

    for (DocumentView *view : container->getAllViews())
        if (view && !view->filePath().isEmpty() && !view->is_portal()
            && !view->noHistory())
            insertFileToDB(view->filePath(), std::max(1, view->pageNo() + 1));
}

// Handle a request to close a tab (its close button, menu, ...)
void
Lektra::handleTabCloseRequested(int index) noexcept
{
    if (confirmCloseTabs({index}))
        closeTabNow(index);
}

void
Lektra::closeTabNow(int index) noexcept
{
    QWidget *widget = m_tab_widget->widget(index);
    if (!widget)
        return;

    const QString tabRole = widget->property("tabRole").toString();
    if (tabRole == "messages")
    {
        // The log itself stays; reopening the tab shows it all again.
        if (m_messages_widget)
        {
            m_messages_widget->deleteLater();
            m_messages_widget = nullptr;
        }
    }

    rememberTabPages(index);
    m_tab_widget->removeTab(index);
    if (m_tab_widget->count() == 0)
    {
        setCurrentDocumentView(nullptr);
        // setCurrentDocumentView returns early if m_doc was already null (the
        // closed tab was the messages tab), which would leave that
        // tab's title in the statusbar.
        updateStatusbar();
        if (m_config.behavior.close_on_last_tab)
        {
            // close() goes through closeEvent, so confirm_on_quit still
            // applies. dispatchLuaEvent below still fires — the window is
            // scheduled for close, not destroyed synchronously.
            close();
        }
    }

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnTabRemoved, &index);
#endif
}

void
Lektra::handleFileNameChanged(const QString &name) noexcept
{
    m_statusbar->setFilePath(name);
    updateWindowTitle();
}

void
Lektra::handleCurrentTabChanged(int index) noexcept
{
    m_key_count->clear();

    QWidget *w = m_tab_widget->widget(index);

#ifdef WITH_LUA
    if (w)
        dispatchLuaEvent(DispatchType::OnTabChanged, &index);
#endif

    // Lazy load materialization: if the tab has the "lazy" role, it means
    // it's a placeholder for a file that hasn't been loaded yet. We need to
    // load the file, create a DocumentView for it, and replace the
    // placeholder widget with the new view.
    if (w && w->property("tabRole").toString() == "lazy")
    {
        const QString filePath = w->property("filePath").toString();
        const CallbackFn lazy  = w->property("callback").value<CallbackFn>();

        // Block signals to prevent recursion/cascading loads
        m_tab_widget->blockSignals(true);

        m_tab_widget->removeTab(index);
        w->deleteLater();

        // The real tab goes exactly where the placeholder was. (Adding it at
        // the end and moving it back used the wrong slot with
        // tabs.open_position other than "end", and left the tab bar's
        // per-tab state (split badges, selection) behind.)
        m_tab_insert_index = index;
        OpenFileInNewTab(filePath, lazy);
        m_tab_insert_index = -1;

        m_tab_widget->setCurrentIndex(index);

        m_tab_widget->blockSignals(false);
        return;
    }

    // Stop animation on all views in the outgoing tab
    if (auto *oldContainer = m_tab_widget->container(m_prev_tab_index))
        for (DocumentView *view : oldContainer->getAllViews())
            view->stopGifPlayback();

    if (!validTabIndex(index))
    {
        setCurrentDocumentView(nullptr);
        return;
    }

    DocumentContainer *container = m_tab_widget->container(
        index); // get the root container for the current tab
    if (!container)
    {
        setCurrentDocumentView(nullptr);
        updateWindowTitle(); // from one tab without a document to another
        return;
    }

    setCurrentDocumentView(container->view());

    // Start animation on all views in the incoming tab
    for (DocumentView *view : container->getAllViews())
        if (view->model()->isAnimated())
            view->startGifPlayback();

    m_prev_tab_index = index;

    if (m_doc)
    {
        emit m_doc->fileNameChanged(m_doc->fileName());
        updateUiEnabledState();
        updatePageNavigationActions();
        updateHistoryNavigationActions();
        updateSelectionModeActions();
        updateStatusbar();
    }
}

void
Lektra::handleTabDataRequested(int index, TabBar::TabData *outData) noexcept
{
    if (!validTabIndex(index))
        return;

    // Get the DocumentContainer, not the widget directly
    DocumentContainer *container = m_tab_widget->container(index);
    if (!container)
    {
        // Not loaded yet: what it would be opened with
        outData->filePath = lazyTabPath(index);
        outData->fitMode  = static_cast<int>(m_config.layout.initial_fit);
        if (!outData->filePath.isEmpty()
            && m_config.behavior.remember_last_visited)
            outData->currentPage = std::max(
                1, m_recent_files_store.pageNumber(outData->filePath));
        return;
    }

    DocumentView *doc = container->view();
    if (!doc)
        return;

    outData->filePath    = doc->filePath();
    outData->currentPage = doc->pageNo() + 1;
    outData->zoom        = doc->zoom();
    outData->invertColor = doc->invertColor();
    outData->rotation    = doc->model()->rotation();
    outData->fitMode     = static_cast<int>(doc->fitMode());
}

void
Lektra::handleTabFilesRequested(int index, QStringList *outFiles) noexcept
{
    if (!validTabIndex(index))
        return;

    // Not looked up on the disk here, see TabBar::showFileToolTip()
    const auto add = [outFiles](const QString &file)
    {
        if (file.isEmpty())
            return;
        const QString path
            = QDir::cleanPath(QFileInfo(file).absoluteFilePath());
        if (!outFiles->contains(path))
            outFiles->append(path);
    };

    if (const DocumentContainer *container = m_tab_widget->container(index))
    {
        for (const DocumentView *view : container->getAllViews())
            add(view->filePath());
        return;
    }

    add(lazyTabPath(index));
}

// The file of a tab that is not loaded yet (tabs.lazy_load), or an empty string
// if it is another kind of tab.
QString
Lektra::lazyTabPath(int index) const noexcept
{
    const QWidget *widget = m_tab_widget->widget(index);
    if (!widget || widget->property("tabRole").toString() != "lazy")
        return {};
    const QString file = widget->property("filePath").toString();
    return file.isEmpty()
               ? QString()
               : QDir::cleanPath(QFileInfo(file).absoluteFilePath());
}

void
Lektra::handleTabDropReceived(const TabBar::TabData &data) noexcept
{
    if (data.filePath.isEmpty())
        return;

    // Open the file and restore its state
    OpenFileInNewTab(data.filePath, [this, data](void *)
    {
        if (!m_doc)
            return;

        // TabData arrives from another Lektra process (possibly a different
        // version) and cannot be trusted — clamp page, snap rotation to a
        // valid 90° step, and skip the rotation loop entirely if a bogus
        // value would make it never terminate.
        Model *model        = m_doc->model();
        const int pageCount = model ? model->numPages() : 0;
        int page            = data.currentPage - 1;
        if (page < 0)
            page = 0;
        if (pageCount > 0 && page >= pageCount)
            page = pageCount - 1;
        m_doc->GotoPage(page);
        m_doc->setZoom(data.zoom);
        m_doc->setInvertColor(data.invertColor);

        // Restore rotation. Normalise `data.rotation` to a multiple of 90
        // in [0, 360); anything else means the payload was corrupt and we
        // leave rotation untouched rather than spinning forever.
        if (model)
        {
            const int raw     = data.rotation;
            const int wrapped = ((raw % 360) + 360) % 360;
            if (wrapped % 90 == 0)
            {
                int currentRotation = model->rotation();
                const int target    = wrapped;
                // At most 4 iterations — any more means our own state was
                // off a 90° boundary too; bail rather than loop forever.
                for (int i = 0; i < 4 && currentRotation != target; ++i)
                {
                    m_doc->RotateClock();
                    currentRotation = (currentRotation + 90) % 360;
                }
            }
        }

        // Restore fit mode
        m_doc->setFitMode(static_cast<DocumentView::FitMode>(data.fitMode));
    });
}

void
Lektra::handleTabDetached(int index, const QPoint &globalPos) noexcept
{
    Q_UNUSED(globalPos);

    if (!validTabIndex(index))
        return;

    // Close the tab that was successfully moved to another window
    m_tab_widget->tabCloseRequested(index);
}

void
Lektra::handleTabDetachedToNewWindow(int index,
                                     const TabBar::TabData &data) noexcept
{
    if (!validTabIndex(index))
        return;

    if (data.filePath.isEmpty())
        return;

    if (!confirmCloseTabs({index}))
        return;

    // Again, as saving can move the document to a new file
    TabBar::TabData current = data;
    handleTabDataRequested(index, &current);

    // Spawn a new Lektra process with the file
    if (startNewWindow(current.filePath, current.currentPage))
    {
        closeTabNow(index);
    }
}

void
Lektra::handleTabContextMenu(int index, const QPoint &globalPos) noexcept
{
    if (!validTabIndex(index)) // beside the tabs
        return;

    const QList<int> selected = m_tab_widget->tabBar()->selectedTabs();
    if (selected.size() > 1 && selected.contains(index))
    {
        showMultiTabMenu(selected, globalPos);
        return;
    }

    // Of the active split. Empty for the messages tab and the like.
    TabBar::TabData tab;
    handleTabDataRequested(index, &tab);
    const QString path = tab.filePath;
    const bool hasFile = !path.isEmpty();

    DocumentContainer *container = m_tab_widget->container(index);

    QMenu menu;
    menu.addAction(tr("Copy Path"), this, [this, path]()
    { m_clipboard->setText(path); })->setEnabled(hasFile);
    menu.addAction(tr("Open Containing Folder"), this, [this, path]()
    { openFolderOf(path); })->setEnabled(hasFile);
    menu.addSeparator();

    // A tab that is not loaded yet reads its file when it is shown
    menu.addAction(tr("Reload"), this, [this, index]() { reloadTab(index); })
        ->setEnabled(hasFile && container);
    menu.addAction(tr("Duplicate Tab"), this, [this, index]()
    { duplicateTab(index); })->setEnabled(hasFile);
    menu.addSeparator();

    if (container && container->getViewCount() > 1)
    {
        menu.addAction(tr("Move Splits to Separate Tabs"), this,
                       [this, index]() { splitTabsIntoTabs({index}); });
        menu.addAction(tr("Move Splits to Separate Windows"), this,
                       [this, index]() { splitTabsToWindows({index}); });
    }
    menu.addAction(tr("Move Tab to New Window"), this, [this, index]()
    {
        TabBar::TabData data;
        handleTabDataRequested(index, &data);
        if (!data.filePath.isEmpty())
            handleTabDetachedToNewWindow(index, data);
    });
    menu.addSeparator();

    const int count = m_tab_widget->count();
    menu.addAction(tr("Close Tab"), this,
                   [this, index]() { m_tab_widget->tabCloseRequested(index); });
    menu.addAction(tr("Close Other Tabs"), this, [this, index]()
    { TabsCloseOthers(index); })->setEnabled(count > 1);
    menu.addAction(tr("Close Tabs to the Right"), this, [this, index]()
    { TabsCloseRight(index); })->setEnabled(index < count - 1);

    menu.exec(globalPos);
}

void
Lektra::reloadTab(int index) noexcept
{
    DocumentContainer *container = m_tab_widget->container(index);
    if (!container)
        return;

    // The dialog runs an event loop, in which a view may go away
    QList<QPointer<DocumentView>> views;
    for (DocumentView *view : container->getAllViews())
        views.append(view);

    if (!confirmClose(container->getAllViews(), false))
        return;

    for (const QPointer<DocumentView> &view : std::as_const(views))
        if (view)
            view->reloadFile();
}

void
Lektra::duplicateTab(int index) noexcept
{
    TabBar::TabData tab;
    handleTabDataRequested(index, &tab);
    if (tab.filePath.isEmpty())
        return;

    const DocumentContainer *container = m_tab_widget->container(index);
    const bool noHistory
        = container && container->view() && container->view()->noHistory();

    m_tab_insert_index = index + 1;
    DocumentView *view = OpenFileInNewTab(tab.filePath, {}, noHistory);
    m_tab_insert_index = -1;

    // One that is not loaded yet looks like any file that is opened
    if (!view || !container)
        return;

    view->disableEarlyFirstPage(); // it goes to the page of the other tab
    connect(view, &DocumentView::openFileFinished, view, [view, tab]()
    {
        // After the jump to the saved page, see OpenFileInNewTab()
        QTimer::singleShot(0, view, [view, tab]()
        {
            view->setRotation(tab.rotation);
            view->setInvertColor(tab.invertColor);
            view->setZoom(tab.zoom);
            view->GotoPage(tab.currentPage - 1);
        });
    }, Qt::SingleShotConnection);
}

void
Lektra::showMultiTabMenu(const QList<int> &indices,
                         const QPoint &globalPos) noexcept
{
    QMenu menu;
    menu.addAction(tr("Close %1 Tabs").arg(indices.size()), this,
                   [this, indices]() { closeTabs(indices); });

    QMenu *mergeMenu = menu.addMenu(tr("Merge Into Split"));
    mergeMenu->addAction(tr("Vertical Split (Side by Side)"), this,
                         [this, indices]()
    { mergeTabsAsSplits(indices, true); });
    mergeMenu->addAction(tr("Horizontal Split (Stacked)"), this,
                         [this, indices]()
    { mergeTabsAsSplits(indices, false); });

    bool anySplits = false;
    for (int index : indices)
    {
        DocumentContainer *container = m_tab_widget->container(index);
        if (container && container->getViewCount() > 1)
            anySplits = true;
    }
    if (anySplits)
    {
        menu.addAction(tr("Move Splits to Separate Tabs"), this,
                       [this, indices]() { splitTabsIntoTabs(indices); });
        menu.addAction(tr("Move Splits to Separate Windows"), this,
                       [this, indices]() { splitTabsToWindows(indices); });
    }

    menu.addAction(tr("Move to New Window"), this,
                   [this, indices]() { moveTabsToNewWindow(indices); });
    menu.addAction(tr("Save Selection as Session..."), this,
                   [this, indices]() { saveTabsAsSession(indices); });

    menu.exec(globalPos);
}

QStringList
Lektra::tabFilePaths(const QList<int> &indices) noexcept
{
    QStringList paths;
    for (int index : indices)
    {
        // All splits of the tab, or the file of one that is not loaded yet
        QStringList files;
        handleTabFilesRequested(index, &files);
        paths += files;
    }
    return paths;
}

// The tabs a multi-tab operation acts on: the selection, or else the current
// tab.
QList<int>
Lektra::targetTabs() const noexcept
{
    if (!m_tab_widget)
        return {};
    QList<int> tabs = m_tab_widget->tabBar()->selectedTabs();
    if (tabs.isEmpty() && m_tab_widget->currentIndex() >= 0)
        tabs << m_tab_widget->currentIndex();
    return tabs;
}

bool
Lektra::closeTabs(const QList<int> &indices) noexcept
{
    if (!confirmCloseTabs(indices))
        return false;
    closeTabsNow(indices);
    return true;
}

// Closes highest index first so the remaining indices stay valid.
void
Lektra::closeTabsNow(QList<int> indices) noexcept
{
    std::sort(indices.begin(), indices.end(), std::greater<int>());
    for (int index : indices)
        closeTabNow(index);
    m_tab_widget->tabBar()->clearTabSelection();
}

void
Lektra::mergeTabsAsSplits(const QList<int> &indices, bool vertical) noexcept
{
    if (indices.size() < 2)
    {
        showMessage(tr("Select at least two tabs to merge"));
        return;
    }

    QList<int> sorted = indices;
    std::sort(sorted.begin(), sorted.end());

    // The others are opened again from disk. Ask before reading their paths:
    // saving can move a document to a new file.
    if (!confirmCloseTabs(sorted.mid(1)))
        return;

    m_tab_widget->tabBar()->clearTabSelection();

    // The lowest-index tab stays and receives the others as splits. Its
    // index is unaffected by closing the higher ones, so close those first.
    const QStringList others = tabFilePaths(sorted.mid(1));
    closeTabsNow(sorted.mid(1));

    m_tab_widget->setCurrentIndex(sorted.first());
    for (const QString &path : others)
    {
        if (vertical)
            OpenFileVSplit(path);
        else
            OpenFileHSplit(path);
    }
}

// Every split of these tabs but the first of each.
QList<DocumentView *>
Lektra::splitsToMove(const QList<int> &indices) const noexcept
{
    QList<DocumentView *> views;
    for (int index : indices)
        if (DocumentContainer *container = m_tab_widget->container(index))
            views += container->getAllViews().mid(1);
    return views;
}

// For each tab with splits, keeps its first view in place and moves every other
// split into a tab of its own (at the same page). Returns how many were moved,
// or -1 if the user cancelled.
int
Lektra::splitTabsIntoTabs(const QList<int> &indices) noexcept
{
    if (!confirmClose(splitsToMove(indices)))
        return -1;

    m_tab_widget->tabBar()->clearTabSelection();
    int moved = 0;
    for (int index : indices)
    {
        DocumentContainer *container = m_tab_widget->container(index);
        if (!container || container->getViewCount() < 2)
            continue;

        const QList<DocumentView *> views = container->getAllViews();
        for (int i = 1; i < views.size(); ++i)
            if (views.at(i)->detachToTab(false))
                ++moved;
    }
    return moved;
}

// The same, but every other split gets a window of its own.
int
Lektra::splitTabsToWindows(const QList<int> &indices) noexcept
{
    if (!confirmClose(splitsToMove(indices)))
        return -1;

    m_tab_widget->tabBar()->clearTabSelection();
    int moved = 0;
    for (int index : indices)
    {
        DocumentContainer *container = m_tab_widget->container(index);
        if (!container || container->getViewCount() < 2)
            continue;

        const QList<DocumentView *> views = container->getAllViews();
        for (int i = 1; i < views.size(); ++i)
            if (views.at(i)->detachToWindow(false))
                ++moved;
    }
    return moved;
}

void
Lektra::moveTabsToNewWindow(const QList<int> &indices) noexcept
{
    // Before reading the paths: saving can move a document to a new file
    if (!confirmCloseTabs(indices))
        return;

    const QStringList paths = tabFilePaths(indices);
    if (paths.isEmpty())
        return;

    // --new-window: without it, single-instance mode hands the files back to
    // this window.
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                 QStringList{QStringLiteral("--new-window")}
                                     + paths))
    {
        showMessage(tr("Failed to open tabs in new window"));
        return;
    }
    closeTabsNow(indices);
}

void
Lektra::renameTab(int index, const QString &title) noexcept
{
    if (!m_tab_widget || !validTabIndex(index))
        return;

    TabBar *bar = m_tab_widget->tabBar();
    if (!title.trimmed().isEmpty())
    {
        bar->setCustomTitle(index, title.trimmed());
        return;
    }

    // Empty title: go back to the file name.
    bar->clearCustomTitle(index);
    if (DocumentContainer *container = m_tab_widget->container(index))
        if (DocumentView *view = container->view())
            bar->setTabText(index, m_config.tabs.full_path ? view->filePath()
                                                           : view->fileName());
}

void
Lektra::syncTabSplits(DocumentContainer *container) noexcept
{
    if (!m_tab_widget || !container)
        return;
    const int index = m_tab_widget->indexOf(container);
    if (index < 0)
        return;
    m_tab_widget->tabBar()->set_split_count(index, container->getViewCount());
    syncTabModified(container);
}

void
Lektra::syncTabModified(DocumentContainer *container) noexcept
{
    if (!m_tab_widget || !container)
        return;
    const int index = m_tab_widget->indexOf(container);
    if (index < 0)
        return;
    const QList<DocumentView *> views = container->getAllViews();
    m_tab_widget->tabBar()->setTabModified(
        index, std::any_of(views.begin(), views.end(),
                           [](DocumentView *view)
    { return view->isModified(); }));
}

void
Lektra::initTabConnections(DocumentView *docwidget) noexcept
{
    const auto showOpened = [this](DocumentView *doc)
    {
        // Only update the statusbar if this view is the currently active
        // one. If it's a background split, don't clobber the active view's
        // info.
        if (m_doc == doc)
        {
            updateStatusbar();
            updateUiEnabledState();
            updateWindowTitle();
        }

        // Also drive the tab title, which suffers the same timing problem.
        // The tab need not be the current one.
        DocumentContainer *container = doc->container();
        const int index
            = container && container->view() == doc
                  ? m_tab_widget->indexOf(container)
                  : -1;
        if (index != -1)
        {
            m_tab_widget->tabBar()->setTabText(
                index,
                m_config.tabs.full_path ? doc->filePath() : doc->fileName());
            // Clear any red left over from a previous failed open in
            // this same tab (e.g. retried with a different file).
            m_tab_widget->tabBar()->setTabFailed(index, false);
        }
    };
    // Early too, or the status bar would grow and move the page
    connect(docwidget, &DocumentView::openFileStarted, this, showOpened);
    connect(docwidget, &DocumentView::openFileFinished, this, showOpened);

    connect(docwidget, &DocumentView::modifiedChanged, this,
            [this, docwidget](bool)
    {
        updateUiEnabledState();
        syncTabModified(docwidget->container());
        if (m_doc == docwidget)
            updateWindowTitle();
    });

    connect(docwidget, &DocumentView::historyChanged, this, [this, docwidget]()
    {
        if (m_doc == docwidget)
            updateHistoryNavigationActions();
    });

    connect(docwidget, &DocumentView::openFileFailed, this,
            [this](DocumentView *doc)
    {
        const bool wasCurrentView    = (m_doc == doc);
        DocumentContainer *container = doc->container();
        if (!container)
            return;

        // Capture before CloseFile() — Model::close() clears the filepath,
        // and the tab title below still needs to show what failed to open.
        const QString failedTitle
            = m_config.tabs.full_path ? doc->filePath() : doc->fileName();

        // If this is the only view in the container, keep the tab open
        // (rather than closing it) so the failure is visible/identifiable
        // instead of silently vanishing — its title turns red and shows
        // the filename that failed to load. A failed view inside a split
        // still gets closed, since the split's other pane(s) may still
        // have a perfectly good document open.
        doc->CloseFile();

        if (container->getViewCount() <= 1)
        {
            const int tabIndex = m_tab_widget->indexOf(container);
            if (tabIndex != -1)
            {
                m_tab_widget->tabBar()->setTabText(tabIndex, failedTitle);
                m_tab_widget->tabBar()->setTabFailed(tabIndex, true);
            }
        }
        else
        {
            container->closeView(doc);
        }

        // Update UI state if this was the current view
        if (wasCurrentView)
        {
            updateStatusbar();
            updateUiEnabledState();
        }
    });

    connect(docwidget, &DocumentView::currentPageChanged, this,
            [this, docwidget](int pageno)
    {
        if (m_doc == docwidget)
            m_statusbar->setPageNo(pageno);
    });

    connect(docwidget, &DocumentView::zoomChanged, this,
            [this, docwidget](double zoom)
    {
        if (m_doc == docwidget)
            m_statusbar->setZoom(zoom);
    });

    connect(docwidget, &DocumentView::requestFocus, this,
            [this](DocumentView *view)
    {
        if (m_doc == view)
            return;

#ifndef NDEBUG
        qDebug()
            << "DocumentView requested focus, setting current document view"
            << view;
#endif
        setCurrentDocumentView(view);
    });

    // Connect undo stack signals to update undo/redo menu actions
    QUndoStack *undoStack = docwidget->model()->undoStack();
    connect(undoStack, &QUndoStack::canUndoChanged, this,
            [this, docwidget](bool canUndo)
    {
        if (m_doc == docwidget)
            m_actionUndo->setEnabled(canUndo);
    });
    connect(undoStack, &QUndoStack::canRedoChanged, this,
            [this, docwidget](bool canRedo)
    {
        if (m_doc == docwidget)
            m_actionRedo->setEnabled(canRedo);
    });

    // The bars are shared by all views, and show the current one. A view that
    // becomes it is shown by updateStatusbar() and updateSearchBar().
    const auto ifCurrent = [this, docwidget](auto *bar, auto method)
    {
        return [this, docwidget, bar, method](const auto &...args)
        {
            if (m_doc == docwidget)
                (bar->*method)(args...);
        };
    };

    connect(docwidget, &DocumentView::fileNameChanged, this,
            ifCurrent(this, &Lektra::handleFileNameChanged));

    // The tab need not be the current one. Without a document its title says
    // why, so leave that.
    connect(docwidget, &DocumentView::fileNameChanged, this, [this, docwidget]()
    {
        DocumentContainer *container = docwidget->container();
        const int index = container && container->view() == docwidget
                              ? m_tab_widget->indexOf(container)
                              : -1;
        if (index != -1 && !docwidget->filePath().isEmpty())
            m_tab_widget->tabBar()->setTabText(
                index, m_config.tabs.full_path ? docwidget->filePath()
                                               : docwidget->fileName());
    });

    connect(docwidget, &DocumentView::statusbarNameChanged, this,
            ifCurrent(m_statusbar, &Statusbar::setFilePath));

    connect(docwidget, &DocumentView::pageChanged, this,
            ifCurrent(m_statusbar, &Statusbar::setPageNo));

    connect(docwidget, &DocumentView::totalPageCountChanged, this,
            ifCurrent(m_statusbar, &Statusbar::setTotalPageCount));

    connect(docwidget, &DocumentView::highlightColorChanged, this,
            ifCurrent(m_statusbar, &Statusbar::setHighlightColor));

    connect(docwidget, &DocumentView::selectionModeChanged, this,
            ifCurrent(m_statusbar, &Statusbar::setMode));

    connect(docwidget, &DocumentView::regionPromptChanged, this,
            &Lektra::updatePrompt);

    connect(docwidget, &DocumentView::narrowModeChanged, this,
            ifCurrent(m_statusbar, &Statusbar::setNarrowMode));

    connect(docwidget, &DocumentView::narrowPageRangeChanged, this,
            ifCurrent(m_statusbar, &Statusbar::setPageRangeInfo));

    connect(docwidget, &DocumentView::searchBarSpinnerShow, this,
            ifCurrent(m_search_bar, &SearchBar::showSpinner));

    connect(docwidget, &DocumentView::searchTermChanged, this,
            ifCurrent(m_search_bar, &SearchBar::setTerm));

    connect(docwidget, &DocumentView::searchCountChanged, this,
            ifCurrent(m_search_bar, &SearchBar::setSearchCount));

    connect(docwidget, &DocumentView::searchIndexChanged, this,
            ifCurrent(m_search_bar, &SearchBar::setSearchIndex));

    connect(docwidget, &DocumentView::searchClearRequested, this,
            [this, docwidget]()
    {
        if (m_doc == docwidget)
            m_search_bar->clearSearch();
    });

    connect(docwidget, &DocumentView::clipboardContentChanged, this,
            [&](const QString &text) { m_clipboard->setText(text); });

    connect(docwidget, &DocumentView::autoResizeActionUpdate, this,
            [this, docwidget](bool state)
    {
        if (m_doc == docwidget)
            m_actionAutoresize->setChecked(state);
    });

    connect(docwidget, &DocumentView::insertToDBRequested, this,
            &Lektra::insertFileToDB);

    connect(docwidget, &DocumentView::ctrlLinkClickRequested, this,
            &Lektra::handleCtrlLinkClickRequested);

    connect(docwidget, &DocumentView::linkPreviewRequested, this,
            &Lektra::handleLinkPreviewRequested);

    connect(docwidget, &DocumentView::linkOpenInNewTabRequested, this,
            &Lektra::handleLinkOpenInNewTab);

    connect(docwidget, &DocumentView::linkOpenVSplitRequested, this,
            &Lektra::handleLinkOpenVSplit);

    connect(docwidget, &DocumentView::linkOpenHSplitRequested, this,
            &Lektra::handleLinkOpenHSplit);

    connect(docwidget, &DocumentView::externalLinkRequested, this,
            &Lektra::handleExternalLinkRequested);
}

void
Lektra::Tab_first() noexcept
{
    if (m_tab_widget->count() != 0)
    {
        m_tab_widget->setCurrentIndex(0);
    }
}

void
Lektra::Tab_last() noexcept
{
    int count = m_tab_widget->count();
    if (count != 0)
    {
        m_tab_widget->setCurrentIndex(count - 1);
    }
}

void
Lektra::Tab_next() noexcept
{
    int count        = m_tab_widget->count();
    int currentIndex = m_tab_widget->currentIndex();
    if (count != 0 && currentIndex < count)
    {
        m_tab_widget->setCurrentIndex(currentIndex + 1);
    }
}

void
Lektra::Tab_prev() noexcept
{
    int count        = m_tab_widget->count();
    int currentIndex = m_tab_widget->currentIndex();
    if (count != 0 && currentIndex > 0)
    {
        m_tab_widget->setCurrentIndex(currentIndex - 1);
    }
}

// Go to the tab at nth position specified by `tabno` (1-based index)
void
Lektra::Tab_goto(int index) noexcept
{
    if (index == -1)
    {
        index = QInputDialog::getInt(this, tr("Go to Tab"),
                                     tr("Enter tab number: "), 1, 1,
                                     m_tab_widget->count());
    }

    if (index >= 1 && index <= m_tab_widget->count())
        m_tab_widget->setCurrentIndex(index - 1);
    else
        showMessage(tr("Invalid Tab Number"));
}

// Lists the tabs of this window, to switch to one of them.
void
Lektra::Show_tabs_picker() noexcept
{
    if (m_tab_widget->count() == 0)
    {
        showMessage(tr("No tabs are open"));
        return;
    }

    if (!m_tabs_picker)
    {
        m_tabs_picker = new TabsPicker(m_config.picker, this);
        m_tabs_picker->setKeybindings(m_picker_keybinds);
        connect(m_tabs_picker, &TabsPicker::tabRequested, this,
                [this](QWidget *page)
        {
            const int index = m_tab_widget->indexOf(page);
            if (index < 0)
                return;
            m_tab_widget->setCurrentIndex(index);
            // Else the picker gives the focus back to what had it before,
            // which may be the tab bar. A view is disabled while its file
            // loads and cannot take it, but the page around it can. (`page`
            // was replaced if the tab is loaded only now.)
            if (m_doc && m_doc->isEnabled())
                m_doc->setFocus();
            else if (QWidget *current = m_tab_widget->widget(index))
                current->setFocus();
        });
    }

    QList<TabsPicker::Tab> tabs;
    tabs.reserve(m_tab_widget->count());
    for (int i = 0; i < m_tab_widget->count(); ++i)
    {
        TabsPicker::Tab tab;
        tab.page    = m_tab_widget->widget(i);
        tab.title   = m_tab_widget->tabText(i);
        tab.renamed = m_tab_widget->tabBar()->hasCustomTitle(i);
        handleTabFilesRequested(i, &tab.files);
        tabs.append(std::move(tab));
    }

    m_tabs_picker->setTabs(std::move(tabs));
    m_tabs_picker->launch();
    m_tabs_picker->selectTab(m_tab_widget->currentIndex());
}

void
Lektra::Tab_close(int tabno) noexcept
{
    int indexToClose = (tabno == -1) ? m_tab_widget->currentIndex() : tabno;

    if (!validTabIndex(indexToClose))
        return;

    DocumentContainer *container = m_tab_widget->container(indexToClose);
    if (!container)
        return;

    if (!confirmCloseTabs({indexToClose}))
        return;

    rememberTabPages(indexToClose);

    // Close the tab (this will delete the container and all views)
    m_tab_widget->removeTab(indexToClose);

    if (m_tab_widget->count() > 0)
    {
        int currentIndex = m_tab_widget->currentIndex();
        DocumentContainer *currentContainer
            = m_tab_widget->container(currentIndex);
        if (currentContainer)
        {
            setCurrentDocumentView(currentContainer->view());
        }
    }
    else
        setCurrentDocumentView(nullptr);

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnTabRemoved, &indexToClose);
#endif

    // (Unless a script has just opened another one)
    if (m_tab_widget->count() == 0 && m_config.behavior.close_on_last_tab)
        close();

    updateUiEnabledState();
}

void
Lektra::TabMoveRight() noexcept
{
    QTabBar *bar = m_tab_widget->tabBar();
    const int n  = bar->count();
    if (n <= 1)
        return;

    const int i = bar->currentIndex();
    if (i < 0 || i == n - 1)
        return;

    bar->moveTab(i, i + 1);
}

void
Lektra::TabMoveLeft() noexcept
{
    QTabBar *bar = m_tab_widget->tabBar();
    const int n  = bar->count();
    if (n <= 1)
        return;

    const int i = bar->currentIndex();
    if (i == 0)
        return;

    bar->moveTab(i, i - 1);
}

void
Lektra::TabsCloseLeft() noexcept
{
    const int currentIndex = m_tab_widget->currentIndex();
    if (currentIndex <= 0)
        return;

    QList<int> indices;
    for (int i = currentIndex - 1; i >= 0; --i)
        indices << i;
    closeTabs(indices);
}

void
Lektra::TabsCloseRight(int index) noexcept
{
    if (index < 0)
        index = m_tab_widget->currentIndex();
    const int ntabs = m_tab_widget->count();

    if (index < 0 || index >= ntabs - 1)
        return;

    QList<int> indices;
    for (int i = ntabs - 1; i > index; --i)
        indices << i;
    closeTabs(indices);
}

void
Lektra::TabsCloseOthers(int index) noexcept
{
    if (index < 0)
        index = m_tab_widget->currentIndex();
    if (!validTabIndex(index))
        return;

    const int ntabs = m_tab_widget->count();

    QList<int> indices;
    for (int i = ntabs - 1; i >= 0; --i)
        if (i != index)
            indices << i;
    closeTabs(indices);
}

DocumentView *
Lektra::splitHelper(DocumentView::Id id, Qt::Orientation orientation) noexcept
{
    int currentTabIndex = m_tab_widget->currentIndex();
    if (!validTabIndex(currentTabIndex))
        return nullptr;

    DocumentContainer *container = m_tab_widget->container(currentTabIndex);
    if (!container)
        return nullptr;

    DocumentView *targetView = nullptr;
    if (id == -1)
        targetView = container->view();
    else
        targetView = container->get_child_view_by_id(id);
    if (!targetView)
        return nullptr;

    // Perform vertical split (top/bottom)
    container->split(targetView, orientation);
    m_tab_widget->tabBar()->set_split_count(currentTabIndex,
                                            container->getViewCount());
    return targetView;
}

DocumentView *
Lektra::VSplit(DocumentView::Id id) noexcept
{
    return splitHelper(id, Qt::Horizontal);
}

DocumentView *
Lektra::HSplit(DocumentView::Id id) noexcept
{
    return splitHelper(id, Qt::Vertical);
}

// Closes all splits except the current one in the current tab. If there is
// only one split, does nothing.
void
Lektra::Close_other_splits() noexcept
{
    const int currentTabIndex = m_tab_widget->currentIndex();
    if (!validTabIndex(currentTabIndex))
        return;

    DocumentContainer *container = m_tab_widget->container(currentTabIndex);
    if (!container)
        return;

    DocumentView *currentView = container->view();
    if (!currentView)
        return;

    QList<DocumentView *> others = container->getAllViews();
    others.removeAll(currentView);
    if (!confirmClose(others))
        return;

    container->close_other_views(currentView);
    m_tab_widget->tabBar()->set_split_count(currentTabIndex,
                                            container->getViewCount());
}

void
Lektra::ToggleSplitMaximize() noexcept
{
    const int currentTabIndex = m_tab_widget->currentIndex();
    if (!validTabIndex(currentTabIndex))
        return;

    DocumentContainer *container = m_tab_widget->container(currentTabIndex);
    if (!container)
        return;

    container->toggleMaximizeSplit();
}

void
Lektra::Close_split() noexcept
{
    const int currentTabIndex = m_tab_widget->currentIndex();
    if (!validTabIndex(currentTabIndex))
        return;

    DocumentContainer *container = m_tab_widget->container(currentTabIndex);
    if (!container)
        return;

    // Don't close if it's the only view
    if (container->getViewCount() <= 1)
        return;

    DocumentView *currentView = container->view();
    if (!currentView)
        return;

    if (!confirmClose({currentView}))
        return;

    container->closeView(currentView);

    m_tab_widget->tabBar()->set_split_count(currentTabIndex,
                                            container->getViewCount());
    m_tab_widget->tabBar()->setTabText(
        currentTabIndex,
        m_config.tabs.full_path ? m_doc->filePath() : m_doc->fileName());
}

int
Lektra::insertNewTab(QWidget *page, const QString &title) noexcept
{
    if (m_tab_insert_index >= 0)
    {
        const int at = std::min(m_tab_insert_index, m_tab_widget->count());
        m_tab_insert_index = -1;
        return m_tab_widget->insertTab(at, page, title);
    }

    using OP = Config::Tabs::OpenPosition;
    switch (m_config.tabs.open_position)
    {
        case OP::Start:
            return m_tab_widget->insertTab(0, page, title);
        case OP::AfterCurrent:
        {
            // If there is no current tab (fresh window), fall through to
            // End so we don't insert at -1 or 0 unexpectedly.
            const int cur = m_tab_widget->currentIndex();
            if (cur < 0)
                return m_tab_widget->addTab(page, title);
            return m_tab_widget->insertTab(cur + 1, page, title);
        }
        case OP::End:
        default:
            return m_tab_widget->addTab(page, title);
    }
}

void
Lektra::centerMouseInDocumentView(DocumentView *view) noexcept
{
    if (!view)
        return;

    DocumentView *safeView = view;

    QTimer::singleShot(0, view, [safeView]()
    {
        if (!safeView)
            return;

        const QPoint center = safeView->mapToGlobal(safeView->rect().center());

        QCursor::setPos(center);
    });
}

void
Lektra::Focus_split_up() noexcept
{
    focusSplitHelper(DocumentContainer::Direction::Up);
}

void
Lektra::Focus_split_down() noexcept
{
    focusSplitHelper(DocumentContainer::Direction::Down);
}

void
Lektra::Focus_split_left() noexcept
{
    focusSplitHelper(DocumentContainer::Direction::Left);
}

void
Lektra::Focus_split_right() noexcept
{
    focusSplitHelper(DocumentContainer::Direction::Right);
}

void
Lektra::focusSplitHelper(DocumentContainer::Direction direction) noexcept
{
    const int currentTabIndex = m_tab_widget->currentIndex();
    if (!validTabIndex(currentTabIndex))
        return;

    DocumentContainer *container = m_tab_widget->container(currentTabIndex);
    if (!container)
        return;

    container->focusSplit(direction);

    if (m_config.split.mouse_follows_focus)
        if (auto *view = container->view())
            centerMouseInDocumentView(view);
}

void
Lektra::restoreSplitNode(DocumentContainer *container, DocumentView *targetView,
                         const QJsonObject &node,
                         const CallbackFn &callback) noexcept
{
    const QString type = node["type"].toString();

    if (type == "view")
    {
        const QString path = node["file_path"].toString();
        const int page     = node["current_page"].toInt();
        const double zoom  = node["zoom"].toDouble();
        const int fitMode  = node["fit_mode"].toInt();
        const bool invert  = node["invert_color"].toBool();

        // False positive: the lambda owns nothing; the analyzer loses track
        // of a DocumentView created on a path it cannot follow.
        // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks)
        auto applyState
            = [this, page, zoom, fitMode, invert, callback](DocumentView *doc)
        {
            doc->setFitMode(static_cast<DocumentView::FitMode>(fitMode));
            doc->setZoom(zoom);
            doc->GotoPage(page - 1);
            if (invert)
                doc->setInvertColor(true);
            if (callback)
                callback(this);
        };

        if (path.isEmpty())
        {
            if (callback)
                callback(this);
            return;
        }

        // Saved before the file was loaded: nothing to apply
        if (!node.contains("zoom") && !targetView->filePath().isEmpty())
        {
            if (callback)
                callback(this);
            return;
        }

        // If this view already has the right file loaded, just apply state
        if (targetView->filePath() == path)
        {
            applyState(targetView);
            return;
        }

        // No existence pre-check — openAsync() below fails cleanly and the
        // view shows the failure itself if the saved path is gone.
        targetView->openAsync(path);

        connect(targetView, &DocumentView::openFileFinished, this,
                [applyState](DocumentView *doc, Model::FileType)
        { applyState(doc); }, Qt::SingleShotConnection);

        return;
    }

    if (type == "splitter")
    {
        const QJsonArray children = node["children"].toArray();
        const Qt::Orientation orient
            = static_cast<Qt::Orientation>(node["orientation"].toInt());
        const QJsonArray sizesArray = node["sizes"].toArray();

        if (children.isEmpty())
        {
            if (callback)
                callback(this);
            return;
        }

        // Build the full splitter structure FIRST (synchronously),
        // then fill each pane asynchronously
        QList<DocumentView *> panes;
        panes.append(targetView);

        for (int i = 1; i < children.size(); ++i)
        {
            // splitEmpty creates the pane without opening any file
            // so there's no async conflict
            DocumentView *newPane = container->splitEmpty(targetView, orient);
            if (newPane)
                panes.append(newPane);
        }

        // Apply saved sizes immediately after structure is built
        QSplitter *splitter
            = qobject_cast<QSplitter *>(targetView->parentWidget());
        if (splitter)
        {
            QList<int> sizes;
            for (const auto &s : sizesArray)
                sizes << s.toInt();
            if (sizes.size() == splitter->count())
                splitter->setSizes(sizes);
        }

        // Now fill each pane asynchronously — they're all independent
        // so we don't need to chain them, just count completions
        auto remaining = std::make_shared<int>(panes.size());

        for (int i = 0; i < panes.size() && i < children.size(); ++i)
        {
            const QJsonObject child = children[i].toObject();
            DocumentView *pane      = panes[i];

            restoreSplitNode(container, pane, child,
                             [remaining, callback](void *l)
            {
                --(*remaining);
                if (*remaining == 0 && callback)
                    callback(l);
            });
        }
    }
}

// Searches for an open DocumentView with the given file path and returns it
// if found, otherwise returns nullptr
DocumentView *
Lektra::findOpenView(const QString &path) const noexcept
{
    for (int i = 0; i < m_tab_widget->count(); ++i)
    {
        DocumentContainer *container = m_tab_widget->container(i);
        if (!container)
            continue;
        for (DocumentView *view : container->getAllViews())
            if (view->filePath() == path)
                return view;
    }
    return nullptr;
}

void
Lektra::handleCtrlLinkClickRequested(DocumentView *view,
                                     const BrowseLinkItem *linkItem) noexcept
{
    // Only handle internal links in a split — external links open
    // in browser as usual
    if (!view || !linkItem)
        return;

    if (!linkItem->isInternal())
    {
        if (!linkItem->link().isEmpty())
            QDesktopServices::openUrl(QUrl(linkItem->URI()));
        return;
    }

    // Create the location target data (copy values, not pointers)
    PageLocation target{linkItem->gotoPageNo(), linkItem->location().x,
                        linkItem->location().y};

    if (std::isnan(target.x))
        target.x = 0;
    if (std::isnan(target.y))
        target.y = 0;

    openPortalAt(view, target);
}

// Shows `target` in the portal of `view`, creating the portal if needed.
// Null for a portal view, or when the portal could not be created.
DocumentView *
Lektra::openPortalAt(DocumentView *view, PageLocation target) noexcept
{
    if (!view || view->is_portal())
        return nullptr;

    if (auto portal = view->portal())
    {
        portal->GotoLocation(target);
        return portal;
    }

    DocumentView *newView = create_portal(view, view->filePath());
    if (!newView)
        return nullptr;

    // Fix for jump marker event loop not executing
    connect(newView, &DocumentView::openFileFinished, this,
            [newView, target](DocumentView *, Model::FileType)
    {
        QTimer::singleShot(0, newView, [newView, target]()
        { newView->GotoLocation(target); });
    }, Qt::SingleShotConnection);
    return newView;
}

void
Lektra::closePortal(DocumentView *view) noexcept
{
    if (!view)
        return;
    // From the portal itself, close the portal of its source
    DocumentView *portal = view->is_portal() ? view : view->portal();
    if (!portal)
        return;
    if (DocumentContainer *container = portal->container();
        container && confirmClose({portal}))
        container->closeView(portal);
}

void
Lektra::handleLinkPreviewRequested(DocumentView *view,
                                   const BrowseLinkItem *linkItem) noexcept
{
    if (!view || !linkItem)
        return;

    if (!linkItem->isInternal())
    {
        if (!linkItem->link().isEmpty())
            QDesktopServices::openUrl(QUrl(linkItem->URI()));
        return;
    }

    PageLocation target{linkItem->gotoPageNo(), linkItem->location().x,
                        linkItem->location().y};
    if (std::isnan(target.x))
        target.x = 0;
    if (std::isnan(target.y))
        target.y = 0;

    showPreviewAt(view, target);
}

void
Lektra::showPreviewAt(DocumentView *view, PageLocation target) noexcept
{
    if (!view)
        return;

    // Create overlay + preview once, reuse after
    if (!m_preview_overlay)
    {
        // Full-window overlay with semi-transparent background
        m_preview_overlay = new QWidget(this);
        m_preview_overlay->setAttribute(Qt::WA_StyledBackground, true);
        m_preview_overlay->setStyleSheet("background: rgba(0, 0, 0, 50);");

        // Inner container for the actual preview content
        auto *innerContainer = new QWidget(m_preview_overlay);
        innerContainer->setObjectName("linkPreviewInner");
        innerContainer->setAttribute(Qt::WA_StyledBackground, true);
        innerContainer->setStyleSheet(
            QString("background: rgba(0, 0, 0, 50); border-radius: %1px;")
                .arg(m_config.preview.border_radius));

        m_preview_view = new DocumentView(m_config, m_dpr, innerContainer);

        auto *innerLayout = new QVBoxLayout(innerContainer);
        innerLayout->setContentsMargins(2, 2, 2, 2);
        innerLayout->addWidget(m_preview_view);

        // Center the inner container within the overlay
        auto *overlayLayout = new QGridLayout(m_preview_overlay);
        overlayLayout->setContentsMargins(0, 0, 0, 0);
        overlayLayout->addWidget(innerContainer, 0, 0, Qt::AlignCenter);

        // Close when clicking on the overlay background (outside inner
        // container)
        m_preview_overlay->installEventFilter(this);
    }

    // Resize overlay to fill window, inner container sized proportionally
    m_preview_overlay->resize(size());
    m_preview_overlay->move(0, 0);

    QWidget *innerContainer
        = m_preview_overlay->findChild<QWidget *>("linkPreviewInner");
    if (innerContainer)
    {
        const QSize innerSize(width() * m_config.preview.size_ratio[0],
                              height() * m_config.preview.size_ratio[1]);
        innerContainer->setFixedSize(innerSize);
    }

    m_preview_overlay->raise();
    m_preview_overlay->show();

    auto navigateTo = [this, target](float zoom)
    {
        m_preview_view->setZoom(zoom);
        m_preview_view->GotoLocation(target);
    };

    if (m_preview_view->filePath() != view->filePath())
    {
        // Capture the zoom by value at connect time — m_doc can change tab
        // (and therefore zoom) between open kick-off and openFileFinished.
        // Also give the inner singleShot `this` as its receiver so a Lektra
        // destroyed before the timer fires cancels the call instead of
        // dereferencing a dead pointer.
        const float zoom = m_doc ? m_doc->zoom() : 1.0f;
        connect(m_preview_view, &DocumentView::openFileFinished, this,
                [this, navigateTo, zoom](DocumentView *, Model::FileType)
        {
            QTimer::singleShot(0, this,
                               [navigateTo, zoom]() { navigateTo(zoom); });
        }, Qt::SingleShotConnection);
        m_preview_view->openAsync(view->filePath());
    }
    else
    {
        navigateTo(m_doc ? m_doc->zoom() : 1.0f);
    }
}

void
Lektra::handleLinkOpenInNewTab(DocumentView *view,
                               const BrowseLinkItem *linkItem) noexcept
{
    if (!view || !linkItem || !linkItem->isInternal())
        return;

    PageLocation target{linkItem->gotoPageNo(), linkItem->location().x,
                        linkItem->location().y};
    if (std::isnan(target.x))
        target.x = 0;
    if (std::isnan(target.y))
        target.y = 0;

    DocumentView *newView = OpenFileInNewTab(view->filePath());
    if (!newView)
        return;
    newView->disableEarlyFirstPage();

    connect(newView, &DocumentView::openFileFinished, this,
            [newView, target](DocumentView *, Model::FileType)
    {
        QTimer::singleShot(0, newView, [newView, target]()
        { newView->GotoLocation(target); });
    }, Qt::SingleShotConnection);
}

void
Lektra::handleLinkOpenVSplit(DocumentView *view,
                             const BrowseLinkItem *linkItem) noexcept
{
    if (!view || !linkItem || !linkItem->isInternal())
        return;

    PageLocation target{linkItem->gotoPageNo(), linkItem->location().x,
                        linkItem->location().y};
    if (std::isnan(target.x))
        target.x = 0;
    if (std::isnan(target.y))
        target.y = 0;

    DocumentView *newView = OpenFileVSplit(view->filePath());
    if (!newView)
        return;

    connect(newView, &DocumentView::openFileFinished, this,
            [newView, target](DocumentView *, Model::FileType)
    {
        QTimer::singleShot(0, newView, [newView, target]()
        { newView->GotoLocation(target); });
    }, Qt::SingleShotConnection);
}

void
Lektra::handleLinkOpenHSplit(DocumentView *view,
                             const BrowseLinkItem *linkItem) noexcept
{
    if (!view || !linkItem || !linkItem->isInternal())
        return;

    PageLocation target{linkItem->gotoPageNo(), linkItem->location().x,
                        linkItem->location().y};
    if (std::isnan(target.x))
        target.x = 0;
    if (std::isnan(target.y))
        target.y = 0;

    DocumentView *newView = OpenFileHSplit(view->filePath());
    if (!newView)
        return;

    connect(newView, &DocumentView::openFileFinished, this,
            [newView, target](DocumentView *, Model::FileType)
    {
        QTimer::singleShot(0, newView, [newView, target]()
        { newView->GotoLocation(target); });
    }, Qt::SingleShotConnection);
}

void
Lektra::handleExternalLinkRequested(const QString &uri) noexcept
{
    const QUrl url(uri);
    if (url.isLocalFile())
    {
        const QString path = url.toLocalFile();
        if (QFileInfo::exists(path)
            && Model::getFileTypeForPath(path) != Model::FileType::NONE)
        {
            OpenFilesInNewTab({path});
            return;
        }
    }

    QDesktopServices::openUrl(url);
}

/*
 * NOTE: This is problematic to move into the DocumentView class (because
 * the splitting related stuff are here and in the future we have to
 * implement smart splitting, so it's better to leave this here)
 */
// Helper function for quickly creating portals
// DocumentView *
DocumentView *
Lektra::create_portal(DocumentView *sourceView,
                      const QString &filePath) noexcept
{
    if (sourceView->portal() || sourceView->is_portal())
        return nullptr;

    const QString target
        = filePath.isEmpty() ? sourceView->filePath() : filePath;

    bool useHSplit = false;
    if (m_config.portal.split.compare("horizontal", Qt::CaseInsensitive) == 0)
        useHSplit = true;
    else if (m_config.portal.split.compare("smart", Qt::CaseInsensitive) == 0)
        useHSplit = sourceView->height() > sourceView->width();

    DocumentView *newView
        = useHSplit ? OpenFileHSplit(target) : OpenFileVSplit(target);
    if (!newView)
        return nullptr;

    sourceView->setPortal(newView);
    m_statusbar->setPortalMode(true);

    auto pair = std::make_shared<PortalPair>(sourceView, newView);

    connect(sourceView, &QObject::destroyed, this, [this, pair]()
    {
        pair->source = nullptr;
        if (pair->portal)
        {
            if (m_config.portal.respect_parent)
            {
                // This runs after the source is gone, possibly while its
                // container is being destroyed (window/tab close). The raw
                // container() pointer may dangle, so look the container up
                // through the live parent chain instead: a container that
                // is mid-destruction no longer casts.
                DocumentContainer *container = nullptr;
                for (QObject *o = pair->portal->parent(); o && !container;
                     o          = o->parent())
                    container = qobject_cast<DocumentContainer *>(o);
                if (container)
                    container->closeView(pair->portal);
            }
            else
            {
                pair->portal->graphicsView()->setPortal(false);
                pair->portal->clear_source();
            }
        }
    }, Qt::SingleShotConnection);

    connect(newView, &QObject::destroyed, this, [this, pair]()
    {
        pair->portal = nullptr;
        if (pair->source)
        {
            // The portal is already destroyed; don't touch it.
            pair->source->forgetPortal();
            m_statusbar->setPortalMode(false);
        }
    }, Qt::SingleShotConnection);

    return newView;
}

DocumentView *
Lektra::get_view_by_id(const DocumentView::Id id) const noexcept
{
    for (int i = 0; i < m_tab_widget->count(); ++i)
    {
        DocumentContainer *container = m_tab_widget->container(i);
        if (!container)
            continue;

        DocumentView *view = container->view();

        if (view->id() == id)
            return view;

        DocumentView *child_view = container->get_child_view_by_id(id);

        if (child_view)
            return child_view;
    }

    return nullptr;
}

// Focus the portal view in the current tab, if it exists. Else create one
void
Lektra::Create_or_focus_portal() noexcept
{
    if (!m_doc)
        return;

    int currentTabIndex = m_tab_widget->currentIndex();
    if (!validTabIndex(currentTabIndex))
        return;

    if (DocumentView *portal = m_doc->portal())
    {
        DocumentContainer *p_container = portal->container();
        if (p_container)
            p_container->focusView(portal);
    }
    else
    {
        create_portal(m_doc, m_doc->filePath());
    }
}
