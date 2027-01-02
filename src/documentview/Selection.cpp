#include "Lektra.hpp"
#include "Commands/DeleteAnnotationsCommand.hpp"
#include "Config.hpp"
#include "DispatchType.hpp"
#include "DocumentView.hpp"
#include "GraphicsImageItem.hpp"
#include "GraphicsView.hpp"
#include "InputDialog.hpp"
#include "utils.hpp"

#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QFileDialog>
#include <QInputDialog>
#include <QMenu>
#include <QTemporaryFile>
#include <QTransform>
#include <QUrl>
#include <algorithm>
#include <qdebug.h>
#include <qguiapplication.h>
#include <qnamespace.h>
#include <qpoint.h>
#include <qpolygon.h>
#include <utility>

static bool
mapRegionToPageRects(QRectF area, GraphicsImageItem *pageItem,
                     QRectF &outLogical, QRect &outPixels) noexcept
{
    if (!pageItem)
        return false;

    const QRectF pageRect = pageItem->mapFromScene(area).boundingRect();
    const qreal dpr       = pageItem->devicePixelRatio();

    outLogical = pageRect.intersected(pageItem->boundingRect());
    if (outLogical.isEmpty())
        return false;

    const QRectF pixelRect(outLogical.x() * dpr, outLogical.y() * dpr,
                           outLogical.width() * dpr, outLogical.height() * dpr);
    const QRectF pixmapBounds(pageItem->visiblePixels());
    const QRectF clippedPixels = pixelRect.intersected(pixmapBounds);
    if (clippedPixels.isEmpty())
        return false;

    outPixels = clippedPixels.toRect();
    return true;
}

// Puts `path` (in `ref`'s coordinates) on the selection item. The path is
// moved to the origin and the item is positioned instead: at deep zoom the
// coordinates reach tens of thousands, which the OpenGL backend does not fill
// reliably.
static void
placeSelectionPath(QGraphicsPathItem *item, QPainterPath path,
                   const QGraphicsItem *ref) noexcept
{
    const QPointF origin = path.boundingRect().topLeft();
    path.translate(-origin);
    item->setPath(path);
    item->setRotation(ref->rotation());
    item->setScale(ref->scale());
    item->setPos(ref->mapToScene(origin));
}

void
DocumentView::handleSearchResults(
    const QMap<int, std::vector<Model::SearchHit>> &results, qint64 id) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::handleSearchResults(): Received"
             << results.size() << "pages with search hits.";
#endif

    // Drop results from a superseded search — no stale spinner-hide, no
    // stale "No matches" notice seconds after the user cancelled or moved on.
    if (id != m_search_gen || m_search_dispatched_gen != m_search_gen)
        return;

    // The partial results had all the hits, and the view went to the first of
    // them. Leave it there: it may have been scrolled since.
    if (!m_search_quiet && m_search_index >= 0)
    {
        setSearchBusy(false);
#ifdef WITH_LUA
        if (!m_typed_search.active)
            dispatchLuaEvent(DispatchType::OnSearchFinished);
#endif
        return;
    }

    clearSearchHits();
    // clearSearchHits bumped m_search_gen; re-align so buildFlatSearchHitIndex
    // below is not itself considered stale.
    m_search_dispatched_gen = m_search_gen;

    QMap<int, std::vector<Model::SearchHit>> filtered = results;
    filterHitsToNarrow(filtered);

    if (m_search_quiet)
    {
        m_search_hits = std::move(filtered);
        showRepeatedSearch();
        return;
    }

    // While typing, Enter asks for the reason
    if (filtered.isEmpty() && !m_typed_search.active
        && m_model->textLayer() == Model::TextLayer::Unknown)
    {
        // Maybe there is no text at all: handleTextLayerChecked() goes on
        m_search_waiting = true;
        m_model->checkTextLayer();
        return;
    }

    setSearchBusy(false);

    if (filtered.isEmpty())
    {
        showNoHits();
        return;
    }

    m_search_hits = std::move(filtered);
    buildFlatSearchHitIndex();

    m_search_index         = 0;
    m_cached_hit_index     = -2;
    m_cached_hit_page_item = nullptr;

    if (m_config.scrollbars.search_hits)
        renderSearchHitsInScrollbar();

    emit searchCountChanged(static_cast<int>(m_search_hit_flat_refs.size()));

    if (m_config.search.absolute_jump)
        GotoHit(m_search_index);
    else if (m_search_from_typed)
        GotoHit(std::max(0, firstHitAfterTypedSearchStart())); // or wrap
    else
        GotoHit(getClosestHitIndex());

#ifdef WITH_LUA
    if (!m_typed_search.active)
        dispatchLuaEvent(DispatchType::OnSearchFinished);
#endif
}

void
DocumentView::handlePartialSearchResults(
    const QMap<int, std::vector<Model::SearchHit>> &results, qint64 id) noexcept
{
    // Late partials from a superseded search would repopulate m_search_hits
    // after the user cancelled or launched a new query — drop them.
    if (id != m_search_gen || m_search_dispatched_gen != m_search_gen)
        return;

    if (m_search_quiet)
        return; // shown all at once when it is done

    QMap<int, std::vector<Model::SearchHit>> filtered = results;
    filterHitsToNarrow(filtered);

    // Merge new batch into existing results — don't replace
    for (auto it = filtered.cbegin(); it != filtered.cend(); ++it)
        m_search_hits.insert(it.key(), it.value());

    buildFlatSearchHitIndex();

    emit searchCountChanged(static_cast<int>(m_search_hit_flat_refs.size()));

    if (m_config.scrollbars.search_hits)
        renderSearchHitsInScrollbar();

    // The pages may be drawn already; the others get theirs when they are
    if (!m_thumbnail_mode)
        for (auto it = filtered.cbegin(); it != filtered.cend(); ++it)
            if (m_page_items_hash.contains(it.key())
                && !m_placeholder_pages.contains(it.key()))
                renderSearchHitsForPage(it.key());

    // Jump to the first hit only once
    if (m_search_index == -1 && !m_search_hit_flat_refs.empty())
    {
        if (m_config.search.absolute_jump)
            GotoHit(0);
        else if (m_search_from_typed)
        {
            // The pages searched so far may all be before the start
            const int index = firstHitAfterTypedSearchStart();
            if (index >= 0)
                GotoHit(index);
        }
        else if (const int index = getClosestHitIndex(false, false); index >= 0)
            GotoHit(index); // the same here
    }
}

std::vector<PageLocation>
DocumentView::searchHitLocations() const noexcept
{
    std::vector<PageLocation> locations;
    locations.reserve(m_search_hit_flat_refs.size());
    for (const HitRef &ref : m_search_hit_flat_refs)
    {
        const auto it = m_search_hits.constFind(ref.page);
        if (it == m_search_hits.constEnd()
            || ref.indexInPage >= static_cast<int>(it->size()))
            continue;
        const fz_quad &quad = (*it)[ref.indexInPage].quad;
        locations.push_back({ref.page, quad.ul.x, quad.ul.y});
    }
    return locations;
}

int
DocumentView::getClosestHitIndex(bool above, bool wrap) noexcept
{
    if (!m_model->supports_text_search() || m_search_hit_flat_refs.empty())
        return -1;

    const int currentPage = m_pageno;
    const int n           = static_cast<int>(m_search_hit_flat_refs.size());

    // If the current hit is still in view, step to the adjacent hit
    // in the flat list — this handles multiple hits on the same page correctly.
    const auto currentHitVisible = [&]
    {
        if (m_search_index < 0 || m_search_index >= n)
            return false;
        const HitRef &ref = m_search_hit_flat_refs[m_search_index];
        if (ref.page != currentPage)
            return false;
        if (m_layout_mode == LayoutMode::SINGLE)
            return true;
        const QPointF p = hitSceneCenter(
            ref.page, m_search_hits[ref.page][ref.indexInPage]);
        return m_gview->mapToScene(m_gview->viewport()->rect())
            .boundingRect()
            .contains(p);
    };

    if (currentHitVisible())
    {
        if (above)
            return (m_search_index - 1 + n) % n;
        else
            return (m_search_index + 1) % n;
    }

    // Re-anchor on the top-left of the viewport, like vim does with the
    // cursor: next is the first hit after it, prev the last hit before it.
    // Single page mode only ever shows one page, so anchor by page there.
    if (m_layout_mode != LayoutMode::SINGLE)
    {
        const bool horizontal = m_layout_mode == LayoutMode::HORIZONTAL;
        const QPointF anchor
            = m_gview->mapToScene(m_gview->viewport()->rect().topLeft());
        const double anchorMajor = horizontal ? anchor.x() : anchor.y();

        int best = -1;
        for (int i = 0; i < n; ++i)
        {
            const HitRef &ref = m_search_hit_flat_refs[i];
            const QPointF p   = hitSceneCenter(
                ref.page, m_search_hits[ref.page][ref.indexInPage]);
            const double major = horizontal ? p.x() : p.y();

            if (above)
            {
                if (major < anchorMajor)
                    best = i; // keep the last one before the anchor
                else
                    break;
            }
            else if (major > anchorMajor)
                return i;
        }
        if (above)
            return best >= 0 ? best : n - 1; // wrap to last
        return wrap ? 0 : -1;                // wrap to first
    }

    // User has scrolled to a different page — re-anchor by page.
    if (above)
    {
        // Last hit on a page strictly before currentPage
        auto it = std::lower_bound(m_search_hit_flat_refs.begin(),
                                   m_search_hit_flat_refs.end(), currentPage,
                                   [](const HitRef &ref, int page)
        { return ref.page < page; });

        if (it == m_search_hit_flat_refs.begin())
            return n - 1; // wrap to last

        --it;
        return static_cast<int>(
            std::distance(m_search_hit_flat_refs.begin(), it));
    }

    // First hit on a page strictly after currentPage
    auto it = std::upper_bound(m_search_hit_flat_refs.begin(),
                               m_search_hit_flat_refs.end(), currentPage,
                               [](int page, const HitRef &ref)
    { return page < ref.page; });

    if (it == m_search_hit_flat_refs.end())
        return wrap ? 0 : -1; // wrap to first

    return static_cast<int>(std::distance(m_search_hit_flat_refs.begin(), it));
}

void
DocumentView::buildFlatSearchHitIndex() noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::buildFlatSearchHitIndex(): Building flat index";
#endif
    if (!m_model->supports_text_search())
        return;

    m_search_hit_flat_refs.clear();
    m_search_hit_flat_refs.reserve(m_model->searchMatchesCount());

    for (auto it = m_search_hits.constBegin(); it != m_search_hits.constEnd();
         ++it)
    {
        const int page   = it.key();
        const auto &hits = it.value();

        for (unsigned int i = 0; i < hits.size(); ++i)
            m_search_hit_flat_refs.push_back({page, static_cast<int>(i)});
    }
}

void
DocumentView::handleClickSelection(int clickType, QPointF scenePos) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::handleClickSelection(): Handling click type"
             << clickType << "at scene position" << scenePos;
#endif

    int pageIndex               = -1;
    GraphicsImageItem *pageItem = nullptr;

    if (!pageAtScenePos(scenePos, pageIndex, pageItem))
        return;

    // Map to page-local coordinates
    const QPointF pagePos = pageItem->mapFromScene(scenePos);

    if (clickType == 1) // single click → place cursor or snap visual line
    {
        if (hasTextSelection())
        {
            ClearTextSelection();
            return;
        }

        if (m_gview->mode() == GraphicsView::Mode::VisualLine)
        {
            const float scale = m_model->logicalScale();
            const QPointF modelPos(pagePos.x() / scale, pagePos.y() / scale);

            m_visual_lines = m_model->get_text_lines(pageIndex);
            m_visual_line_index
                = m_model->visual_line_index_at_pos(modelPos, m_visual_lines);
            m_pageno = pageIndex;
            snapVisualLine(false);
            return;
        }
    }

    fz_point pdfPos = {float(pagePos.x()), float(pagePos.y())};

    std::vector<QPolygonF> quads;
    switch (clickType)
    {
        case 2: // double click → select word
        {
            quads = m_model->selectWordAt(pageIndex, pdfPos);
        }
        break;

        case 3: // triple click → select line
            quads = m_model->selectLineAt(pageIndex, pdfPos);
            break;

        case 4: // quadruple click → select entire page
            quads = m_model->selectParagraphAt(pageIndex, pdfPos);
            break;

        default:
            return;
    }

    if (quads.empty())
        return;

    QPainterPath totalPath;

    for (const QPolygonF &poly : quads)
    {
        totalPath.addPolygon(poly);
    }
    placeSelectionPath(m_selection_path_item, totalPath, pageItem);

    // The quads are [bottom-left, bottom-right, top-right, top-left]. The
    // selection runs from the middle of the left edge of the first quad to
    // the middle of the right edge of the last one: a corner lies on the
    // border between two lines, where the text under it is ambiguous and
    // the copied text could come from the neighbouring line.
    const QTransform toScene  = pageItem->sceneTransform();
    const QPolygonF firstQuad = toScene.map(quads.front());
    const QPolygonF lastQuad  = toScene.map(quads.back());

    m_selection_start = (firstQuad[0] + firstQuad[3]) / 2;
    m_selection_end   = (lastQuad[1] + lastQuad[2]) / 2;

    m_selection_start_page = pageIndex;
    m_selection_end_page   = pageIndex;

    m_selection_path_item->show();
}

void
DocumentView::handleTextHighlightRequested() noexcept
{
    markSelectedText(Model::TextMarkup::Highlight);
}

void
DocumentView::handleTextUnderlineRequested() noexcept
{
    markSelectedText(Model::TextMarkup::Underline);
}

void
DocumentView::handleTextSquigglyRequested() noexcept
{
    markSelectedText(Model::TextMarkup::Squiggly);
}

void
DocumentView::handleTextStrikeOutRequested() noexcept
{
    markSelectedText(Model::TextMarkup::StrikeOut);
}

// Marks the selected text (highlight, underline, ...), page by page.
void
DocumentView::markSelectedText(Model::TextMarkup kind) noexcept
{
    if (!m_model->supports_annotations() || !hasTextSelection())
        return;

    const QPointF start = m_selection_start;
    const QPointF end   = m_selection_end;
    const int startP    = m_selection_start_page;
    const int endP      = m_selection_end_page;

    for (int p = startP; p <= endP; ++p)
    {
        GraphicsImageItem *item = m_page_items_hash.value(p, nullptr);
        if (!item)
            continue;

        if (p == startP && p == endP)
        {
            m_model->highlight_text_selection(p, item->mapFromScene(start),
                                              item->mapFromScene(end), {}, kind);
        }
        else if (p == startP)
        {
            // From start point to END of page
            m_model->highlight_text_selection(
                p, item->mapFromScene(start),
                QPointF(item->fullRect().bottomRight()), {}, kind);
        }
        else if (p == endP)
        {
            // From START of page to end point
            m_model->highlight_text_selection(p, QPointF(0, 0),
                                              item->mapFromScene(end), {}, kind);
        }
        else
        {
            // Full page
            m_model->highlight_text_selection(
                p, QPointF(0, 0), QPointF(item->fullRect().bottomRight()),
                {}, kind);
        }
    }

    ClearTextSelection();
}

void
DocumentView::handleTextCommentRequested() noexcept
{
    if (!hasTextSelection())
        return;

    bool ok               = false;
    const QString comment = InputDialog::getText(
        tr("Add Comment"), tr("Enter comment for highlighted text:"), "",
        QString(), ok, this);

    if (!ok)
        return;

    const QPointF start = m_selection_start;
    const QPointF end   = m_selection_end;
    const int startP    = m_selection_start_page;
    const int endP      = m_selection_end_page;

    for (int p = startP; p <= endP; ++p)
    {
        GraphicsImageItem *item = m_page_items_hash.value(p, nullptr);
        if (!item)
            continue;

        if (p == startP && p == endP)
        {
            m_model->highlight_text_selection(p, item->mapFromScene(start),
                                              item->mapFromScene(end), comment);
        }
        else if (p == startP)
        {
            m_model->highlight_text_selection(
                p, item->mapFromScene(start),
                QPointF(item->fullRect().bottomRight()), comment);
        }
        else if (p == endP)
        {
            m_model->highlight_text_selection(p, QPointF(0, 0),
                                              item->mapFromScene(end), comment);
        }
        else
        {
            m_model->highlight_text_selection(
                p, QPointF(0, 0), QPointF(item->fullRect().bottomRight()),
                comment);
        }
    }

    ClearTextSelection();
}

std::vector<QPolygonF>
DocumentView::selectionQuads(int p, QPointF start, QPointF end, int startPage,
                             int endPage) const noexcept
{
    // The item of a page is dropped when it is scrolled far away, so its
    // place then comes from the layout.
    const GraphicsImageItem *item = m_page_items_hash.value(p, nullptr);
    const auto toPage             = [&](QPointF scenePos)
    {
        return item ? item->mapFromScene(scenePos)
                    : scenePos - pageScenePos(p) + pageCropOffset(p);
    };
    QSizeF size;
    if (item)
        size = item->fullRect().size();
    else
    {
        const QSizeF shown  = pageSceneSize(p);
        const QPointF crop = pageCropOffset(p);
        size = QSizeF(crop.x() + shown.width(), crop.y() + shown.height());
    }

    // Where the text of the page begins and ends, as it is rotated now
    QPointF docStart, docEnd;
    switch (static_cast<int>(m_model->rotation()))
    {
        case 90:
            docStart = QPointF(size.width(), 0);  // Top-right
            docEnd   = QPointF(0, size.height()); // Bottom-left
            break;
        case 180:
            docStart = QPointF(size.width(), size.height()); // Bottom-right
            docEnd   = QPointF(0, 0);                        // Top-left
            break;
        case 270:
            docStart = QPointF(0, size.height()); // Bottom-left
            docEnd   = QPointF(size.width(), 0);  // Top-right
            break;
        default:                                             // 0
            docStart = QPointF(0, 0);                        // Top-left
            docEnd   = QPointF(size.width(), size.height()); // Bottom-right
            break;
    }

    // From the click to the end of the page, whole pages, and from the start
    // of the last page to the cursor
    return m_model->computeTextSelectionQuad(
        p, p == startPage ? toPage(start) : docStart,
        p == endPage ? toPage(end) : docEnd);
}

// Shows the text between two scene positions, on these pages, as selected.
void
DocumentView::updateSelectionPath(QPointF start, QPointF end, int startPage,
                                  int endPage) noexcept
{
    const GraphicsImageItem *startPageItem
        = m_page_items_hash.value(startPage, nullptr);
    if (!startPageItem)
        return;

    QPainterPath totalPath;

    for (int p = startPage; p <= endPage; ++p)
    {
        const GraphicsImageItem *item = m_page_items_hash.value(p, nullptr);
        if (!item)
            continue;

        const QTransform toPrimary
            = item->sceneTransform()
              * startPageItem->sceneTransform().inverted();
        for (const QPolygonF &poly :
             selectionQuads(p, start, end, startPage, endPage))
            totalPath.addPolygon(toPrimary.map(poly));
    }

    placeSelectionPath(m_selection_path_item, totalPath, startPageItem);
}

#ifdef WITH_LUA
bool
DocumentView::hasEventListener(DispatchType type) const noexcept
{
    const auto it = m_lua_event_dispatcher.find(type);
    if (it != m_lua_event_dispatcher.end() && !it->second.empty())
        return true;
    const auto *lektra = qobject_cast<Lektra *>(window());
    return lektra && lektra->hasEventListener(type);
}
#endif

void
DocumentView::reportYank([[maybe_unused]] const QString &text,
                         [[maybe_unused]] const char *source,
                         [[maybe_unused]] const std::function<PageRects()>
                             &rects) noexcept
{
#ifdef WITH_LUA
    if (text.isEmpty() || !hasEventListener(DispatchType::OnTextYank))
        return;
    TextYankEvent event{this, text, source, rects()};
    dispatchLuaEvent(DispatchType::OnTextYank, &event);
#endif
}

void
DocumentView::reportSelectionYank(const QString &text) noexcept
{
    reportYank(text, "selection", [this]
    {
        PageRects rects;
        for (int p = m_selection_start_page; p <= m_selection_end_page; ++p)
        {
            for (const QPolygonF &quad :
                 selectionQuads(p, m_selection_start, m_selection_end,
                                m_selection_start_page, m_selection_end_page))
            {
                // Rotating and flipping the page swaps the corners
                const QRectF box = quad.boundingRect();
                const fz_point a = m_model->toPDFSpace(p, box.topLeft());
                const fz_point b = m_model->toPDFSpace(p, box.bottomRight());
                rects.emplace_back(
                    p, QRectF(QPointF(a.x, a.y), QPointF(b.x, b.y))
                           .normalized());
            }
        }
        return rects;
    });
}

void
DocumentView::handleTextSelection(QPointF start, QPointF end) noexcept
{
    if (!m_model->supports_text_selection())
        return;

    if (start == m_selection_start && end == m_selection_end)
        return;

    int startPage                    = -1;
    int endPage                      = -1;
    GraphicsImageItem *startPageItem = nullptr;
    GraphicsImageItem *endPageItem   = nullptr;

    if (!pageAtScenePos(start, startPage, startPageItem)
        || !pageAtScenePos(end, endPage, endPageItem))
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::handleTextSelection(): Handling text selection"
             << "from" << startPage << "to" << endPage;
#endif

    if (startPage > endPage)
    {
        std::swap(startPage, endPage);
        std::swap(start, end);
    }

    updateSelectionPath(start, end, startPage, endPage);

    m_selection_start = start;
    m_selection_end   = end;

    m_selection_start_page = startPage;
    m_selection_end_page   = endPage;

    m_selection_path_item->show();

    if (m_config.selection.copy_on_select)
    {
        const QString text = selectionText(true);
        QGuiApplication::clipboard()->setText(text);
        m_yank_pending = m_gview->isSelecting();
        if (!m_yank_pending)
            reportSelectionYank(text);
    }

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnTextSelected);
    dispatchLuaEvent(DispatchType::OnSelectionChanged);
#endif
}

void
DocumentView::NextSelectionMode() noexcept
{
    GraphicsView::Mode nextMode = m_gview->getNextMode();

    if (nextMode == GraphicsView::Mode::VisualLine)
    {
        set_visual_line_mode(true);
    }
    else
    {
        if (m_visual_line_mode)
            set_visual_line_mode(false);
        m_gview->setMode(nextMode);
    }
    emit selectionModeChanged(nextMode);
}

void
DocumentView::clearSearchHits() noexcept
{
#ifndef NDEBUG
    qDebug()
        << "DocumentView::clearSearchHits(): Clearing previous search hits";
#endif
    // Supersede any in-flight search: results whose dispatched-gen does not
    // match this new value will be dropped by the handlers below.
    ++m_search_gen;
    m_search_waiting = false;
    for (auto *item : m_search_items)
    {
        if (item && item->scene() == m_gscene)
            item->setPath(QPainterPath()); // clear instead of delete
    }
    m_search_index         = -1;
    m_cached_hit_index     = -2;
    m_cached_hit_page_item = nullptr;
    m_search_items.clear();
    m_search_hits.clear();
    m_search_hit_flat_refs.clear();

    m_hscroll->setSearchMarkers({});
    m_vscroll->setSearchMarkers({});
    m_gview->setScrollbarsPinned(false);
    m_gview->setHasSearchHits(false);
}

// When a narrow region is active, discard all hits that don't fall inside
// it. The narrow rect is stored as fractions of the page item bounding
// rect; hit quads are in fz coordinates and become page-item-local when
// multiplied by logicalScale(). Pages other than the narrow page are
// dropped entirely.
void
DocumentView::filterHitsToNarrow(
    QMap<int, std::vector<Model::SearchHit>> &results) const noexcept
{
    if (!m_is_narrow || m_narrow_page < 0)
        return;

    const int endPage
        = (m_narrow_page_end < 0) ? m_narrow_page : m_narrow_page_end;
    const auto scale = m_model->logicalScale();

    QMap<int, std::vector<Model::SearchHit>> out;
    for (int p = m_narrow_page; p <= endPage; ++p)
    {
        const auto it = results.constFind(p);
        if (it == results.constEnd())
            continue;

        const auto *pageItem = m_page_items_hash.value(p, nullptr);
        if (!pageItem)
            continue;
        const QSizeF sz = pageItem->fullRect().size();
        if (sz.isEmpty())
            continue;

        const QRectF narrowLocal(m_narrow_local_normalized.left() * sz.width(),
                                 m_narrow_local_normalized.top() * sz.height(),
                                 m_narrow_local_normalized.width() * sz.width(),
                                 m_narrow_local_normalized.height()
                                     * sz.height());

        std::vector<Model::SearchHit> kept;
        kept.reserve(it.value().size());
        for (const auto &hit : it.value())
        {
            const double cx = (hit.quad.ul.x + hit.quad.lr.x) * 0.5 * scale;
            const double cy = (hit.quad.ul.y + hit.quad.lr.y) * 0.5 * scale;
            if (narrowLocal.contains(cx, cy))
                kept.push_back(hit);
        }
        if (!kept.empty())
            out[p] = std::move(kept);
    }
    results = std::move(out);
}

void
DocumentView::SearchCancel() noexcept
{
    if (!m_model->supports_text_search())
        return;

    m_typed_search.active = false;
    m_model->searchCancel();
    setSearchBusy(false);
    clearSearchHits();
    m_search_term.clear();
    m_search_quiet = false;
    renderSearchHitsInScrollbar();
    emit searchCountChanged(-1);
    emit searchIndexChanged(-1);

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnSearchCancelled);
#endif
}

void
DocumentView::showNoTextForSearch() noexcept
{
    showNotice(tr("This document has no text layer, so it can't be searched."),
               4.0f);
}

SearchState
DocumentView::searchState() const noexcept
{
    if (m_search_term.isEmpty())
        return {};

    const int count = static_cast<int>(m_search_hit_flat_refs.size());
    return {m_search_term, m_search_regex,
            m_search_busy && count == 0 ? -1 : count,
            count == 0 ? -1 : m_search_index, m_search_busy};
}

void
DocumentView::setSearchBusy(bool busy) noexcept
{
    m_search_busy = busy;
    emit searchBarSpinnerShow(busy);
}

// Notes a new search, that the user asked for.
void
DocumentView::setSearchTerm(const QString &term, bool regex) noexcept
{
    m_search_term     = term;
    m_search_regex    = regex;
    m_search_from     = 0;
    m_search_to       = -1;
    m_search_one_page = -1;
    m_search_quiet    = false;
    emit searchTermChanged(term, regex);
    emit searchCountChanged(-1); // of the last search
    emit searchIndexChanged(-1);
}

void
DocumentView::dispatchSearch() noexcept
{
    // Only if the term has at least one uppercase letter
    const bool caseSensitive
        = std::any_of(m_search_term.cbegin(), m_search_term.cend(),
                      [](QChar c) { return c.isUpper(); });

    // A number of its own for each search, which its results carry, so that the
    // handlers can distinguish them from those of any other search.
    m_search_dispatched_gen = ++m_search_gen;
    if (m_search_one_page >= 0)
        m_model->searchInPage(m_search_one_page, m_search_term, m_search_gen,
                              caseSensitive);
    else
        m_model->search(m_search_term, m_search_gen, caseSensitive,
                        m_search_from, m_search_regex, m_search_to);
}

// Searches again after the file was read again, as the hits belong to the old
// one. The view stays where it is, unless the first search was still going on.
void
DocumentView::repeatSearch() noexcept
{
    const bool shown = m_search_quiet || !m_search_busy;
    if (m_search_index >= 0
        && m_search_index < static_cast<int>(m_search_hit_flat_refs.size()))
        m_search_old_hit = m_search_hit_flat_refs[m_search_index];
    else if (!m_search_busy)
        m_search_old_hit = {-1, 0};

    clearSearchHits();
    if (m_current_search_hit_item) // thumbnails have none
        m_current_search_hit_item->setPath(QPainterPath());
    if (m_search_term.isEmpty() || !m_model->supports_text_search())
    {
        setSearchBusy(false);
        return;
    }

    m_search_quiet = shown;
    setSearchBusy(true);
    dispatchSearch();
}

// The new hits of repeatSearch(). The current one is the one that is now in the
// place of the old one.
void
DocumentView::showRepeatedSearch() noexcept
{
    buildFlatSearchHitIndex();
    setSearchBusy(false);

    m_search_index = -1;
    if (!m_search_hit_flat_refs.empty())
    {
        const auto it = std::ranges::find_if(
            m_search_hit_flat_refs, [this](const HitRef &ref)
        {
            return ref.page > m_search_old_hit.page
                   || (ref.page == m_search_old_hit.page
                       && ref.indexInPage >= m_search_old_hit.indexInPage);
        });
        m_search_index
            = it == m_search_hit_flat_refs.end()
                  ? static_cast<int>(m_search_hit_flat_refs.size()) - 1
                  : static_cast<int>(it - m_search_hit_flat_refs.begin());
    }

    emit searchCountChanged(static_cast<int>(m_search_hit_flat_refs.size()));
    emit searchIndexChanged(m_search_index);

    // The pages may be drawn already; the others get theirs when they are
    if (!m_thumbnail_mode)
        for (auto it = m_page_items_hash.cbegin();
             it != m_page_items_hash.cend(); ++it)
            if (!m_placeholder_pages.contains(it.key()))
                renderSearchHitsForPage(it.key());
    if (m_config.scrollbars.search_hits)
        renderSearchHitsInScrollbar();
    updateCurrentHitHighlight();
}

void
DocumentView::Search(const QString &term, bool useRegex) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::SearchFromHere(): Searching for term:" << term;
#endif
    m_typed_search.active = false;
    m_search_from_typed   = false;
    startSearch(term, useRegex);
}

void
DocumentView::startSearch(const QString &term, bool useRegex) noexcept
{
    if (!m_model->supports_text_search())
        return;

    // If it is not known yet, handleSearchResults() finds out when needed
    if (m_model->textLayer() == Model::TextLayer::No)
    {
        if (m_typed_search.active)
            showNoHits();
        else
            showNoTextForSearch();
        return;
    }

    clearSearchHits();
    if (term.isEmpty())
    {
        m_model->searchCancel();
        setSearchBusy(false);
        m_search_term.clear();
        m_current_search_hit_item->setPath(QPainterPath());
        emit searchClearRequested();
        return;
    }

    if (useRegex)
    {
        // The search itself would end without a word
        const QRegularExpression re(
            term, QRegularExpression::UseUnicodePropertiesOption);
        if (!re.isValid())
        {
            m_model->searchCancel();
            m_search_scope = SearchScope::All;
            m_search_term.clear();
            m_current_search_hit_item->setPath(QPainterPath());
            setSearchBusy(false);
            emit searchCountChanged(-1);
            emit searchIndexChanged(-1);
            showNotice(
                tr("Invalid regular expression: %1").arg(re.errorString()),
                4.0f, MessageLog::Level::Warning);
            return;
        }
    }

    setSearchTerm(term, useRegex);
    setSearchBusy(true);

    // Narrow region takes precedence over directional scope: restrict to
    // the single narrow page (handleSearchResults further trims hits by
    // the narrow rect). Otherwise honor m_search_scope for search_below
    // (from current page forward) and search_above (up to current page).
    const int here = m_search_from_typed ? m_typed_search.pageno : m_pageno;
    int pageFrom   = 0;
    int pageTo   = -1;
    if (m_is_narrow)
    {
        pageFrom = m_narrow_page;
        pageTo   = (m_narrow_page_end < 0) ? m_narrow_page : m_narrow_page_end;
    }
    else if (m_search_scope == SearchScope::Below)
    {
        pageFrom = here;
    }
    else if (m_search_scope == SearchScope::Above)
    {
        pageTo = here;
    }
    m_search_from = pageFrom;
    m_search_to   = pageTo;
    dispatchSearch();

    // One-shot: revert to full-document scope after the search is dispatched.
    m_search_scope = SearchScope::All;

#ifdef WITH_LUA
    if (!m_typed_search.active)
        dispatchLuaEvent(DispatchType::OnSearchStarted);
#endif
}

// The end of a search without a match
void
DocumentView::showNoHits() noexcept
{
    emit searchCountChanged(0);
    emit searchIndexChanged(-1);
    if (m_search_from_typed)
    {
        m_current_search_hit_item->setPath(QPainterPath());
        returnToTypedSearchStart();
    }
    if (!m_typed_search.active)
        showNotice(tr("No matches found for "
                      "the given term."),
                   4.0f);
}

void
DocumentView::beginTypedSearch() noexcept
{
    TypedSearch &t = m_typed_search;
    t              = {};
    t.active       = true;
    t.pageno       = m_pageno;
    t.scroll       = {m_hscroll->value(), m_vscroll->value()};
    t.topLeft      = m_gview->mapToScene(m_gview->viewport()->rect().topLeft());
    t.location     = CurrentLocation();
    t.zoom         = m_current_zoom;
    t.layout       = m_layout_mode;
    t.scope        = std::exchange(m_search_scope, SearchScope::All);

    t.old_term     = m_search_term;
    t.old_regex    = m_search_regex;
    t.old_from     = m_search_from;
    t.old_to       = m_search_to;
    t.old_one_page = m_search_one_page;
    if (m_search_index >= 0
        && m_search_index < static_cast<int>(m_search_hit_flat_refs.size()))
        t.old_hit = m_search_hit_flat_refs[m_search_index];
}

void
DocumentView::searchTyped(const QString &term, bool useRegex) noexcept
{
    if (!m_model->supports_text_search() || m_model->numPages() == 0)
        return;

    if (!m_typed_search.active)
        beginTypedSearch();
    m_search_from_typed = true;

    if (term.isEmpty())
    {
        m_model->searchCancel();
        setSearchBusy(false);
        clearSearchHits();
        m_search_term.clear();
        m_search_quiet = false;
        m_current_search_hit_item->setPath(QPainterPath());
        emit searchCountChanged(-1);
        emit searchIndexChanged(-1);
        returnToTypedSearchStart();
        return;
    }

    m_search_scope = m_typed_search.scope;
    startSearch(term, useRegex);
}

void
DocumentView::acceptTypedSearch(const QString &term, bool useRegex) noexcept
{
    if (!m_typed_search.active)
    {
        Search(term, useRegex);
        return;
    }

    if (term.isEmpty())
    {
        searchTyped(term, useRegex);
        m_typed_search.active = false;
        emit searchClearRequested();
        return;
    }

    m_typed_search.active = false;
    if (term != m_search_term || useRegex != m_search_regex)
    {
        // Enter came before the last letters were searched
        m_search_scope = m_typed_search.scope;
        startSearch(term, useRegex);
        return;
    }

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnSearchStarted);
#endif
    if (m_search_index >= 0
        && m_search_index < static_cast<int>(m_search_hit_flat_refs.size()))
    {
        const HitRef ref = m_search_hit_flat_refs[m_search_index];
        caretFollowSearchHit(ref.page,
                             m_search_hits[ref.page][ref.indexInPage].quad);
    }

    if (m_search_busy)
        return; // the handlers go on as after any search

    if (m_search_hit_flat_refs.empty())
    {
        if (m_model->textLayer() == Model::TextLayer::Unknown)
        {
            setSearchBusy(true);
            m_search_waiting = true;
            m_model->checkTextLayer();
        }
        else
            showNoHits();
        return;
    }

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnSearchFinished);
#endif
}

void
DocumentView::cancelTypedSearch() noexcept
{
    if (!m_typed_search.active)
        return;

    m_typed_search.active = false;
    m_search_from_typed   = false;
    m_model->searchCancel();
    setSearchBusy(false);
    clearSearchHits();
    m_search_term.clear();
    m_current_search_hit_item->setPath(QPainterPath());
    returnToTypedSearchStart();

    if (m_typed_search.old_term.isEmpty())
    {
        emit searchClearRequested();
        return;
    }

    setSearchTerm(m_typed_search.old_term, m_typed_search.old_regex);
    m_search_from     = m_typed_search.old_from;
    m_search_to       = m_typed_search.old_to;
    m_search_one_page = m_typed_search.old_one_page;
    m_search_old_hit  = m_typed_search.old_hit;
    m_search_quiet    = true;
    setSearchBusy(true);
    dispatchSearch();
}

void
DocumentView::leaveTypedSearch() noexcept
{
    if (!m_typed_search.active)
        return;

    m_typed_search.active = false;
    m_search_from_typed   = false;
    if (!m_search_busy || m_search_quiet)
        return;

    // The results to come must not move the view any more
    m_search_quiet   = true;
    m_search_old_hit = {-1, 0};
    if (m_search_index >= 0
        && m_search_index < static_cast<int>(m_search_hit_flat_refs.size()))
        m_search_old_hit = m_search_hit_flat_refs[m_search_index];
}

void
DocumentView::returnToTypedSearchStart() noexcept
{
    const TypedSearch &t    = m_typed_search;
    m_scroll_to_hit_pending = false;

    if (t.zoom != m_current_zoom || t.layout != m_layout_mode)
    {
        if (t.location.pageno >= 0)
            GotoLocation(t.location);
        return;
    }

    // The scroll position is exact, unlike a location
    if (m_pageno != t.pageno)
        GotoPage(t.pageno);
    m_hscroll->setValue(t.scroll.x());
    m_vscroll->setValue(t.scroll.y());
}

// -1 if all the hits so far are before it. In the single page layout, this is
// the first one on the page or after it.
int
DocumentView::firstHitAfterTypedSearchStart() const noexcept
{
    const bool single     = m_layout_mode == LayoutMode::SINGLE;
    const bool horizontal = m_layout_mode == LayoutMode::HORIZONTAL;
    const QPointF start   = m_typed_search.topLeft;

    for (int i = 0; i < static_cast<int>(m_search_hit_flat_refs.size()); ++i)
    {
        const HitRef &ref = m_search_hit_flat_refs[i];
        if (single)
        {
            if (ref.page >= m_typed_search.pageno)
                return i;
            continue;
        }
        const auto it = m_search_hits.constFind(ref.page);
        if (it == m_search_hits.constEnd())
            continue;
        const QPointF p = hitSceneCenter(ref.page, (*it)[ref.indexInPage]);
        if (horizontal ? p.x() > start.x() : p.y() > start.y())
            return i;
    }
    return -1;
}

void
DocumentView::SearchInPage(const int pageno, const QString &term) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::SearchInPage(): Searching page: " << pageno
             << " for term: " << term;
#endif
    if (!m_model->supports_text_search())
        return;

    m_typed_search.active = false;
    m_search_from_typed   = false;

    // If it is not known yet, handleSearchResults() finds out when needed
    if (m_model->textLayer() == Model::TextLayer::No)
    {
        showNoTextForSearch();
        return;
    }

    clearSearchHits();
    if (term.isEmpty())
    {
        m_search_term.clear();
        m_current_search_hit_item->setPath(QPainterPath());
        return;
    }

    setSearchTerm(term, false);
    setSearchBusy(true);
    m_search_one_page = pageno;
    dispatchSearch();
#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnSearchStarted);
#endif
}

void
DocumentView::NextHit() noexcept
{
    if (m_config.search.absolute_jump)
    {
        const int n = static_cast<int>(m_search_hit_flat_refs.size());
        if (n == 0)
            return;
        m_search_index = (m_search_index + 1) % n;
        GotoHit(m_search_index);
    }
    else
        GotoHit(getClosestHitIndex(false));
}

void
DocumentView::PrevHit() noexcept
{
    if (m_config.search.absolute_jump)
    {
        const int n = static_cast<int>(m_search_hit_flat_refs.size());
        if (n == 0)
            return;
        m_search_index = (m_search_index - 1 + n) % n;
        GotoHit(m_search_index);
    }
    else
        GotoHit(getClosestHitIndex(true));
}

// Navigate to a specific search hit by index
QPointF
DocumentView::hitSceneCenter(int page, const Model::SearchHit &hit) const noexcept
{
    const float scale = m_model->logicalScale();
    const QPointF crop = pageCropOffset(page);
    const double hitX
        = (hit.quad.ul.x + hit.quad.ur.x) * scale / 2.0 - crop.x();
    const double hitY
        = (hit.quad.ul.y + hit.quad.ll.y) * scale / 2.0 - crop.y();

    QPointF scenePos;
    if (m_layout_mode == LayoutMode::HORIZONTAL)
    {
        scenePos
            = QPointF(pageOffset(page) + hitX,
                      pageXOffset(page, pageSceneSize(page).width(),
                                  m_gview->sceneRect().width())
                          + hitY);
    }
    else if (m_layout_mode == LayoutMode::SINGLE)
    {
        const QRectF sr = m_gview->sceneRect();
        // Ensure the hit is calculated relative to the centered page
        // position
        scenePos        = QPointF(
            sr.left() + (sr.width() - pageSceneSize(page).width()) / 2.0
                + hitX,
            sr.top() + (sr.height() - pageSceneSize(page).height()) / 2.0
                + hitY);
    }
    else // TOP_TO_BOTTOM, BOOK
    {
        scenePos
            = QPointF(pageXOffset(page, pageSceneSize(page).width(),
                                  m_gview->sceneRect().width())
                          + hitX,
                      pageOffset(page) + hitY);
    }
    return scenePos;
}

void
DocumentView::GotoHit(int index) noexcept
{
    if (m_search_hit_flat_refs.empty())
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::GotoHit(): Going to search hit index:" << index;
#endif

    if (index < 0)
        index = static_cast<int>(m_search_hit_flat_refs.size()) - 1;
    else if (index >= static_cast<int>(m_search_hit_flat_refs.size()))
        index = 0;

    const HitRef ref       = m_search_hit_flat_refs[index];
    m_search_index         = index;
    m_cached_hit_index     = -2;
    m_cached_hit_page_item = nullptr;
    m_pageno               = ref.page;
    const auto &hit        = m_search_hits[ref.page][ref.indexInPage];

    emit searchIndexChanged(index);
    emit currentPageChanged(ref.page + 1);

    const QPointF scenePos = hitSceneCenter(ref.page, hit);

    m_scroll_to_hit_pending = true;
    m_scroll_page_update_timer->stop();
    m_hq_render_timer->stop();

    m_gview->centerOn(scenePos);

    // If the page is already rendered, the render callback won't reliably
    // fire for this hit — update the highlight immediately.
    if (m_page_items_hash.contains(ref.page)
        && !m_placeholder_pages.contains(ref.page))
    {
        m_scroll_to_hit_pending = false;
        updateCurrentHitHighlight();
    }

    refreshVisiblePages();

    if (!m_typed_search.active) // it stays until Enter
        caretFollowSearchHit(ref.page, hit.quad);
}

bool
DocumentView::SelectTextRange(const PageLocation &from,
                              const PageLocation &to) noexcept
{
    if (!m_model->supports_text_selection())
        return false;

    GraphicsImageItem *a = m_page_items_hash.value(from.pageno, nullptr);
    GraphicsImageItem *b = m_page_items_hash.value(to.pageno, nullptr);
    if (!a || !b || m_placeholder_pages.contains(from.pageno)
        || m_placeholder_pages.contains(to.pageno))
        return false;

    const QPointF start
        = a->mapToScene(m_model->toPixelSpace(from.pageno, {from.x, from.y}));
    const QPointF end
        = b->mapToScene(m_model->toPixelSpace(to.pageno, {to.x, to.y}));

    // handleTextSelection ignores an unchanged selection; clear first so
    // re-selecting the same range after a clear still takes effect.
    ClearTextSelection();
    handleTextSelection(start, end);
    return hasTextSelection();
}

void
DocumentView::ToggleTextHighlight() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::TextHighlight)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::TextHighlight;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleTextSquiggly() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::TextSquiggly)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::TextSquiggly;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleTextStrikeOut() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::TextStrikeOut)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::TextStrikeOut;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleTextUnderline() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::TextUnderline)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::TextUnderline;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleTextSelection() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::TextSelection)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::TextSelection;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleRegionSelect() noexcept
{
    const auto newMode
        = (m_gview->mode() == GraphicsView::Mode::RegionSelection)
              ? m_gview->getDefaultMode()
              : GraphicsView::Mode::RegionSelection;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleAnnotRect() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::AnnotRect)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::AnnotRect;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleAnnotRedact() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::AnnotRedact)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::AnnotRedact;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleAnnotEllipse() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::AnnotEllipse)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::AnnotEllipse;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleAnnotPolygon() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::AnnotPolygon)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::AnnotPolygon;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleAnnotNote() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::AnnotNote)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::AnnotNote;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleAnnotSelect() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::AnnotSelect)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::AnnotSelect;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ToggleAnnotPopup() noexcept
{
    const auto newMode = (m_gview->mode() == GraphicsView::Mode::AnnotPopup)
                             ? m_gview->getDefaultMode()
                             : GraphicsView::Mode::AnnotPopup;

    m_gview->setMode(newMode);
    emit selectionModeChanged(newMode);
}

void
DocumentView::ClearTextSelection() noexcept
{
    if (!hasTextSelection())
        return;

#ifndef NDEBUG
    qDebug() << "ClearTextSelection(): Clearing text selection";
#endif

    if (m_selection_path_item)
    {
        m_selection_path_item->setPath(QPainterPath());
        m_selection_path_item->hide();
    }

    m_yank_pending         = false;
    m_last_selection_start = m_selection_start;
    m_last_selection_end   = m_selection_end;

    m_selection_start = QPointF();
    m_selection_end   = QPointF();

    m_selection_start_page = -1;
    m_selection_end_page   = -1;

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnSelectionChanged);
#endif
}

void
DocumentView::YankSelection(bool formatted) noexcept
{
    if (!hasTextSelection())
        return;

    const QString text = selectionText(formatted);
    QGuiApplication::clipboard()->setText(text);
    reportSelectionYank(text);
}

void
DocumentView::handleContextMenuRequested(const QPoint &globalPos,
                                         bool *handled) noexcept
{

#ifndef NDEBUG
    qDebug() << "DocumentView::handleContextMenuRequested(): Context menu "
             << "requested at global position:" << globalPos;
#endif
    QMenu *menu    = new QMenu(this);
    auto addAction = [this, &menu](const QString &text, const auto &slot)
    {
        QAction *action = new QAction(text, menu);
        connect(action, &QAction::triggered, this, slot);
        menu->addAction(action);
    };

    const bool selectionActive
        = m_selection_path_item && !m_selection_path_item->path().isEmpty();
    const bool annotModeActive
        = m_gview->mode() == GraphicsView::Mode::AnnotSelect
          || m_gview->mode() == GraphicsView::Mode::AnnotPopup;
    SelectedAnnotations selectedAnnots
        = annotModeActive && m_model->supports_annotations()
              ? getSelectedAnnotations()
              : SelectedAnnotations{};

    const bool hasAnnots = !selectedAnnots.empty();
    bool hasActions      = false;

    if (selectionActive)
    {
        addAction(tr("Copy Text"), [this]() { YankSelection(true); });
        addAction(tr("Copy Unformatted Text"),
                  [this]() { YankSelection(false); });
        if (m_model->supports_annotations())
        {
            addAction(tr("Comment"), &DocumentView::handleTextCommentRequested);
            addAction(tr("Highlight Text"),
                      &DocumentView::handleTextHighlightRequested);
            addAction(tr("Underline Text"),
                      &DocumentView::handleTextUnderlineRequested);
            addAction(tr("Squiggly Underline Text"),
                      &DocumentView::handleTextSquigglyRequested);
            addAction(tr("Strikeout Text"),
                      &DocumentView::handleTextStrikeOutRequested);
        }
#ifdef WITH_LUA
        dispatchLuaEvent(DispatchType::OnTextSelectionContextMenuRequested);
        applyLuaContextMenu(ContextMenuType::TextSelection, menu);
#endif
        hasActions = true;
    }

    if (hasAnnots)
    {
        if (hasActions)
            menu->addSeparator();

        addAction(tr("Delete Annotations"), [this, selectedAnnots]()
        {
            QHash<int, QSet<int>> objNumsByPage;
            for (const auto &[pageno, annot] : selectedAnnots)
            {
                if (!annot)
                    continue;
                objNumsByPage[pageno].insert(annot->index());
            }

            for (auto it = objNumsByPage.cbegin(); it != objNumsByPage.cend();
                 ++it)
            {
                m_model->undoStack()->push(new DeleteAnnotationsCommand(
                    m_model, it.key(), it.value()));
            }
        });

        // Change color of the selected annotations
        // TODO: Put this under an undo command
        addAction(tr("Change Color"), [this, selectedAnnots]()
        {
            QColor current_color;
            if (selectedAnnots.size() == 1)
            {
                current_color = m_model->getAnnotColor(
                    m_pageno, selectedAnnots.at(0).second->index());
            }

            ColorDialog cp(m_global.misc.color_dialog_colors, current_color,
                           this);

            cp.setWindowTitle(tr("Select Annotation Color"));

            if (cp.exec() == QDialog::Accepted)
            {
                QColor c = cp.selectedColor();
                if (c.isValid())
                {
                    for (const auto &[pageno, annot] : selectedAnnots)
                        m_model->annotChangeColor(pageno, annot->index(), c);
                }
            }
        });
        hasActions = true;
    }

    // Only while editing annotations, so that it is not in the way when reading
    if (m_gview->mode() == GraphicsView::Mode::AnnotSelect
        && m_model->supports_annotations() && !m_thumbnail_mode)
    {
        if (hasActions)
            menu->addSeparator();
        const QPointF scenePos = m_gview->mapToScene(
            m_gview->viewport()->mapFromGlobal(globalPos));
        addAction(tr("Insert Image Here..."),
                  [this, scenePos]() { AddImageAnnotation({}, scenePos); });
        hasActions = true;
    }

    if (!hasActions)
    {
        delete menu;
        return;
    }

    if (handled)
        *handled = true;

    menu->exec(globalPos);

    menu->deleteLater(); // Schedule menu for deletion after it closes
}

// The boxes of a hit, one for each line it is on.
QPainterPath
DocumentView::searchHitPath(const Model::SearchHit &hit,
                            const QTransform &toScene) const noexcept
{
    const float scale = m_model->logicalScale();
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    const auto add = [&](const fz_quad &q)
    {
        const QPolygonF poly{QPointF(q.ul.x * scale, q.ul.y * scale),
                             QPointF(q.ur.x * scale, q.ur.y * scale),
                             QPointF(q.lr.x * scale, q.lr.y * scale),
                             QPointF(q.ll.x * scale, q.ll.y * scale)};
        path.addPolygon(toScene.map(poly));
    };
    add(hit.quad);
    for (const fz_quad &quad : hit.more_lines)
        add(quad);
    return path;
}

void
DocumentView::updateCurrentHitHighlight() noexcept
{
    if (m_thumbnail_mode)
        return;

    if (m_search_index < 0
        || m_search_index >= static_cast<int>(m_search_hit_flat_refs.size()))
    {
        m_current_search_hit_item->setPath(QPainterPath());
        return;
    }

    const HitRef ref = m_search_hit_flat_refs[m_search_index];

    GraphicsImageItem *pageItem = m_page_items_hash.value(ref.page, nullptr);
    if (!pageItem || !pageItem->scene())
    {
        m_current_search_hit_item->setPath(QPainterPath());
        m_cached_hit_index     = -2;
        m_cached_hit_page_item = nullptr;
        return;
    }

    // Skip recomputation if nothing has changed since the last call.
    // pageItem pointer changes on re-render or zoom (new item created), so this
    // correctly invalidates when the transform may have changed.
    if (m_search_index == m_cached_hit_index
        && pageItem == m_cached_hit_page_item)
        return;

    m_cached_hit_index     = m_search_index;
    m_cached_hit_page_item = pageItem;

    m_current_search_hit_item->setPath(
        searchHitPath(m_search_hits[ref.page][ref.indexInPage],
                      pageItem->sceneTransform()));
}

void
DocumentView::scrollToCurrentHit() noexcept
{
    if (m_search_index < 0
        || m_search_index >= static_cast<int>(m_search_hit_flat_refs.size()))
        return;

    const QPainterPath &path = m_current_search_hit_item->path();
    if (path.isEmpty())
        return;

    m_gview->centerOn(path.boundingRect().center());
}

void
DocumentView::renderSearchHitsForPage(int pageno) noexcept
{
    if (!m_config.search.highlight_matches || !m_search_hits.contains(pageno))
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::renderSearchHitsForPage(): Rendering search "
             << "hits for page:" << pageno;
#endif

    const auto &hits = m_search_hits.value(pageno);

    // Validate the Page Item still exists in the scene
    const GraphicsImageItem *pageItem
        = m_page_items_hash.value(pageno, nullptr);

    if (!pageItem)
        return;

    QGraphicsPathItem *item = ensureSearchItemForPage(pageno);
    if (!item)
        return;

    QPainterPath allPath;

    const QTransform toScene = pageItem->sceneTransform();

    // The boxes of two lines can overlap a little
    allPath.setFillRule(Qt::WindingFill);
    for (const Model::SearchHit &hit : hits)
        allPath.addPath(searchHitPath(hit, toScene));

    item->setPath(allPath);
    item->setBrush(rgbaToQColor(m_config.search.match_color));
}

void
DocumentView::renderSearchHitsInScrollbar() noexcept
{
    if (!m_model->supports_text_search())
        return;

    m_vscroll->setSearchMarkers({});
    m_hscroll->setSearchMarkers({});
    m_gview->setHasSearchHits(!m_search_hit_flat_refs.empty());

    if (m_search_hit_flat_refs.empty())
        return;

    // SINGLE mode has no scrollbar to mark — only one page is ever shown.
    if (m_layout_mode == LayoutMode::SINGLE)
        return;

    // Scene coordinates are logical pixels, so use logicalScale, not
    // physicalScale (which is DPR-multiplied and overshoots on HiDPI).
    const double pdfToSceneScale = m_model->logicalScale();

    std::vector<double> markers;
    markers.reserve(m_search_hit_flat_refs.size());
    if (m_layout_mode == LayoutMode::VERTICAL
        || m_layout_mode == LayoutMode::BOOK
        || m_layout_mode == LayoutMode::GRID)
    {
        for (const auto &hitRef : m_search_hit_flat_refs)
        {
            const auto &hit = m_search_hits[hitRef.page][hitRef.indexInPage];
            markers.push_back(pageOffset(hitRef.page)
                              + hit.quad.ul.y * pdfToSceneScale
                              - pageCropOffset(hitRef.page).y());
        }
        m_vscroll->setSearchMarkers(std::move(markers));
    }
    else // LEFT_TO_RIGHT
    {
        for (const auto &hitRef : m_search_hit_flat_refs)
        {
            const auto &hit = m_search_hits[hitRef.page][hitRef.indexInPage];
            markers.push_back(pageOffset(hitRef.page)
                              + hit.quad.ul.x * pdfToSceneScale
                              - pageCropOffset(hitRef.page).x());
        }
        m_hscroll->setSearchMarkers(std::move(markers));
    }

    if (m_config.scrollbars.search_hits)
        m_gview->setScrollbarsPinned(true);
}

QGraphicsPathItem *
DocumentView::ensureSearchItemForPage(int pageno) noexcept
{
    if (m_model->supports_text_search() && m_search_items.contains(pageno))
        return m_search_items.value(pageno, nullptr);

    auto *item = m_gscene->addPath(QPainterPath());
    item->setBrush(QColor(255, 230, 150, 120));
    item->setPen(Qt::NoPen);
    item->setZValue(ZVALUE_SEARCH_HITS);

    m_search_items[pageno] = item;
    return item;
}

void
DocumentView::ReselectLastTextSelection() noexcept
{
    handleTextSelection(m_last_selection_start, m_last_selection_end);
}

void
DocumentView::CopyTextFromRegion(QRectF area) noexcept
{
    if (!m_model->supports_text_selection())
        return;
    int pageno;
    GraphicsImageItem *pageItem;
    if (!pageAtScenePos(area.center(), pageno, pageItem))
        return;

    const QPointF pageStart = pageItem->mapFromScene(area.topLeft());
    const QPointF pageEnd   = pageItem->mapFromScene(area.bottomRight());

    const QString text = QString::fromStdString(
        m_model->getTextInArea(pageno, pageStart, pageEnd));

    QGuiApplication::clipboard()->setText(text);
    reportYank(text, "region", [&]
    {
        int page = -1;
        QRectF rect;
        return regionToPage(area, page, rect) ? PageRects{{page, rect}}
                                              : PageRects{};
    });
}

QImage
DocumentView::regionImage(QRectF area) noexcept
{
    int pageno;
    GraphicsImageItem *pageItem;

    if (!pageAtScenePos(area.center(), pageno, pageItem))
        return {};

    QRectF pageRect;
    QRect pixelRect;
    if (!mapRegionToPageRects(area, pageItem, pageRect, pixelRect))
        return {};

    return pageItem->imageRegion(pixelRect);
}

bool
DocumentView::regionToPage(QRectF area, int &pageno,
                           QRectF &rect) const noexcept
{
    GraphicsImageItem *item = nullptr;
    if (!pageAtScenePos(area.center(), pageno, item) || !item)
        return false;

    const QRectF shown = item->mapFromScene(area).boundingRect().intersected(
        item->boundingRect());
    if (shown.isEmpty())
        return false;

    // Rotating and flipping the page swaps the corners
    const fz_point a = m_model->toPDFSpace(pageno, shown.topLeft());
    const fz_point b = m_model->toPDFSpace(pageno, shown.bottomRight());
    rect             = QRectF(QPointF(a.x, a.y), QPointF(b.x, b.y)).normalized();
    return !rect.isEmpty();
}

QImage
DocumentView::imageAt(QPointF scenePos) noexcept
{
    int pageno;
    GraphicsImageItem *pageItem;
    if (!pageAtScenePos(scenePos, pageno, pageItem) || !pageItem)
        return {};

    const QPointF logicalPt = pageItem->mapFromScene(scenePos);

    // Text over the image (a scan with an OCR layer) wins: a press there is
    // the start of a text selection, not of dragging the image out.
    if (m_model->hasTextAt(pageno, logicalPt))
        return {};

    return m_model->imageAt(pageno, logicalPt).image;
}

void
DocumentView::CopyRegionAsImage(QRectF area) noexcept
{
    const QImage img = regionImage(area);

    if (!img.isNull())
    {
        QClipboard *clip = QGuiApplication::clipboard();
        clip->setImage(img);
    }
}

void
DocumentView::CopyRegionAsImageAtDPI(QRectF area) noexcept
{
    bool ok = false;
    int targetDPI
        = QInputDialog::getInt(this, tr("Copy Region at Custom DPI"),
                               tr("Render DPI:"), 300, 72, 1200, 72, &ok);
    if (!ok)
        return;

    int pageno;
    GraphicsImageItem *pageItem;
    if (!pageAtScenePos(area.center(), pageno, pageItem))
        return;

    QRectF logicalRect;
    QRect pixelRect;
    if (!mapRegionToPageRects(area, pageItem, logicalRect, pixelRect))
        return;

    // Pass the logical rect — buildPageTransforms uses logicalScale() so
    // dev_to_page maps logical pixels (item-local coords / DPR) → PDF pts.
    QImage img
        = m_model->renderRegionAtDPI(pageno, logicalRect, float(targetDPI));

    if (img.isNull())
    {
        // Raster fallback: crop the existing render (physical pixels)
        // and upscale.
        img = pageItem->imageRegion(pixelRect);
        if (!img.isNull())
        {
            const float currentScale
                = float(m_model->zoom()) * float(m_model->DPI());
            const float scale = float(targetDPI) / currentScale;
            if (scale > 1.0f)
                img = img.scaled(
                    qRound(img.width() * scale), qRound(img.height() * scale),
                    Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
    }

    if (!img.isNull())
        QGuiApplication::clipboard()->setImage(img);
}

void
DocumentView::SaveRegionAsImage(QRectF area) noexcept
{
    int pageno                  = -1;
    GraphicsImageItem *pageItem = nullptr;

    if (!pageAtScenePos(area.center(), pageno, pageItem))
        return;

    QRectF pageRect;
    QRect pixelRect;

    if (!mapRegionToPageRects(area, pageItem, pageRect, pixelRect))
        return;

    const QImage img = pageItem->imageRegion(pixelRect);
    if (img.isNull())
        return;

    QFileDialog fd(this);

    const QString fileName = fd.getSaveFileName(
        this, tr("Save Image"), "",
        tr("PNG Image") + " (*.png), " + tr("JPEG Image") + " (*.jpg *.jpeg), "
            + tr("BMP Image") + " (*.bmp);; All Files (*)");
    if (fileName.isEmpty())
        return;

    QString format;

    if (fileName.endsWith(".png", Qt::CaseInsensitive))
        format = "PNG";

    else if (fileName.endsWith(".jpg", Qt::CaseInsensitive)
             || fileName.endsWith(".jpeg", Qt::CaseInsensitive))
        format = "JPEG";

    else if (fileName.endsWith(".bmp", Qt::CaseInsensitive))
        format = "BMP";

    else
        format = "PNG";

    img.save(fileName, format.toLatin1().constData());
}

void
DocumentView::OpenRegionInViewer(QRectF area, bool withDefaultViewer) noexcept
{
    int pageno;
    GraphicsImageItem *pageItem;

    if (!pageAtScenePos(area.center(), pageno, pageItem))
        return;

    QRectF pageRect;
    QRect pixelRect;
    if (!mapRegionToPageRects(area, pageItem, pageRect, pixelRect))
        return;

    QImage img = pageItem->imageRegion(pixelRect);
    if (img.isNull())
        return;

    auto *tempFile
        = new QTemporaryFile(QDir::tempPath() + "/lektra_XXXXXX.png", this);
    tempFile->setAutoRemove(false);
    if (!tempFile->open())
    {
        delete tempFile;
        return;
    }

    if (!img.save(tempFile, "PNG"))
    {
        delete tempFile;
        return;
    }
    tempFile->close();

    if (withDefaultViewer)
        QDesktopServices::openUrl(QUrl::fromLocalFile(tempFile->fileName()));
    else
        emit openFileInNewTabRequested(tempFile->fileName(), {});
}

void
DocumentView::startRegionSelect(std::function<void(QRectF)> cb) noexcept
{
    m_region_select_cb = std::move(cb);
    m_gview->setMode(GraphicsView::Mode::RegionSelection);
}

void
DocumentView::handleRegionSelectRequested(QRectF area) noexcept
{
    if (m_region_select_cb)
    {
        auto cb            = std::move(m_region_select_cb);
        m_region_select_cb = nullptr;
        m_gview->clearRubberBand();
        cb(area);
        return;
    }

    QMenu *menu = new QMenu(this);
    connect(menu, &QMenu::aboutToHide, this, [this, menu]()
    {
        m_gview->clearRubberBand();
        menu->deleteLater();
    });

    menu->addAction(tr("Narrow to Region"),
                    [this, area]() { applyNarrow(area); });
    menu->addAction(tr("Zoom to Selection"),
                    [this, area]() { ZoomToRegion(area); });
    menu->addSeparator();
    menu->addAction(tr("Copy Region as Image"),
                    [this, area]() { CopyRegionAsImage(area); });
    // Re-rendering at a custom DPI only makes sense for vector/text-based
    // formats (PDF, EPUB, XPS…); for raster images it would just upscale
    // pixels.
    if (!m_model->isImage())
        menu->addAction(tr("Copy Region as Image (Custom DPI)..."),
                        [this, area]() { CopyRegionAsImageAtDPI(area); });
    menu->addAction(tr("Save Region as Image"),
                    [this, area]() { SaveRegionAsImage(area); });
    menu->addAction(tr("Open Region in new tab"),
                    [this, area]() { OpenRegionInViewer(area); });
    menu->addAction(tr("Open Region with Default Viewer"),
                    [this, area]() { OpenRegionInViewer(area, true); });
    if (m_model->supports_text_selection())
        menu->addAction(tr("Copy Text from Region"),
                        [this, area]() { CopyTextFromRegion(area); });

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnRegionSelectionContextMenuRequested);
    applyLuaContextMenu(ContextMenuType::RegionSelection, menu);
#endif

    menu->popup(QCursor::pos());
}

void
DocumentView::Copy_page_image() noexcept
{
    if (!m_model)
        return;

    int pageno                  = -1;
    GraphicsImageItem *pageItem = nullptr;

    const QPointF sceneCenter = m_gview->mapToScene(
        m_gview->viewport()->width() / 2, m_gview->viewport()->height() / 2);

    if (!pageAtScenePos(sceneCenter, pageno, pageItem))
        return;

    const QImage img = pageItem->imageRegion(pageItem->visiblePixels());

    if (!img.isNull())
    {
        QClipboard *clip = QGuiApplication::clipboard();
        clip->setImage(img);
    }
}

QString
DocumentView::selectionText(bool formatted,
                            const std::string &separator) const noexcept
{
    // Copy the state so we can normalize it safely
    QPointF start = m_selection_start;
    QPointF end   = m_selection_end;
    int startP    = m_selection_start_page;
    int endP      = m_selection_end_page;
    QString fullText;

    // No selection: both pages are -1. Looping from -1 used to look up a page
    // item that doesn't exist and dereference it.
    if (startP < 0 || endP < startP)
        return fullText;

    for (int p = startP; p <= endP; ++p)
    {
        // The item of a page is dropped when it is scrolled far away, so its
        // place then comes from the layout.
        const GraphicsImageItem *item = m_page_items_hash.value(p, nullptr);
        const auto toPage             = [&](QPointF scenePos)
        {
            return item ? item->mapFromScene(scenePos)
                        : scenePos - pageScenePos(p) + pageCropOffset(p);
        };
        const QSizeF shown = pageSceneSize(p);
        const QPointF pageEnd
            = item ? item->fullRect().bottomRight()
                   : pageCropOffset(p)
                         + QPointF(shown.width(), shown.height());

        QString text;
        if (p == startP && p == endP)
        {
            text = m_model->get_selected_text(p, toPage(start), toPage(end),
                                              formatted);
        }
        else if (p == startP)
        {
            // From start point to END of page
            text = m_model->get_selected_text(p, toPage(start), pageEnd,
                                              formatted);
        }
        else if (p == endP)
        {
            // From START of page to end point
            text = m_model->get_selected_text(p, QPointF(0, 0), toPage(end),
                                              formatted);
        }
        else
        {
            // Full page
            text = m_model->get_selected_text(p, QPointF(0, 0), pageEnd,
                                              formatted);
        }

        fullText += text;

        if (p < endP && !text.isEmpty())
            fullText += QString::fromStdString(separator);
    }

    return fullText;
}
