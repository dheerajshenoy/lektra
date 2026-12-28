#include "BrowseLinkItem.hpp"
#include "Commands/TextHighlightAnnotationCommand.hpp"
#include "Config.hpp"
#include "DynLib.hpp"
#include "Model.hpp"
#include "utils.hpp"

#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QMovie>
#include <QPainter>
#include <QSvgRenderer>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <map>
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

// Build scale→rotate→[flip]→translate-to-origin matrix (manual pattern sites).
static fz_matrix
buildPageToDevMatrix(fz_rect bounds, float scale, float rotation, bool flip_h,
                     bool flip_v) noexcept
{
    fz_matrix m = fz_scale(scale, scale);
    m           = fz_pre_rotate(m, rotation);
    if (flip_h)
        m = fz_concat(m, fz_scale(-1.0f, 1.0f));
    if (flip_v)
        m = fz_concat(m, fz_scale(1.0f, -1.0f));
    const fz_rect dev_bounds = fz_transform_rect(bounds, m);
    return fz_concat(m, fz_translate(-dev_bounds.x0, -dev_bounds.y0));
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

// Same helper for the DjVu / QImage render path.
static void
applyHighContrastQImage(QImage &img, int black, int white) noexcept
{
    if (black == 0 && white == 255)
        return;
    unsigned char lut[256];
    buildHighContrastLUT(lut, black, white);
    const int h = img.height();
    const int w = img.width();
    for (int y = 0; y < h; ++y)
    {
        QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x)
        {
            const QRgb px = row[x];
            row[x] = qRgb(lut[qRed(px)], lut[qGreen(px)], lut[qBlue(px)]);
        }
    }
}

// Match fz_tint_pixmap's linear remap so DjVu-rendered pages honour the
// same page.bg / page.fg colours the MuPDF path already applies. Each
// channel maps 0 → fg, 255 → bg, with linear interpolation in between.
// The identity case (fg=black, bg=white) is short-circuited so default
// colours don't pay any per-pixel cost.
static void
tintQImageRGB(QImage &img, uint32_t fg_rgb, uint32_t bg_rgb) noexcept
{
    if (fg_rgb == 0x000000 && bg_rgb == 0xFFFFFF)
        return; // identity — no change

    const int fg_r = (fg_rgb >> 16) & 0xFF;
    const int fg_g = (fg_rgb >> 8) & 0xFF;
    const int fg_b = fg_rgb & 0xFF;
    const int dr   = static_cast<int>((bg_rgb >> 16) & 0xFF) - fg_r;
    const int dg   = static_cast<int>((bg_rgb >> 8) & 0xFF) - fg_g;
    const int db   = static_cast<int>(bg_rgb & 0xFF) - fg_b;

    const int h = img.height();
    const int w = img.width();
    for (int y = 0; y < h; ++y)
    {
        QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x)
        {
            const QRgb px = row[x];
            const int r   = (qRed(px) * dr) / 255 + fg_r;
            const int g   = (qGreen(px) * dg) / 255 + fg_g;
            const int b   = (qBlue(px) * db) / 255 + fg_b;
            row[x]        = qRgb(r, g, b);
        }
    }
}
namespace
{

// ---- DjVu dynamic-loader support ----------------------------------------
// Minimal type definitions matching libdjvulibre ABI (stable since 3.5.x)

// miniexp_t is struct miniexp_s* in libdjvulibre; use void* for opaque handle
using djvu_miniexp_t = void *;
static const djvu_miniexp_t DJVU_MINIEXP_DUMMY
    = reinterpret_cast<void *>(static_cast<uintptr_t>(2));
static constexpr int DJVU_MSG_ERROR     = 0; // DDJVU_ERROR
static constexpr int DJVU_ROTATE_0      = 0;
static constexpr int DJVU_ROTATE_90     = 1;
static constexpr int DJVU_ROTATE_180    = 2;
static constexpr int DJVU_ROTATE_270    = 3;
static constexpr int DJVU_FMT_RGBMASK32 = 3; // DDJVU_FORMAT_RGBMASK32
static constexpr int DJVU_RENDER_COLOR  = 0;
// ddjvu_status_t: NOTSTARTED=0, STARTED=1, OK=2, FAILED=3, STOPPED=4.
// Anything >= OK means the job has terminated; only OK is success.
static constexpr int DJVU_JOB_OK        = 2;

struct DjVuPageInfo
{
    int width, height, dpi, rotation, version;
};
struct DjVuRect
{
    int x, y;
    unsigned w, h;
};

// Memory layout matches libdjvulibre ddjvu_message_s union
struct DjVuMsgAny
{
    int tag;
    void *ctx, *doc, *page, *job;
};
struct DjVuMsgErr
{
    DjVuMsgAny any;
    const char *message;
    int lineno;
    const char *file, *func;
};
union DjVuMsg
{
    DjVuMsgAny m_any;
    DjVuMsgErr m_error;
};

using PFN_djvu_ctx_create   = void *(*)(const char *);
using PFN_djvu_ctx_release  = void (*)(void *);
using PFN_djvu_doc_create   = void *(*)(void *, const char *, int);
using PFN_djvu_job_release  = void (*)(void *);
using PFN_djvu_doc_job      = void *(*)(void *);
using PFN_djvu_doc_pagenum  = int (*)(void *);
using PFN_djvu_doc_pageinfo = int (*)(void *, int, DjVuPageInfo *);
using PFN_djvu_doc_anno     = djvu_miniexp_t (*)(void *, int);
using PFN_djvu_anno_keys    = djvu_miniexp_t *(*)(djvu_miniexp_t);
using PFN_djvu_anno_meta    = const char *(*)(djvu_miniexp_t, djvu_miniexp_t);
using PFN_djvu_anno_xmp     = const char *(*)(djvu_miniexp_t);
using PFN_djvu_mexp_release = void (*)(void *, djvu_miniexp_t);
using PFN_djvu_msg_wait     = DjVuMsg *(*)(void *);
using PFN_djvu_msg_peek     = const DjVuMsg *(*)(void *);
using PFN_djvu_msg_pop      = void (*)(void *);
using PFN_djvu_page_create  = void *(*)(void *, int);
using PFN_djvu_job_status   = int (*)(void *);
using PFN_djvu_page_job     = void *(*)(void *);
using PFN_djvu_page_setrot  = void (*)(void *, int);
using PFN_djvu_page_dpi     = int (*)(void *);
using PFN_djvu_page_width   = int (*)(void *);
using PFN_djvu_page_height  = int (*)(void *);
using PFN_djvu_page_render
    = int (*)(void *, int, const DjVuRect *, const DjVuRect *, void *,
              unsigned long, char *);
using PFN_djvu_fmt_create   = void *(*)(int, int, unsigned int *);
using PFN_djvu_fmt_roworder = void (*)(void *, int);
using PFN_djvu_fmt_release  = void (*)(void *);
using PFN_mexp_symbol       = djvu_miniexp_t (*)(const char *);
using PFN_mexp_to_name      = const char *(*)(djvu_miniexp_t);
using PFN_djvu_version      = const char *(*)();

struct DjVuLib
{
    PFN_djvu_ctx_create ctx_create     = nullptr;
    PFN_djvu_ctx_release ctx_release   = nullptr;
    PFN_djvu_doc_create doc_create     = nullptr;
    // True if doc_create points at ddjvu_document_create_by_filename_utf8
    // (available since libdjvulibre 3.5.24). Otherwise the plain
    // ddjvu_document_create_by_filename is loaded, which takes a path in
    // the OS locale encoding — ANSI on Windows, UTF-8 on modern Linux.
    bool doc_create_is_utf8            = false;
    PFN_djvu_job_release job_release   = nullptr;
    PFN_djvu_doc_job doc_job           = nullptr;
    PFN_djvu_doc_pagenum doc_pagenum   = nullptr;
    PFN_djvu_doc_pageinfo doc_pageinfo = nullptr;
    PFN_djvu_doc_anno doc_anno         = nullptr;
    PFN_djvu_anno_keys anno_keys       = nullptr;
    PFN_djvu_anno_meta anno_meta       = nullptr;
    PFN_djvu_anno_xmp anno_xmp         = nullptr;
    PFN_djvu_mexp_release mexp_release = nullptr;
    PFN_djvu_msg_wait msg_wait         = nullptr;
    PFN_djvu_msg_peek msg_peek         = nullptr;
    PFN_djvu_msg_pop msg_pop           = nullptr;
    PFN_djvu_page_create page_create   = nullptr;
    PFN_djvu_job_status job_status     = nullptr;
    PFN_djvu_page_job page_job         = nullptr;
    PFN_djvu_page_setrot page_setrot   = nullptr;
    PFN_djvu_page_dpi page_dpi         = nullptr;
    PFN_djvu_page_width page_width     = nullptr;
    PFN_djvu_page_height page_height   = nullptr;
    PFN_djvu_page_render page_render   = nullptr;
    PFN_djvu_fmt_create fmt_create     = nullptr;
    PFN_djvu_fmt_roworder fmt_roworder = nullptr;
    PFN_djvu_fmt_release fmt_release   = nullptr;
    PFN_mexp_symbol mexp_symbol        = nullptr;
    PFN_mexp_to_name mexp_to_name      = nullptr;
    PFN_djvu_version version_str       = nullptr;
    bool ok                            = false;

    // miniexp_dummy is a macro in miniexp.h, value = (miniexp_t)(size_t)2
    static djvu_miniexp_t dummy() noexcept
    {
        return DJVU_MINIEXP_DUMMY;
    }

    static DjVuLib &get() noexcept
    {
        static DjVuLib s;
        return s;
    }

private:
    QLibrary lib;

    DjVuLib() noexcept
    {
        if (!DynLib::load(lib, "LEKTRA_LIB_DJVU", "djvulibre", {"21"}))
        {
            qCritical() << "Unable to load djvulibre";
            return;
        }

#define DJLOADSYM(field, sym)                                                  \
    field = reinterpret_cast<decltype(field)>(lib.resolve(sym));               \
    if (!field)                                                                \
    {                                                                          \
        qWarning() << "Missing symbol" << sym;                                 \
        return;                                                                \
    }

        DJLOADSYM(ctx_create, "ddjvu_context_create")
        DJLOADSYM(ctx_release, "ddjvu_context_release")
        // Prefer the UTF-8 variant so non-ASCII paths work on Windows too.
        // Fall back to the plain (locale-encoded) entry point for very old
        // libdjvulibre (< 3.5.24, ~2011); if only the plain one is
        // available the call site must encode the path in the OS locale.
        doc_create = reinterpret_cast<PFN_djvu_doc_create>(
            lib.resolve("ddjvu_document_create_by_filename_utf8"));
        if (doc_create)
        {
            doc_create_is_utf8 = true;
        }
        else
        {
            DJLOADSYM(doc_create, "ddjvu_document_create_by_filename")
        }
        DJLOADSYM(job_release, "ddjvu_job_release")
        DJLOADSYM(doc_job, "ddjvu_document_job")
        DJLOADSYM(doc_pagenum, "ddjvu_document_get_pagenum")
        DJLOADSYM(doc_pageinfo, "ddjvu_document_get_pageinfo")
        DJLOADSYM(doc_anno, "ddjvu_document_get_anno")
        DJLOADSYM(anno_keys, "ddjvu_anno_get_metadata_keys")
        DJLOADSYM(anno_meta, "ddjvu_anno_get_metadata")
        DJLOADSYM(anno_xmp, "ddjvu_anno_get_xmp")
        DJLOADSYM(mexp_release, "ddjvu_miniexp_release")
        DJLOADSYM(msg_wait, "ddjvu_message_wait")
        DJLOADSYM(msg_peek, "ddjvu_message_peek")
        DJLOADSYM(msg_pop, "ddjvu_message_pop")
        DJLOADSYM(page_create, "ddjvu_page_create_by_pageno")
        DJLOADSYM(job_status, "ddjvu_job_status")
        DJLOADSYM(page_job, "ddjvu_page_job")
        DJLOADSYM(page_setrot, "ddjvu_page_set_rotation")
        DJLOADSYM(page_dpi, "ddjvu_page_get_resolution")
        DJLOADSYM(page_width, "ddjvu_page_get_width")
        DJLOADSYM(page_height, "ddjvu_page_get_height")
        DJLOADSYM(page_render, "ddjvu_page_render")
        DJLOADSYM(fmt_create, "ddjvu_format_create")
        DJLOADSYM(fmt_roworder, "ddjvu_format_set_row_order")
        DJLOADSYM(fmt_release, "ddjvu_format_release")
        DJLOADSYM(mexp_symbol, "miniexp_symbol")
        DJLOADSYM(mexp_to_name, "miniexp_to_name")
#undef DJLOADSYM

        // version_str is informational; failure doesn't disable DjVu support
        version_str = reinterpret_cast<PFN_djvu_version>(
            lib.resolve("ddjvu_get_version_string"));

        ok = true;
    }
}; // namespace
} // namespace

void
Model::clearPageCache() noexcept
{
    std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);

    m_page_lru_cache.clear();
}

void
Model::ensurePageCached(int pageno, fz_cookie *cookie) noexcept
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
    buildPageCache(pageno, cookie);
}

// Limits for one drawing; a bogus DPI or zoom could otherwise
// overflow the buffer size.
static constexpr int MAX_DJVU_RENDER_PX = 32768;
static constexpr qint64 MAX_DJVU_BYTES  = std::numeric_limits<int>::max();

// The rotation of a render as 0, 90, 180 or 270
static int
rightAngle(float rotation) noexcept
{
    return ((static_cast<int>(rotation) % 360) + 360) % 360;
}

static QImage
flippedImage(const QImage &image, bool flip_h, bool flip_v) noexcept
{
    if (!flip_h && !flip_v)
        return image;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    Qt::Orientations o;
    o.setFlag(Qt::Horizontal, flip_h);
    o.setFlag(Qt::Vertical, flip_v);
    return image.flipped(o);
#else
    return image.mirrored(flip_h, flip_v);
#endif
}

// Flips are applied after drawing, so what is shown in `region` is drawn from
// the mirrored place.
static QRect
unflippedRegion(QRect region, QSize full, bool flip_h, bool flip_v) noexcept
{
    if (flip_h)
        region.moveLeft(full.width() - region.x() - region.width());
    if (flip_v)
        region.moveTop(full.height() - region.y() - region.height());
    return region;
}

// Pixels of the whole page at `dpi` after the rotation; empty if there are none
// or too many to count.
static QSize
djvuSizeAt(int width, int height, int page_dpi, double dpi,
           int rotation) noexcept
{
    const double scale = dpi / page_dpi;
    double w           = width * scale;
    double h           = height * scale;
    if (rotation == 90 || rotation == 270)
        std::swap(w, h);
    constexpr double MAX_SIDE = 1 << 24;
    if (!(w >= 1.0 && h >= 1.0 && w <= MAX_SIDE && h <= MAX_SIDE))
        return {};
    return {static_cast<int>(w), static_cast<int>(h)};
}

void
Model::clearDjvuPages() noexcept
{
    m_djvu_pages.clear();
}

void
Model::ensureDjvuPageDecoded(int pageno) noexcept
{
    std::lock_guard<std::mutex> lock(m_doc_mutex);
    djvuPage(pageno);
}

Model::DjvuPage
Model::djvuPage(int pageno) noexcept
{
    m_djvu_pages.setCapacity(
        static_cast<size_t>(m_djvu_page_capacity.load()));
    if (const DjvuPage *kept = m_djvu_pages.get(pageno))
        return *kept;

    auto &djvu = DjVuLib::get();
    if (!djvu.ok || !m_ddjvu_doc || !m_ddjvu_ctx)
        return {};

    void *raw = djvu.page_create(m_ddjvu_doc, pageno);
    if (!raw)
        return {};
    DjvuPage page;
    page.page = std::shared_ptr<void>(
        raw, [](void *p) { DjVuLib::get().job_release(p); });

    // Pump until the page is decoded
    while (djvu.job_status(djvu.page_job(raw)) < DJVU_JOB_OK)
    {
        const DjVuMsg *msg = djvu.msg_wait(m_ddjvu_ctx);
        if (!msg)
            return {};
        const bool failed = msg->m_any.tag == DJVU_MSG_ERROR;
        // Also after an error: left in the queue it would fail the next page
        djvu.msg_pop(m_ddjvu_ctx);
        if (failed)
            return {};
    }
    if (djvu.job_status(djvu.page_job(raw)) != DJVU_JOB_OK)
        return {};

    // Before drawDjvuPage() rotates it
    page.dpi    = djvu.page_dpi(raw);
    page.width  = djvu.page_width(raw);
    page.height = djvu.page_height(raw);
    if (page.dpi <= 0 || page.width <= 0 || page.height <= 0)
        return {};

    m_djvu_pages.put(pageno, page);
    return page;
}

QImage
Model::drawDjvuPage(const DjvuPage &page, int rotation, QSize full,
                    const QRect &region) noexcept
{
    if (region.isEmpty() || region.width() > MAX_DJVU_RENDER_PX
        || region.height() > MAX_DJVU_RENDER_PX
        || qint64(region.width()) * region.height() * 4 > MAX_DJVU_BYTES)
        return {};

    auto &djvu = DjVuLib::get();
    // DjVuLibre turns counter-clockwise, `rotation` is clockwise
    int turns = DJVU_ROTATE_0;
    if (rotation == 90)
        turns = DJVU_ROTATE_270;
    else if (rotation == 180)
        turns = DJVU_ROTATE_180;
    else if (rotation == 270)
        turns = DJVU_ROTATE_90;
    djvu.page_setrot(page.page.get(), turns);

    // The masks match QImage::Format_RGB32
    QImage image(region.size(), QImage::Format_RGB32);
    if (image.isNull())
        return {};

    const DjVuRect prect{0, 0, static_cast<unsigned>(full.width()),
                         static_cast<unsigned>(full.height())};
    // DjVuLibre counts y from the bottom of the page
    const DjVuRect rrect{region.x(),
                         full.height() - region.y() - region.height(),
                         static_cast<unsigned>(region.width()),
                         static_cast<unsigned>(region.height())};

    unsigned int masks[3] = {0x00FF0000, 0x0000FF00, 0x000000FF};
    void *fmt             = djvu.fmt_create(DJVU_FMT_RGBMASK32, 3, masks);
    if (!fmt)
        return {};
    djvu.fmt_roworder(fmt, 1); // top-to-bottom
    const int ok = djvu.page_render(
        page.page.get(), DJVU_RENDER_COLOR, &prect, &rrect, fmt,
        static_cast<unsigned long>(image.bytesPerLine()),
        reinterpret_cast<char *>(image.bits()));
    djvu.fmt_release(fmt);
    if (!ok)
        return {};

    // Apply the same page.bg / page.fg tint the MuPDF path applies via
    // fz_tint_pixmap so DjVu pages honour the config colours too. Drop
    // the alpha byte to match the MuPDF path's `>> 8` convention, so
    // identity colours (0x000000FF / 0xFFFFFFFF) short-circuit inside
    // tintQImageRGB.
    tintQImageRGB(image, (m_fg_color >> 8) & 0xFFFFFF,
                  (m_bg_color >> 8) & 0xFFFFFF);

    // DjVu is overwhelmingly used for scanned documents, where the
    // high-contrast stretch does its best work — apply it here too.
    if (m_config.behavior.high_contrast.enabled)
    {
        applyHighContrastQImage(image,
                                m_config.behavior.high_contrast.black_point,
                                m_config.behavior.high_contrast.white_point);
    }
    return image;
}

// Draws the page for a render job. Takes the scale and rotation from the job:
// the view may have changed since. A whole page is kept in the page cache; a
// part of one is drawn again when it is needed, from the decoded page.
Model::PageRenderResult
Model::renderDjvuPage(const RenderJob &job,
                      const std::shared_ptr<RenderCancel> &cancel) noexcept
{
    PageRenderResult result;
    const int pageno   = job.pageno;
    const int rotation = rightAngle(job.rotation);

    QImage image;
    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        const PageCacheEntry *entry = m_page_lru_cache.get(pageno);
        // The cache may hold a picture of another zoom or rotation, stored by
        // a render that was still running when the view changed.
        if (entry && entry->image_dpi == job.zoom
            && entry->image_rotation == rotation)
            image = entry->cached_image;
    }

    if (image.isNull())
    {
        std::lock_guard<std::mutex> lock(m_doc_mutex);

        // Given up on while it waited for another page
        if (m_render_cancelled.load(std::memory_order_acquire)
            || (cancel && cancel->cancelled()))
        {
            result.cancelled = true;
            return result;
        }

        const DjvuPage page = djvuPage(pageno);
        if (!page.page)
            return result;

        const float w_pts = static_cast<float>(page.width) / page.dpi * 72.0f;
        const float h_pts = static_cast<float>(page.height) / page.dpi * 72.0f;
        {
            std::lock_guard<std::mutex> dimlock(m_page_dim_mutex);
            m_page_dim_cache.set(pageno, w_pts, h_pts);
        }

        // job.zoom is zoom * dpi * dpr — same scale logic as the MuPDF path
        const QSize full = djvuSizeAt(page.width, page.height, page.dpi,
                                      job.zoom, rotation);
        if (full.isEmpty())
            return result;

        const QRect region = job.regionToRender(full.width(), full.height());
        if (!region.isEmpty())
        {
            image = drawDjvuPage(
                page, rotation, full,
                unflippedRegion(region, full, job.flip_h, job.flip_v));
            result.partial   = true;
            result.full_size = full;
            result.region    = region;
        }
        else
        {
            image = drawDjvuPage(page, rotation, full, QRect({0, 0}, full));
            if (!image.isNull())
            {
                // The image stands in for the display list of other documents.
                // DjVu has no PDF links or annotations.
                PageCacheEntry entry;
                entry.pageno         = pageno;
                entry.bounds         = {0, 0, w_pts, h_pts};
                entry.cached_image   = image;
                entry.image_dpi      = job.zoom;
                entry.image_rotation = rotation;

                std::lock_guard<std::recursive_mutex> cache(m_page_cache_mutex);
                m_page_lru_cache.put(pageno, std::move(entry));
            }
        }
    }

    if (image.isNull())
        return {};

    if (job.invert_color)
        image.invertPixels();
    image = flippedImage(image, job.flip_h, job.flip_v);

    image.setDotsPerMeterX(static_cast<int>((job.dpi * 1000) / 25.4));
    image.setDotsPerMeterY(static_cast<int>((job.dpi * 1000) / 25.4));
    image.setDevicePixelRatio(job.dpr);
    result.image = std::move(image);
    return result;
}

// renderPtsRegion() for DjVu
QImage
Model::renderDjvuPtsRegion(int pageno, QRectF ptsRect, float targetDPI,
                           const std::shared_ptr<RenderCancel> &cancel) noexcept
{
    const int rotation = rightAngle(m_rotation);
    const bool flip_h  = m_flip_h;
    const bool flip_v  = m_flip_v;

    QImage image;
    {
        std::lock_guard<std::mutex> lock(m_doc_mutex);
        if (cancel && cancel->cancelled())
            return {};

        const DjvuPage page = djvuPage(pageno);
        if (!page.page)
            return {};
        const QSize full = djvuSizeAt(page.width, page.height, page.dpi,
                                      targetDPI, rotation);
        if (full.isEmpty())
            return {};

        QRect region({0, 0}, full);
        if (!ptsRect.isEmpty())
        {
            // Where the rectangle is on the page as shown
            const fz_rect bounds
                = {0, 0, static_cast<float>(page.width) / page.dpi * 72.0f,
                   static_cast<float>(page.height) / page.dpi * 72.0f};
            const fz_matrix ctm = buildRenderTransform(
                bounds, targetDPI, static_cast<float>(rotation), flip_h,
                flip_v);
            const fz_rect all  = fz_transform_rect(bounds, ctm);
            const fz_rect part = fz_transform_rect(
                {float(ptsRect.left()), float(ptsRect.top()),
                 float(ptsRect.right()), float(ptsRect.bottom())},
                ctm);
            const double sx = full.width() / double(all.x1 - all.x0);
            const double sy = full.height() / double(all.y1 - all.y0);
            const QRectF px(QPointF((part.x0 - all.x0) * sx,
                                    (part.y0 - all.y0) * sy),
                            QPointF((part.x1 - all.x0) * sx,
                                    (part.y1 - all.y0) * sy));
            region = px.intersected(QRectF(region)).toRect();
        }
        image = drawDjvuPage(page, rotation, full,
                             unflippedRegion(region, full, flip_h, flip_v));
    }
    if (image.isNull())
        return {};

    if (m_invert_color)
        image.invertPixels();
    image = flippedImage(image, flip_h, flip_v);
    image.setDotsPerMeterX(static_cast<int>((targetDPI * 1000.0f) / 25.4f));
    image.setDotsPerMeterY(static_cast<int>((targetDPI * 1000.0f) / 25.4f));
    return image;
}

void
Model::buildPageCache(int pageno, fz_cookie *cookie) noexcept
{
    if (m_page_lru_cache.has(pageno))
        return;

    if (m_filetype == FileType::DJVU)
        return; // drawn for a render job, see renderDjvuPage()

    PageCacheEntry entry;
    std::vector<CachedLink> links;
    std::vector<CachedAnnotation> annotations;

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

        // Extract links and cache them
        if (m_config.links.enabled && supports_links())
        {
            head = fz_load_links(ctx, page);
            for (fz_link *link = head; link; link = link->next)
            {
                if (!link->uri || !link->uri[0])
                    continue;

                CachedLink cl;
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
                    cl.target_page = loc.page;
                }
                else
                {
                    fz_link_dest dest
                        = fz_resolve_link_dest(ctx, m_doc, link->uri);
                    cl.type         = BrowseLinkItem::LinkType::Location;
                    cl.target_page  = dest.loc.page;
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
                CachedAnnotation ca;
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
    }

    if (!success)
    {
        fz_drop_context(ctx);
        return;
    }

    // Cache the display list and links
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

    // Create bounds rect from cached dimensions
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

    // Create bounds rect from cached dimensions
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
    m_text_cache.remove(pageno);
    forgetUrlLinks(pageno);
}

void
Model::invalidatePageCaches() noexcept
{
    std::lock_guard<std::recursive_mutex> cache_lock(m_page_cache_mutex);
    m_page_lru_cache.clear();
    m_text_cache.clear();
    m_has_text_layer = -1;
    m_stext_page_cache.clear();

    std::lock_guard<std::mutex> lk(m_page_dim_mutex);
    m_page_dim_cache.reset(m_page_count);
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
