#include "BrowseLinkItem.hpp"
#include "Commands/TextHighlightAnnotationCommand.hpp"
#include "Config.hpp"
#include "ImageAnimation.hpp"
#include "Model.hpp"
#include "PixmapPost.hpp"
#include "RenderTrace.hpp"
#include "utils.hpp"

#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QMovie>
#include <QPainter>
#include <QSemaphore>
#include <QSvgRenderer>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>
#include <array>
#include <cctype>
#include <limits>
#include <map>
#include <vector>
#include <new>
#include <qbytearrayview.h>
#include <qregularexpression.h>
#include <qstyle.h>
#include <qtextformat.h>
#include <unordered_map>
#include <unordered_set>
#ifdef HAVE_FONTCONFIG

    #include <fontconfig/fontconfig.h>
#endif
#ifdef HAVE_FONTCONFIG
#else // !HAVE_FONTCONFIG

    #include <QDirIterator>
#endif
#ifdef HAVE_FONTCONFIG
#else // !HAVE_FONTCONFIG
    #include <QFile>
#endif
#ifdef HAVE_FONTCONFIG
#else // !HAVE_FONTCONFIG
    #include <QStandardPaths>
#endif
#ifdef HAVE_LIBARCHIVE

    #include <archive.h>
#endif
#ifdef HAVE_LIBARCHIVE
    #include <archive_entry.h>
#endif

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

// Same but starting from fz_transform_page (render path sites).
static fz_matrix
buildRenderTransform(fz_rect bounds, float zoom, float rotation, bool flip_h,
                     bool flip_v) noexcept
{
    fz_matrix m = fz_transform_page(bounds, zoom, rotation);
    if (flip_h || flip_v)
    {
        if (flip_h)
            m = fz_concat(m, fz_scale(-1.0f, 1.0f));
        if (flip_v)
            m = fz_concat(m, fz_scale(1.0f, -1.0f));
        const fz_rect dev_bounds = fz_transform_rect(bounds, m);
        m = fz_concat(m, fz_translate(-dev_bounds.x0, -dev_bounds.y0));
    }
    return m;
}

// Build a 256-entry lookup table for the high-contrast tone stretch.
// Pixels ≤ black become 0, pixels ≥ white become 255, midtones linearly
// stretched. Applied to every sample-byte (each colour channel is treated
// the same way) — for scanned / grayish pages this cleans up the paper
// background and sharpens text; on already-black-on-white PDFs it is a
// near no-op. Caller checks the identity case (black=0, white=255) and
// skips the whole thing.
static void
buildHighContrastLUT(unsigned char lut[256], int black, int white) noexcept
{
    if (black < 0)
        black = 0;
    if (white > 255)
        white = 255;
    if (white <= black)
    {
        // Degenerate config — fall back to a hard threshold at the midpoint
        // between the two bounds so the setting is not silently a no-op.
        const int cut = (black + white) / 2;
        for (int i = 0; i < 256; ++i)
            lut[i] = (i <= cut) ? 0 : 255;
        return;
    }
    const int span = white - black;
    for (int i = 0; i < 256; ++i)
    {
        int v;
        if (i <= black)
            v = 0;
        else if (i >= white)
            v = 255;
        else
            v = ((i - black) * 255 + span / 2) / span;
        lut[i] = static_cast<unsigned char>(v);
    }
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
                                             float, fz_color_params)
    = nullptr;
static thread_local float t_strength = 0.0f;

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
    fz_always(ctx)
        fz_drop_stroke_state(ctx, ss);
    fz_catch(ctx)
        fz_rethrow(ctx);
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

    // Grow array if needed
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

    // Forward to target device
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

// Restores the original pixels of each tracked image rect. The image is not
// re-drawn on its own: that would skip the page's graphics state (clip paths,
// blend modes, transparency groups) and visibly corrupt images that depend on
// it. Instead the page's display list is replayed into a pixmap covering just
// that rect, so every pixel comes out exactly as the plain render produced it.
static void
restore_image_regions(fz_context *ctx, fz_pixmap *pix,
                      fz_image_tracker_device *tracker, fz_display_list *dlist,
                      fz_matrix transform, fz_colorspace *colorspace)
{
    if (tracker->rect_count == 0)
        return;

    const int n = fz_pixmap_components(ctx, pix);

    for (int i = 0; i < tracker->rect_count; ++i)
    {
        const ImageRect &ir = tracker->rects[i];

        const fz_irect clipped
            = fz_intersect_irect(ir.bbox, fz_pixmap_bbox(ctx, pix));
        if (fz_is_empty_irect(clipped))
            continue;

        fz_pixmap *sub      = nullptr;
        fz_device *draw_dev = nullptr;

        fz_try(ctx)
        {
            sub = fz_new_pixmap_with_bbox(ctx, colorspace, clipped, nullptr, 0);
            fz_clear_pixmap_with_value(ctx, sub, 255);

            draw_dev = fz_new_draw_device(ctx, fz_identity, sub);
            fz_run_display_list(ctx, dlist, draw_dev, transform,
                                fz_rect_from_irect(clipped), nullptr);
            fz_close_device(ctx, draw_dev);

            const int sub_stride       = fz_pixmap_stride(ctx, sub);
            const int pix_stride       = fz_pixmap_stride(ctx, pix);
            unsigned char *sub_samples = fz_pixmap_samples(ctx, sub);
            unsigned char *pix_samples = fz_pixmap_samples(ctx, pix);
            const int pix_x0           = fz_pixmap_x(ctx, pix);
            const int pix_y0           = fz_pixmap_y(ctx, pix);

            for (int y = clipped.y0; y < clipped.y1; ++y)
            {
                unsigned char *src
                    = sub_samples + (y - clipped.y0) * sub_stride;
                unsigned char *dst = pix_samples + (y - pix_y0) * pix_stride
                                     + (clipped.x0 - pix_x0) * n;
                std::memcpy(dst, src, (clipped.x1 - clipped.x0) * n);
            }
        }
        fz_always(ctx)
        {
            fz_drop_device(ctx, draw_dev);
            fz_drop_pixmap(ctx, sub);
        }
        fz_catch(ctx)
        {
            fz_warn(ctx, "Failed to restore image region: %s",
                    fz_caught_message(ctx));
        }
    }
}

int
Model::bandCountFor(int w, int h) const noexcept
{
    // Below this a page is small enough that splitting it is not worth it.
    constexpr long long MIN_PIXELS = 200'000;
    constexpr int MIN_BAND_ROWS    = 128;

    int threads = m_config.rendering.render_threads;
    if (threads <= 0)
        threads = qBound(1, QThread::idealThreadCount() / 2, 8);
    // The calling thread draws one band itself.
    threads = std::min(threads, m_band_pool.maxThreadCount() + 1);

    if (threads <= 1 || static_cast<long long>(w) * h < MIN_PIXELS)
        return 1;
    return std::clamp(h / MIN_BAND_ROWS, 1, threads);
}

// Draws the display list into `pix` as `bands` horizontal strips at once, each
// on its own copy of the MuPDF context. A strip is drawn a little taller than
// it is, and only its own rows are copied into `pix`: MuPDF's output near the
// edge of what it draws differs slightly from what a whole-page render gives
// (visible as faint seams between strips), and the overlap moves that edge
// into rows that are thrown away. The abort flag in `cookie` is shared; its
// progress counters are only informative, so the races on them do no harm.
bool
Model::drawBands(fz_context *ctx, fz_display_list *dlist,
                 const fz_matrix &transform, const fz_irect &bbox,
                 fz_pixmap *pix, int bands, fz_cookie *cookie) noexcept
{
    const int w            = bbox.x1 - bbox.x0;
    const int totalRows    = bbox.y1 - bbox.y0;
    const int rows         = (totalRows + bands - 1) / bands;
    const int stride       = fz_pixmap_stride(ctx, pix);
    unsigned char *samples = fz_pixmap_samples(ctx, pix);
    fz_colorspace *cs      = fz_pixmap_colorspace(ctx, pix);

    // How far a strip is drawn past its own rows. The seams reach further the
    // bigger the render is, so this grows with it, but never so much that the
    // overlap costs more than about half again of the work.
    const int overlap
        = std::min(std::clamp(totalRows / 32, 32, 128), std::max(1, rows / 3));

    std::atomic<bool> ok{true};
    const auto drawBand = [&](int i)
    {
        fz_irect band = bbox;
        band.y0       = bbox.y0 + i * rows;
        band.y1       = std::min(band.y0 + rows, bbox.y1);
        if (band.y0 >= band.y1)
            return;

        fz_irect area = band;
        area.y0       = std::max(bbox.y0, band.y0 - overlap);
        area.y1       = std::min(bbox.y1, band.y1 + overlap);
        const int areaRows = area.y1 - area.y0;

        // The strip is drawn into its own buffer, white like the page.
        std::unique_ptr<unsigned char[]> tmp(new (std::nothrow) unsigned char
                                                 [static_cast<size_t>(stride)
                                                  * areaRows]);
        fz_context *c = tmp ? fz_clone_context(ctx) : nullptr;
        if (!c)
        {
            ok = false;
            return;
        }
        std::memset(tmp.get(), 255, static_cast<size_t>(stride) * areaRows);

        fz_pixmap *bp = nullptr;
        fz_device *d  = nullptr;
        fz_var(bp);
        fz_var(d);
        fz_try(c)
        {
            bp = fz_new_pixmap_with_data(c, cs, w, areaRows, nullptr, 0, stride,
                                         tmp.get());
            bp->x = area.x0;
            bp->y = area.y0;
            d     = fz_new_draw_device(c, fz_identity, bp);
            fz_run_display_list(c, dlist, d, transform,
                                fz_rect_from_irect(area), cookie);
            fz_close_device(c, d);
        }
        fz_always(c)
        {
            fz_drop_device(c, d);
            fz_drop_pixmap(c, bp);
        }
        fz_catch(c)
        {
            ok = false;
        }
        fz_drop_context(c);

        if (ok)
            std::memcpy(samples + static_cast<size_t>(band.y0 - bbox.y0) * stride,
                        tmp.get() + static_cast<size_t>(band.y0 - area.y0) * stride,
                        static_cast<size_t>(stride) * (band.y1 - band.y0));
    };

    QSemaphore done;
    for (int i = 1; i < bands; ++i)
    {
        m_band_pool.start([&drawBand, &done, i]
        {
            drawBand(i);
            done.release();
        });
    }
    drawBand(0);
    done.acquire(bands - 1);
    return ok;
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
        if (m_rotation != 0 || m_flip_h || m_flip_v)
        {
            QTransform trans;
            trans.rotate(m_rotation);
            if (m_flip_h)
                trans.scale(-1.0, 1.0);
            if (m_flip_v)
                trans.scale(1.0, -1.0);
            frame = frame.transformed(trans, Qt::SmoothTransformation);
        }
        frame.setDevicePixelRatio(m_dpr);
        if (m_invert_color)
            frame.invertPixels();
        return frame;
    }

    if (m_image_cache.isNull())
        return {};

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

    // 4. Capping Logic (Remains largely the same, but uses new rw/rh)
    constexpr int MAX_RENDER_EDGE      = 16384;
    constexpr double MAX_RENDER_PIXELS = 64.0 * 1024.0 * 1024.0;

    const double pixel_count
        = static_cast<double>(rw) * static_cast<double>(rh);
    double cap_scale = 1.0;

    if (rw > MAX_RENDER_EDGE || rh > MAX_RENDER_EDGE)
    {
        cap_scale = std::min((double)MAX_RENDER_EDGE / rw,
                             (double)MAX_RENDER_EDGE / rh);
    }

    if (pixel_count > MAX_RENDER_PIXELS)
    {
        cap_scale
            = std::min(cap_scale, std::sqrt(MAX_RENDER_PIXELS / pixel_count));
    }

    if (cap_scale < 1.0)
    {
        rw = std::max(1, static_cast<int>(rw * cap_scale));
        rh = std::max(1, static_cast<int>(rh * cap_scale));
    }

    // 5. Perform Transformation
    const Qt::TransformationMode mode
        = highQuality ? Qt::SmoothTransformation : Qt::FastTransformation;

    // To prevent double-processing, we combine scale and rotation into one
    // transform This is more efficient than calling .scaled() then
    // .transformed()
    QTransform finalTransform;
    finalTransform.rotate(m_rotation);
    if (m_flip_h)
        finalTransform.scale(-1.0, 1.0);
    if (m_flip_v)
        finalTransform.scale(1.0, -1.0);

    // Calculate the actual scale needed to reach our capped rw/rh from the
    // original source We scale the original cache pixels to fit the
    // calculated bounding box
    QImage result = m_image_cache.transformed(finalTransform, mode)
                        .scaled(rw, rh, Qt::IgnoreAspectRatio, mode);

    result.setDevicePixelRatio(m_dpr);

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
            = m_render_cancelled.load()
              || (cancel && cancel->cancelled());

        // Always report back (even when cancelled) so the caller can release
        // the slot this render occupied.

        if (callback)
        {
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

        if (supports_links() && m_detect_url_links)
        {
            const int pageno = job.pageno;
            QFuture<void> _
                = QtConcurrent::run(&m_aux_pool, [this, job, pageno]()
            {
                auto urlLinks = detectUrlLinksForPage(job);
                if (!urlLinks.empty())
                    emit urlLinksReady(pageno, std::move(urlLinks));
            });
        }
    });

    // Always measured: the view uses render_ms to spot slow pages.
    const double requestedAt = rtrace::nowMs();
    auto future = QtConcurrent::run(&m_render_pool,
                                    [this, job, cancel,
                                     requestedAt]() -> PageRenderResult
    {
        const double startedAt = rtrace::nowMs();
        m_active_renders.fetch_add(1, std::memory_order_relaxed);

        struct Guard
        {
            Model *m;
            ~Guard()
            {
                if (m->m_active_renders.fetch_sub(1, std::memory_order_acq_rel)
                    == 1)
                    m->m_renders_cv.notify_all();
            }
        } guard{this};

        const auto aborted = [&]
        {
            return m_render_cancelled.load(std::memory_order_acquire)
                   || (cancel && cancel->cancelled());
        };
        if (aborted())
            return {};

        ensurePageCached(job.pageno, cancel ? &cancel->cookie : nullptr);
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

Model::PageRenderResult
Model::renderPageWithExtrasAsync(
    const RenderJob &job,
    const std::shared_ptr<RenderCancel> &cancel) noexcept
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
        std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
        const PageCacheEntry *entry = m_page_lru_cache.get(job.pageno);
        if (!entry || entry->cached_image.isNull())
        {
            qWarning() << "DjVu page not cached:" << job.pageno;
            return result;
        }

        QImage image = entry->cached_image;

        if (job.invert_color)
            image.invertPixels();

        if (job.flip_h || job.flip_v)
        {
            Qt::Orientations o;
            if (job.flip_h)
                o |= Qt::Horizontal;
            if (job.flip_v)
                o |= Qt::Vertical;

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            image = image.flipped(o);
#else
            image = image.mirrored(o == Qt::Horizontal, o == Qt::Vertical);
#endif
        }

        image.setDotsPerMeterX(static_cast<int>((job.dpi * 1000) / 25.4));
        image.setDotsPerMeterY(static_cast<int>((job.dpi * 1000) / 25.4));
        image.setDevicePixelRatio(job.dpr);

        result.image = std::move(image);
        // DjVu has no links or annotations — result.links/annotations stay
        // empty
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
    // MuPDF polls this while drawing; RenderCancel::cancel() sets its abort flag
    fz_cookie *cookie = cancel ? &cancel->cookie : nullptr;

    bool pageMissing = false;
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
        pageMissing = true;
    }

    if (pageMissing)
    {
        fz_drop_display_list(ctx, dlist);
        fz_drop_context(ctx);
        return result;
    }

    fz_link *head      = nullptr;
    fz_pixmap *pix     = nullptr;
    fz_device *dev     = nullptr;
    fz_device *tracker = nullptr;
    // The pixels are drawn straight into memory that the QImage then owns, so
    // there is no copy of the whole page afterwards. Freed here only if it
    // was never handed to a QImage.
    unsigned char *pixels = nullptr;

    fz_try(ctx)
    {
        fz_matrix transform = buildRenderTransform(
            bounds, job.zoom, job.rotation, job.flip_h, job.flip_v);
        fz_rect transformed    = fz_transform_rect(bounds, transform);
        const fz_irect fullBox = fz_round_rect(transformed);
        fz_irect bbox          = fullBox;

        // A page that would be an enormous bitmap (deep zoom) is rendered
        // only where it is being looked at. Memory and time then depend on
        // the window size rather than on the zoom level.
        constexpr double MAX_FULL_PAGE_PIXELS = 4.0 * 1024.0 * 1024.0;
        constexpr int REGION_ALIGN            = 64;
        const int fullW                       = fullBox.x1 - fullBox.x0;
        const int fullH                       = fullBox.y1 - fullBox.y0;
        bool partial                          = false;
        if (job.has_clip && fullW > 0 && fullH > 0
            && static_cast<double>(fullW) * fullH > MAX_FULL_PAGE_PIXELS)
        {
            auto alignDown = [](int v)
            {
                return (v / REGION_ALIGN) * REGION_ALIGN;
            };
            auto alignUp = [](int v)
            {
                return ((v + REGION_ALIGN - 1) / REGION_ALIGN) * REGION_ALIGN;
            };
            fz_irect r;
            r.x0 = fullBox.x0
                   + alignDown(static_cast<int>(
                       std::floor(job.clip_frac.left() * fullW)));
            r.y0 = fullBox.y0
                   + alignDown(static_cast<int>(
                       std::floor(job.clip_frac.top() * fullH)));
            r.x1 = fullBox.x0
                   + alignUp(static_cast<int>(
                       std::ceil(job.clip_frac.right() * fullW)));
            r.y1 = fullBox.y0
                   + alignUp(static_cast<int>(
                       std::ceil(job.clip_frac.bottom() * fullH)));
            r    = fz_intersect_irect(r, fullBox);
            if (!fz_is_empty_irect(r))
            {
                bbox    = r;
                partial = true;
            }
        }

        // // --- Render page to QImage ---
        {
            const int pw = bbox.x1 - bbox.x0;
            const int ph = bbox.y1 - bbox.y0;
            const int pn = fz_colorspace_n(ctx, job.colorspace);
            // Scanlines padded to 4 bytes, as Qt allocates them itself.
            const size_t pstride = (static_cast<size_t>(pw) * pn + 3) & ~size_t{3};
            if (pw <= 0 || ph <= 0 || pn <= 0)
                fz_throw(ctx, FZ_ERROR_GENERIC, "Empty render area");
            pixels = new (std::nothrow) unsigned char[pstride * ph];
            if (!pixels)
                fz_throw(ctx, FZ_ERROR_GENERIC, "Out of memory for the page");
            pix = fz_new_pixmap_with_data(ctx, job.colorspace, pw, ph, nullptr,
                                          0, static_cast<int>(pstride), pixels);
            pix->x = bbox.x0; // the pixmap covers bbox, not (0, 0)
            pix->y = bbox.y0;
        }
        fz_clear_pixmap_with_value(ctx, pix, 255);

        dev = fz_new_draw_device(ctx, fz_identity, pix);

        bool textWeight = false;
        {
            const auto &tw = m_config.behavior.text_weight;
            textWeight     = tw.enabled && tw.strength > 0.0f
                         && (!tw.only_inverted || job.invert_color);
            if (textWeight)
                text_weight::install(dev, tw.strength);
        }

        // Image positions are only used afterwards to restore the images'
        // original pixels, which happens only for invert and high contrast.
        const bool trackImages
            = m_config.behavior.dont_invert_images && supports_image_blocks()
              && (job.invert_color || m_config.behavior.high_contrast.enabled);

        // A big page is drawn in horizontal bands on several threads. The
        // text weight hook and the image tracker both work on the one device
        // for the whole page, so those cases stay on a single thread.
        const int bands = (textWeight || trackImages)
                              ? 1
                              : bandCountFor(bbox.x1 - bbox.x0,
                                             bbox.y1 - bbox.y0);

        if (bands > 1)
        {
            if (!drawBands(ctx, dlist, transform, bbox, pix, bands, cookie))
            {
                // A cancelled render makes its bands stop with an error too.
                if (cancel && cancel->cancelled())
                    fz_throw(ctx, FZ_ERROR_ABORT, "render cancelled");
                fz_throw(ctx, FZ_ERROR_GENERIC, "Banded render failed");
            }
        }
        else if (trackImages)
        {
            tracker = new_image_tracker_device(ctx, dev, transform);

            fz_run_display_list(ctx, dlist, tracker, transform,
                                fz_rect_from_irect(bbox), cookie);
        }
        else
        {
            fz_run_display_list(ctx, dlist, dev, transform,
                                fz_rect_from_irect(bbox), cookie);
        }

        // An aborted replay returns normally with a half-drawn pixmap; do not
        // post-process or hand that on. (Nothing with a destructor is alive
        // here, so unwinding with MuPDF's longjmp is safe.)
        if (cancel && cancel->cancelled())
            fz_throw(ctx, FZ_ERROR_ABORT, "render cancelled");

        const int fg = (m_fg_color >> 8) & 0xFFFFFF;
        const int bg = (m_bg_color >> 8) & 0xFFFFFF;

        // Tint, invert and high contrast (a tone stretch, applied after invert
        // so "dark mode + high contrast" is a legitimate combination; it is
        // independent of invert, for reading grayish scans) are all per-byte
        // mappings. They are done together in one pass over the pixels.
        const bool tint_active          = needsTint(fg, bg);
        const bool high_contrast_active
            = m_config.behavior.high_contrast.enabled;
        if (tint_active || job.invert_color || high_contrast_active)
        {
            unsigned char hc[256];
            if (high_contrast_active)
                buildHighContrastLUT(
                    hc, m_config.behavior.high_contrast.black_point,
                    m_config.behavior.high_contrast.white_point);

            unsigned char post[3][256];
            if (pixmap_post::buildLuts(ctx, pix, tint_active, fg, bg,
                                       job.invert_color,
                                       high_contrast_active ? hc : nullptr,
                                       post))
            {
                pixmap_post::apply(pix, post);
            }
            else
            {
                // A pixmap the fused pass does not handle: one pass each.
                if (tint_active)
                    fz_tint_pixmap(ctx, pix, fg, bg);
                if (job.invert_color)
                    fz_invert_pixmap(ctx, pix);
                if (high_contrast_active)
                {
                    const size_t nbytes
                        = static_cast<size_t>(fz_pixmap_stride(ctx, pix))
                          * static_cast<size_t>(fz_pixmap_height(ctx, pix));
                    applyHighContrastSamples(fz_pixmap_samples(ctx, pix),
                                             nbytes, hc);
                }
            }
        }

        // Image protection covers both invert and high contrast: if the
        // user has asked for images to be preserved, restore their
        // original pixels after any post-processing pass has touched them.
        if ((job.invert_color || high_contrast_active)
            && m_config.behavior.dont_invert_images && supports_image_blocks()
            && tracker)
        {
            restore_image_regions(
                ctx, pix, reinterpret_cast<fz_image_tracker_device *>(tracker),
                dlist, transform, m_colorspace);
        }

        const int width  = fz_pixmap_width(ctx, pix);
        const int height = fz_pixmap_height(ctx, pix);
        const int n      = fz_pixmap_components(ctx, pix);
        const int stride = fz_pixmap_stride(ctx, pix);

        unsigned char *samples = fz_pixmap_samples(ctx, pix);
        if (!samples)
        {
            fz_throw(ctx, FZ_ERROR_GENERIC, "No pixmap samples");
        }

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
            {
                fz_throw(ctx, FZ_ERROR_GENERIC,
                         "Unsupported pixmap component count");
            }
        }

        // Hand the buffer to the QImage; it frees it when the last copy goes.
        // (`samples` is `pixels`: the pixmap was made around that memory.)
        QImage image(
            samples, width, height, stride, fmt,
            [](void *p) { delete[] static_cast<unsigned char *>(p); }, pixels);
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
                                     width, height);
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
                renderAnnot.angle
                    = std::atan2(ux.y, ux.x) * 180.0 / M_PI;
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
    fz_always(ctx)
    {
        fz_close_device(ctx, tracker);
        fz_drop_device(ctx, tracker);

        fz_close_device(ctx, dev);
        fz_drop_device(ctx, dev);

        fz_drop_link(ctx, head);
        fz_drop_pixmap(ctx, pix);
        delete[] pixels; // null once a QImage owns it
        fz_drop_display_list(ctx, dlist);
    }
    fz_catch(ctx)
    {
        if (fz_caught(ctx) == FZ_ERROR_ABORT)
        {
            // Stopped on request, not a failure.
            result           = {};
            result.cancelled = true;
        }
        else
        {
            qWarning() << "MuPDF error in thread:" << fz_caught_message(ctx);
        }
    }

    // After fz_catch: dropping inside fz_always frees ctx while MuPDF's
    // error stack is still live, and fz_catch then reads the freed ctx.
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
Model::renderPtsRegion(int pageno, QRectF ptsRect, float targetDPI) noexcept
{
    const fz_rect page_rect_pts
        = {float(ptsRect.left()), float(ptsRect.top()), float(ptsRect.right()),
           float(ptsRect.bottom())};

    // For raster sources (images, DjVu) there is no display list to re-render
    // from — return a null image so the caller can fall back to upscaling.
    if (m_is_image || m_filetype == FileType::DJVU)
        return {};

    // The page may never have been shown (e.g. the target of a link).
    ensurePageCached(pageno);

    auto [w, h] = getPageDimensions(pageno);
    if (w <= 0 || h <= 0)
        return {};

    const fz_rect full_bounds = {0, 0, w, h};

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

    fz_try(ctx)
    {
        pix = fz_new_pixmap_with_bbox(ctx, m_colorspace, target_bbox, nullptr,
                                      0);
        fz_clear_pixmap_with_value(ctx, pix, 255);

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_display_list(ctx, dlist, dev, target_ctm,
                            fz_rect_from_irect(target_bbox), nullptr);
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
        result = {};
    }

    fz_drop_context(ctx);
    return result;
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
                && (first->bbox.y0 + first->bbox.y1) / 2
                       <= rows[start].box.y1))
        ++start;
    if (start == rows.size())
        return first->bbox;

    const Row &head      = rows[start];
    const float height   = head.box.y1 - head.box.y0;
    const bool labelled  = startsWithLabel(head.leftmost);
    fz_rect span         = head.box;
    float prevBottom     = head.box.y1;
    bool indentKnown     = false;
    bool indented        = false; // later rows start away from the first's x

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

    fz_try(ctx)
    {
        stext = fz_new_stext_page_from_display_list(ctx, dlist, nullptr);
        if (const fz_stext_line *line
            = targetLine(stext, static_cast<float>(pt.x()),
                         static_cast<float>(pt.y())))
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
        lineRect = blockRect = columnRect = fz_empty_rect;
    }

    fz_drop_context(ctx);
    return {toQRect(lineRect), toQRect(blockRect), toQRect(columnRect)};
}

// The largest image renderPageForPrint makes. A bogus dpi or a huge page
// must not ask for an enormous buffer (or overflow an int on the way).
static constexpr int MAX_PRINT_EDGE     = 32768;
static constexpr qint64 MAX_PRINT_BYTES = 512LL * 1024 * 1024;

static bool
printSizeAllowed(qint64 width, qint64 height, int components) noexcept
{
    return width > 0 && height > 0 && width <= MAX_PRINT_EDGE
           && height <= MAX_PRINT_EDGE
           && width * height * components <= MAX_PRINT_BYTES;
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

    if (!printSizeAllowed(img.width(), img.height(), grayscale ? 1 : 3))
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
                          const std::shared_ptr<RenderCancel> &cancel) noexcept
{
    if (dpi <= 0.0f || pageno < 0 || pageno >= m_page_count
        || m_filetype == FileType::DJVU)
        return {};

    if (m_is_image)
    {
        const auto [w, h] = getPageDimensions(pageno);
        const QImage source = (m_is_animated && m_movie)
                                  ? m_movie->currentImage()
                                  : m_image_cache;
        return printImage(source, QSizeF(w, h), dpi, grayscale);
    }

    ensurePageCached(pageno);

    const auto [w, h] = getPageDimensions(pageno);
    if (w <= 0 || h <= 0)
        return {};

    // The page as it is, not as the view shows it: no rotation, no flips.
    const fz_rect bounds = {0, 0, w, h};
    const fz_matrix ctm  = buildRenderTransform(bounds, dpi, 0.0f, false, false);
    const fz_irect bbox  = fz_round_rect(fz_transform_rect(bounds, ctm));
    const int pw         = bbox.x1 - bbox.x0;
    const int ph         = bbox.y1 - bbox.y0;
    const int n          = grayscale ? 1 : 3;
    if (!printSizeAllowed(pw, ph, n))
        return {};

    // The pixels are drawn straight into memory that the QImage then owns.
    // Scanlines padded to 4 bytes, as Qt allocates them itself.
    const size_t stride = (static_cast<size_t>(pw) * n + 3) & ~size_t{3};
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
    fz_try(ctx)
    {
        pix = fz_new_pixmap_with_data(
            ctx, grayscale ? fz_device_gray(ctx) : fz_device_rgb(ctx), pw, ph,
            nullptr, 0, static_cast<int>(stride), pixels);
        pix->x = bbox.x0; // the pixmap covers bbox, not (0, 0)
        pix->y = bbox.y0;
        fz_clear_pixmap_with_value(ctx, pix, 255);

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
    }

    fz_drop_display_list(ctx, dlist);
    fz_drop_context(ctx);

    if (!ok)
    {
        delete[] pixels;
        return {};
    }

    QImage image(
        pixels, pw, ph, static_cast<int>(stride),
        grayscale ? QImage::Format_Grayscale8 : QImage::Format_RGB888,
        [](void *p) { delete[] static_cast<unsigned char *>(p); }, pixels);
    image.setDotsPerMeterX(static_cast<int>(dpi * 1000.0f / 25.4f));
    image.setDotsPerMeterY(static_cast<int>(dpi * 1000.0f / 25.4f));
    return image;
}

QFuture<QImage>
Model::renderPageForPrintAsync(int pageno, float dpi, bool grayscale,
                               std::shared_ptr<RenderCancel> cancel) noexcept
{
    return QtConcurrent::run(&m_render_pool,
                             [this, pageno, dpi, grayscale,
                              cancel]() -> QImage
    {
        // Counted like a page render, so closing the document waits for it.
        m_active_renders.fetch_add(1, std::memory_order_relaxed);

        struct Guard
        {
            Model *m;
            ~Guard()
            {
                if (m->m_active_renders.fetch_sub(1, std::memory_order_acq_rel)
                    == 1)
                    m->m_renders_cv.notify_all();
            }
        } guard{this};

        if (m_render_cancelled.load(std::memory_order_acquire)
            || (cancel && cancel->cancelled()))
            return {};
        return renderPageForPrint(pageno, dpi, grayscale, cancel);
    });
}

bool
Model::canPrint() const noexcept
{
    if (!m_doc || !m_ctx)
        return true; // not a MuPDF document: nothing restricts it
    return fz_has_permission(m_ctx, m_doc, FZ_PERMISSION_PRINT) != 0;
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
                    buildHighContrastLUT(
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
