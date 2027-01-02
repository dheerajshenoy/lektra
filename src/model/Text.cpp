#include "Config.hpp"
#include "Model.hpp"
#include "PageTransform.hpp"
#include "TextSelection.hpp"
#include "utils.hpp"

#include <QThreadPool>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <chrono>
#include <limits>
#include <qregularexpression.h>
#include <thread>

// Helper: compute signed distance along a direction from origin to point
static float
linedist_sel(const fz_point &origin, const fz_point &dir, const fz_point &q)
{
    return dir.x * (q.x - origin.x) + dir.y * (q.y - origin.y);
}

// Helper: count characters in a line
static int
line_length(fz_stext_line *line)
{
    int n = 0;
    for (fz_stext_char *ch = line->first_char; ch; ch = ch->next)
        ++n;
    return n;
}

// Helper: get largest character size in a line
static float
largest_size_in_line(fz_stext_line *line)
{
    float size = 0;
    for (fz_stext_char *ch = line->first_char; ch; ch = ch->next)
        if (ch->size > size)
            size = ch->size;
    return size;
}

// Helper: find the closest character index within a line to point q
static int
find_closest_in_line(fz_stext_line *line, int idx, fz_point q)
{
    float closest_dist = 1e30f;
    int closest_idx    = idx;

    const float hsize = largest_size_in_line(line) / 2;
    const fz_point vdir{-line->dir.y, line->dir.x};
    const fz_point hdir = line->dir;

    // Compute mid-line from quads
    const fz_point p1{
        (line->first_char->quad.ll.x + line->first_char->quad.ul.x) / 2,
        (line->first_char->quad.ll.y + line->first_char->quad.ul.y) / 2};

    // Signed distance perpendicular mid-line (positive is below)
    const float vd = linedist_sel(p1, vdir, q);
    if (vd < -hsize)
        return idx;
    if (vd > hsize)
        return idx + line_length(line);

    for (fz_stext_char *ch = line->first_char; ch; ch = ch->next)
    {
        float d1, d2;
        if (ch->bidi & 1)
        {
            d1 = std::abs(linedist_sel(ch->quad.lr, hdir, q));
            d2 = std::abs(linedist_sel(ch->quad.ll, hdir, q));
        }
        else
        {
            d1 = std::abs(linedist_sel(ch->quad.ll, hdir, q));
            d2 = std::abs(linedist_sel(ch->quad.lr, hdir, q));
        }

        if (d1 < closest_dist)
        {
            closest_dist = d1;
            closest_idx  = idx;
        }

        if (d2 < closest_dist)
        {
            closest_dist = d2;
            closest_idx  = idx + 1;
        }

        ++idx;
    }

    return closest_idx;
}

// Helper: how far the lines of each text block reach to the left and right, for
// telling which line a point beside or below the text belongs to. A short last
// paragraph reaches as far as the wider text it stands under (or over), but not
// into the column next to it.
static std::vector<std::pair<float, float>>
block_extents(fz_stext_page *page)
{
    std::vector<fz_rect> boxes;
    for (fz_stext_block *block = page->first_block; block; block = block->next)
        if (block->type == FZ_STEXT_BLOCK_TEXT)
            boxes.push_back(block->bbox);

    constexpr int reach = 5; // blocks to look at in each direction
    const int count     = static_cast<int>(boxes.size());
    std::vector<std::pair<float, float>> extents;
    extents.reserve(boxes.size());
    for (int i = 0; i < count; ++i)
    {
        const fz_rect &box = boxes[i];
        float left         = box.x0;
        float right        = box.x1;
        for (const int step : {-1, 1})
        {
            for (int j = i + step;
                 j >= 0 && j < count && std::abs(j - i) <= reach; j += step)
            {
                const fz_rect &other = boxes[j];
                // Another column
                if (other.x1 <= box.x0 || other.x0 >= box.x1)
                    break;
                left  = std::min(left, other.x0);
                right = std::max(right, other.x1);
                if (other.x0 <= box.x0 && other.x1 > box.x1)
                    break; // the wider text
            }
        }

        if (left < box.x0 || right > box.x1)
        {
            for (const fz_rect &other : boxes)
            {
                if (other.y1 <= box.y0 || other.y0 >= box.y1)
                    continue;
                if (other.x0 >= box.x1)
                    right = std::min(right, other.x0);
                else if (other.x1 <= box.x0)
                    left = std::max(left, other.x1);
            }
        }
        extents.emplace_back(left, right);
    }
    return extents;
}

// Helper: find the closest character index in the page to point q
// This is column-aware because it considers both horizontal and vertical
// distance to find the geometrically closest line
static int
find_closest_in_page(fz_stext_page *page, fz_point q)
{
    fz_stext_line *closest_line = nullptr;
    int closest_idx             = 0;
    float closest_dist          = 1e30f;
    int idx                     = 0;
    const auto extents          = block_extents(page);
    size_t block_no             = 0;

    for (fz_stext_block *block = page->first_block; block; block = block->next)
    {
        if (block->type != FZ_STEXT_BLOCK_TEXT)
            continue;
        const auto [left, right] = extents[block_no++];

        for (fz_stext_line *line = block->u.t.first_line; line;
             line                = line->next)
        {
            if (!line->first_char)
                continue;

            const float hsize   = largest_size_in_line(line) / 2;
            const fz_point hdir = line->dir;
            const fz_point vdir{-line->dir.y, line->dir.x};

            // Compute mid-line from quads
            const fz_point p1{
                (line->first_char->quad.ll.x + line->first_char->quad.ul.x) / 2,
                (line->first_char->quad.ll.y + line->first_char->quad.ul.y)
                    / 2};
            const fz_point p2{
                (line->last_char->quad.lr.x + line->last_char->quad.ur.x) / 2,
                (line->last_char->quad.lr.y + line->last_char->quad.ur.y) / 2};

            // Signed distance perpendicular to mid-line (positive is below)
            const float vdist = linedist_sel(p1, vdir, q);

            // Signed distance tangent to mid-line from end points
            const float hdist1 = linedist_sel(p1, hdir, q);
            const float hdist2 = linedist_sel(p2, hdir, q);

            // Within the line itself (horizontally between endpoints)
            if (vdist >= -hsize && vdist <= hsize
                && (hdist1 > 0) != (hdist2 > 0))
            {
                // Perfect match - point is directly on this line
                closest_dist = 0;
                closest_line = line;
                closest_idx  = idx;
            }
            else
            {
                // Vertical distance from mid-line
                const float avdist = std::abs(vdist);

                // Horizontal distance from closest end-point (0 if within line)
                float ahdist = 0;
                if ((hdist1 > 0) == (hdist2 > 0))
                {
                    // Point is outside the horizontal extent of the line
                    ahdist = std::min(std::abs(hdist1), std::abs(hdist2));
                }

                // Compute combined distance metric
                // Use Euclidean-like distance but weight vertical distance
                // less when we're within the vertical band of the line.
                // This ensures that when cursor is at the same Y-level as
                // lines in different columns, we strongly prefer the
                // horizontally closer column.
                float dist;
                if (avdist < hsize)
                {
                    // Within vertical band - horizontal distance dominates
                    // Small vertical component prevents jumping between
                    // adjacent lines in same column
                    dist = ahdist + avdist * 0.1f;
                }
                else
                {
                    // A short line is not further away than a long one: go
                    // by the width of the text it belongs to
                    if (line->dir.x > 0.99f)
                        ahdist = std::max({0.0f, left - q.x, q.x - right});

                    // Outside vertical band - use weighted Euclidean distance
                    // Weight horizontal distance more to prefer staying in
                    // the same column
                    dist = std::sqrt(avdist * avdist + ahdist * ahdist * 4.0f);
                }

                if (dist < closest_dist)
                {
                    closest_dist = dist;
                    closest_line = line;
                    closest_idx  = idx;
                }
            }

            idx += line_length(line);
        }
    }

    if (closest_line)
        return find_closest_in_line(closest_line, closest_idx, q);

    return 0;
}

// Check if two points are approximately the same
static bool
same_point(const fz_point &a, const fz_point &b)
{
    return std::abs(a.x - b.x) < 0.1f && std::abs(a.y - b.y) < 0.1f;
}

// Check if a point is near another within the given fuzz values
static bool
is_near(float hfuzz, float vfuzz, const fz_point &hdir, const fz_point &end,
        const fz_point &p1, const fz_point &p2)
{
    const fz_point vdir{-hdir.y, hdir.x};
    const float v  = std::abs(linedist_sel(end, vdir, p1));
    const float d1 = std::abs(linedist_sel(end, hdir, p1));
    const float d2 = std::abs(linedist_sel(end, hdir, p2));
    return (v < vfuzz && d1 < hfuzz && d1 < d2);
}

// Helper: the characters [start, end) between two points. Works with the index
// of the characters, which properly handles multi-column layouts.
static std::pair<int, int>
selection_range(fz_stext_page *page, std::optional<fz_point> a,
                std::optional<fz_point> b)
{
    int start = a ? find_closest_in_page(page, *a) : 0;
    int end   = 0;
    if (b)
        end = find_closest_in_page(page, *b);
    else
        for (fz_stext_block *block = page->first_block; block;
             block                 = block->next)
            if (block->type == FZ_STEXT_BLOCK_TEXT)
                for (fz_stext_line *line = block->u.t.first_line; line;
                     line                = line->next)
                    end += line_length(line);

    if (start > end)
        std::swap(start, end);
    return {start, end};
}

std::string
copy_selection(fz_stext_page *stext_page, std::optional<fz_point> a,
               std::optional<fz_point> b)
{
    std::string text;
    const auto [start, end] = selection_range(stext_page, a, b);
    if (start == end)
        return text;

    int idx = 0;
    for (fz_stext_block *block = stext_page->first_block; block;
         block                 = block->next)
    {
        if (block->type != FZ_STEXT_BLOCK_TEXT)
            continue;

        for (fz_stext_line *line = block->u.t.first_line; line;
             line                = line->next)
        {
            for (fz_stext_char *ch = line->first_char; ch; ch = ch->next)
            {
                if (idx >= start)
                {
                    char utf8[FZ_UTFMAX];
                    const int c = ch->c < 32 ? FZ_REPLACEMENT_CHARACTER : ch->c;
                    text.append(utf8, fz_runetochar(utf8, c));
                }
                if (++idx == end)
                    return text;
            }
            if (idx > start)
                text += '\n';
        }
    }
    return text;
}

std::vector<fz_quad>
highlight_selection(fz_stext_page *stext_page, std::optional<fz_point> a,
                    std::optional<fz_point> b)
{
    std::vector<fz_quad> quads;

    const auto [start, end] = selection_range(stext_page, a, b);
    if (start == end)
        return quads;

    // Enumerate characters between start and end, collecting quads
    int idx     = 0;
    bool inside = false;

    // Fuzz values for merging adjacent quads
    constexpr float hfuzz = 0.5f;
    constexpr float vfuzz = 0.1f;

    for (fz_stext_block *block = stext_page->first_block; block;
         block                 = block->next)
    {
        if (block->type != FZ_STEXT_BLOCK_TEXT)
            continue;

        for (fz_stext_line *line = block->u.t.first_line; line;
             line                = line->next)
        {
            for (fz_stext_char *ch = line->first_char; ch; ch = ch->next)
            {
                if (!inside && idx == start)
                    inside = true;

                if (inside)
                {
                    // Skip zero-extent quads
                    if (!same_point(ch->quad.ll, ch->quad.lr))
                    {
                        const float char_vfuzz = vfuzz * ch->size;
                        const float char_hfuzz = hfuzz * ch->size;

                        // Try to merge with the previous quad
                        if (!quads.empty())
                        {
                            fz_quad &prev = quads.back();
                            if (is_near(char_hfuzz, char_vfuzz, line->dir,
                                        prev.lr, ch->quad.ll, ch->quad.lr)
                                && is_near(char_hfuzz, char_vfuzz, line->dir,
                                           prev.ur, ch->quad.ul, ch->quad.ur))
                            {
                                // Merge by extending the previous quad
                                prev.ur = ch->quad.ur;
                                prev.lr = ch->quad.lr;
                                ++idx;
                                if (idx == end)
                                    return quads;
                                continue;
                            }
                        }

                        quads.push_back(ch->quad);
                    }
                }

                ++idx;
                if (idx == end)
                    return quads;
            }
        }
    }

    return quads;
}

// Helper: an end of a selection, from view to page space
static std::optional<fz_point>
selectionEnd(const std::optional<QPointF> &pos, const fz_matrix &dev_to_page)
{
    if (!pos)
        return std::nullopt;
    return fz_transform_point({float(pos->x()), float(pos->y())}, dev_to_page);
}

std::vector<QPolygonF>
Model::computeTextSelectionQuad(int pageno, std::optional<QPointF> devStart,
                                std::optional<QPointF> devEnd) noexcept
{
    if (m_is_image)
        return {};

    std::vector<QPolygonF> out;
    std::vector<fz_quad> hits;
    const float scale = logicalScale();

    fz_rect page_bounds;
    fz_matrix page_to_dev;

    fz_stext_page *stext_page = nullptr;
    fz_var(stext_page);
    fz_var(hits);
    fz_var(page_to_dev);
    fz_try(m_ctx)
    {
        stext_page = get_or_build_stext_page(m_ctx, pageno);
        if (!stext_page)
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to build text page");

        page_bounds = pageBoundsPts(m_ctx, pageno);
        page_to_dev = buildPageToDevMatrix(page_bounds, scale, m_rotation,
                                           m_flip_h, m_flip_v);

        const fz_matrix dev_to_page = fz_invert_matrix(page_to_dev);

        hits = highlight_selection(stext_page,
                                   selectionEnd(devStart, dev_to_page),
                                   selectionEnd(devEnd, dev_to_page));
    }
    fz_always(m_ctx)
    {
        fz_drop_stext_page(m_ctx, stext_page);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "Selection failed:" << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
        return out;
    }

    out.reserve(hits.size());

    for (const fz_quad &q : hits)
    {
        auto toDev = [&](const fz_point &p0) -> QPointF
        {
            const fz_point p = fz_transform_point(p0, page_to_dev);
            return {p.x, p.y};
        };

        QPolygonF poly;
        poly.reserve(4);
        poly << toDev(q.ll) << toDev(q.lr) << toDev(q.ur) << toDev(q.ul);
        out.push_back(std::move(poly));
    }

    return out;
}

QString
Model::get_selected_text(int pageno, std::optional<QPointF> start,
                         std::optional<QPointF> end, bool formatted) noexcept
{
    std::string result;
    const float scale = logicalScale();

    fz_stext_page *stext_page = nullptr;
    fz_var(stext_page);
    fz_var(result);
    fz_try(m_ctx)
    {
        const fz_rect bounds = pageBoundsPts(m_ctx, pageno);

        auto page_to_dev = buildPageToDevMatrix(bounds, scale, m_rotation,
                                                m_flip_h, m_flip_v);

        const fz_matrix dev_to_page = fz_invert_matrix(page_to_dev);

        stext_page = get_or_build_stext_page(m_ctx, pageno);
        if (!stext_page)
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to build text page");

        result = copy_selection(stext_page, selectionEnd(start, dev_to_page),
                                selectionEnd(end, dev_to_page));
        if (!formatted)
            clean_pdf_text(result);
    }
    fz_always(m_ctx)
    {
        fz_drop_stext_page(m_ctx, stext_page);
    }
    fz_catch(m_ctx)
    {
        fz_ignore_error(m_ctx);
        qWarning() << "Failed to copy selection text";
    }

    return QString::fromStdString(result);
}

std::vector<QPolygonF>
Model::selectAtHelper(int pageno, fz_point pt, int snapMode) noexcept
{
    std::vector<QPolygonF> out;
    if (m_is_image)
        return out;

    std::vector<fz_quad> hits;
    const float scale = logicalScale();
    fz_matrix page_to_dev = fz_identity;
    fz_var(page_to_dev);

    fz_stext_page *stext_page = nullptr;
    fz_var(stext_page);
    fz_var(hits);
    fz_try(m_ctx)
    {
        page_to_dev = buildPageToDevMatrix(pageBoundsPts(m_ctx, pageno), scale,
                                           m_rotation, m_flip_h, m_flip_v);
        const fz_matrix dev_to_page = fz_invert_matrix(page_to_dev);

        fz_point a = fz_transform_point(pt, dev_to_page);
        fz_point b = a;

        stext_page = get_or_build_stext_page(m_ctx, pageno);
        if (!stext_page)
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "Failed to load stext page");

        const fz_quad ends
            = fz_snap_selection(m_ctx, stext_page, &a, &b, snapMode);
        if (m_filetype == FileType::DJVU)
        {
            // a and b are at the bottom of the text, where the lines of
            // scanned pages overlap: stay in the middle of this one.
            a = {(ends.ll.x + ends.ul.x) / 2, (ends.ll.y + ends.ul.y) / 2};
            b = {(ends.lr.x + ends.ur.x) / 2, (ends.lr.y + ends.ur.y) / 2};
        }
        hits = highlight_selection(stext_page, a, b);
    }
    fz_always(m_ctx)
    {
        fz_drop_stext_page(m_ctx, stext_page);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "Selection failed:" << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
        return out;
    }

    out.reserve(hits.size());
    auto toDev = [&](const fz_point &p0) -> QPointF
    {
        const fz_point p = fz_transform_point(p0, page_to_dev);
        return QPointF(p.x, p.y);
    };

    for (const fz_quad &q : hits)
    {
        QPolygonF poly;
        poly.reserve(4);
        poly << toDev(q.ll) << toDev(q.lr) << toDev(q.ur) << toDev(q.ul);
        out.push_back(std::move(poly));
    }

    return out;
}

bool
Model::hasTextAt(int pageno, QPointF logicalPt) noexcept
{
    if (m_is_image)
        return false;

    bool found                = false;
    fz_stext_page *stext_page = nullptr;
    fz_var(found);
    fz_var(stext_page);
    fz_try(m_ctx)
    {
        const fz_point pt = fz_transform_point(
            {float(logicalPt.x()), float(logicalPt.y())},
            buildPageTransforms(pageno).second);

        stext_page = get_or_build_stext_page(m_ctx, pageno);
        for (fz_stext_block *block = stext_page ? stext_page->first_block
                                                : nullptr;
             block && !found; block = block->next)
        {
            if (block->type != FZ_STEXT_BLOCK_TEXT)
                continue;

            for (fz_stext_line *line = block->u.t.first_line; line && !found;
                 line                = line->next)
            {
                // Half a line around it, so that the gaps between the lines
                // of a paragraph belong to the text too
                const fz_rect &box = line->bbox;
                const float margin
                    = std::min(box.x1 - box.x0, box.y1 - box.y0) / 2;
                if (!fz_is_point_inside_rect(pt, fz_expand_rect(box, margin)))
                    continue;

                // The box of slanted text, like a watermark, is mostly empty
                const bool slanted = std::abs(line->dir.x) > 0.02f
                                     && std::abs(line->dir.y) > 0.02f;
                for (fz_stext_char *ch = line->first_char; ch && !found;
                     ch                = ch->next)
                    found = !QChar::isSpace(static_cast<char32_t>(ch->c))
                            && (!slanted
                                || fz_is_point_inside_quad(pt, ch->quad));
            }
        }
    }
    fz_always(m_ctx)
    {
        fz_drop_stext_page(m_ctx, stext_page);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "hasTextAt() failed:" << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
    }
    return found;
}

std::vector<QPolygonF>
Model::selectWordAt(int pageno, fz_point pt) noexcept
{
    return selectAtHelper(pageno, pt, FZ_SELECT_WORDS);
}

std::vector<QPolygonF>
Model::selectLineAt(int pageno, fz_point pt) noexcept
{
    return selectAtHelper(pageno, pt, FZ_SELECT_LINES);
}

std::vector<QPolygonF>
Model::selectParagraphAt(int pageno, fz_point pt) noexcept
{
    std::vector<QPolygonF> out;
    if (m_is_image)
        return out;

    const float scale = logicalScale();

    fz_stext_page *stext_page = nullptr;
    fz_var(stext_page);
    fz_try(m_ctx)
    {
        const fz_rect bounds  = pageBoundsPts(m_ctx, pageno);
        fz_matrix page_to_dev = buildPageToDevMatrix(bounds, scale, m_rotation,
                                                     m_flip_h, m_flip_v);
        const fz_matrix dev_to_page = fz_invert_matrix(page_to_dev);
        fz_point page_pt            = fz_transform_point(pt, dev_to_page);
        stext_page                  = get_or_build_stext_page(m_ctx, pageno);
        if (!stext_page)
            fz_throw(m_ctx, FZ_ERROR_GENERIC, "failed to load stext page");

        for (fz_stext_block *block = stext_page->first_block; block;
             block                 = block->next)
        {
            if (block->type != FZ_STEXT_BLOCK_TEXT)
                continue;

            if (page_pt.x >= block->bbox.x0 && page_pt.x <= block->bbox.x1
                && page_pt.y >= block->bbox.y0 && page_pt.y <= block->bbox.y1)
            {
                fz_point blockStart = {block->bbox.x0, block->bbox.y0};
                fz_point blockEnd   = {block->bbox.x1, block->bbox.y1};

                const std::vector<fz_quad> hits
                    = highlight_selection(stext_page, blockStart, blockEnd);

                auto toDev = [&](const fz_point &p0) -> QPointF
                {
                    const fz_point p = fz_transform_point(p0, page_to_dev);
                    return QPointF(p.x, p.y);
                };

                out.reserve(hits.size());
                for (const fz_quad &q : hits)
                {
                    QPolygonF poly;
                    poly.reserve(4);
                    poly << toDev(q.ll) << toDev(q.lr) << toDev(q.ur)
                         << toDev(q.ul);
                    out.push_back(std::move(poly));
                }

                break;
            }
        }
    }
    fz_always(m_ctx)
    {
        fz_drop_stext_page(m_ctx, stext_page);
    }
    fz_catch(m_ctx)
    {
        fz_ignore_error(m_ctx);
        qWarning() << "Quadruple-click paragraph selection failed";
    }

    return out;
}

void
Model::searchCancel() noexcept
{
    if (m_search_future.isRunning())
    {
        m_search_cancelled.store(true);
        m_search_future.cancel();
        m_search_future.waitForFinished();
    }
}

void
Model::search(const QString &term, qint64 id, bool caseSensitive, int pageFrom,
              bool use_regex, int pageTo) noexcept
{
    if (m_search_future.isRunning())
    {
        m_search_cancelled.store(true);
        m_search_future.cancel();
        m_search_future.waitForFinished();
    }
    m_search_cancelled.store(false);

    // Copy everything the lambda needs — no 'this' access in the thread

    m_search_future = QtConcurrent::run(
        [this, id, pageFrom, pageTo, page_count = m_page_count,
         progressive = m_config.search.progressive, use_regex, term,
         caseSensitive]() mutable
    {
        if (m_search_cancelled.load())
            return;

        if (term.isEmpty())
        {
            if (!m_search_cancelled.load())
                emit searchResultsReady({}, id);
            return;
        }

        QRegularExpression re;
        if (use_regex)
        {
            QRegularExpression::PatternOptions opts
                = QRegularExpression::UseUnicodePropertiesOption;
            if (!caseSensitive)
                opts |= QRegularExpression::CaseInsensitiveOption;
            re = QRegularExpression(term, opts);
            if (!re.isValid())
                return;
            re.optimize();
        }

        constexpr int BATCH = 64;
        QMap<int, std::vector<SearchHit>> results;
        int total = 0;

        if (pageFrom == -1)
            pageFrom = 0;
        const int stop_at
            = (pageTo < 0) ? page_count : std::min(pageTo + 1, page_count);
        for (int batch_start = pageFrom;
             batch_start < stop_at && !m_search_cancelled.load();
             batch_start += BATCH)
        {
            const int batch_end = std::min(batch_start + BATCH, stop_at);

            // Hand the text to the workers instead of letting them look it up
            // in the text cache, where it may be gone again by then.
            QList<PageText> batchList;
            batchList.reserve(batch_end - batch_start);
            for (int p = batch_start; p < batch_end; ++p)
            {
                if (m_search_cancelled.load())
                    return;
                batchList.push_back({p, textCharsForPage(p)});
            }

            auto future
                = QtConcurrent::mapped(batchList, [this, use_regex, re, term,
                                                   caseSensitive](
                                                      const PageText &page)
            {
                if (m_search_cancelled.load())
                    return std::vector<SearchHit>{};
                return use_regex ? searchHelperRegex(page.pageno, page.chars, re)
                                 : searchHelper(page.pageno, page.chars, term,
                                                caseSensitive);
            });

            // The pages are searched in the same pool that runs this task. Give
            // up this thread's place while it sleeps, or they could never
            // start when the pool is full. Cancelling makes them return early.
            QThreadPool *pool = QThreadPool::globalInstance();
            pool->releaseThread();
            future.waitForFinished();
            pool->reserveThread();

            if (m_search_cancelled.load())
                return;

            QMap<int, std::vector<SearchHit>> batchResults;
            for (int i = 0; i < batchList.size(); ++i)
            {
                auto hits = future.resultAt(i);
                if (!hits.empty())
                {
                    total += static_cast<int>(hits.size());
                    batchResults[batchList[i].pageno] = std::move(hits);
                }
            }

            for (auto it = batchResults.cbegin(); it != batchResults.cend();
                 ++it)
                results.insert(it.key(), it.value());

            if (m_search_cancelled.load())
                return;

            if (progressive && !batchResults.isEmpty())
            {
                emit searchPartialResultsReady(batchResults, id);
            }
        }

        if (m_search_cancelled.load())
            return;

        m_search_match_count = total;
        emit searchResultsReady(results, id);
    });
    trackWork(m_search_future);
}

void
Model::searchInPage(const int pageno, const QString &term, qint64 id,
                    bool caseSensitive) noexcept
{
    trackWork(QtConcurrent::run(
        [this, id, pageno, term, caseSensitive](QPromise<void> &promise)
    {
        QMap<int, std::vector<Model::SearchHit>> results;
        m_search_match_count = 0;

        if (term.isEmpty() || pageno < 0 || pageno >= m_page_count)
        {
            emit searchResultsReady(results, id);
            return;
        }

        auto hits = searchHelper(pageno, textCharsForPage(pageno), term,
                                 caseSensitive);
        if (promise.isCanceled())
            return;
        if (!hits.empty())
        {
            m_search_match_count += hits.size();
            results[pageno] = std::move(hits);
        }
        emit searchResultsReady(results, id);
    }));
}

// Adds the match from character `first` to `last`, with a box for each line. The
// text has a '\n' after every line.
void
Model::addSearchHit(std::vector<SearchHit> &hits, int pageno,
                    const std::vector<CachedTextChar> &text, int first,
                    int last) noexcept
{
    std::vector<fz_quad> lines;
    fz_rect line = fz_empty_rect;
    for (int i = first; i <= last + 1; ++i)
    {
        if (i > last || text[i].rune == U'\n')
        {
            if (!fz_is_empty_rect(line))
                lines.push_back(fz_quad_from_rect(line));
            line = fz_empty_rect;
        }
        else if (!fz_is_empty_quad(text[i].quad))
            line = fz_union_rect(line, fz_rect_from_quad(text[i].quad));
    }
    if (lines.empty())
        return;

    hits.push_back({pageno, lines.front(), first,
                    std::vector<fz_quad>(lines.begin() + 1, lines.end()),
                    last});
}

static inline uint
foldRune(uint32_t rune) noexcept
{
    if (rune < 128)
        return (rune >= 'A' && rune <= 'Z') ? (rune + 32) : rune;
    return static_cast<uint>(fz_tolower(static_cast<int>(rune)));
}

std::vector<Model::SearchHit>
Model::searchHelper(int pageno, const std::vector<CachedTextChar> &text,
                    const QString &term, bool caseSensitive) noexcept
{
    std::vector<SearchHit> results;
    if (term.isEmpty())
        return results;

    // The page has whole characters, not UTF-16 halves
    QList<uint> pattern = term.toUcs4();

    const int n = static_cast<int>(text.size());
    const int m = static_cast<int>(pattern.size());

    if (m <= 0 || n < m)
        return results;

    // Linear scan beats skip-table searches (e.g. BMH) here because
    // CachedTextChar is 36 bytes: skipping defeats sequential prefetching and
    // adds a loop-carried skip-table dependency.
    if (caseSensitive)
    {
        const uint p0 = pattern[0];
        for (int i = 0; i <= n - m; ++i)
        {
            if (text[i].rune != p0)
                continue;
            bool match = true;
            for (int j = 1; j < m; ++j)
            {
                if (text[i + j].rune != pattern[j])
                {
                    match = false;
                    break;
                }
            }
            if (match)
                addSearchHit(results, pageno, text, i, i + m - 1);
        }
        return results;
    }

    for (uint &cp : pattern)
        cp = foldRune(cp);

    const uint p0 = pattern[0];
    for (int i = 0; i <= n - m; ++i)
    {
        if (foldRune(text[i].rune) != p0)
            continue;
        bool match = true;
        for (int j = 1; j < m; ++j)
        {
            if (foldRune(text[i + j].rune) != pattern[j])
            {
                match = false;
                break;
            }
        }
        if (match)
            addSearchHit(results, pageno, text, i, i + m - 1);
    }

    return results;
}

// Adds a character without making a string of it first. The byte order mark is
// invisible and left out, as it would keep a word from matching.
static void
appendRune(QString &text, uint32_t rune)
{
    if (rune == 0xFEFF)
        return;
    for (const char16_t unit : QChar::fromUcs4(rune))
        text.append(QChar(unit));
}

std::vector<Model::SearchHit>
Model::searchHelperRegex(int pageno, const std::vector<CachedTextChar> &text,
                         const QRegularExpression &re) noexcept
{
    std::vector<SearchHit> results;

    const int n = static_cast<int>(text.size());

    // Build flat string + position map
    QString flat;
    flat.reserve(n);
    std::vector<int> strToChar;
    strToChar.reserve(n);

    for (int i = 0; i < n; ++i)
    {
        appendRune(flat, text[i].rune);
        strToChar.resize(static_cast<size_t>(flat.size()), i);
    }

    // Match and map back to quads
    auto it = re.globalMatch(flat);
    while (it.hasNext())
    {
        const QRegularExpressionMatch match = it.next();
        const int strStart                  = match.capturedStart();
        const int strEnd                    = match.capturedEnd() - 1;

        // An empty match ("x*") has nothing to show, and ends before it starts
        if (strStart < 0 || strEnd < strStart
            || strEnd >= static_cast<int>(strToChar.size()))
            continue;

        const int charStart = strToChar[strStart];
        const int charEnd   = strToChar[strEnd];

        addSearchHit(results, pageno, text, charStart, charEnd);
    }

    return results;
}

QFuture<std::vector<Model::GrepHit>>
Model::grepAsync(const QString &pattern, bool caseSensitive) noexcept
{
    auto future = QtConcurrent::run(
        [this, pattern, caseSensitive](QPromise<std::vector<GrepHit>> &promise)
    {
        promise.addResult(grep(pattern, caseSensitive, [&promise]
        { return promise.isCanceled(); }));
    });
    trackWork(QFuture<void>(future));
    return future;
}

std::vector<Model::GrepHit>
Model::grep(const QString &pattern, bool caseSensitive,
            const std::function<bool()> &cancelled) noexcept
{
    std::vector<GrepHit> hits;
    if (pattern.isEmpty() || !supports_text_search())
        return hits;

    QRegularExpression::PatternOptions opts
        = QRegularExpression::UseUnicodePropertiesOption;
    if (!caseSensitive)
        opts |= QRegularExpression::CaseInsensitiveOption;
    QRegularExpression re(pattern, opts);
    if (!re.isValid())
        return hits;
    re.optimize();

    // Kept from line to line, so that their memory is used again. One thread is
    // faster than several here: extracting text is one page at a time anyway,
    // and matching with a shared expression in parallel is slower.
    QString line;
    std::vector<int> lineChars; // index in the text of each QChar of `line`

    const int pages = numPages();
    for (int pageno = 0; pageno < pages; ++pageno)
    {
        if (cancelled && cancelled())
            return hits;

        const PageChars text = textCharsForPage(pageno);

        // The cache puts a '\n' after every line of the page
        line.resize(0);
        lineChars.clear();
        for (int i = 0; i <= static_cast<int>(text.size()); ++i)
        {
            const bool end
                = i == static_cast<int>(text.size()) || text[i].rune == U'\n';
            if (!end)
            {
                appendRune(line, text[i].rune);
                lineChars.resize(static_cast<size_t>(line.size()), i);
                continue;
            }

            // (Gone before the line is cleared, which would copy it otherwise.)
            if (const QRegularExpressionMatch m = re.match(line); m.hasMatch())
            {
                // Mark the matched part, or the whole line for an empty match
                int from     = m.capturedLength() > 0 ? m.capturedStart() : 0;
                int to       = m.capturedLength() > 0 ? m.capturedEnd() - 1
                                                      : int(line.size()) - 1;
                fz_rect bbox = fz_empty_rect;
                for (int k = from; k <= to && k < int(lineChars.size()); ++k)
                    if (!fz_is_empty_quad(text[lineChars[k]].quad))
                        bbox = fz_union_rect(
                            bbox, fz_rect_from_quad(text[lineChars[k]].quad));
                if (!fz_is_empty_rect(bbox))
                    hits.push_back(
                        {pageno, fz_quad_from_rect(bbox), line.trimmed()});
            }
            line.resize(0);
            lineChars.clear();
        }
    }
    return hits;
}

QFuture<std::vector<Model::TextMatch>>
Model::findTextAsync(const TextQuery &query) noexcept
{
    auto future = QtConcurrent::run(
        [this, query](QPromise<std::vector<TextMatch>> &promise)
    {
        promise.addResult(
            findText(query, [&promise] { return promise.isCanceled(); }));
    });
    trackWork(QFuture<void>(future));
    return future;
}

std::vector<Model::TextMatch>
Model::findText(const TextQuery &query,
                const std::function<bool()> &cancelled) noexcept
{
    std::vector<TextMatch> matches;
    if (query.text.isEmpty() || !supports_text_search())
        return matches;

    QRegularExpression re;
    if (query.regex)
    {
        QRegularExpression::PatternOptions opts
            = QRegularExpression::UseUnicodePropertiesOption;
        if (!query.caseSensitive)
            opts |= QRegularExpression::CaseInsensitiveOption;
        re = QRegularExpression(query.wholeWord
                                    ? QStringLiteral("\\b(?:") + query.text
                                          + QStringLiteral(")\\b")
                                    : query.text,
                                opts);
        if (!re.isValid())
            return matches;
        re.optimize();
    }

    const auto inWord = [](uint32_t rune)
    {
        return rune == U'_' || QChar::isLetterOrNumber(rune)
               || QChar::isMark(rune);
    };

    for (const int pageno : query.pages)
    {
        if (cancelled && cancelled())
            return matches;

        const PageChars page                    = textCharsForPage(pageno);
        const std::vector<CachedTextChar> &text = page;
        const int n = static_cast<int>(text.size());

        // The characters from `first` to `last`, on one line
        const auto textOf = [&text](int first, int last)
        {
            QString out;
            for (int i = first; i <= last; ++i)
                appendRune(out, text[i].rune == U'\n' ? U' ' : text[i].rune);
            return out;
        };

        for (const SearchHit &hit :
             query.regex ? searchHelperRegex(pageno, text, re)
                         : searchHelper(pageno, text, query.text,
                                        query.caseSensitive))
        {
            // (A regular expression has it in the pattern.)
            if (query.wholeWord && !query.regex
                && ((hit.index > 0 && inWord(text[hit.index].rune)
                     && inWord(text[hit.index - 1].rune))
                    || (hit.last + 1 < n && inWord(text[hit.last].rune)
                        && inWord(text[hit.last + 1].rune))))
                continue;

            int from = hit.index, to = hit.last;
            while (from > 0 && text[from - 1].rune != U'\n')
                --from;
            while (to + 1 < n && text[to + 1].rune != U'\n')
                ++to;

            TextMatch match{pageno,
                            {fz_rect_from_quad(hit.quad)},
                            textOf(hit.index, hit.last),
                            textOf(from, to).trimmed()};
            for (const fz_quad &line : hit.more_lines)
                match.rects.push_back(fz_rect_from_quad(line));
            matches.push_back(std::move(match));
            if (query.limit > 0
                && static_cast<int>(matches.size()) >= query.limit)
                return matches;
        }
    }
    return matches;
}

std::string
Model::getTextInArea(const int pageno, QPointF start, QPointF end) noexcept
{
    std::string result;

    const QRectF deviceRect = QRectF(start, end).normalized();
    if (deviceRect.isEmpty())
        return result;

    const float scale = logicalScale(); // does not include DPR or DPI,
                                        // since selection is in PDF points

    if (m_is_image)
        return result;

    fz_stext_page *stext_page = nullptr;
    char *selection_text      = nullptr;

    fz_var(stext_page);
    fz_var(selection_text);

    fz_try(m_ctx)
    {
        const fz_rect page_bounds = pageBoundsPts(m_ctx, pageno);
        fz_matrix page_to_dev     = buildPageToDevMatrix(
            page_bounds, scale, m_rotation, m_flip_h, m_flip_v);
        const fz_matrix dev_to_page = fz_invert_matrix(page_to_dev);

        fz_point p1 = fz_transform_point(
            {float(deviceRect.left()), float(deviceRect.top())}, dev_to_page);
        fz_point p2 = fz_transform_point(
            {float(deviceRect.right()), float(deviceRect.top())}, dev_to_page);
        fz_point p3 = fz_transform_point(
            {float(deviceRect.right()), float(deviceRect.bottom())},
            dev_to_page);
        fz_point p4 = fz_transform_point(
            {float(deviceRect.left()), float(deviceRect.bottom())},
            dev_to_page);

        const fz_rect rect = {std::min({p1.x, p2.x, p3.x, p4.x}),
                              std::min({p1.y, p2.y, p3.y, p4.y}),
                              std::max({p1.x, p2.x, p3.x, p4.x}),
                              std::max({p1.y, p2.y, p3.y, p4.y})};

        stext_page     = get_or_build_stext_page(m_ctx, pageno);
        selection_text = fz_copy_rectangle(m_ctx, stext_page, rect, 0);
    }
    fz_always(m_ctx)
    {
        if (selection_text)
        {
            result = selection_text;
            fz_free(m_ctx, selection_text);
        }
        fz_drop_stext_page(m_ctx, stext_page);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "getTextInArea failed:" << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
    }

    return result;
}

// LRU Cache stext page for performance boost
fz_stext_page *
Model::get_or_build_stext_page(fz_context *ctx, int pageno) noexcept
{
    quint64 generation = 0;
    {
        std::lock_guard lock(m_page_cache_mutex);
        generation = m_text_generation;
        if (m_stext_page_cache.has(pageno))
            return fz_keep_stext_page(ctx, *m_stext_page_cache.get(pageno));
    }

    fz_page *page        = nullptr;
    fz_stext_page *stext = nullptr;
    fz_var(page);
    fz_var(stext);
    if (m_filetype == FileType::DJVU)
    {
        stext = buildDjvuStextPage(ctx, pageno);
        if (!stext)
            fz_throw(ctx, FZ_ERROR_GENERIC, "no text page");
    }
    else
    {
        // The error goes on to the caller's fz_try, which skips destructors:
        // unlock by hand first.
        std::unique_lock<std::mutex> lock(m_doc_mutex);
        fz_try(ctx)
        {
            page  = fz_load_page(ctx, m_doc, pageno);
            stext = fz_new_stext_page_from_page(ctx, page, nullptr);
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
    }

    {
        std::lock_guard lock(m_page_cache_mutex);
        if (m_stext_page_cache.has(pageno)) // another thread beat us
        {
            fz_drop_stext_page(ctx, stext);
            return fz_keep_stext_page(ctx, *m_stext_page_cache.get(pageno));
        }
        // One reference for the cache, one for the caller
        if (generation == m_text_generation)
            m_stext_page_cache.put(pageno, fz_keep_stext_page(ctx, stext));
    }
    return stext;
}

std::vector<Model::VisualLineInfo>
Model::get_text_lines(int pageno) noexcept
{
    std::vector<VisualLineInfo> lines;
    fz_context *ctx = cloneContext();
    if (!ctx)
        return lines;

    fz_stext_page *stext = nullptr;
    fz_var(stext);
    fz_try(ctx)
    {
        stext = get_or_build_stext_page(ctx, pageno);
        if (!stext)
            fz_throw(ctx, FZ_ERROR_GENERIC, "no stext page");

        for (fz_stext_block *block = stext->first_block; block;
             block                 = block->next)
        {
            if (block->type != FZ_STEXT_BLOCK_TEXT)
                continue;

            for (fz_stext_line *line = block->u.t.first_line; line;
                 line                = line->next)
            {
                VisualLineInfo info;
                info.bbox       = QRectF(line->bbox.x0, line->bbox.y0,
                                         line->bbox.x1 - line->bbox.x0,
                                         line->bbox.y1 - line->bbox.y0);
                info.pageno     = pageno;
                info.blockLeft  = block->bbox.x0;
                info.blockRight = block->bbox.x1;
                lines.push_back(info);
            }
        }
    }
    fz_always(ctx)
    {
        fz_drop_stext_page(ctx, stext);
    }
    fz_catch(ctx)
    {
        fz_ignore_error(ctx);
        lines.clear();
    }

    fz_drop_context(ctx);

    return lines;
}

int
Model::visual_line_index_at_pos(
    QPointF pos, const std::vector<VisualLineInfo> &lines) noexcept
{
    if (lines.empty())
        return -1;

    auto outside = [](double v, double lo, double hi)
    { return std::max({lo - v, v - hi, 0.0}); };

    using Distance = std::pair<double, double>;
    const Distance none(std::numeric_limits<double>::max(), 0.0);

    // The column that was clicked: the paragraph above, below or at pos, or
    // the nearest one sideways when pos is in a margin.
    const VisualLineInfo *column = nullptr;
    Distance best                = none;
    for (const VisualLineInfo &line : lines)
    {
        const Distance distance(
            outside(pos.x(), line.blockLeft, line.blockRight),
            outside(pos.y(), line.bbox.top(), line.bbox.bottom()));
        if (distance < best)
        {
            best   = distance;
            column = &line;
        }
    }

    // The line of that column at the height of pos. Lines can be side by side.
    int closest = -1;
    best        = none;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        const VisualLineInfo &line = lines[i];
        if (column
            && (line.blockLeft > column->blockRight
                || line.blockRight < column->blockLeft))
            continue;

        const Distance distance(
            outside(pos.y(), line.bbox.top(), line.bbox.bottom()),
            outside(pos.x(), line.bbox.left(), line.bbox.right()));
        if (distance < best)
        {
            best    = distance;
            closest = static_cast<int>(i);
        }
    }

    return closest;
}

std::optional<bool>
Model::pageHasText(fz_context *ctx, int pageno) noexcept
{
    {
        // A search may have read the page already
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        if (const PageChars *cached = m_text_cache.find(pageno))
        {
            const std::vector<CachedTextChar> &chars = *cached;
            return std::any_of(chars.cbegin(), chars.cend(),
                               [](const CachedTextChar &c)
            { return c.rune > ' '; });
        }
    }

    fz_stext_page *stext = nullptr;
    fz_var(stext);
    fz_try(ctx)
    {
        stext = get_or_build_stext_page(ctx, pageno);
    }
    fz_catch(ctx)
    {
        fz_ignore_error(ctx);
        return std::nullopt;
    }

    bool found = false;
    for (const fz_stext_block *b = stext->first_block; b && !found; b = b->next)
    {
        if (b->type != FZ_STEXT_BLOCK_TEXT)
            continue;
        for (const fz_stext_line *l = b->u.t.first_line; l && !found;
             l                      = l->next)
            for (const fz_stext_char *c = l->first_char; c && !found;
                 c                      = c->next)
                found = c->c > ' ';
    }
    fz_drop_stext_page(ctx, stext);
    return found;
}

void
Model::checkTextLayer() noexcept
{
    // (A check that forgetText() asked for can come after the document closed)
    if (m_text_layer_check != 0 || m_page_count <= 0)
        return;

    const quint64 id   = ++m_text_layer_check_id;
    m_text_layer_check = id;

    // No if no page has text, Unknown if some page could not be read either
    auto *watcher = new QFutureWatcher<TextLayer>(this);
    connect(watcher, &QFutureWatcher<TextLayer>::finished, this,
            [this, watcher, id]()
    {
        watcher->deleteLater();
        if (m_text_layer_check != id)
            return; // the document was closed, or its text changed
        m_text_layer_check = 0;

        const QFuture<TextLayer> future = watcher->future();
        const TextLayer result          = future.resultCount() > 0
                                              ? future.resultAt(0)
                                              : TextLayer::Unknown;
        m_text_layer = result;
        emit textLayerChecked(result == TextLayer::Yes);
    });

    auto future = QtConcurrent::run(
        [this, pages = m_page_count](QPromise<TextLayer> &promise)
    {
        fz_context *ctx = cloneContext();
        if (!ctx)
            return;

        TextLayer result = TextLayer::No;
        for (int p = 0; p < pages && result != TextLayer::Yes; ++p)
        {
            if (promise.isCanceled())
                break;
            const std::optional<bool> found = pageHasText(ctx, p);
            if (!found)
                result = TextLayer::Unknown;
            else if (*found)
                result = TextLayer::Yes;

            // Reading a page locks the document. Locking it again at once
            // would keep out a window that waits for it, for many pages.
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        fz_drop_context(ctx);
        promise.addResult(result); // ignored when cancelled
    });
    trackWork(QFuture<void>(future));
    watcher->setFuture(future);
}

quint64
Model::textGeneration() const noexcept
{
    std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
    return m_text_generation;
}

void
Model::findTextPage(int first, int step) noexcept
{
    const quint64 generation = textGeneration();
    if (m_text_page_search.id != 0)
    {
        if (m_text_page_search.first == first
            && m_text_page_search.step == step
            && m_text_page_search.generation == generation)
            return;
        m_text_page_search.future.cancel();
    }

    const quint64 id = ++m_text_page_search_id;
    auto *watcher    = new QFutureWatcher<int>(this);
    connect(watcher, &QFutureWatcher<int>::finished, this,
            [this, watcher, id, first, step, generation]()
    {
        watcher->deleteLater();
        if (m_text_page_search.id != id)
            return; // replaced, or the document was closed
        m_text_page_search.id = 0;

        const QFuture<int> future = watcher->future();
        emit textPageFound(first, step,
                           future.resultCount() > 0 ? future.resultAt(0) : -1,
                           generation);
    });

    auto future = QtConcurrent::run(
        [this, first, step, pages = m_page_count](QPromise<int> &promise)
    {
        for (int p = first; p >= 0 && p < pages; p += step)
        {
            if (promise.isCanceled())
                return;
            if (!textCharsForPage(p).empty())
            {
                promise.addResult(p);
                return;
            }
            // As in checkTextLayer()
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        promise.addResult(-1);
    });
    m_text_page_search = {id, first, step, generation, future};
    trackWork(QFuture<void>(future));
    watcher->setFuture(future);
}

void
Model::forgetPageText(int pageno) noexcept
{
    ++m_text_generation;
    m_text_cache.remove(pageno);
    m_stext_page_cache.remove(pageno); // the text is made from this
}

void
Model::forgetText() noexcept
{
    ++m_text_generation;
    m_text_cache.clear();
    m_stext_page_cache.clear();
    m_text_layer = TextLayer::Unknown;
    if (m_text_layer_check != 0)
    {
        // Whoever waits for the running check still gets an answer, but from
        // the new text. Queued: the caller holds the cache lock, and may be
        // about to change the page count.
        m_text_layer_check = 0;
        QMetaObject::invokeMethod(this, [this] { checkTextLayer(); },
                                  Qt::QueuedConnection);
    }
}

Model::PageChars
Model::textCharsForPage(int pageno) noexcept
{
    quint64 generation = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        if (const PageChars *cached = m_text_cache.get(pageno))
            return *cached;
        generation = m_text_generation;
    }

    fz_context *ctx = cloneContext();
    if (!ctx)
        return {};

    PageChars result;
    bool failed          = false;
    fz_stext_page *stext = nullptr;
    fz_var(stext);
    fz_try(ctx)
    {
        stext = get_or_build_stext_page(ctx, pageno);
    }
    fz_catch(ctx)
    {
        fz_ignore_error(ctx);
        failed = true;
    }

    if (!failed && stext)
    {
        // Count first, so that the cached vector is allocated once at its
        // exact size
        size_t count = 0;
        for (fz_stext_block *b = stext->first_block; b; b = b->next)
        {
            if (b->type != FZ_STEXT_BLOCK_TEXT)
                continue;

            for (fz_stext_line *l = b->u.t.first_line; l; l = l->next)
            {
                for (fz_stext_char *c = l->first_char; c; c = c->next)
                    ++count;
                ++count; // the line break
            }
        }

        std::vector<CachedTextChar> chars;
        chars.reserve(count);

        for (fz_stext_block *b = stext->first_block; b; b = b->next)
        {
            if (b->type != FZ_STEXT_BLOCK_TEXT)
                continue;

            for (fz_stext_line *l = b->u.t.first_line; l; l = l->next)
            {
                for (fz_stext_char *c = l->first_char; c; c = c->next)
                    chars.push_back({static_cast<uint32_t>(c->c), c->quad});

                // logical line break (prevents cross-line matches)
                chars.push_back({'\n', {}});
            }
        }

        result = PageChars(std::move(chars));

        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        if (generation == m_text_generation)
            m_text_cache.put(pageno, result);
    }

    fz_drop_stext_page(ctx, stext);
    fz_drop_context(ctx);
    return result;
}

std::string
Model::getTextInPage(const int pageno, bool formatted) noexcept
{
    std::string result;

    if (m_is_image)
        return result;

    if (m_filetype == FileType::DJVU)
    {
        // The lines can be stored in any order, and a selection from corner to
        // corner would leave out those before the first and after the last.
        QString text;
        const PageChars page                     = textCharsForPage(pageno);
        const std::vector<CachedTextChar> &chars = page;
        text.reserve(static_cast<qsizetype>(chars.size()));
        for (const CachedTextChar &c : chars)
            appendRune(text, c.rune);
        if (text.endsWith(u'\n'))
            text.chop(1);
        result = text.toStdString();
        if (!formatted)
            clean_pdf_text(result);
        return result;
    }

    fz_stext_page *stext_page = nullptr;
    fz_var(stext_page);

    fz_var(result);
    fz_try(m_ctx)
    {
        stext_page = get_or_build_stext_page(m_ctx, pageno);

        char *page_text
            = fz_copy_selection(m_ctx, stext_page, {0, 0}, {1e6f, 1e6f}, 0);
        if (page_text)
        {
            result = page_text;
            fz_free(m_ctx, page_text);
        }
    }
    fz_always(m_ctx)
    {
        fz_drop_stext_page(m_ctx, stext_page);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "getTextInPage failed:" << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
    }

    if (!formatted)
        clean_pdf_text(result);

    return result;
}
