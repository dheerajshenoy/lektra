#include "Lektra.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringDecoder>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

// lektra.json: encode and decode.
//
// null is a light userdata (NULL). An array has a metatable of its own when it
// came from decode() or array(), so that an empty one is written as [].
//
// A Lua error skips C++ destructors: the arguments are checked before any
// object that owns memory is made, and the rest reports errors by returning.

namespace
{
constexpr char kArray[] = "lektra.json.array";
// The parser of Qt goes to 1024
constexpr size_t kMaxDepth = 1000;
// A few tables that hold each other many times can make an endless text
constexpr size_t kMaxSize = size_t(256) * 1024 * 1024;

bool
isMarkedArray(lua_State *L, int index)
{
    if (!lua_getmetatable(L, index))
        return false;
    luaL_getmetatable(L, kArray);
    const bool marked = lua_rawequal(L, -1, -2);
    lua_pop(L, 2);
    return marked;
}

class Encoder
{
public:
    Encoder(lua_State *L, bool pretty) : L(L), m_pretty(pretty) {}

    std::string out;
    std::string error; // what is wrong, after the place where it is

    // Writes the value at the top of the stack
    bool value()
    {
        if (out.size() > kMaxSize)
        {
            m_path.clear(); // where it happens says nothing
            return fail("the text would be too large");
        }

        switch (lua_type(L, -1))
        {
            case LUA_TBOOLEAN:
                out += lua_toboolean(L, -1) ? "true" : "false";
                return true;
            case LUA_TNUMBER:
                return number(lua_tonumber(L, -1));
            case LUA_TSTRING:
            {
                size_t length    = 0;
                const char *text = lua_tolstring(L, -1, &length);
                return string({text, length});
            }
            case LUA_TTABLE:
                return table();
            case LUA_TLIGHTUSERDATA:
                if (!lua_touserdata(L, -1))
                {
                    out += "null";
                    return true;
                }
                break;
            case LUA_TNIL: // only the argument itself can be nil
                out += "null";
                return true;
            default:
                break;
        }
        return fail(std::string("a ") + luaL_typename(L, -1)
                    + " cannot be encoded");
    }

private:
    lua_State *L;
    bool m_pretty;
    std::vector<std::string> m_path; // ".name" or "[1]"
    std::vector<const void *> m_open; // the tables around the value

    bool fail(const std::string &what)
    {
        for (const std::string &part : m_path)
            error += part;
        if (error.starts_with('.'))
            error.erase(0, 1);
        if (!error.empty())
            error += ": ";
        error += what;
        return false;
    }

    bool number(double n)
    {
        if (!std::isfinite(n))
            return fail("JSON has no infinity or NaN");
        char buffer[32];
        // Whole numbers without an exponent, as far as they are exact
        const bool whole = n == std::floor(n) && std::fabs(n) < 9.0e15;
        const auto end
            = whole ? std::to_chars(buffer, buffer + sizeof(buffer),
                                    static_cast<long long>(n))
                    : std::to_chars(buffer, buffer + sizeof(buffer), n);
        out.append(buffer, end.ptr);
        return true;
    }

    bool string(std::string_view text)
    {
        const bool ascii
            = std::none_of(text.begin(), text.end(), [](char c)
        { return static_cast<unsigned char>(c) >= 0x80; });
        if (!ascii)
        {
            QStringDecoder decoder(QStringDecoder::Utf8,
                                   QStringDecoder::Flag::Stateless);
            const QString decoded = decoder.decode(QByteArrayView(
                text.data(), static_cast<qsizetype>(text.size())));
            if (decoder.hasError())
                return fail("the string is not valid UTF-8");
        }

        out += '"';
        for (const char c : text)
        {
            switch (c)
            {
                case '"':
                    out += "\\\"";
                    break;
                case '\\':
                    out += "\\\\";
                    break;
                case '\n':
                    out += "\\n";
                    break;
                case '\r':
                    out += "\\r";
                    break;
                case '\t':
                    out += "\\t";
                    break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        constexpr char hex[] = "0123456789abcdef";
                        out += "\\u00";
                        out += hex[c >> 4];
                        out += hex[c & 15];
                    }
                    else
                        out += c;
            }
        }
        out += '"';
        return true;
    }

    void newLine()
    {
        if (!m_pretty)
            return;
        out += '\n';
        out.append(m_open.size() * 2, ' ');
    }

    bool table()
    {
        const void *self = lua_topointer(L, -1);
        if (std::find(m_open.begin(), m_open.end(), self) != m_open.end())
            return fail("the table contains itself");
        if (m_open.size() >= kMaxDepth || !lua_checkstack(L, 8))
        {
            m_path.clear(); // it would be very long
            return fail("the tables are nested too deeply");
        }

        // A list has the keys 1 to n, an object has strings
        size_t items  = 0;
        double last   = 0;
        bool sequence = true;
        std::vector<std::string> names;
        lua_pushnil(L);
        while (lua_next(L, -2))
        {
            lua_pop(L, 1); // the value
            if (lua_type(L, -1) == LUA_TSTRING)
            {
                size_t length    = 0;
                const char *name = lua_tolstring(L, -1, &length);
                names.emplace_back(name, length);
            }
            else if (lua_type(L, -1) == LUA_TNUMBER)
            {
                const double key = lua_tonumber(L, -1);
                sequence = sequence && key >= 1 && key == std::floor(key);
                last     = std::max(last, key);
                ++items;
            }
            else
            {
                const std::string type = luaL_typename(L, -1);
                lua_pop(L, 1);
                return fail("a " + type + " cannot be a key");
            }
        }

        const bool marked = isMarkedArray(L, lua_gettop(L));
        if (!names.empty() && (items > 0 || marked))
            return fail("the table mixes list items and named fields");
        if (!sequence || last != static_cast<double>(items))
            return fail("the list has gaps; fill them with lektra.json.null, "
                        "or use strings as keys");

        m_open.push_back(self);
        const bool ok = names.empty() && (items > 0 || marked)
                            ? list(static_cast<int>(items))
                            : object(names);
        m_open.pop_back();
        return ok;
    }

    bool list(int count)
    {
        out += '[';
        for (int i = 1; i <= count; ++i)
        {
            if (i > 1)
                out += ',';
            newLine();
            m_path.push_back('[' + std::to_string(i) + ']');
            lua_rawgeti(L, -1, i);
            const bool ok = value();
            lua_pop(L, 1);
            if (!ok)
                return false;
            m_path.pop_back();
        }
        close(count > 0, ']');
        return true;
    }

    bool object(std::vector<std::string> &names)
    {
        std::sort(names.begin(), names.end());
        out += '{';
        for (size_t i = 0; i < names.size(); ++i)
        {
            if (i > 0)
                out += ',';
            newLine();
            m_path.push_back('.' + names[i]);
            if (!string(names[i]))
                return false;
            out += m_pretty ? ": " : ":";
            lua_pushlstring(L, names[i].data(), names[i].size());
            lua_rawget(L, -2);
            const bool ok = value();
            lua_pop(L, 1);
            if (!ok)
                return false;
            m_path.pop_back();
        }
        close(!names.empty(), '}');
        return true;
    }

    void close(bool filled, char bracket)
    {
        if (filled && m_pretty)
        {
            out += '\n';
            out.append((m_open.size() - 1) * 2, ' ');
        }
        out += bracket;
    }
};

void
pushString(lua_State *L, const QString &text)
{
    const QByteArray utf8 = text.toUtf8();
    lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
}

// Pushes the value. Returns false, with nothing pushed, if there is no room.
bool
pushValue(lua_State *L, const QJsonValue &value, bool keepNull)
{
    if (!lua_checkstack(L, 8))
        return false;

    switch (value.type())
    {
        case QJsonValue::Bool:
            lua_pushboolean(L, value.toBool());
            return true;
        case QJsonValue::Double:
            lua_pushnumber(L, value.toDouble());
            return true;
        case QJsonValue::String:
            pushString(L, value.toString());
            return true;
        case QJsonValue::Array:
        {
            const QJsonArray array = value.toArray();
            lua_createtable(L, static_cast<int>(array.size()), 0);
            int i = 1;
            for (const QJsonValue item : array)
            {
                // null too, or the items after it would be lost
                if (!pushValue(L, item, true))
                {
                    lua_pop(L, 1);
                    return false;
                }
                lua_rawseti(L, -2, i++);
            }
            luaL_getmetatable(L, kArray);
            lua_setmetatable(L, -2);
            return true;
        }
        case QJsonValue::Object:
        {
            const QJsonObject object = value.toObject();
            lua_createtable(L, 0, static_cast<int>(object.size()));
            for (auto it = object.begin(); it != object.end(); ++it)
            {
                const QJsonValue field = it.value();
                if (field.isNull() && !keepNull)
                    continue;
                pushString(L, it.key());
                if (!pushValue(L, field, keepNull))
                {
                    lua_pop(L, 2);
                    return false;
                }
                lua_rawset(L, -3);
            }
            return true;
        }
        default:
            if (keepNull)
                lua_pushlightuserdata(L, nullptr);
            else
                lua_pushnil(L);
            return true;
    }
}

// Pushes the value of the text. Returns what is wrong, if anything.
std::string
decode(lua_State *L, std::string_view text, bool keepNull)
{
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos)
        return "the text is empty";

    // In an array, as Qt only reads arrays and objects at the top
    QByteArray json;
    json.reserve(static_cast<qsizetype>(text.size()) + 2);
    json += '[';
    json.append(text.data(), static_cast<qsizetype>(text.size()));
    json += ']';

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError)
    {
        const size_t offset = std::clamp<size_t>(
            parseError.offset > 0 ? static_cast<size_t>(parseError.offset) - 1
                                  : 0,
            0, text.size());
        const std::string_view before = text.substr(0, offset);
        const size_t lineStart        = before.rfind('\n') + 1; // npos + 1 is 0
        return "line "
               + std::to_string(std::count(before.begin(), before.end(), '\n')
                                + 1)
               + ", column " + std::to_string(offset - lineStart + 1) + ": "
               + parseError.errorString().toStdString();
    }

    const QJsonArray values = document.array();
    if (values.size() != 1)
        return "there is more than one value";
    if (!pushValue(L, values.first(), keepNull))
        return "the text is nested too deeply";
    return {};
}

// The field `name` of the options at `index`, which may be missing
bool
checkFlag(lua_State *L, int index, const char *name)
{
    if (lua_isnoneornil(L, index))
        return false;
    luaL_checktype(L, index, LUA_TTABLE);
    lua_getfield(L, index, name);
    const bool flag = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return flag;
}

int
pushError(lua_State *L, const std::string &error)
{
    lua_pushnil(L);
    lua_pushlstring(L, error.data(), error.size());
    return 2;
}

// encode(value [, { pretty = }]) -> text, or nil and the error
int
l_encode(lua_State *L)
{
    luaL_checkany(L, 1);
    const bool pretty = checkFlag(L, 2, "pretty");

    lua_settop(L, 1);
    Encoder encoder(L, pretty);
    if (!encoder.value())
        return pushError(L, encoder.error);
    lua_pushlstring(L, encoder.out.data(), encoder.out.size());
    return 1;
}

// decode(text [, { keep_null = }]) -> value, or nil and the error
int
l_decode(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TSTRING);
    const bool keepNull = checkFlag(L, 2, "keep_null");

    size_t length           = 0;
    const char *text        = lua_tolstring(L, 1, &length);
    const std::string error = decode(L, {text, length}, keepNull);
    return error.empty() ? 1 : pushError(L, error);
}

// array([table]) -> the table, marked as an array
int
l_array(lua_State *L)
{
    if (lua_isnoneornil(L, 1))
    {
        lua_settop(L, 0);
        lua_newtable(L);
    }
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_settop(L, 1);
    if (lua_getmetatable(L, 1))
    {
        lua_pop(L, 1);
        if (!isMarkedArray(L, 1))
            return luaL_argerror(L, 1, "the table has a metatable already");
    }
    luaL_getmetatable(L, kArray);
    lua_setmetatable(L, 1);
    return 1;
}
} // namespace

void
Lektra::initLuaJson() noexcept
{
    luaL_newmetatable(m_L, kArray);
    lua_pop(m_L, 1);

    lua_newtable(m_L);
    lua_pushcfunction(m_L, l_encode);
    lua_setfield(m_L, -2, "encode");
    lua_pushcfunction(m_L, l_decode);
    lua_setfield(m_L, -2, "decode");
    lua_pushcfunction(m_L, l_array);
    lua_setfield(m_L, -2, "array");
    lua_pushlightuserdata(m_L, nullptr);
    lua_setfield(m_L, -2, "null");
    lua_setfield(m_L, -2, "json");
}
