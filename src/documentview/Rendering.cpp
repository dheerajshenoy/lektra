#include "DocumentView.hpp"
#include "PageRange.hpp"
#include "RenderTrace.hpp"

#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>

#include "BrowseLinkItem.hpp"

#include "Config.hpp"
#include "DispatchType.hpp"
#include "GraphicsImageItem.hpp"
#include "GraphicsView.hpp"
#include "WaitingSpinnerWidget.hpp"

#include <QFontMetricsF>
#include <QFutureWatcher>
#include <QPointer>
#include <QTransform>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>
#include <limits>
#include <qdebug.h>
#include <qguiapplication.h>
#include <qnamespace.h>
#include <qpoint.h>
#ifdef __GLIBC__
    #include <malloc.h>
#endif

QSizeF
DocumentView::pageSceneSize(int pageno) const noexcept
{
    const float scale = m_model->logicalScale();

    const auto pageDim = pageDimensionsPts(pageno);
    double w           = pageDim.width_pts * scale;
    double h           = pageDim.height_pts * scale;

    const int rot
        = static_cast<int>(std::fmod(std::abs(m_model->rotation()), 360.0));
    if (rot == 90 || rot == 270)
        std::swap(w, h);

    return QSizeF(w, h);
}

// Full page dims, or (m_trim_margins) the tight content-bbox dims — points,
// pre-scale/rotation. See header comment.
Model::PageDimension
DocumentView::pageDimensionsPts(int pageno) const noexcept
{
    const auto bbox = trimBox(pageno);
    if (bbox.isEmpty())
        return m_model->page_dimension_pts(pageno);

    return Model::PageDimension{bbox.width(), bbox.height()};
}

Model::ContentBBox
DocumentView::trimBox(int pageno) const noexcept
{
    if (!m_trim_margins || m_model->isImage())
        return {};
    return m_trim_boxes.value(pageno);
}

QRectF
DocumentView::pageCropFraction(int pageno) const noexcept
{
    const auto box = trimBox(pageno);
    const auto dim = m_model->page_dimension_pts(pageno);
    if (box.isEmpty() || dim.width_pts <= 0 || dim.height_pts <= 0)
        return {};

    // The same turn and flips as the render, on a page of size 1 x 1. The
    // corners may swap, hence normalized().
    QTransform t;
    if (m_model->isFlippedH())
        t *= QTransform::fromScale(-1, 1);
    if (m_model->isFlippedV())
        t *= QTransform::fromScale(1, -1);
    QTransform turn;
    turn.rotate(m_model->rotation());
    t = turn * t;

    const QRectF page = t.mapRect(QRectF(0, 0, 1, 1));
    const QRectF part = t.mapRect(
        QRectF(QPointF(box.x0 / dim.width_pts, box.y0 / dim.height_pts),
               QPointF(box.x1 / dim.width_pts, box.y1 / dim.height_pts)));
    return part.translated(-page.topLeft())
        .normalized()
        .intersected(QRectF(0, 0, 1, 1));
}

QPointF
DocumentView::pageCropOffset(int pageno) const noexcept
{
    const QRectF crop = pageCropFraction(pageno);
    if (crop.isEmpty())
        return {};
    // pageSceneSize() is the size of the shown part
    const QSizeF size = pageSceneSize(pageno);
    return {crop.x() * size.width() / crop.width(),
            crop.y() * size.height() / crop.height()};
}

GraphicsImageItem *
DocumentView::pageItemAt(int pageno) const noexcept
{
    return m_page_items_hash.value(pageno, nullptr);
}

const std::set<int> &
DocumentView::getVisiblePages() noexcept
{
    if (!m_visible_pages_dirty)
        return m_visible_pages_cache;

    m_visible_pages_cache.clear();

    if (m_model->numPages() == 0
        || m_page_offsets.size() < static_cast<size_t>(m_model->numPages()) + 1)
    {
        m_visible_pages_dirty = false;
        return m_visible_pages_cache;
    }

    if (m_layout_mode == LayoutMode::SINGLE)
    {
        auto numPages = m_model->numPages();
        if (numPages <= 0)
            return m_visible_pages_cache;

        m_visible_pages_cache.insert(std::clamp(m_pageno, 0, numPages - 1));

        m_visible_pages_dirty = false;
        return m_visible_pages_cache;
    }

    const QRectF visibleSceneRect
        = m_gview->mapToScene(m_gview->viewport()->rect()).boundingRect();

    double a0, a1;
    if (m_layout_mode == LayoutMode::HORIZONTAL)
    {
        a0 = visibleSceneRect.left();
        a1 = visibleSceneRect.right();
    }
    else
    {
        a0 = visibleSceneRect.top();
        a1 = visibleSceneRect.bottom();
    }

    const int N = m_model->numPages();

    if (m_layout_mode == LayoutMode::BOOK)
    {
        // Iterate by ROW to avoid problems with duplicate offsets in
        // spreads. Row 0 = page 0 (cover), Row 1 = pages 1-2, Row 2 = pages
        // 3-4, etc.
        for (int i = 0; i < N;)
        {
            const double rowStart = m_page_offsets[i];

            int rowEnd_idx;
            if (i == 0)
                rowEnd_idx = 1; // cover is alone
            else
                rowEnd_idx = std::min(i + 2, N); // spread pair

            const double rowEnd
                = (rowEnd_idx < N)
                      ? m_page_offsets[rowEnd_idx]
                      : m_page_offsets[N]; // use sentinel for last row

            // Overlap test: rowStart < a1 && rowEnd > a0
            if (rowStart < a1 && rowEnd > a0)
            {
                for (int p = i; p < rowEnd_idx; ++p)
                    m_visible_pages_cache.insert(p);
            }

            // Early exit: if this row starts beyond viewport, no more
            // visible
            if (rowStart >= a1)
                break;

            if (i == 0)
                i = 1;
            else
                i += 2;
        }
    }
    else if (m_layout_mode == LayoutMode::GRID)
    {
        // Rows of m_grid_columns pages share one offset. Find the first row
        // that ends below the top of the view, then take rows until one
        // starts below its bottom.
        const int C    = m_grid_columns;
        const int rows = (N + C - 1) / C;
        auto rowEnd    = [&](int r)
        {
            return m_page_offsets[std::min((r + 1) * C, N)];
        };

        int lo = 0, hi = rows;
        while (lo < hi)
        {
            const int mid = (lo + hi) / 2;
            if (rowEnd(mid) > a0)
                hi = mid;
            else
                lo = mid + 1;
        }
        for (int r = lo; r < rows; ++r)
        {
            if (m_page_offsets[r * C] >= a1)
                break;
            for (int p = r * C; p < std::min((r + 1) * C, N); ++p)
                m_visible_pages_cache.insert(p);
        }
    }
    else
    {
        // (offsets are strictly increasing, binary search is safe)
        auto it_last = std::lower_bound(m_page_offsets.begin(),
                                        m_page_offsets.end(), a1);

        auto it_first = std::upper_bound(m_page_offsets.begin(),
                                         m_page_offsets.end(), a0);
        if (it_first != m_page_offsets.begin())
            --it_first;

        int firstPage = std::max(0, static_cast<int>(std::distance(
                                        m_page_offsets.begin(), it_first)));
        int lastPage  = std::max(
            0, static_cast<int>(std::distance(m_page_offsets.begin(), it_last))
                   - 1);

        firstPage = std::clamp(firstPage, 0, N - 1);
        lastPage  = std::clamp(lastPage, 0, N - 1);

        const double spacingScene = m_spacing * m_current_zoom;

        for (int pageno = firstPage; pageno <= lastPage; ++pageno)
        {
            double pageStart = m_page_offsets[pageno];
            double pageEnd
                = (pageno + 1 < static_cast<int>(m_page_offsets.size()))
                      ? m_page_offsets[pageno + 1] - spacingScene
                      : pageStart + pageStride(pageno);

            if (pageEnd > a0 && pageStart < a1)
                m_visible_pages_cache.insert(pageno);
        }
    }

    m_visible_pages_dirty = false;
    return m_visible_pages_cache;
}

void
DocumentView::invalidateVisiblePagesCache() noexcept
{
    m_visible_pages_dirty = true;
    // Called on every scroll and zoom: the page moves out from under a
    // hover preview, so drop it.
    if (m_has_hover_pending || m_hover_preview)
        hideLinkHoverPreview();
}

void
DocumentView::clearLinksForPage(int pageno) noexcept
{
    if (m_model->supports_links() && !m_page_links_hash.contains(pageno))
        return;

    auto links = m_page_links_hash.take(pageno);
    for (auto *link : links)
    {
        if (!link)
            continue;

        if (link->scene() == m_gscene)
            m_gscene->removeItem(link);

        delete link;
    }
}

void
DocumentView::clearSearchItemsForPage(int pageno) noexcept
{
    if (!m_model->supports_text_search() && !m_search_items.contains(pageno))
        return;

    QGraphicsPathItem *item
        = m_search_items.take(pageno);
    if (item)
    {
        if (item->scene() == m_gscene)
            m_gscene->removeItem(item);
        delete item;
    }
}

void
DocumentView::clearAnnotationsForPage(int pageno) noexcept
{
    if (!m_model->supports_annotations()
        && !m_page_annotations_hash.contains(pageno))
        return;

    auto annotations
        = m_page_annotations_hash.take(pageno);
    for (auto *annotation : annotations)
    {
        if (annotation && annotation->scene() == m_gscene)
        {
            m_gscene->removeItem(annotation);
            delete annotation;
        }
    }
}

void
DocumentView::renderPages() noexcept
{
    renderPagesImpl(false);
}

void
DocumentView::refreshVisiblePages() noexcept
{
    renderPagesImpl(true);
}

DocumentView::PageRenderKey
DocumentView::currentPageRenderKey() const noexcept
{
    PageRenderKey key;
    key.zoom            = m_current_zoom;
    key.rotation        = m_model->rotation();
    key.dpr             = m_model->DPR();
    key.fg              = m_model->foregroundColor();
    key.bg              = m_model->backgroundColor();
    key.flip_h          = m_model->isFlippedH();
    key.flip_v          = m_model->isFlippedV();
    key.invert          = m_model->invertColor();
    key.high_contrast   = m_config.behavior.high_contrast.enabled;
    {
        const auto &tw = m_config.behavior.text_weight;
        key.text_weight
            = tw.enabled && (!tw.only_inverted || m_model->invertColor());
        key.text_strength = key.text_weight ? tw.strength : 0.0f;
    }
    key.dont_invert_img = m_config.behavior.dont_invert_images;
    return key;
}

void
DocumentView::setRenderClip(Model::RenderJob &job) const noexcept
{
    if (m_model->isImage())
        return;

    const GraphicsImageItem *item
        = m_page_items_hash.value(job.pageno, nullptr);
    if (!item)
        return;

    const QRectF br = item->boundingRect();
    if (br.isEmpty())
        return;

    // What is on screen, plus a full window on each side so small scrolls and
    // zoom steps keep landing on sharp pixels.
    QRectF vis
        = m_gview->mapToScene(m_gview->viewport()->rect()).boundingRect();
    vis.adjust(-vis.width(), -vis.height(), vis.width(),
               vis.height());

    QRectF local = item->mapRectFromScene(vis).intersected(br);
    if (local.isEmpty())
    {
        // Page is off screen (preloaded): render the part nearest its top.
        const QSizeF view
            = item->mapRectFromScene(QRectF(0, 0, vis.width(), vis.height()))
                  .size();
        local = QRectF(br.topLeft(), view.boundedTo(br.size()));
    }

    // As fractions of what is shown of the page, then of the whole page (a
    // placeholder only knows the former).
    QRectF frac((local.x() - br.x()) / br.width(),
                (local.y() - br.y()) / br.height(),
                local.width() / br.width(), local.height() / br.height());
    if (const QRectF crop = pageCropFraction(job.pageno); !crop.isNull())
        frac = QRectF(crop.x() + frac.x() * crop.width(),
                      crop.y() + frac.y() * crop.height(),
                      frac.width() * crop.width(),
                      frac.height() * crop.height());

    job.clip_frac = frac;
    job.has_clip  = true;
}

bool
DocumentView::regionNeedsRefresh(int pageno) const noexcept
{
    const GraphicsImageItem *item = m_page_items_hash.value(pageno, nullptr);
    if (!item || !item->isPartial() || !item->isVisible())
        return false;

    const QRectF vis = item->mapRectFromScene(
                               m_gview->mapToScene(m_gview->viewport()->rect())
                                   .boundingRect())
                           .intersected(item->boundingRect());
    if (vis.isEmpty())
        return false;

    return !item->imageRect().adjusted(-1, -1, 1, 1).contains(vis);
}

// A partly rendered preload page: is a part missing that is about to scroll into
// view? Looks half a window ahead; setRenderClip() renders a full window ahead,
// so small scrolls do not need a new render.
bool
DocumentView::preloadRegionNeedsRefresh(int pageno) const noexcept
{
    const GraphicsImageItem *item = m_page_items_hash.value(pageno, nullptr);
    if (!item || !item->isPartial())
        return false;

    QRectF ahead
        = m_gview->mapToScene(m_gview->viewport()->rect()).boundingRect();
    const double dx = ahead.width() / 2.0;
    const double dy = ahead.height() / 2.0;
    ahead.adjust(-dx, -dy, dx, dy);

    const QRectF local
        = item->mapRectFromScene(ahead).intersected(item->boundingRect());
    return !local.isEmpty()
           && !item->imageRect().adjusted(-1, -1, 1, 1).contains(local);
}

// Would rendering the page again give what is already there?
bool
DocumentView::pageRenderIsCurrent(int pageno,
                                  const PageRenderKey &key) const noexcept
{
    const auto it = m_page_render_keys.constFind(pageno);
    return it != m_page_render_keys.cend() && it.value() == key
           && !m_pending_renders.contains(pageno)
           && !m_placeholder_pages.contains(pageno)
           && !m_needs_render.contains(pageno)
           && m_page_items_hash.value(pageno, nullptr)
           && !regionNeedsRefresh(pageno);
}

// What a page that is not rendered again still needs
void
DocumentView::keepCurrentPage(int pageno) noexcept
{
    // Search results can arrive after the page was rendered
    if (!m_thumbnail_mode && m_search_hits.contains(pageno)
        && !m_search_items.contains(pageno))
        renderSearchHitsForPage(pageno);

    // Drawn without antialiasing while it was off screen
    if (m_fast_aa_pages.contains(pageno))
        m_aa_refine_timer->start();

    // Its backdrop may have been cancelled, e.g. by a save
    const GraphicsImageItem *item = m_page_items_hash.value(pageno, nullptr);
    if (item && item->isPartial())
        updatePageBackdrop(pageno);
}

void
DocumentView::renderPagesImpl(bool skipCurrent) noexcept
{
    if (m_minimap_dragging)
        return;

    endSleep();

    if (m_layout_mode == LayoutMode::SINGLE)
    {
        renderPageImpl(skipCurrent);
        return;
    }

    // If any rendered page revealed dimensions that differ from what
    // cachePageStride() assumed, recompute offsets before determining visible
    // pages — otherwise the wrong pages get rendered and gaps remain missing.
    if (m_page_layout_stale && m_page_sizes_changed)
    {
        // Pages out of view changed as well: keep the place
        m_page_sizes_changed = false;
        relayoutKeepingView(); // comes back here
        return;
    }
    if (m_page_layout_stale)
    {
        cachePageStride(); // clears m_page_layout_stale
        updateSceneRect();
        repositionPages();
        invalidateVisiblePagesCache();
    }

    const std::set<int> &visiblePages = getVisiblePages();
    const PageList preloadPages       = getPreloadPages(visiblePages);
    const PageList pages              = pagesToKeep();

#ifndef NDEBUG
    qDebug() << "DocumentView::renderPages(): Rendering pages:" << pages;
#endif

    m_gview->setUpdatesEnabled(false);
    m_gscene->blockSignals(true);

    {
        prunePendingRenders(pages);
        removeUnusedPageItems(pages);

        // Prioritize visible pages for rendering, but also include preload
        // pages in the queue
        const PageRenderKey key = currentPageRenderKey();
        for (int pageno : visiblePages)
        {
            if (skipCurrent && pageRenderIsCurrent(pageno, key))
                keepCurrentPage(pageno);
            else
                requestPageRender(pageno);
        }

        // Preload pages, but not while scrolling fast: they would only get in
        // the way of the pages that are on screen.
        // Nor before the pages that are on screen are done.
        const bool postpone
            = isScrollingFast()
              || std::ranges::any_of(visiblePages, [this](int pageno)
        { return m_pending_renders.contains(pageno); });
        for (int pageno : preloadPages)
        {
            if (skipCurrent && pageRenderIsCurrent(pageno, key)
                && !preloadRegionNeedsRefresh(pageno))
                continue;
            if (postpone)
                m_needs_render.insert(pageno);
            else
                requestPageRender(pageno, false, false);
        }
        // A jump counts as fast scrolling too, and no other scroll may follow:
        // come back for the skipped pages.
        if (postpone && !preloadPages.empty())
            m_scroll_page_update_timer->start();

        updateSceneRect();
    }
    m_gscene->blockSignals(false);
    m_gview->setUpdatesEnabled(true);

    updateCurrentHitHighlight();

    if (m_visual_line_mode)
    {
        snapVisualLine(false);
    }
}

void
DocumentView::renderImage() noexcept
{
    if (m_model->isAnimated())
    {
        QImage frame = m_model->requestImageRender(false);
        if (frame.isNull())
            return;

        m_pageno                    = 0;
        GraphicsImageItem *pageItem = m_page_items_hash.value(0, nullptr);
        if (pageItem)
        {
            // Apply zoom via transform — no pixel scaling
            pageItem->setScale(m_current_zoom);
            pageItem->setImage(frame);
        }
        else
        {
            createAndAddPageItem(0, frame);
            m_page_items_hash[0]->setScale(m_current_zoom);
        }
        updateCheckerboard();
        updateSceneRect();
        repositionPages();
        return;
    }

    if (m_model->svgSource())
    {
        renderSvg();
        return;
    }

    const bool highQuality = !m_hq_render_timer->isActive();
    QImage img             = m_model->requestImageRender(highQuality);
    if (img.isNull())
    {
        qWarning() << "Failed to render image";
        return;
    }
    m_pageno                    = 0;
    GraphicsImageItem *pageItem = m_page_items_hash.value(0, nullptr);
    if (pageItem)
    {
        pageItem->setScale(1.0);
        pageItem->setImage(img);
    }
    else
    {
        createAndAddPageItem(0, img);
    }
    m_image_rendered_zoom = m_current_zoom;
    updateCheckerboard();
    updateSceneRect();
    repositionPages();
}

// Behind the transparent parts of an image file
void
DocumentView::updateCheckerboard() noexcept
{
    GraphicsImageItem *item = m_page_items_hash.value(0, nullptr);
    if (!item || !m_model->isImage() || m_thumbnail_mode)
        return;
    item->setCheckerboard(!m_config.rendering.checkerboard
                              ? Checkerboard::None
                          : m_model->invertColor() ? Checkerboard::Dark
                                                   : Checkerboard::Light);
}

// Whether the SVG on screen was drawn for the current zoom, rotation, ...
bool
DocumentView::svgIsCurrent() const noexcept
{
    return m_page_items_hash.value(0, nullptr) && m_model->svgSource()
           && m_svg_shown.lock() == m_model->svgSource()
           && m_svg_key == currentPageRenderKey();
}

void
DocumentView::renderSvg() noexcept
{
    const PageRenderKey key     = currentPageRenderKey();
    GraphicsImageItem *pageItem = m_page_items_hash.value(0, nullptr);
    m_pageno                    = 0;

    // Until the sharp one is there, repositionPages() stretches what is shown.
    // That will not do if it is turned or coloured differently.
    PageRenderKey shown = m_svg_key;
    shown.zoom          = key.zoom;
    if (!pageItem || m_svg_shown.lock() != m_model->svgSource()
        || shown != key)
    {
        QImage preview = m_model->svgPreview();
        if (preview.isNull())
        {
            qWarning() << "Failed to render image";
            return;
        }
        if (pageItem)
            pageItem->setImage(std::move(preview));
        else
            createAndAddPageItem(0, std::move(preview));
        m_svg_shown = m_model->svgSource();
        m_svg_key   = key;
        // Not a zoom that exists: it is not drawn for this one yet
        m_svg_key.zoom = 0.0;
        m_page_render_keys.remove(0);
    }
    updateCheckerboard();
    updateSceneRect();
    repositionPages();

    if (svgIsCurrent() || m_svg_rendering)
        return;

    m_svg_rendering = true;
    const auto job  = m_model->createSvgRenderJob();
    auto *watcher   = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this,
            [this, watcher, key, capped = job.capped,
             source = std::weak_ptr<SvgSource>(job.source)]()
    {
        QImage image = watcher->future().takeResult();
        watcher->deleteLater();
        m_svg_rendering = false;

        if (!m_model->svgSource())
            return; // closed, or another kind of document by now

        GraphicsImageItem *item = m_page_items_hash.value(0, nullptr);
        if (!item || source.lock() != m_model->svgSource()
            || key != currentPageRenderKey())
        {
            // While zooming goes on, the timer asks for the next one
            if (item && !m_hq_render_timer->isActive())
                renderSvg();
            return;
        }

        // (Also if it failed, so that it is not tried again and again.)
        m_svg_key = key;
        if (image.isNull())
        {
            qWarning() << "Failed to render the SVG at this zoom";
            return;
        }
        item->setImage(std::move(image));
        // Shown pixel for pixel, unless it is smaller than it should be
        if (capped)
            m_page_render_keys.remove(0);
        else
            m_page_render_keys[0] = key;
        updateSceneRect();
        repositionPages();
    });
    // Not in the model's pool: closing the document need not wait for it.
    watcher->setFuture(
        QtConcurrent::run([job]() { return Model::renderSvg(job); }));
}

// Render a specific page (used when LayoutMode is SINGLE)
void
DocumentView::renderPage() noexcept
{
    renderPageImpl(false);
}

void
DocumentView::renderPageImpl(bool skipCurrent) noexcept
{
    if (m_minimap_dragging)
        return;

    endSleep();

    if (m_model->isImage())
    {
        renderImage();
        return;
    }

    if (m_model->isAnimated())
    {
        updateSceneRect();
        repositionPages();
        updateCurrentHitHighlight();
        return;
    }

    m_gview->setUpdatesEnabled(false);
    m_gscene->blockSignals(true);
    {
        prunePendingRenders({m_pageno});
        removeUnusedPageItems({m_pageno});

        // Promote preload item to visible if available — instant display
        if (m_page_items_hash.contains(m_pageno))
        {
            GraphicsImageItem *item
                = m_page_items_hash.value(m_pageno, nullptr);
            if (m_preload_pages.contains(m_pageno))
            {
                m_preload_pages.remove(m_pageno);
                item->show();
                updateSceneRect();
                m_gscene->blockSignals(false);
                m_gview->setUpdatesEnabled(true);
                updateCurrentHitHighlight();
                // Still request a fresh render in case zoom changed etc,
                // but the preload gives instant feedback
                requestPageRender(m_pageno);
                return;
            }
        }

        if (skipCurrent
            && pageRenderIsCurrent(m_pageno, currentPageRenderKey()))
            keepCurrentPage(m_pageno);
        else
            requestPageRender(m_pageno);
        updateSceneRect();
    }
    m_gscene->blockSignals(false);
    m_gview->setUpdatesEnabled(true);

    updateCurrentHitHighlight();
}

void
DocumentView::startNextRenderJob() noexcept
{

#ifndef NDEBUG
    qDebug() << "DocumentView::startNextRenderJob(): Queue size: "
             << (m_visible_render_queue.size() + m_render_queue.size());
#endif

    // Only keep a few renders running at once; the rest wait in the queues
    // where prunePendingRenders() can still drop them if the view moves on.
    const int maxInFlight = qBound(2, QThread::idealThreadCount(), 4);

    while (m_render_slots_used < maxInFlight
           && (!m_visible_render_queue.isEmpty() || !m_render_queue.isEmpty()))
    {
        // Visible-page queue is always drained first; fall back to preload
        // queue. Within a queue the page nearest the current one goes first
        // (the newest among equals), so the page you land on is drawn before
        // the ones you scrolled past.
        const auto takeNearest = [this](QQueue<int> &queue)
        {
            int best         = 0;
            int bestDistance = std::numeric_limits<int>::max();
            for (int i = 0; i < queue.size(); ++i)
            {
                const int d = std::abs(queue.at(i) - m_pageno);
                if (d <= bestDistance)
                {
                    bestDistance = d;
                    best         = i;
                }
            }
            return queue.takeAt(best);
        };
        const int pageno = (!m_visible_render_queue.isEmpty())
                               ? takeNearest(m_visible_render_queue)
                               : takeNearest(m_render_queue);

        if (!m_pending_renders.contains(pageno)
            || m_inflight_renders.contains(pageno))
            continue;

        auto cancelToken = std::make_shared<RenderCancel>();
        m_inflight_renders.insert(pageno, cancelToken);
        ++m_render_slots_used;

        auto job = m_model->createRenderJob(pageno);
        setRenderClip(job);

        // Slow pages are drawn without antialiasing while the view changes;
        // refineFastAaPages() redraws them at full quality afterwards.
        bool fastAa            = false;
        const bool sharpenPass = m_full_aa_pages.remove(pageno);
        if (const auto &aa = m_config.rendering.antialiasing;
            !sharpenPass && aa.adaptive && !m_model->isImage()
            && m_page_render_ms.value(pageno, 0.0) > aa.adaptive_threshold_ms)
        {
            job.aa_bits = 0;
            fastAa      = true;
            m_fast_aa_pages.insert(pageno);
        }
        else
            m_fast_aa_pages.remove(pageno);

        // Capture zoom at dispatch time so stale callbacks from a previous
        // zoom level can be detected and dropped in the lambda below.
        const double dispatchZoom       = m_current_zoom;
        const PageRenderKey dispatchKey = currentPageRenderKey();

        QPointer<DocumentView> self(this);
        m_model->requestPageRender(job,
                                   [self, pageno, dispatchZoom, dispatchKey,
                                    cancelToken,
                                    fastAa](Model::PageRenderResult result)
        {
            if (!self)
                return;

            DocumentView *view   = self.data();
            const double cbStart = rtrace::enabled() ? rtrace::nowMs() : 0.0;

            --view->m_render_slots_used;

            // Cancelled, pruned or superseded renders are no longer wanted:
            // free the slot and drop the result without touching the scene.
            auto inflightIt    = view->m_inflight_renders.find(pageno);
            const bool current = inflightIt != view->m_inflight_renders.end()
                                 && inflightIt.value() == cancelToken;
            if (current)
                view->m_inflight_renders.erase(inflightIt);

            if (!current || result.cancelled)
            {
                // Model-side cancel (close/reload) of a still-wanted page:
                // forget it so it can be requested again.
                if (current)
                    view->m_pending_renders.remove(pageno);
                view->traceRenderResult(pageno,
                                        current ? "cancelled" : "superseded",
                                        cbStart, result);
                view->startNextRenderJob();
                return;
            }

            view->m_pending_renders.remove(pageno);

            // Only full-quality renders say how slow a page really is. Once a
            // fast one has been shown, sharpen it after the view settles.
            if (!fastAa)
                view->m_page_render_ms[pageno] = result.render_ms;
            else
                view->m_aa_refine_timer->start();

            // Discard renders from a previous zoom level, rotation or flip.
            // The page was still marked pending while this ran, so a
            // re-request made meanwhile was skipped: ask again.
            const Model *model = view->m_model;
            if (!qFuzzyCompare(dispatchZoom, view->m_current_zoom)
                || dispatchKey.rotation != model->rotation()
                || dispatchKey.flip_h != model->isFlippedH()
                || dispatchKey.flip_v != model->isFlippedV())
            {
                view->traceRenderResult(pageno, "stale_view", cbStart, result);
                view->m_scroll_page_update_timer->start();
                view->startNextRenderJob();
                return;
            }

            QImage image = std::move(result.image);

            if (!image.isNull())
            {
                PageRenderKey oldKey = view->m_page_render_keys.value(pageno);
                oldKey.zoom          = dispatchKey.zoom;
                const bool sameLook  = oldKey == dispatchKey;
                view->m_page_render_keys[pageno] = dispatchKey;

                if (view->m_awaiting_first_render)
                {
                    view->m_awaiting_first_render = false;
                    view->stopSpinner();
                    // After this page is painted
                    QTimer::singleShot(0, model, &Model::countPagesAsync);
                }

                if (view->m_layout_mode == LayoutMode::SINGLE
                    && pageno != view->m_pageno)
                {
                    // Store as a hidden preload item in the scene for
                    // instant display later
                    view->m_gscene->blockSignals(true);
                    view->setUpdatesEnabled(false);
                    {
                        view->renderPageFromImage(pageno, std::move(image),
                                                  result.full_size,
                                                  result.region, sameLook);
                        // Mark as preload and hide it for instant display later
                        if (view->m_page_items_hash.contains(pageno))
                        {
                            view->m_preload_pages.insert(pageno);
                            view->m_page_items_hash[pageno]->hide();
                        }
                    }
                    view->setUpdatesEnabled(true);
                    if (!view->m_thumbnail_mode)
                        view->renderLinks(pageno, result.links);
                    view->m_gscene->blockSignals(false);
                    view->traceRenderResult(pageno, "applied_preload", cbStart,
                                            result);
                    view->startNextRenderJob();
                    return;
                }

                view->m_gscene->blockSignals(true);
                view->setUpdatesEnabled(false);
                {
                    view->renderPageFromImage(pageno, std::move(image),
                                              result.full_size, result.region,
                                              sameLook);
                    if (!view->m_thumbnail_mode)
                    {
                        view->renderLinks(pageno, result.links);
                        view->renderAnnotations(pageno, result.annotations);
                        view->renderSearchHitsForPage(pageno);
                    }
                    view->updateCurrentHitHighlight();
                }
                view->setUpdatesEnabled(true);
                view->m_gscene->blockSignals(false);

                // The view may have moved while this was rendering.
                if (view->regionNeedsRefresh(pageno))
                    view->m_scroll_page_update_timer->start();

                if (view->m_pending_jump.pageno == pageno)
                    view->GotoLocation(view->m_pending_jump,
                                       view->m_pending_jump_marker);

                if (view->m_caret_render_pending
                    && view->m_caret_pageno == pageno)
                    view->renderCaret();

                if (view->m_caret_page_drawn && view->m_caret_mode
                    && view->m_caret_pageno == pageno)
                    std::exchange(view->m_caret_page_drawn, nullptr)();

                if (view->m_scroll_to_hit_pending && view->m_search_index >= 0
                    && !view->m_search_hit_flat_refs.empty()
                    && view->m_search_hit_flat_refs[view->m_search_index].page
                           == pageno)
                {
                    view->m_scroll_to_hit_pending = false;
                    view->updateCurrentHitHighlight();
                    view->m_hq_render_timer->stop();
                    view->scrollToCurrentHit();
                    // For the pages around it, which had to wait
                    view->m_scroll_page_update_timer->start();
                }
            }
            else
            {
                qWarning() << "Failed to render page" << pageno;
                view->traceRenderResult(pageno, "null_image", cbStart, result);
                view->startNextRenderJob();
                return;
            }

            view->traceRenderResult(pageno, "applied", cbStart, result);
            view->startNextRenderJob();
        },
                                   cancelToken);
    }
}

// LEKTRA_RENDER_TRACE: one line per finished render (what happened to it, and
// what it cost on the GUI thread), and one "settle" line when the last pending
// render of a burst has finished.
void
DocumentView::traceRenderResult(int pageno, const char *outcome,
                                double cbStartMs,
                                const Model::PageRenderResult &result) noexcept
{
    if (!rtrace::enabled())
        return;

    rtrace::log("gui",
                "page=%d outcome=%s cb_ms=%.2f render_ms=%.2f queue_ms=%.2f "
                "cache_ms=%.2f",
                pageno, outcome, rtrace::nowMs() - cbStartMs, result.render_ms,
                result.queue_ms, result.cache_ms);

    if (m_trace_burst_start >= 0 && m_pending_renders.isEmpty()
        && m_inflight_renders.isEmpty() && m_visible_render_queue.isEmpty()
        && m_render_queue.isEmpty())
    {
        rtrace::log("settle", "ms=%.2f requests=%d",
                    rtrace::nowMs() - m_trace_burst_start, m_trace_requests);
        m_trace_burst_start = -1;
    }
}

// Redraw pages that were drawn without antialiasing (adaptive antialiasing) at
// the configured quality, once the view has stopped changing.
void
DocumentView::refineFastAaPages() noexcept
{
    const QSet<int> pages = std::exchange(m_fast_aa_pages, {});
    if (pages.isEmpty() || m_model->isImage())
        return;

    const std::set<int> &visible = getVisiblePages();
    for (const int pageno : pages)
    {
        if (pageno != m_pageno && !visible.contains(pageno))
        {
            // Preloaded: sharpened when it comes into view
            if (m_page_items_hash.contains(pageno))
                m_fast_aa_pages.insert(pageno);
            continue;
        }
        m_full_aa_pages.insert(pageno);
        requestPageRender(pageno, true, true);
    }
}

// Drop queued renders and cancel running ones for pages that are no longer
// wanted.
void
DocumentView::prunePendingRenders(const PageList &visiblePages) noexcept
{
    for (auto it = m_pending_renders.begin(); it != m_pending_renders.end();)
        it = inPageList(visiblePages, *it) ? ++it : m_pending_renders.erase(it);

    for (auto it = m_inflight_renders.begin(); it != m_inflight_renders.end();)
    {
        if (inPageList(visiblePages, it.key()))
        {
            ++it;
            continue;
        }
        it.value()->cancel();
        it = m_inflight_renders.erase(it);
    }
    m_model->keepPageLoads(visiblePages);

    m_backdrop_queue.removeIf([&](int pageno)
    { return !inPageList(visiblePages, pageno); });
    if (m_backdrop_cancel && !inPageList(visiblePages, m_backdrop_pageno))
        m_backdrop_cancel->cancel();

    auto filterQueue = [&](QQueue<int> &q)
    {
        QQueue<int> filtered;
        while (!q.isEmpty())
        {
            const int p = q.dequeue();
            if (inPageList(visiblePages, p))
                filtered.enqueue(p);
        }
        q = std::move(filtered);
    };
    filterQueue(m_visible_render_queue);
    filterQueue(m_render_queue);
}

// The pages whose items stay: on screen, around it or in the selection
DocumentView::PageList
DocumentView::pagesToKeep() noexcept
{
    const std::set<int> &visiblePages = getVisiblePages();
    const PageList preloadPages       = getPreloadPages(visiblePages);

    PageList pages;
    pages.reserve(visiblePages.size() + preloadPages.size() + 4);
    pages.insert(pages.end(), visiblePages.begin(), visiblePages.end());
    pages.insert(pages.end(), preloadPages.begin(), preloadPages.end());

    // Keep all pages in the active selection range alive so that
    // handleTextSelection never skips a middle page (missing item → gap in the
    // rendered quads) and pageAtScenePos() always resolves for the anchors.
    if (m_selection_start_page >= 0 && m_selection_end_page >= 0)
    {
        for (int p = m_selection_start_page; p <= m_selection_end_page; ++p)
            pages.push_back(p);
    }
    std::sort(pages.begin(), pages.end());
    pages.erase(std::unique(pages.begin(), pages.end()), pages.end());
    return pages;
}

// While scrolling: renderPages() only comes once the view rests, and until
// then every page that was drawn would stay in memory.
void
DocumentView::dropScrolledPages() noexcept
{
    if (m_minimap_dragging || m_asleep || m_layout_mode == LayoutMode::SINGLE
        || m_model->isImage() || m_model->isAnimated()
        || m_page_items_hash.isEmpty())
        return;
    removeUnusedPageItems(pagesToKeep());
}

void
DocumentView::removeUnusedPageItems(const PageList &visibleSet) noexcept
{
    std::vector<int> toRemove;
    for (auto it = m_page_items_hash.cbegin(); it != m_page_items_hash.cend();
         ++it)
    {
        const int pageno = it.key();
        auto *item       = it.value();

        if (inPageList(visibleSet, pageno))
            continue;

        clearLinksForPage(pageno);
        clearAnnotationsForPage(pageno);
        clearSearchItemsForPage(pageno);

        if (!item)
        {
            toRemove.push_back(pageno);
            continue;
        }

        // Keep placeholders to avoid flicker during fast scroll — hide so
        // they don't repaint but remain ready when rendering finishes.
        if (m_placeholder_pages.contains(pageno))
        {
            if (item->scene() == m_gscene)
                item->hide();
            continue;
        }

        toRemove.push_back(pageno);
    }
    for (int pageno : toRemove)
    {
        auto *item = m_page_items_hash.take(pageno);
        m_preload_pages.remove(pageno);

        if (item && item->scene() == m_gscene)
            m_gscene->removeItem(item);
        delete item;
    }
}

void
DocumentView::removePageItem(int pageno) noexcept
{
    if (m_page_items_hash.contains(pageno))
    {
        GraphicsImageItem *item = m_page_items_hash.take(pageno);
        m_placeholder_pages.remove(pageno);
        m_preload_pages.remove(pageno);
        if (item && item->scene() == m_gscene)
            m_gscene->removeItem(item);
        delete item;
    }
}

void
DocumentView::cachePageStride() noexcept
{
    m_page_layout_stale = false;

    const int N = m_model->numPages();
    if (N <= 0)
        return;

    m_page_offsets.resize(N + 1);

    const double spacingScene = m_spacing * m_current_zoom;
    const double rot          = std::fmod(std::abs(m_model->rotation()), 360.0);
    const bool rotated        = (rot == 90.0 || rot == 270.0);

    auto getExtents = [&](int p, double &w, double &h)
    {
        const auto dim = pageDimensionsPts(p);
        w = (dim.width_pts / 72.0) * m_model->DPI() * m_current_zoom;
        h = (dim.height_pts / 72.0) * m_model->DPI() * m_current_zoom;
        if (rotated)
            std::swap(w, h);
    };

    double cursor   = 0.0;
    double maxCross = 0.0;

    if (m_layout_mode == LayoutMode::BOOK)
    {
        for (int i = 0; i < N;)
        {
            if (i == 0)
            { // Cover
                double w, h;
                getExtents(i, w, h);
                m_page_offsets[i] = cursor;
                maxCross          = std::max(maxCross, w * 2.0);
                cursor += h + spacingScene;
                i++;
            }
            else
            {
                // Spreads
                double w1, h1, w2 = 0, h2 = 0;
                getExtents(i, w1, h1);
                if (i + 1 < N)
                    getExtents(i + 1, w2, h2);

                m_page_offsets[i] = cursor;
                if (i + 1 < N)
                    m_page_offsets[i + 1] = cursor;

                maxCross = std::max(maxCross, w1 + w2);
                cursor += std::max(h1, h2) + spacingScene;
                i += 2;
            }
        }
    }
    else if (m_layout_mode == LayoutMode::GRID)
    {
        // Rows of m_grid_columns pages, side by side; a row is as tall as its
        // tallest page and as wide as its pages plus the gaps between them.
        const int C = m_grid_columns;
        for (int i = 0; i < N; i += C)
        {
            const int end = std::min(i + C, N);
            double rowW = 0.0, rowH = 0.0;
            for (int p = i; p < end; ++p)
            {
                double w, h;
                getExtents(p, w, h);
                m_page_offsets[p] = cursor;
                rowW += w;
                rowH = std::max(rowH, h);
            }
            rowW += spacingScene * (end - i - 1);
            maxCross = std::max(maxCross, rowW);
            cursor += rowH + spacingScene;
        }
    }
    else
    {
        if (m_thumbnail_mode && m_thumbnail_label_height == 0.0)
        {
            QFont font;
            font.setPointSizeF(m_config.thumbnail.font_size);
            const QFontMetricsF metrics(font);
            m_thumbnail_label_height
                = metrics.height() + (metrics.height() * 0.25) + 10.0;
        }

        const bool horizontal = (m_layout_mode == LayoutMode::HORIZONTAL);
        for (int i = 0; i < N; ++i)
        {
            m_page_offsets[i] = cursor;
            double w, h;
            getExtents(i, w, h);
            cursor += (horizontal ? w : h) + spacingScene;

            if (m_thumbnail_mode)
                cursor += m_thumbnail_label_height;

            maxCross = std::max(maxCross, horizontal ? h : w);
        }
    }

    m_page_offsets[N]       = cursor;
    m_max_page_cross_extent = maxCross;
    invalidateVisiblePagesCache();
    startNextTrimBox();
}

DocumentView::PageList
DocumentView::getPreloadPages(const std::set<int> &visiblePages) noexcept
{
    if (visiblePages.empty())
        return {};

    const int numPages = m_model->numPages();
    if (numPages <= 0)
        return {};

    const int firstVisible = *visiblePages.begin();
    const int lastVisible  = *visiblePages.rbegin();

    // Use the stride of the current page as the preload lookahead distance
    const double preloadDistance
        = pageStride(std::clamp(m_pageno, 0, numPages - 1))
          * m_config.behavior.preload_pages;

    const double ahead  = m_page_offsets[lastVisible] + preloadDistance;
    const double behind = m_page_offsets[firstVisible] - preloadDistance;

    // Pages before the visible ones are found nearest-first, so they are
    // reversed to keep the list sorted.
    PageList preloadPages;
    for (int p = firstVisible - 1; p >= 0; --p)
    {
        if (m_page_offsets[p] < behind)
            break;
        preloadPages.push_back(p);
    }
    std::reverse(preloadPages.begin(), preloadPages.end());

    for (int p = lastVisible + 1; p < numPages; ++p)
    {
        if (m_page_offsets[p] > ahead)
            break;
        preloadPages.push_back(p);
    }

    return preloadPages;
}

// Update the scene rect based on number of pages and page stride
void
DocumentView::updateSceneRect() noexcept
{
    const double viewW = m_gview->viewport()->width();
    const double viewH = m_gview->viewport()->height();

    // Compute the full layout rect without touching the view yet.
    QRectF layoutRect;
    if (m_layout_mode == LayoutMode::SINGLE)
    {
        const QSizeF page    = pageSceneSize(m_pageno);
        const double xMargin = std::max(0.0, (viewW - page.width()) / 2.0);
        const double yMargin = std::max(0.0, (viewH - page.height()) / 2.0);
        const double sceneW  = std::max(viewW, page.width());
        const double sceneH  = std::max(viewH, page.height());
        layoutRect           = QRectF(-xMargin, -yMargin, sceneW, sceneH);
    }
    else if (m_layout_mode == LayoutMode::HORIZONTAL)
    {
        const double totalWidth = totalPageExtent();
        const double sceneH     = std::max(viewH, m_max_page_cross_extent);
        const double xMargin    = std::max(0.0, (viewW - totalWidth) / 2.0);
        const double yMargin
            = std::max(0.0, (viewH - pageSceneSize(m_pageno).height()) / 2.0);
        layoutRect
            = QRectF(-xMargin, -yMargin, totalWidth + 2.0 * xMargin, sceneH);
    }
    else if (m_layout_mode == LayoutMode::BOOK
             || m_layout_mode == LayoutMode::GRID)
    {
        const double totalHeight  = totalPageExtent();
        const double sceneW       = std::max(viewW, m_max_page_cross_extent);
        const double cappedSceneW = std::min(sceneW, 20000.0);
        const double yMargin
            = std::max(0.0, (viewH - pageSceneSize(m_pageno).height()) / 2.0);
        layoutRect
            = QRectF(0, -yMargin, cappedSceneW, totalHeight + 2.0 * yMargin);
    }
    else
    {
        // VERTICAL
        double totalHeight  = totalPageExtent();
        const double sceneW = std::max(viewW, m_max_page_cross_extent);
        const double yMargin
            = std::max(0.0, (viewH - pageSceneSize(m_pageno).height()) / 2.0);

        layoutRect = QRectF(0, -yMargin, sceneW, totalHeight + 2.0 * yMargin);

        if (m_thumbnail_mode)
            layoutRect = layoutRect.united(m_gscene->itemsBoundingRect());
    }

    // Always keep the layout rect up to date for page positioning.
    m_layout_scene_rect = layoutRect;

    if (m_is_narrow)
    {
        // Only make one setSceneRect call to avoid double scroll-signal firing
        // that would create a render loop (each setSceneRect can change the
        // scrollbar value and restart the render timer).
        const QRectF nr = narrowSceneRect();
        if (nr.isValid())
            m_gview->setSceneRect(nr);
        else
            m_gview->setSceneRect(layoutRect);
    }
    else
    {
        m_gview->setSceneRect(layoutRect);
    }
}

bool
DocumentView::scenePosToPage(QPointF scenePos, int &pageno,
                             QPointF &pagePoint) const noexcept
{
    GraphicsImageItem *item = nullptr;
    if (!pageAtScenePos(scenePos, pageno, item) || !item)
        return false;

    const fz_point pt
        = m_model->toPDFSpace(pageno, item->mapFromScene(scenePos));
    pagePoint = QPointF(pt.x, pt.y);
    return true;
}

bool
DocumentView::pagePosToScene(int pageno, QPointF pagePoint,
                             QPointF &scenePos) const noexcept
{
    const GraphicsImageItem *item = m_page_items_hash.value(pageno, nullptr);
    if (!item)
        return false;

    const QPointF local = m_model->toPixelSpace(
        pageno, fz_point{float(pagePoint.x()), float(pagePoint.y())});
    scenePos = item->mapToScene(local);
    return true;
}

int
DocumentView::nearestPageToScenePos(QPointF scenePos) const noexcept
{
    const int N = m_model->numPages();
    if (N <= 0)
        return -1;
    if (m_layout_mode == LayoutMode::SINGLE)
        return m_pageno;
    if (m_page_offsets.size() < static_cast<size_t>(N) + 1)
        return -1;

    const double coord = (m_layout_mode == LayoutMode::HORIZONTAL)
                             ? scenePos.x()
                             : scenePos.y();
    const auto it      = std::upper_bound(m_page_offsets.cbegin(),
                                          m_page_offsets.cend(), coord);
    return std::clamp(
        static_cast<int>(std::distance(m_page_offsets.cbegin(), it) - 1), 0,
        N - 1);
}

bool
DocumentView::pageAtScenePos(QPointF scenePos, int &outPageIndex,
                             GraphicsImageItem *&outPageItem) const noexcept
{
    outPageIndex = -1;
    outPageItem  = nullptr;

    const int N = m_model->numPages();
    if (N <= 0 || m_page_offsets.size() < static_cast<size_t>(N) + 1)
        return false;

    if (m_layout_mode == LayoutMode::SINGLE)
    {
        auto it = m_page_items_hash.find(m_pageno);
        if (it != m_page_items_hash.end() && it.value()
            && it.value()->sceneBoundingRect().contains(scenePos))
        {
            outPageIndex = m_pageno;
            outPageItem  = it.value();
            return true;
        }
        return false;
    }

    // pageOffset(i) is the main-axis start of page i.
    // upper_bound(coord) gives the first entry strictly greater than coord,
    // so the page that owns coord is one slot before that iterator.
    const double coord = (m_layout_mode == LayoutMode::HORIZONTAL)
                             ? scenePos.x()
                             : scenePos.y();

    const auto it1 = std::upper_bound(m_page_offsets.cbegin(),
                                      m_page_offsets.cend(), coord);
    // Candidate is the page whose slot contains coord on the main axis.
    int candidate
        = static_cast<int>(std::distance(m_page_offsets.cbegin(), it1) - 1);
    candidate = std::clamp(candidate, 0, N - 1);

    // ── Try candidate, then expand outward
    // With variable page sizes the binary search is exact for the main
    // axis, but the cross-axis check (sceneBoundingRect) can still miss
    // e.g. during a zoom animation frame. Expanding ±1 covers that
    // transient case without ever needing more — the binary search already
    // pins the main-axis page correctly, so ±1 is now a genuine safety net
    // rather than the primary mechanism.

    std::vector<int> candidates;
    if (m_layout_mode == LayoutMode::BOOK)
    {
        candidates.push_back(candidate);
        // Spread partner
        if (candidate == 0)
        {
            // Cover is alone, but check page 1 as neighbor
            candidates.push_back(1);
        }
        else if (candidate % 2 != 0)
        {
            // Odd page (left side) → partner is candidate+1
            candidates.push_back(candidate + 1);
            candidates.push_back(candidate - 1);
        }
        else
        {
            // Even page (right side) → partner is candidate-1
            candidates.push_back(candidate - 1);
            candidates.push_back(candidate + 1);
        }
    }
    else if (m_layout_mode == LayoutMode::GRID)
    {
        // Every page of the row at that height; the one under the point is
        // found by the bounding-rect test below.
        for (int p = gridRowStart(candidate); p < gridRowEnd(candidate); ++p)
            candidates.push_back(p);
    }
    else
    {
        candidates = {candidate, candidate - 1, candidate + 1};
    }

    for (int pg : candidates)
    {
        if (pg < 0 || pg >= N)
            continue;
        auto jt = m_page_items_hash.find(pg);
        if (jt != m_page_items_hash.end() && jt.value()
            && jt.value()->sceneBoundingRect().contains(scenePos))
        {
            outPageIndex = pg;
            outPageItem  = jt.value();
            return true;
        }
    }

    return false;
}

void
DocumentView::clearVisiblePages() noexcept
{
    for (auto it = m_page_items_hash.begin(); it != m_page_items_hash.end();
         ++it)
    {
        GraphicsImageItem *item = it.value();
        if (item->scene() == m_gscene)
        {
            m_gscene->removeItem(item);
            delete item;
        }
    }
    m_page_items_hash.clear();
    m_placeholder_pages.clear();
    m_preload_pages.clear();
}

void
DocumentView::clearVisibleLinks() noexcept
{
    if (!m_model->supports_links())
        return;
    for (auto it = m_page_links_hash.begin(); it != m_page_links_hash.end();
         ++it)
    {
        for (auto *link : it.value())
        {
            if (link->scene() == m_gscene)
                m_gscene->removeItem(link);
            delete link;
        }
    }
    m_page_links_hash.clear();
}

void
DocumentView::clearVisibleAnnotations() noexcept
{
    if (!m_model->supports_annotations())
        return;
    for (auto it = m_page_annotations_hash.begin();
         it != m_page_annotations_hash.end(); ++it)
    {
        for (auto *annot : it.value())
        {
            if (annot->scene() == m_gscene)
                m_gscene->removeItem(annot);
            delete annot;
        }
    }
    m_page_annotations_hash.clear();
}

// Private helper — O(log N), call only in multi-page modes.
int
DocumentView::pageAtAxisCoord(double coord) const noexcept
{

    const auto it = std::upper_bound(m_page_offsets.cbegin(),
                                     m_page_offsets.cend(), coord);
    const int candidate
        = static_cast<int>(std::distance(m_page_offsets.cbegin(), it) - 1);

    const int numPages = m_model->numPages();
    if (numPages <= 0)
        return 0;

    const int page = std::clamp(candidate, 0, numPages - 1);

    // The pages of a row share an offset, so the search lands on the last
    // one; the row is represented by its first.
    return m_layout_mode == LayoutMode::GRID ? gridRowStart(page) : page;
}

void
DocumentView::updateCurrentPage() noexcept
{
    ensureVisiblePagePlaceholders();

#ifndef NDEBUG
    qDebug()
        << "DocumentView::updateCurrentPage(): Updating current page based "
        << "on scroll position. Current page:" << m_pageno + 1;
#endif

    if (m_layout_mode == LayoutMode::SINGLE)
    {
        emit currentPageChanged(m_pageno + 1);
        return;
    }

    const int viewportHalf = (m_layout_mode == LayoutMode::HORIZONTAL)
                                 ? m_gview->viewport()->width() / 2
                                 : m_gview->viewport()->height() / 2;

    const int scrollPos = (m_layout_mode == LayoutMode::HORIZONTAL)
                              ? m_hscroll->value()
                              : m_vscroll->value();

    // Map the viewport centre into scene coordinates on the layout axis.
    // QGraphicsView scroll values are in scene-pixel units, so this is
    // direct.
    const double centerCoord = static_cast<double>(scrollPos + viewportHalf);

    const int new_page = pageAtAxisCoord(centerCoord);
    if (new_page == m_pageno)
        return;

    m_pageno = new_page;
    emit currentPageChanged(new_page + 1);

    // Reset index when scrolling into a new page
    if (m_visual_line_mode)
    {
        m_visual_line_index = -1;
        snapVisualLine(false);
    }

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnPageChanged);
#endif
}

void
DocumentView::ensureVisiblePagePlaceholders() noexcept
{
    const std::set<int> &visiblePages = getVisiblePages();

    // Quick check - if we already have all pages, return early
    bool allExist = true;
    for (int pageno : visiblePages)
    {
        if (!m_page_items_hash.contains(pageno))
        {
            allExist = false;
            break;
        }
    }

    if (allExist)
        return;

    for (int pageno : visiblePages)
    {
        if (!m_page_items_hash.contains(pageno))
            createAndAddPlaceholderPageItem(pageno);
    }
}

void
DocumentView::clearDocumentItems() noexcept
{
    invalidateVisiblePagesCache();
    m_page_render_keys.clear();
    m_needs_render.clear();
    m_fast_aa_pages.clear();

    // Reset narrow state when document is cleared
    m_is_narrow   = false;
    m_narrow_page = -1;
    m_gview->clearNarrowRect();

    m_page_annotations_hash.clear();
    m_page_links_hash.clear();
    m_page_items_hash.clear();
    m_search_items.clear();
    cancelAllRenders();
    cancelBackdrops();
    cancelMinimapPicture();
    m_minimap_whole = {};
    m_minimap_whole_key.clear();
    m_page_revisions.clear();
    m_placeholder_pages.clear();
    m_preload_pages.clear();

    // Remove all items from scene EXCEPT the persistent ones
    // (selection path, search hit, etc.)
    const auto items = m_gscene->items();
    for (auto *item : items)
    {
        if (item != m_selection_path_item && item != m_current_search_hit_item
            && item != m_jump_marker && item != m_visual_line_item)
        {
            // The caret items are deleted here too, and the blink timer and
            // the locate animation keep using them: forget them (renderCaret()
            // makes them again) instead of leaving dangling pointers
            if (item == m_caret_item)
                m_caret_item = nullptr;
            if (item == m_caret_locate_item)
                m_caret_locate_item = nullptr;
            m_gscene->removeItem(item);
            delete item;
        }
    }

    ClearTextSelection();
    m_gscene->setSceneRect(QRectF()); // Reset scene bounds
}

void
DocumentView::cancelAllRenders() noexcept
{
    m_pending_renders.clear();
    m_visible_render_queue.clear();
    m_render_queue.clear();
    for (auto &token : m_inflight_renders)
        token->cancel();
    m_inflight_renders.clear();
}

// Request rendering of a specific page (ASYNC)
void
DocumentView::requestPageRender(int pageno, bool force, bool visible) noexcept
{
    // Dragging in the minimap: pages that have a render keep it (and their
    // backdrop) until the button is released.
    if (m_minimap_dragging && !force)
    {
        const GraphicsImageItem *item
            = m_page_items_hash.value(pageno, nullptr);
        if (item && !item->isNull() && !m_placeholder_pages.contains(pageno))
            return;
    }

    if (!force && m_pending_renders.contains(pageno))
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::requestPageRender(): Requesting page render for "
                "pageno = "
             << pageno;
#endif

    // A forced re-request supersedes any render of this page already running.
    if (auto it = m_inflight_renders.find(pageno);
        it != m_inflight_renders.end())
    {
        it.value()->cancel();
        m_inflight_renders.erase(it);
    }

    if (rtrace::enabled())
    {
        if (m_trace_burst_start < 0)
        {
            m_trace_burst_start = rtrace::nowMs();
            m_trace_requests    = 0;
        }
        ++m_trace_requests;
        rtrace::log("request", "page=%d visible=%d force=%d", pageno,
                    visible ? 1 : 0, force ? 1 : 0);
    }

    m_needs_render.insert(pageno);
    m_pending_renders.insert(pageno);
    if (visible)
        m_visible_render_queue.enqueue(pageno);
    else
        m_render_queue.enqueue(pageno);
    createAndAddPlaceholderPageItem(pageno);
    startNextRenderJob();
}

void
DocumentView::renderPageFromImage(int pageno, QImage image, QSize fullSize,
                                  QRect region, bool keepOldPicture) noexcept
{
    // Remove old item (placeholder OR real page) BEFORE adding the new
    // item, since createAndAddPageItem overwrites the hash entry.  Without
    // this, re-renders after zoom leave orphaned items in the scene
    // (visible stale pages and unbounded memory growth).
#ifndef NDEBUG
    qDebug()
        << "DocumentView::renderPageFromImage(): Rendering page from image "
        << "for pageno = " << pageno;
#endif
    // The item that is there (a placeholder or an earlier render) is reused:
    // only its pixels, scale and position change. That keeps it in the scene
    // (no removal, deletion and re-insertion per render), and its highlight.
    GraphicsImageItem *existing = m_page_items_hash.value(pageno, nullptr);
    if (existing && existing->scene() == m_gscene)
    {
        // A fresh item starts unscaled; repositionPages() sets the scale.
        existing->setTransform(QTransform());
        existing->setScale(1.0);
        if (fullSize.isValid() && !region.isEmpty())
        {
            // Zoomed in until only a part is drawn: what was there stays
            // underneath until the backdrop is ready.
            const QImage old
                = keepOldPicture && !existing->isPartial()
                          && !m_placeholder_pages.contains(pageno)
                      ? existing->image()
                      : QImage();
            existing->setPartialImage(std::move(image), fullSize, region);
            if (!old.isNull())
                existing->setBackdrop(old, backdropLook(pageno)
                                               + QStringLiteral("|old"));
        }
        else
            existing->setImage(std::move(image));
        m_placeholder_pages.remove(pageno);
        positionPageItem(existing, pageno);
        if (m_thumbnail_mode && m_config.thumbnail.page_numbers)
            existing->setPageNumber(pageno, m_config.thumbnail.font_size);
        existing->show(); // a hidden preload item becomes the real one
        m_preload_pages.remove(pageno);
    }
    else
    {
        m_page_items_hash.remove(pageno);
        createAndAddPageItem(pageno, std::move(image), fullSize, region);
    }

    updatePageBackdrop(pageno);
    m_needs_render.remove(pageno);

    // The item's pixels changed — force one recompute.
    m_cached_hit_page_item = nullptr;
    clearLinksForPage(pageno);
    clearAnnotationsForPage(pageno);
    clearSearchItemsForPage(pageno);

    // If this is the narrow page, refresh the dim overlay and scene rect so
    // they reflect the new page geometry (e.g. after rotation re-render).
    if (m_is_narrow && pageno == m_narrow_page)
        refreshNarrowVisuals();

    // Detect when a page's true dimensions differ from what cachePageStride()
    // assumed (e.g. cover page is a different size than content pages). In
    // that case the cached offsets are wrong and gaps between pages disappear
    // visually. Flag for a re-layout on the next renderPages() pass.
    if (!m_page_layout_stale && m_layout_mode != LayoutMode::SINGLE
        && m_layout_mode != LayoutMode::BOOK
        && m_layout_mode != LayoutMode::GRID
        && pageno + 1 < static_cast<int>(m_page_offsets.size()))
    {
        const bool hz           = (m_layout_mode == LayoutMode::HORIZONTAL);
        const QSizeF sz         = pageSceneSize(pageno);
        const double trueExtent = hz ? sz.width() : sz.height();
        const double usedStride
            = m_page_offsets[pageno + 1] - m_page_offsets[pageno];
        const double trueStride = trueExtent + m_spacing * m_current_zoom;
        if (std::abs(usedStride - trueStride) > 0.5)
            m_page_layout_stale = true;
    }
}

QString
DocumentView::backdropLook(int pageno) const noexcept
{
    const QSizeF pts = m_model->pageSizePts(pageno);
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9")
        .arg(pageno)
        .arg(m_model->rotation())
        .arg(m_model->invertColor())
        .arg(m_model->foregroundColor())
        .arg(m_model->backgroundColor())
        .arg(m_model->isFlippedH())
        .arg(m_model->isFlippedV())
        .arg(pts.width())
        .arg(pts.height());
}

QString
DocumentView::backdropKey(int pageno) const noexcept
{
    return backdropLook(pageno) + QStringLiteral("|r%1").arg(
               m_page_revisions.value(pageno, 0));
}

void
DocumentView::updatePageBackdrop(int pageno) noexcept
{
    GraphicsImageItem *item = m_page_items_hash.value(pageno, nullptr);
    if (!item)
        return;

    // Only a partial page has anything to cover; free it otherwise.
    if (!item->isPartial() || m_model->isImage())
    {
        item->setBackdrop({});
        m_backdrop_queue.remove(pageno);
        if (m_backdrop_cancel && m_backdrop_pageno == pageno)
            m_backdrop_cancel->cancel();
        return;
    }

    const QString key = backdropKey(pageno);
    if (item->backdropKey() == key)
        return;

    // Until the new one is drawn, a picture of older content is better than
    // none, but not one that is turned or coloured differently.
    if (!item->backdropKey().startsWith(backdropLook(pageno) + u'|'))
        item->setBackdrop({});

    if (m_backdrop_cancel && m_backdrop_pageno == pageno
        && !m_backdrop_cancel->cancelled())
    {
        if (m_backdrop_key == key)
            return; // being drawn
        m_backdrop_cancel->cancel();
    }

    m_backdrop_queue.insert(pageno);
    startNextBackdrop();
}

void
DocumentView::startNextBackdrop() noexcept
{
    while (!m_backdrop_cancel && !m_backdrop_queue.isEmpty())
    {
        // The page nearest the current one first
        const int pageno = *std::min_element(
            m_backdrop_queue.cbegin(), m_backdrop_queue.cend(),
            [this](int a, int b)
        { return std::abs(a - m_pageno) < std::abs(b - m_pageno); });
        m_backdrop_queue.remove(pageno);

        const GraphicsImageItem *item
            = m_page_items_hash.value(pageno, nullptr);
        const QSizeF pts = m_model->pageSizePts(pageno);
        if (!item || !item->isPartial() || pts.width() <= 0
            || pts.height() <= 0)
            continue;

        // About 1024 pixels along the longest side: readable text for a
        // preview, cheap to draw.
        constexpr double kBackdropPx = 1024.0;
        const double dpi
            = 72.0 * kBackdropPx / qMax(pts.width(), pts.height());

        const auto cancel = std::make_shared<RenderCancel>();
        m_backdrop_pageno = pageno;
        m_backdrop_key    = backdropKey(pageno);
        m_backdrop_cancel = cancel;

        auto *watcher = new QFutureWatcher<QImage>(this);
        connect(watcher, &QFutureWatcher<QImage>::finished, this,
                [this, watcher, cancel, pageno, key = m_backdrop_key]()
        {
            watcher->deleteLater();
            m_backdrop_cancel.reset();

            // If the page changed meanwhile, its next render asks again.
            GraphicsImageItem *page = m_page_items_hash.value(pageno, nullptr);
            if (!cancel->cancelled() && page && page->isPartial()
                && backdropKey(pageno) == key)
            {
                // A failed one (null) keeps the key too, so that it is not
                // tried over and over.
                page->setBackdrop(watcher->result(), key);
            }
            startNextBackdrop();
        });
        watcher->setFuture(m_model->renderPtsRegionAsync(
            pageno, QRectF(QPointF(0, 0), pts), float(dpi), cancel));
    }
}

void
DocumentView::cancelBackdrops() noexcept
{
    m_backdrop_queue.clear();
    if (m_backdrop_cancel)
        m_backdrop_cancel->cancel();
}

void
DocumentView::createAndAddPlaceholderPageItem(int pageno) noexcept
{
    if (m_page_items_hash.contains(pageno))
        return;

    const QSizeF logicalSize = pageSceneSize(pageno);
    if (logicalSize.isEmpty())
        return;

    // Create a minimal 1x1 image for placeholder (memory efficient)
    QImage img(1, 1, QImage::Format_RGB32);
    img.fill(m_model->invertColor() ? Qt::black : Qt::white);

    auto *pageItem = new GraphicsImageItem();
    pageItem->setImage(img);
    pageItem->setTransform(
        QTransform::fromScale(logicalSize.width() / img.width(),
                              logicalSize.height() / img.height()));

    const double pageW = logicalSize.width();
    const double pageH = logicalSize.height();
    const QRectF sr    = m_layout_scene_rect.isValid() ? m_layout_scene_rect
                                                       : m_gview->sceneRect();

    if (m_layout_mode == LayoutMode::HORIZONTAL)
    {
        const double yOffset = (m_max_page_cross_extent - pageH) / 2.0;
        const double xPos    = pageOffset(pageno);
        pageItem->setPos(xPos, yOffset);
    }
    else if (m_layout_mode == LayoutMode::SINGLE)
    {
        const double xPos = sr.x() + (sr.width() - pageW) / 2.0;
        const double yPos = sr.y() + (sr.height() - pageH) / 2.0;
        pageItem->setPos(xPos, yPos);
    }
    else
    {
        // BOOK or TOP_TO_BOTTOM
        pageItem->setPos(pageXOffset(pageno, pageW, sr.width()),
                         pageOffset(pageno));
    }

    m_gscene->addItem(pageItem);
    m_page_items_hash[pageno] = pageItem;
    m_placeholder_pages.insert(pageno);
}

void
DocumentView::startNextTrimBox() noexcept
{
    if (!m_trim_margins || m_trim_cancel || m_model->isImage()
        || m_model->fileType() == Model::FileType::DJVU)
        return;

    const int N = m_model->numPages();
    if (N <= 0)
        return;

    // Another document, or this one was reloaded: all boxes are to be worked
    // out again. Those of before a reload stay in use until then, as they are
    // most likely still right.
    if (const int generation = m_model->contentBBoxGeneration();
        generation != m_trim_generation)
    {
        m_trim_generation = generation;
        m_new_trim_boxes.clear();
        m_trim_todo.clear();
        for (int p = 0; p < N; ++p)
            m_trim_todo.insert(m_trim_todo.end(), p);
    }
    if (m_trim_todo.empty())
        return;

    // The page nearest the current one
    auto it = m_trim_todo.lower_bound(m_pageno);
    if (it == m_trim_todo.end()
        || (it != m_trim_todo.begin()
            && m_pageno - *std::prev(it) < *it - m_pageno))
        --it;
    const int pageno = *it;

    const auto cancel = std::make_shared<RenderCancel>();
    m_trim_cancel     = cancel;

    auto *watcher = new QFutureWatcher<Model::ContentBBox>(this);
    connect(watcher, &QFutureWatcher<Model::ContentBBox>::finished, this,
            [this, watcher, cancel, pageno, generation = m_trim_generation]()
    {
        watcher->deleteLater();
        m_trim_cancel.reset();

        // Without a result it was stopped: the page is still to be done.
        if (watcher->future().resultCount() > 0
            && generation == m_model->contentBBoxGeneration())
        {
            m_trim_todo.erase(pageno);
            m_new_trim_boxes.insert(pageno, watcher->future().resultAt(0));
            if (!m_trim_timer->isActive())
                m_trim_timer->start();
        }
        startNextTrimBox();
    });
    watcher->setFuture(m_model->contentBBoxAsync(pageno, cancel));
}

void
DocumentView::cancelTrimBoxes() noexcept
{
    m_trim_timer->stop();
    if (m_trim_cancel)
        m_trim_cancel->cancel();
}

void
DocumentView::applyTrimBoxes() noexcept
{
    if (!m_trim_margins || m_new_trim_boxes.isEmpty()
        || m_trim_generation != m_model->contentBBoxGeneration())
        return;

    // Do not move the page away under something that is being dragged
    if (QGuiApplication::mouseButtons() != Qt::NoButton)
    {
        m_trim_timer->start();
        return;
    }

    bool changed = false;
    for (auto it = m_new_trim_boxes.cbegin(); it != m_new_trim_boxes.cend();
         ++it)
    {
        const auto old = m_trim_boxes.constFind(it.key());
        const auto &b  = it.value();
        if (old != m_trim_boxes.cend() && old->x0 == b.x0 && old->y0 == b.y0
            && old->x1 == b.x1 && old->y1 == b.y1)
            continue;
        m_trim_boxes.insert(it.key(), b);
        changed = true;
    }
    m_new_trim_boxes.clear();

    if (changed)
        relayoutKeepingView();
}

void
DocumentView::handlePageSizesChanged() noexcept
{
    m_page_sizes_changed = true;
    if (!m_asleep) // else endSleep() starts it, so that nothing is drawn now
        m_page_sizes_timer->start(0);
}

void
DocumentView::applyPageSizes() noexcept
{
    if (!m_page_sizes_changed || m_asleep)
        return;

    // Do not move the page away under something that is being dragged
    if (QGuiApplication::mouseButtons() != Qt::NoButton)
    {
        m_page_sizes_timer->start(100);
        return;
    }

    m_page_sizes_changed = false;
    if (m_model->numPages() > 0 && !m_model->isImage())
        relayoutKeepingView();
}

void
DocumentView::relayoutKeepingView() noexcept
{
    // What to hold on to: the point of the page in the middle of the view, or
    // of the nearest page if the middle is in a gap or a margin.
    const QPointF middle
        = m_gview->mapToScene(m_gview->viewport()->rect()).boundingRect()
              .center();
    int anchorPage          = -1;
    GraphicsImageItem *item = nullptr;
    if (!pageAtScenePos(middle, anchorPage, item) || !item)
    {
        anchorPage = nearestPageToScenePos(middle);
        item       = m_page_items_hash.value(anchorPage, nullptr);
    }
    bool onPage    = item && !m_placeholder_pages.contains(anchorPage);
    QPointF anchor = onPage ? item->mapFromScene(middle) : QPointF();

    // Still where the last update left it: hold on to the same point
    if (const LayoutAnchor &last = m_layout_anchor;
        last.pageno >= 0
        && last.scroll == QPoint(m_hscroll->value(), m_vscroll->value())
        && last.viewport == m_gview->viewport()->size()
        && last.layout == m_layout_mode && last.look == currentPageRenderKey()
        && m_page_items_hash.value(last.pageno, nullptr)
        && !m_placeholder_pages.contains(last.pageno))
    {
        anchorPage = last.pageno;
        anchor     = last.point;
        onPage     = true;
    }
    const QPointF anchorSlot = anchorPage >= 0 ? pageScenePos(anchorPage)
                                               : QPointF();

    // The selection is kept in scene coordinates
    const auto *selStart
        = m_page_items_hash.value(m_selection_start_page, nullptr);
    const auto *selEnd = m_page_items_hash.value(m_selection_end_page, nullptr);
    const bool keepSelection = hasTextSelection() && selStart && selEnd;
    const QPointF selFrom
        = keepSelection ? selStart->mapFromScene(m_selection_start) : QPointF();
    const QPointF selTo
        = keepSelection ? selEnd->mapFromScene(m_selection_end) : QPointF();

    m_gview->setUpdatesEnabled(false);
    m_gscene->blockSignals(true);
    m_vscroll->blockSignals(true);
    m_hscroll->blockSignals(true);

    cachePageStride();
    updateSceneRect();

    QHash<int, QPointF> moved;
    for (auto it = m_page_items_hash.cbegin(); it != m_page_items_hash.cend();
         ++it)
    {
        const int pageno        = it.key();
        GraphicsImageItem *page = it.value();
        if (!page)
            continue;
        if (m_placeholder_pages.contains(pageno))
        {
            const QSizeF size = pageSceneSize(pageno);
            const QImage &img = page->image();
            if (!img.isNull())
                page->setTransform(
                    QTransform::fromScale(size.width() / img.width(),
                                          size.height() / img.height()));
        }

        // Page coordinates stay as they are, so what lies on the page moves
        // along with it.
        const QPointF before = page->pos();
        positionPageItem(page, pageno);
        const QPointF by = page->pos() - before;
        if (by.isNull())
            continue;
        moved.insert(pageno, by);
        for (auto *link : m_page_links_hash.value(pageno))
            link->moveBy(by.x(), by.y());
        for (auto *annot : m_page_annotations_hash.value(pageno))
            annot->moveBy(by.x(), by.y());
        if (auto *hits = m_search_items.value(pageno, nullptr))
            hits->moveBy(by.x(), by.y());
    }

    m_vscroll->blockSignals(false);
    m_hscroll->blockSignals(false);
    m_gscene->blockSignals(false);
    m_gview->setUpdatesEnabled(true);

    if (keepSelection)
    {
        m_selection_start = selStart->mapToScene(selFrom);
        m_selection_end   = selEnd->mapToScene(selTo);
        updateSelectionPath(m_selection_start, m_selection_end,
                            m_selection_start_page, m_selection_end_page);
    }

    if (anchorPage >= 0)
    {
        const auto *page = m_page_items_hash.value(anchorPage, nullptr);
        m_gview->centerOn(onPage && page
                              ? page->mapToScene(anchor)
                              : middle + pageScenePos(anchorPage) - anchorSlot);
    }
    m_layout_anchor          = {};
    m_layout_anchor.pageno   = onPage ? anchorPage : -1;
    m_layout_anchor.point    = anchor;
    m_layout_anchor.scroll   = {m_hscroll->value(), m_vscroll->value()};
    m_layout_anchor.viewport = m_gview->viewport()->size();
    m_layout_anchor.layout   = m_layout_mode;
    m_layout_anchor.look     = currentPageRenderKey();

    // The scene rect may have changed the scroll values while their signals
    // were blocked, and the view only learns of it through them. Not before
    // the view is back in place, or it would pass by other pages.
    emit m_vscroll->valueChanged(m_vscroll->value());
    emit m_hscroll->valueChanged(m_hscroll->value());

    m_cached_hit_page_item = nullptr;
    updateCurrentHitHighlight();
    renderSearchHitsInScrollbar();
    if (m_visual_line_mode)
        snapVisualLine(false);
    if (m_caret_item && moved.contains(m_caret_pageno))
        m_caret_item->setPath(
            m_caret_item->path().translated(moved.value(m_caret_pageno)));
    if (m_is_narrow)
        refreshNarrowVisuals();

    ensureVisiblePagePlaceholders();
    refreshVisiblePages();
}

// Where the current layout puts a page.
QPointF
DocumentView::pageScenePos(int pageno) const noexcept
{
    // Logical scene size of the rendered image.
    const QSizeF logicalSize = pageSceneSize(pageno);
    const double pageW       = logicalSize.width();
    const double pageH       = logicalSize.height();
    const QRectF sr = m_layout_scene_rect.isValid() ? m_layout_scene_rect
                                                    : m_gview->sceneRect();

    if (m_layout_mode == LayoutMode::HORIZONTAL)
        return {pageOffset(pageno), (m_max_page_cross_extent - pageH) / 2.0};

    if (m_layout_mode == LayoutMode::SINGLE)
        return {sr.x() + (sr.width() - pageW) / 2.0,
                sr.y() + (sr.height() - pageH) / 2.0};

    // TOP_TO_BOTTOM & BOOK
    return {pageXOffset(pageno, pageW, sr.width()), pageOffset(pageno)};
}

// Puts the top left corner of what an item shows of its page at `pos`.
static void
placeShownPart(GraphicsImageItem *item, const QPointF &pos) noexcept
{
    item->setPos(pos - item->boundingRect().topLeft() * item->scale());
}

// Puts a page item where the current layout wants it.
void
DocumentView::positionPageItem(GraphicsImageItem *pageItem, int pageno) noexcept
{
    // Placeholders have no page coordinates: they are as big as what is shown
    pageItem->setCrop(m_placeholder_pages.contains(pageno)
                          ? QRectF()
                          : pageCropFraction(pageno));
    placeShownPart(pageItem, pageScenePos(pageno));
}

void
DocumentView::createAndAddPageItem(int pageno, QImage img, QSize fullSize,
                                   QRect region) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::createAndAddPageItem(): Adding page item for "
             << "pageno = " << pageno;
#endif
    auto *pageItem = new GraphicsImageItem();
    if (fullSize.isValid() && !region.isEmpty())
        pageItem->setPartialImage(std::move(img), fullSize, region);
    else
        pageItem->setImage(std::move(img));

    m_placeholder_pages.remove(pageno);
    positionPageItem(pageItem, pageno);

    if (m_thumbnail_mode)
    {
        if (m_config.thumbnail.page_numbers)
            pageItem->setPageNumber(pageno, m_config.thumbnail.font_size);
    }

    m_gscene->addItem(pageItem);
    m_page_items_hash[pageno] = pageItem;
    m_preload_pages.remove(pageno);
}

// Apart from rounding: the picture is whole pixels wide, the page is not.
static bool
samePlace(const QTransform &a, const QTransform &b) noexcept
{
    return std::abs(a.dx() - b.dx()) < 0.01 && std::abs(a.dy() - b.dy()) < 0.01
           && qFuzzyCompare(1.0 + a.m11(), 1.0 + b.m11())
           && qFuzzyCompare(1.0 + a.m12(), 1.0 + b.m12())
           && qFuzzyCompare(1.0 + a.m21(), 1.0 + b.m21())
           && qFuzzyCompare(1.0 + a.m22(), 1.0 + b.m22());
}

// Reposition every live page item at the new zoom
void
DocumentView::repositionPages()
{
    const QRectF sr = m_layout_scene_rect.isValid() ? m_layout_scene_rect
                                                    : m_gview->sceneRect();

    // For VERTICAL, each page may have a different width so we must
    // compute the centering offset per-page inside the loop. Using a single
    // offset based on m_pageno mispositions all pages that differ in width.

    for (auto it = m_page_items_hash.begin(); it != m_page_items_hash.end();
         ++it)
    {
        const int i             = it.key();
        GraphicsImageItem *item = it.value();

        if (!item)
            continue;

        const bool isPlaceholder = m_placeholder_pages.contains(i);

        const QTransform oldTransform = item->sceneTransform();
        const QRectF oldRect          = item->boundingRect();

        double pageWidthScene  = 0.0;
        double pageHeightScene = 0.0;

        if (isPlaceholder)
        {
            // Use this page's own dimensions, not the current page's.
            const QSizeF logicalSize = pageSceneSize(i);
            const QImage &img        = item->image();
            if (!img.isNull() && img.width() > 0 && img.height() > 0)
            {
                item->setScale(1.0);
                item->setTransform(
                    QTransform::fromScale(logicalSize.width() / img.width(),
                                          logicalSize.height() / img.height()));
            }
            pageWidthScene  = logicalSize.width();
            pageHeightScene = logicalSize.height();
        }
        else
        {
            // Scale the existing image so its height matches the target
            // physical pixel height for *this* page at the new zoom level.
            // When rotated 90°/270° the rendered height corresponds to
            // the original page width, so swap the dimension used.
            const auto pageDimR = m_model->page_dimension_pts(i);
            item->setCrop(pageCropFraction(i));
            const double rot90
                = std::fmod(std::abs(m_model->rotation()), 360.0);
            const bool swapped = (rot90 == 90.0 || rot90 == 270.0);
            const double heightPts
                = swapped ? pageDimR.width_pts : pageDimR.height_pts;
            const double targetPixelHeight = heightPts * m_model->DPR()
                                             * m_current_zoom * m_model->DPI()
                                             / 72.0;

            const QImage &img = item->image();
            if (img.isNull() || img.height() == 0 || img.width() == 0)
            {
                qWarning() << "DocumentView::repositionPages(): Current image "
                           << "is null or has zero width/height for page" << i
                           << "- skipping scaling to avoid errors.";
                continue;
            }

            // height() is the whole page's pixel height even when only part
            // of it is resident.
            const double currentImageHeight
                = static_cast<double>(item->height());

            if (currentImageHeight <= 0.0)
            {
                qWarning() << "DocumentView::repositionPages(): Current image "
                           << "height is zero or negative for page" << i
                           << "- skipping scaling to avoid division by zero.";
                continue; // avoid division by zero
            }

            // An image already rendered for this zoom is whole pixels (e.g.
            // 476 for a 475.7 target); stretching it to the exact target on
            // a same-zoom layout pass (a repeated fit) would only resample
            // it and make it soft, and no new render would follow.
            if (m_page_render_keys.value(i) == currentPageRenderKey()
                && !m_pending_renders.contains(i))
                item->setScale(1.0);
            else
                item->setScale(targetPixelHeight / currentImageHeight);

            pageWidthScene  = item->boundingRect().width() * item->scale();
            pageHeightScene = item->boundingRect().height() * item->scale();
        }

        if (m_layout_mode == LayoutMode::HORIZONTAL)
        {
            const double yOffset
                = (m_max_page_cross_extent - pageHeightScene) / 2.0;
            const double xPos = pageOffset(i);
            placeShownPart(item, {xPos, yOffset});
        }
        else if (m_layout_mode == LayoutMode::SINGLE)
        {
            placeShownPart(item,
                           {sr.x() + (sr.width() - pageWidthScene) / 2.0,
                            sr.y() + (sr.height() - pageHeightScene) / 2.0});
        }
        else // TOP_TO_BOTTOM
        {
            placeShownPart(item, {pageXOffset(i, pageWidthScene, sr.width()),
                                  pageOffset(i)});
        }

        // A page that stayed where it was keeps what is drawn over it
        if (!isPlaceholder && !m_needs_render.contains(i)
            && !m_pending_renders.contains(i)
            && m_page_render_keys.value(i) == currentPageRenderKey()
            && samePlace(item->sceneTransform(), oldTransform)
            && item->boundingRect() == oldRect)
            continue;

        clearLinksForPage(i);
        clearAnnotationsForPage(i);
        clearSearchItemsForPage(i);
        m_needs_render.insert(i);
    }

    renderSearchHitsInScrollbar();

    if (m_visual_line_mode)
        snapVisualLine(false);

    if (m_is_narrow)
        refreshNarrowVisuals();
}

void
DocumentView::stopPendingRenders() noexcept
{
    cancelAllRenders();
    cancelBackdrops();
    cancelMinimapPicture();
    cancelTrimBoxes();

    if (m_model)
    {
        m_model->waitForPendingRenders();
        // The document stays open: later renders must not count as cancelled
        m_model->m_render_cancelled.store(false, std::memory_order_release);
    }
}

// Freed memory otherwise mostly stays with the process
static void
returnFreedMemory() noexcept
{
#ifdef __GLIBC__
    // In the background, as it can take a moment
    (void)QtConcurrent::run([] { malloc_trim(0); });
#endif
}

void
DocumentView::startSleepTimer() noexcept
{
    // Sleeping empties the store
    if (m_asleep || isVisible())
        m_store_timer->stop();
    else
        m_store_timer->start();

    const int seconds = m_global.tabs.sleep_after;
    if (seconds <= 0 || m_thumbnail_mode || m_asleep || isVisible())
        m_sleep_timer->stop();
    else
        m_sleep_timer->start(seconds * 1000);
}

void
DocumentView::shrinkHiddenStore() noexcept
{
    if (m_asleep || isVisible())
        return;

    // It would only fill up again: try again later
    if (m_render_slots_used > 0)
    {
        m_store_timer->start();
        return;
    }

    m_model->shrinkStore();
    returnFreedMemory();
}

void
DocumentView::sleep() noexcept
{
    // Images and animations are drawn in their own way, from memory
    if (m_asleep || isVisible() || !m_model->success() || m_model->isImage()
        || m_model->isAnimated())
        return;

    // Something still uses the pages: try again later
    if (m_render_slots_used > 0 || !m_model->releaseCaches())
    {
        m_sleep_timer->start(qMax(5, m_global.tabs.sleep_after) * 1000);
        return;
    }

    cancelAllRenders();
    cancelBackdrops();
    cancelMinimapPicture();
    m_hq_render_timer->stop();
    m_scroll_page_update_timer->stop();
    m_aa_refine_timer->stop();
    m_fast_aa_pages.clear();

    for (auto it = m_page_items_hash.cbegin(); it != m_page_items_hash.cend();
         ++it)
    {
        GraphicsImageItem *item = it.value();
        if (!item || item->isNull() || m_placeholder_pages.contains(it.key()))
            continue;

        // One pixel in the colour of the paper, at the size of the page
        const QSize full(item->width(), item->height());
        QImage pixel(1, 1, QImage::Format_RGB32);
        pixel.setPixel(0, 0, item->image().pixel(0, 0));
        pixel.setDevicePixelRatio(item->devicePixelRatio());
        item->setBackdrop({});
        item->setPartialImage(std::move(pixel), full, QRect(0, 0, 1, 1));
    }
    m_page_render_keys.clear(); // so that every page is drawn again
    m_asleep = true;
    m_store_timer->stop();

    returnFreedMemory();
}

void
DocumentView::endSleep() noexcept
{
    if (!m_asleep)
        return;
    m_asleep = false;
    if (m_page_sizes_changed)
        m_page_sizes_timer->start(0);
    startSleepTimer(); // drawn while hidden, e.g. after a reload
}

// Helper: O(1) start position of page i in scene axis coordinates
double
DocumentView::pageOffset(int pageno) const noexcept
{
    if (pageno < 0 || pageno >= static_cast<int>(m_page_offsets.size()) - 1)
        return 0.0;
    return m_page_offsets[pageno];
}

double
DocumentView::pageXOffset(int pageno, double pageW,
                          double sceneW) const noexcept
{
    if (m_layout_mode == LayoutMode::BOOK)
    {
        const double spacingScene = m_spacing * m_current_zoom;
        const double spineX       = sceneW / 2.0;
        if (pageno == 0)
            return spineX + spacingScene; // Cover is on the right
        return (pageno % 2 != 0)
                   ? (spineX - pageW)
                   : spineX + spacingScene; // Odd=Left, Even=Right
    }
    if (m_layout_mode == LayoutMode::GRID)
    {
        // The row is centred as a whole; the page sits after those before it.
        const double gap = m_spacing * m_current_zoom;
        const int start  = gridRowStart(pageno);
        const int end    = gridRowEnd(pageno);
        double rowW      = gap * (end - start - 1);
        for (int p = start; p < end; ++p)
            rowW += pageSceneSize(p).width();
        double x = std::max(0.0, (sceneW - rowW) / 2.0);
        for (int p = start; p < pageno; ++p)
            x += pageSceneSize(p).width() + gap;
        return x;
    }
    return (sceneW - pageW) / 2.0; // Centered for Single/Top-to-Bottom
}

int
DocumentView::gridRowStart(int pageno) const noexcept
{
    return (std::max(pageno, 0) / m_grid_columns) * m_grid_columns;
}

int
DocumentView::gridRowEnd(int pageno) const noexcept
{
    return std::min(gridRowStart(pageno) + m_grid_columns, m_model->numPages());
}

// Helper: stride (extent + spacing) of a specific page
double
DocumentView::pageStride(int pageno) const noexcept
{
    if (pageno < 0 || pageno >= static_cast<int>(m_page_offsets.size()) - 1)
        return 0.0;

    if (m_layout_mode == LayoutMode::BOOK)
    {
        // Look ahead to the index of the next row
        int nextIdx = (pageno == 0) ? 1 : pageno + (pageno % 2 != 0 ? 2 : 1);
        nextIdx
            = std::min(nextIdx, static_cast<int>(m_page_offsets.size()) - 1);
        return m_page_offsets[nextIdx] - m_page_offsets[pageno];
    }

    if (m_layout_mode == LayoutMode::GRID)
    {
        // The next row starts after the last page of this one.
        const int nextIdx = std::min(
            gridRowEnd(pageno), static_cast<int>(m_page_offsets.size()) - 1);
        return m_page_offsets[nextIdx] - m_page_offsets[pageno];
    }

    return m_page_offsets[pageno + 1] - m_page_offsets[pageno];
}

QImage
DocumentView::currentPageImage() noexcept
{
    const bool plainImage = m_model->isImage();
    const int pageno      = plainImage ? 0 : m_pageno;

    if (!plainImage)
    {
        const QSizeF size = m_model->pageSizePts(pageno, true);
        if (!size.isEmpty())
        {
            const QImage image = m_model->renderPtsRegion(
                pageno, QRectF(QPointF(0, 0), size), 150.0f);
            if (!image.isNull())
                return image;
        }
    }

    // Image documents (and formats without a point-space renderer): what is
    // already on screen.
    return screenImage(pageno);
}

QImage
DocumentView::screenImage(int pageno) const noexcept
{
    GraphicsImageItem *item = m_page_items_hash.value(pageno, nullptr);
    if (!item || m_placeholder_pages.contains(pageno))
        return {};
    // Not a stretched one that is still to be replaced
    if (m_model->svgSource() && !svgIsCurrent())
        return m_model->requestImageRender(true);
    return item->imageRegion(item->visiblePixels());
}

bool
DocumentView::exportPages(const QStringList &names,
                          const std::vector<int> &pages, int dpi,
                          bool overwrite, QStringList *written, QString *error,
                          bool *existing, bool split) noexcept
{
    PageExport plan;
    if (!planExport(names, pages, dpi, overwrite, split, &plan, error,
                    existing))
        return false;
    const PageExportResult result = runPageExport(m_model, plan);
    if (!result.ok)
    {
        if (error)
            *error = result.error;
        return false;
    }
    if (written)
        *written = result.written;
    return true;
}

bool
DocumentView::planExport(const QStringList &namesIn,
                         const std::vector<int> &pages, int dpi, bool overwrite,
                         bool split, PageExport *plan, QString *error,
                         bool *existing) noexcept
{
    auto fail = [error](const QString &message)
    {
        if (error)
            *error = message;
        return false;
    };
    if (existing)
        *existing = false;

    if (!m_model || m_model->numPages() <= 0)
        return fail(tr("There is no document"));
    if (pages.empty())
        return fail(tr("No pages were given"));
    for (const int p : pages)
        if (p < 0 || p >= m_model->numPages())
            return fail(tr("There is no page %1").arg(p + 1));
    if (dpi < 10 || dpi > 1200)
        return fail(tr("The resolution must be between 10 and 1200 dpi"));

    QStringList names;
    for (const QString &n : namesIn)
        if (!n.trimmed().isEmpty())
            names << n.trimmed();
    if (names.isEmpty())
        return fail(tr("No file name was given"));

    // PNG unless a name says something else.
    for (QString &n : names)
        if (QFileInfo(n).suffix().isEmpty())
            n += QStringLiteral(".png");
    const QString suffix = QFileInfo(names.first()).suffix().toLower();
    for (const QString &n : std::as_const(names))
        if (QFileInfo(n).suffix().toLower() != suffix)
            return fail(
                tr("All the files must be of the same kind (%1)").arg(suffix));

    static const QStringList writerFormats
        = {"pdf", "svg", "txt", "text", "html", "xhtml", "cbz", "docx", "odt"};
    const bool picture
        = suffix != QLatin1String("pdf") && suffix != QLatin1String("svg")
          && QImageWriter::supportedImageFormats().contains(suffix.toLatin1());
    const bool writer = writerFormats.contains(suffix);
    if (!picture && !writer)
        return fail(
            tr("Cannot write \"%1\" files (try png, jpg, webp, bmp, tif, pdf, "
               "svg, txt, html, cbz, docx or odt)")
                .arg(suffix));
    if (!picture && suffix != QLatin1String("pdf")
        && !m_model->supportsWriterExport())
        return fail(
            tr("%1 cannot be written from an image or DjVu document (try "
               "png, jpg or pdf)")
                .arg(suffix));

    // The files that will be made. Pictures and SVG are always one file per
    // page; the other formats make one file for all the pages, unless asked to
    // `split` them.
    const bool oneFilePerPage
        = picture || suffix == QLatin1String("svg") || split;
    QStringList targets;
    if (!oneFilePerPage)
    {
        if (names.size() != 1)
            return fail(tr("%1 is one file: give one file name").arg(suffix));
        targets = names;
    }
    else if (names.size() == 1)
    {
        const int highest = *std::max_element(pages.begin(), pages.end()) + 1;
        const int width   = QString::number(highest).size();
        for (const int p : pages)
            targets << ((pages.size() == 1
                         && !page_range::hasPlaceholder(names.first()))
                            ? names.first()
                            : page_range::nameForPage(names.first(), p + 1,
                                                      width));
    }
    else if (names.size() == static_cast<qsizetype>(pages.size()))
        targets = names;
    else
        return fail(tr("Give one name, or one name for each of the %1 pages")
                        .arg(pages.size()));

    QStringList sorted = targets;
    sorted.sort();
    if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
        return fail(tr("Two pages would be written to the same file"));
    for (const QString &t : std::as_const(targets))
    {
        const QFileInfo info(t);
        if (!info.dir().exists())
            return fail(
                tr("The folder %1 does not exist").arg(info.absolutePath()));
        if (!overwrite && info.exists())
        {
            if (existing)
                *existing = true;
            return fail(tr("%1 already exists").arg(t));
        }
    }

    // Each file gets its pages (one page for pictures, SVG and split files;
    // all of them otherwise).
    plan->kind   = picture ? PageExport::Kind::Picture
                   : m_model->supportsWriterExport()
                       ? PageExport::Kind::Writer
                       : PageExport::Kind::PicturePdf;
    plan->format = suffix;
    plan->dpi    = dpi;
    plan->files.clear();
    if (oneFilePerPage)
        for (qsizetype i = 0; i < targets.size(); ++i)
            plan->files.push_back({targets.at(i), {pages[i]}});
    else
        plan->files.push_back({targets.first(), pages});

    // What only the view has. An image is read from its file again, with its
    // own pixels, but an animated one or an SVG is taken as it is shown. So is
    // the current page if nothing else works.
    if (plan->kind != PageExport::Kind::Writer)
    {
        if (m_model->isImage() && !m_model->isAnimated())
        {
            QImageReader reader(filePath());
            const QByteArray kind = reader.format();
            if (!kind.isEmpty() && kind != "svg" && kind != "svgz")
                plan->imageFile = filePath();
        }
        const int shown = m_model->isImage() ? 0 : m_pageno;
        const GraphicsImageItem *item
            = m_page_items_hash.value(shown, nullptr);
        // (All of a partly drawn page would be a huge, mostly empty picture.)
        if (item && (!m_model->supportsWriterExport() || !item->isPartial())
            && std::find(pages.begin(), pages.end(), shown) != pages.end())
            plan->screen.insert(shown, screenImage(shown));
    }
    return true;
}
