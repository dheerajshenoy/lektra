#include "MessageLog.hpp"
#include "Commands/DeleteAnnotationsCommand.hpp"
#include "Commands/RectAnnotationCommand.hpp"
#include "Commands/TextAnnotationCommand.hpp"
#include "Commands/TextHighlightAnnotationCommand.hpp"
#include "DocumentContainer.hpp"
#include "Lektra.hpp"
#include "Model.hpp"
#include "PageRange.hpp"
#include "ViewPickOverlay.hpp"
#include "lua/LuaEvent.hpp"
#include "lua/MainState.hpp"
#include "utils.hpp"

#include <QBuffer>
#include <QByteArray>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFutureWatcher>
#include <QMenu>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>

namespace
{

static void
push_outline_nodes(lua_State *L, fz_outline *node, Model *model)
{
    lua_newtable(L);
    int idx = 1;
    for (fz_outline *n = node; n; n = n->next, ++idx)
    {
        lua_newtable(L);

        lua_pushstring(L, n->title ? n->title : "");
        lua_setfield(L, -2, "title");

        // Resolve via the Model rather than reading n->page.page
        // directly: for chaptered formats (EPUB) that number is only
        // the local page within n->page.chapter, and EPUB additionally
        // leaves n->page/x/y unresolved (sentinel {-1,-1}), requiring
        // resolution from n->uri.
        float x = n->x, y = n->y;
        const int pageno
            = model ? model->resolveOutlineNode(n, &x, &y) : n->page.page;
        if (pageno >= 0)
            lua_pushinteger(L, pageno + 1);
        else
            lua_pushnil(L);
        lua_setfield(L, -2, "pageno");

        lua_pushnumber(L, x);
        lua_setfield(L, -2, "x");

        lua_pushnumber(L, y);
        lua_setfield(L, -2, "y");

        push_outline_nodes(L, n->down,
                           model); // empty table when n->down == nullptr
        lua_setfield(L, -2, "children");

        lua_rawseti(L, -2, idx);
    }
}

const char *
linkTypeName(BrowseLinkItem::LinkType t)
{
    switch (t)
    {
        case BrowseLinkItem::LinkType::Page:
            return "page";
        case BrowseLinkItem::LinkType::Section:
            return "section";
        case BrowseLinkItem::LinkType::FitV:
            return "fit_v";
        case BrowseLinkItem::LinkType::FitH:
            return "fit_h";
        case BrowseLinkItem::LinkType::Location:
            return "location";
        case BrowseLinkItem::LinkType::External:
            return "external";
    }
    return "external";
}

static bool
linkTypeFromName(const char *name, BrowseLinkItem::LinkType *out)
{
    using T = BrowseLinkItem::LinkType;
    static const std::pair<const char *, T> types[]
        = {{"page", T::Page},         {"section", T::Section},
           {"fit_v", T::FitV},        {"fit_h", T::FitH},
           {"location", T::Location}, {"external", T::External}};
    for (const auto &[n, t] : types)
    {
        if (strcmp(name, n) == 0)
        {
            *out = t;
            return true;
        }
    }
    return false;
}

// Reads a page location (1-based page, page-space x/y in points) from the
// table at `idx`: {page=, x=, y=} or {page, x, y}.
static bool
readLocation(lua_State *L, int idx, int *pageno, float *x, float *y)
{
    if (!lua_istable(L, idx))
        return false;
    auto field = [&](const char *name, int pos) -> lua_Number
    {
        lua_getfield(L, idx, name);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            lua_rawgeti(L, idx, pos);
        }
        const lua_Number v = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return v;
    };
    *pageno = static_cast<int>(field("page", 1)) - 1;
    *x      = static_cast<float>(field("x", 2));
    *y      = static_cast<float>(field("y", 3));
    return true;
}

// Fills the fields a link has from its info alone (no rect or index)
static void
pushLinkInfo(lua_State *L, const Model::LinkInfo &info)
{
    lua_pushstring(L, info.uri.toUtf8().constData());
    lua_setfield(L, -2, "uri");
    lua_pushstring(L, linkTypeName(info.type));
    lua_setfield(L, -2, "type");

    if (info.target_page >= 0)
    {
        lua_pushinteger(L, info.target_page + 1);
        lua_setfield(L, -2, "target_page");
        if (!std::isnan(info.target_loc.x))
        {
            lua_pushnumber(L, info.target_loc.x);
            lua_setfield(L, -2, "target_x");
        }
        if (!std::isnan(info.target_loc.y))
        {
            lua_pushnumber(L, info.target_loc.y);
            lua_setfield(L, -2, "target_y");
        }
    }

    if (!std::isnan(info.source_loc.x))
    {
        lua_pushnumber(L, info.source_loc.x);
        lua_setfield(L, -2, "source_x");
    }
    if (!std::isnan(info.source_loc.y))
    {
        lua_pushnumber(L, info.source_loc.y);
        lua_setfield(L, -2, "source_y");
    }
}

// The inverse of pushLinkInfo plus "page": rebuilds a link from the table at
// `idx`, so a link needs nothing but its own fields to be followed.
static bool
readLinkInfo(lua_State *L, int idx, Model::LinkInfo *info)
{
    if (!lua_istable(L, idx))
        return false;
    idx = lua_absindex(L, idx);

    auto num = [&](const char *name, double fallback) -> double
    {
        lua_getfield(L, idx, name);
        const double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : fallback;
        lua_pop(L, 1);
        return v;
    };
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();

    lua_getfield(L, idx, "type");
    const char *type = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
    const bool known = type && linkTypeFromName(type, &info->type);
    lua_pop(L, 1);
    if (!known)
        return false;

    lua_getfield(L, idx, "uri");
    info->uri = lua_isstring(L, -1) ? QString::fromUtf8(lua_tostring(L, -1))
                                    : QString();
    lua_pop(L, 1);

    info->dest        = fz_make_link_dest_none();
    info->source_page = static_cast<int>(num("page", 0)) - 1;
    info->target_page = static_cast<int>(num("target_page", 0)) - 1;
    info->target_loc  = {static_cast<float>(num("target_x", nan)),
                         static_cast<float>(num("target_y", nan)), 0.0f};
    info->source_loc  = {static_cast<float>(num("source_x", nan)),
                         static_cast<float>(num("source_y", nan)), 0.0f};
    return info->source_page >= 0;
}

static void
pushLink(lua_State *L, const Model::PageLink &link, int pageno, int index)
{
    lua_newtable(L);
    lua_pushinteger(L, pageno + 1);
    lua_setfield(L, -2, "page");
    lua_pushinteger(L, index + 1);
    lua_setfield(L, -2, "index");

    lua_newtable(L);
    lua_pushnumber(L, link.rect.left());
    lua_setfield(L, -2, "x0");
    lua_pushnumber(L, link.rect.top());
    lua_setfield(L, -2, "y0");
    lua_pushnumber(L, link.rect.right());
    lua_setfield(L, -2, "x1");
    lua_pushnumber(L, link.rect.bottom());
    lua_setfield(L, -2, "y1");
    lua_setfield(L, -2, "rect");

    pushLinkInfo(L, link.info);
}

static void
pushViewHandle(lua_State *L, DocumentView *view)
{
    if (!view)
    {
        lua_pushnil(L);
        return;
    }
    auto **ud = static_cast<DocumentView **>(
        lua_newuserdata(L, sizeof(DocumentView *)));
    *ud = view;
    luaL_getmetatable(L, "DocumentViewMetaTable");
    lua_setmetatable(L, -2);
}

// Reads a link table (from links() or a pick) or a location table at `idx`.
// 1: an internal target, in `loc`; 2: an external link, its address in `uri`.
static int
readTarget(lua_State *L, int idx, PageLocation *loc, QString *uri)
{
    luaL_checktype(L, idx, LUA_TTABLE);

    lua_getfield(L, idx, "type");
    const bool external = lua_isstring(L, -1)
                          && QByteArray(lua_tostring(L, -1)) == "external";
    lua_pop(L, 1);
    if (external)
    {
        lua_getfield(L, idx, "uri");
        *uri = QString::fromUtf8(luaL_optstring(L, -1, ""));
        lua_pop(L, 1);
        return 2;
    }

    auto number = [&](const char *name) -> lua_Number
    {
        lua_getfield(L, idx, name);
        const lua_Number v = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return v;
    };

    lua_getfield(L, idx, "target_page");
    const bool is_link = !lua_isnil(L, -1);
    lua_pop(L, 1);

    if (is_link)
    {
        loc->pageno = static_cast<int>(number("target_page")) - 1;
        loc->x      = static_cast<float>(number("target_x"));
        loc->y      = static_cast<float>(number("target_y"));
    }
    else if (!readLocation(L, idx, &loc->pageno, &loc->x, &loc->y))
        luaL_argerror(L, idx, "a link or a { page, x, y } location expected");
    return 1;
}

#define VIEW_METHOD(name, ...)                                                 \
    {name, [](lua_State *L) -> int                                             \
    {                                                                          \
        [[maybe_unused]] auto **view = static_cast<DocumentView **>(           \
            luaL_checkudata(L, 1, "DocumentViewMetaTable"));                   \
        __VA_ARGS__                                                            \
    }}

// --- annotations ---------------------------------------------------------

static const char *
annotTypeName(enum pdf_annot_type type)
{
    switch (type)
    {
        case PDF_ANNOT_HIGHLIGHT:
            return "highlight";
        case PDF_ANNOT_UNDERLINE:
            return "underline";
        case PDF_ANNOT_SQUIGGLY:
            return "squiggly";
        case PDF_ANNOT_STRIKE_OUT:
            return "strikeout";
        case PDF_ANNOT_SQUARE:
            return "rect";
        case PDF_ANNOT_TEXT:
            return "note";
        case PDF_ANNOT_CIRCLE:
            return "ellipse";
        case PDF_ANNOT_POLYGON:
            return "polygon";
        case PDF_ANNOT_FREE_TEXT:
            return "inline_note";
        case PDF_ANNOT_STAMP:
            return "image";
        default:
            return "other";
    }
}

static void
pushRectTable(lua_State *L, const fz_rect &r)
{
    lua_createtable(L, 0, 4);
    lua_pushnumber(L, r.x0);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, r.y0);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, r.x1 - r.x0);
    lua_setfield(L, -2, "w");
    lua_pushnumber(L, r.y1 - r.y0);
    lua_setfield(L, -2, "h");
}

static void
pushAnnotation(lua_State *L, int page0, const Model::AnnotationInfo &a)
{
    lua_createtable(L, 0, 10);
    lua_pushinteger(L, a.objNum);
    lua_setfield(L, -2, "id");
    lua_pushinteger(L, page0 + 1);
    lua_setfield(L, -2, "page");
    lua_pushstring(L, annotTypeName(a.type));
    lua_setfield(L, -2, "type");

    lua_pushnumber(L, a.rect.x0);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, a.rect.y0);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, a.rect.x1 - a.rect.x0);
    lua_setfield(L, -2, "w");
    lua_pushnumber(L, a.rect.y1 - a.rect.y0);
    lua_setfield(L, -2, "h");

    if (!a.quads.empty())
    {
        lua_createtable(L, static_cast<int>(a.quads.size()), 0);
        for (size_t i = 0; i < a.quads.size(); ++i)
        {
            pushRectTable(L, fz_rect_from_quad(a.quads[i]));
            lua_rawseti(L, -2, static_cast<int>(i) + 1);
        }
        lua_setfield(L, -2, "rects");
    }

    const QByteArray color = a.color.name(QColor::HexRgb).toUtf8();
    lua_pushlstring(L, color.constData(), static_cast<size_t>(color.size()));
    lua_setfield(L, -2, "color");
    lua_pushnumber(L, a.color.alphaF());
    lua_setfield(L, -2, "opacity");

    const QByteArray comment = a.contents.toUtf8();
    lua_pushlstring(L, comment.constData(),
                    static_cast<size_t>(comment.size()));
    lua_setfield(L, -2, "comment");

    if (a.type == PDF_ANNOT_HIGHLIGHT)
    {
        const QByteArray text = a.text.toUtf8();
        lua_pushlstring(L, text.constData(), static_cast<size_t>(text.size()));
        lua_setfield(L, -2, "text");
    }
}

// Pages (0-based) given as a number, a text like "1-5,8" (or "all"), or a list
// of numbers, all 1-based. Empty, and why in `problem`, if that is not possible.
static std::vector<int>
readPages(lua_State *L, int index, int count, int current, QString *problem)
{
    const auto missing = [count](int p)
    {
        return QStringLiteral("page %1 does not exist (the pages are 1 to %2)")
            .arg(p)
            .arg(count);
    };

    if (lua_type(L, index) == LUA_TNUMBER)
    {
        const int p = static_cast<int>(lua_tointeger(L, index));
        if (p >= 1 && p <= count)
            return {p - 1};
        *problem = missing(p);
        return {};
    }
    if (lua_type(L, index) == LUA_TSTRING)
        return page_range::parse(QString::fromUtf8(lua_tostring(L, index)),
                                 count, current, problem);
    if (!lua_istable(L, index))
    {
        *problem = QStringLiteral("pages is a number, a text like \"1-5,8\", or "
                                  "a list of numbers");
        return {};
    }

    std::vector<int> pages;
    const int n = static_cast<int>(lua_rawlen(L, index));
    for (int i = 1; i <= n; ++i)
    {
        lua_rawgeti(L, index, i);
        const int p = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 1);
        if (p < 1 || p > count)
        {
            *problem = missing(p);
            return {};
        }
        pages.push_back(p - 1);
    }
    if (pages.empty())
        *problem = QStringLiteral("no pages were given");
    return pages;
}

// Pushes the list of matches for view:find_text()
static void
pushTextMatches(lua_State *L, const std::vector<Model::TextMatch> &matches)
{
    const auto setText = [L](const char *field, const QString &text)
    {
        const QByteArray utf8 = text.toUtf8();
        lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
        lua_setfield(L, -2, field);
    };

    lua_createtable(L, static_cast<int>(matches.size()), 0);
    int i = 0;
    for (const Model::TextMatch &match : matches)
    {
        lua_createtable(L, 0, 4);
        lua_pushinteger(L, match.page + 1);
        lua_setfield(L, -2, "page");
        lua_createtable(L, static_cast<int>(match.rects.size()), 0);
        int r = 0;
        for (const fz_rect &rect : match.rects)
        {
            pushRectTable(L, rect);
            lua_rawseti(L, -2, ++r);
        }
        lua_setfield(L, -2, "rects");
        setText("text", match.text);
        setText("context", match.context);
        lua_rawseti(L, -2, ++i);
    }
}

// A rectangle given as {x=, y=, w=, h=} or {x, y, w, h} (page points).
static bool
readRect(lua_State *L, int index, fz_rect &out)
{
    if (!lua_istable(L, index))
        return false;
    auto number = [&](const char *key, int position, double &value)
    {
        lua_getfield(L, index, key);
        if (lua_isnil(L, -1))
        {
            lua_pop(L, 1);
            lua_rawgeti(L, index, position);
        }
        const bool ok = lua_isnumber(L, -1);
        if (ok)
            value = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return ok;
    };
    double x, y, w, h;
    if (!number("x", 1, x) || !number("y", 2, y) || !number("w", 3, w)
        || !number("h", 4, h))
        return false;
    out = {static_cast<float>(x), static_cast<float>(y),
           static_cast<float>(x + w), static_cast<float>(y + h)};
    return true;
}

// --- view:render_region() ---

struct RegionRequest
{
    int pageno = 0;
    fz_rect rect{}; // page points
    bool wholePage = true;
    double dpi     = 150;
    bool jpeg      = false;
    int quality    = 90; // JPEG only
    bool file      = false;
};

struct RegionResult
{
    QByteArray data; // the encoded picture
    QString error;   // why there is none
};

// Draws and encodes the picture. On any thread: no Lua in here
static RegionResult
renderRegion(Model *model, const RegionRequest &request,
             const std::shared_ptr<RenderCancel> &cancel)
{
    const auto fail = [&cancel](const char *message) -> RegionResult
    {
        return {{},
                cancel->cancelled() ? QStringLiteral("cancelled")
                                    : QString::fromLatin1(message)};
    };
    if (cancel->cancelled())
        return fail("");

    const QSizeF page = model->pageSizePts(request.pageno, true);
    if (page.isEmpty())
        return fail("the page cannot be read");
    QRectF area(QPointF(0, 0), page);
    if (!request.wholePage)
        area = area.intersected(
            QRectF(QPointF(request.rect.x0, request.rect.y0),
                   QPointF(request.rect.x1, request.rect.y1)));
    if (area.isEmpty())
        return fail("the rectangle is not on the page");

    const double width  = std::ceil(area.width() * request.dpi / 72.0);
    const double height = std::ceil(area.height() * request.dpi / 72.0);
    if (width > 1e6 || height > 1e6
        || !Model::printSizeAllowed(static_cast<qint64>(width),
                                    static_cast<qint64>(height), 3))
        return fail("the picture would be too large; use a lower dpi");

    const QImage image = model->renderPtsRegion(
        request.pageno, area, static_cast<float>(request.dpi), cancel);
    if (image.isNull())
        return fail("the page cannot be drawn");

    RegionResult result;
    QBuffer buffer(&result.data);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, request.jpeg ? "JPEG" : "PNG",
                    request.jpeg ? request.quality : -1))
        return fail("the picture cannot be encoded");
    return result;
}

// The files of a window, deleted with it
struct RegionFiles : QObject
{
    explicit RegionFiles(QObject *parent)
        : QObject(parent),
          dir(QDir::temp().filePath(QStringLiteral("lektra-region-XXXXXX")))
    {
        setObjectName(QStringLiteral("luaRegionFiles"));
    }

    QTemporaryDir dir;
    int count = 0;
};

// Pushes the bytes or the path of a new file, or nil and the error. Returns how
// many values.
static int
pushRegion(lua_State *L, QWidget *window, const RegionRequest &request,
           const RegionResult &result)
{
    QString error   = result.error;
    QByteArray text = result.data;
    if (error.isEmpty() && request.file)
    {
        auto *files = static_cast<RegionFiles *>(window->findChild<QObject *>(
            QStringLiteral("luaRegionFiles"), Qt::FindDirectChildrenOnly));
        if (!files)
            files = new RegionFiles(window);
        QFile file(files->dir.filePath(QStringLiteral("page%1-%2.%3")
                                           .arg(request.pageno + 1)
                                           .arg(++files->count)
                                           .arg(request.jpeg ? "jpg" : "png")));
        if (!files->dir.isValid())
            error = files->dir.errorString();
        else if (!file.open(QIODevice::WriteOnly)
                 || file.write(result.data) != result.data.size()
                 || !file.flush())
            error = file.errorString();
        text = file.fileName().toUtf8();
    }

    if (!error.isEmpty())
    {
        lua_pushnil(L);
        lua_pushstring(L, error.toUtf8().constData());
        return 2;
    }
    lua_pushlstring(L, text.constData(), static_cast<size_t>(text.size()));
    return 1;
}

// The 1-based page argument as an index, or -1 (after raising no error) when
// it is out of range.
static int
annotPage(lua_State *L, DocumentView *view, int arg)
{
    const lua_Integer page = luaL_checkinteger(L, arg);
    if (page < 1 || page > view->numPages())
        return -1;
    return static_cast<int>(page) - 1;
}

static int
annotFail(lua_State *L, const char *message)
{
    lua_pushnil(L);
    lua_pushstring(L, message);
    return 2;
}

static bool
annotationExists(Model *model, int page0, int id)
{
    for (const auto &a : model->annotationInfos(page0))
        if (a.objNum == id)
            return true;
    return false;
}

// opts.color, a name Qt knows ("#ffcc00", "yellow"); invalid if none.
static QColor
optColor(lua_State *L, int opts)
{
    QColor color;
    if (lua_istable(L, opts))
    {
        lua_getfield(L, opts, "color");
        if (lua_isstring(L, -1))
            color = QColor(QString::fromUtf8(lua_tostring(L, -1)));
        lua_pop(L, 1);
    }
    return color;
}

static QString
optString(lua_State *L, int opts, const char *key)
{
    QString text;
    if (lua_istable(L, opts))
    {
        lua_getfield(L, opts, key);
        if (lua_isstring(L, -1))
            text = QString::fromUtf8(lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    return text;
}

// The options table of view:open() at `idx`: { fit =, zoom = }, or nothing.
static DocumentView::OpenOptions
checkOpenOptions(lua_State *L, int idx)
{
    using FitMode = DocumentView::FitMode;
    DocumentView::OpenOptions options;
    if (lua_isnoneornil(L, idx))
        return options;
    luaL_checktype(L, idx, LUA_TTABLE);

    lua_getfield(L, idx, "fit");
    if (lua_type(L, -1) == LUA_TNUMBER)
    {
        const double mode = lua_tonumber(L, -1);
        for (int i = 0; i < static_cast<int>(FitMode::COUNT); ++i)
            if (mode == i)
                options.fit = static_cast<FitMode>(i);
    }
    else if (lua_type(L, -1) == LUA_TSTRING)
    {
        static constexpr std::pair<const char *, FitMode> kNames[] = {
            {"width", FitMode::Width},
            {"height", FitMode::Height},
            {"window", FitMode::Window},
            {"width_smart", FitMode::WidthSmart},
            {"height_smart", FitMode::HeightSmart},
        };
        for (const auto &[name, mode] : kNames)
            if (std::strcmp(lua_tostring(L, -1), name) == 0)
                options.fit = mode;
    }
    if (!lua_isnil(L, -1) && !options.fit)
        luaL_error(L, "open: invalid 'fit'");
    lua_pop(L, 1);

    lua_getfield(L, idx, "zoom");
    if (!lua_isnil(L, -1))
    {
        const double zoom
            = lua_type(L, -1) == LUA_TNUMBER ? lua_tonumber(L, -1) : 0.0;
        if (!(zoom > 0.0))
            luaL_error(L, "open: 'zoom' must be a number above 0");
        options.zoom = zoom;
    }
    lua_pop(L, 1);
    return options;
}

static const luaL_Reg DocumentViewMethods[] = {
    VIEW_METHOD("close",
                {
                    auto *lektra
                        = *view ? qobject_cast<Lektra *>((*view)->window())
                                : nullptr;
                    if (lektra)
                        lektra->CloseFile((*view)->id());
                    return 0;
                }),

    VIEW_METHOD("undo",
                {
                    if (*view)
                        (*view)->Undo();
                    return 0;
                }),

    VIEW_METHOD("redo",
                {
                    if (*view)
                        (*view)->Redo();
                    return 0;
                }),

    VIEW_METHOD("properties",
                {
                    if (auto model = (*view)->model())
                    {
                        auto props = model->properties();
                        lua_newtable(L);
                        for (const auto &[key, value] : props)
                        {
                            std::string keyStr   = key.toUtf8().toStdString();
                            std::string valueStr = value.toUtf8().toStdString();

                            lua_pushstring(L, keyStr.c_str());
                            lua_pushstring(L, valueStr.c_str());
                            lua_settable(L, -3);
                        }

                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("set_dpr",
                {
                    if (*view)
                        (*view)->setDPR(
                            static_cast<float>(luaL_checknumber(L, 2)));
                    return 0;
                }),

    VIEW_METHOD("dpr",
                {
                    if (*view)
                    {
                        lua_pushnumber(L, (*view)->dpr());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("pageno",
                {
                    lua_pushinteger(L, (*view)->pageNo() + 1);
                    return 1;
                }),

    VIEW_METHOD("goto_page",
                {
                    if (*view)
                        (*view)->GotoPage(luaL_checkinteger(L, 2) - 1);
                    return 0;
                }),

    VIEW_METHOD("open",
                {
                    // open(file, opts) or open({ file =, opts = })
                    if (lua_istable(L, 2))
                    {
                        lua_settop(L, 2);
                        lua_getfield(L, 2, "opts");
                        lua_getfield(L, 2, "file");
                        if (!lua_isstring(L, -1))
                            return luaL_argerror(L, 2, "'file' expected");
                        lua_replace(L, 2); // now: view, file, opts
                    }
                    const char *file   = luaL_checkstring(L, 2);
                    const auto options = checkOpenOptions(L, 3);

                    auto *lektra
                        = *view ? qobject_cast<Lektra *>((*view)->window())
                                : nullptr;
                    if (lektra)
                        lektra->OpenFile(QString::fromUtf8(file), (*view)->id(),
                                         {}, options);
                    return 0;
                }),

    VIEW_METHOD("page_count",
                {
                    lua_pushinteger(L, (*view)->numPages());
                    return 1;
                }),

    VIEW_METHOD("goto_location",
                {
                    if (*view)
                    {
                        auto pageno
                            = static_cast<int>(luaL_checkinteger(L, 2) - 1);
                        auto x = static_cast<float>(luaL_checknumber(L, 3));
                        auto y = static_cast<float>(luaL_checknumber(L, 4));
                        (*view)->GotoLocation({pageno, x, y});
                    }
                    return 0;
                }),

    VIEW_METHOD("location",
                {
                    if (*view)
                    {
                        auto loc = (*view)->CurrentLocation();
                        lua_pushinteger(L, loc.pageno + 1);
                        lua_pushnumber(L, loc.x);
                        lua_pushnumber(L, loc.y);
                        return 3;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("history_back",
                {
                    if (*view)
                        (*view)->GoBackHistory();
                    return 0;
                }),

    VIEW_METHOD("history_forward",
                {
                    if (*view)
                        (*view)->GoForwardHistory();
                    return 0;
                }),

    VIEW_METHOD("zoom",
                {
                    if (*view)
                        lua_pushnumber(L, (*view)->zoom());
                    else
                        lua_pushnil(L);
                    return 1;
                }),

    VIEW_METHOD("set_zoom",
                {
                    if (*view)
                    {
                        auto factor
                            = static_cast<double>(luaL_checknumber(L, 2));
                        (*view)->setZoom(factor);
                    }
                    return 0;
                }),

    VIEW_METHOD(
        "set_fit",
        {
            if (*view)
            {
                auto fit_mode = luaL_checkinteger(L, 2);
                switch (fit_mode)
                {
                    case static_cast<int>(DocumentView::FitMode::Width):
                        (*view)->setFitMode(DocumentView::FitMode::Width);
                        break;
                    case static_cast<int>(DocumentView::FitMode::Height):
                        (*view)->setFitMode(DocumentView::FitMode::Height);
                        break;
                    case static_cast<int>(DocumentView::FitMode::Window):
                        (*view)->setFitMode(DocumentView::FitMode::Window);
                        break;
                    default:
                        return luaL_error(L, "Invalid fit mode: %d", fit_mode);
                }
            }
            return 0;
        }),

    VIEW_METHOD("fit",
                {
                    if (*view)
                        lua_pushinteger(L,
                                        static_cast<int>((*view)->fitMode()));
                    else
                        lua_pushnil(L);
                    return 1;
                }),

    VIEW_METHOD("model",
                {
                    if (*view && (*view)->model())
                    {
                        auto **ud = static_cast<Model **>(
                            lua_newuserdata(L, sizeof(Model *)));
                        *ud = (*view)->model();
                        luaL_getmetatable(L, "ModelMetaTable");
                        lua_setmetatable(L, -2);
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("mode",
                {
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    static const char *names[] = {
                        "none",           "visual_line",   "region_selection",
                        "text_selection", "text_highlight", "annot_select",
                        "annot_rect",     "annot_popup",   "text_underline",
                        "annot_ellipse",  "annot_polygon", "annot_note",
                        "text_squiggly",  "text_strikeout", "annot_redact"};
                    const int mode = static_cast<int>((*view)->selectionMode());
                    lua_pushstring(L, mode >= 0 && mode < int(std::size(names))
                                          ? names[mode]
                                          : "none");
                    return 1;
                }),

    VIEW_METHOD("progress",
                {
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    // the same figure the statusbar shows
                    lua_pushinteger(L, ((*view)->pageNo() + 1) * 100
                                           / std::max(1, (*view)->numPages()));
                    return 1;
                }),

    VIEW_METHOD("set_invert",
                {
                    if (*view)
                        (*view)->setInvertColor(lua_toboolean(L, 2));
                    return 0;
                }),

    VIEW_METHOD("is_modified",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->isModified());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("is_invert",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->invertColor());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("set_mode",
                { return luaL_error(L, "set_mode: not yet implemented"); }),

    VIEW_METHOD("rotation",
                {
                    if (*view)
                    {
                        lua_pushnumber(L, (*view)->model()->rotation());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("set_rotation",
                {
                    if (*view)
                    {
                        const double rotation = luaL_checknumber(L, 2);
                        if (std::fmod(rotation, 90.0) != 0.0)
                            return luaL_argerror(L, 2,
                                                 "multiple of 90 expected");
                        (*view)->setRotation(
                            static_cast<int>(std::fmod(rotation, 360.0)));
                    }
                    return 0;
                }),

    VIEW_METHOD("layout",
                {
                    if (*view)
                        lua_pushinteger(
                            L, static_cast<int>((*view)->layoutMode()));
                    else
                        lua_pushnil(L);
                    return 1;
                }),

    VIEW_METHOD(
        "set_layout",
        {
            if (*view)
            {
                auto layout_mode = luaL_checkinteger(L, 2);
                switch (layout_mode)
                {
                    case static_cast<int>(DocumentView::LayoutMode::SINGLE):
                        (*view)->setLayoutMode(
                            DocumentView::LayoutMode::SINGLE);
                        break;
                    case static_cast<int>(DocumentView::LayoutMode::HORIZONTAL):
                        (*view)->setLayoutMode(
                            DocumentView::LayoutMode::HORIZONTAL);
                        break;
                    case static_cast<int>(DocumentView::LayoutMode::VERTICAL):
                        (*view)->setLayoutMode(
                            DocumentView::LayoutMode::VERTICAL);
                        break;
                    case static_cast<int>(DocumentView::LayoutMode::BOOK):
                        (*view)->setLayoutMode(DocumentView::LayoutMode::BOOK);
                        break;
                    case static_cast<int>(DocumentView::LayoutMode::GRID):
                        (*view)->setLayoutMode(DocumentView::LayoutMode::GRID);
                        break;
                    default:
                        return luaL_error(L, "Invalid layout mode: %d",
                                          layout_mode);
                }
            }

            return 0;
        }),

    VIEW_METHOD("is_portal",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->is_portal());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("set_portal",
                {
                    if (*view)
                    {
                        auto *portal
                            = static_cast<DocumentView *>(lua_touserdata(L, 2));
                        if (portal)
                            (*view)->setPortal(portal);
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    // preview(target): the preview overlay for a link or { page, x, y }
    VIEW_METHOD("preview",
                {
                    PageLocation loc{};
                    QString uri;
                    const int kind = readTarget(L, 2, &loc, &uri);
                    if (!*view)
                        return 0;
                    if (kind == 2)
                    {
                        if (!uri.isEmpty())
                            QDesktopServices::openUrl(QUrl(uri));
                        return 0;
                    }
                    auto *lektra = qobject_cast<Lektra *>((*view)->window());
                    if (lektra)
                        lektra->showPreviewAt(*view, loc);
                    return 0;
                }),

    // open_portal(target) -> View|nil: the portal showing a link or location
    VIEW_METHOD("open_portal",
                {
                    PageLocation loc{};
                    QString uri;
                    const int kind = readTarget(L, 2, &loc, &uri);
                    auto *lektra
                        = *view ? qobject_cast<Lektra *>((*view)->window())
                                : nullptr;
                    DocumentView *portal
                        = (kind == 1 && lektra)
                              ? lektra->openPortalAt(*view, loc)
                              : nullptr;
                    pushViewHandle(L, portal);
                    return 1;
                }),

    VIEW_METHOD("portal",
                {
                    pushViewHandle(L, *view ? (*view)->portal() : nullptr);
                    return 1;
                }),

    VIEW_METHOD("close_portal",
                {
                    if (auto *lektra
                        = *view ? qobject_cast<Lektra *>((*view)->window())
                                : nullptr)
                        lektra->closePortal(*view);
                    return 0;
                }),

    VIEW_METHOD("set_active",
                {
                    if (*view)
                    {
                        bool active = lua_toboolean(L, 2);
                        (*view)->setActive(active);
                    }
                    return 0;
                }),

    VIEW_METHOD("is_active",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->isActive());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("is_visual_line_mode",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->visual_line_mode());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("set_visual_line_mode",
                {
                    if (*view)
                    {
                        bool enabled = lua_toboolean(L, 2);
                        (*view)->set_visual_line_mode(enabled);
                    }
                    return 0;
                }),

    VIEW_METHOD("is_thumbnail_view",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->isThumbnailView());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("has_selection",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->hasTextSelection());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("selection_text",
                {
                    if (*view)
                    {
                        bool formatted = lua_toboolean(L, 2);
                        auto text      = (*view)->selectionText(formatted);
                        lua_pushstring(L, text.toUtf8().constData());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("clear_selection",
                {
                    if (*view)
                        (*view)->ClearTextSelection();
                    return 0;
                }),

    VIEW_METHOD("search",
                {
                    if (*view)
                    {
                        auto term     = luaL_checkstring(L, 2);
                        auto useRegex = lua_toboolean(L, 3);
                        (*view)->Search(term, useRegex);
                    }
                    return 0;
                }),

    VIEW_METHOD("search_below",
                {
                    if (*view)
                    {
                        auto term     = luaL_checkstring(L, 2);
                        auto useRegex = lua_toboolean(L, 3);
                        (*view)->setSearchScope(
                            DocumentView::SearchScope::Below);
                        (*view)->Search(term, useRegex);
                    }
                    return 0;
                }),

    VIEW_METHOD("search_above",
                {
                    if (*view)
                    {
                        auto term     = luaL_checkstring(L, 2);
                        auto useRegex = lua_toboolean(L, 3);
                        (*view)->setSearchScope(
                            DocumentView::SearchScope::Above);
                        (*view)->Search(term, useRegex);
                    }
                    return 0;
                }),

    VIEW_METHOD("search_hit_next",
                {
                    if (*view)
                    {
                        (*view)->NextHit();
                    }
                    return 0;
                }),

    VIEW_METHOD("search_hit_prev",
                {
                    if (*view)
                    {
                        (*view)->PrevHit();
                    }
                    return 0;
                }),

    VIEW_METHOD("search_cancel",
                {
                    if (*view)
                        (*view)->SearchCancel();
                    return 0;
                }),

    VIEW_METHOD("search_hits",
                {
                    lua_newtable(L);
                    if (!*view)
                        return 1;
                    int i = 1;
                    for (const PageLocation &loc :
                         (*view)->searchHitLocations())
                    {
                        lua_newtable(L);
                        lua_pushinteger(L, loc.pageno + 1);
                        lua_setfield(L, -2, "page");
                        lua_pushnumber(L, loc.x);
                        lua_setfield(L, -2, "x");
                        lua_pushnumber(L, loc.y);
                        lua_setfield(L, -2, "y");
                        lua_rawseti(L, -2, i++);
                    }
                    return 1;
                }),

    VIEW_METHOD(
        "find_text",
        {
            // find_text(query, [{regex=, case_sensitive=, whole_word=, pages=,
            //                    limit=}], [callback])
            //   -> {matches...} | nil, error
            // With a callback the text is searched in the background:
            //   -> true | nil, error; later callback(matches | nil, error)
            size_t length       = 0;
            const char *pattern = luaL_checklstring(L, 2, &length);
            // (query, callback) as well
            const int callback = lua_isfunction(L, 3) ? 3 : 4;
            const bool options = callback == 4 && !lua_isnoneornil(L, 3);
            if (options)
                luaL_checktype(L, 3, LUA_TTABLE);
            const bool background = !lua_isnoneornil(L, callback);
            if (background)
                luaL_checktype(L, callback, LUA_TFUNCTION);

            auto failure = [L](const QString &message)
            {
                lua_pushnil(L);
                lua_pushstring(L, message.toUtf8().constData());
                return 2;
            };
            if (!*view)
                return failure(QStringLiteral("the view is closed"));
            DocumentView *doc = *view;
            Model *model      = doc->model();
            const int count   = model->numPages();
            if (count <= 0)
                return failure(QStringLiteral("no document is open"));
            if (!model->supports_text_search())
                return failure(
                    QStringLiteral("this kind of document has no text"));

            Model::TextQuery query;
            query.text
                = QString::fromUtf8(pattern, static_cast<qsizetype>(length));
            if (query.text.isEmpty())
                return failure(QStringLiteral("the query is empty"));
            // As in the search bar
            query.caseSensitive
                = std::any_of(query.text.cbegin(), query.text.cend(),
                              [](QChar c) { return c.isUpper(); });

            if (options)
            {
                lua_getfield(L, 3, "regex");
                query.regex = lua_toboolean(L, -1);
                lua_getfield(L, 3, "whole_word");
                query.wholeWord = lua_toboolean(L, -1);
                lua_getfield(L, 3, "case_sensitive");
                if (!lua_isnil(L, -1))
                    query.caseSensitive = lua_toboolean(L, -1);
                lua_getfield(L, 3, "limit");
                if (!lua_isnil(L, -1))
                {
                    query.limit = static_cast<int>(lua_tointeger(L, -1));
                    if (query.limit < 1)
                        return failure(
                            QStringLiteral("limit is a number from 1"));
                }
                lua_getfield(L, 3, "pages");
                if (!lua_isnil(L, -1))
                {
                    QString problem;
                    query.pages = readPages(L, lua_gettop(L), count,
                                            doc->pageNo(), &problem);
                    if (query.pages.empty())
                        return failure(problem);
                    std::sort(query.pages.begin(), query.pages.end());
                    query.pages.erase(
                        std::unique(query.pages.begin(), query.pages.end()),
                        query.pages.end());
                }
                lua_pop(L, 5);
            }
            if (query.pages.empty())
            {
                query.pages.resize(static_cast<size_t>(count));
                std::iota(query.pages.begin(), query.pages.end(), 0);
            }

            if (query.regex)
            {
                const QRegularExpression re(query.text);
                if (!re.isValid())
                    return failure(
                        QStringLiteral("invalid regular expression: %1")
                            .arg(re.errorString()));
            }

            if (!background)
            {
                pushTextMatches(L, model->findText(query));
                return 1;
            }

            lua_pushvalue(L, callback);
            const int callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
            // Of the window: the callback is called even if the view goes
            using Watcher = QFutureWatcher<std::vector<Model::TextMatch>>;
            auto *watcher = new Watcher(doc->window());
            QObject::connect(watcher, &Watcher::finished, watcher,
                             [L = luaMainState(), callbackRef, watcher]
            {
                watcher->deleteLater();
                lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);
                luaL_unref(L, LUA_REGISTRYINDEX, callbackRef);
                // None if the document was closed or reloaded meanwhile
                if (watcher->future().resultCount() > 0)
                {
                    pushTextMatches(L, watcher->result());
                    lua_pushnil(L);
                }
                else
                {
                    lua_pushnil(L);
                    lua_pushliteral(L, "cancelled");
                }
                if (lua_pcall(L, 2, 0, 0) != LUA_OK)
                {
                    const QString message
                        = QStringLiteral("Lua error in find_text callback: %1")
                              .arg(QString::fromUtf8(lua_tostring(L, -1)));
                    fprintf(stderr, "%s\n", qPrintable(message));
                    logError(message);
                    lua_pop(L, 1);
                }
            });
            watcher->setFuture(model->findTextAsync(query));
            lua_pushboolean(L, 1);
            return 1;
        }),

    VIEW_METHOD("search_hit_count",
                {
                    if (*view)
                    {
                        lua_pushinteger(L,
                                        (*view)->model()->searchMatchesCount());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("file_path",
                {
                    if (*view)
                    {
                        auto path = (*view)->filePath();
                        lua_pushstring(L, path.toUtf8().constData());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("file_type",
                {
                    if (*view)
                    {
                        (*view)->finishProbe();
                        auto type = (*view)->model()->fileTypeToString();
                        lua_pushstring(L, type.toUtf8().constData());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("reload",
                {
                    if (*view)
                        (*view)->reloadFile();
                    return 0;
                }),

    VIEW_METHOD(
        "register",
        {
            if (*view)
            {
                const DispatchType type = checkLuaDispatchType(L, 2);

                luaL_checktype(L, 3, LUA_TFUNCTION);
                lua_pushvalue(L, 3);

                // Store the callback in the registry with a unique key
                int callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);

                // view->addEventListener(DispatchType, CallbackFn)
                (*view)->addEventListener(
                    type, callbackRef, false,
                    [L = luaMainState(), callbackRef,
                     type](DocumentView *, void *data)
                {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);

                    pushLuaEvent(L, type, data);

                    // Call the callback with 1 argument and no return
                    // values
                    if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                    {
                        const char *errorMsg = lua_tostring(L, -1);
                        fprintf(stderr, "Lua callback error: %s\n", errorMsg);
                        logError(QStringLiteral("Lua callback error: %1").arg(QString::fromUtf8(errorMsg)));
                        lua_pop(L, 1);
                    }
                });

                lua_pushinteger(L, callbackRef);
                return 1; // One return value (the handle)
            }

            return 0;
        }),

    VIEW_METHOD("unregister",
                {
                    if (*view)
                    {
                        const DispatchType dtype = checkLuaDispatchType(L, 2);
                        const int handle         = luaL_checkinteger(L, 3);

                        (*view)->removeEventListener(dtype, handle);
                    }
                    return 0;
                }),

    VIEW_METHOD("clear_listeners",
                {
                    if (*view)
                    {
                        const DispatchType dtype = checkLuaDispatchType(L, 2);
                        (*view)->clearEventListeners(dtype);
                    }
                    return 0;
                }),

    VIEW_METHOD(
        "register_context_menu",
        {
            if (*view)
            {
                const char *eventName = luaL_checkstring(L, 2);
                luaL_checktype(L, 3, LUA_TFUNCTION);

                lua_pushvalue(L, 3);
                int callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);

                DocumentView::ContextMenuType menuType;
                if (strcmp(eventName, "TextSelection") == 0)
                    menuType = DocumentView::ContextMenuType::TextSelection;
                else if (strcmp(eventName, "RegionSelection") == 0)
                    menuType = DocumentView::ContextMenuType::RegionSelection;
                else
                    return luaL_error(L, "Unknown context menu type: %s",
                                      eventName);

                (*view)->addContextMenuListener(
                    menuType, callbackRef, false,
                    [L = luaMainState(), callbackRef](DocumentView *v,
                                                      QMenu *menu)
                {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);
                    auto **ud = static_cast<DocumentView **>(
                        lua_newuserdata(L, sizeof(DocumentView *)));
                    *ud = v;
                    luaL_getmetatable(L, "DocumentViewMetaTable");
                    lua_setmetatable(L, -2);

                    QMenu **menu_ud = static_cast<QMenu **>(
                        lua_newuserdata(L, sizeof(QMenu *)));
                    *menu_ud = menu;
                    luaL_setmetatable(L, "LektraMenu");

                    if (lua_pcall(L, 2, 0, 0) != LUA_OK)
                    {
                        const char *errorMsg = lua_tostring(L, -1);
                        fprintf(stderr, "Lua context menu callback error: %s\n",
                                errorMsg);
                        logError(QStringLiteral("Lua context menu callback error: %1").arg(QString::fromUtf8(errorMsg)));
                        lua_pop(L, 1);
                    }
                });

                lua_pushinteger(L, callbackRef);
                return 1;
            }

            return 0;
        }),

    VIEW_METHOD(
        "unregister_context_menu",
        {
            if (*view)
            {
                const char *eventName = luaL_checkstring(L, 2);
                int handle            = luaL_checkinteger(L, 3);

                DocumentView::ContextMenuType menuType;
                if (strcmp(eventName, "TextSelection") == 0)
                    menuType = DocumentView::ContextMenuType::TextSelection;
                else if (strcmp(eventName, "RegionSelection") == 0)
                    menuType = DocumentView::ContextMenuType::RegionSelection;
                else
                    return luaL_error(L, "Unknown context menu type: %s",
                                      eventName);

                (*view)->removeContextMenuListener(menuType, handle);
            }
            return 0;
        }),

    VIEW_METHOD(
        "register_once",
        {
            if (*view)
            {
                // call the event only once
                const DispatchType dtype = checkLuaDispatchType(L, 2);
                luaL_checktype(L, 3, LUA_TFUNCTION);
                lua_pushvalue(L, 3);

                // Store the callback in the registry with a unique key
                int callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);

                (*view)->addEventListener(
                    dtype, callbackRef, true,
                    [L = luaMainState(), callbackRef,
                     dtype](DocumentView *v, void *data)
                {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);

                    pushLuaEvent(L, dtype, data);

                    // Call the callback with 1 argument and no return
                    // values
                    if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                    {
                        const char *errorMsg = lua_tostring(L, -1);
                        fprintf(stderr, "Lua callback error: %s\n", errorMsg);
                        logError(QStringLiteral("Lua callback error: %1").arg(QString::fromUtf8(errorMsg)));
                        lua_pop(L, 1);
                    }

                    // Unregister this callback after it's called once
                    (*v).removeEventListener(dtype, callbackRef);
                });
            }
            return 0;
        }),

    VIEW_METHOD("is_modified",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->isModified());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("is_image",
                {
                    if (*view)
                    {
                        (*view)->finishProbe();
                        lua_pushboolean(L, (*view)->model()->isImage());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("is_animated",
                {
                    if (*view)
                    {
                        (*view)->finishProbe();
                        lua_pushboolean(L, (*view)->model()->isAnimated());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("is_reflowable",
                {
                    if (*view)
                    {
                        (*view)->finishProbe();
                        // The type of the file is still known after closing it
                        const Model *model = (*view)->model();
                        lua_pushboolean(L, !model->filePath().isEmpty()
                                               && model->supports_reflow());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("is_encrypted",
                {
                    if (*view)
                    {
                        (*view)->finishProbe();
                        lua_pushboolean(L, (*view)->model()->needsPassword());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("id",
                {
                    if (*view)
                    {
                        lua_pushinteger(L, (*view)->id());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("spacing",
                {
                    if (*view)
                    {
                        lua_pushnumber(L, (*view)->spacing());
                        return 1;
                    }
                    else
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                }),

    VIEW_METHOD("set_spacing",
                {
                    if (*view)
                    {
                        int spacing = lua_tonumber(L, 2);
                        if (spacing > 0)
                            (*view)->setSpacing(spacing);
                    }

                    return 0;
                }),

    VIEW_METHOD("auto_reload",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->autoReload());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("visual_line_mode",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->visual_line_mode());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("set_visual_line_mode",
                {
                    if (*view)
                    {
                        bool mode = lua_toboolean(L, 2);
                        (*view)->set_visual_line_mode(mode);
                    }

                    return 0;
                }),

    VIEW_METHOD("set_auto_reload",
                {
                    if (*view)
                    {
                        bool auto_reload = lua_toboolean(L, 2);
                        (*view)->setAutoReload(auto_reload);
                    }

                    return 0;
                }),

    VIEW_METHOD("save",
                {
                    if (*view)
                        (*view)->SaveFile();
                    return 0;
                }),

    VIEW_METHOD("save_as",
                {
                    const char *path = luaL_checkstring(L, 2);
                    luaL_argcheck(L, *path, 2, "path expected");
                    lua_pushboolean(
                        L, *view
                               && (*view)->SaveAsFile(QString::fromUtf8(path)));
                    return 1;
                }),

    VIEW_METHOD("extract_text",
                {
                    if (*view)
                    {
                        bool formatted = lua_toboolean(L, 2);
                        auto text      = (*view)->extractText(formatted);
                        lua_pushstring(L, text.toUtf8().constData());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("page_text",
                {
                    // page_text([pageno], [formatted]): the text of a page
                    // (default: the current one), "" if it has none.
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const int pageno
                        = lua_isnoneornil(L, 2)
                              ? (*view)->pageNo()
                              : static_cast<int>(luaL_checkinteger(L, 2) - 1);
                    if (pageno < 0 || pageno >= (*view)->numPages())
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const bool formatted = lua_toboolean(L, 3);
                    const QString text   = (*view)->pageText(pageno, formatted);
                    lua_pushstring(L, text.toUtf8().constData());
                    return 1;
                }),

    VIEW_METHOD("container",
                {
                    if (*view)
                    {
                        auto *container = (*view)->container();
                        if (container)
                        {
                            auto **ud = static_cast<DocumentContainer **>(
                                lua_newuserdata(L,
                                                sizeof(DocumentContainer *)));
                            *ud = container;
                            luaL_getmetatable(L, "ContainerMetaTable");
                            lua_setmetatable(L, -2);
                        }
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    VIEW_METHOD("outline",
                {
                    if (*view)
                    {
                        fz_outline *outline = (*view)->model()->getOutline();
                        push_outline_nodes(L, outline, (*view)->model());
                    }
                    else
                    {
                        lua_pushnil(L);
                    }

                    return 1;
                }),

    // --- links ---------------------------------------------------------
    VIEW_METHOD("links",
                {
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const int pageno
                        = lua_isnoneornil(L, 2)
                              ? (*view)->pageNo()
                              : static_cast<int>(luaL_checkinteger(L, 2) - 1);
                    const auto links = (*view)->model()->pageLinks(pageno);
                    lua_createtable(L, static_cast<int>(links.size()), 0);
                    for (size_t i = 0; i < links.size(); ++i)
                    {
                        pushLink(L, links[i], pageno, static_cast<int>(i));
                        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
                    }
                    return 1;
                }),

    VIEW_METHOD("follow_link",
                {
                    if (!*view)
                        return 0;
                    // A link table (from view:links() or a picked link), or
                    // (page, index).
                    if (lua_istable(L, 2))
                    {
                        Model::LinkInfo info;
                        if (!readLinkInfo(L, 2, &info))
                        {
                            lua_pushboolean(L, 0);
                            return 1;
                        }
                        (*view)->FollowLink(info);
                        lua_pushboolean(L, 1);
                        return 1;
                    }
                    const int pageno
                        = static_cast<int>(luaL_checkinteger(L, 2)) - 1;
                    const int index
                        = static_cast<int>(luaL_checkinteger(L, 3)) - 1;
                    const auto links = (*view)->model()->pageLinks(pageno);
                    if (index < 0 || index >= static_cast<int>(links.size()))
                    {
                        lua_pushboolean(L, 0);
                        return 1;
                    }
                    (*view)->FollowLink(links[index].info);
                    lua_pushboolean(L, 1);
                    return 1;
                }),

    VIEW_METHOD("link_hints",
                {
                    // Starts hint mode in the current tab: "visit" (default)
                    // follows the chosen link, "copy" copies its address, and
                    // "pick" gives the link to the callback (nil if cancelled).
                    auto *lektra = qobject_cast<Lektra *>((*view)->window());
                    if (!lektra || lektra->currentDocument() != *view)
                    {
                        lua_pushboolean(L, 0);
                        return 1;
                    }
                    const QString mode
                        = lua_isnoneornil(L, 2)
                              ? QStringLiteral("visit")
                              : QString::fromUtf8(luaL_checkstring(L, 2));
                    if (mode == "pick")
                    {
                        luaL_checktype(L, 3, LUA_TFUNCTION);
                        lua_pushvalue(L, 3);
                        const int cb_ref = luaL_ref(L, LUA_REGISTRYINDEX);
                        const bool started = lektra->PickLinkKB(
                            [L = luaMainState(),
                             cb_ref](const Model::LinkInfo *info)
                        {
                            lua_rawgeti(L, LUA_REGISTRYINDEX, cb_ref);
                            luaL_unref(L, LUA_REGISTRYINDEX, cb_ref);
                            if (info)
                            {
                                pushLuaLink(L, *info);
                            }
                            else
                                lua_pushnil(L);
                            if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                            {
                                fprintf(stderr,
                                        "Lua error in link_hints callback: "
                                        "%s\n",
                                        lua_tostring(L, -1));
                                lua_pop(L, 1);
                            }
                        });
                        if (!started)
                            luaL_unref(L, LUA_REGISTRYINDEX, cb_ref);
                        lua_pushboolean(L, started);
                        return 1;
                    }
                    if (mode == "copy")
                        lektra->CopyLinkKB();
                    else if (mode == "visit")
                        lektra->VisitLinkKB();
                    else
                        return luaL_error(L, "mode must be \"visit\", "
                                             "\"copy\" or \"pick\"");
                    lua_pushboolean(L, 1);
                    return 1;
                }),

    // --- text selection ------------------------------------------------
    VIEW_METHOD("select_range",
                {
                    if (!*view)
                        return 0;
                    PageLocation a{};
                    PageLocation b{};
                    int pa = 0;
                    int pb = 0;
                    if (lua_istable(L, 2) && lua_istable(L, 3))
                    {
                        readLocation(L, 2, &pa, &a.x, &a.y);
                        readLocation(L, 3, &pb, &b.x, &b.y);
                    }
                    else
                    {
                        pa  = static_cast<int>(luaL_checkinteger(L, 2)) - 1;
                        a.x = static_cast<float>(luaL_checknumber(L, 3));
                        a.y = static_cast<float>(luaL_checknumber(L, 4));
                        pb  = static_cast<int>(luaL_checkinteger(L, 5)) - 1;
                        b.x = static_cast<float>(luaL_checknumber(L, 6));
                        b.y = static_cast<float>(luaL_checknumber(L, 7));
                    }
                    a.pageno = pa;
                    b.pageno = pb;
                    lua_pushboolean(L, (*view)->SelectTextRange(a, b));
                    return 1;
                }),

    VIEW_METHOD("select_region",
                {
                    if (!*view)
                        return 0;
                    const int pageno
                        = static_cast<int>(luaL_checkinteger(L, 2)) - 1;
                    const auto x0 = static_cast<float>(luaL_checknumber(L, 3));
                    const auto y0 = static_cast<float>(luaL_checknumber(L, 4));
                    const auto x1 = static_cast<float>(luaL_checknumber(L, 5));
                    const auto y1 = static_cast<float>(luaL_checknumber(L, 6));
                    PageLocation from{};
                    PageLocation to{};
                    from.pageno = to.pageno = pageno;
                    from.x                  = std::min(x0, x1);
                    from.y                  = std::min(y0, y1);
                    to.x                    = std::max(x0, x1);
                    to.y                    = std::max(y0, y1);
                    lua_pushboolean(L, (*view)->SelectTextRange(from, to));
                    return 1;
                }),

    // --- scrolling and geometry ---------------------------------------
    VIEW_METHOD("scroll",
                {
                    if (*view)
                        (*view)->ScrollBy(
                            static_cast<int>(luaL_optinteger(L, 2, 0)),
                            static_cast<int>(luaL_optinteger(L, 3, 0)));
                    return 0;
                }),

    VIEW_METHOD(
        "export_pages",
        {
            // export_pages(names, [pages], [{dpi=, overwrite=, split=}],
            //              [callback])
            //   -> {paths...} | nil, error
            // With a callback the files are written in the background:
            //   -> true | nil, error; later callback(paths | nil, error)
            auto failure = [L](const char *message)
            {
                lua_pushnil(L);
                lua_pushstring(L, message);
                return 2;
            };
            if (!*view)
                return failure("the view is closed");
            DocumentView *doc = *view;

            // the file name(s): one string, or a list of strings
            QStringList names;
            if (lua_istable(L, 2))
            {
                const int n = static_cast<int>(lua_rawlen(L, 2));
                for (int i = 1; i <= n; ++i)
                {
                    lua_rawgeti(L, 2, i);
                    if (lua_isstring(L, -1))
                        names << QString::fromUtf8(lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
            }
            else
                names << QString::fromUtf8(luaL_checkstring(L, 2));

            // the pages: nothing (the current one), a number, a text
            // like "1-5,8" (or "all"), or a list of numbers; 1-based
            const int count = doc->model() ? doc->model()->numPages() : 0;
            QString problem;
            std::vector<int> pages;
            if (lua_isnoneornil(L, 3))
                pages = {doc->pageNo()};
            else if (pages = readPages(L, 3, count, doc->pageNo(), &problem);
                     pages.empty())
                return failure(qUtf8Printable(problem));

            int dpi        = 150;
            bool overwrite = false;
            bool split     = false;
            if (lua_istable(L, 4))
            {
                lua_getfield(L, 4, "dpi");
                if (lua_isnumber(L, -1))
                    dpi = static_cast<int>(lua_tointeger(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, 4, "overwrite");
                overwrite = lua_toboolean(L, -1);
                lua_pop(L, 1);
                lua_getfield(L, 4, "split");
                split = lua_toboolean(L, -1);
                lua_pop(L, 1);
            }

            QStringList written;
            QString error;
            if (!lua_isnoneornil(L, 5))
            {
                luaL_checktype(L, 5, LUA_TFUNCTION);
                auto *lektra = qobject_cast<Lektra *>(doc->window());
                if (!lektra)
                    return failure("no window");
                PageExport plan;
                if (!doc->planExport(names, pages, dpi, overwrite, split, &plan,
                                     &error))
                    return failure(qUtf8Printable(error));

                lua_pushvalue(L, 5);
                const int callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
                lektra->exportInBackground(
                    doc, std::move(plan), false,
                    [L = luaMainState(),
                     callbackRef](const PageExportResult &result)
                {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);
                    luaL_unref(L, LUA_REGISTRYINDEX, callbackRef);
                    if (result.ok)
                    {
                        lua_newtable(L);
                        for (int i = 0; i < result.written.size(); ++i)
                        {
                            lua_pushstring(
                                L, result.written.at(i).toUtf8().constData());
                            lua_rawseti(L, -2, i + 1);
                        }
                        lua_pushnil(L);
                    }
                    else
                    {
                        lua_pushnil(L);
                        lua_pushstring(L,
                                       result.cancelled
                                           ? "cancelled"
                                           : result.error.toUtf8().constData());
                    }
                    if (lua_pcall(L, 2, 0, 0) != LUA_OK)
                    {
                        const QString message
                            = QStringLiteral(
                                  "Lua error in export_pages callback: %1")
                                  .arg(QString::fromUtf8(lua_tostring(L, -1)));
                        fprintf(stderr, "%s\n", qPrintable(message));
                        logError(message);
                        lua_pop(L, 1);
                    }
                });
                lua_pushboolean(L, 1);
                return 1;
            }

            if (!doc->exportPages(names, pages, dpi, overwrite, &written,
                                  &error, nullptr, split))
                return failure(qUtf8Printable(error));
            lua_newtable(L);
            for (int i = 0; i < written.size(); ++i)
            {
                lua_pushstring(L, written.at(i).toUtf8().constData());
                lua_rawseti(L, -2, i + 1);
            }
            return 1;
        }),

    VIEW_METHOD("scroll_to",
                {
                    if (*view)
                    {
                        const QPoint cur = (*view)->scrollPosition();
                        (*view)->ScrollTo(
                            static_cast<int>(luaL_optinteger(L, 2, cur.x())),
                            static_cast<int>(luaL_optinteger(L, 3, cur.y())));
                    }
                    return 0;
                }),

    VIEW_METHOD("scroll_position",
                {
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const QPoint pos = (*view)->scrollPosition();
                    const QPoint max = (*view)->scrollMaximum();
                    lua_pushinteger(L, pos.x());
                    lua_pushinteger(L, pos.y());
                    lua_pushinteger(L, max.x());
                    lua_pushinteger(L, max.y());
                    return 4;
                }),

    VIEW_METHOD("visible_pages",
                {
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const auto pages = (*view)->VisiblePages();
                    lua_createtable(L, static_cast<int>(pages.size()), 0);
                    for (size_t i = 0; i < pages.size(); ++i)
                    {
                        lua_pushinteger(L, pages[i] + 1);
                        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
                    }
                    return 1;
                }),

    VIEW_METHOD("page_size",
                {
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const int pageno
                        = lua_isnoneornil(L, 2)
                              ? (*view)->pageNo()
                              : static_cast<int>(luaL_checkinteger(L, 2) - 1);
                    if (pageno < 0 || pageno >= (*view)->numPages())
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const QSizeF dim
                        = (*view)->model()->pageSizePts(pageno, true);
                    lua_pushnumber(L, dim.width());
                    lua_pushnumber(L, dim.height());
                    return 2;
                }),

    VIEW_METHOD("page_sizes",
                {
                    // {{width=, height=, known=}, ...}. Sizes of pages that
                    // were never loaded are the document default (known =
                    // false); use page_size() for an exact value.
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    Model *model    = (*view)->model();
                    const int count = (*view)->numPages();
                    const int first = std::max<int>(
                        1, static_cast<int>(luaL_optinteger(L, 2, 1)));
                    const int last = std::min<int>(
                        count, static_cast<int>(luaL_optinteger(L, 3, count)));
                    lua_createtable(L, std::max(0, last - first + 1), 0);
                    int n = 0;
                    for (int p = first; p <= last; ++p)
                    {
                        bool known = false;
                        const QSizeF dim
                            = model->pageSizePts(p - 1, false, &known);
                        lua_createtable(L, 0, 3);
                        lua_pushnumber(L, dim.width());
                        lua_setfield(L, -2, "width");
                        lua_pushnumber(L, dim.height());
                        lua_setfield(L, -2, "height");
                        lua_pushboolean(L, known);
                        lua_setfield(L, -2, "known");
                        lua_rawseti(L, -2, ++n);
                    }
                    return 1;
                }),

    VIEW_METHOD("annotations",
                {
                    // annotations([page]): the annotations of a page, or of
                    // the whole document without a page.
                    if (!*view)
                        return annotFail(L, "no active view");
                    Model *model = (*view)->model();
                    if (!model->supports_annotations())
                        return annotFail(
                            L, "annotations are not supported for this file");

                    int first = 0, last = (*view)->numPages() - 1;
                    if (!lua_isnoneornil(L, 2))
                    {
                        first = last = annotPage(L, *view, 2);
                        if (first < 0)
                            return annotFail(L, "page out of range");
                    }

                    lua_newtable(L);
                    int n = 0;
                    for (int page0 = first; page0 <= last; ++page0)
                        for (const auto &a : model->annotationInfos(page0))
                        {
                            pushAnnotation(L, page0, a);
                            lua_rawseti(L, -2, ++n);
                        }
                    return 1;
                }),

    VIEW_METHOD(
        "add_highlight",
        {
            // add_highlight(page, rects, [opts]) -> id
            // rects: {x, y, w, h} in page points, or a list of them
            // (one per line); opts: color, comment.
            if (!*view)
                return annotFail(L, "no active view");
            Model *model = (*view)->model();
            if (!model->supports_annotations())
                return annotFail(L,
                                 "annotations are not supported for this file");
            const int page0 = annotPage(L, *view, 2);
            if (page0 < 0)
                return annotFail(L, "page out of range");
            luaL_checktype(L, 3, LUA_TTABLE);

            std::vector<fz_rect> rects;
            fz_rect single;
            // one rectangle, or a list of them
            lua_rawgeti(L, 3, 1);
            const bool isList = lua_istable(L, -1);
            lua_pop(L, 1);
            if (isList)
            {
                const int count = static_cast<int>(lua_objlen(L, 3));
                for (int i = 1; i <= count; ++i)
                {
                    lua_rawgeti(L, 3, i);
                    fz_rect r;
                    const bool ok = readRect(L, lua_gettop(L), r);
                    lua_pop(L, 1);
                    if (!ok)
                        return annotFail(L,
                                         "a rect needs numbers x, y, w and h");
                    rects.push_back(r);
                }
            }
            else if (readRect(L, 3, single))
                rects.push_back(single);
            if (rects.empty())
                return annotFail(L, "no rectangle given");

            std::vector<fz_quad> quads;
            quads.reserve(rects.size());
            for (const fz_rect &r : rects)
                quads.push_back(
                    {{r.x0, r.y0}, {r.x1, r.y0}, {r.x0, r.y1}, {r.x1, r.y1}});

            auto *command = new TextHighlightAnnotationCommand(
                model, page0, quads, optString(L, 4, "comment"), nullptr,
                optColor(L, 4));
            model->undoStack()->push(command);
            if (command->objNum() < 0)
                return annotFail(L, "could not add the highlight");
            lua_pushinteger(L, command->objNum());
            return 1;
        }),

    VIEW_METHOD("add_note",
                {
                    // add_note(page, x, y, text) -> id
                    if (!*view)
                        return annotFail(L, "no active view");
                    Model *model = (*view)->model();
                    if (!model->supports_annotations())
                        return annotFail(
                            L, "annotations are not supported for this file");
                    const int page0 = annotPage(L, *view, 2);
                    if (page0 < 0)
                        return annotFail(L, "page out of range");
                    const float x = static_cast<float>(luaL_checknumber(L, 3));
                    const float y = static_cast<float>(luaL_checknumber(L, 4));
                    const QString text
                        = QString::fromUtf8(luaL_checkstring(L, 5));
                    if (text.isEmpty())
                        return annotFail(L, "a note needs some text");

                    constexpr float size = 24.0f;
                    auto *command        = new TextAnnotationCommand(
                        model, page0, {x, y, x + size, y + size}, text);
                    model->undoStack()->push(command);
                    if (command->objNum() < 0)
                        return annotFail(L, "could not add the note");
                    lua_pushinteger(L, command->objNum());
                    return 1;
                }),

    VIEW_METHOD("add_rect",
                {
                    // add_rect(page, rect, [opts]) -> id; opts: comment.
                    if (!*view)
                        return annotFail(L, "no active view");
                    Model *model = (*view)->model();
                    if (!model->supports_annotations())
                        return annotFail(
                            L, "annotations are not supported for this file");
                    const int page0 = annotPage(L, *view, 2);
                    if (page0 < 0)
                        return annotFail(L, "page out of range");
                    fz_rect rect;
                    if (!readRect(L, 3, rect))
                        return annotFail(L,
                                         "a rect needs numbers x, y, w and h");

                    auto *command = new RectAnnotationCommand(
                        model, page0, rect, optString(L, 4, "comment"));
                    model->undoStack()->push(command);
                    if (command->objNum() < 0)
                        return annotFail(L, "could not add the rectangle");
                    lua_pushinteger(L, command->objNum());
                    return 1;
                }),

    VIEW_METHOD("remove_annotation",
                {
                    // remove_annotation(page, id) -> true if it existed.
                    if (!*view)
                        return annotFail(L, "no active view");
                    Model *model = (*view)->model();
                    if (!model->supports_annotations())
                        return annotFail(
                            L, "annotations are not supported for this file");
                    const int page0 = annotPage(L, *view, 2);
                    if (page0 < 0)
                        return annotFail(L, "page out of range");
                    const int id = static_cast<int>(luaL_checkinteger(L, 3));
                    if (!annotationExists(model, page0, id))
                    {
                        lua_pushboolean(L, 0);
                        return 1;
                    }
                    model->undoStack()->push(new DeleteAnnotationsCommand(
                        model, page0, QSet<int>{id}));
                    lua_pushboolean(L, 1);
                    return 1;
                }),

    VIEW_METHOD("set_annotation",
                {
                    // set_annotation(page, id, {comment=, color=}) -> true if
                    // it existed. Not part of the undo history.
                    if (!*view)
                        return annotFail(L, "no active view");
                    Model *model = (*view)->model();
                    if (!model->supports_annotations())
                        return annotFail(
                            L, "annotations are not supported for this file");
                    const int page0 = annotPage(L, *view, 2);
                    if (page0 < 0)
                        return annotFail(L, "page out of range");
                    const int id = static_cast<int>(luaL_checkinteger(L, 3));
                    luaL_checktype(L, 4, LUA_TTABLE);
                    if (!annotationExists(model, page0, id))
                    {
                        lua_pushboolean(L, 0);
                        return 1;
                    }

                    lua_getfield(L, 4, "comment");
                    if (lua_isstring(L, -1))
                        model->addAnnotComment(
                            page0, id, QString::fromUtf8(lua_tostring(L, -1)));
                    lua_pop(L, 1);

                    const QColor color = optColor(L, 4);
                    if (color.isValid())
                        model->annotChangeColor(page0, id, color);
                    lua_pushboolean(L, 1);
                    return 1;
                }),

    VIEW_METHOD("history_stack",
                {
                    // history_stack() -> { {pageno=, x=, y=}, ... }, current
                    // The jump locations of the view in the order they were
                    // made, and the position of the current one in the list
                    // (0 if there is none).
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const auto &history = (*view)->locationHistory();
                    lua_createtable(L, static_cast<int>(history.size()), 0);
                    for (size_t i = 0; i < history.size(); ++i)
                    {
                        lua_createtable(L, 0, 3);
                        lua_pushinteger(L, history[i].pageno + 1);
                        lua_setfield(L, -2, "pageno");
                        lua_pushnumber(L, history[i].x);
                        lua_setfield(L, -2, "x");
                        lua_pushnumber(L, history[i].y);
                        lua_setfield(L, -2, "y");
                        lua_rawseti(L, -2, static_cast<int>(i) + 1);
                    }
                    lua_pushinteger(L, (*view)->locationHistoryIndex() + 1);
                    return 2;
                }),

    VIEW_METHOD(
        "set_mark",
        {
            // set_mark(char): marks the current location. a-z belong to
            // this view, A-Z are global.
            const char *key = luaL_checkstring(L, 2);
            if (!*view || !*key)
                return luaL_error(
                    L, "a mark needs a name: a-z, or A-Z for a global one");
            auto *lektra = qobject_cast<Lektra *>((*view)->window());
            lua_pushboolean(
                L, lektra && lektra->setMarkFor(*view, QString::fromUtf8(key)));
            return 1;
        }),

    VIEW_METHOD(
        "goto_mark",
        {
            // goto_mark(char) -> true if there is such a mark
            const char *key = luaL_checkstring(L, 2);
            if (!*view || !*key)
                return luaL_error(
                    L, "a mark needs a name: a-z, or A-Z for a global one");
            auto *lektra = qobject_cast<Lektra *>((*view)->window());
            lua_pushboolean(
                L, lektra && lektra->gotoMarkIn(*view, QString::fromUtf8(key)));
            return 1;
        }),

    VIEW_METHOD("image_metadata",
                {
                    // image_metadata() -> { width=, height=, format=,
                    // animated=, frames=, dpi_x=, dpi_y=, exif={} }
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    Model::ImageMetadata meta;
                    if (!(*view)->model()->imageMetadata(meta))
                    {
                        lua_pushnil(L);
                        lua_pushstring(L, "the document is not an image");
                        return 2;
                    }

                    lua_createtable(L, 0, 8);
                    lua_pushinteger(L, meta.width);
                    lua_setfield(L, -2, "width");
                    lua_pushinteger(L, meta.height);
                    lua_setfield(L, -2, "height");
                    const QByteArray format = meta.format.toUtf8();
                    lua_pushstring(L, format.constData());
                    lua_setfield(L, -2, "format");
                    lua_pushboolean(L, meta.animated);
                    lua_setfield(L, -2, "animated");
                    lua_pushinteger(L, meta.frames);
                    lua_setfield(L, -2, "frames");
                    if (meta.dpi_x > 0 && meta.dpi_y > 0)
                    {
                        lua_pushnumber(L, meta.dpi_x);
                        lua_setfield(L, -2, "dpi_x");
                        lua_pushnumber(L, meta.dpi_y);
                        lua_setfield(L, -2, "dpi_y");
                    }
                    lua_createtable(L, 0, static_cast<int>(meta.exif.size()));
                    for (const auto &[tag, value] : meta.exif)
                    {
                        const QByteArray k = tag.toUtf8();
                        const QByteArray v = value.toUtf8();
                        lua_pushlstring(L, v.constData(),
                                        static_cast<size_t>(v.size()));
                        lua_setfield(L, -2, k.constData());
                    }
                    lua_setfield(L, -2, "exif");
                    return 1;
                }),

    VIEW_METHOD("scene_to_page",
                {
                    // scene_to_page(x, y) -> pageno, page_x, page_y
                    // (nil if the point is not on a page)
                    const double x = luaL_checknumber(L, 2);
                    const double y = luaL_checknumber(L, 3);
                    int pageno     = -1;
                    QPointF point;
                    if (!*view
                        || !(*view)->scenePosToPage(QPointF(x, y), pageno,
                                                    point))
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    lua_pushinteger(L, pageno + 1);
                    lua_pushnumber(L, point.x());
                    lua_pushnumber(L, point.y());
                    return 3;
                }),

    VIEW_METHOD("page_to_scene",
                {
                    // page_to_scene(pageno, x, y) -> scene_x, scene_y
                    const lua_Integer page = luaL_checkinteger(L, 2);
                    const double x         = luaL_checknumber(L, 3);
                    const double y         = luaL_checknumber(L, 4);
                    if (!*view)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    if (page < 1 || page > (*view)->numPages())
                    {
                        lua_pushnil(L);
                        lua_pushstring(L, "page out of range");
                        return 2;
                    }
                    QPointF scene;
                    if (!(*view)->pagePosToScene(static_cast<int>(page) - 1,
                                                 QPointF(x, y), scene))
                    {
                        lua_pushnil(L);
                        lua_pushstring(
                            L, "the page is not loaded (it is not near the "
                               "visible pages)");
                        return 2;
                    }
                    lua_pushnumber(L, scene.x());
                    lua_pushnumber(L, scene.y());
                    return 2;
                }),

    VIEW_METHOD("detach_to_window",
                {
                    // detach_to_window() -> true if the split was moved
                    lua_pushboolean(L, *view && (*view)->detachToWindow());
                    return 1;
                }),

    VIEW_METHOD("detach_to_tab",
                {
                    // detach_to_tab() -> true if the split was moved
                    lua_pushboolean(L, *view && (*view)->detachToTab());
                    return 1;
                }),

    VIEW_METHOD(
        "print",
        {
            // print([opts], [callback]) -> true once printing has started
            if (!*view)
            {
                lua_pushnil(L);
                lua_pushstring(L, "no active view");
                return 2;
            }
            auto *lektra = qobject_cast<Lektra *>((*view)->window());
            if (!lektra)
            {
                lua_pushnil(L);
                lua_pushstring(L, "no window");
                return 2;
            }

            PrintRequest request;
            int callbackIndex = 0;
            if (lua_istable(L, 2))
            {
                const auto text = [&](const char *name)
                {
                    lua_getfield(L, 2, name);
                    const QString value = lua_isstring(L, -1)
                                              ? QString::fromUtf8(
                                                    lua_tostring(L, -1))
                                              : QString();
                    lua_pop(L, 1);
                    return value;
                };
                request.printer = text("printer");
                request.file    = text("file");
                request.pages   = text("pages");

                lua_getfield(L, 2, "copies");
                if (lua_isnumber(L, -1))
                    request.copies = static_cast<int>(lua_tointeger(L, -1));
                lua_pop(L, 1);

                lua_getfield(L, 2, "dpi");
                if (lua_isnumber(L, -1))
                    request.dpi = lua_tonumber(L, -1);
                lua_pop(L, 1);

                lua_getfield(L, 2, "grayscale");
                request.grayscale = lua_toboolean(L, -1);
                lua_pop(L, 1);

                lua_getfield(L, 2, "dialog");
                request.dialog = lua_toboolean(L, -1);
                lua_pop(L, 1);

                if (!lua_isnoneornil(L, 3))
                {
                    luaL_checktype(L, 3, LUA_TFUNCTION);
                    callbackIndex = 3;
                }
            }
            else if (lua_isfunction(L, 2))
                callbackIndex = 2;
            else if (!lua_isnoneornil(L, 2))
                return luaL_argerror(L, 2, "table or function expected");

            int callbackRef = LUA_NOREF;
            if (callbackIndex)
            {
                lua_pushvalue(L, callbackIndex);
                callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
            }

            lektra->printDocument(
                *view, request,
                [L = luaMainState(), callbackRef](bool ok,
                                                  const QString &message)
            {
                if (callbackRef == LUA_NOREF)
                {
                    if (!ok && !message.isEmpty())
                    {
                        fprintf(stderr, "print: %s\n", qPrintable(message));
                        logError(QStringLiteral("print: %1").arg(message));
                    }
                    return;
                }

                lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);
                luaL_unref(L, LUA_REGISTRYINDEX, callbackRef);
                lua_pushboolean(L, ok);
                if (ok)
                    lua_pushnil(L);
                else
                    lua_pushstring(L, message.isEmpty()
                                          ? "cancelled"
                                          : message.toUtf8().constData());
                if (lua_pcall(L, 2, 0, 0) != LUA_OK)
                {
                    fprintf(stderr, "Lua error in print callback: %s\n",
                            lua_tostring(L, -1));
                    logError(QStringLiteral("Lua error in print callback: %1").arg(QString::fromUtf8(lua_tostring(L, -1))));
                    lua_pop(L, 1);
                }
            });

            lua_pushboolean(L, 1);
            return 1;
        }),

    VIEW_METHOD("export_highlights",
                {
                    if (!*view)
                    {
                        lua_pushnil(L);
                        lua_pushstring(L, "no active view");
                        return 2;
                    }

                    const char *path = luaL_checkstring(L, 2);
                    const bool ok    = (*view)->model()->exportTextHighlights(
                        QString::fromUtf8(path));

                    if (!ok)
                    {
                        lua_pushnil(L);
                        lua_pushstring(L, "failed to write file");
                        return 2;
                    }

                    lua_pushboolean(L, 1);
                    return 1;
                }),

    VIEW_METHOD(
        "region_select",
        {
            luaL_checktype(L, 2, LUA_TFUNCTION);
            if (!*view)
                return 0;
            lua_pushvalue(L, 2);
            int cb_ref = luaL_ref(L, LUA_REGISTRYINDEX);

            DocumentView *self = *view;
            self->startRegionSelect(
                [L = luaMainState(), cb_ref, self](QRectF area)
            {
                lua_rawgeti(L, LUA_REGISTRYINDEX, cb_ref);
                luaL_unref(L, LUA_REGISTRYINDEX, cb_ref);

                // {page=, x=, y=, w=, h=} in page points, or nil
                int pageno = -1;
                QRectF rect;
                if (self->regionToPage(area, pageno, rect))
                {
                    pushRectTable(L, fz_rect{float(rect.left()),
                                             float(rect.top()),
                                             float(rect.right()),
                                             float(rect.bottom())});
                    lua_pushinteger(L, pageno + 1);
                    lua_setfield(L, -2, "page");
                }
                else
                    lua_pushnil(L);

                if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                {
                    fprintf(stderr, "Lua error in region_select callback: %s\n",
                            lua_tostring(L, -1));
                    logError(QStringLiteral("Lua error in region_select callback: %1").arg(QString::fromUtf8(lua_tostring(L, -1))));
                    lua_pop(L, 1);
                }
            }, {}, [L = luaMainState(), cb_ref]()
            { luaL_unref(L, LUA_REGISTRYINDEX, cb_ref); });
            return 0;
        }),

    // Same interaction as region_select, but instead of the selected
    // rect, the callback is passed the selected region rendered as a
    // base64-encoded PNG string (empty string if the region didn't map
    // onto a rendered page) — handy for feeding a screenshot region to an
    // OCR/vision-model API or saving it out via io.open + a base64 decoder.
    // view:opt() -> this view's local options. Writes affect only this view;
    // lektra.opt sets the global default and the current view.
    VIEW_METHOD("opt",
                {
                    auto *lektra
                        = *view ? qobject_cast<Lektra *>((*view)->window())
                                : nullptr;
                    if (!lektra)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    lektra->pushViewOptTable(L, *view);
                    return 1;
                }),

    VIEW_METHOD("opt_reset",
                {
                    // opt_reset([section]): the local options (all, or the
                    // section) go back to what a new view would start with
                    auto *lektra
                        = *view ? qobject_cast<Lektra *>((*view)->window())
                                : nullptr;
                    if (!lektra)
                    {
                        lua_pushnil(L);
                        return 1;
                    }
                    const QString section
                        = lua_isnoneornil(L, 2)
                              ? QString()
                              : QString::fromUtf8(luaL_checkstring(L, 2));
                    if (!lektra->resetViewOptions(*view, section))
                        return luaL_error(L, "unknown option section \"%s\"",
                                          qPrintable(section));
                    lua_pushboolean(L, 1);
                    return 1;
                }),

    VIEW_METHOD("region_select_image",
                {
                    luaL_checktype(L, 2, LUA_TFUNCTION);
                    lua_pushvalue(L, 2);
                    int cb_ref = luaL_ref(L, LUA_REGISTRYINDEX);

                    DocumentView *self = *view;
                    (*view)->startRegionSelect(
                        [L = luaMainState(), cb_ref, self](QRectF area)
                    {
                        lua_rawgeti(L, LUA_REGISTRYINDEX, cb_ref);
                        luaL_unref(L, LUA_REGISTRYINDEX, cb_ref);

                        QByteArray bytes;
                        if (self)
                        {
                            const QImage img = self->regionImage(area);
                            if (!img.isNull())
                            {
                                QBuffer buf(&bytes);
                                buf.open(QIODevice::WriteOnly);
                                img.save(&buf, "PNG");
                            }
                        }
                        const QByteArray b64 = bytes.toBase64();
                        lua_pushlstring(L, b64.constData(), b64.size());

                        if (lua_pcall(L, 1, 0, 0) != LUA_OK)
                        {
                            fprintf(stderr,
                                    "Lua error in region_select_image "
                                    "callback: %s\n",
                                    lua_tostring(L, -1));
                            lua_pop(L, 1);
                        }
                    }, {}, [L = luaMainState(), cb_ref]()
                    { luaL_unref(L, LUA_REGISTRYINDEX, cb_ref); });
                    return 0;
                }),

    VIEW_METHOD(
        "render_region",
        {
            // render_region(pageno, [rect], [{dpi=, format=, quality=, file=}],
            //               [callback])
            //   -> bytes or path | nil, error
            // With a callback the page is drawn in the background:
            //   -> true | nil, error; later callback(bytes or path | nil, error)
            const lua_Integer page = luaL_checkinteger(L, 2);
            // (pageno, rect, callback) as well
            const int callback = lua_isfunction(L, 4) ? 4 : 5;
            const bool options = callback == 5 && !lua_isnoneornil(L, 4);
            if (options)
                luaL_checktype(L, 4, LUA_TTABLE);
            const bool background = !lua_isnoneornil(L, callback);
            if (background)
                luaL_checktype(L, callback, LUA_TFUNCTION);

            if (!*view)
                return annotFail(L, "the view is closed");
            DocumentView *doc = *view;
            Model *model      = doc->model();
            if (model->numPages() <= 0)
                return annotFail(L, "no document is open");
            if (model->isImage())
                return annotFail(L, "image files have no regions to render");
            if (page < 1 || page > model->numPages())
                return annotFail(L, "the page does not exist");

            RegionRequest request;
            request.pageno = static_cast<int>(page) - 1;
            if (!lua_isnoneornil(L, 3))
            {
                if (!readRect(L, 3, request.rect))
                    return annotFail(
                        L, "the rectangle is {x=, y=, w=, h=} or {x, y, w, h}");
                if (!(request.rect.x1 > request.rect.x0
                      && request.rect.y1 > request.rect.y0))
                    return annotFail(L, "the rectangle has no size");
                request.wholePage = false;
            }
            if (options)
            {
                lua_getfield(L, 4, "dpi");
                if (!lua_isnil(L, -1))
                    request.dpi = lua_tonumber(L, -1);
                lua_getfield(L, 4, "quality");
                if (!lua_isnil(L, -1))
                    request.quality = static_cast<int>(lua_tointeger(L, -1));
                lua_getfield(L, 4, "file");
                request.file = lua_toboolean(L, -1);
                lua_getfield(L, 4, "format");
                if (!lua_isnil(L, -1))
                {
                    const char *name = lua_tostring(L, -1);
                    request.jpeg     = name
                                   && (strcmp(name, "jpeg") == 0
                                       || strcmp(name, "jpg") == 0);
                    if (!request.jpeg && !(name && strcmp(name, "png") == 0))
                        return annotFail(L, "format is \"png\" or \"jpeg\"");
                }
                lua_pop(L, 4);
            }
            if (!(request.dpi > 0))
                return annotFail(L, "dpi is a number above 0");
            if (request.quality < 1 || request.quality > 100)
                return annotFail(L, "quality is a number from 1 to 100");

            auto cancel = std::make_shared<RenderCancel>();
            if (!background)
                return pushRegion(L, doc->window(), request,
                                  renderRegion(model, request, cancel));

            lua_pushvalue(L, callback);
            const int callbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
            auto result           = std::make_shared<RegionResult>();
            // Of the window: the callback is called even if the view goes
            QWidget *window = doc->window();
            auto *watcher   = new QFutureWatcher<void>(window);
            QObject::connect(watcher, &QFutureWatcher<void>::finished, watcher,
                             [L = luaMainState(), callbackRef, watcher, window,
                              request, result, cancel]
            {
                watcher->deleteLater();
                lua_rawgeti(L, LUA_REGISTRYINDEX, callbackRef);
                luaL_unref(L, LUA_REGISTRYINDEX, callbackRef);
                const int values = pushRegion(L, window, request, *result);
                if (lua_pcall(L, values, 0, 0) != LUA_OK)
                {
                    const QString message
                        = QStringLiteral(
                              "Lua error in render_region callback: %1")
                              .arg(QString::fromUtf8(lua_tostring(L, -1)));
                    fprintf(stderr, "%s\n", qPrintable(message));
                    logError(message);
                    lua_pop(L, 1);
                }
            });
            // Closing the document sets `cancel` and waits for it to stop
            watcher->setFuture(model->startExport(
                [model, request, result, cancel]
            { *result = renderRegion(model, request, cancel); }, cancel));
            lua_pushboolean(L, 1);
            return 1;
        }),

    VIEW_METHOD("narrow_to_region",
                {
                    if (*view)
                        (*view)->NarrowToRegion();
                    return 0;
                }),

    VIEW_METHOD("narrow_to_pages",
                {
                    if (*view)
                    {
                        auto start = luaL_checkinteger(L, 2);
                        auto end   = luaL_checkinteger(L, 3);
                        (*view)->NarrowToPages(static_cast<int>(start),
                                               static_cast<int>(end));
                    }
                    return 0;
                }),

    VIEW_METHOD("narrow_to_section",
                {
                    if (*view)
                    {
                        auto title = luaL_checkstring(L, 2);
                        (*view)->NarrowToSectionByTitle(
                            QString::fromUtf8(title));
                    }
                    return 0;
                }),

    VIEW_METHOD("widen_region",
                {
                    if (*view)
                        (*view)->WidenRegion();
                    return 0;
                }),

    VIEW_METHOD("is_narrowed",
                {
                    if (*view)
                    {
                        lua_pushboolean(L, (*view)->isNarrowed());
                        return 1;
                    }
                    lua_pushnil(L);
                    return 1;
                }),

    VIEW_METHOD("rotate_clock",
                {
                    if (*view)
                        (*view)->RotateClock();
                    return 0;
                }),

    VIEW_METHOD("rotate_anticlock",
                {
                    if (*view)
                        (*view)->RotateAnticlock();
                    return 0;
                }),

    VIEW_METHOD("flip_horizontal",
                {
                    if (*view)
                        (*view)->FlipH();
                    return 0;
                }),

    VIEW_METHOD("flip_vertical",
                {
                    if (*view)
                        (*view)->FlipV();
                    return 0;
                }),

    {nullptr, nullptr}}; // end point

#undef VIEW_METHOD

static void
registerDocumentView(lua_State *L)
{
    // 1. Create the metatable
    luaL_newmetatable(L, "DocumentViewMetaTable");

    // 2. The methods, in a table of their own: were __index the metatable
    // itself, `object.__index` would hand it to sandboxed scripts
    lua_newtable(L);
    luaL_setfuncs(L, DocumentViewMethods, 0);
    lua_setfield(L, -2, "__index");

    lua_pop(L, 1);
}
} // namespace

void
pushLuaLink(lua_State *L, const Model::LinkInfo &info)
{
    lua_newtable(L);
    lua_pushinteger(L, info.source_page + 1);
    lua_setfield(L, -2, "page");
    pushLinkInfo(L, info);
}

// Register the DocumentView* type with lua
void
Lektra::initLuaView() noexcept
{
    registerDocumentView(m_L);

    lua_newtable(m_L);

    // lektra.view.current() -> View
    lua_pushlightuserdata(m_L, this);
    lua_pushcclosure(m_L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));
        auto *currentView = lektra->currentDocument();
        if (currentView)
        {
            auto **ud = static_cast<DocumentView **>(
                lua_newuserdata(L, sizeof(DocumentView *)));
            *ud = lektra->currentDocument();
            luaL_getmetatable(L, "DocumentViewMetaTable");
            lua_setmetatable(L, -2);
        }
        else
            lua_pushnil(L);
        return 1;
    }, 1);
    lua_setfield(m_L, -2, "current");

    // lektra.view.get(id) -> View or nil
    lua_pushlightuserdata(m_L, this);
    lua_pushcclosure(m_L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));
        auto id    = static_cast<DocumentView::Id>(luaL_checkinteger(L, 1));
        auto *view = lektra->get_view_by_id(id);
        if (view)
        {
            auto **ud = static_cast<DocumentView **>(
                lua_newuserdata(L, sizeof(DocumentView *)));
            *ud = view;
            luaL_getmetatable(L, "DocumentViewMetaTable");
            lua_setmetatable(L, -2);
        }
        else
        {
            lua_pushnil(L);
        }
        return 1;
    }, 1);
    lua_setfield(m_L, -2, "get");

    // lektra.view.list([tab]) -> table of View (tab is 1-based)
    lua_pushlightuserdata(m_L, this);
    lua_pushcclosure(m_L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));
        // 1-based tab number; the current tab without an argument
        const int tab_index
            = lua_isnoneornil(L, 1)
                  ? lektra->m_tab_widget->currentIndex()
                  : static_cast<int>(luaL_checkinteger(L, 1)) - 1;
        auto container = qobject_cast<DocumentContainer *>(
            lektra->m_tab_widget->widget(tab_index));
        if (!container)
        {
            lua_pushnil(L);
            return 1;
        }
        auto views = container->getAllViews();
        lua_newtable(L);
        int index = 1;
        for (auto *view : views)
        {
            auto **ud = static_cast<DocumentView **>(
                lua_newuserdata(L, sizeof(DocumentView *)));
            *ud = view;
            luaL_getmetatable(L, "DocumentViewMetaTable");
            lua_setmetatable(L, -2);
            lua_rawseti(L, -2, index++);
        }
        return 1;
    }, 1);
    lua_setfield(m_L, -2, "list");

    // lektra.view.sync(ids) -> syncs the given views (by id)
    lua_pushlightuserdata(m_L, this);
    lua_pushcclosure(m_L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));
        if (!lua_istable(L, 1))
        {
            return luaL_error(L, "Expected a table of view IDs");
        }

        std::vector<DocumentView::Id> ids;
        lua_pushnil(L); // first key
        while (lua_next(L, 1) != 0)
        {
            if (lua_isnumber(L, -1))
            {
                ids.push_back(
                    static_cast<DocumentView::Id>(lua_tointeger(L, -1)));
            }
            lua_pop(L, 1); // remove value, keep key for next iteration
        }

        lua_pushboolean(L, lektra->sync_views(ids));
        return 1;
    }, 1);
    lua_setfield(m_L, -2, "sync");

    // lektra.view.unsync() -> stops syncing the views of the current tab
    lua_pushlightuserdata(m_L, this);
    lua_pushcclosure(m_L, [](lua_State *L) -> int
    {
        static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)))
            ->StopSyncViews();
        return 0;
    }, 1);
    lua_setfield(m_L, -2, "unsync");

    // lektra.view.pick_views() -> ids of the views the user picked, or nil.
    // Waits for the choice (numbers are drawn on the views of the current tab)
    lua_pushlightuserdata(m_L, this);
    lua_pushcclosure(m_L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));
        DocumentView *doc = lektra->currentDocument();
        if (!doc || !doc->container())
        {
            lua_pushnil(L);
            return 1;
        }

        ViewPickOverlay *overlay = doc->container()->pickViews();
        if (!overlay)
        {
            lua_pushnil(L); // a pick is already going on
            return 1;
        }

        QEventLoop loop;
        bool accepted = false;
        std::vector<DocumentView::Id> ids;
        QObject::connect(overlay, &ViewPickOverlay::accepted, &loop,
                         [&](const QList<DocumentView *> &views)
        {
            accepted = true;
            for (const DocumentView *view : views)
                ids.push_back(view->id());
            loop.quit();
        });
        QObject::connect(overlay, &ViewPickOverlay::cancelled, &loop,
                         &QEventLoop::quit);
        // the tab or the window going away ends it too
        QObject::connect(overlay, &QObject::destroyed, &loop,
                         &QEventLoop::quit);
        loop.exec();

        if (!accepted)
        {
            lua_pushnil(L);
            return 1;
        }

        lua_createtable(L, static_cast<int>(ids.size()), 0);
        for (size_t i = 0; i < ids.size(); ++i)
        {
            lua_pushinteger(L, ids[i]);
            lua_rawseti(L, -2, static_cast<int>(i) + 1);
        }
        return 1;
    }, 1);
    lua_setfield(m_L, -2, "pick_views");

    lua_setfield(m_L, -2, "view");
}
