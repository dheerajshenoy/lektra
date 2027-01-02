#include "DocumentView.hpp"
#include "Minimap.hpp"

#include "Config.hpp"
#include "DispatchType.hpp"
#include "DocumentContainer.hpp"
#include "GraphicsImageItem.hpp"
#include "GraphicsView.hpp"
#include "utils.hpp"

#include <QFutureWatcher>
#include <QScopedValueRollback>
#include <algorithm>
#include <cmath>
#include <qdebug.h>
#include <qnamespace.h>
#include <qpoint.h>

static constexpr int HSCROLL_STEP = 50;
static constexpr int VSCROLL_STEP = 50;
namespace
{

bool
locationsEqual(const PageLocation &a, const PageLocation &b) noexcept
{
    return a.pageno == b.pageno && a.x == b.x && a.y == b.y;
}
} // namespace

void
DocumentView::setLayoutMode(const LayoutMode &mode) noexcept
{
    if (m_layout_mode == mode)
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::setLayoutMode(): Changing layout mode to"
             << static_cast<int>(mode);
#endif

    const auto report = qScopeGuard([this] { reportViewState(); });

    m_layout_mode = mode;
    initConnections();
    invalidateVisiblePagesCache();

    if (m_model->numPages() == 0)
        return;

    clearDocumentItems();
    cachePageStride();
    updateSceneRect();

    m_pageno = std::clamp(m_pageno, 0, std::max(0, m_model->numPages() - 1));

    GotoPage(m_pageno);
}

void
DocumentView::reportViewState() noexcept
{
#ifdef WITH_LUA
    const ViewState before = m_reported_state;
    m_reported_state       = {m_model->rotation(), m_layout_mode, m_fit_mode};
    if (m_thumbnail_mode || m_applying_initial_state
        || m_model->numPages() == 0)
        return;

    // A copy: a callback may change the view again
    const ViewState now = m_reported_state;
    const QPointer<DocumentView> self(this);
    if (now.rotation != before.rotation)
        dispatchLuaEvent(DispatchType::OnRotationChanged);
    if (self && now.layout != before.layout)
        dispatchLuaEvent(DispatchType::OnLayoutChanged);
    if (self && now.fit != before.fit)
        dispatchLuaEvent(DispatchType::OnFitChanged);
#endif
}

void
DocumentView::setGridColumns(int columns) noexcept
{
    columns = std::clamp(columns, 1, 32);
    m_config.layout.grid_columns = columns;
    if (columns == m_grid_columns)
        return;
    m_grid_columns = columns;

    if (m_layout_mode != LayoutMode::GRID || m_model->numPages() == 0)
        return;

    // Pages change rows: start over with the new rows, staying on the page.
    clearDocumentItems();
    invalidateVisiblePagesCache();
    cachePageStride();
    updateSceneRect();
    GotoPage(std::clamp(m_pageno, 0, std::max(0, m_model->numPages() - 1)));
}

void
DocumentView::RotateClock() noexcept
{
    remapNarrowForRotation(true);
    m_model->rotateClock();
    rotateHelper();
}

void
DocumentView::RotateAnticlock() noexcept
{
    remapNarrowForRotation(false);
    m_model->rotateAnticlock();
    rotateHelper();
}

void
DocumentView::setRotation(int degrees) noexcept
{
    const int target  = ((degrees % 360) + 360) % 360;
    const int current = static_cast<int>(m_model->rotation());
    const int turns   = ((target - current + 360) % 360) / 90;
    if (turns == 0)
        return;

    for (int i = 0; i < turns; ++i)
    {
        remapNarrowForRotation(true);
        m_model->rotateClock();
    }
    rotateHelper();
}

void
DocumentView::rotateHelper() noexcept
{
    // told on every way out, including the early returns
    const auto notify
        = qScopeGuard([this]
    {
        emit rotationChanged(m_model->rotation());
        reportViewState();
    });

    if (m_model->isImage())
    {
        renderImage();
        return;
    }
    cachePageStride();
    updateSceneRect();
    const std::set<int> &trackedPages = getVisiblePages();

    // Pages that are not on screen are not redrawn right away, and until then
    // their pictures, turned the old way, would hang over their neighbours.
    const QList<int> loadedPages = m_page_items_hash.keys();
    for (int pageno : loadedPages)
    {
        if (trackedPages.contains(pageno))
            continue;
        clearLinksForPage(pageno);
        clearAnnotationsForPage(pageno);
        clearSearchItemsForPage(pageno);
        removePageItem(pageno);
    }
    m_cached_hit_page_item = nullptr;

    repositionPages();

    if (trackedPages.empty())
        return;

    for (int pageno : trackedPages)
    {
        clearLinksForPage(pageno);
        clearAnnotationsForPage(pageno);
        clearSearchItemsForPage(pageno);
    }

    renderPages();
    GotoPage(m_pageno);
}

// Toggles showing only the content bounding box (Model::contentBBox) of every
// page, hiding blank margins entirely. The pictures of the pages stay as they
// are, only less of them is shown. Boxes that are not known yet are worked out
// in the background, see startNextTrimBox().
void
DocumentView::ToggleTrimMargins() noexcept
{
    m_trim_margins = !m_trim_margins;

    if (m_model->isImage())
    {
        renderImage();
        return;
    }

    if (!m_trim_margins)
        cancelTrimBoxes();
    relayoutKeepingView();
}

void
DocumentView::FlipH() noexcept
{
    if (m_is_narrow)
    {
        const double l            = m_narrow_local_normalized.left();
        const double t            = m_narrow_local_normalized.top();
        const double w            = m_narrow_local_normalized.width();
        const double h            = m_narrow_local_normalized.height();
        m_narrow_local_normalized = QRectF(1.0 - l - w, t, w, h);
    }
    m_model->toggleFlipH();
    rotateHelper();
}

void
DocumentView::FlipV() noexcept
{
    if (m_is_narrow)
    {
        const double l            = m_narrow_local_normalized.left();
        const double t            = m_narrow_local_normalized.top();
        const double w            = m_narrow_local_normalized.width();
        const double h            = m_narrow_local_normalized.height();
        m_narrow_local_normalized = QRectF(l, 1.0 - t - h, w, h);
    }
    m_model->toggleFlipV();
    rotateHelper();
}

// Cycle to the next fit mode. Only cycles through the "basic" modes
// (Width, Height, Window) — WidthSmart / HeightSmart are opt-in and would
// surprise a user who is just toggling.
void
DocumentView::NextFitMode() noexcept
{
    static constexpr int kNumBasicFitModes
        = static_cast<int>(FitMode::WidthSmart);
    int cur = static_cast<int>(m_fit_mode);
    if (cur < 0 || cur >= kNumBasicFitModes)
        cur = -1; // Start the cycle at Width when leaving a smart mode
    FitMode nextMode = static_cast<FitMode>((cur + 1) % kNumBasicFitModes);
    m_fit_mode       = nextMode;
    setFitMode(nextMode);
    fitModeChanged(nextMode);
}

void
DocumentView::setFitMode(FitMode mode, bool keepPosition) noexcept
{
#ifndef NDEBUG
    qDebug() << "setFitMode(): Setting fit mode to:" << static_cast<int>(mode);
#endif

    const auto notify
        = qScopeGuard([this]
    {
        emit fitModeChanged(m_fit_mode);
        reportViewState();
    });

    m_fit_mode = mode;

    double bboxW, bboxH;

    if (m_model->isImage())
    {
        GraphicsImageItem *imageItem = m_page_items_hash.value(0, nullptr);
        if (imageItem && !imageItem->image().isNull() && m_current_zoom > 0.0)
        {
            const QRectF sceneBBox = imageItem->sceneBoundingRect();
            bboxW                  = sceneBBox.width() / m_current_zoom;
            bboxH                  = sceneBBox.height() / m_current_zoom;
        }
        else
        {
            const auto imageDim = m_model->page_dimension_pts(0);
            const double baseW  = imageDim.width_pts;
            const double baseH  = imageDim.height_pts;
            double rot          = static_cast<double>(m_model->rotation());
            rot                 = std::fmod(rot, 360.0);
            if (rot < 0)
                rot += 360.0;

            const double t = deg2rad(rot);
            const double c = std::abs(std::cos(t));
            const double s = std::abs(std::sin(t));
            bboxW          = baseW * c + baseH * s;
            bboxH          = baseW * s + baseH * c;
        }
    }
    else
    {
        const auto pageDim = m_model->page_dimension_pts(m_pageno);

        const double baseW = (pageDim.width_pts / 72.0) * m_model->DPI();
        const double baseH = (pageDim.height_pts / 72.0) * m_model->DPI();
        double rot         = static_cast<double>(m_model->rotation());
        rot                = std::fmod(rot, 360.0);
        if (rot < 0)
            rot += 360.0;

        const double t = deg2rad(rot);
        const double c = std::abs(std::cos(t));
        const double s = std::abs(std::sin(t));
        bboxW          = baseW * c + baseH * s;
        bboxH          = baseW * s + baseH * c;

        if (mode == FitMode::Width && m_layout_mode == LayoutMode::GRID)
        {
            // Fit the whole row the page is in.
            auto widthOf = [&](int p)
            {
                const auto dim = m_model->page_dimension_pts(p);
                return ((dim.width_pts / 72.0) * m_model->DPI()) * c
                       + ((dim.height_pts / 72.0) * m_model->DPI()) * s;
            };
            bboxW = 0.0;
            for (int p = gridRowStart(m_pageno); p < gridRowEnd(m_pageno); ++p)
                bboxW += widthOf(p);
        }

        if (mode == FitMode::Width && m_layout_mode == LayoutMode::BOOK)
        {
            int leftP  = (m_pageno == 0)
                             ? 0
                             : ((m_pageno % 2 != 0) ? m_pageno : m_pageno - 1);
            int rightP = (m_pageno == 0) ? -1 : leftP + 1;

            auto getW = [&](int p)
            {
                if (p < 0 || p >= m_model->numPages())
                    return 0.0;
                const auto dim = m_model->page_dimension_pts(p);
                return ((dim.width_pts / 72.0) * m_model->DPI()) * c
                       + ((dim.height_pts / 72.0) * m_model->DPI()) * s;
            };

            bboxW = getW(leftP) + getW(rightP);
            if (m_pageno == 0)
                bboxW *= 2.0; // Force cover zoom to respect the logical spine
                              // center
        }
    }

    // For smart fit modes, replace the raw page bbox with the tight
    // content bbox so blank margins don't consume the fit budget. Cache
    // the fractional content bbox so we can also centre the viewport on
    // the content after zooming, regardless of rotation.
    Model::ContentBBox contentPtBox{};
    bool haveContentBox = false;
    if ((mode == FitMode::WidthSmart || mode == FitMode::HeightSmart)
        && !m_model->isImage())
    {
        contentPtBox   = m_model->contentBBox(m_pageno);
        const auto dim = m_model->page_dimension_pts(m_pageno);
        // Only meaningful if the content really is smaller than the page —
        // otherwise fall back to the regular fit calculation.
        const bool tighter
            = (contentPtBox.width() > 0.0f
               && contentPtBox.width() < dim.width_pts * 0.995f)
              || (contentPtBox.height() > 0.0f
                  && contentPtBox.height() < dim.height_pts * 0.995f);
        if (tighter)
        {
            const double cbaseW
                = (contentPtBox.width() / 72.0) * m_model->DPI();
            const double cbaseH
                = (contentPtBox.height() / 72.0) * m_model->DPI();
            double rot = static_cast<double>(m_model->rotation());
            rot        = std::fmod(rot, 360.0);
            if (rot < 0)
                rot += 360.0;
            const double t = deg2rad(rot);
            const double c = std::abs(std::cos(t));
            const double s = std::abs(std::sin(t));
            bboxW          = cbaseW * c + cbaseH * s;
            bboxH          = cbaseW * s + cbaseH * c;
            haveContentBox = true;
        }
    }

    double newZoom = m_current_zoom;
    switch (mode)
    {
        case FitMode::Width:
        case FitMode::WidthSmart:
        {
            const int viewWidth  = m_gview->viewport()->width();
            const int viewHeight = m_gview->viewport()->height();
            double z             = static_cast<double>(viewWidth) / bboxW;
            // If this zoom would force a vertical scrollbar, account for its
            // width so the calculation is stable across repeated presses.
            if (bboxH * z > viewHeight)
                z = static_cast<double>(viewWidth - m_config.scrollbars.size)
                    / bboxW;
            newZoom = z;
        }
        break;

        case FitMode::Height:
        case FitMode::HeightSmart:
        {
            const int viewWidth  = m_gview->viewport()->width();
            const int viewHeight = m_gview->viewport()->height();
            double z             = static_cast<double>(viewHeight) / bboxH;
            if (bboxW * z > viewWidth)
                z = static_cast<double>(viewHeight - m_config.scrollbars.size)
                    / bboxH;
            newZoom = z;
        }
        break;

        case FitMode::Window:
        {
            const int viewWidth  = m_gview->viewport()->width();
            const int viewHeight = m_gview->viewport()->height();

            const double zoomX = static_cast<double>(viewWidth) / bboxW;
            const double zoomY = static_cast<double>(viewHeight) / bboxH;

            newZoom = std::min(zoomX, zoomY);
        }
        break;

        default:
            break;
    }

    setZoom(newZoom, keepPosition);

    // For smart fits, scroll so the content bbox is centred in the viewport;
    // margins fall off-screen (or into scroll-past space) instead of sitting
    // at the top-left of the view. mapToScene() handles rotation for us.
    if (haveContentBox)
    {
        if (auto *pageItem = m_page_items_hash.value(m_pageno, nullptr))
        {
            const auto dim         = m_model->page_dimension_pts(m_pageno);
            const QRectF localRect = pageItem->fullRect();
            const double pw = std::max(1.0, static_cast<double>(dim.width_pts));
            const double ph
                = std::max(1.0, static_cast<double>(dim.height_pts));
            const double fx = 0.5 * (contentPtBox.x0 + contentPtBox.x1) / pw;
            const double fy = 0.5 * (contentPtBox.y0 + contentPtBox.y1) / ph;
            const QPointF localCenter(localRect.x() + fx * localRect.width(),
                                      localRect.y() + fy * localRect.height());
            m_gview->centerOn(pageItem->mapToScene(localCenter));
        }
    }
}

void
DocumentView::setZoom(double factor, bool restoreLocation) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::setZoom(): Setting zoom to factor:" << factor;
#endif

    factor = std::clamp(factor, MIN_ZOOM_FACTOR, MAX_ZOOM_FACTOR);

    if (restoreLocation)
    {
        // Use anchored zoom with viewport center as anchor
        const QPointF viewCenter
            = m_gview->mapToScene(m_gview->viewport()->width() / 2,
                                  m_gview->viewport()->height() / 2);
        setZoomAnchored(factor, viewCenter);
    }
    else
    {
        m_current_zoom = factor;
        if (!m_model->isImage())
            invalidateVisiblePagesCache();
        zoomHelper(PageLocation{-1, 0, 0});
    }
}

// Set zoom factor with anchor point (for pinch-to-zoom gestures)
void
DocumentView::setZoomAnchored(double factor, QPointF anchorScenePos) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::setZoomAnchored(): Zooming to" << factor
             << "anchored at" << anchorScenePos;
#endif

    // The wheel and pinch gestures pass whatever they arrive at.
    const double requested = factor;
    factor = std::clamp(factor, MIN_ZOOM_FACTOR, MAX_ZOOM_FACTOR);

    if (m_model->isImage())
    {
        // Already at the limit. An unchanged zoom within the limits still goes
        // on: after a resize the image has to be positioned again.
        if (factor != requested && qFuzzyCompare(factor, m_current_zoom))
            return;

        GraphicsImageItem *imageItem = m_page_items_hash.value(0, nullptr);
        if (!imageItem)
            return;

        // 1. Capture the pixel-exact position of the cursor in the viewport
        const QPointF anchorViewport = m_gview->mapFromScene(anchorScenePos);

        // 2. Map the scene anchor to the image's LOCAL coordinates.
        // This point (e.g., the nose of a person in a photo) remains constant
        // relative to the pixels even when we scale or rotate the item.
        const QPointF localPos = imageItem->mapFromScene(anchorScenePos);

        // 3. Update the model and the item scale
        m_current_zoom = factor;
        m_model->setZoom(m_current_zoom);

        // The pixels were rendered at m_image_rendered_zoom (animated images
        // are shown at their natural size), so only the difference is left
        // to scale; the full zoom would show them too big until the
        // re-render and then shift the view when they snap back.
        imageItem->setScale(m_model->isAnimated()
                                ? m_current_zoom
                                : m_current_zoom / m_image_rendered_zoom);

        // 4. Update the layout.
        // repositionPages() likely moves the item (setPos), which changes
        // mapToScene logic.
        updateSceneRect();
        repositionPages();

        // 5. Find where that same LOCAL pixel is in the scene NOW after
        // scaling/repositioning
        const QPointF newScenePos = imageItem->mapToScene(localPos);

        // 6. Calculate the new center.
        // We want: NewScenePos to appear at AnchorViewport pixels.
        // QGraphicsView::centerOn(target) puts 'target' at the exact center of
        // the viewport.
        const QPointF viewportCenter(m_gview->viewport()->width() / 2.0,
                                     m_gview->viewport()->height() / 2.0);
        const QPointF centerOffset = anchorViewport - viewportCenter;
        const QPointF targetCenter = newScenePos - centerOffset;

        m_gview->centerOn(targetCenter);

        m_gview->flashScrollbars();

        // Debounced HQ re-render: after rapid zoom settles, replace the
        // transform-scaled (blurry) pixels with a smooth re-render at the
        // exact target dimensions. Mirrors the document HQ zoom approach.
        if (!m_model->isAnimated())
            m_hq_render_timer->start();

        emit zoomChanged(m_current_zoom);
#ifdef WITH_LUA
        dispatchLuaEvent(DispatchType::OnZoomChanged);
#endif
        return;
    }

    if (qFuzzyCompare(factor, m_current_zoom))
        return;

    // Capture anchor in page-local normalised coords.
    // Runs unconditionally — even when the cursor is in a margin/gap.
    // relX/relY default to 0.5 so the SINGLE restore block has a sane fallback.
    const QPointF anchorViewport = m_gview->mapFromScene(anchorScenePos);
    const QPointF viewportRatio(
        anchorViewport.x() / m_gview->viewport()->width(),
        anchorViewport.y() / m_gview->viewport()->height());

    int anchorPage              = -1;
    GraphicsImageItem *pageItem = nullptr;
    double relX = 0.5, relY = 0.5;
    if (pageAtScenePos(anchorScenePos, anchorPage, pageItem) && pageItem)
    {
        const QPointF localPos     = pageItem->mapFromScene(anchorScenePos);
        const QSizeF pagePixelSize = pageItem->fullRect().size();
        relX                       = localPos.x() / pagePixelSize.width();
        relY                       = localPos.y() / pagePixelSize.height();
    }
    else if (const int nearest = nearestPageToScenePos(anchorScenePos);
             nearest >= 0)
    {
        // The anchor is in a margin or a gap: without a page to hold on to the
        // view would end up somewhere else after the relayout. The position
        // relative to the nearest page is kept instead (it may be outside it).
        if (GraphicsImageItem *item = m_page_items_hash.value(nearest, nullptr))
        {
            const QPointF localPos = item->mapFromScene(anchorScenePos);
            const QSizeF pageSize  = item->fullRect().size();
            if (pageSize.width() > 0 && pageSize.height() > 0)
            {
                anchorPage = nearest;
                relX       = localPos.x() / pageSize.width();
                relY       = localPos.y() / pageSize.height();
            }
        }
    }

    // SINGLE: synchronous relayout + anchor restore
    if (m_layout_mode == LayoutMode::SINGLE)
    {
        m_current_zoom = factor;
        // Renders at the old zoom would be discarded anyway; stop them now.
        cancelAllRenders();
        m_gview->setUpdatesEnabled(false);
        m_gscene->blockSignals(true);
        invalidateVisiblePagesCache();
        ClearTextSelection();
        m_model->setZoom(m_current_zoom);
        cachePageStride();
        updateSceneRect();
        repositionPages();
        m_gscene->blockSignals(false);
        m_gview->setUpdatesEnabled(true);

        restoreZoomAnchor(anchorPage, relX, relY, viewportRatio);

        // Sharpen once zooming settles instead of on every step.
        m_scroll_page_update_timer->start();

        m_gview->flashScrollbars();
        emit zoomChanged(m_current_zoom);
#ifdef WITH_LUA
        dispatchLuaEvent(DispatchType::OnZoomChanged);
#endif
        return;
    }

    // Multi-page (VERTICAL, HORIZONTAL, BOOK): synchronous relayout, same as
    // SINGLE above. Layout/positioning (cachePageStride/repositionPages) is
    // cheap — it only touches already-loaded items via setPos/setScale, no
    // rendering — so there is no need to defer it behind a GPU view-transform
    // and "bake" it later; doing so previously caused a visible jump whenever
    // the deferred bake's layout didn't pixel-match the interim transform.
    // Only the actual expensive re-render (in renderPages(), triggered by
    // m_scroll_page_update_timer below) still needs debouncing.
    {
        m_current_zoom = factor;
        // Renders at the old zoom would be discarded anyway; stop them now.
        cancelAllRenders();
        m_gview->setUpdatesEnabled(false);
        m_gscene->blockSignals(true);
        m_vscroll->blockSignals(true);
        m_hscroll->blockSignals(true);
        invalidateVisiblePagesCache();
        ClearTextSelection();
        m_model->setZoom(m_current_zoom);
        cachePageStride();
        updateSceneRect();
        repositionPages();
        m_vscroll->blockSignals(false);
        m_hscroll->blockSignals(false);
        m_gscene->blockSignals(false);
        m_gview->setUpdatesEnabled(true);

        // The new scene rect may have clamped the scroll values while their
        // signals were blocked. The view only learns of a scroll through
        // those signals, so it would keep drawing at the old offset (and the
        // anchor restore below, setting the same value, would not fix it).
        // Until then it is on some other page, which must not be rendered.
        {
            const QScopedValueRollback<bool> settling(m_zoom_settling, true);
            emit m_vscroll->valueChanged(m_vscroll->value());
            emit m_hscroll->valueChanged(m_hscroll->value());

            restoreZoomAnchor(anchorPage, relX, relY, viewportRatio);
        }
        finishZoomScroll();
    }

    m_gview->flashScrollbars();
    emit zoomChanged(m_current_zoom);
#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnZoomChanged);
#endif
}

// Given a page-local anchor point (relX, relY on anchorPage) and where it
// should land in the viewport (viewportRatio), re-center the view so that
// point stays visually fixed after a zoom relayout. Shared by both the
// SINGLE and multi-page branches of setZoomAnchored() above.
void
DocumentView::restoreZoomAnchor(int anchorPage, double relX, double relY,
                                const QPointF &viewportRatio) noexcept
{
    if (anchorPage < 0)
        return;

    // Re-fetch the page item — it may have been rebuilt by repositionPages().
    GraphicsImageItem *pageItem = m_page_items_hash.value(anchorPage, nullptr);
    if (!pageItem)
        return;

    const QSizeF newPageSize = pageItem->fullRect().size();
    const QPointF newLocalPos(relX * newPageSize.width(),
                              relY * newPageSize.height());
    const QPointF newScenePos = pageItem->mapToScene(newLocalPos);

    // centerOn() goes by the exact middle of the viewport. rect().center() is a
    // whole pixel up to one short of it, which added up with every zoom step.
    const QPointF currentCenter
        = m_gview->viewportTransform().inverted().map(
            QPointF(m_gview->viewport()->width() / 2.0,
                    m_gview->viewport()->height() / 2.0));
    const QPointF desiredAnchorViewport(
        viewportRatio.x() * m_gview->viewport()->width(),
        viewportRatio.y() * m_gview->viewport()->height());
    const QPointF anchorOffset
        = m_gview->mapToScene(desiredAnchorViewport.toPoint()) - currentCenter;
    m_gview->centerOn(newScenePos - anchorOffset);
}

void
DocumentView::CenterOnLocation(const PageLocation &targetLocation) noexcept
{
    if (targetLocation.pageno < 0
        || targetLocation.pageno >= m_model->numPages())
        return;

    // Continuous / LTR layouts
    GraphicsImageItem *pageItem
        = m_page_items_hash.value(targetLocation.pageno, nullptr);
    if (!pageItem)
        return;

    const QPointF targetPixelPos = m_model->toPixelSpace(
        targetLocation.pageno, {targetLocation.x, targetLocation.y});

    const QPointF scenePos = pageItem->mapToScene(targetPixelPos);

    if (m_layout_mode == LayoutMode::SINGLE)
    {
        GotoPage(targetLocation.pageno);
    }
    else
    {
        m_gview->centerOn(scenePos);
    }
}

void
DocumentView::GotoLocation(const PageLocation &targetLocation,
                           bool showMarker) noexcept
{
    if (m_model->numPages() == 0)
        return;

    if (targetLocation.pageno >= m_model->numPages()
        && waitForPageCount([this, targetLocation, showMarker]
    { GotoLocation(targetLocation, showMarker); }))
        return;

    // Sanitize NaN coordinates - default to center of page
    PageLocation sanitized = targetLocation;
    if (std::isnan(sanitized.x) || std::isnan(sanitized.y))
    {
        const auto pageDim = m_model->page_dimension_pts(sanitized.pageno);
        if (std::isnan(sanitized.x))
            sanitized.x = pageDim.width_pts / 2.0f;
        if (std::isnan(sanitized.y))
            sanitized.y = pageDim.height_pts / 2.0f;
    }

    // HANDLE PENDING RENDERS
    if (!m_page_items_hash.contains(sanitized.pageno))
    {
#ifndef NDEBUG
        qDebug() << "DocumentView::GotoLocation(): Target page"
                 << sanitized.pageno
                 << "not yet rendered. Deferring jump until render.";
#endif
        m_pending_jump        = sanitized;
        m_pending_jump_marker = showMarker;
        GotoPage(sanitized.pageno);
        return;
    }

#ifndef NDEBUG
    qDebug() << "DocumentView::GotoLocation(): Requested "
                "target location:"
             << sanitized.pageno << sanitized.x << sanitized.y
             << "in document with" << m_model->numPages() << "pages.";
#endif

    // Continuous / LTR layouts
    GraphicsImageItem *pageItem
        = m_page_items_hash.value(sanitized.pageno, nullptr);
    if (!pageItem)
        return;
    if (m_placeholder_pages.contains(sanitized.pageno))
    {
        m_pending_jump        = sanitized;
        m_pending_jump_marker = showMarker;
        GotoPage(sanitized.pageno);
        return;
    }

    const QPointF targetPixelPos
        = m_model->toPixelSpace(sanitized.pageno, {sanitized.x, sanitized.y});

    const QPointF scenePos = pageItem->mapToScene(targetPixelPos);

    if (m_layout_mode == LayoutMode::SINGLE)
    {
        if (m_pageno != sanitized.pageno)
            GotoPage(sanitized.pageno);
    }

    m_gview->centerOn(scenePos);

    if (showMarker && m_jump_marker && m_config.jump_marker.enabled)
        m_jump_marker->showAt(scenePos.x(), scenePos.y());

    m_old_jump_marker_loc = sanitized;
    m_pending_jump        = {-1, 0, 0};
}

void
DocumentView::GotoLocationWithHistory(
    const PageLocation &targetLocation) noexcept
{
    const PageLocation current = CurrentLocation();
    if (current.pageno != -1)
        addToHistory(current);

    addToHistory(targetLocation);
    GotoLocation(targetLocation);
}

void
DocumentView::GotoPageWithHistory(int pageno) noexcept
{
    if (pageno >= m_model->numPages()
        && waitForPageCount([this, pageno] { GotoPageWithHistory(pageno); }))
        return;

    const PageLocation current = CurrentLocation();
    if (current.pageno != -1)
        addToHistory(current);

    GotoPage(pageno);
    const PageLocation target = CurrentLocation();
    if (target.pageno != -1)
        addToHistory(target);
}

// Go to specific page number
// Does not render page directly, just adjusts scrollbar

/*
 * NOTE: You have to handle history saving yourself and is not handled
 * inside this function
 */
void
DocumentView::GotoPage(int pageno) noexcept
{
    if (pageno >= m_model->numPages()
        && waitForPageCount([this, pageno] { GotoPage(pageno); }))
        return;

    if (pageno < 0 || pageno >= m_model->numPages())
        return;

    m_pageno           = pageno;
    m_caret_page_drawn = nullptr;

    if (!m_visible_pages_cache.contains(pageno))
        invalidateVisiblePagesCache();

    emit currentPageChanged(pageno + 1);

    if (m_layout_mode == LayoutMode::SINGLE)
    {
        ClearTextSelection();
        renderPage();
    }
    else if (m_layout_mode == LayoutMode::HORIZONTAL)
    {
        // Center the view on the horizontal middle of the page
        const double x
            = pageOffset(pageno) + pageSceneSize(pageno).width() / 2.0;
        m_gview->centerOn(QPointF(x, m_gview->sceneRect().center().y()));
    }
    else
    {
        // Center on the spread
        const double y
            = pageOffset(pageno) + pageSceneSize(pageno).height() / 2.0;
        m_gview->centerOn(QPointF(m_gview->sceneRect().center().x(), y));
    }

    if (m_visual_line_mode)
    {
        m_visual_line_index = 0;
        snapVisualLine();
    }

    // Caret navigation (caretStepLeft/Right, caretMoveVertical) keeps
    // m_caret_pageno in sync itself when it drives the page change; a page
    // change from elsewhere (search, outline, goto) just hides the now-stale
    // caret — the next caret move resyncs it to the new page.
    if (m_caret_mode && pageno != m_caret_pageno)
    {
        hideCaret();
        m_caret_render_pending = false;
    }

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnPageChanged);
#endif
}

void
DocumentView::gotoPageKeepingView(int pageno) noexcept
{
    const bool keep = m_config.behavior.keep_view
                      && m_layout_mode != LayoutMode::GRID
                      && pageno >= 0 && pageno < m_model->numPages();
    if (!keep)
    {
        GotoPage(pageno);
        return;
    }

    // Scroll by the distance between the two pages, so the same part of the new
    // page is in view. The other axis is untouched. The scroll position is in
    // whole pixels but the page offsets are not: round each offset on its own,
    // or the lost fractions add up and the view drifts with every page turn.
    const bool horizontal = m_layout_mode == LayoutMode::HORIZONTAL;
    QScrollBar *along     = horizontal ? m_hscroll : m_vscroll;
    QScrollBar *across    = horizontal ? m_vscroll : m_hscroll;
    const int acrossValue = across->value();
    int target            = along->value();
    if (m_layout_mode != LayoutMode::SINGLE)
        target += qRound(pageOffset(pageno)) - qRound(pageOffset(m_pageno));

    GotoPage(pageno);

    along->setValue(target);
    across->setValue(acrossValue);
}

void
DocumentView::GotoNextPage(int count) noexcept
{
    if (waitForPageCount([this, count] { GotoNextPage(count); }))
        return;

    const int last = m_model->numPages() - 1;
    int page       = m_pageno;
    for (int i = 0; i < count && page < last; ++i)
    {
        if (m_layout_mode == DocumentView::LayoutMode::BOOK)
            page = std::min((page == 0) ? 1 : page + 2, last);
        else if (m_layout_mode == DocumentView::LayoutMode::GRID)
        {
            // The first page of the next row (none if this is the last row).
            const int next = gridRowEnd(page);
            if (next > last)
                break;
            page = next;
        }
        else
            ++page;
    }

    if (page != m_pageno)
        gotoPageKeepingView(page);
}

void
DocumentView::GotoPrevPage(int count) noexcept
{
    int page = m_pageno;
    for (int i = 0; i < count && page > 0; ++i)
    {
        if (m_layout_mode == DocumentView::LayoutMode::BOOK)
            page = (page <= 2) ? 0 : page - 2;
        else if (m_layout_mode == DocumentView::LayoutMode::GRID)
        {
            // The first page of the row above (the first row has none).
            const int row = gridRowStart(page);
            if (row <= 0)
                break;
            page = row - m_grid_columns;
        }
        else
            --page;
    }

    if (page != m_pageno)
        gotoPageKeepingView(page);
}

void
DocumentView::ZoomIn() noexcept
{
    if (m_current_zoom >= MAX_ZOOM_FACTOR)
        return;

    const double newZoom = std::clamp(m_current_zoom * m_config.zoom.factor,
                                      MIN_ZOOM_FACTOR, MAX_ZOOM_FACTOR);
    setZoomAnchored(newZoom, zoomCommandAnchor());
}

void
DocumentView::ZoomOut() noexcept
{
    if (m_current_zoom <= MIN_ZOOM_FACTOR)
        return;

    const double newZoom = std::clamp(m_current_zoom / m_config.zoom.factor,
                                      MIN_ZOOM_FACTOR, MAX_ZOOM_FACTOR);
    setZoomAnchored(newZoom, zoomCommandAnchor());
}

QPointF
DocumentView::zoomCommandAnchor() const noexcept
{
    // The cursor can be anywhere on the screen when a key is pressed: only
    // use it if it is over the view, or the zoom pivots around a point that
    // is not even shown and the view ends up somewhere else.
    if (m_config.zoom.anchor_to_mouse)
    {
        const QPoint cursor
            = m_gview->viewport()->mapFromGlobal(QCursor::pos());
        if (m_gview->viewport()->rect().contains(cursor))
            return m_gview->mapToScene(cursor);
    }
    return m_gview->mapToScene(m_gview->viewport()->rect().center());
}

void
DocumentView::ZoomReset() noexcept
{
    PageLocation loc = CurrentLocation();
    m_current_zoom   = 1.0f;
    invalidateVisiblePagesCache();
    zoomHelper(loc);
}

void
DocumentView::ScrollLeft() noexcept
{
    if (m_caret_mode)
    {
        caretMoveLeft();
    }
    else if (m_visual_line_mode)
    {
        visual_line_move(Direction::LEFT);
    }
    else
    {
        m_hscroll->scrollBy(-HSCROLL_STEP);
    }
}

void
DocumentView::ScrollRight() noexcept
{
    if (m_caret_mode)
    {
        caretMoveRight();
    }
    else if (m_visual_line_mode)
    {
        visual_line_move(Direction::RIGHT);
    }
    else
    {
        m_hscroll->scrollBy(HSCROLL_STEP);
    }
}

void
DocumentView::ScrollUp() noexcept
{
    if (m_caret_mode)
    {
        caretMoveUp();
    }
    else if (m_visual_line_mode)
    {
        visual_line_move(Direction::UP);
    }
    else
    {
        m_vscroll->scrollBy(-VSCROLL_STEP);
    }
}

void
DocumentView::ScrollDown_HalfPage() noexcept
{
    GraphicsImageItem *pageItem = m_page_items_hash.value(m_pageno, nullptr);
    if (!pageItem)
        return;

    m_vscroll->scrollBy(pageItem->visiblePixels().height() / 2);
}

void
DocumentView::ScrollUp_HalfPage() noexcept
{
    GraphicsImageItem *pageItem = m_page_items_hash.value(m_pageno, nullptr);
    if (!pageItem)
        return;

    m_vscroll->scrollBy(-pageItem->visiblePixels().height() / 2);
}

void
DocumentView::ScrollDown() noexcept
{
    if (m_caret_mode)
    {
        caretMoveDown();
    }
    else if (m_visual_line_mode)
    {
        visual_line_move(Direction::DOWN);
    }
    else
    {
        m_vscroll->scrollBy(VSCROLL_STEP);
    }
}

void
DocumentView::ScrollBy(int dx, int dy) noexcept
{
    if (dx)
        m_hscroll->setValue(m_hscroll->value() + dx);
    if (dy)
        m_vscroll->setValue(m_vscroll->value() + dy);
}

void
DocumentView::ScrollTo(int x, int y) noexcept
{
    m_hscroll->setValue(x);
    m_vscroll->setValue(y);
}

QPoint
DocumentView::scrollPosition() const noexcept
{
    return {m_hscroll->value(), m_vscroll->value()};
}

QPoint
DocumentView::scrollMaximum() const noexcept
{
    return {m_hscroll->maximum(), m_vscroll->maximum()};
}

std::vector<int>
DocumentView::VisiblePages() noexcept
{
    if (m_model->isImage())
        return {0};
    const std::set<int> &pages = getVisiblePages();
    return {pages.begin(), pages.end()};
}

void
DocumentView::ToggleAutoResize() noexcept
{
    m_auto_resize = !m_auto_resize;
}

void
DocumentView::ToggleThumbnailPanel() noexcept
{
    DocumentContainer *container = this->container();
    assert(container && "DocumentView should have a valid container");

    if (!container->thumbnailView())
        container->createThumbnailView(this);

    container->toggleThumbnailView();
}

void
DocumentView::GotoFirstPage() noexcept
{
    GotoPageWithHistory(0);
    m_vscroll->setValue(0);
}
void
DocumentView::GotoLastPage() noexcept
{
    if (waitForPageCount([this] { GotoLastPage(); }))
        return;

    GotoPageWithHistory(m_model->numPages() - 1);
    m_vscroll->setValue(m_vscroll->maximum());
}

void
DocumentView::GoBackHistory() noexcept
{
    if (m_loc_history_index <= 0
        || m_loc_history_index >= static_cast<int>(m_loc_history.size()))
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::GoBackHistory(): Going back in history";
#endif

    m_loc_history_index -= 1;
    const PageLocation target = m_loc_history[m_loc_history_index];
    emit historyChanged();
    GotoLocation(target);
}

void
DocumentView::GoForwardHistory() noexcept
{
    if (m_loc_history_index < 0
        || m_loc_history_index + 1 >= static_cast<int>(m_loc_history.size()))
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::GoForwardHistory(): Going forward in history";
#endif

    m_loc_history_index += 1;
    const PageLocation target = m_loc_history[m_loc_history_index];
    emit historyChanged();
    GotoLocation(target);
}

void
DocumentView::enterEvent(QEnterEvent *e)
{
    QWidget::enterEvent(e);
    if (m_config.split.focus_follows_mouse)
    {
        if (auto cont = container())
            cont->focusView(this);
    }
}

void
DocumentView::resizeEvent(QResizeEvent *event)
{
    // TODO: Maybe do this only when auto resize is enabled ?
    invalidateVisiblePagesCache();

    if (m_resize_timer)
        m_resize_timer->start();

    // Update the text selection path item to shift with the viewport during
    // resize, so it remains correctly aligned

    QWidget::resizeEvent(event);
}

void
DocumentView::refitNow() noexcept
{
    // Only if the size has changed
    if (!m_resize_timer || !m_resize_timer->isActive())
        return;
    m_resize_timer->stop();
    handleDeferredResize();
}

void
DocumentView::handleDeferredResize() noexcept
{
    cachePageStride();
    updateSceneRect();
    // A refit that leaves the zoom unchanged does not move the pages.
    repositionPages();

    // Refit first: rendering before it would draw at the old zoom and the
    // result would be thrown away as soon as the fit changed the zoom.
    if (m_auto_resize)
    {
        setFitMode(m_fit_mode);
        fitModeChanged(m_fit_mode);
    }

    // Often nothing has changed, e.g. after the first resize of a new window
    refreshVisiblePages();
}

void
DocumentView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);

    m_sleep_timer->stop();
    m_store_timer->stop();
    if (m_asleep || m_dpr_outdated)
    {
        m_dpr_outdated = false;
        renderPages();
    }

    if (!m_deferred_fit)
        return;

    setFitMode(m_fit_mode);
    m_deferred_fit = false;
}

void
DocumentView::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    startSleepTimer();
}

void
DocumentView::addToHistory(const PageLocation &location) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::addLocationToHistory(): Adding location to "
             << "history: Page =" << location.pageno << ", x =" << location.x
             << ", y =" << location.y;
#endif
    if (location.pageno < 0)
        return;

    if (m_loc_history_index + 1 < static_cast<int>(m_loc_history.size()))
    {
        m_loc_history.erase(m_loc_history.begin() + m_loc_history_index + 1,
                            m_loc_history.end());
    }

    if (!m_loc_history.empty()
        && locationsEqual(m_loc_history.back(), location))
    {
        m_loc_history_index = static_cast<int>(m_loc_history.size() - 1);
        return;
    }

    m_loc_history.push_back(location);
    const int limit = std::max(1, m_config.behavior.page_history_limit);
    if (static_cast<int>(m_loc_history.size()) > limit)
        m_loc_history.erase(m_loc_history.begin(),
                            m_loc_history.end() - limit);
    m_loc_history_index = static_cast<int>(m_loc_history.size() - 1);
    emit historyChanged();
}

void
DocumentView::setInvertColor(bool invert) noexcept
{
    // The view's local option is the source of truth, so re-applying the
    // behavior section later keeps the toggled state.
    m_config.behavior.invert_mode = invert;
    m_model->setInvertColor(invert);
    if (m_model->isAnimated())
    {
        renderImage();
        return;
    }

    if (m_layout_mode == LayoutMode::SINGLE)
        renderPage();
    else
        renderPages();
}

void
DocumentView::updateMinimapMarker() noexcept
{
    if (!m_minimap)
        return;

    const GraphicsImageItem *item
        = m_minimap->isVisible() ? m_page_items_hash.value(m_minimap_page)
                                 : nullptr;
    const QRectF b = item ? item->fullRect() : QRectF();
    const QRectF view
        = m_gview->mapToScene(m_gview->viewport()->rect()).boundingRect();

    // Anything but a scroll within the same page (resized, another page under
    // the center, no longer zoomed in) takes the full update.
    if (b.isEmpty() || m_minimap_viewport != m_gview->viewport()->size()
        || !item->sceneBoundingRect().contains(view.center()))
    {
        updateMinimap();
        return;
    }

    const QRectF seen
        = item->mapFromScene(m_gview->mapToScene(m_gview->viewport()->rect()))
              .boundingRect()
              .intersected(b);
    if (seen.isEmpty())
    {
        updateMinimap();
        return;
    }
    m_minimap->setVisibleRect(QRectF((seen.x() - b.x()) / b.width(),
                                     (seen.y() - b.y()) / b.height(),
                                     seen.width() / b.width(),
                                     seen.height() / b.height()));
}

void
DocumentView::updateMinimap() noexcept
{
    if (!m_minimap)
        return;

    m_minimap_viewport = m_gview->viewport()->size();

    if (!m_config.minimap.enabled || m_page_items_hash.isEmpty()
        || (m_config.minimap.only_focused && !isActive()))
    {
        m_minimap->hide();
        return;
    }

    // Dragging in the minimap: keep the thumbnail and the page as they are
    // and only move the marker.
    if (m_minimap_dragging && m_minimap->isVisible())
    {
        const GraphicsImageItem *item
            = m_page_items_hash.value(m_minimap_page, nullptr);
        if (item && !item->boundingRect().isEmpty())
        {
            const QRectF b = item->fullRect();
            const QRectF seen
                = item
                      ->mapFromScene(m_gview->mapToScene(
                          m_gview->viewport()->rect()))
                      .boundingRect()
                      .intersected(b);
            m_minimap->setVisibleRect(QRectF((seen.x() - b.x()) / b.width(),
                                         (seen.y() - b.y()) / b.height(),
                                         seen.width() / b.width(),
                                         seen.height() / b.height()));
            return;
        }
    }

    // The page being looked at: the one under the center of the view.
    const QPointF center = m_gview->mapToScene(m_gview->viewport()->rect())
                               .boundingRect()
                               .center();
    int pageIndex               = -1;
    GraphicsImageItem *pageItem = nullptr;
    if (!pageAtScenePos(center, pageIndex, pageItem) || !pageItem)
    {
        pageIndex = m_pageno;
        pageItem  = m_page_items_hash.value(pageIndex, nullptr);
    }

    const QRectF bounds = pageItem ? pageItem->boundingRect() : QRectF();
    if (!pageItem || pageItem->isNull() || bounds.isEmpty())
    {
        m_minimap->hide();
        return;
    }

    const QRectF seen
        = pageItem
              ->mapFromScene(m_gview->mapToScene(m_gview->viewport()->rect()))
              .boundingRect()
              .intersected(bounds);
    const bool overX = seen.width() < bounds.width() * 0.98;
    const bool overY = seen.height() < bounds.height() * 0.98;

    // Zoomed in = the page is cut off on the side its fit mode would fit.
    const bool fitsWidth
        = m_fit_mode == FitMode::Width || m_fit_mode == FitMode::WidthSmart;
    if (seen.isEmpty() || !(fitsWidth ? overX : (overX || overY)))
    {
        m_minimap->hide();
        return;
    }

    // A zoomed-in page is only rendered near the view; the minimap needs all
    // of it, so draw the whole page at the size of the minimap.
    QImage whole;
    if (!m_model->isImage() && m_config.minimap.render_page)
    {
        const qreal dpr = m_gview->devicePixelRatioF();
        const QString key
            = backdropKey(pageIndex)
              + QStringLiteral("|%1|%2").arg(m_config.minimap.size).arg(dpr);
        if (key != m_minimap_whole_key)
        {
            cancelMinimapPicture();
            // A picture of older content does until the new one is there, but
            // not one of another page or turned or coloured differently.
            if (!m_minimap_whole_key.startsWith(backdropLook(pageIndex) + u'|'))
                m_minimap_whole = {};
            m_minimap_whole_key = key;

            const QSizeF pts = m_model->pageSizePts(pageIndex);
            if (pts.width() > 0 && pts.height() > 0)
                requestMinimapPicture(
                    pageIndex, 72.0 * qMax(32, m_config.minimap.size) * dpr * 2
                                   / qMax(pts.width(), pts.height()));
        }
        whole = m_minimap_whole;
    }

    // The picture shows the whole page, even if its margins are trimmed
    const QRectF full = pageItem->fullRect();
    QSizeF fullSize   = pageSceneSize(pageIndex);
    if (const QRectF crop = pageCropFraction(pageIndex); !crop.isEmpty())
        fullSize = {fullSize.width() / crop.width(),
                    fullSize.height() / crop.height()};

    m_minimap_page = pageIndex;
    m_minimap->setPage(pageItem, pageIndex,
                       QRectF((seen.x() - full.x()) / full.width(),
                              (seen.y() - full.y()) / full.height(),
                              seen.width() / full.width(),
                              seen.height() / full.height()),
                       whole,
                       m_config.minimap.animated && m_model->isAnimated()
                           ? pageItem->image().cacheKey()
                           : 0,
                       fullSize);
    m_minimap->reposition();
    m_minimap->show();
    m_minimap->raise();
}

// Draws the minimap's picture of a page in the background and shows it.
void
DocumentView::requestMinimapPicture(int pageno, double dpi) noexcept
{
    const auto cancel = std::make_shared<RenderCancel>();
    m_minimap_cancel  = cancel;

    auto *watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this,
            [this, watcher, cancel]()
    {
        watcher->deleteLater();
        if (cancel->cancelled())
            return;
        m_minimap_cancel.reset();
        m_minimap_whole = watcher->result();
        updateMinimap();
    });
    watcher->setFuture(m_model->renderPtsRegionAsync(
        pageno, QRectF(QPointF(0, 0), m_model->pageSizePts(pageno)),
        float(dpi), cancel));
}

void
DocumentView::cancelMinimapPicture() noexcept
{
    if (!m_minimap_cancel)
        return;
    m_minimap_cancel->cancel();
    m_minimap_cancel.reset();
    m_minimap_whole_key.clear(); // ask again when it is needed
}

// Returns the current location in the document that the user is viewing
PageLocation
DocumentView::CurrentLocation() noexcept
{
    if (m_page_items_hash.isEmpty())
        return {-1, 0, 0};

    // Use viewport center — must match what GotoLocation restores via
    // centerOn()
    const QPointF viewCenter = m_gview->mapToScene(
        m_gview->viewport()->width() / 2, m_gview->viewport()->height() / 2);

    // Find the actual page at the viewport center
    int pageIndex               = -1;
    GraphicsImageItem *pageItem = nullptr;
    if (!pageAtScenePos(viewCenter, pageIndex, pageItem) || !pageItem)
    {
        // Fallback to m_pageno if no page at center (e.g., between pages)
        pageItem = m_page_items_hash.value(m_pageno, nullptr);
        if (!pageItem)
            return {-1, 0, 0};
        pageIndex = m_pageno;
    }

    const QPointF itemLocal       = pageItem->mapFromScene(viewCenter);
    const QPointF logicalPixelPos = itemLocal * pageItem->scale();
    const fz_point pdfPos = m_model->toPDFSpace(pageIndex, logicalPixelPos);

    return {pageIndex, pdfPos.x, pdfPos.y};
}

void
DocumentView::remapNarrowForRotation(bool clockwise) noexcept
{
    if (!m_is_narrow)
        return;
    const double l = m_narrow_local_normalized.left();
    const double t = m_narrow_local_normalized.top();
    const double w = m_narrow_local_normalized.width();
    const double h = m_narrow_local_normalized.height();
    // After a 90° rotation the page swaps width/height in device space.
    // Remap the normalized rect so it continues to cover the same visual area.
    // 90° CW:  (l, t, w, h) → (1−t−h, l,     h, w)
    // 90° CCW: (l, t, w, h) → (t,     1−l−w, h, w)
    if (clockwise)
        m_narrow_local_normalized = QRectF(1.0 - t - h, l, h, w);
    else
        m_narrow_local_normalized = QRectF(t, 1.0 - l - w, h, w);
}

QRectF
DocumentView::narrowSceneRect() const noexcept
{
    const int endPage
        = (m_narrow_page_end < 0) ? m_narrow_page : m_narrow_page_end;
    const bool isPageRange = (endPage != m_narrow_page);

    // For a multi-page (pages-narrow) range, derive bounds from the
    // pre-computed page offsets rather than from materialized page items.
    // Items may not exist yet for the whole range, so using m_page_items_hash
    // produces an incomplete / empty rect that makes scrolling wonky.
    if (isPageRange && static_cast<int>(m_page_offsets.size()) > endPage + 1)
    {
        const double start = m_page_offsets[m_narrow_page];
        const double end   = m_page_offsets[endPage + 1];
        const QRectF &lr   = m_layout_scene_rect;

        if (m_layout_mode == LayoutMode::HORIZONTAL)
            return QRectF(start, lr.top(), end - start, lr.height());

        // VERTICAL / SINGLE / BOOK — main axis is Y
        return QRectF(lr.left(), start, lr.width(), end - start);
    }

    // Region-narrow (single page): use the page item for the exact local rect.
    QRectF unioned;
    for (int p = m_narrow_page; p <= endPage; ++p)
    {
        const auto *pageItem = m_page_items_hash.value(p, nullptr);
        if (!pageItem)
            continue;
        const QSizeF sz = pageItem->fullRect().size();
        if (sz.isEmpty())
            continue;
        QRectF localRect(m_narrow_local_normalized.left() * sz.width(),
                         m_narrow_local_normalized.top() * sz.height(),
                         m_narrow_local_normalized.width() * sz.width(),
                         m_narrow_local_normalized.height() * sz.height());
        // Not the margins that are trimmed away
        if (const QRectF shown = localRect.intersected(pageItem->boundingRect());
            !shown.isEmpty())
            localRect = shown;
        const QRectF sceneRect = pageItem->mapToScene(localRect).boundingRect();
        unioned = unioned.isNull() ? sceneRect : unioned.united(sceneRect);
    }
    return unioned;
}

void
DocumentView::refreshNarrowVisuals() noexcept
{
    const QRectF nr = narrowSceneRect();
    if (!nr.isValid())
        return;

    m_gview->setNarrowRect(nr);
    m_gview->setSceneRect(nr);
}

void
DocumentView::applyNarrow(QRectF sceneRect) noexcept
{
    int pageno;
    GraphicsImageItem *pageItem;
    if (!pageAtScenePos(sceneRect.center(), pageno, pageItem))
        return;

    const QRectF localRect = pageItem->mapFromScene(sceneRect).boundingRect();
    const QSizeF sz        = pageItem->fullRect().size();
    if (sz.isEmpty())
        return;

    m_narrow_page             = pageno;
    m_narrow_page_end         = pageno;
    m_narrow_local_normalized = QRectF(
        localRect.left() / sz.width(), localRect.top() / sz.height(),
        localRect.width() / sz.width(), localRect.height() / sz.height());
    m_is_narrow = true;

    // Zoom to fit the narrow region in the viewport
    const double vw = m_gview->viewport()->width();
    const double vh = m_gview->viewport()->height();
    const double nw = sceneRect.width();
    const double nh = sceneRect.height();
    if (nw > 0 && nh > 0)
    {
        const double fitZoom
            = std::min(vw * m_current_zoom / nw, vh * m_current_zoom / nh);
        setZoom(std::clamp(fitZoom, MIN_ZOOM_FACTOR, MAX_ZOOM_FACTOR), false);
    }

    refreshNarrowVisuals();
    m_gview->centerOn(narrowSceneRect().center());
    m_gview->flashScrollbars();
    emit narrowModeChanged(true);

    // Restore previous mode after region draw. Default to TextSelection for
    // text-capable docs and RegionSelection for image docs (no text layer).
    const auto restoreMode
        = (m_gview->getDefaultMode() != GraphicsView::Mode::None)
              ? m_gview->getDefaultMode()
              : (m_model->isImage() ? GraphicsView::Mode::RegionSelection
                                    : GraphicsView::Mode::TextSelection);
    m_gview->setMode(restoreMode);
    emit selectionModeChanged(restoreMode);
}

void
DocumentView::NarrowToSectionByTitle(const QString &title) noexcept
{
    if (!m_model)
        return;

    fz_outline *outline = m_model->getOutline();
    if (!outline)
        outline = m_model->getGeneratedOutline();
    if (!outline)
        return;

    struct Section
    {
        QString title;
        int depth;
        int startPage0;
        int endPage0;
    };

    QList<Section> sections;
    std::function<void(fz_outline *, int)> harvest
        = [&](fz_outline *node, int depth)
    {
        for (fz_outline *n = node; n; n = n->next)
        {
            const int pageno = m_model->resolveOutlineNode(n);
            if (pageno >= 0)
                sections.append({QString(n->title ? n->title : "").simplified(),
                                 depth, pageno, -1});
            if (n->down)
                harvest(n->down, depth + 1);
        }
    };
    harvest(outline, 0);

    if (sections.isEmpty())
        return;

    const int totalPages = m_model->numPages();

    for (int i = 0; i < sections.size(); ++i)
    {
        const QString cp1 = sections[i].title + ".";
        const QString cp2 = sections[i].title + " ";
        int end           = totalPages - 1;
        for (int j = i + 1; j < sections.size(); ++j)
        {
            const bool descendant = sections[j].depth > sections[i].depth
                                    || sections[j].title.startsWith(cp1)
                                    || sections[j].title.startsWith(cp2);
            if (sections[j].startPage0 > sections[i].startPage0 && !descendant)
            {
                end = sections[j].startPage0;
                break;
            }
        }
        sections[i].endPage0 = std::max(end, sections[i].startPage0);
    }

    int chosen = -1;
    for (int i = 0; i < sections.size(); ++i)
    {
        if (sections[i].title.compare(title, Qt::CaseInsensitive) == 0)
        {
            chosen = i;
            break;
        }
    }
    if (chosen < 0)
    {
        for (int i = 0; i < sections.size(); ++i)
        {
            if (sections[i].title.contains(title, Qt::CaseInsensitive))
            {
                chosen = i;
                break;
            }
        }
    }

    if (chosen < 0)
        return;

    NarrowToPages(sections[chosen].startPage0 + 1,
                  sections[chosen].endPage0 + 1);
}

void
DocumentView::NarrowToRegion() noexcept
{
    if (m_is_narrow)
    {
        WidenRegion();
        return;
    }
    startRegionSelect([this](QRectF area) { applyNarrow(area); },
                      tr("Drag to select the region to narrow to "
                         "(Esc to cancel)"));
}

void
DocumentView::ZoomToRegion(QRectF sceneRect) noexcept
{
    int pageno;
    GraphicsImageItem *pageItem;
    if (!pageAtScenePos(sceneRect.center(), pageno, pageItem))
        return;

    const QRectF localRect = pageItem->mapFromScene(sceneRect).boundingRect();
    const QSizeF sz        = pageItem->fullRect().size();
    if (sz.isEmpty())
        return;

    // Selection midpoint in page-local normalized coords, captured before
    // the zoom change so it can be re-mapped to the new page geometry below
    // — same idea as the anchor-restore used for cursor-anchored zoom.
    const double relX
        = (localRect.left() + localRect.width() / 2.0) / sz.width();
    const double relY
        = (localRect.top() + localRect.height() / 2.0) / sz.height();

    const double vw = m_gview->viewport()->width();
    const double vh = m_gview->viewport()->height();
    const double nw = sceneRect.width();
    const double nh = sceneRect.height();
    if (nw <= 0 || nh <= 0)
        return;

    const double fitZoom
        = std::min(vw * m_current_zoom / nw, vh * m_current_zoom / nh);
    setZoom(std::clamp(fitZoom, MIN_ZOOM_FACTOR, MAX_ZOOM_FACTOR), false);

    // Re-fetch the page item — repositionPages() may have rebuilt it — then
    // center the viewport on the selection's midpoint at the new zoom.
    GraphicsImageItem *newItem = m_page_items_hash.value(pageno, nullptr);
    if (newItem)
    {
        const QSizeF newSz = newItem->fullRect().size();
        m_gview->centerOn(newItem->mapToScene(
            QPointF(relX * newSz.width(), relY * newSz.height())));
    }
    m_gview->flashScrollbars();
}

void
DocumentView::ZoomToSelection() noexcept
{
    startRegionSelect([this](QRectF area) { ZoomToRegion(area); },
                      tr("Drag to select the region to zoom to "
                         "(Esc to cancel)"));
}

void
DocumentView::WidenRegion() noexcept
{
    if (!m_is_narrow)
        return;
    m_is_narrow               = false;
    m_narrow_page             = -1;
    m_narrow_page_end         = -1;
    m_narrow_local_normalized = {};
    m_gview->clearNarrowRect();
    updateSceneRect();
    m_gview->flashScrollbars();
    emit narrowModeChanged(false);
    emit narrowPageRangeChanged(-1, -1, m_model ? m_model->numPages() : 0);
}

// Narrow to an inclusive range of 1-indexed pages. The narrow rect covers
// the full extent of every page in the range so scrolling stays within
// those pages and search/filter is limited to them.
void
DocumentView::NarrowToPages(int startPage1, int endPage1) noexcept
{
    if (!m_model)
        return;

    const int total = m_model->numPages();
    if (total <= 0)
        return;

    int start = std::min(startPage1, endPage1);
    int end   = std::max(startPage1, endPage1);
    if (start < 1)
        start = 1;
    if (end > total)
        end = total;
    if (start > total || end < 1)
        return;

    m_narrow_page             = start - 1;
    m_narrow_page_end         = end - 1;
    m_narrow_local_normalized = QRectF(0.0, 0.0, 1.0, 1.0);
    m_is_narrow               = true;

    // Ensure the first page in the range is materialized before computing
    // the scene rect.
    GotoPage(start);

    refreshNarrowVisuals();
    const QRectF nr = narrowSceneRect();
    if (nr.isValid())
        m_gview->centerOn(nr.center());
    m_gview->flashScrollbars();
    emit narrowModeChanged(true);
    emit narrowPageRangeChanged(start, end, m_model->numPages());
}

// Re display the jump marker (e.g. after a jump link is activated), useful
// if user lost track of it for example.
void
DocumentView::Reshow_jump_marker() noexcept
{
    if (m_old_jump_marker_loc.pageno < 0)
        return;

    GraphicsImageItem *pageItem
        = m_page_items_hash.value(m_old_jump_marker_loc.pageno, nullptr);
    if (!pageItem)
        return;

    const QPointF targetPixelPos = m_model->toPixelSpace(
        m_old_jump_marker_loc.pageno,
        {m_old_jump_marker_loc.x, m_old_jump_marker_loc.y});
    const QPointF scenePos = pageItem->mapToScene(targetPixelPos);

    if (m_jump_marker && m_config.jump_marker.enabled)
        m_jump_marker->showAt(scenePos.x(), scenePos.y());
}

void
DocumentView::zoomHelper(const PageLocation &loc) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::zoomHelper(): Zooming to" << m_current_zoom;
#endif

    if (m_model->isImage())
    {
        m_model->setZoom(m_current_zoom);
        renderImage();
    }
    else
    {
        // Resizing the scene moves the scrollbars, whose handlers update
        // m_pageno to whatever page now sits at the old scroll offset (the
        // last page, when zooming in a lot). Remember the page we started on.
        const int anchorPage = m_pageno;

        // Renders at the old zoom would be discarded anyway; stop them now.
        cancelAllRenders();

        {
            const QScopedValueRollback<bool> settling(m_zoom_settling, true);
            m_gview->setUpdatesEnabled(false);
            m_gscene->blockSignals(true);
            ClearTextSelection();
            m_model->setZoom(m_current_zoom);
            cachePageStride();
            updateSceneRect();
            repositionPages();
            m_gscene->blockSignals(false);
            m_gview->setUpdatesEnabled(true);

            m_gview->flashScrollbars();

            // Restore the exact viewport position
            if (loc.pageno != -1)
                CenterOnLocation(loc);
            else
                // Fallback if we were out of bounds
                GotoPage(anchorPage);
        }
        finishZoomScroll();

        // repositionPages() removed the links and annotations. If the zoom is
        // the one it was, no scroll follows that would have them drawn again.
        m_scroll_page_update_timer->start();
    }

    emit zoomChanged(m_current_zoom);
#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnZoomChanged);
#endif
}

void
DocumentView::handleHScrollValueChanged(int value) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::handleHScrollValueChanged(): Scrollbar value "
             << "changed to" << value;
#endif

    // Don't render on scroll for single-page documents or images
    if (m_layout_mode == LayoutMode::SINGLE || m_zoom_settling)
        return;

    noteScrollMotion(value);
    showScrolledPages();
}

void
DocumentView::noteScrollMotion(int value) noexcept
{
    if (!m_scroll_clock.isValid())
        m_scroll_clock.start();
    const qint64 now = m_scroll_clock.elapsed();

    if (m_last_scroll_ms >= 0)
    {
        const qint64 dt = std::max<qint64>(1, now - m_last_scroll_ms);
        const double v
            = std::abs(value - m_last_scroll_value) / static_cast<double>(dt);
        // A long pause starts the average over.
        m_scroll_speed = dt > 200 ? v : 0.5 * m_scroll_speed + 0.5 * v;
    }
    m_last_scroll_ms    = now;
    m_last_scroll_value = value;
}

// More than about one and a half screens per second, and still moving.
bool
DocumentView::isScrollingFast() const noexcept
{
    if (m_last_scroll_ms < 0 || !m_scroll_clock.isValid())
        return false;
    if (m_scroll_clock.elapsed() - m_last_scroll_ms > 150)
        return false;

    const int extent = (m_layout_mode == LayoutMode::HORIZONTAL)
                           ? m_gview->viewport()->width()
                           : m_gview->viewport()->height();
    return m_scroll_speed * 1000.0 > 1.5 * std::max(1, extent);
}

void
DocumentView::pruneRendersForScroll() noexcept
{
    const std::set<int> &visible = getVisiblePages();
    PageList wanted(visible.begin(), visible.end());
    // While scrolling fast only what is on screen matters; the pages around
    // it come back once the scrolling slows down.
    if (!isScrollingFast())
    {
        const PageList preload = getPreloadPages(visible);
        wanted.insert(wanted.end(), preload.begin(), preload.end());
        std::sort(wanted.begin(), wanted.end());
    }
    prunePendingRenders(wanted);
}

// The layout and the scroll position have their new values after a zoom
void
DocumentView::finishZoomScroll() noexcept
{
    if (m_layout_mode == LayoutMode::SINGLE)
        return;
    // Zooming is not scrolling: the next scroll is measured from here
    m_last_scroll_value = (m_layout_mode == LayoutMode::HORIZONTAL)
                              ? m_hscroll->value()
                              : m_vscroll->value();
    showScrolledPages();
}

// The view moved, by scrolling or zooming: render what it shows now.
void
DocumentView::showScrolledPages() noexcept
{
    // During fast scrolling, only invalidate cache, don't trigger render
    invalidateVisiblePagesCache();

    updateCurrentPage();

    // Anything queued or running for pages we've scrolled past is dead weight
    // and would delay the pages that are on screen now.
    pruneRendersForScroll();

    // Immediately request renders for currently visible pages so they don't
    // appear blank during fast scrolling (requestPageRender is a no-op if the
    // page is already pending).
    // Pages that already have a sharp render are left alone: the debounced
    // refresh below decides whether they need a new one.
    for (int pageno : getVisiblePages())
    {
        if (!m_pending_renders.contains(pageno)
            && !m_placeholder_pages.contains(pageno)
            && m_page_items_hash.value(pageno, nullptr)
            && m_page_render_keys.value(pageno) == currentPageRenderKey())
            continue;
        requestPageRender(pageno);
    }

    // Always restart the timer (debouncing)
    m_scroll_page_update_timer->start();

    // That one never fires while the view keeps moving. Not done right here:
    // what caused the scroll may be an item of a page that goes, e.g. a link.
    if (!m_scroll_drop_timer->isActive())
        m_scroll_drop_timer->start();

    // Don't trigger HQ render during rapid scrolling
    m_hq_render_timer->stop();
}

void
DocumentView::handleVScrollValueChanged(int value) noexcept
{
    // Don't render on scroll for single-page documents or images
    if (m_layout_mode == LayoutMode::SINGLE || m_zoom_settling)
        return;

    noteScrollMotion(value);
    showScrolledPages();
}
