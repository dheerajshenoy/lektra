#include "Config.hpp"
#include "Lektra.hpp"
#include "lua/MainState.hpp"

#include <memory>

namespace
{
// Keeps a Lua function until the last copy of the command is gone.
struct FunctionRef
{
    lua_State *L;
    int ref;
    FunctionRef(lua_State *l, int r) : L(l), ref(r) {}
    FunctionRef(const FunctionRef &)            = delete;
    FunctionRef &operator=(const FunctionRef &) = delete;
    ~FunctionRef()
    {
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
    }
};

// The usual spelling of a key sequence ("Ctrl+X" for "ctrl+x"), or an empty
// string if it is not one.
static QString
normalizedKey(const QString &key) noexcept
{
    const QKeySequence sequence(key);
    for (int i = 0; i < sequence.count(); ++i)
        if (sequence[i].key() == Qt::Key_unknown)
            return {};
    return sequence.toString(QKeySequence::PortableText);
}

// The command that `name` means for get() and unset(): a command, or the
// function that was bound to this key.
static QString
commandOrKey(Lektra *lektra, const char *name) noexcept
{
    const QString command = QString::fromUtf8(name);
    if (!lektra->commandManager()->hasCommand(command))
    {
        const QString key = normalizedKey(command);
        if (lektra->commandManager()->isKeyFunction(key))
            return key;
    }
    return command;
}

// Binds the function at index 2 to `keys`. Returns what is wrong, if anything.
static QByteArray
bindFunction(lua_State *L, Lektra *lektra, const QStringList &keys,
             const QString &desc) noexcept
{
    if (keys.isEmpty())
        return "no key given";
    for (const QString &key : keys)
        if (normalizedKey(key).isEmpty())
            return "not a key: \"" + key.toUtf8() + '"';

    CommandManager *commands = lektra->commandManager();
    const QString name       = normalizedKey(keys.first());
    if (commands->hasCommand(name) && !commands->isKeyFunction(name))
        return "there is a command with the name of this key: "
               + name.toUtf8();

    // Replaces an earlier function of this key, with all its keys
    lektra->unsetKeybinding(name);

    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    auto function = std::make_shared<FunctionRef>(luaMainState(), ref);
    commands->reg(name, desc,
                  CommandAction([function, name](const QStringList &, int count)
    {
        lua_State *L = function->L;
        lua_rawgeti(L, LUA_REGISTRYINDEX, function->ref);
        if (count > 0)
            lua_pushinteger(L, count);
        else
            lua_pushnil(L);
        if (lua_pcall(L, 1, 0, 0) != LUA_OK)
        {
            const QString error = QString::fromUtf8(lua_tostring(L, -1));
            qWarning() << "Lua error in the mapping of" << name << ":" << error;
            logError(QStringLiteral("Lua error in the mapping of %1: %2")
                         .arg(name, error));
            lua_pop(L, 1);
        }
    }));
    commands->setKeyFunction(name);
    lektra->setupKeybinding(name, keys);
    return {};
}

// set(keys, fn [, opts]). Lua errors jump past C++ destructors, so the
// arguments are checked before anything is created.
static int
setFunction(lua_State *L, Lektra *lektra)
{
    const bool list = lua_istable(L, 1);
    if (!list && lua_type(L, 1) != LUA_TSTRING)
        return luaL_error(L, "keys must be a string or a list of strings");
    const int count = list ? static_cast<int>(lua_rawlen(L, 1)) : 1;
    for (int i = 1; list && i <= count; ++i)
    {
        lua_rawgeti(L, 1, i);
        if (lua_type(L, -1) != LUA_TSTRING)
            return luaL_error(L, "keys must be a string or a list of strings");
        lua_pop(L, 1);
    }

    const char *desc = "";
    if (!lua_isnoneornil(L, 3))
    {
        luaL_checktype(L, 3, LUA_TTABLE);
        lua_getfield(L, 3, "desc"); // stays on the stack, for the pointer
        if (!lua_isnil(L, -1) && lua_type(L, -1) != LUA_TSTRING)
            return luaL_error(L, "desc must be a string");
        if (!lua_isnil(L, -1))
            desc = lua_tostring(L, -1);
    }

    {
        QStringList keys;
        for (int i = 1; i <= count; ++i)
        {
            if (list)
                lua_rawgeti(L, 1, i);
            else
                lua_pushvalue(L, 1);
            keys << QString::fromUtf8(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
        const QByteArray error
            = bindFunction(L, lektra, keys, QString::fromUtf8(desc));
        if (error.isEmpty())
            return 0;
        lua_pushlstring(L, error.constData(),
                        static_cast<size_t>(error.size()));
    }
    return lua_error(L);
}

static void
registerKeymaps(lua_State *L, Lektra *lektra) noexcept
{
    lua_newtable(L); // lektra.keymap
    lua_pushlightuserdata(L, lektra);

    // lektra.keymap.set(command, keys: table[string])
    // lektra.keymap.set(keys: string | table[string], function [, { desc= }])
    lua_pushcclosure(L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));

        if (lua_isfunction(L, 2))
            return setFunction(L, lektra);

        if (lua_gettop(L) != 2 || !lua_isstring(L, 1) || !lua_istable(L, 2))
        {
            return luaL_error(
                L, "Expected arguments: command (string), keys (table), or "
                   "keys (string or table), function, options (table)");
        }

        const char *command = lua_tostring(L, 1);
        QStringList keys;

        // Lua tables are 1-indexed
        for (int i = 1; (lua_rawgeti(L, 2, i), !lua_isnil(L, -1)); ++i)
        {
            if (!lua_isstring(L, -1))
            {
                return luaL_error(L, "Keys table must contain only strings");
            }

            keys.append(QString::fromUtf8(lua_tostring(L, -1)));
            lua_pop(L, 1);
        }

        lektra->setupKeybinding(QString::fromUtf8(command), keys);

        return 0;
    }, 1);
    lua_setfield(L, -2, "set");

    // lektra.keymap.unset(command)
    lua_pushlightuserdata(L, lektra);
    lua_pushcclosure(L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));

        if (lua_gettop(L) != 1 || !lua_isstring(L, 1))
        {
            return luaL_error(L, "Expected string argument: command");
        }

        const char *command = lua_tostring(L, 1);

        lektra->unsetKeybinding(commandOrKey(lektra, command));

        return 0;
    }, 1);
    lua_setfield(L, -2, "unset");

    // lektra.keymap.get(command) -> keys: table[string]
    lua_pushlightuserdata(L, lektra);
    lua_pushcclosure(L, [](lua_State *L) -> int
    {
        auto *lektra
            = static_cast<Lektra *>(lua_touserdata(L, lua_upvalueindex(1)));

        if (lua_gettop(L) != 1 || !lua_isstring(L, 1))
        {
            return luaL_error(L, "Expected string argument: command");
        }

        const char *command = lua_tostring(L, 1);
        QStringList keys
            = lektra->getKeybindings(commandOrKey(lektra, command));

        lua_newtable(L);
        int index = 1;
        for (const QString &key : keys)
        {
            lua_pushstring(L, key.toUtf8().constData());
            lua_rawseti(L, -2, index++);
        }

        return 1;
    }, 1);
    lua_setfield(L, -2, "get");

    lua_setfield(L, -2, "keymap");
}
} // namespace

void
Lektra::initLuaKeymaps() noexcept
{
    registerKeymaps(m_L, this);
}
