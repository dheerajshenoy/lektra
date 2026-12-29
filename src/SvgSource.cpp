#include "SvgSource.hpp"

#include "DynLib.hpp"

#include <QDebug>
#include <QLibrary>
#include <QPainter>
#include <QSvgRenderer>
#include <algorithm>

namespace
{

struct RsvgRect
{
    double x, y, w, h;
};
struct GErr
{
    int domain, code;
    char *msg;
};

using PFN_rsvg_new     = void *(*)(const char *, GErr **);
using PFN_rsvg_size    = int (*)(void *, double *, double *);
using PFN_rsvg_render  = int (*)(void *, void *, const RsvgRect *, GErr **);
using PFN_g_unref      = void (*)(void *);
using PFN_g_errfree    = void (*)(GErr *);
using PFN_surf_new     = void *(*)(int, int, int);
using PFN_cr_new       = void *(*)(void *);
using PFN_cr_scale     = void (*)(void *, double, double);
using PFN_cr_destroy   = void (*)(void *);
using PFN_surf_flush   = void (*)(void *);
using PFN_surf_destroy = void (*)(void *);
using PFN_surf_data    = unsigned char *(*)(void *);
using PFN_surf_stride  = int (*)(void *);

struct RsvgLib
{
    PFN_rsvg_new new_from_file    = nullptr;
    PFN_rsvg_size get_size        = nullptr;
    PFN_rsvg_render render        = nullptr;
    PFN_g_unref g_unref           = nullptr;
    PFN_g_errfree g_errfree       = nullptr;
    PFN_surf_new surf_new         = nullptr;
    PFN_cr_new cr_new             = nullptr;
    PFN_cr_scale cr_scale         = nullptr;
    PFN_cr_destroy cr_destroy     = nullptr;
    PFN_surf_flush surf_flush     = nullptr;
    PFN_surf_destroy surf_destroy = nullptr;
    PFN_surf_data surf_data       = nullptr;
    PFN_surf_stride surf_stride   = nullptr;
    bool ok                       = false;

    static RsvgLib &get() noexcept
    {
        static RsvgLib s;
        return s;
    }

private:
#if defined(Q_OS_WIN)
    // MSYS2/vcpkg ship these names on Windows
    QLibrary rsvg_lib{"librsvg-2-2"};
    QLibrary cairo_lib{"libcairo-2"};
#else
    // Resolved by DynLib::load: librsvg-2.so.2 / librsvg-2.2.dylib, etc.
    QLibrary rsvg_lib;
    QLibrary cairo_lib;
#endif

    RsvgLib() noexcept
    {
#if defined(Q_OS_WIN)
        const bool loaded = rsvg_lib.load() && cairo_lib.load();
#else
        const bool loaded
            = DynLib::load(rsvg_lib, "LEKTRA_LIB_RSVG", "rsvg-2", {"2"})
              && DynLib::load(cairo_lib, "LEKTRA_LIB_CAIRO", "cairo", {"2"});
#endif
        if (!loaded)
        {
            qCritical() << "Unable to load librsvg or libcairo";
            return;
        }

#define LOADSYM(lib, field, sym)                                               \
    field = reinterpret_cast<decltype(field)>(lib.resolve(sym));               \
    if (!field)                                                                \
        return;

        // g_object_unref / g_error_free live in gobject/glib which are
        // transitive deps of librsvg, so rsvg_lib.resolve() finds them.
        LOADSYM(rsvg_lib, new_from_file, "rsvg_handle_new_from_file")
        LOADSYM(rsvg_lib, get_size, "rsvg_handle_get_intrinsic_size_in_pixels")
        LOADSYM(rsvg_lib, render, "rsvg_handle_render_document")
        LOADSYM(rsvg_lib, g_unref, "g_object_unref")
        LOADSYM(rsvg_lib, g_errfree, "g_error_free")
        LOADSYM(cairo_lib, surf_new, "cairo_image_surface_create")
        LOADSYM(cairo_lib, cr_new, "cairo_create")
        LOADSYM(cairo_lib, cr_scale, "cairo_scale")
        LOADSYM(cairo_lib, cr_destroy, "cairo_destroy")
        LOADSYM(cairo_lib, surf_flush, "cairo_surface_flush")
        LOADSYM(cairo_lib, surf_destroy, "cairo_surface_destroy")
        LOADSYM(cairo_lib, surf_data, "cairo_image_surface_get_data")
        LOADSYM(cairo_lib, surf_stride, "cairo_image_surface_get_stride")
#undef LOADSYM
        ok = true;
    }
};

} // namespace

std::shared_ptr<SvgSource>
SvgSource::open(const QString &path)
{
    std::shared_ptr<SvgSource> svg(new SvgSource);

    auto &rsvg = RsvgLib::get();
    if (rsvg.ok)
    {
        GErr *gerr    = nullptr;
        svg->m_handle = rsvg.new_from_file(path.toUtf8().constData(), &gerr);
        if (!svg->m_handle)
        {
            if (gerr)
                rsvg.g_errfree(gerr);
            return nullptr;
        }
        double w = 0, h = 0;
        if (!rsvg.get_size(svg->m_handle, &w, &h) || w <= 0 || h <= 0)
            w = 800, h = 600;
        svg->m_width  = w;
        svg->m_height = h;
    }
    else
    {
        svg->m_renderer = std::make_unique<QSvgRenderer>(path);
        if (!svg->m_renderer->isValid())
            return nullptr;
        // It is used and deleted on other threads than this one, so it must
        // not have a running timer (which an animated SVG starts).
        svg->m_renderer->moveToThread(nullptr);

        QSize size = svg->m_renderer->defaultSize();
        if (size.isEmpty())
            size = QSize(800, 600);
        svg->m_width  = size.width();
        svg->m_height = size.height();
    }

    svg->m_size = QSize(std::max(1, static_cast<int>(svg->m_width)),
                        std::max(1, static_cast<int>(svg->m_height)));
    return svg;
}

SvgSource::~SvgSource()
{
    if (m_handle)
        RsvgLib::get().g_unref(m_handle);
}

QImage
SvgSource::render(const QSize &size) const
{
    if (size.isEmpty())
        return {};

    std::lock_guard<std::mutex> lock(m_mutex);

    if (!m_handle)
    {
        QImage image(size, QImage::Format_ARGB32_Premultiplied);
        if (image.isNull())
            return {};
        image.fill(Qt::transparent);
        QPainter p(&image);
        m_renderer->render(&p, QRectF(QPointF(0, 0), QSizeF(size)));
        p.end();
        return image;
    }

    auto &rsvg = RsvgLib::get();
    void *surf
        = rsvg.surf_new(0 /*CAIRO_FORMAT_ARGB32*/, size.width(), size.height());
    // (No data if the surface could not be made, e.g. because it is too large.)
    if (!rsvg.surf_data(surf))
    {
        rsvg.surf_destroy(surf);
        return {};
    }

    void *cr = rsvg.cr_new(surf);
    rsvg.cr_scale(cr, size.width() / m_width, size.height() / m_height);
    const RsvgRect viewport = {0.0, 0.0, m_width, m_height};
    GErr *gerr              = nullptr;
    const bool ok           = rsvg.render(m_handle, cr, &viewport, &gerr) != 0;
    rsvg.cr_destroy(cr);
    if (gerr)
        rsvg.g_errfree(gerr);

    QImage image;
    if (ok)
    {
        rsvg.surf_flush(surf);
        image = QImage(rsvg.surf_data(surf), size.width(), size.height(),
                       rsvg.surf_stride(surf),
                       QImage::Format_ARGB32_Premultiplied)
                    .copy();
    }
    rsvg.surf_destroy(surf);
    return image;
}
