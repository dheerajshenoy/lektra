#include "BrowseLinkItem.hpp"
#include "Config.hpp"
#include "Model.hpp"
#include "PageTransform.hpp"
#include "SharedImages.hpp"

#include <QElapsedTimer>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <array>
#include <unordered_map>

// The number in the whole document of a page that is given by its chapter and
// its place in there (EPUB), or -1 if the target does not exist.
static int
pageNumberAt(fz_context *ctx, fz_document *doc, fz_location loc)
{
    return loc.page < 0 ? -1 : fz_page_number_from_location(ctx, doc, loc);
}

void
Model::clearPageCache() noexcept
{
    std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);

    m_page_lru_cache.clear();
}

bool
Model::releaseCaches() noexcept
{
    {
        std::lock_guard<std::mutex> lock(m_work_mutex);
        for (const QFuture<void> &work : m_work_futures)
            if (!work.isFinished())
                return false;
    }

    std::unique_lock<std::mutex> doc_lock(m_doc_mutex, std::try_to_lock);
    if (!doc_lock)
        return false;

    {
        // Not forgetText(): the text has not changed
        std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
        m_page_lru_cache.clear();
        m_text_cache.clear();
        m_stext_page_cache.clear();
    }
    clearDjvuPages();
    if (m_ctx)
        fz_empty_store(m_ctx);
    return true;
}

// Each document has a store of its own. One for all of them would not work:
// MuPDF compares the objects it finds inline in a PDF (fonts, color spaces) by
// their content only, so one document could get the fonts of another.
void
Model::shrinkStore() noexcept
{
    // In percent of behavior.mupdf_store_size: about 30 MB of the default
    constexpr unsigned int HIDDEN_STORE_PERCENT = 12;
    if (m_ctx)
        fz_shrink_store(m_ctx, HIDDEN_STORE_PERCENT);
}

void
Model::ensurePageCached(int pageno, const RenderCancel *cancel) noexcept
{
#ifndef NDEBUG
    qDebug() << "Model::ensurePageCached(): Ensuring page" << pageno
             << "is cached";
#endif
    {
        std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
        if (m_page_lru_cache.has(pageno))
            return;
    }

    // Not cached, build it
    // Build outside the lock — expensive, but safe
    buildPageCache(pageno, cancel);
}

void
Model::keepPageLoads(const std::vector<int> &pages) noexcept
{
    std::lock_guard<std::mutex> lock(m_page_load_mutex);
    if (m_loading_page >= 0 && m_page_load_by->cancelled()
        && std::find(pages.begin(), pages.end(), m_loading_page) == pages.end())
        std::atomic_ref<int>(m_page_load_cookie.abort)
            .store(1, std::memory_order_relaxed);
}

void
Model::buildPageCache(int pageno, const RenderCancel *cancel) noexcept
{
    if (m_filetype == FileType::DJVU)
        return; // drawn for a render job, see renderDjvuPage()

    PageCacheEntry entry;
    std::vector<CachedLink> links;
    std::vector<CachedAnnotation> annotations;
    // The ones being read: out here, as an error in fz_try skips destructors
    CachedLink cl;
    CachedAnnotation ca;

    fz_context *ctx = cloneContext();
    if (!ctx)
    {
        qWarning() << "Failed to clone context for page cache";
        return;
    }

    fz_page *page          = nullptr;
    fz_display_list *dlist = nullptr;
    fz_device *list_dev    = nullptr;
    fz_link *head          = nullptr;
    bool success           = false;
    fz_rect bounds;

    std::lock_guard<std::mutex> lock(m_doc_mutex);

    // While this waited for the lock, another caller may have loaded the page
    // or this one may have cancelled.
    bool needed = false;
    {
        std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
        needed = !m_page_lru_cache.has(pageno);
    }
    fz_cookie *cookie = nullptr;
    if (needed && cancel)
    {
        std::lock_guard<std::mutex> load_lock(m_page_load_mutex);
        needed = !cancel->cancelled();
        if (needed)
        {
            m_page_load_cookie = {};
            m_loading_page     = pageno;
            m_page_load_by     = cancel;
            cookie             = &m_page_load_cookie;
        }
    }
    if (!needed)
    {
        fz_drop_context(ctx);
        return;
    }
    const auto loaded = qScopeGuard([this, cookie]
    {
        if (!cookie)
            return;
        std::lock_guard<std::mutex> load_lock(m_page_load_mutex);
        m_loading_page = -1;
        m_page_load_by = nullptr;
    });

    fz_var(dlist);
    fz_var(head);
    fz_var(list_dev);
    fz_var(page);
    fz_var(success);
    fz_try(ctx)
    {
        page = fz_load_page(ctx, m_doc, pageno);
        if (!page)
            fz_throw(ctx, FZ_ERROR_GENERIC, "Failed to load page");

        const auto [w, h] = getPageDimensions(pageno);
        bounds            = (w >= 0 && h >= 0) ? fz_rect{0, 0, w, h}
                                               : fz_bound_page(ctx, page);

        dlist    = fz_new_display_list(ctx, bounds);
        list_dev = fz_new_list_device(ctx, dlist);

        fz_run_page(ctx, page, list_dev, fz_identity, cookie);
        fz_close_device(ctx, list_dev);

        entry.repeated_images = shared_images::find(ctx, dlist, cookie);

        // An aborted run returns normally with a truncated list; caching it
        // would show a half-empty page from then on.
        if (cookie
            && std::atomic_ref<int>(cookie->abort)
                   .load(std::memory_order_relaxed))
            fz_throw(ctx, FZ_ERROR_ABORT, "page cache build aborted");

        {
            const float w = bounds.x1 - bounds.x0;
            const float h = bounds.y1 - bounds.y0;

            std::lock_guard<std::mutex> lock(m_page_dim_mutex);
            m_page_dim_cache.set(pageno, w, h);
        }

        if (m_config.links.enabled && supports_links())
        {
            head = fz_load_links(ctx, page);
            for (fz_link *link = head; link; link = link->next)
            {
                if (!link->uri || !link->uri[0])
                    continue;

                cl      = CachedLink{};
                cl.rect = link->rect;
                cl.uri  = QString::fromUtf8(link->uri);

                // Store source location for all link types (where the link is
                // located)
                cl.source_loc.x = link->rect.x0;
                cl.source_loc.y = link->rect.y0;

                if (fz_is_external_link(ctx, link->uri))
                {
                    cl.type = BrowseLinkItem::LinkType::External;
                }
                else if (cl.uri.startsWith("#page"))
                {
                    float xp, yp;
                    fz_location loc
                        = fz_resolve_link(ctx, m_doc, link->uri, &xp, &yp);
                    cl.type        = BrowseLinkItem::LinkType::Page;
                    cl.target_page = pageNumberAt(ctx, m_doc, loc);
                }
                else
                {
                    fz_link_dest dest
                        = fz_resolve_link_dest(ctx, m_doc, link->uri);
                    cl.type         = BrowseLinkItem::LinkType::Location;
                    cl.target_page  = pageNumberAt(ctx, m_doc, dest.loc);
                    cl.target_loc.x = dest.x;
                    cl.target_loc.y = dest.y;
                    cl.zoom         = dest.zoom;
                }

                links.push_back(std::move(cl));
            }
        }

        pdf_page *pdfPage = pdf_page_from_fz_page(ctx, page);
        if (pdfPage)
        {
            float color[3]{0.0f, 0.0f, 0.0f};

            for (pdf_annot *annot = pdf_first_annot(ctx, pdfPage); annot;
                 annot            = pdf_next_annot(ctx, annot))
            {
                ca      = CachedAnnotation{};
                ca.rect = pdf_bound_annot(ctx, annot);
                if (fz_is_infinite_rect(ca.rect) || fz_is_empty_rect(ca.rect))
                    continue;

                ca.type = pdf_annot_type(ctx, annot);

                // Only get text for annotations that typically have it
                const char *contents = pdf_annot_contents(ctx, annot);
                if (contents)
                    ca.text = QString::fromUtf8(contents);

                ca.index   = pdf_to_num(ctx, pdf_annot_obj(ctx, annot));
                ca.opacity = pdf_annot_opacity(ctx, annot);

                switch (ca.type)
                {
                    case PDF_ANNOT_POPUP:
                    case PDF_ANNOT_TEXT:
                        annotColorRgb(ctx, annot, color);
                        ca.color = QColor::fromRgbF(color[0], color[1],
                                                    color[2], ca.opacity);
                        break;

                    case PDF_ANNOT_HIGHLIGHT:
                    case PDF_ANNOT_UNDERLINE:
                    case PDF_ANNOT_SQUIGGLY:
                    case PDF_ANNOT_STRIKE_OUT:
                    {
                        annotColorRgb(ctx, annot, color);
                        ca.color     = QColor::fromRgbF(color[0], color[1],
                                                        color[2], ca.opacity);
                        const int qc = pdf_annot_quad_point_count(ctx, annot);
                        ca.quad_rects.reserve(qc);
                        for (int qi = 0; qi < qc; ++qi)
                            ca.quad_rects.push_back(fz_rect_from_quad(
                                pdf_annot_quad_point(ctx, annot, qi)));
                    }
                    break;

                    case PDF_ANNOT_SQUARE:
                    case PDF_ANNOT_FREE_TEXT: // the colour is the background
                    case PDF_ANNOT_CIRCLE:
                    case PDF_ANNOT_POLYGON:
                    {
                        annotColorRgb(ctx, annot, color);
                        ca.color = QColor::fromRgbF(color[0], color[1],
                                                    color[2], ca.opacity);
                    }
                    break;

                    case PDF_ANNOT_STAMP: // only the images of Lektra
                    {
                        AnnotGeometry g;
                        if (!isImageAnnot(ctx, annot)
                            || !readImageFrame(ctx, annot, g))
                            continue;
                        ca.framed = true;
                        ca.center = g.center;
                        ca.ux     = g.ux;
                        ca.uy     = g.uy;
                        ca.color  = Qt::transparent;
                    }
                    break;

                    default:
                        continue;
                }

                annotations.push_back(std::move(ca));
            }
        }

        if (!links.empty())
            entry.links = std::make_shared<const std::vector<CachedLink>>(
                std::move(links));
        if (!annotations.empty())
            entry.annotations
                = std::make_shared<const std::vector<CachedAnnotation>>(
                    std::move(annotations));

        entry.display_list = dlist;
        entry.bounds       = bounds;
        entry.pageno       = pageno;
        success            = true;
    }
    fz_always(ctx)
    {
        fz_drop_link(ctx, head);
        fz_drop_device(ctx, list_dev);
        fz_drop_page(ctx, page);
        if (!success && dlist)
            fz_drop_display_list(ctx, dlist);
    }
    fz_catch(ctx)
    {
        if (fz_caught(ctx) != FZ_ERROR_ABORT)
            qWarning() << "Failed to build page cache for page" << pageno << ":"
                       << fz_caught_message(ctx);
        fz_ignore_error(ctx);
    }

    if (!success)
    {
        fz_drop_context(ctx);
        return;
    }

    {
        std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
        if (!m_page_lru_cache.has(pageno))
            m_page_lru_cache.put(pageno, std::move(entry));
        else
            fz_drop_display_list(ctx, dlist);
    }

    fz_drop_context(ctx);
}

// Returns page dimensions in points (1/72 inch) if known, otherwise (-1,
// -1)
std::tuple<float, float>
Model::getPageDimensions(int pageno) const noexcept
{
    std::lock_guard<std::mutex> lock(m_page_dim_mutex);
    if (pageno < 0 || pageno >= m_page_count || m_page_dim_cache.known.empty()
        || pageno >= (int)m_page_dim_cache.known.size()
        || !m_page_dim_cache.known[pageno])
    {
        return {-1.0f, -1.0f};
    }
    return {m_page_dim_cache.dimensions[pageno].width_pts,
            m_page_dim_cache.dimensions[pageno].height_pts};
}

// The page's size as a rectangle at the origin, or its real bounds, read from
// the document, while the size is not known yet. Takes m_doc_mutex, so do not
// call it with that held. Throws MuPDF errors: call it inside fz_try.
fz_rect
Model::pageBoundsPts(fz_context *ctx, int pageno) const
{
    const auto [w, h] = getPageDimensions(pageno);
    if (w >= 0 && h >= 0)
        return {0, 0, w, h};

    if (m_filetype == FileType::DJVU)
    {
        std::lock_guard<std::mutex> lock(m_doc_mutex);
        const PageDimension size = djvuPageSize(pageno);
        return {0, 0, size.width_pts, size.height_pts};
    }

    fz_page *page  = nullptr;
    fz_rect bounds = fz_empty_rect;
    fz_var(page);
    fz_var(bounds);

    // The error goes on to the caller's fz_try, which skips destructors:
    // unlock by hand first.
    std::unique_lock<std::mutex> lock(m_doc_mutex);
    fz_try(ctx)
    {
        page   = fz_load_page(ctx, m_doc, pageno);
        bounds = fz_bound_page(ctx, page);
    }
    fz_always(ctx)
    {
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx)
    {
        lock.unlock();
        fz_rethrow(ctx);
    }
    return bounds;
}

fz_point
Model::toPDFSpace(int pageno, QPointF pixelPos) const noexcept
{
    fz_point p{0, 0};

    const auto [width_pts, height_pts] = getPageDimensions(pageno);

    fz_rect bounds = {0, 0, width_pts, height_pts};

    // Re-create the same transform used in rendering
    const float scale = m_zoom * m_dpr * m_dpi;
    fz_matrix transform
        = buildRenderTransform(bounds, scale, m_rotation, m_flip_h, m_flip_v);

    // Adjust for Qt's Device Pixel Ratio
    float physicalX = pixelPos.x() * m_dpr;
    float physicalY = pixelPos.y() * m_dpr;

    p.x = physicalX;
    p.y = physicalY;

    // Invert transformation to get PDF space coordinates
    fz_matrix inv_transform = fz_invert_matrix(transform);
    p                       = fz_transform_point(p, inv_transform);

    return p;
}

QPointF
Model::toPixelSpace(int pageno, fz_point p) const noexcept
{
    // Get cached page dimensions instead of loading the page
    const auto [width_pts, height_pts] = getPageDimensions(pageno);

    fz_rect bounds = {0, 0, width_pts, height_pts};

    // Re-create the same transform used in rendering
    const float scale = m_zoom * m_dpr * m_dpi;
    fz_matrix transform
        = buildRenderTransform(bounds, scale, m_rotation, m_flip_h, m_flip_v);

    // Transform point to device space
    fz_point device_point = fz_transform_point(p, transform);
    float localX          = device_point.x;
    float localY          = device_point.y;

    // Adjust for Qt's Device Pixel Ratio
    return QPointF(localX / m_dpr, localY / m_dpr);
}

void
Model::invalidatePageCache(int pageno) noexcept
{
    std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
    m_page_lru_cache.remove(pageno);
    forgetPageText(pageno);
    forgetUrlLinks(pageno);
}

void
Model::invalidatePageCaches() noexcept
{
    std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
    m_page_lru_cache.clear();

    // The page sizes stay right until the document is closed. So does the text
    // of a DjVu file, which comes here for every zoom and rotation, for the
    // images above.
    if (m_filetype == FileType::DJVU || m_is_image)
        return;

    forgetText();
}

void
Model::setPageSizes(const std::vector<PageDimension> &sizes,
                    const std::vector<PageDimension> &guess) noexcept
{
    std::lock_guard<std::mutex> lock(m_page_dim_mutex);
    m_default_page_dim = sizes.empty() ? PageDimension{} : sizes.front();
    m_page_dim_cache.dimensions = guess;
    m_page_dim_cache.dimensions.resize(sizes.size(), m_default_page_dim);
    m_page_dim_cache.known.assign(sizes.size(), false);
    for (int p = 0; p < static_cast<int>(sizes.size()); ++p)
        if (sizes[p].width_pts > 0 && sizes[p].height_pts > 0)
            m_page_dim_cache.set(p, sizes[p].width_pts, sizes[p].height_pts);
}

void
Model::measurePagesAsync() noexcept
{
    // The pages of a reflowable document all have the size of its layout
    if (m_is_image || supports_reflow())
        return;

    // With the sizes that the pages are laid out with until then
    using Sizes = std::vector<std::pair<int, PageDimension>>;
    Sizes todo;
    for (int p = 0; p < m_page_count; ++p)
        if (!page_dimension_known(p))
            todo.emplace_back(p, page_dimension_pts(p));
    if (todo.empty())
        return;

    const quint64 id = ++m_page_measure_id;

    // On the GUI thread, so that the sizes do not change during a layout
    auto apply = [this, id](const Sizes &sizes, bool changed)
    {
        if (id != m_page_measure_id)
            return; // of a document that is gone

        {
            std::lock_guard<std::mutex> lock(m_page_dim_mutex);
            for (const auto &[pageno, size] : sizes)
                m_page_dim_cache.set(pageno, size.width_pts, size.height_pts);
        }
        if (changed)
            emit pageSizesChanged();
    };

    trackWork(QtConcurrent::run(
        [this, apply, todo = std::move(todo)](QPromise<void> &promise)
    {
        fz_context *ctx = cloneContext();
        if (!ctx)
            return;

        Sizes sizes;
        bool changed    = false;
        const auto flush = [&]
        {
            if (!sizes.empty())
                QMetaObject::invokeMethod(
                    this, [apply, batch = std::exchange(sizes, {}),
                           changed = std::exchange(changed, false)]
                { apply(batch, changed); }, Qt::QueuedConnection);
        };

        QElapsedTimer sinceFlush;
        sinceFlush.start();
        for (const auto &[pageno, guess] : todo)
        {
            if (promise.isCanceled())
                break;

            fz_rect bounds = fz_empty_rect;
            fz_var(bounds);
            fz_try(ctx)
            {
                bounds = pageBoundsPts(ctx, pageno);
            }
            fz_catch(ctx)
            {
                fz_ignore_error(ctx); // keeps the size of the first page
                bounds = fz_empty_rect;
            }
            const PageDimension size{bounds.x1 - bounds.x0,
                                     bounds.y1 - bounds.y0};
            if (size.width_pts > 0 && size.height_pts > 0)
            {
                sizes.emplace_back(pageno, size);
                // Whatever the size is by now: a render that found it out does
                // not lay the pages out again in every layout
                changed |= size.width_pts != guess.width_pts
                           || size.height_pts != guess.height_pts;
            }

            if (sinceFlush.elapsed() >= 250)
            {
                flush();
                sinceFlush.restart();
            }
            // As in checkTextLayer()
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        if (!promise.isCanceled())
            flush();
        fz_drop_context(ctx);
    }));
}

// Returns {page_to_dev, dev_to_page}, or {identity, identity} on failure
std::pair<fz_matrix, fz_matrix>
Model::buildPageTransforms(int pageno) const noexcept
{
    const fz_matrix identity = fz_identity;
    fz_rect bounds           = fz_empty_rect;
    fz_var(bounds);

    fz_try(m_ctx)
    {
        bounds = pageBoundsPts(m_ctx, pageno);
    }
    fz_catch(m_ctx)
    {
        fz_ignore_error(m_ctx);
        return {identity, identity};
    }

    const float scale = logicalScale();
    fz_matrix page_to_dev
        = buildPageToDevMatrix(bounds, scale, m_rotation, m_flip_h, m_flip_v);
    return {page_to_dev, fz_invert_matrix(page_to_dev)};
}

void
Model::clearContentBBoxes() noexcept
{
    std::lock_guard<std::mutex> lock(m_content_bbox_mutex);
    m_content_bbox_cache.clear();
    ++m_content_bbox_generation;
}

Model::ContentBBox
Model::contentBBox(int pageno) noexcept
{
    int generation = 0;
    {
        std::lock_guard<std::mutex> lock(m_content_bbox_mutex);
        generation = m_content_bbox_generation;
    }
    return computeContentBBox(m_ctx, pageno, generation, nullptr)
        .value_or(ContentBBox{});
}

QFuture<Model::ContentBBox>
Model::contentBBoxAsync(int pageno,
                        std::shared_ptr<RenderCancel> cancel) noexcept
{
    {
        std::lock_guard<std::mutex> lock(m_work_mutex);
        m_content_bbox_cancel = cancel;
    }

    auto future = QtConcurrent::run(
        &m_aux_pool,
        [this, pageno, cancel, generation = contentBBoxGeneration()](
            QPromise<ContentBBox> &promise)
    {
        if (promise.isCanceled() || cancel->cancelled())
            return;
        fz_context *ctx = cloneContext();
        if (!ctx)
            return;
        const auto box
            = computeContentBBox(ctx, pageno, generation, cancel.get());
        fz_drop_context(ctx);
        if (box)
            promise.addResult(*box);
    });
    trackWork(QFuture<void>(future));
    return future;
}

std::optional<Model::ContentBBox>
Model::computeContentBBox(fz_context *ctx, int pageno, int generation,
                          RenderCancel *cancel) noexcept
{
    // Fallback for the non-PDF paths: image files and DjVu have no vector
    // "content region" concept — return the full page rect so smart-fit
    // degrades gracefully to plain fit.
    if (m_is_image || m_filetype == FileType::DJVU || !ctx || !m_doc
        || pageno < 0 || pageno >= m_page_count)
    {
        const auto dim = page_dimension_pts(pageno);
        return ContentBBox{0.0f, 0.0f, dim.width_pts, dim.height_pts};
    }

    {
        std::lock_guard<std::mutex> lock(m_content_bbox_mutex);
        auto it = m_content_bbox_cache.find(pageno);
        if (it != m_content_bbox_cache.end())
            return it->second;
    }

    // Run a MuPDF bbox device over the page to accumulate the tight bounds of
    // every draw call. A page that was drawn before is replayed from its
    // display list, which does not need the document (nor its lock).
    fz_display_list *dlist = nullptr;
    fz_rect bounds         = fz_empty_rect;
    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        const PageCacheEntry *entry = m_page_lru_cache.find(pageno);
        if (entry && entry->display_list)
        {
            dlist  = fz_keep_display_list(ctx, entry->display_list);
            bounds = entry->bounds;
        }
    }

    std::unique_lock<std::mutex> doc_lock(m_doc_mutex, std::defer_lock);
    if (!dlist)
        doc_lock.lock();

    fz_cookie *cookie = cancel ? &cancel->cookie : nullptr;
    fz_page *page     = nullptr;
    fz_device *dev    = nullptr;
    fz_rect bbox      = fz_empty_rect;
    fz_var(page);
    fz_var(dev);
    fz_var(bounds);

    fz_try(ctx)
    {
        dev = fz_new_bbox_device(ctx, &bbox);
        if (dlist)
            fz_run_display_list(ctx, dlist, dev, fz_identity, fz_infinite_rect,
                                cookie);
        else
        {
            page   = fz_load_page(ctx, m_doc, pageno);
            bounds = fz_bound_page(ctx, page);
            fz_run_page(ctx, page, dev, fz_identity, cookie);
        }
        // Closing the device of a stopped run fails, and its box is useless
        if (!cancel || !cancel->cancelled())
            fz_close_device(ctx, dev);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_page(ctx, page);
        fz_drop_display_list(ctx, dlist);
    }
    fz_catch(ctx)
    {
        // On error just fall back to the full page rect below.
        fz_ignore_error(ctx);
        bbox = fz_empty_rect;
    }
    if (doc_lock.owns_lock())
        doc_lock.unlock();

    if (cancel && cancel->cancelled())
        return std::nullopt;

    // The size of a page nobody measured yet is only a guess (that of the
    // first page), so go by the page itself.
    PageDimension dim{bounds.x1 - bounds.x0, bounds.y1 - bounds.y0};
    const bool measured = dim.width_pts > 0 && dim.height_pts > 0;
    if (!measured)
        dim = page_dimension_pts(pageno);

    const ContentBBox page_rect = {0.0f, 0.0f, dim.width_pts, dim.height_pts};
    ContentBBox result          = page_rect;
    if (bbox.x1 > bbox.x0 && bbox.y1 > bbox.y0)
    {
        // Clamp to the page rect so quirky content that reports coords
        // outside the mediabox doesn't produce weird fit factors.
        result.x0 = std::max(0.0f, bbox.x0);
        result.y0 = std::max(0.0f, bbox.y0);
        result.x1 = std::min(dim.width_pts, bbox.x1);
        result.y1 = std::min(dim.height_pts, bbox.y1);
        if (result.isEmpty())
            result = page_rect;
    }

    std::lock_guard<std::mutex> lock(m_content_bbox_mutex);
    if (generation != m_content_bbox_generation)
        return std::nullopt; // of a document that is gone
    m_content_bbox_cache[pageno] = result;
    if (measured)
    {
        std::lock_guard<std::mutex> dim_lock(m_page_dim_mutex);
        if (!m_page_dim_cache.isKnown(pageno))
            m_page_dim_cache.set(pageno, dim.width_pts, dim.height_pts);
    }
    return result;
}
