// DjVu documents: reading the pages and their text, and drawing them

#include "Config.hpp"
#include "DjVuLib.hpp"
#include "Model.hpp"
#include "PageTransform.hpp"
#include "PixmapPost.hpp"

#include <QImage>
#include <algorithm>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

// The high-contrast tone stretch for the DjVu / QImage render path.
static void
applyHighContrastQImage(QImage &img, int black, int white) noexcept
{
    if (black == 0 && white == 255)
        return;
    unsigned char lut[256];
    pixmap_post::buildHighContrastLUT(lut, black, white);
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

// The inline functions of miniexp.h: the two low bits tell what it is.
bool
mexpIsCons(djvu_miniexp_t e) noexcept
{
    return e && (reinterpret_cast<uintptr_t>(e) & 3) == 0;
}

djvu_miniexp_t
mexpCar(djvu_miniexp_t e) noexcept
{
    return mexpIsCons(e) ? static_cast<djvu_miniexp_t *>(e)[0] : nullptr;
}

djvu_miniexp_t
mexpCdr(djvu_miniexp_t e) noexcept
{
    return mexpIsCons(e) ? static_cast<djvu_miniexp_t *>(e)[1] : nullptr;
}

bool
mexpIsNumber(djvu_miniexp_t e) noexcept
{
    return (reinterpret_cast<uintptr_t>(e) & 3) == 3;
}

bool
mexpIsSymbol(djvu_miniexp_t e) noexcept
{
    return (reinterpret_cast<uintptr_t>(e) & 3) == 2;
}

int
mexpToInt(djvu_miniexp_t e) noexcept
{
    return static_cast<int>(reinterpret_cast<uintptr_t>(e)) >> 2;
}

struct DjvuWord
{
    fz_rect box;
    QList<uint> text;
    bool spaced; // a space goes before it, unless it starts the line
};
using DjvuLine  = std::vector<DjvuWord>;
using DjvuBlock = std::vector<DjvuLine>;

// Collects the hidden text of a page, a tree of (type x0 y0 x1 y1 ...) with
// either the text or smaller zones at the end:
//   (page 0 0 200 100 (line 10 60 90 80 (word 10 60 50 80 "one") ...))
// The types are page, column, region, para, line, word and char, and any of
// them can be left out. `toPage` maps the coordinates of the file.
class DjvuTextReader
{
public:
    DjvuTextReader(const DjVuLib &djvu, const fz_matrix &toPage) noexcept
        : m_djvu(djvu), m_to_page(toPage)
    {
    }

    std::vector<DjvuBlock> read(djvu_miniexp_t page)
    {
        zone(page, 0);
        endBlock();
        return std::move(m_blocks);
    }

private:
    void zone(djvu_miniexp_t e, int depth)
    {
        if (depth > 16 || !mexpIsSymbol(mexpCar(e)))
            return;
        const char *symbol = m_djvu.mexp_to_name(mexpCar(e));
        const QByteArrayView type(symbol ? symbol : "");

        int box[4];
        e = mexpCdr(e);
        for (int &side : box)
        {
            if (!mexpIsNumber(mexpCar(e)))
                return;
            side = mexpToInt(mexpCar(e));
            e    = mexpCdr(e);
        }
        const fz_rect rect = fz_transform_rect(
            {float(std::min(box[0], box[2])), float(std::min(box[1], box[3])),
             float(std::max(box[0], box[2])), float(std::max(box[1], box[3]))},
            m_to_page);

        const bool isChar = type == "char";
        const bool isWord = type == "word";
        const bool isLine = type == "line";
        if (isWord)
            m_new_word = true;
        else if (isLine)
            endLine();
        else if (!isChar)
            endBlock();

        const bool wasInLine = m_in_line;
        m_in_line            = m_in_line || isLine;
        for (; mexpIsCons(e); e = mexpCdr(e))
        {
            const djvu_miniexp_t child = mexpCar(e);
            if (m_djvu.mexp_stringp(child))
                text(QString::fromUtf8(m_djvu.mexp_to_str(child)), rect,
                     isChar || isWord);
            else
                zone(child, depth + 1);
        }
        m_in_line = wasInLine;

        if (isWord)
            m_new_word = true;
        else if (isLine)
            endLine();
        else if (!isChar)
            endBlock();
    }

    void text(const QString &str, const fz_rect &box, bool small)
    {
        if (small)
        {
            word(str.simplified(), box);
            return;
        }
        // The text of a whole line or more, which only has one box: give each
        // of its lines the same part of it.
        static const QRegularExpression lineBreaks(
            QStringLiteral("[\\n\\r\\f\\v]+"));
        QStringList rows;
        for (const QString &row : str.split(lineBreaks))
            if (const QString clean = row.simplified(); !clean.isEmpty())
                rows.push_back(clean);
        const float height = (box.y1 - box.y0) / std::max<int>(1, rows.size());
        for (int i = 0; i < rows.size(); ++i)
        {
            endLine();
            word(rows[i], {box.x0, box.y0 + height * i, box.x1,
                           box.y0 + height * (i + 1)});
            endLine();
        }
    }

    void word(const QString &str, const fz_rect &box)
    {
        if (str.isEmpty())
            return;
        // Words that are not in a line: a new one starts where the next word
        // is not beside the last one.
        if (!m_in_line && !m_line.empty())
        {
            const fz_rect last = m_line.back().box;
            const float shared
                = std::min(last.y1, box.y1) - std::max(last.y0, box.y0);
            if (shared < 0.4f * std::min(last.y1 - last.y0, box.y1 - box.y0))
                endLine();
        }
        m_line.push_back({box, str.toUcs4(), m_new_word});
        m_new_word = false;
    }

    void endLine()
    {
        if (!m_line.empty())
            m_block.push_back(std::move(m_line));
        m_line.clear();
        m_new_word = false;
    }

    void endBlock()
    {
        endLine();
        if (!m_block.empty())
            m_blocks.push_back(std::move(m_block));
        m_block.clear();
    }

    const DjVuLib &m_djvu;
    const fz_matrix m_to_page;
    std::vector<DjvuBlock> m_blocks;
    DjvuBlock m_block;
    DjvuLine m_line;
    bool m_new_word = false;
    bool m_in_line  = false;
};

bool
isCombiningMark(uint c) noexcept
{
    const QChar::Category category = QChar::category(c);
    return category == QChar::Mark_NonSpacing
           || category == QChar::Mark_Enclosing;
}

bool
isRightToLeft(const QList<uint> &text) noexcept
{
    for (const uint c : text)
    {
        const QChar::Direction dir = QChar::direction(c);
        if (dir == QChar::DirR || dir == QChar::DirAL)
            return true;
        if (dir == QChar::DirL)
            return false;
    }
    return false;
}

void
addChar(fz_context *ctx, fz_stext_page *page, fz_stext_line *line, int c,
        bool rtl, const fz_rect &box)
{
    auto *ch   = fz_pool_alloc_struct(ctx, page->pool, fz_stext_char);
    ch->c      = c;
    ch->bidi   = rtl ? 1 : 0;
    ch->argb   = 0xFF000000;
    ch->origin = {rtl ? box.x1 : box.x0, box.y1};
    ch->quad   = fz_quad_from_rect(box);
    ch->size   = box.y1 - box.y0;
    if (line->last_char)
        line->last_char->next = ch;
    else
        line->first_char = ch;
    line->last_char = ch;
}

// Throws MuPDF errors, so nothing in here may need a destructor.
void
addLine(fz_context *ctx, fz_stext_page *page, fz_stext_block *block,
        const DjvuLine &words)
{
    auto *line = fz_pool_alloc_struct(ctx, page->pool, fz_stext_line);
    line->dir  = {1, 0};
    line->bbox = fz_empty_rect;
    line->prev = block->u.t.last_line;
    if (line->prev)
        line->prev->next = line;
    else
        block->u.t.first_line = line;
    block->u.t.last_line = line;

    float tallest = 0, total = 0;
    for (const DjvuWord &word : words)
    {
        line->bbox = fz_union_rect(line->bbox, word.box);
        tallest    = std::max(tallest, word.box.y1 - word.box.y0);
        total += word.box.y1 - word.box.y0;
    }
    // The boxes hug the letters ("on" is lower than "of"). Make them all as
    // high as the line, as in other documents, unless one is far off: a large
    // initial, or a mistake of the text recognition.
    const float height = line->bbox.y1 - line->bbox.y0;
    const bool even    = height <= 2.0f * total / words.size();

    const DjvuWord *last = nullptr;
    for (const DjvuWord &word : words)
    {
        fz_rect box = word.box;
        if (even)
        {
            box.y0 = line->bbox.y0;
            box.y1 = line->bbox.y1;
        }
        const bool rtl = isRightToLeft(word.text);

        if (last && word.spaced)
        {
            fz_rect gap = box;
            if (rtl)
            {
                gap.x0 = std::min(box.x1, last->box.x0);
                gap.x1 = last->box.x0;
            }
            else
            {
                gap.x0 = last->box.x1;
                gap.x1 = std::max(box.x0, last->box.x1);
            }
            addChar(ctx, page, line, ' ', rtl, gap);
        }
        last = &word;

        // The file only has the box of the word: each letter gets the same
        // part of it, and an accent on a letter none.
        int letters = 0;
        for (const uint c : word.text)
            letters += isCombiningMark(c) ? 0 : 1;
        const float width = (box.x1 - box.x0) / std::max(1, letters);
        int done          = 0;
        for (const uint c : word.text)
        {
            const float from = width * done;
            if (!isCombiningMark(c))
                ++done;
            const float to   = width * done;
            const fz_rect at = rtl ? fz_rect{box.x1 - to, box.y0,
                                             box.x1 - from, box.y1}
                                   : fz_rect{box.x0 + from, box.y0,
                                             box.x0 + to, box.y1};
            addChar(ctx, page, line, static_cast<int>(c), rtl, at);
        }
    }
    block->bbox = fz_union_rect(block->bbox, line->bbox);
}
} // namespace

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

// Call with m_doc_mutex held.
Model::PageDimension
Model::djvuPageSize(int pageno) const noexcept
{
    auto &djvu = DjVuLib::get();
    DjVuPageInfo info{};
    if (!djvu.ok || !m_ddjvu_doc
        || djvu.doc_pageinfo(m_ddjvu_doc, pageno, &info) != DJVU_JOB_OK
        || info.dpi <= 0 || info.width <= 0 || info.height <= 0)
        return {};
    return {static_cast<float>(info.width) / info.dpi * 72.0f,
            static_cast<float>(info.height) / info.dpi * 72.0f};
}

fz_stext_page *
Model::buildDjvuStextPage(fz_context *ctx, int pageno) noexcept
{
    std::vector<DjvuBlock> blocks;
    PageDimension size;
    {
        std::lock_guard<std::mutex> lock(m_doc_mutex);
        auto &djvu = DjVuLib::get();
        if (!djvu.ok || !m_ddjvu_doc || !m_ddjvu_ctx)
            return nullptr;

        // The text is in pixels from the bottom left, before the rotation that
        // the file asks for. drawDjvuPage() does not apply that rotation: it
        // stretches the page to the rotated size, and so must this.
        // (doc_pageinfo swaps the sides then, but leaves the rotation out.)
        size = djvuPageSize(pageno);
        DjVuPageInfo info{};
        if (size.width_pts > 0 && djvu.doc_pageinfo_full
            && djvu.doc_pageinfo_full(m_ddjvu_doc, pageno, &info, sizeof(info))
                   == DJVU_JOB_OK
            && info.width > 0 && info.height > 0 && djvu.doc_text && djvu.mexp_stringp
            && djvu.mexp_to_str)
        {
            if (info.rotation & 1)
                std::swap(info.width, info.height);
            const fz_matrix toPage{size.width_pts / info.width,
                                   0,
                                   0,
                                   -size.height_pts / info.height,
                                   0,
                                   size.height_pts};

            djvu_miniexp_t text;
            while ((text = djvu.doc_text(m_ddjvu_doc, pageno, nullptr))
                   == djvu.dummy())
            {
                if (!djvu.msg_wait(m_ddjvu_ctx))
                    break;
                djvu.msg_pop(m_ddjvu_ctx);
            }
            // An error left in the queue would fail the next page that is
            // decoded
            while (djvu.msg_peek(m_ddjvu_ctx))
                djvu.msg_pop(m_ddjvu_ctx);

            // Empty without text, a symbol after an error
            if (mexpIsCons(text))
            {
                blocks = DjvuTextReader(djvu, toPage).read(text);
                djvu.mexp_release(m_ddjvu_doc, text);
            }
        }
    }

    fz_stext_page *page = nullptr;
    fz_var(page);
    fz_try(ctx)
    {
        page = fz_new_stext_page(ctx, {0, 0, size.width_pts, size.height_pts});
        for (const DjvuBlock &lines : blocks)
        {
            auto *block = fz_pool_alloc_struct(ctx, page->pool, fz_stext_block);
            block->type = FZ_STEXT_BLOCK_TEXT;
            block->bbox = fz_empty_rect;
            block->prev = page->last_block;
            if (block->prev)
                block->prev->next = block;
            else
                page->first_block = block;
            page->last_block = block;
            for (const DjvuLine &line : lines)
                addLine(ctx, page, block, line);
        }
    }
    fz_catch(ctx)
    {
        qWarning() << "Failed to build the text of page" << pageno << ":"
                   << fz_caught_message(ctx);
        fz_ignore_error(ctx);
        fz_drop_stext_page(ctx, page);
        page = nullptr;
    }
    return page;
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
    return image;
}

void
Model::applyDjvuColors(QImage &image) const noexcept
{
    if (image.isNull())
        return;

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
        float w_pts = 0.0f;
        float h_pts = 0.0f;
        {
            std::lock_guard<std::mutex> lock(m_doc_mutex);

            // Given up on while it waited for another page
            if (m_render_cancelled.load(std::memory_order_acquire)
                || (cancel && cancel->cancelled()))
            {
                result.cancelled = true;
                return result;
            }

            // Must not outlive the lock: letting go of the page may release it
            // in DjVuLibre
            const DjvuPage page = djvuPage(pageno);
            if (!page.page)
                return result;

            w_pts = static_cast<float>(page.width) / page.dpi * 72.0f;
            h_pts = static_cast<float>(page.height) / page.dpi * 72.0f;
            {
                std::lock_guard<std::mutex> dimlock(m_page_dim_mutex);
                m_page_dim_cache.set(pageno, w_pts, h_pts);
            }

            // job.zoom is zoom * dpi * dpr — same scale logic as the MuPDF path
            const QSize full = djvuSizeAt(page.width, page.height, page.dpi,
                                          job.zoom, rotation);
            if (full.isEmpty())
                return result;

            const QRect region
                = job.regionToRender(full.width(), full.height());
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
            }
        }

        // Without the lock, so that other pages and the text can be read
        applyDjvuColors(image);

        if (!image.isNull() && !result.partial)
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

    applyDjvuColors(image);

    if (m_invert_color)
        image.invertPixels();
    image = flippedImage(image, flip_h, flip_v);
    image.setDotsPerMeterX(static_cast<int>((targetDPI * 1000.0f) / 25.4f));
    image.setDotsPerMeterY(static_cast<int>((targetDPI * 1000.0f) / 25.4f));
    return image;
}

// renderPageForPrint() for DjVu
QImage
Model::renderDjvuPageForPrint(
    int pageno, float dpi, bool grayscale,
    const std::shared_ptr<RenderCancel> &cancel,
    const QSizeF &paperPts) noexcept
{
    QImage image;
    {
        std::lock_guard<std::mutex> lock(m_doc_mutex);
        // Given up on while it waited for another page
        if (m_render_cancelled.load(std::memory_order_acquire)
            || (cancel && cancel->cancelled()))
            return {};

        const DjvuPage page = djvuPage(pageno);
        if (!page.page)
            return {};

        // Many scans are smaller than the paper, and have more detail than
        // `dpi` at their own size.
        const QSizeF pagePts(page.width * 72.0 / page.dpi,
                             page.height * 72.0 / page.dpi);
        dpi *= static_cast<float>(printScale(pagePts, paperPts));

        // More than the resolution of the scan adds nothing, and a file that
        // gives a much too low one would ask for an enormous image.
        dpi = std::min(dpi, static_cast<float>(page.dpi));
        const QSize full
            = djvuSizeAt(page.width, page.height, page.dpi, dpi, 0);
        if (!printSizeAllowed(full.width(), full.height(), 4))
            return {};
        image = drawDjvuPage(page, 0, full, QRect({0, 0}, full));
    }
    if (image.isNull())
        return {};

    if (grayscale)
        image = image.convertToFormat(QImage::Format_Grayscale8);
    image.setDotsPerMeterX(static_cast<int>(dpi * 1000.0f / 25.4f));
    image.setDotsPerMeterY(static_cast<int>(dpi * 1000.0f / 25.4f));
    return image;
}
