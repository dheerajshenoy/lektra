---@meta
lektra = lektra or {}
lektra.json = {}

--- Stands for `null`: `lektra.json.encode({ title = lektra.json.null })` gives `{"title":null}`.
---@type userdata
lektra.json.null = nil

---@class JsonEncodeOptions
---@field pretty? boolean Indent the text, for people to read.
local JsonEncodeOptions = {}

---@class JsonDecodeOptions
---@field keep_null? boolean Set the fields that are `null` to `lektra.json.null` instead of leaving them out.
local JsonDecodeOptions = {}

--- Turns a value into JSON text. Returns nil and a message if that is not possible, such as `pages[2]: a function cannot be encoded`.
--- A table with the keys 1 to n is written as an array, one with strings as keys as an object, with its keys in alphabetical order. An empty table is written as `{}`; use `lektra.json.array()` for `[]`. Tables that mix both kinds of keys, lists with gaps, tables that contain themselves, infinity, NaN and strings that are not UTF-8 are errors.
---@param value any
---@param opts? JsonEncodeOptions
---@return string|nil text
---@return string? err
lektra.json.encode = function(value, opts) end

--- Turns JSON text into a value. Returns nil and a message with the line and column if the text is not valid.
--- A field that is `null` is left out, so that `if data.title then` works, unless `keep_null` is set. In an array it becomes `lektra.json.null`, so that the other items keep their place. Numbers are exact up to 2^53; larger whole numbers, such as some ids, lose digits.
---@param text string
---@param opts? JsonDecodeOptions
---@return any value
---@return string? err
lektra.json.decode = function(text, opts) end

--- Marks a table as an array, so that it is written as `[]` when it is empty. The arrays from `lektra.json.decode()` are marked already.
---@param t? table A new table if left out.
---@return table t The same table.
lektra.json.array = function(t) end
