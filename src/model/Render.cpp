#include "BrowseLinkItem.hpp"
#include "Config.hpp"
#include "ImageAnimation.hpp"
#include "Model.hpp"
#include "PageTransform.hpp"
#include "PixmapPost.hpp"
#include "RenderTrace.hpp"
#include "SvgSource.hpp"

#include <QPainter>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <new>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// fz_tint_pixmap maps black to `fg` and white to `bg` over the whole page.
// With black on white (the defaults) that changes nothing but still costs a
// pass over every pixel, so it is skipped; 0/0 means "colours not set".
static bool
needsTint(int fg, int bg) noexcept
{
    if (fg == 0 && bg == 0)
        return false;
    return !(fg == 0x000000 && bg == 0xFFFFFF);
}

// Apply the high-contrast tone stretch to a raw sample buffer. Works for
// any component layout (grayscale, RGB, RGBA) — alpha channels are
// stretched too, but since alpha is either 0 or 255 for opaque pages, the
// stretch is a no-op on them.
static void
applyHighContrastSamples(unsigned char *samples, size_t n_bytes,
                         const unsigned char lut[256]) noexcept
{
    for (size_t i = 0; i < n_bytes; ++i)
        samples[i] = lut[samples[i]];
}

// ============================================================================
// Image Tracking Device for Selective Inversion
// ============================================================================
// This device wraps a draw device and records bounding boxes of all images
// rendered to the page. After inversion, these regions can be restored.

// Synthetic bolding: after each text fill, the same text is stroked with a
// thin line of the same colour. The width is given in device pixels and
// divided by the CTM scale, so it looks the same at any zoom. State is
// thread-local because the draw device cannot carry extra fields and each
// render job owns its thread for the duration of the replay.
namespace text_weight
{
static thread_local void (*t_orig_fill_text)(fz_context *, fz_device *,
                                             const fz_text *, fz_matrix,
                                             fz_colorspace *, const float *,
                                             float, fz_color_params) = nullptr;
static thread_local float t_strength                                 = 0.0f;

static void
fill_text(fz_context *ctx, fz_device *dev, const fz_text *text, fz_matrix ctm,
          fz_colorspace *cs, const float *color, float alpha,
          fz_color_params cp)
{
    t_orig_fill_text(ctx, dev, text, ctm, cs, color, alpha, cp);

    const float scale = fz_matrix_expansion(ctm);
    if (scale <= 0.0f || !dev->stroke_text)
        return;

    fz_stroke_state *ss = fz_new_stroke_state(ctx);
    fz_try(ctx)
    {
        ss->linewidth = t_strength / scale;
        ss->linejoin  = FZ_LINEJOIN_ROUND;
        ss->start_cap = ss->end_cap = ss->dash_cap = FZ_LINECAP_ROUND;
        fz_stroke_text(ctx, dev, text, ss, ctm, cs, color, alpha, cp);
    }
    fz_always(ctx) fz_drop_stroke_state(ctx, ss);
    fz_catch(ctx) fz_rethrow(ctx);
}

static void
install(fz_device *dev, float strength) noexcept
{
    t_strength       = strength;
    t_orig_fill_text = dev->fill_text;
    dev->fill_text   = fill_text;
}
} // namespace text_weight

struct ImageRect
{
    fz_irect bbox;   // Pixel bounding box of the image
    fz_image *image; // Reference to the image (for re-rendering)
    fz_matrix ctm;   // Transform matrix used for this image
    float alpha;     // Alpha value
    fz_color_params color_params;
};

struct fz_image_tracker_device
{
    fz_device super;          // Must be first - base device
    fz_device *target;        // The actual draw device to forward calls to
    fz_matrix page_transform; // Page transform to convert to pixel coords
    ImageRect *rects;         // Dynamic array of image rectangles
    int rect_count;
    int rect_cap;
};

static void
image_tracker_fill_image(fz_context *ctx, fz_device *dev_, fz_image *image,
                         fz_matrix ctm, float alpha,
                         fz_color_params color_params)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);

    // Calculate the bounding box of this image in pixel coordinates
    // Images are rendered into unit rect [0,0,1,1] transformed by ctm
    fz_rect img_rect = fz_transform_rect(fz_unit_rect, ctm);
    fz_irect bbox    = fz_round_rect(img_rect);

    if (dev->rect_count >= dev->rect_cap)
    {
        int new_cap     = dev->rect_cap == 0 ? 16 : dev->rect_cap * 2;
        auto *new_rects = static_cast<ImageRect *>(
            fz_realloc(ctx, dev->rects, new_cap * sizeof(ImageRect)));
        dev->rects    = new_rects;
        dev->rect_cap = new_cap;
    }

    // Store image info for later re-rendering
    ImageRect &ir   = dev->rects[dev->rect_count++];
    ir.bbox         = bbox;
    ir.image        = fz_keep_image(ctx, image); // Keep reference
    ir.ctm          = ctm;
    ir.alpha        = alpha;
    ir.color_params = color_params;

    if (dev->target)
        fz_fill_image(ctx, dev->target, image, ctm, alpha, color_params);
}

// Forward all other calls to target device
static void
image_tracker_fill_path(fz_context *ctx, fz_device *dev_, const fz_path *path,
                        int even_odd, fz_matrix ctm, fz_colorspace *colorspace,
                        const float *color, float alpha, fz_color_params cp)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_fill_path(ctx, dev->target, path, even_odd, ctm, colorspace, color,
                     alpha, cp);
}

static void
image_tracker_stroke_path(fz_context *ctx, fz_device *dev_, const fz_path *path,
                          const fz_stroke_state *stroke, fz_matrix ctm,
                          fz_colorspace *colorspace, const float *color,
                          float alpha, fz_color_params cp)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_stroke_path(ctx, dev->target, path, stroke, ctm, colorspace, color,
                       alpha, cp);
}

static void
image_tracker_clip_path(fz_context *ctx, fz_device *dev_, const fz_path *path,
                        int even_odd, fz_matrix ctm, fz_rect scissor)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_clip_path(ctx, dev->target, path, even_odd, ctm, scissor);
}

static void
image_tracker_clip_stroke_path(fz_context *ctx, fz_device *dev_,
                               const fz_path *path,
                               const fz_stroke_state *stroke, fz_matrix ctm,
                               fz_rect scissor)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_clip_stroke_path(ctx, dev->target, path, stroke, ctm, scissor);
}

static void
image_tracker_fill_text(fz_context *ctx, fz_device *dev_, const fz_text *text,
                        fz_matrix ctm, fz_colorspace *colorspace,
                        const float *color, float alpha, fz_color_params cp)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_fill_text(ctx, dev->target, text, ctm, colorspace, color, alpha, cp);
}

static void
image_tracker_stroke_text(fz_context *ctx, fz_device *dev_, const fz_text *text,
                          const fz_stroke_state *stroke, fz_matrix ctm,
                          fz_colorspace *colorspace, const float *color,
                          float alpha, fz_color_params cp)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_stroke_text(ctx, dev->target, text, stroke, ctm, colorspace, color,
                       alpha, cp);
}

static void
image_tracker_clip_text(fz_context *ctx, fz_device *dev_, const fz_text *text,
                        fz_matrix ctm, fz_rect scissor)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_clip_text(ctx, dev->target, text, ctm, scissor);
}

static void
image_tracker_clip_stroke_text(fz_context *ctx, fz_device *dev_,
                               const fz_text *text,
                               const fz_stroke_state *stroke, fz_matrix ctm,
                               fz_rect scissor)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_clip_stroke_text(ctx, dev->target, text, stroke, ctm, scissor);
}

static void
image_tracker_ignore_text(fz_context *ctx, fz_device *dev_, const fz_text *text,
                          fz_matrix ctm)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_ignore_text(ctx, dev->target, text, ctm);
}

static void
image_tracker_fill_shade(fz_context *ctx, fz_device *dev_, fz_shade *shade,
                         fz_matrix ctm, float alpha, fz_color_params cp)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_fill_shade(ctx, dev->target, shade, ctm, alpha, cp);
}

static void
image_tracker_fill_image_mask(fz_context *ctx, fz_device *dev_, fz_image *image,
                              fz_matrix ctm, fz_colorspace *colorspace,
                              const float *color, float alpha,
                              fz_color_params cp)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_fill_image_mask(ctx, dev->target, image, ctm, colorspace, color,
                           alpha, cp);
}

static void
image_tracker_clip_image_mask(fz_context *ctx, fz_device *dev_, fz_image *image,
                              fz_matrix ctm, fz_rect scissor)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_clip_image_mask(ctx, dev->target, image, ctm, scissor);
}

static void
image_tracker_pop_clip(fz_context *ctx, fz_device *dev_)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_pop_clip(ctx, dev->target);
}

static void
image_tracker_begin_mask(fz_context *ctx, fz_device *dev_, fz_rect area,
                         int luminosity, fz_colorspace *colorspace,
                         const float *bc, fz_color_params cp)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_begin_mask(ctx, dev->target, area, luminosity, colorspace, bc, cp);
}

static void
image_tracker_end_mask(fz_context *ctx, fz_device *dev_, fz_function *fn)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_end_mask_tr(ctx, dev->target, fn);
}

static void
image_tracker_begin_group(fz_context *ctx, fz_device *dev_, fz_rect area,
                          fz_colorspace *cs, int isolated, int knockout,
                          int blendmode, float alpha)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_begin_group(ctx, dev->target, area, cs, isolated, knockout,
                       blendmode, alpha);
}

static void
image_tracker_end_group(fz_context *ctx, fz_device *dev_)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_end_group(ctx, dev->target);
}

static int
image_tracker_begin_tile(fz_context *ctx, fz_device *dev_, fz_rect area,
                         fz_rect view, float xstep, float ystep, fz_matrix ctm,
                         int id, int doc_id)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        return fz_begin_tile_tid(ctx, dev->target, area, view, xstep, ystep,
                                 ctm, id, doc_id);
    return 0;
}

static void
image_tracker_end_tile(fz_context *ctx, fz_device *dev_)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_end_tile(ctx, dev->target);
}

static void
image_tracker_close_device(fz_context *ctx, fz_device *dev_)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);
    if (dev->target)
        fz_close_device(ctx, dev->target);
}

static void
image_tracker_drop_device(fz_context *ctx, fz_device *dev_)
{
    auto *dev = reinterpret_cast<fz_image_tracker_device *>(dev_);

    // Drop all kept image references
    for (int i = 0; i < dev->rect_count; ++i)
        fz_drop_image(ctx, dev->rects[i].image);

    fz_free(ctx, dev->rects);
    // Note: target device is dropped separately by caller
}

static fz_device *
new_image_tracker_device(fz_context *ctx, fz_device *target,
                         fz_matrix page_transform)
{
    auto *dev = fz_new_derived_device(ctx, fz_image_tracker_device);

    dev->super.close_device = image_tracker_close_device;
    dev->super.drop_device  = image_tracker_drop_device;

    dev->super.fill_path        = image_tracker_fill_path;
    dev->super.stroke_path      = image_tracker_stroke_path;
    dev->super.clip_path        = image_tracker_clip_path;
    dev->super.clip_stroke_path = image_tracker_clip_stroke_path;

    dev->super.fill_text        = image_tracker_fill_text;
    dev->super.stroke_text      = image_tracker_stroke_text;
    dev->super.clip_text        = image_tracker_clip_text;
    dev->super.clip_stroke_text = image_tracker_clip_stroke_text;
    dev->super.ignore_text      = image_tracker_ignore_text;

    dev->super.fill_shade      = image_tracker_fill_shade;
    dev->super.fill_image      = image_tracker_fill_image;
    dev->super.fill_image_mask = image_tracker_fill_image_mask;
    dev->super.clip_image_mask = image_tracker_clip_image_mask;

    dev->super.pop_clip    = image_tracker_pop_clip;
    dev->super.begin_mask  = image_tracker_begin_mask;
    dev->super.end_mask    = image_tracker_end_mask;
    dev->super.begin_group = image_tracker_begin_group;
    dev->super.end_group   = image_tracker_end_group;
    dev->super.begin_tile  = image_tracker_begin_tile;
    dev->super.end_tile    = image_tracker_end_tile;

    dev->target         = target;
    dev->page_transform = page_transform;
    dev->rects          = nullptr;
    dev->rect_count     = 0;
    dev->rect_cap       = 0;

    return reinterpret_cast<fz_device *>(dev);
}

// Finds the large images that a page draws several times, each time another part
// of them (see preload_shared_images()). It draws nothing.
struct SharedImage
{
    fz_image *image; // belongs to the display list
    int draws;
    float w, h; // the largest size it is drawn at, in pixels
};

struct fz_shared_image_device
{
    fz_device super;
    SharedImage images[32];
    int count;
};

// The room that the size of an image needs for being fitted to whole pixels
// when it is drawn.
constexpr float IMAGE_FIT_MARGIN = 2.0f;

// How often an image can be halved and still be as large as asked for: the way
// fz_get_pixmap_from_image() finds out how much smaller it can be decoded.
static int
image_halvings(const fz_image *image, float w, float h) noexcept
{
    const int needW = static_cast<int>(w) + 2;
    const int needH = static_cast<int>(h) + 2;
    int n           = 0;
    while (n < 6 && (image->w >> (n + 1)) >= needW
           && (image->h >> (n + 1)) >= needH)
        ++n;
    return n;
}

static void
shared_image_fill_image(fz_context *, fz_device *dev_, fz_image *image,
                        fz_matrix ctm, float, fz_color_params)
{
    constexpr double MIN_PIXELS = 4e6;

    auto *dev = reinterpret_cast<fz_shared_image_device *>(dev_);
    if (image->scalable || static_cast<double>(image->w) * image->h < MIN_PIXELS)
        return;

    // Shown larger than half its size, all of it would have to be decoded at
    // full size
    const float w = std::hypot(ctm.a, ctm.b) + IMAGE_FIT_MARGIN;
    const float h = std::hypot(ctm.c, ctm.d) + IMAGE_FIT_MARGIN;
    if (image_halvings(image, w, h) < 1)
        return;

    for (int i = 0; i < dev->count; ++i)
    {
        SharedImage &shared = dev->images[i];
        if (shared.image != image)
            continue;
        ++shared.draws;
        shared.w = std::max(shared.w, w);
        shared.h = std::max(shared.h, h);
        return;
    }
    if (dev->count < static_cast<int>(std::size(dev->images)))
        dev->images[dev->count++] = {image, 1, w, h};
}

// MuPDF decodes only the part of an image that is drawn, and keeps each part by
// itself. A page that draws many parts of one huge image then unpacks it from
// the start for every one of them. Decode such an image once as a whole before
// the page is drawn: MuPDF keeps that too, and takes the parts from it. Call it
// with what fz_run_display_list() gets. Without it the page is only slower, so
// errors are ignored.
static void
preload_shared_images(fz_context *ctx, fz_display_list *dlist, fz_matrix ctm,
                      fz_rect area, fz_cookie *cookie, size_t maxBytes) noexcept
{
    fz_shared_image_device *dev = nullptr;
    fz_var(dev);
    fz_try(ctx)
    {
        dev                   = fz_new_derived_device(ctx, fz_shared_image_device);
        dev->super.fill_image = shared_image_fill_image;
        fz_run_display_list(ctx, dlist, &dev->super, ctm, area, cookie);
        fz_close_device(ctx, &dev->super);

        for (int i = 0; i < dev->count; ++i)
        {
            if (cookie
                && std::atomic_ref<int>(cookie->abort)
                       .load(std::memory_order_relaxed))
                break;

            const SharedImage &shared = dev->images[i];
            if (shared.draws < 2)
                continue;

            // One that is too large to be kept would be decoded for nothing
            const int halvings = image_halvings(shared.image, shared.w, shared.h);
            const size_t bytes
                = static_cast<size_t>(shared.image->w >> halvings)
                  * static_cast<size_t>(shared.image->h >> halvings)
                  * static_cast<size_t>(std::max<int>(1, shared.image->n));
            if (bytes > maxBytes)
                continue;

            fz_matrix size = fz_scale(shared.w, shared.h);
            int w = 0, h = 0;
            fz_drop_pixmap(ctx, fz_get_pixmap_from_image(ctx, shared.image,
                                                         nullptr, &size, &w, &h));
        }
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, reinterpret_cast<fz_device *>(dev));
    }
    fz_catch(ctx)
    {
        fz_ignore_error(ctx);
    }
}

// The area of a tracked image that lies inside `box`.
static fz_irect
image_area(const ImageRect &image, fz_irect box) noexcept
{
    return fz_intersect_irect(image.bbox, box);
}

// A copy of the part of `pix` that holds all the tracked images, to put them
// back after the colours of the page were changed. Null if there are none. The
// pixels are kept rather than the images drawn again, as those depend on the
// graphics state of the page (clip paths, blend modes, transparency groups).
static fz_pixmap *
save_image_regions(fz_context *ctx, fz_pixmap *pix,
                   const fz_image_tracker_device *tracker)
{
    const fz_irect box = fz_pixmap_bbox(ctx, pix);
    fz_irect all       = fz_empty_irect;
    for (int i = 0; i < tracker->rect_count; ++i)
    {
        const fz_irect area = image_area(tracker->rects[i], box);
        if (fz_is_empty_irect(area))
            continue;
        if (fz_is_empty_irect(all))
            all = area;
        else
            all = {std::min(all.x0, area.x0), std::min(all.y0, area.y0),
                   std::max(all.x1, area.x1), std::max(all.y1, area.y1)};
    }
    if (fz_is_empty_irect(all))
        return nullptr;

    fz_pixmap *saved      = fz_new_pixmap_with_bbox(ctx, pix->colorspace, all,
                                                    nullptr, pix->alpha);
    const size_t rowBytes = static_cast<size_t>(saved->w) * saved->n;
    for (int y = all.y0; y < all.y1; ++y)
        std::memcpy(saved->samples + (y - saved->y) * saved->stride,
                    pix->samples + (y - pix->y) * pix->stride
                        + static_cast<ptrdiff_t>(all.x0 - pix->x) * pix->n,
                    rowBytes);
    return saved;
}

// Puts the images back from what save_image_regions() returned. Images can
// overlap, or be cut in thousands of strips: the page is walked in bands
// between their top and bottom edges, so that each pixel is copied only once.
static void
restore_image_regions(fz_context *ctx, fz_pixmap *pix, const fz_pixmap *saved,
                      const fz_image_tracker_device *tracker) noexcept
{
    const fz_irect box = fz_pixmap_bbox(ctx, pix);
    std::vector<fz_irect> areas;
    std::vector<int> edges;
    for (int i = 0; i < tracker->rect_count; ++i)
    {
        const fz_irect area = image_area(tracker->rects[i], box);
        if (fz_is_empty_irect(area))
            continue;
        areas.push_back(area);
        edges.push_back(area.y0);
        edges.push_back(area.y1);
    }
    std::sort(areas.begin(), areas.end(), [](const auto &a, const auto &b)
    { return a.x0 < b.x0; });
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());

    for (size_t band = 0; band + 1 < edges.size(); ++band)
    {
        const int top    = edges[band];
        const int bottom = edges[band + 1];
        int done         = box.x0; // copied up to here in this band
        for (const fz_irect &area : areas)
        {
            if (area.y0 > top || area.y1 < bottom)
                continue;
            const int left = std::max(area.x0, done);
            if (area.x1 <= left)
                continue;
            const size_t bytes = static_cast<size_t>(area.x1 - left) * pix->n;
            for (int y = top; y < bottom; ++y)
                std::memcpy(
                    pix->samples + (y - pix->y) * pix->stride
                        + static_cast<ptrdiff_t>(left - pix->x) * pix->n,
                    saved->samples + (y - saved->y) * saved->stride
                        + static_cast<ptrdiff_t>(left - saved->x) * saved->n,
                    bytes);
            done = area.x1;
        }
    }
}

Model::RenderJob
Model::createRenderJob(int pageno) const noexcept
{
    RenderJob job;
    job.filepath = m_filepath;
    job.pageno   = pageno;
    job.dpr      = m_dpr;
    job.dpi      = m_dpi;
    job.zoom = m_zoom * m_dpr * m_dpi; // DPI resolution for fz_transform_page
                                       // (divides by 72 internally)
    job.rotation     = m_rotation;
    job.invert_color = m_invert_color;
    job.flip_h       = m_flip_h;
    job.flip_v       = m_flip_v;
    job.colorspace   = m_colorspace;
    return job;
}

// A page that would be an enormous bitmap (deep zoom) is rendered only where it
// is being looked at. Memory and time then depend on the window size rather
// than on the zoom level.
QRect
Model::RenderJob::regionToRender(int fullW, int fullH) const noexcept
{
    constexpr double MAX_FULL_PAGE_PIXELS = 16.0 * 1024.0 * 1024.0;
    constexpr int REGION_ALIGN            = 64;
    if (!has_clip || fullW <= 0 || fullH <= 0
        || static_cast<double>(fullW) * fullH <= MAX_FULL_PAGE_PIXELS)
        return {};

    const auto alignDown = [](double v)
    { return (static_cast<int>(std::floor(v)) / REGION_ALIGN) * REGION_ALIGN; };
    const auto alignUp = [](double v)
    {
        return ((static_cast<int>(std::ceil(v)) + REGION_ALIGN - 1)
                / REGION_ALIGN)
               * REGION_ALIGN;
    };
    const int x0 = alignDown(clip_frac.left() * fullW);
    const int y0 = alignDown(clip_frac.top() * fullH);
    const int x1 = alignUp(clip_frac.right() * fullW);
    const int y1 = alignUp(clip_frac.bottom() * fullH);
    return QRect(x0, y0, x1 - x0, y1 - y0)
        .intersected(QRect(0, 0, fullW, fullH));
}

// The largest size up to `size` that an image is drawn at, to bound its memory.
QSize
Model::cappedImageSize(const QSize &size) noexcept
{
    constexpr double MAX_RENDER_EDGE   = 16384.0;
    constexpr double MAX_RENDER_PIXELS = 64.0 * 1024.0 * 1024.0;

    const double w     = std::max(1, size.width());
    const double h     = std::max(1, size.height());
    const double scale = std::min({1.0, MAX_RENDER_EDGE / w,
                                   MAX_RENDER_EDGE / h,
                                   std::sqrt(MAX_RENDER_PIXELS / (w * h))});
    return {std::max(1, static_cast<int>(w * scale)),
            std::max(1, static_cast<int>(h * scale))};
}

// Whether `rotation` is an exact right angle (0, 90, 180 or 270 mod 360).
static bool
isRightAngle(float rotation) noexcept
{
    const float r = std::fmod(std::fmod(rotation, 360.0f) + 360.0f, 360.0f);
    return r == 0.0f || r == 90.0f || r == 180.0f || r == 270.0f;
}

static QImage
flipImage(QImage image, bool flipH, bool flipV) noexcept
{
    if (!flipH && !flipV)
        return image;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    Qt::Orientations o;
    o.setFlag(Qt::Horizontal, flipH);
    o.setFlag(Qt::Vertical, flipV);
    return image.flipped(o);
#else
    return image.mirrored(flipH, flipV);
#endif
}

// `image` as the view shows it: turned, mirrored and inverted.
static QImage
orientImage(QImage image, float rotation, bool flipH, bool flipV, bool invert,
            float dpr) noexcept
{
    const float normRot
        = std::fmod(std::fmod(rotation, 360.0f) + 360.0f, 360.0f);
    if (normRot == 0.0f)
    {
        if (flipH || flipV)
            image = flipImage(std::move(image), flipH, flipV);
    }
    else
    {
        QTransform transform;
        transform.rotate(rotation);
        if (flipH)
            transform.scale(-1.0, 1.0);
        if (flipV)
            transform.scale(1.0, -1.0);
        const Qt::TransformationMode mode = isRightAngle(rotation)
                                                ? Qt::FastTransformation
                                                : Qt::SmoothTransformation;
        image = image.transformed(transform, mode);
    }
    if (invert)
        image.invertPixels();
    image.setDevicePixelRatio(dpr);
    return image;
}

Model::SvgRenderJob
Model::createSvgRenderJob() const noexcept
{
    SvgRenderJob job;
    if (!m_svg)
        return job;

    // (Limited first, so that a deep zoom cannot overflow an int)
    const auto pixels = [this](int length)
    {
        return static_cast<int>(
            std::clamp(static_cast<double>(length) * m_zoom * m_dpr, 1.0, 1e9));
    };
    const QSize wanted(pixels(m_svg->size().width()),
                       pixels(m_svg->size().height()));
    job.source   = m_svg;
    job.size     = cappedImageSize(wanted);
    job.capped   = job.size != wanted;
    job.rotation = m_rotation;
    job.dpr      = m_dpr;
    job.flip_h   = m_flip_h;
    job.flip_v   = m_flip_v;
    job.invert   = m_invert_color;
    return job;
}

QImage
Model::renderSvg(const SvgRenderJob &job) noexcept
{
    if (!job.source)
        return {};
    QImage image = job.source->render(job.size);
    if (image.isNull())
        return {};
    return orientImage(std::move(image), job.rotation, job.flip_h, job.flip_v,
                       job.invert, job.dpr);
}

QImage
Model::svgPreview() const noexcept
{
    if (!m_svg || m_image_cache.isNull())
        return {};
    return orientImage(m_image_cache, m_rotation, m_flip_h, m_flip_v,
                       m_invert_color, m_dpr);
}

QImage
Model::requestImageRender(bool highQuality) noexcept
{
    if (!m_is_image)
        return {};

    // 1. Handle Animated Images
    if (m_is_animated)
    {
        if (!m_movie)
            return {};
        QImage frame = m_movie->currentImage();
        if (frame.isNull())
            return {};
        return orientImage(std::move(frame), m_rotation, m_flip_h, m_flip_v,
                           m_invert_color, m_dpr);
    }

    if (m_image_cache.isNull())
        return {};

    if (m_svg)
        return renderSvg(createSvgRenderJob());

    // 2. Determine base dimensions after rotation
    // Use QTransform to see how dimensions swap at 90/270 degrees
    QTransform rotationTransform;
    rotationTransform.rotate(m_rotation);

    // Calculate the size the image would be if it were scaled at 100% zoom
    // but rotated
    QRectF rotatedRect
        = rotationTransform.mapRect(QRectF(m_image_cache.rect()));
    const double rotatedWidth  = rotatedRect.width();
    const double rotatedHeight = rotatedRect.height();

    // 3. Calculate target dimensions with zoom and DPR
    int rw = std::max(1, (int)(rotatedWidth * m_zoom * m_dpr));
    int rh = std::max(1, (int)(rotatedHeight * m_zoom * m_dpr));

    // 4. Limit the size
    const QSize capped = cappedImageSize(QSize(rw, rh));
    rw                 = capped.width();
    rh                 = capped.height();

    // 5. Perform transformation in a single pass
    const double sx = rotatedWidth > 0.0 ? rw / rotatedWidth : 1.0;
    const double sy = rotatedHeight > 0.0 ? rh / rotatedHeight : 1.0;

    if (qFuzzyCompare(sx, 1.0) && qFuzzyCompare(sy, 1.0))
        return orientImage(m_image_cache, m_rotation, m_flip_h, m_flip_v,
                           m_invert_color, m_dpr);

    const Qt::TransformationMode mode
        = highQuality ? Qt::SmoothTransformation : Qt::FastTransformation;

    QImage result;
    // When upscaling at an exact right angle with smooth filtering, Qt's fast
    // orthogonal rotate/flip + specialized bilinear scaler is much faster than
    // combining rotation and scale > 1.0 in QImage::transformed().
    if (highQuality && isRightAngle(m_rotation) && (sx > 1.0 || sy > 1.0))
    {
        result = orientImage(m_image_cache, m_rotation, m_flip_h, m_flip_v,
                             false, m_dpr)
                     .scaled(rw, rh, Qt::IgnoreAspectRatio, mode);
    }
    else
    {
        QTransform finalTransform;
        finalTransform.scale(sx, sy);
        finalTransform.rotate(m_rotation);
        if (m_flip_h)
            finalTransform.scale(-1.0, 1.0);
        if (m_flip_v)
            finalTransform.scale(1.0, -1.0);

        result = m_image_cache.transformed(finalTransform, mode);
        // Floating-point rounding in QImage::transformed can occasionally differ
        // by a pixel; only rescale in that rare case.
        if (result.width() != rw || result.height() != rh)
            result = result.scaled(rw, rh, Qt::IgnoreAspectRatio, mode);
        result.setDevicePixelRatio(m_dpr);
    }

    if (m_invert_color)
        result.invertPixels();

    return result;
}

void
Model::requestPageRender(const RenderJob &job,
                         const std::function<void(PageRenderResult)> &callback,
                         std::shared_ptr<RenderCancel> cancel) noexcept
{
#ifndef NDEBUG
    qDebug() << "Model::requestPageRender(): Requesting render for page"
             << job.pageno;
#endif

    auto watcher = new QFutureWatcher<PageRenderResult>(this);
    connect(watcher, &QFutureWatcher<PageRenderResult>::finished, this,
            [this, watcher, callback, job, cancel]()
    {
        // The future can be invalid here (e.g. the job was cancelled before
        // producing a result), so report it as cancelled instead of reading
        // a result that does not exist.
        if (!watcher->future().isValid())
        {
            watcher->deleteLater();
            if (callback)
            {
                PageRenderResult dropped;
                dropped.cancelled = true;
                callback(std::move(dropped));
            }
            return;
        }

        // takeResult() moves the result out; result() would copy the link
        // and annotation vectors.
        PageRenderResult result = watcher->future().takeResult();
        watcher->deleteLater();

        const bool cancelled
            = m_render_cancelled.load() || (cancel && cancel->cancelled());

        // Always report back (even when cancelled) so the caller can release
        // the slot this render occupied.

        const bool wantUrls = supports_links() && m_detect_url_links;
        if (callback)
        {
            if (!cancelled && wantUrls)
            {
                auto urls = urlLinks(job.pageno, job.zoom / (job.dpr * job.dpi),
                                     job.rotation, job.flip_h, job.flip_v);
                std::move(urls.begin(), urls.end(),
                          std::back_inserter(result.links));
            }
            if (cancelled)
            {
                // Keep what the render cost, for LEKTRA_RENDER_TRACE.
                const double queue_ms  = result.queue_ms;
                const double cache_ms  = result.cache_ms;
                const double render_ms = result.render_ms;
                result                 = {};
                result.cancelled       = true;
                result.queue_ms        = queue_ms;
                result.cache_ms        = cache_ms;
                result.render_ms       = render_ms;
            }
            callback(std::move(result));
        }

        if (cancelled)
            return;

        if (wantUrls)
            findUrlLinks(job.pageno);
    });

    // Always measured: the view uses render_ms to spot slow pages.
    const double requestedAt = rtrace::nowMs();
    auto future              = QtConcurrent::run(
        &m_render_pool, [this, job, cancel, requestedAt]() -> PageRenderResult
    {
        const double startedAt = rtrace::nowMs();

        const auto aborted = [&]
        {
            return m_render_cancelled.load(std::memory_order_acquire)
                   || (cancel && cancel->cancelled());
        };
        if (aborted())
            return {};

        if (m_filetype == FileType::DJVU)
            ensureDjvuPageDecoded(job.pageno);
        else
            ensurePageCached(job.pageno, cancel.get());
        const double cachedAt = rtrace::nowMs();
        if (aborted())
            return {};
        PageRenderResult result = renderPageWithExtrasAsync(job, cancel);
        {
            const double doneAt = rtrace::nowMs();
            result.queue_ms     = startedAt - requestedAt;
            result.cache_ms     = cachedAt - startedAt;
            result.render_ms    = doneAt - cachedAt;
        }
        if (rtrace::enabled())
        {
            rtrace::log("worker",
                        "page=%d queue_ms=%.2f cache_ms=%.2f render_ms=%.2f "
                        "w=%d h=%d partial=%d zoom=%.3f",
                        job.pageno, result.queue_ms, result.cache_ms,
                        result.render_ms, result.image.width(),
                        result.image.height(), result.partial ? 1 : 0,
                        static_cast<double>(job.zoom));
        }
        return result;
    });

    watcher->setFuture(future); // no synchronizer, just the watcher
}

// A decoded image larger than this is not worth its place in MuPDF's store
size_t
Model::maxSharedImageBytes() const noexcept
{
    constexpr size_t MAX_BYTES = size_t{64} << 20;
    // (0 is no limit)
    const int store = m_config.behavior.mupdf_store_size;
    return store > 0 ? std::min(MAX_BYTES, (static_cast<size_t>(store) << 20) / 4)
                     : MAX_BYTES;
}

namespace
{
enum class BandStatus
{
    Ok,
    Cancelled,
    Error,
};

struct BandRenderParams
{
    fz_display_list *dlist   = nullptr;
    fz_matrix transform      = fz_identity;
    fz_colorspace *colorspace = nullptr;
    fz_irect full_bbox       = fz_empty_irect;
    fz_irect band_bbox       = fz_empty_irect;
    unsigned char *band_ptr  = nullptr;
    int stride               = 0;
    fz_cookie *cookie        = nullptr;
    bool text_weight         = false;
    float text_strength      = 0.0f;
    bool track_images        = false;
    bool tint_active         = false;
    int fg                   = 0;
    int bg                   = 0;
    bool invert_color        = false;
    bool high_contrast_active = false;
    const unsigned char *hc_lut = nullptr;
    const std::shared_ptr<RenderCancel> *cancel = nullptr;
};

BandStatus
renderBandToPixmap(fz_context *ctx, const BandRenderParams &p) noexcept
{
    fz_pixmap *pix         = nullptr;
    fz_device *dev         = nullptr;
    fz_device *tracker     = nullptr;
    fz_pixmap *savedImages = nullptr;
    BandStatus status      = BandStatus::Ok;

    fz_var(pix);
    fz_var(dev);
    fz_var(tracker);
    fz_var(savedImages);
    fz_var(status);

    fz_try(ctx)
    {
        const int bw = p.band_bbox.x1 - p.band_bbox.x0;
        const int bh = p.band_bbox.y1 - p.band_bbox.y0;
        pix = fz_new_pixmap_with_data(ctx, p.colorspace, bw, bh, nullptr, 0,
                                      p.stride, p.band_ptr);
        pix->x = p.band_bbox.x0;
        pix->y = p.band_bbox.y0;
        fz_clear_pixmap_with_value(ctx, pix, 255);

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        if (p.text_weight)
            text_weight::install(dev, p.text_strength);

        // Pad the display-list scissor slightly so glyphs or strokes
        // straddling a band boundary (e.g. text_weight strokes) are not
        // culled before reaching the draw device, which still clips strictly
        // to `pix`.
        const int pad
            = p.text_weight ? static_cast<int>(std::ceil(p.text_strength)) + 2
                            : 2;
        const fz_irect scissor_irect = {
            p.band_bbox.x0,
            std::max(p.full_bbox.y0, p.band_bbox.y0 - pad),
            p.band_bbox.x1,
            std::min(p.full_bbox.y1, p.band_bbox.y1 + pad),
        };

        if (p.track_images)
        {
            tracker = new_image_tracker_device(ctx, dev, p.transform);
            fz_run_display_list(ctx, p.dlist, tracker, p.transform,
                                fz_rect_from_irect(scissor_irect), p.cookie);
        }
        else
        {
            fz_run_display_list(ctx, p.dlist, dev, p.transform,
                                fz_rect_from_irect(scissor_irect), p.cookie);
        }

        // An aborted replay returns normally with a half-drawn pixmap; do not
        // post-process or hand that on.
        if (p.cancel && *p.cancel && (*p.cancel)->cancelled())
        {
            fz_try(ctx) fz_close_device(ctx, tracker);
            fz_catch(ctx) fz_ignore_error(ctx);
            fz_try(ctx) fz_close_device(ctx, dev);
            fz_catch(ctx) fz_ignore_error(ctx);
            fz_throw(ctx, FZ_ERROR_ABORT, "render cancelled");
        }

        if (tracker)
            savedImages = save_image_regions(
                ctx, pix, reinterpret_cast<fz_image_tracker_device *>(tracker));

        if (p.tint_active || p.invert_color || p.high_contrast_active)
        {
            unsigned char post[3][256];
            if (pixmap_post::buildLuts(
                    ctx, pix, p.tint_active, p.fg, p.bg, p.invert_color,
                    p.high_contrast_active ? p.hc_lut : nullptr, post))
            {
                pixmap_post::apply(pix, post);
            }
            else
            {
                if (p.tint_active)
                    fz_tint_pixmap(ctx, pix, p.fg, p.bg);
                if (p.invert_color)
                    fz_invert_pixmap(ctx, pix);
                if (p.high_contrast_active)
                {
                    const size_t nbytes
                        = static_cast<size_t>(fz_pixmap_stride(ctx, pix))
                          * static_cast<size_t>(fz_pixmap_height(ctx, pix));
                    applyHighContrastSamples(fz_pixmap_samples(ctx, pix),
                                             nbytes, p.hc_lut);
                }
            }
        }

        if (savedImages)
            restore_image_regions(
                ctx, pix, savedImages,
                reinterpret_cast<fz_image_tracker_device *>(tracker));
    }
    fz_always(ctx)
    {
        fz_close_device(ctx, tracker);
        fz_drop_device(ctx, tracker);

        fz_close_device(ctx, dev);
        fz_drop_device(ctx, dev);

        fz_drop_pixmap(ctx, savedImages);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx)
    {
        if (fz_caught(ctx) == FZ_ERROR_ABORT)
        {
            status = BandStatus::Cancelled;
        }
        else
        {
            qWarning() << "MuPDF error in band render:"
                       << fz_caught_message(ctx);
            status = BandStatus::Error;
        }
        fz_ignore_error(ctx);
    }

    return status;
}
} // namespace

Model::PageRenderResult
Model::renderPageWithExtrasAsync(
    const RenderJob &job, const std::shared_ptr<RenderCancel> &cancel) noexcept
{
    PageRenderResult result;

    // A render the view gave up on (the user scrolled past
    // this page) is abandoned before any real work happens.
    const auto aborted = [&]
    {
        return m_render_cancelled.load(std::memory_order_acquire)
               || (cancel && cancel->cancelled());
    };
    if (aborted())
    {
        result.cancelled = true;
        return result;
    }

    if (m_filetype == FileType::DJVU)
    {
        // No links or annotations: those stay empty
        result = renderDjvuPage(job, cancel);
        if (result.image.isNull() && !result.cancelled)
            qWarning() << "DjVu page could not be drawn:" << job.pageno;
        return result;
    }

    fz_context *ctx = cloneContext();
    if (!ctx)
        return result;

    // The context is this render's own copy, so this does not touch others.
    if (job.aa_bits >= 0)
        fz_set_aa_level(ctx, std::clamp(job.aa_bits, 0, 8));

    fz_display_list *dlist = nullptr;
    fz_rect bounds;
    // Shared with the cache entry: only the pointers are copied under the lock.
    std::shared_ptr<const std::vector<CachedLink>> links;
    std::shared_ptr<const std::vector<CachedAnnotation>> annotations;

    // Never `return` (or throw) from inside fz_try: a return skips the cleanup
    // below and leaves MuPDF's exception stack unbalanced, and a throw would
    // longjmp over the lock_guard. Note what is missing and leave the block
    // normally instead.
    // MuPDF polls this while drawing; RenderCancel::cancel() sets its abort
    // flag
    fz_cookie *cookie = cancel ? &cancel->cookie : nullptr;

    bool pageMissing = false;
    fz_var(annotations);
    fz_var(bounds);
    fz_var(dlist);
    fz_var(links);
    fz_var(pageMissing);
    fz_try(ctx)
    {
        std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);

        const PageCacheEntry *entry = m_page_lru_cache.find(job.pageno);
        if (!entry)
        {
            qWarning() << "Model::PageRenderResult() Page not cached:"
                       << job.pageno;
            pageMissing = true;
        }
        else if (!entry->display_list)
        {
            qWarning() << "Model::PageRenderResult() Missing display list for:"
                       << job.pageno;
            pageMissing = true;
        }
        else
        {
            // Increment reference count so the display list stays valid
            dlist  = fz_keep_display_list(ctx, entry->display_list);
            bounds = entry->bounds;

            links       = entry->links;
            annotations = entry->annotations;
        }
    }
    fz_catch(ctx)
    {
        qWarning() << "Failed to retrieve page cache for rendering:"
                   << job.pageno << ":" << fz_caught_message(ctx);
        fz_ignore_error(ctx);
        pageMissing = true;
    }

    if (pageMissing)
    {
        fz_drop_display_list(ctx, dlist);
        fz_drop_context(ctx);
        return result;
    }

    fz_matrix transform  = fz_identity;
    fz_irect fullBox     = fz_empty_irect;
    fz_irect bbox        = fz_empty_irect;
    int fullW            = 0;
    int fullH            = 0;
    bool partial         = false;
    int pw               = 0;
    int ph               = 0;
    int pn               = 0;
    size_t pstride       = 0;
    // The pixels are drawn straight into memory that the QImage then owns, so
    // there is no copy of the whole page afterwards. Freed here only if it
    // was never handed to a QImage.
    unsigned char *pixels = nullptr;
    bool setupFailed      = false;

    fz_var(transform);
    fz_var(fullBox);
    fz_var(bbox);
    fz_var(fullW);
    fz_var(fullH);
    fz_var(partial);
    fz_var(pw);
    fz_var(ph);
    fz_var(pn);
    fz_var(pstride);
    fz_var(pixels);
    fz_var(setupFailed);
    fz_try(ctx)
    {
        transform              = buildRenderTransform(bounds, job.zoom,
                                                      job.rotation, job.flip_h,
                                                      job.flip_v);
        fz_rect transformed    = fz_transform_rect(bounds, transform);
        fullBox                = fz_round_rect(transformed);
        bbox                   = fullBox;

        fullW                  = fullBox.x1 - fullBox.x0;
        fullH                  = fullBox.y1 - fullBox.y0;
        const QRect region     = job.regionToRender(fullW, fullH);
        partial                = !region.isEmpty();
        if (partial)
        {
            bbox.x0 = fullBox.x0 + region.x();
            bbox.y0 = fullBox.y0 + region.y();
            bbox.x1 = bbox.x0 + region.width();
            bbox.y1 = bbox.y0 + region.height();
        }

        pw = bbox.x1 - bbox.x0;
        ph = bbox.y1 - bbox.y0;
        pn = fz_colorspace_n(ctx, job.colorspace);
        // Scanlines padded to 4 bytes, as Qt allocates them itself.
        pstride = (static_cast<size_t>(pw) * pn + 3) & ~size_t{3};
        if (pw <= 0 || ph <= 0 || pn <= 0)
            fz_throw(ctx, FZ_ERROR_GENERIC, "Empty render area");
        pixels = new (std::nothrow) unsigned char[pstride * ph];
        if (!pixels)
            fz_throw(ctx, FZ_ERROR_GENERIC, "Out of memory for the page");

        preload_shared_images(ctx, dlist, transform, fz_rect_from_irect(bbox),
                              cookie, maxSharedImageBytes());
    }
    fz_catch(ctx)
    {
        setupFailed = true;
        if (fz_caught(ctx) == FZ_ERROR_ABORT)
            result.cancelled = true;
        else
            qWarning() << "MuPDF error in thread:" << fz_caught_message(ctx);
        fz_ignore_error(ctx);
    }

    if (setupFailed)
    {
        delete[] pixels;
        fz_drop_display_list(ctx, dlist);
        fz_drop_context(ctx);
        return result;
    }

    const int fg           = (m_fg_color >> 8) & 0xFFFFFF;
    const int bg           = (m_bg_color >> 8) & 0xFFFFFF;
    const bool tint_active = needsTint(fg, bg);
    const bool high_contrast_active
        = m_config.behavior.high_contrast.enabled;
    unsigned char hc[256];
    if (high_contrast_active)
        pixmap_post::buildHighContrastLUT(
            hc, m_config.behavior.high_contrast.black_point,
            m_config.behavior.high_contrast.white_point);

    const auto &tw         = m_config.behavior.text_weight;
    const bool textWeight  = tw.enabled && tw.strength > 0.0f
                             && (!tw.only_inverted || job.invert_color);
    const bool trackImages = m_config.behavior.dont_invert_images
                             && supports_image_blocks()
                             && (job.invert_color || high_contrast_active);

    BandRenderParams baseParams;
    baseParams.dlist                = dlist;
    baseParams.transform            = transform;
    baseParams.colorspace           = job.colorspace;
    baseParams.full_bbox            = bbox;
    baseParams.stride               = static_cast<int>(pstride);
    baseParams.cookie               = cookie;
    baseParams.text_weight          = textWeight;
    baseParams.text_strength        = tw.strength;
    baseParams.track_images         = trackImages;
    baseParams.tint_active          = tint_active;
    baseParams.fg                   = fg;
    baseParams.bg                   = bg;
    baseParams.invert_color         = job.invert_color;
    baseParams.high_contrast_active = high_contrast_active;
    baseParams.hc_lut               = hc;
    baseParams.cancel               = &cancel;

    // Split large pages into horizontal bands rendered in parallel on
    // `m_band_pool` while the current thread renders band 0.
    static constexpr int kMinBandHeight    = 256;
    static constexpr size_t kMinBandPixels = 512ULL * 512ULL;
    const int envBands = qEnvironmentVariableIntValue("LEKTRA_RENDER_BANDS");
    int bandCount      = 1;
    if (envBands == 1)
    {
        bandCount = 1;
    }
    else if (envBands > 1)
    {
        bandCount = std::clamp(envBands, 1, std::max(1, ph));
    }
    else if (ph >= kMinBandHeight * 2
             && static_cast<size_t>(pw) * static_cast<size_t>(ph)
                    >= kMinBandPixels)
    {
        const int maxThreads = std::max(1, m_band_pool.maxThreadCount());
        bandCount            = std::clamp(ph / kMinBandHeight, 1, maxThreads);
    }

    auto makeBandParams = [&](int bandIdx)
    {
        const int y0 = bbox.y0 + (ph * bandIdx) / bandCount;
        const int y1 = bbox.y0 + (ph * (bandIdx + 1)) / bandCount;
        BandRenderParams p = baseParams;
        p.band_bbox        = {bbox.x0, y0, bbox.x1, y1};
        p.band_ptr = pixels + static_cast<size_t>(y0 - bbox.y0) * pstride;
        return p;
    };

    std::vector<QFuture<BandStatus>> bandFutures;
    if (bandCount > 1)
    {
        bandFutures.reserve(static_cast<size_t>(bandCount - 1));
        for (int i = 1; i < bandCount; ++i)
        {
            const BandRenderParams bp = makeBandParams(i);
            const int aaBits          = job.aa_bits;
            bandFutures.push_back(
                QtConcurrent::task([this, bp, aaBits]() -> BandStatus
                {
                    if (m_render_cancelled.load(std::memory_order_acquire)
                        || (bp.cancel && *bp.cancel
                            && (*bp.cancel)->cancelled()))
                        return BandStatus::Cancelled;

                    fz_context *wctx = cloneContext();
                    if (!wctx)
                        return BandStatus::Error;
                    if (aaBits >= 0)
                        fz_set_aa_level(wctx, std::clamp(aaBits, 0, 8));
                    const BandStatus st = renderBandToPixmap(wctx, bp);
                    fz_drop_context(wctx);
                    return st;
                })
                    .onThreadPool(m_band_pool)
                    .spawn());
        }
    }

    BandStatus overallStatus = renderBandToPixmap(ctx, makeBandParams(0));
    for (QFuture<BandStatus> &f : bandFutures)
    {
        const BandStatus st = f.result();
        if (st == BandStatus::Cancelled
            && overallStatus != BandStatus::Error)
            overallStatus = BandStatus::Cancelled;
        else if (st == BandStatus::Error)
            overallStatus = BandStatus::Error;
    }

    if (overallStatus != BandStatus::Ok)
    {
        delete[] pixels;
        fz_drop_display_list(ctx, dlist);
        fz_drop_context(ctx);
        if (overallStatus == BandStatus::Cancelled)
            result.cancelled = true;
        return result;
    }

    {
        QImage::Format fmt = QImage::Format_Invalid;
        switch (pn)
        {
            case 1:
                fmt = QImage::Format_Grayscale8;
                break;
            case 3:
                fmt = QImage::Format_RGB888;
                break;
            case 4:
                fmt = QImage::Format_RGBA8888;
                break;
            default:
                qWarning() << "Unsupported pixmap component count:" << pn;
                delete[] pixels;
                fz_drop_display_list(ctx, dlist);
                fz_drop_context(ctx);
                return result;
        }

        // Hand the buffer to the QImage; it frees it when the last copy goes.
        // (`pixels` is the backing buffer for all bands.)
        QImage image(pixels, pw, ph, static_cast<int>(pstride), fmt, [](void *p)
        { delete[] static_cast<unsigned char *>(p); }, pixels);
        pixels = nullptr;

        image.setDotsPerMeterX(static_cast<int>((job.dpi * 1000) / 25.4));
        image.setDotsPerMeterY(static_cast<int>((job.dpi * 1000) / 25.4));
        image.setDevicePixelRatio(job.dpr);
        result.image = image;
        if (partial)
        {
            result.partial   = true;
            result.full_size = QSize(fullW, fullH);
            result.region    = QRect(bbox.x0 - fullBox.x0, bbox.y0 - fullBox.y0,
                                     pw, ph);
        }

        // --- Extract links ---
        const float scale = m_inv_dpr;
        // (Both branches are lvalues of one type, so nothing is copied.)
        static const std::vector<CachedLink> noLinks;
        const std::vector<CachedLink> &linkList = links ? *links : noLinks;
        result.links.reserve(linkList.size());
        for (const auto &link : linkList)
        {
            if (link.uri.isEmpty())
                continue;
            fz_rect r = fz_transform_rect(link.rect, transform);
            QRectF qtRect(r.x0 * scale, r.y0 * scale, (r.x1 - r.x0) * scale,
                          (r.y1 - r.y0) * scale);

            RenderLink renderLink;
            renderLink.rect       = qtRect;
            renderLink.uri        = link.uri;
            renderLink.type       = link.type;
            renderLink.boundary   = m_link_show_boundary;
            renderLink.source_loc = BrowseLinkItem::PageLocation{
                link.source_loc.x, link.source_loc.y, 0.0f};

            if (link.type == BrowseLinkItem::LinkType::Page)
            {
                renderLink.target_page = link.target_page;
            }

            if (link.type == BrowseLinkItem::LinkType::Location)
            {
                renderLink.target_page = link.target_page;
                renderLink.target_loc  = BrowseLinkItem::PageLocation{
                    link.target_loc.x, link.target_loc.y, link.zoom};
            }

            result.links.push_back(std::move(renderLink));
        }

        static const std::vector<CachedAnnotation> noAnnotations;
        const std::vector<CachedAnnotation> &annotationList
            = annotations ? *annotations : noAnnotations;
        result.annotations.reserve(annotationList.size());
        for (const auto &annot : annotationList)
        {
            RenderAnnotation renderAnnot;

            fz_rect r = fz_transform_rect(annot.rect, transform);
            QRectF qtRect(r.x0 * scale, r.y0 * scale, (r.x1 - r.x0) * scale,
                          (r.y1 - r.y0) * scale);
            if (annot.framed)
            {
                const fz_point c  = fz_transform_point(annot.center, transform);
                const fz_point ux = fz_transform_vector(annot.ux, transform);
                const fz_point uy = fz_transform_vector(annot.uy, transform);
                const qreal w     = std::hypot(ux.x, ux.y) * scale;
                const qreal h     = std::hypot(uy.x, uy.y) * scale;
                qtRect = QRectF(c.x * scale - w / 2, c.y * scale - h / 2, w, h);
                renderAnnot.angle = std::atan2(ux.y, ux.x) * 180.0 / M_PI;
            }
            renderAnnot.rect  = qtRect;
            renderAnnot.type  = annot.type;
            renderAnnot.index = annot.index;
            renderAnnot.color = annot.color;
            renderAnnot.text  = annot.text;
            for (const fz_rect &qr : annot.quad_rects)
            {
                fz_rect tr = fz_transform_rect(qr, transform);
                renderAnnot.rects.emplace_back(tr.x0 * scale, tr.y0 * scale,
                                               (tr.x1 - tr.x0) * scale,
                                               (tr.y1 - tr.y0) * scale);
            }
            result.annotations.push_back(std::move(renderAnnot));
        }
    }

    fz_drop_display_list(ctx, dlist);
    fz_drop_context(ctx);

    return result;
}

QImage
Model::renderRegionAtDPI(int pageno, QRectF logicalRect,
                         float targetDPI) noexcept
{
    // logicalRect is in item-local logical pixels (physicalPixels / DPR).
    // buildPageTransforms uses logicalScale(), which maps PDF pts ↔ logical
    // pixels, so dev_to_page correctly inverts logicalRect back to PDF
    // point-space.
    const auto [page_to_dev, dev_to_page] = buildPageTransforms(pageno);

    const fz_point tl = fz_transform_point(
        {float(logicalRect.left()), float(logicalRect.top())}, dev_to_page);
    const fz_point br = fz_transform_point(
        {float(logicalRect.right()), float(logicalRect.bottom())}, dev_to_page);
    const fz_rect page_rect_pts = {std::min(tl.x, br.x), std::min(tl.y, br.y),
                                   std::max(tl.x, br.x), std::max(tl.y, br.y)};

    return renderPtsRegion(pageno,
                           QRectF(page_rect_pts.x0, page_rect_pts.y0,
                                  page_rect_pts.x1 - page_rect_pts.x0,
                                  page_rect_pts.y1 - page_rect_pts.y0),
                           targetDPI);
}

QImage
Model::renderPtsRegion(int pageno, QRectF ptsRect, float targetDPI,
                       const std::shared_ptr<RenderCancel> &cancel) noexcept
{
    fz_cookie *const cookie = cancel ? &cancel->cookie : nullptr;

    // For images there is no display list to re-render from — return a null
    // image so the caller can fall back to upscaling.
    if (m_is_image)
        return {};
    if (m_filetype == FileType::DJVU)
        return renderDjvuPtsRegion(pageno, ptsRect, targetDPI, cancel);

    // The page may never have been shown (e.g. the target of a link).
    ensurePageCached(pageno, cancel.get());
    if (cancel && cancel->cancelled())
        return {};

    auto [w, h] = getPageDimensions(pageno);
    if (w <= 0 || h <= 0)
        return {};

    const fz_rect full_bounds = {0, 0, w, h};
    const fz_rect page_rect_pts
        = ptsRect.isEmpty()
              ? full_bounds
              : fz_rect{float(ptsRect.left()), float(ptsRect.top()),
                        float(ptsRect.right()), float(ptsRect.bottom())};

    // Build a new render transform at targetDPI, preserving rotation and flip.
    // targetDPI is passed directly as the "zoom" argument; fz_transform_page
    // divides by 72 internally, yielding targetDPI/72 pixels-per-point.
    const fz_matrix target_ctm = buildRenderTransform(
        full_bounds, targetDPI, m_rotation, m_flip_h, m_flip_v);

    // Determine the pixel bbox for only the selected region.
    const fz_rect target_rect  = fz_transform_rect(page_rect_pts, target_ctm);
    const fz_irect target_bbox = fz_round_rect(target_rect);

    if (target_bbox.x0 >= target_bbox.x1 || target_bbox.y0 >= target_bbox.y1)
        return {};

    fz_context *ctx = cloneContext();
    if (!ctx)
        return {};

    fz_display_list *dlist = nullptr;

    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        const PageCacheEntry *entry = m_page_lru_cache.get(pageno);
        if (!entry || !entry->display_list)
        {
            fz_drop_context(ctx);
            return {};
        }
        dlist = fz_keep_display_list(ctx, entry->display_list);
    }

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    QImage result;

    fz_var(dev);
    fz_var(pix);
    fz_var(result);
    fz_try(ctx)
    {
        pix = fz_new_pixmap_with_bbox(ctx, m_colorspace, target_bbox, nullptr,
                                      0);
        fz_clear_pixmap_with_value(ctx, pix, 255);

        preload_shared_images(ctx, dlist, target_ctm,
                              fz_rect_from_irect(target_bbox), cookie,
                              maxSharedImageBytes());
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_display_list(ctx, dlist, dev, target_ctm,
                            fz_rect_from_irect(target_bbox), cookie);
        fz_close_device(ctx, dev);
        fz_drop_device(ctx, dev);
        dev = nullptr;

        const int fg = (m_fg_color >> 8) & 0xFFFFFF;
        const int bg = (m_bg_color >> 8) & 0xFFFFFF;
        if (needsTint(fg, bg))
            fz_tint_pixmap(ctx, pix, fg, bg);

        if (m_invert_color)
            fz_invert_pixmap(ctx, pix);

        const int width  = fz_pixmap_width(ctx, pix);
        const int height = fz_pixmap_height(ctx, pix);
        const int n      = fz_pixmap_components(ctx, pix);
        const int stride = fz_pixmap_stride(ctx, pix);

        QImage::Format fmt;
        switch (n)
        {
            case 1:
                fmt = QImage::Format_Grayscale8;
                break;
            case 3:
                fmt = QImage::Format_RGB888;
                break;
            case 4:
                fmt = QImage::Format_RGBA8888;
                break;
            default:
                fz_throw(ctx, FZ_ERROR_GENERIC, "Unsupported component count");
        }

        result = QImage(fz_pixmap_samples(ctx, pix), width, height, stride, fmt)
                     .copy();
        result.setDotsPerMeterX(
            static_cast<int>((targetDPI * 1000.0f) / 25.4f));
        result.setDotsPerMeterY(
            static_cast<int>((targetDPI * 1000.0f) / 25.4f));
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
        fz_drop_display_list(ctx, dlist);
    }
    fz_catch(ctx)
    {
        qWarning() << "renderPtsRegion failed:" << fz_caught_message(ctx);
        fz_ignore_error(ctx);
        result = {};
    }

    fz_drop_context(ctx);

    // Stopped while drawing: the picture is incomplete
    if (cancel && cancel->cancelled())
        return {};
    return result;
}

QFuture<QImage>
Model::renderPtsRegionAsync(int pageno, QRectF ptsRect, float targetDPI,
                            std::shared_ptr<RenderCancel> cancel) noexcept
{
    return QtConcurrent::task([this, pageno, ptsRect, targetDPI,
                               cancel]() -> QImage
    {
        // Runs in m_render_pool, so closing the document waits for it.
        if (m_render_cancelled.load(std::memory_order_acquire)
            || (cancel && cancel->cancelled()))
            return {};
        return renderPtsRegion(pageno, ptsRect, targetDPI, cancel);
    })
        .onThreadPool(m_render_pool)
        .withPriority(-1) // page renders have 0
        .spawn();
}

// How far below a link destination its target may start, in points. LaTeX
// (hyperref) puts the anchor about a line above what it names.
static constexpr float kTargetBelow = 36.0f;

// The line of `page` a destination at (x, y) points at: the first one whose
// middle is not above y (the line before the anchor often reaches just below
// it), starts within kTargetBelow of it and, when x is known, lies in the
// same column.
static const fz_stext_line *
targetLine(fz_stext_page *page, float x, float y) noexcept
{
    const fz_stext_line *best = nullptr;
    for (fz_stext_block *b = page->first_block; b; b = b->next)
    {
        if (b->type != FZ_STEXT_BLOCK_TEXT)
            continue;
        for (fz_stext_line *l = b->u.t.first_line; l; l = l->next)
        {
            const fz_rect r = l->bbox;
            if ((r.y0 + r.y1) / 2 < y - 1.0f || r.y0 > y + kTargetBelow)
                continue;
            if (!std::isnan(x) && (r.x1 <= x || r.x0 > x + 150.0f))
                continue;
            if (!best || r.y0 < best->bbox.y0
                || (r.y0 == best->bbox.y0 && r.x0 < best->bbox.x0))
                best = l;
        }
    }
    return best;
}

static QRectF
toQRect(const fz_rect &r) noexcept
{
    if (fz_is_empty_rect(r))
        return {};
    return QRectF(QPointF(r.x0, r.y0), QPointF(r.x1, r.y1));
}

// The column `line` sits in: every text line within `reach` points above or
// below it that overlaps it horizontally. In a two-column layout that is the
// target's column; on a single-column page, the whole text width.
static fz_rect
columnAround(fz_stext_page *page, const fz_stext_line *line,
             float reach) noexcept
{
    const fz_rect t = line->bbox;
    fz_rect col     = t;
    for (fz_stext_block *b = page->first_block; b; b = b->next)
    {
        if (b->type != FZ_STEXT_BLOCK_TEXT)
            continue;
        for (fz_stext_line *l = b->u.t.first_line; l; l = l->next)
        {
            const fz_rect r = l->bbox;
            if (r.y1 < t.y0 - reach || r.y0 > t.y1 + reach)
                continue;
            if (r.x1 <= t.x0 || r.x0 >= t.x1)
                continue;
            col = fz_union_rect(col, r);
        }
    }
    return col;
}

// Whether `line` starts like a list label: "[12]", "12." or "(12)".
static bool
startsWithLabel(const fz_stext_line *line) noexcept
{
    const fz_stext_char *c = line ? line->first_char : nullptr;
    while (c && c->c == ' ')
        c = c->next;
    if (!c)
        return false;
    if (c->c == '[' || c->c == '(')
        return c->next && c->next->c >= '0' && c->next->c <= '9';
    return c->c >= '0' && c->c <= '9';
}

// The target entry or paragraph, starting at `first`: the rows of text below
// it in `column`, up to the first sign of a new one (extra space before a
// row, a new "[n]" label, or the indentation going back to the first row's).
// Pieces of text on the same row (a font change can split a line) are joined.
static fz_rect
entryFrom(fz_stext_page *page, const fz_stext_line *first,
          const fz_rect &column) noexcept
{
    struct Row
    {
        fz_rect box;
        const fz_stext_line *leftmost;
    };

    std::vector<const fz_stext_line *> lines;
    for (fz_stext_block *b = page->first_block; b; b = b->next)
    {
        if (b->type != FZ_STEXT_BLOCK_TEXT)
            continue;
        for (fz_stext_line *l = b->u.t.first_line; l; l = l->next)
        {
            const fz_rect r = l->bbox;
            if (r.y1 <= first->bbox.y0 || r.x0 < column.x0 - 1.0f
                || r.x1 > column.x1 + 1.0f)
                continue;
            lines.push_back(l);
        }
    }
    std::sort(lines.begin(), lines.end(),
              [](const fz_stext_line *a, const fz_stext_line *b)
    { return a->bbox.y0 < b->bbox.y0; });

    std::vector<Row> rows;
    for (const fz_stext_line *l : lines)
    {
        const float mid = (l->bbox.y0 + l->bbox.y1) / 2;
        if (!rows.empty() && mid >= rows.back().box.y0
            && mid <= rows.back().box.y1)
        {
            Row &row = rows.back();
            row.box  = fz_union_rect(row.box, l->bbox);
            if (l->bbox.x0 < row.leftmost->bbox.x0)
                row.leftmost = l;
        }
        else
            rows.push_back({l->bbox, l});
    }

    // The row holding `first`.
    size_t start = 0;
    while (start < rows.size()
           && !((first->bbox.y0 + first->bbox.y1) / 2 >= rows[start].box.y0
                && (first->bbox.y0 + first->bbox.y1) / 2 <= rows[start].box.y1))
        ++start;
    if (start == rows.size())
        return first->bbox;

    const Row &head     = rows[start];
    const float height  = head.box.y1 - head.box.y0;
    const bool labelled = startsWithLabel(head.leftmost);
    fz_rect span        = head.box;
    float prevBottom    = head.box.y1;
    bool indentKnown    = false;
    bool indented       = false; // later rows start away from the first's x

    for (size_t i = start + 1; i < rows.size(); ++i)
    {
        const Row &row = rows[i];
        if (row.box.y0 - prevBottom > 0.5f * height)
            break;
        if (labelled && startsWithLabel(row.leftmost))
            break;
        const bool atHeadX = std::abs(row.box.x0 - head.box.x0) < 1.5f;
        if (!indentKnown)
        {
            indentKnown = true;
            indented    = !atHeadX;
        }
        else if (indented && atHeadX)
            break;
        span       = fz_union_rect(span, row.box);
        prevBottom = row.box.y1;
    }
    return span;
}

Model::LinkTarget
Model::linkTarget(int pageno, QPointF pt) noexcept
{
    if (m_is_image || m_filetype == FileType::DJVU || std::isnan(pt.y()))
        return {};

    ensurePageCached(pageno);

    fz_context *ctx = cloneContext();
    if (!ctx)
        return {};

    fz_display_list *dlist = nullptr;

    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        const PageCacheEntry *entry = m_page_lru_cache.get(pageno);
        if (!entry || !entry->display_list)
        {
            fz_drop_context(ctx);
            return {};
        }
        dlist = fz_keep_display_list(ctx, entry->display_list);
    }

    fz_stext_page *stext = nullptr;
    fz_rect lineRect     = fz_empty_rect;
    fz_rect blockRect    = fz_empty_rect;
    fz_rect columnRect   = fz_empty_rect;

    fz_var(blockRect);
    fz_var(columnRect);
    fz_var(lineRect);
    fz_var(stext);
    fz_try(ctx)
    {
        stext = fz_new_stext_page_from_display_list(ctx, dlist, nullptr);
        if (const fz_stext_line *line = targetLine(
                stext, static_cast<float>(pt.x()), static_cast<float>(pt.y())))
        {
            lineRect   = line->bbox;
            columnRect = columnAround(stext, line, 150.0f);
            blockRect  = entryFrom(stext, line, columnRect);
        }
    }
    fz_always(ctx)
    {
        fz_drop_stext_page(ctx, stext);
        fz_drop_display_list(ctx, dlist);
    }
    fz_catch(ctx)
    {
        fz_ignore_error(ctx);
        lineRect = blockRect = columnRect = fz_empty_rect;
    }

    fz_drop_context(ctx);
    return {toQRect(lineRect), toQRect(blockRect), toQRect(columnRect)};
}

// The largest image renderPageForPrint makes. A bogus dpi or a huge page
// must not ask for an enormous buffer (or overflow an int on the way).
static constexpr int MAX_PRINT_EDGE     = 32768;
static constexpr qint64 MAX_PRINT_BYTES = 512LL * 1024 * 1024;

bool
Model::printSizeAllowed(qint64 width, qint64 height, int components) noexcept
{
    return width > 0 && height > 0 && width <= MAX_PRINT_EDGE
           && height <= MAX_PRINT_EDGE
           && width * height * components <= MAX_PRINT_BYTES;
}

double
Model::printScale(const QSizeF &pagePts, const QSizeF &paperPts) noexcept
{
    if (pagePts.isEmpty() || paperPts.isEmpty())
        return 1.0;
    const auto [pageShort, pageLong]
        = std::minmax({pagePts.width(), pagePts.height()});
    const auto [paperShort, paperLong]
        = std::minmax({paperPts.width(), paperPts.height()});
    return std::min(paperLong / pageLong, paperShort / pageShort);
}

// An image file as it is printed: flattened on white, in RGB or gray, and
// reduced (never enlarged) to what `dpi` needs over `pagePts`.
static QImage
printImage(const QImage &source, const QSizeF &pagePts, float dpi,
           bool grayscale) noexcept
{
    if (source.isNull() || pagePts.isEmpty())
        return {};

    const int wantW = qMax(1, qRound(pagePts.width() * dpi / 72.0));
    const int wantH = qMax(1, qRound(pagePts.height() * dpi / 72.0));

    QImage img = source;
    if (img.width() > wantW || img.height() > wantH)
        img = img.scaled(QSize(wantW, wantH), Qt::IgnoreAspectRatio,
                         Qt::SmoothTransformation);

    if (!Model::printSizeAllowed(img.width(), img.height(), grayscale ? 1 : 3))
        return {};

    QImage out;
    if (img.hasAlphaChannel())
    {
        out = QImage(img.size(), QImage::Format_RGB32);
        out.fill(Qt::white);
        QPainter p(&out);
        p.drawImage(0, 0, img);
        p.end();
        if (grayscale)
            out = out.convertToFormat(QImage::Format_Grayscale8);
    }
    else
        out = img.convertToFormat(grayscale ? QImage::Format_Grayscale8
                                            : QImage::Format_RGB32);

    // Its real resolution over the page, which may be less than `dpi`.
    const double realDpi = out.width() / (pagePts.width() / 72.0);
    out.setDotsPerMeterX(static_cast<int>(realDpi * 1000.0 / 25.4));
    out.setDotsPerMeterY(static_cast<int>(realDpi * 1000.0 / 25.4));
    return out;
}

QImage
Model::renderPageForPrint(int pageno, float dpi, bool grayscale,
                          const std::shared_ptr<RenderCancel> &cancel,
                          const QSizeF &paperPts) noexcept
{
    if (dpi <= 0.0f || pageno < 0 || pageno >= m_page_count)
        return {};

    if (m_filetype == FileType::DJVU)
        return renderDjvuPageForPrint(pageno, dpi, grayscale, cancel,
                                      paperPts);

    if (m_is_image)
    {
        const auto [w, h] = getPageDimensions(pageno);
        QImage source     = (m_is_animated && m_movie) ? m_movie->currentImage()
                                                       : m_image_cache;
        // An SVG is drawn anew, as sharp as the printer wants it
        if (m_svg)
        {
            dpi *= static_cast<float>(printScale(QSizeF(w, h), paperPts));
            const QSize size(qMax(1, qRound(w * dpi / 72.0)),
                             qMax(1, qRound(h * dpi / 72.0)));
            if (printSizeAllowed(size.width(), size.height(), 4))
                if (QImage sharp = m_svg->render(size); !sharp.isNull())
                    source = std::move(sharp);
        }
        return printImage(source, QSizeF(w, h), dpi, grayscale);
    }

    ensurePageCached(pageno);

    const auto [w, h] = getPageDimensions(pageno);
    if (w <= 0 || h <= 0)
        return {};

    // The page as it is, not as the view shows it: no rotation, no flips.
    const fz_rect bounds = {0, 0, w, h};
    const fz_matrix ctm = buildRenderTransform(bounds, dpi, 0.0f, false, false);
    const fz_irect bbox = fz_round_rect(fz_transform_rect(bounds, ctm));
    const int pw        = bbox.x1 - bbox.x0;
    const int ph        = bbox.y1 - bbox.y0;
    const int n         = grayscale ? 1 : 3;
    if (!printSizeAllowed(pw, ph, n))
        return {};

    // The pixels are drawn straight into memory that the QImage then owns.
    // Scanlines padded to 4 bytes, as Qt allocates them itself.
    const size_t stride   = (static_cast<size_t>(pw) * n + 3) & ~size_t{3};
    unsigned char *pixels = new (std::nothrow) unsigned char[stride * ph];
    if (!pixels)
        return {};

    fz_context *ctx = cloneContext();
    if (!ctx)
    {
        delete[] pixels;
        return {};
    }

    fz_display_list *dlist = nullptr;

    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        const PageCacheEntry *entry = m_page_lru_cache.get(pageno);
        if (entry && entry->display_list)
            dlist = fz_keep_display_list(ctx, entry->display_list);
    }

    if (!dlist)
    {
        fz_drop_context(ctx);
        delete[] pixels;
        return {};
    }

    // Nothing with a destructor lives inside fz_try (a MuPDF error jumps
    // straight to fz_catch).
    fz_pixmap *volatile pix = nullptr;
    fz_device *volatile dev = nullptr;
    bool ok                 = false;
    fz_var(ok);
    fz_try(ctx)
    {
        pix = fz_new_pixmap_with_data(
            ctx, grayscale ? fz_device_gray(ctx) : fz_device_rgb(ctx), pw, ph,
            nullptr, 0, static_cast<int>(stride), pixels);
        pix->x = bbox.x0; // the pixmap covers bbox, not (0, 0)
        pix->y = bbox.y0;
        fz_clear_pixmap_with_value(ctx, pix, 255);

        preload_shared_images(ctx, dlist, ctm, fz_rect_from_irect(bbox),
                              cancel ? &cancel->cookie : nullptr,
                              maxSharedImageBytes());
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_display_list(ctx, dlist, dev, ctm, fz_rect_from_irect(bbox),
                            cancel ? &cancel->cookie : nullptr);
        fz_close_device(ctx, dev);

        // An aborted replay returns normally with a half-drawn pixmap.
        if (cancel && cancel->cancelled())
            fz_throw(ctx, FZ_ERROR_ABORT, "print render cancelled");
        ok = true;
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx)
    {
        if (!(cancel && cancel->cancelled()))
            qWarning() << "renderPageForPrint failed:"
                       << fz_caught_message(ctx);
        fz_ignore_error(ctx);
    }

    fz_drop_display_list(ctx, dlist);
    fz_drop_context(ctx);

    if (!ok)
    {
        delete[] pixels;
        return {};
    }

    QImage image(pixels, pw, ph, static_cast<int>(stride),
                 grayscale ? QImage::Format_Grayscale8 : QImage::Format_RGB888,
                 [](void *p) { delete[] static_cast<unsigned char *>(p); },
                 pixels);
    image.setDotsPerMeterX(static_cast<int>(dpi * 1000.0f / 25.4f));
    image.setDotsPerMeterY(static_cast<int>(dpi * 1000.0f / 25.4f));
    return image;
}

QFuture<QImage>
Model::renderPageForPrintAsync(int pageno, float dpi, bool grayscale,
                               std::shared_ptr<RenderCancel> cancel,
                               const QSizeF &paperPts) noexcept
{
    return QtConcurrent::run(
        &m_render_pool,
        [this, pageno, dpi, grayscale, cancel, paperPts]() -> QImage
    {
        // Runs in m_render_pool, so closing the document waits for it.
        if (m_render_cancelled.load(std::memory_order_acquire)
            || (cancel && cancel->cancelled()))
            return {};
        return renderPageForPrint(pageno, dpi, grayscale, cancel, paperPts);
    });
}

bool
Model::canPrint() const noexcept
{
    if (!m_doc || !m_ctx)
        return true; // not a MuPDF document: nothing restricts it
    bool allowed = true;
    fz_var(allowed);
    std::lock_guard<std::mutex> lock(m_doc_mutex);
    fz_try(m_ctx)
    {
        allowed = fz_has_permission(m_ctx, m_doc, FZ_PERMISSION_PRINT) != 0;
    }
    fz_catch(m_ctx)
    {
        qWarning() << "canPrint() failed:" << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
    }
    return allowed;
}

Model::ImageHit
Model::imageAt(int pageno, QPointF logicalPt) noexcept
{
    ImageHit result;

    // Raster sources (plain images, DjVu) have no notion of "an embedded
    // image within the page" separate from the page itself.
    if (m_is_image || m_filetype == FileType::DJVU)
        return result;

    const fz_matrix dev_to_page = buildPageTransforms(pageno).second;
    const fz_point pagePt       = fz_transform_point(
        {float(logicalPt.x()), float(logicalPt.y())}, dev_to_page);

    fz_context *ctx = cloneContext();
    if (!ctx)
        return result;

    fz_display_list *dlist = nullptr;

    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        const PageCacheEntry *entry = m_page_lru_cache.get(pageno);
        if (!entry || !entry->display_list)
        {
            fz_drop_context(ctx);
            return result;
        }
        dlist = fz_keep_display_list(ctx, entry->display_list);
    }

    fz_device *tracker = nullptr;
    fz_pixmap *pix     = nullptr;

    fz_var(pix);
    fz_var(tracker);
    fz_try(ctx)
    {
        // Identity ctm: the tracked bboxes come out directly in page-point
        // space, matching pagePt.
        tracker = new_image_tracker_device(ctx, nullptr, fz_identity);
        fz_run_display_list(ctx, dlist, tracker, fz_identity, fz_infinite_rect,
                            nullptr);
        fz_close_device(ctx, tracker);

        auto *td = reinterpret_cast<fz_image_tracker_device *>(tracker);

        // Several images can cover the point (e.g. a full-page scan plus a
        // smaller overlay). Dragging should take the one that is the page
        // content, which is the largest such image, not the topmost overlay.
        const ImageRect *best = nullptr;
        fz_rect bestRect      = fz_empty_rect;
        for (int i = 0; i < td->rect_count; ++i)
        {
            const ImageRect &ir = td->rects[i];
            const fz_rect r     = fz_rect_from_irect(ir.bbox);
            if (pagePt.x < r.x0 || pagePt.x > r.x1 || pagePt.y < r.y0
                || pagePt.y > r.y1)
                continue;
            if (!best
                || (r.x1 - r.x0) * (r.y1 - r.y0)
                       >= (bestRect.x1 - bestRect.x0)
                              * (bestRect.y1 - bestRect.y0))
            {
                best     = &ir;
                bestRect = r;
            }
        }
        if (best)
        {
            const ImageRect &ir = *best;
            const fz_rect r     = bestRect;

            // Render the page's own appearance inside this image's rect, at the
            // image's native pixel size. Decoding the image alone is wrong for
            // stencil/mask images (e.g. text on a scanned page): it yields only
            // the mask shape, not the colours the page paints with it.
            const int pw      = ir.image->w;
            const int ph      = ir.image->h;
            const float wpt   = r.x1 - r.x0;
            const float hpt   = r.y1 - r.y0;
            const fz_matrix m = fz_concat(fz_translate(-r.x0, -r.y0),
                                          fz_scale(pw / wpt, ph / hpt));
            pix               = fz_new_pixmap_with_bbox(
                ctx, m_colorspace, fz_make_irect(0, 0, pw, ph), nullptr, 0);
            fz_clear_pixmap_with_value(ctx, pix, 255);
            fz_device *rdev = fz_new_draw_device(ctx, fz_identity, pix);
            fz_run_display_list(ctx, dlist, rdev, m, r, nullptr);
            fz_close_device(ctx, rdev);
            fz_drop_device(ctx, rdev);

            // Match what the page render does to its pixels, so the dragged
            // image looks like it does on screen. With dont_invert_images the
            // page leaves images untouched, so do the same here.
            if (!(m_config.behavior.dont_invert_images
                  && supports_image_blocks()))
            {
                const int fg = (m_fg_color >> 8) & 0xFFFFFF;
                const int bg = (m_bg_color >> 8) & 0xFFFFFF;
                if (needsTint(fg, bg))
                    fz_tint_pixmap(ctx, pix, fg, bg);
                if (m_invert_color)
                    fz_invert_pixmap(ctx, pix);
                if (m_config.behavior.high_contrast.enabled)
                {
                    unsigned char lut[256];
                    pixmap_post::buildHighContrastLUT(
                        lut, m_config.behavior.high_contrast.black_point,
                        m_config.behavior.high_contrast.white_point);
                    const size_t nbytes
                        = static_cast<size_t>(fz_pixmap_stride(ctx, pix))
                          * static_cast<size_t>(fz_pixmap_height(ctx, pix));
                    applyHighContrastSamples(fz_pixmap_samples(ctx, pix),
                                             nbytes, lut);
                }
            }

            const int width  = fz_pixmap_width(ctx, pix);
            const int height = fz_pixmap_height(ctx, pix);
            const int n      = fz_pixmap_components(ctx, pix);
            const int stride = fz_pixmap_stride(ctx, pix);

            QImage::Format fmt;
            switch (n)
            {
                case 1:
                    fmt = QImage::Format_Grayscale8;
                    break;
                case 3:
                    fmt = QImage::Format_RGB888;
                    break;
                case 4:
                    fmt = QImage::Format_RGBA8888;
                    break;
                default:
                    fz_throw(ctx, FZ_ERROR_GENERIC,
                             "Unsupported component count");
            }

            result.image = QImage(fz_pixmap_samples(ctx, pix), width, height,
                                  stride, fmt)
                               .copy();
            result.page_rect_pts = QRectF(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
            result.valid         = !result.image.isNull();
        }
    }
    fz_always(ctx)
    {
        if (tracker)
            fz_drop_device(ctx, tracker);
        fz_drop_pixmap(ctx, pix);
        fz_drop_display_list(ctx, dlist);
    }
    fz_catch(ctx)
    {
        qWarning() << "Model::imageAt failed:" << fz_caught_message(ctx);
        fz_ignore_error(ctx);
        result = {};
    }

    fz_drop_context(ctx);
    return result;
}

void
Model::setZoom(float zoom) noexcept
{
    m_zoom = zoom;

    if (m_filetype == FileType::DJVU)
    {
        invalidatePageCaches();
        return;
    }

    if (m_is_image)
        invalidatePageCaches();
}

void
Model::rotateClock() noexcept
{
    m_rotation += 90;
    if (m_rotation >= 360)
        m_rotation = 0;

    if (m_filetype == FileType::DJVU)
    {
        invalidatePageCaches();
        return;
    }

    if (m_is_image)
        invalidatePageCaches();
}

void
Model::rotateAnticlock() noexcept
{
    m_rotation -= 90;
    if (m_rotation < 0)
        m_rotation = 270;

    if (m_filetype == FileType::DJVU)
    {
        invalidatePageCaches();
        return;
    }

    if (m_is_image)
        invalidatePageCaches();
}
