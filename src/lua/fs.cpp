#include "Lektra.hpp"
#include "lua/MainState.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// lektra.fs: looking at files and folders, and taking paths apart.
//
// list_dir, exists, is_dir and stat ask the disk and expand a leading "~".
// join, dirname, basename and ext only work on the text of a path.
//
// A Lua error skips C++ destructors: check the arguments of a function before
// it makes any object that owns memory.

namespace
{
struct DirEntry
{
    QByteArray name;
    QByteArray path;
    const char *type = "other";
};

struct DirListing
{
    std::vector<DirEntry> entries;
    const char *error = nullptr;
};

void
pushText(lua_State *L, std::string_view text)
{
    lua_pushlstring(L, text.data(), text.size());
}

// Argument `index` as text. Raises a Lua error if it is not a string.
std::string_view
checkText(lua_State *L, int index)
{
    size_t length    = 0;
    const char *text = luaL_checklstring(L, index, &length);
    return {text, length};
}

// A path as Qt wants it, with "~" expanded
QString
diskPath(std::string_view text)
{
    QString path = QDir::fromNativeSeparators(QString::fromUtf8(
        text.data(), static_cast<qsizetype>(text.size())));
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/")))
        path.replace(0, 1, QDir::homePath());
    else if (path.startsWith(QLatin1Char(':')))
        path.prepend(QLatin1String("./")); // not a resource of the program
    return path;
}

const char *
typeName(const QFileInfo &info)
{
    return info.isDir() ? "dir" : info.isFile() ? "file" : "other";
}

// Runs on any thread: no Lua in here
DirListing
readDir(const QString &path)
{
    DirListing listing;
    const QFileInfo info(path);
    if (!info.exists())
        listing.error = "no such folder";
    else if (!info.isDir())
        listing.error = "not a folder";
    else if (!info.isReadable())
        listing.error = "permission denied";
    if (listing.error)
        return listing;

    // System: also links that lead nowhere, sockets and the like
    const QFileInfoList files = QDir(path).entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
        QDir::Name);
    listing.entries.reserve(static_cast<size_t>(files.size()));
    for (const QFileInfo &file : files)
        listing.entries.push_back({file.fileName().toUtf8(),
                                   file.filePath().toUtf8(), typeName(file)});
    return listing;
}

// Pushes the list, or nil and what went wrong. Returns how many values.
int
pushListing(lua_State *L, const DirListing &listing)
{
    if (listing.error)
    {
        lua_pushnil(L);
        lua_pushstring(L, listing.error);
        return 2;
    }

    lua_createtable(L, static_cast<int>(listing.entries.size()), 0);
    int i = 0;
    for (const DirEntry &entry : listing.entries)
    {
        lua_createtable(L, 0, 3);
        lua_pushlstring(L, entry.name.constData(),
                        static_cast<size_t>(entry.name.size()));
        lua_setfield(L, -2, "name");
        lua_pushlstring(L, entry.path.constData(),
                        static_cast<size_t>(entry.path.size()));
        lua_setfield(L, -2, "path");
        lua_pushstring(L, entry.type);
        lua_setfield(L, -2, "type");
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

int
l_listDir(lua_State *L)
{
    auto *lektra
        = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));
    const std::string_view text = checkText(L, 1);
    if (lua_isnoneornil(L, 2))
        return pushListing(L, readDir(diskPath(text)));

    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);

    auto *watcher = new QFutureWatcher<DirListing>(lektra);
    QObject::connect(watcher, &QFutureWatcher<DirListing>::finished, lektra,
                     [L = luaMainState(), ref, watcher]
    {
        watcher->deleteLater();
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        const int args = pushListing(L, watcher->result());
        if (lua_pcall(L, args, 0, 0) != LUA_OK)
        {
            fprintf(stderr, "Lua error in list_dir callback: %s\n",
                    lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    });
    watcher->setFuture(QtConcurrent::run(readDir, diskPath(text)));
    return 0;
}

int
l_exists(lua_State *L)
{
    const std::string_view text = checkText(L, 1);
    lua_pushboolean(L, QFileInfo::exists(diskPath(text)));
    return 1;
}

int
l_isDir(lua_State *L)
{
    const std::string_view text = checkText(L, 1);
    lua_pushboolean(L, QFileInfo(diskPath(text)).isDir());
    return 1;
}

int
l_stat(lua_State *L)
{
    const std::string_view text = checkText(L, 1);
    const QFileInfo info(diskPath(text));
    if (!info.exists())
    {
        lua_pushnil(L);
        lua_pushliteral(L, "no such file or folder");
        return 2;
    }

    lua_createtable(L, 0, 6);
    lua_pushstring(L, typeName(info));
    lua_setfield(L, -2, "type");
    lua_pushnumber(L, static_cast<lua_Number>(info.size()));
    lua_setfield(L, -2, "size");
    lua_pushnumber(
        L, static_cast<lua_Number>(info.lastModified().toSecsSinceEpoch()));
    lua_setfield(L, -2, "mtime");
    lua_pushboolean(L, info.isSymLink());
    lua_setfield(L, -2, "is_symlink");
    lua_pushboolean(L, info.isReadable());
    lua_setfield(L, -2, "readable");
    lua_pushboolean(L, info.isWritable());
    lua_setfield(L, -2, "writable");
    return 1;
}

// --- The text of a path ---

// Windows also takes "\" in a path; everywhere else it is part of a name.
std::string
slashes(std::string_view text)
{
    std::string path(text);
#ifdef Q_OS_WIN
    for (char &c : path)
        if (c == '\\')
            c = '/';
#endif
    return path;
}

// Length of the part that makes a path absolute: "/", or "C:/" on Windows
size_t
rootLength(std::string_view path)
{
    if (path.starts_with('/'))
        return 1;
#ifdef Q_OS_WIN
    if (path.size() >= 3 && path[1] == ':' && path[2] == '/')
        return 3;
#endif
    return 0;
}

// Without the slashes at the end, but never less than the root
std::string_view
trimSlashes(std::string_view path)
{
    const size_t root = rootLength(path);
    while (path.size() > root && path.ends_with('/'))
        path.remove_suffix(1);
    return path;
}

std::string_view
baseName(std::string_view path)
{
    path = trimSlashes(path);
    if (path.size() <= rootLength(path))
        return path;
    const size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

int
l_join(lua_State *L)
{
    const int n = lua_gettop(L);
    for (int i = 1; i <= n; ++i)
        checkText(L, i);

    std::string joined;
    for (int i = 1; i <= n; ++i)
    {
        const std::string part = slashes(checkText(L, i));
        if (part.empty())
            continue;
        if (rootLength(part) > 0)
            joined.clear();
        else if (!joined.empty() && !joined.ends_with('/'))
            joined += '/';
        joined += part;
    }
    pushText(L, joined);
    return 1;
}

int
l_dirname(lua_State *L)
{
    const std::string_view text = checkText(L, 1);
    const std::string full      = slashes(text);
    const std::string_view path = trimSlashes(full);
    const size_t root           = rootLength(path);
    const size_t slash          = path.rfind('/');
    if (slash == std::string_view::npos)
        pushText(L, ".");
    else
        pushText(L, trimSlashes(path.substr(0, std::max(root, slash))));
    return 1;
}

int
l_basename(lua_State *L)
{
    const std::string_view text = checkText(L, 1);
    const std::string path      = slashes(text);
    pushText(L, baseName(path));
    return 1;
}

int
l_ext(lua_State *L)
{
    const std::string_view text = checkText(L, 1);
    const std::string path      = slashes(text);
    std::string_view name       = baseName(path);
    // The dots a hidden file (or "..") starts with are not an extension's
    while (name.starts_with('.'))
        name.remove_prefix(1);
    const size_t dot = name.rfind('.');
    pushText(L, dot == std::string_view::npos ? std::string_view()
                                              : name.substr(dot + 1));
    return 1;
}
} // namespace

void
Lektra::initLuaFs() noexcept
{
    lua_newtable(m_L);

    lua_pushlightuserdata(m_L, this);
    lua_pushcclosure(m_L, l_listDir, 1);
    lua_setfield(m_L, -2, "list_dir");

    const luaL_Reg functions[] = {
        {"exists", l_exists},   {"is_dir", l_isDir},
        {"stat", l_stat},       {"join", l_join},
        {"dirname", l_dirname}, {"basename", l_basename},
        {"ext", l_ext},
    };
    for (const luaL_Reg &function : functions)
    {
        lua_pushcfunction(m_L, function.func);
        lua_setfield(m_L, -2, function.name);
    }

    lua_setfield(m_L, -2, "fs");
}
