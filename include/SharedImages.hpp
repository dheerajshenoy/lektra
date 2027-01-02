#pragma once

// Large images that a page draws several times, each time another part of them.
//
// MuPDF decodes only the part of an image that is drawn, and keeps each part by
// itself. A page that draws many parts of one huge image then unpacks it from
// the start for every one of them. Decode such an image once as a whole before
// the page is drawn: MuPDF keeps that too, and takes the parts from it.
//
// find() looks for the images once, when the display list of a page is built.
// preload() decodes those that a render needs, which depends on its scale and
// on the part of the page it draws.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

extern "C"
{
#include <mupdf/fitz.h>
}

namespace shared_images
{
struct Draw
{
    fz_matrix ctm; // of the image, on the page
    fz_rect area;  // where it can be seen, on the page
};

struct Image
{
    fz_image *image; // belongs to the display list
    std::vector<Draw> draws;
};

using List = std::vector<Image>;

struct FindDevice
{
    fz_device super;
    List *images;
    int tiles;         // how many tiles it is inside of
    fz_rect tile_area; // where the outermost one can be seen
};

inline void
findFillImage(fz_context *ctx, fz_device *dev_, fz_image *image, fz_matrix ctm,
              float, fz_color_params)
{
    constexpr double MIN_PIXELS = 4e6;

    auto *dev = reinterpret_cast<FindDevice *>(dev_);
    if (image->scalable || static_cast<double>(image->w) * image->h < MIN_PIXELS)
        return;

    // What is in a tile is repeated: its own place says nothing
    const fz_rect area
        = dev->tiles > 0
              ? dev->tile_area
              : fz_intersect_rect(fz_transform_rect(fz_unit_rect, ctm),
                                  fz_device_current_scissor(ctx, dev_));

    auto it = std::find_if(dev->images->begin(), dev->images->end(),
                           [image](const Image &i) { return i.image == image; });
    if (it == dev->images->end())
        it = dev->images->insert(it, Image{image, {}});
    it->draws.push_back({ctm, area});
}

inline int
findBeginTile(fz_context *, fz_device *dev_, fz_rect, fz_rect, float, float,
              fz_matrix, int, int)
{
    auto *dev = reinterpret_cast<FindDevice *>(dev_);
    // The last clip is the tile itself, the one before is around it
    if (dev->tiles++ == 0)
        dev->tile_area = dev_->container_len > 1
                             ? dev_->container[dev_->container_len - 2].scissor
                             : fz_infinite_rect;
    return 0;
}

inline void
findEndTile(fz_context *, fz_device *dev_)
{
    --reinterpret_cast<FindDevice *>(dev_)->tiles;
}

// Null if there are none, as on most pages. Valid as long as `dlist` is.
// Without them the page is only slower to draw, so errors are ignored.
inline std::shared_ptr<const List>
find(fz_context *ctx, fz_display_list *dlist, fz_cookie *cookie) noexcept
{
    List images;
    FindDevice *dev = nullptr;
    bool ok         = false;
    fz_var(dev);
    fz_var(ok);
    fz_try(ctx)
    {
        dev                   = fz_new_derived_device(ctx, FindDevice);
        dev->super.fill_image = findFillImage;
        dev->super.begin_tile = findBeginTile;
        dev->super.end_tile   = findEndTile;
        dev->images           = &images;
        fz_run_display_list(ctx, dlist, &dev->super, fz_identity,
                            fz_infinite_rect, cookie);
        fz_close_device(ctx, &dev->super);
        ok = true;
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, reinterpret_cast<fz_device *>(dev));
    }
    fz_catch(ctx)
    {
        fz_ignore_error(ctx);
    }

    std::erase_if(images, [](const Image &i) { return i.draws.size() < 2; });
    if (!ok || images.empty())
        return nullptr;
    return std::make_shared<const List>(std::move(images));
}

// How often an image can be halved and still be as large as asked for: the way
// fz_get_pixmap_from_image() finds out how much smaller it can be decoded.
inline int
halvings(const fz_image *image, float w, float h) noexcept
{
    const int needW = static_cast<int>(w) + 2;
    const int needH = static_cast<int>(h) + 2;
    int n           = 0;
    while (n < 6 && (image->w >> (n + 1)) >= needW
           && (image->h >> (n + 1)) >= needH)
        ++n;
    return n;
}

// Call it before fz_run_display_list(), with the same `ctm`, `area` and
// `cookie`. `images` is from find() and can be null. Errors are ignored.
inline void
preload(fz_context *ctx, const List *images, fz_matrix ctm, fz_rect area,
        fz_cookie *cookie, size_t maxBytes) noexcept
{
    // The room that the size of an image needs for being fitted to whole pixels
    // when it is drawn.
    constexpr float FIT_MARGIN = 2.0f;

    if (!images)
        return;

    for (const Image &shared : *images)
    {
        if (cookie
            && std::atomic_ref<int>(cookie->abort)
                   .load(std::memory_order_relaxed))
            return;

        // The largest size it is drawn at, in pixels
        int draws = 0;
        float w = 0.0f, h = 0.0f;
        for (const Draw &draw : shared.draws)
        {
            if (fz_is_empty_rect(
                    fz_intersect_rect(fz_transform_rect(draw.area, ctm), area)))
                continue;
            const fz_matrix m = fz_concat(draw.ctm, ctm);
            const float dw    = std::hypot(m.a, m.b) + FIT_MARGIN;
            const float dh    = std::hypot(m.c, m.d) + FIT_MARGIN;
            // Shown larger than half its size, all of it would have to be
            // decoded at full size
            if (halvings(shared.image, dw, dh) < 1)
                continue;
            ++draws;
            w = std::max(w, dw);
            h = std::max(h, dh);
        }
        if (draws < 2)
            continue;

        // One that is too large to be kept would be decoded for nothing
        const int n = halvings(shared.image, w, h);
        const size_t bytes
            = static_cast<size_t>(shared.image->w >> n)
              * static_cast<size_t>(shared.image->h >> n)
              * static_cast<size_t>(std::max<int>(1, shared.image->n));
        if (bytes > maxBytes)
            continue;

        fz_try(ctx)
        {
            fz_matrix size = fz_scale(w, h);
            int pw = 0, ph = 0;
            fz_drop_pixmap(ctx,
                           fz_get_pixmap_from_image(ctx, shared.image, nullptr,
                                                    &size, &pw, &ph));
        }
        fz_catch(ctx)
        {
            fz_ignore_error(ctx);
        }
    }
}
} // namespace shared_images
