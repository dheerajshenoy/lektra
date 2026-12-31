#include "StdinFile.hpp"
#include "DocumentContainer.hpp"

#include "ThumbnailView.hpp"
#include "ViewPickOverlay.hpp"
#include "utils.hpp"

#include <QEvent>
#include <QJsonArray>
#include <QScrollBar>
#include <QSplitter>
#include <QTimer>
#include <qnamespace.h>
#include <qtextcursor.h>

DocumentContainer::DocumentContainer(DocumentView *initialView, QWidget *parent)
    : QWidget(parent)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
    m_layout->addWidget(initialView);

    m_current_view = initialView;
    initialView->setContainer(this);

    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

DocumentView *
DocumentContainer::split(DocumentView *view, Qt::Orientation orientation,
                         const QString &filePath) noexcept
{
    if (!view || view->filePath().isEmpty())
        return nullptr;

    if (m_maximized)
    {
        for (auto *v : getAllViews())
        {
            v->show();
            v->setSplitMaximized(false);
        }
        m_maximized = false;
    }

    QWidget *currentWidget = nullptr;
    for (int i = 0; i < m_layout->count(); ++i)
    {
        QWidget *widget = m_layout->itemAt(i)->widget();
        if (widget == view
            || (qobject_cast<QSplitter *>(widget)
                && containsView(widget, view)))
        {
            currentWidget = widget;
            break;
        }
    }

    if (!currentWidget)
        return nullptr;

    // Create new view for the split - copy settings from current view
    DocumentView *newView = createViewFromTemplate(view);

    connect(newView, &DocumentView::openFileFinished, this, [view, newView]() {
        // Same place as in the other split, so there is no jump to point out
        newView->GotoLocation(view->CurrentLocation(), false);
    }, Qt::SingleShotConnection);

    newView->openAsync(filePath);

    // If the current widget is the view itself (not in a splitter yet)
    if (currentWidget == view)
    {
        int layoutIndex = m_layout->indexOf(view);

        // Capture the view's current geometry BEFORE it gets reparented.
        // This is the only reliable way to get real pixel dimensions for
        // both orientations without depending on layout-pass ordering.
        QRect viewGeom = view->geometry();

        QSplitter *splitter = new QSplitter(orientation, this);
        splitter->setChildrenCollapsible(false);
        splitter->setHandleWidth(view->globalConfig().split.gap);

        // Reparenting view into splitter removes it from the layout
        splitter->addWidget(view);
        splitter->addWidget(newView);

        m_layout->insertWidget(layoutIndex, splitter);

        // Apply the captured geometry so equalizeStretch sees real dimensions
        splitter->setGeometry(viewGeom);
        equalizeAll(splitter);
    }
    else
    {
        // Current widget is a splitter, need to handle nested splitting
        QSplitter *parentSplitter = qobject_cast<QSplitter *>(currentWidget);
        if (parentSplitter)
        {
            splitInSplitter(parentSplitter, view, newView, orientation);
            equalizeAll(parentSplitter);
        }
    }

    refitViews();

    emit viewCreated(newView);
    focusView(newView);
    newView->setFocus();

    return newView;
}

DocumentView *
DocumentContainer::split(DocumentView *view,
                         Qt::Orientation orientation) noexcept
{
    return split(view, orientation, view->filePath());
}

void
DocumentContainer::splitInSplitter(QSplitter *splitter, DocumentView *view,
                                   DocumentView *newView,
                                   Qt::Orientation orientation) noexcept
{
    if (!splitter || !view || !newView)
        return;

    int viewIndex = -1;
    for (int i = 0; i < splitter->count(); ++i)
    {
        QWidget *widget = splitter->widget(i);
        if (widget == view)
        {
            viewIndex = i;
            break;
        }
        else if (QSplitter *childSplitter = qobject_cast<QSplitter *>(widget))
        {
            if (containsView(childSplitter, view))
            {
                newView->show(); // Ensure the new view is visible before
                                 // recursive split
                splitInSplitter(childSplitter, view, newView, orientation);
                return;
            }
        }
    }

    if (viewIndex == -1)
        return;

    // If the orientations match, just insert the new view
    if (splitter->orientation() == orientation)
    {
        splitter->insertWidget(viewIndex + 1, newView);
    }
    else
    {
        // Orientations differ, need to create a nested splitter
        QWidget *oldWidget = splitter->widget(viewIndex);

        QSplitter *newSplitter = new QSplitter(orientation, this);
        newSplitter->setChildrenCollapsible(false);
        splitter->setHandleWidth(view->globalConfig().split.gap);

        newSplitter->addWidget(oldWidget);
        newSplitter->addWidget(newView);

        // Insert into parent BEFORE equalizing so the splitter inherits
        // real pixel dimensions from the already-laid-out parent
        splitter->insertWidget(viewIndex, newSplitter);
    }

    // Ensure the new view is marked visible so it's included in size calcs
    newView->show();

    // Force the splitter to recalculate its child list before equalizing
    splitter->refresh();
}

bool
DocumentContainer::containsView(QWidget *widget,
                                DocumentView *view) const noexcept
{
    if (widget == view)
        return true;

    QSplitter *splitter = qobject_cast<QSplitter *>(widget);
    if (!splitter)
        return false;

    for (int i = 0; i < splitter->count(); ++i)
    {
        if (containsView(splitter->widget(i), view))
            return true;
    }

    return false;
}

QList<DocumentView *>
DocumentContainer::getAllViews() const noexcept
{
    QList<DocumentView *> views;

    for (int i = 0; i < m_layout->count(); ++i)
    {
        QWidget *widget = m_layout->itemAt(i)->widget();
        collectViews(widget, views);
    }

    return views;
}

void
DocumentContainer::collectViews(QWidget *widget,
                                QList<DocumentView *> &views) const noexcept
{
    if (!widget)
        return;

    if (qobject_cast<ThumbnailView *>(widget))
    {
        return; // never count the thumbnail panel as a regular view
    }
    else if (auto *view = qobject_cast<DocumentView *>(widget))
    {
        views.append(view);
    }
    else if (QSplitter *splitter = qobject_cast<QSplitter *>(widget))
    {
        for (int i = 0; i < splitter->count(); ++i)
        {
            collectViews(splitter->widget(i), views);
        }
    }
}

void
DocumentContainer::closeView(DocumentView *view) noexcept
{
    if (!view)
        return;

    // Don't close if it's the only view
    QList<DocumentView *> allViews = getAllViews();
    if (allViews.count() <= 1)
        return;

    if (m_maximized)
    {
        for (auto *v : allViews)
        {
            v->show();
            v->setSplitMaximized(false);
        }
        m_maximized = false;
    }

    QSplitter *parentSplitter = qobject_cast<QSplitter *>(view->parentWidget());

    if (!parentSplitter)
    {
        // View is directly in the layout - shouldn't happen in normal use
        m_layout->removeWidget(view);
        view->deleteLater();

        if (m_current_view == view)
        {
            QList<DocumentView *> remaining = getAllViews();
            m_current_view = remaining.isEmpty() ? nullptr : remaining.first();
            if (m_current_view)
            {
                m_current_view->setFocus();
                emit currentViewChanged(m_current_view);
            }
        }

        emit viewClosed(view);
        return;
    }

    // Store the index for focus management
    int viewIndex = parentSplitter->indexOf(view);

    view->setParent(nullptr);
    view->deleteLater();

    if (parentSplitter->count() > 0)
        equalizeStretch(parentSplitter);

    // Determine which view to focus next
    DocumentView *nextFocus = nullptr;
    if (parentSplitter->count() > 0)
    {
        // Try to focus the view that was after this one, or the one before
        int nextIndex       = qMin(viewIndex, parentSplitter->count() - 1);
        QWidget *nextWidget = parentSplitter->widget(nextIndex);
        nextFocus           = qobject_cast<DocumentView *>(nextWidget);

        // If it's a splitter, get the first view from it
        if (!nextFocus)
        {
            QList<DocumentView *> views;
            collectViews(nextWidget, views);
            nextFocus = views.isEmpty() ? nullptr : views.first();
        }
    }

    // If splitter now has only one child, replace the splitter with that child
    if (parentSplitter->count() == 1)
    {
        QWidget *remainingWidget = parentSplitter->widget(0);
        QSplitter *grandParent
            = qobject_cast<QSplitter *>(parentSplitter->parentWidget());

        if (grandParent)
        {
            int splitterIndex = grandParent->indexOf(parentSplitter);
            grandParent->insertWidget(splitterIndex, remainingWidget);
            parentSplitter->deleteLater();
        }
        else
        {
            // Parent splitter is directly in the layout
            m_layout->removeWidget(parentSplitter);
            m_layout->addWidget(remainingWidget);
            parentSplitter->deleteLater();
        }
    }

    if (m_current_view == view)
    {
        if (!nextFocus)
        {
            QList<DocumentView *> remaining = getAllViews();
            nextFocus = remaining.isEmpty() ? nullptr : remaining.first();
        }

        m_current_view = nextFocus;
        if (m_current_view)
        {
            m_current_view->setFocus();
            emit currentViewChanged(m_current_view);
        }
    }

    emit viewClosed(view);
}

DocumentView *
DocumentContainer::createViewFromTemplate(DocumentView *templateView) noexcept
{
    if (!templateView)
        return nullptr;

    DocumentView *newView
        = new DocumentView(templateView->globalConfig(), templateView->dpr(),
                           this, false, &templateView->config());
    newView->setContainer(this);
    newView->setDPR(templateView->dpr());
    newView->setInvertColor(templateView->invertColor());
    newView->setAutoResize(templateView->autoResize());
    // Don't set layout/fit mode here - they will be set in
    // handleOpenFileFinished() after the document loads
    return newView;
}

void
DocumentContainer::syncViewSettings(DocumentView *source,
                                    DocumentView *target) noexcept
{
    if (!source || !target)
        return;

    // Don't sync if they're viewing different files
    if (source->filePath() != target->filePath())
        return;

    target->setInvertColor(source->invertColor());
    target->setFitMode(source->fitMode());
    target->setZoom(source->zoom());
    target->GotoPage(source->pageNo());
}

int
DocumentContainer::getViewCount() const noexcept
{
    return getAllViews().count();
}

void
DocumentContainer::focusView(DocumentView *view) noexcept
{
    if (!view)
        return;

    QList<DocumentView *> views = getAllViews();

    if (!views.contains(view))
        return;

    if (m_current_view != view)
    {
        if (m_current_view)
        {
            m_current_view->setActive(false);
            if (m_maximized)
            {
                m_current_view->setSplitMaximized(false);
                m_current_view->hide();
            }
        }
        m_current_view = view;
        emit currentViewChanged(view);
    }

    if (m_maximized)
    {
        view->show();
        view->setSplitMaximized(true);
    }
    view->setActive(true);
}

void
DocumentContainer::equalizeAll(QWidget *widget) noexcept
{
    QSplitter *splitter = qobject_cast<QSplitter *>(widget);
    if (!splitter)
        return;
    for (int i = 0; i < splitter->count(); ++i)
        equalizeAll(splitter->widget(i));
    equalizeStretch(splitter); // post-order: children first
}

// Lays out a new split and fits the documents to it in one go, so that they
// are not shown cut off at their old size first.
void
DocumentContainer::refitViews() noexcept
{
    m_layout->activate();
    for (int i = 0; i < m_layout->count(); ++i)
    {
        if (QWidget *widget = m_layout->itemAt(i)->widget())
            widget->show(); // delivers the pending resizes
    }
    for (DocumentView *view : getAllViews())
        view->refitNow();
}

void
DocumentContainer::equalizeStretch(QSplitter *splitter) noexcept
{
    if (!splitter || splitter->count() == 0)
        return;

    QList<int> sizes = splitter->sizes();
    int totalSize    = 0;
    for (int s : sizes)
        totalSize += s;
    if (totalSize <= 0)
        totalSize = 1000;

    for (int i = 0; i < splitter->count(); ++i)
    {
        QWidget *w = splitter->widget(i);
        if (w == m_thumbnail_view)
        {
            splitter->setStretchFactor(i, 0);
        }
        else
        {
            splitter->setStretchFactor(i, 1);
        }
    }

    // Distribute actual pixels
    int thumbIdx = splitter->indexOf(m_thumbnail_view);
    int remainingCount
        = (thumbIdx != -1) ? splitter->count() - 1 : splitter->count();

    if (remainingCount > 0)
    {
        int thumbSize = (thumbIdx != -1) ? sizes[thumbIdx] : 0;
        if (thumbSize <= 0 && thumbIdx != -1)
            thumbSize = static_cast<int>(totalSize * 0.15);

        int share = (totalSize - thumbSize) / remainingCount;
        QList<int> newSizes;
        for (int i = 0; i < splitter->count(); ++i)
        {
            newSizes << (i == thumbIdx ? thumbSize : share);
        }
        splitter->setSizes(newSizes);
    }
}

void
DocumentContainer::focusSplit(Direction direction) noexcept
{
    if (!m_current_view)
        return;

    const QList<DocumentView *> views = getAllViews();
    if (views.size() <= 1)
        return;

    const int index = views.indexOf(m_current_view);
    if (index == -1)
        return;

    // Find the view whose geometry is closest in the requested direction
    const QPoint currentCenter
        = m_current_view->mapToGlobal(m_current_view->rect().center());

    DocumentView *best = nullptr;
    int bestScore      = std::numeric_limits<int>::max();

    for (DocumentView *candidate : views)
    {
        if (candidate == m_current_view)
            continue;

        const QPoint candidateCenter
            = candidate->mapToGlobal(candidate->rect().center());

        const int dx = candidateCenter.x() - currentCenter.x();
        const int dy = candidateCenter.y() - currentCenter.y();

        bool inDirection = false;
        int score        = 0;

        switch (direction)
        {
            case Direction::Left:
                inDirection = dx < 0;
                // Prefer closer in x, penalise vertical drift
                score       = -dx + std::abs(dy) * 2;
                break;
            case Direction::Right:
                inDirection = dx > 0;
                score       = dx + std::abs(dy) * 2;
                break;
            case Direction::Up:
                inDirection = dy < 0;
                score       = -dy + std::abs(dx) * 2;
                break;
            case Direction::Down:
                inDirection = dy > 0;
                score       = dy + std::abs(dx) * 2;
                break;
            default:
                break;
        }

        if (inDirection && score < bestScore)
        {
            bestScore = score;
            best      = candidate;
        }
    }

    // Fall back to index cycling if no view lies in that direction
    // (e.g. only one column and user presses Left/Right)
    if (!best)
    {
        const int step
            = (direction == Direction::Up || direction == Direction::Left) ? -1
                                                                           : 1;
        const int next = (index + step + views.size()) % views.size();
        best           = views[next];
    }

    focusView(best);
}

// Recursively serialize a widget (either a view or a splitter)
static QJsonObject
serializeWidget(QWidget *widget)
{
    if (DocumentView *view = qobject_cast<DocumentView *>(widget))
    {
        QJsonObject obj;
        obj["type"]         = "view";
        obj["file_path"]    = StdinFile::isStdinFile(view->filePath())
                                  ? QString()
                                  : view->filePath();
        obj["current_page"] = view->pageNo() + 1;
        obj["zoom"]         = view->zoom();
        obj["fit_mode"]     = static_cast<int>(view->fitMode());
        obj["invert_color"] = view->invertColor();
        obj["rotation"]     = view->model() ? view->model()->rotation() : 0;
        return obj;
    }

    if (QSplitter *splitter = qobject_cast<QSplitter *>(widget))
    {
        QJsonObject obj;
        obj["type"]        = "splitter";
        obj["orientation"] = static_cast<int>(splitter->orientation());

        QJsonArray sizes;
        for (int s : splitter->sizes())
            sizes.append(s);
        obj["sizes"] = sizes;

        QJsonArray children;
        for (int i = 0; i < splitter->count(); ++i)
            children.append(serializeWidget(splitter->widget(i)));
        obj["children"] = children;

        return obj;
    }

    return {};
}

QJsonObject
DocumentContainer::serializeSplits() const noexcept
{
    // The layout has exactly one top-level widget (either a view or
    // splitter)
    if (m_layout->count() == 0)
        return {};

    QWidget *root = m_layout->itemAt(0)->widget();
    return serializeWidget(root);
}

// Splits the given view into a new empty view using the same template, and
// returns the new view. The new view is created and focused, but the file is
// not loaded until the user explicitly opens one. Returns nullptr if the split
// failed (e.g. view not found in layout).
DocumentView *
DocumentContainer::splitEmpty(DocumentView *view,
                              Qt::Orientation orientation) noexcept
{
    QWidget *currentWidget = nullptr;
    for (int i = 0; i < m_layout->count(); ++i)
    {
        QWidget *widget = m_layout->itemAt(i)->widget();
        if (widget == view
            || (qobject_cast<QSplitter *>(widget)
                && containsView(widget, view)))
        {
            currentWidget = widget;
            break;
        }
    }

    if (!currentWidget)
        return nullptr;

    DocumentView *newView = createViewFromTemplate(view);

    if (currentWidget == view)
    {
        int layoutIndex = m_layout->indexOf(view);
        QRect viewGeom  = view->geometry();

        QSplitter *splitter = new QSplitter(orientation, this);
        splitter->setChildrenCollapsible(false);
        splitter->setHandleWidth(view->globalConfig().split.gap);

        splitter->addWidget(view);
        splitter->addWidget(newView);
        m_layout->insertWidget(layoutIndex, splitter);
        splitter->setGeometry(viewGeom);
        equalizeStretch(splitter);
    }
    else
    {
        QSplitter *parentSplitter = qobject_cast<QSplitter *>(currentWidget);
        if (parentSplitter)
            splitInSplitter(parentSplitter, view, newView, orientation);
    }

    refitViews();

    m_current_view = newView;

    emit viewCreated(newView);
    emit currentViewChanged(newView);

    return newView;
}

DocumentView *
DocumentContainer::get_child_view_by_id(DocumentView::Id id) const noexcept
{
    for (DocumentView *view : getAllViews())
    {
        if (view->id() == id)
            return view;
    }
    return nullptr;
}

// Closes all views except the given one. If the given view is nullptr, closes
// all views. Note that if only one view remains after closing, it will not be
// closed even if it's not the given view, to ensure there's always at least one
// view open.
void
DocumentContainer::close_other_views(DocumentView *view) noexcept
{
    QList<DocumentView *> allViews = getAllViews();
    for (DocumentView *v : allViews)
    {
        if (v != view)
            closeView(v);
    }
}

void
DocumentContainer::createThumbnailView(DocumentView *view) noexcept
{
    if (!view)
        return;

    auto *thumbView
        = new ThumbnailView(view->globalConfig(), view->dpr(), this);

    connect(thumbView, &ThumbnailView::pageClicked, view,
            &DocumentView::GotoPage);

    // Keep the highlight and scroll position in sync with the main view's
    // current page. currentPageChanged is 1-based; highlightPage/syncToPage
    // take 0-based.
    connect(view, &DocumentView::currentPageChanged, thumbView,
            [thumbView](int pageno)
    {
        thumbView->highlightPage(pageno - 1);
        if (thumbView->documentView()->config().thumbnail.sync_scroll)
            thumbView->syncToPage(pageno - 1);
    });

    thumbView->open(view->filePath(), view->CurrentLocation());

    // Insert the thumbnail panel on the left side of the layout
    QWidget *root
        = m_layout->count() > 0 ? m_layout->itemAt(0)->widget() : nullptr;

    if (!root)
        return;

    QSplitter *topSplitter = qobject_cast<QSplitter *>(root);

    if (!topSplitter)
    {
        // Root is a bare DocumentView — wrap it in a horizontal splitter
        int layoutIndex = m_layout->indexOf(root);
        QRect geom      = root->geometry();

        QSplitter *splitter = new QSplitter(Qt::Horizontal, this);
        splitter->setChildrenCollapsible(false);
        splitter->setHandleWidth(view->globalConfig().split.gap);

        splitter->addWidget(thumbView); // index 0 = left
        splitter->addWidget(root);

        m_layout->insertWidget(layoutIndex, splitter);
        splitter->setGeometry(geom);
        equalizeStretch(splitter);
    }
    else if (topSplitter->orientation() == Qt::Horizontal)
    {
        // Already a horizontal splitter — prepend at index 0
        topSplitter->insertWidget(0, thumbView);
        topSplitter->refresh();
        equalizeStretch(topSplitter);
    }
    else
    {
        // Top splitter is vertical — wrap it in a new horizontal splitter
        int layoutIndex = m_layout->indexOf(topSplitter);
        QRect geom      = topSplitter->geometry();

        QSplitter *hSplitter = new QSplitter(Qt::Horizontal, this);
        hSplitter->setChildrenCollapsible(false);
        hSplitter->setHandleWidth(view->globalConfig().split.gap);

        hSplitter->addWidget(thumbView);   // left
        hSplitter->addWidget(topSplitter); // existing vertical stack on right

        m_layout->insertWidget(layoutIndex, hSplitter);
        hSplitter->setGeometry(geom);
        equalizeStretch(hSplitter);
    }

    m_thumbnail_view = thumbView;
    resizeThumbnailView(view->config().thumbnail.panel_width);
}

void
DocumentContainer::closeThumbnailView() noexcept
{
    if (!m_thumbnail_view)
        return;

    QSplitter *parentSplitter
        = qobject_cast<QSplitter *>(m_thumbnail_view->parentWidget());

    m_thumbnail_view->setParent(nullptr);
    m_thumbnail_view->deleteLater();
    m_thumbnail_view = nullptr;

    if (!parentSplitter)
        return;

    // Collapse the splitter if only one child remains
    if (parentSplitter->count() == 1)
    {
        QWidget *remaining = parentSplitter->widget(0);
        QSplitter *grandParent
            = qobject_cast<QSplitter *>(parentSplitter->parentWidget());

        if (grandParent)
        {
            int idx = grandParent->indexOf(parentSplitter);
            grandParent->insertWidget(idx, remaining);
        }
        else
        {
            m_layout->removeWidget(parentSplitter);
            m_layout->addWidget(remaining);
        }
        parentSplitter->deleteLater();
    }
    else
    {
        equalizeStretch(parentSplitter);
    }
}

void
DocumentContainer::resizeThumbnailView(float relWidth) noexcept
{
    if (!m_thumbnail_view)
        return;

    QSplitter *parent
        = qobject_cast<QSplitter *>(m_thumbnail_view->parentWidget());
    if (!parent)
        return;

    int total = 0;
    for (int s : parent->sizes())
        total += s;

    if (total <= 0)
        return;

    int index = parent->indexOf(m_thumbnail_view);
    int count = parent->count();

    QList<int> sizes;
    for (int i = 0; i < count; ++i)
    {
        if (i == index)
            sizes << static_cast<int>(total * relWidth);
        else
            sizes << static_cast<int>(total * (1.0f - relWidth) / (count - 1));
    }

    parent->setSizes(sizes);
}

void
DocumentContainer::toggleMaximizeSplit() noexcept
{
    const QList<DocumentView *> views = getAllViews();
    if (views.size() <= 1)
        return;

    if (m_maximized)
    {
        for (auto *v : views)
        {
            v->show();
            v->setSplitMaximized(false);
        }
        m_maximized = false;
        if (m_layout->count() > 0)
            equalizeAll(m_layout->itemAt(0)->widget());
    }
    else
    {
        m_maximized = true;
        for (auto *v : views)
        {
            if (v == m_current_view)
                v->setSplitMaximized(true);
            else
                v->hide();
        }
    }
}

bool
DocumentContainer::isSynced() const noexcept
{
    return !m_synced_views.isEmpty();
}

void
DocumentContainer::sync_views() noexcept
{
    sync_views(getAllViews());
}

void
DocumentContainer::sync_views(const QList<DocumentView *> &views) noexcept
{
    stop_sync();

    for (DocumentView *view : views)
        if (view && !m_synced_views.contains(view))
            m_synced_views.append(view);

    if (m_synced_views.size() < 2)
    {
        m_synced_views.clear();
        return;
    }

    for (const QPointer<DocumentView> &pointer : std::as_const(m_synced_views))
    {
        DocumentView *view = pointer;

        m_sync_connections << connect(view, &DocumentView::zoomChanged, this,
                                      [this, view](double)
        { scheduleSync(view, SyncZoom); });

        m_sync_connections << connect(view, &DocumentView::fitModeChanged, this,
                                      [this, view](DocumentView::FitMode)
        { scheduleSync(view, SyncFit); })
                           << connect(view, &DocumentView::rotationChanged,
                                      this, [this, view](float)
        { scheduleSync(view, SyncRotation); });

        auto onScroll = [this, view](int)
        {
            scheduleSync(view, 0);
        };
        m_sync_connections << connect(view->graphicsView()->verticalScrollBar(),
                                      &QScrollBar::valueChanged, this, onScroll)
                           << connect(
                                  view->graphicsView()->horizontalScrollBar(),
                                  &QScrollBar::valueChanged, this, onScroll);

        // a view that goes away leaves the group
        m_sync_connections << connect(view, &DocumentView::closed, this,
                                      [this, view]
        {
            m_synced_views.removeAll(view);
            if (m_synced_views.size() < 2)
                stop_sync();
        });
    }

    // start from what the current view shows
    DocumentView *origin = m_synced_views.contains(m_current_view)
                               ? m_current_view
                               : m_synced_views.first().data();
    m_sync_source        = origin;
    m_sync_dirty         = SyncRotation | SyncZoom;
    flushSync();
}

void
DocumentContainer::stop_sync() noexcept
{
    for (const QMetaObject::Connection &connection : m_sync_connections)
        disconnect(connection);
    m_sync_connections.clear();
    m_synced_views.clear();
    m_sync_source = nullptr;
}

// A zoom or scroll of a linked view. Many of these arrive for one gesture (the
// scroll bars move several times while zooming), so they are collected and
// copied once, when the view has settled.
void
DocumentContainer::scheduleSync(DocumentView *source, int what) noexcept
{
    if (m_syncing)
        return;

    // an echo: another view moving because of the last copy
    constexpr qint64 EchoWindowMs = 150;
    if (m_sync_source && source != m_sync_source && m_sync_clock.isValid()
        && m_sync_clock.elapsed() < EchoWindowMs)
        return;

    m_sync_source = source;
    m_sync_dirty |= what;

    if (m_sync_pending)
        return;
    m_sync_pending = true;
    QTimer::singleShot(0, this, &DocumentContainer::flushSync);
}

// Copies the zoom (first: it changes the size of the pages and with it the
// scroll range) and then the scroll position of the source to the others.
void
DocumentContainer::flushSync() noexcept
{
    m_sync_pending = false;

    DocumentView *source = m_sync_source;
    if (!source || m_synced_views.size() < 2)
        return;

    m_syncing = true;

    const int dirty = m_sync_dirty;
    m_sync_dirty    = 0;

    // Rotation first, then the fit mode or the zoom (both change the size of
    // the pages and with it the scroll range), the scroll position last.
    auto turns = [](float angle)
    {
        const int a = static_cast<int>(std::lround(angle)) % 360;
        return a < 0 ? a + 360 : a;
    };

    for (const QPointer<DocumentView> &target : std::as_const(m_synced_views))
    {
        if (!target || target == source)
            continue;

        if (dirty & SyncRotation)
            for (int i = 0;
                 i < 3
                 && turns(target->rotation()) != turns(source->rotation());
                 ++i)
                target->RotateClock();

        // Fitting makes each view work out its own zoom (they can differ in
        // size), so the zoom is only copied when nothing was fitted.
        if ((dirty & SyncFit)
            && source->fitMode() != DocumentView::FitMode::COUNT)
            target->setFitMode(source->fitMode());
        else if (dirty & SyncZoom)
            target->setZoom(source->zoom(), false);
    }

    // The same file at the same zoom has the same scroll positions. Otherwise
    // keep the relative position: 40% down one document is 40% down the other.
    auto copy = [](QScrollBar *from, QScrollBar *to, bool sameFile)
    {
        if (sameFile)
        {
            to->setValue(from->value());
            return;
        }
        const int range = from->maximum() - from->minimum();
        const double fraction
            = range > 0 ? double(from->value() - from->minimum()) / range : 0.0;
        to->setValue(to->minimum()
                     + qRound(fraction * (to->maximum() - to->minimum())));
    };

    for (const QPointer<DocumentView> &target : std::as_const(m_synced_views))
    {
        if (!target || target == source)
            continue;
        // raw positions only line up for the same file looked at the same way
        const bool sameFile
            = source->filePath() == target->filePath()
              && qFuzzyCompare(source->zoom(), target->zoom())
              && turns(source->rotation()) == turns(target->rotation());
        copy(source->graphicsView()->verticalScrollBar(),
             target->graphicsView()->verticalScrollBar(), sameFile);
        copy(source->graphicsView()->horizontalScrollBar(),
             target->graphicsView()->horizontalScrollBar(), sameFile);
    }

    m_syncing = false;
    m_sync_clock.restart();
}

ViewPickOverlay *
DocumentContainer::pickViews(
    const QList<QPointer<DocumentView>> &preselected) noexcept
{
    if (m_pick_overlay || getViewCount() < 1)
        return nullptr;

    m_pick_overlay = new ViewPickOverlay(this, preselected);

    // the keys go back to the view that had them
    auto refocus = [this]
    {
        if (m_current_view)
            m_current_view->setFocus();
    };
    connect(m_pick_overlay, &ViewPickOverlay::accepted, this, refocus);
    connect(m_pick_overlay, &ViewPickOverlay::cancelled, this, refocus);
    return m_pick_overlay;
}

void
DocumentContainer::select_views() noexcept
{
    if (getViewCount() < 2)
        return;

    ViewPickOverlay *overlay = pickViews(m_synced_views);
    if (!overlay)
        return;

    connect(overlay, &ViewPickOverlay::accepted, this,
            [this](const QList<DocumentView *> &views)
    {
        if (views.size() < 2)
            stop_sync(); // nothing to link: picking fewer ends the link
        else
            sync_views(views);
    });
}
