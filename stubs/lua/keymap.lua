---@meta

lektra = lektra or {}
lektra.keymap = {}

---@class KeymapOptions
---@field desc? string What the mapping does, shown in the command palette.
local KeymapOptions = {}

--- Sets the keys of a command, or binds keys to a function.
--- With a command: `lektra.keymap.set("zoom_in", { "Ctrl++", "=" })`. These keys replace the ones it had.
--- With a function: `lektra.keymap.set("Ctrl+Shift+O", function(count) ... end, { desc = "Say hello" })`. The function gets the count typed before the key (5 in `5x`), or nil. No command has to be registered: the mapping is listed in the command palette under its first key, which is also its name for `unset()`, `get()` and the `presentation.allowed_actions` option. Binding that key to a function again replaces the whole mapping. It is an error if a key is not valid.
--- A key that was in use is taken from the command or function that had it.
---@overload fun(command: string, keys: string[])
---@param keys string|string[] A key or a list of keys; a sequence is written with commas, such as `"g,x"`.
---@param fn fun(count?: integer)
---@param opts? KeymapOptions
lektra.keymap.set = function(keys, fn, opts) end

--- Removes all keys of a command, or the mapping of a function.
---@param name string The name of the command (e.g., "zoom_in"), or the first key of the function's mapping.
lektra.keymap.unset = function(name) end

--- Retrieves the key mapping for a given action in Lektra.
---@param name string The name of the command (e.g., "zoom_in"), or the first key of a function's mapping.
---@return string[] keys An array of key combinations associated with the specified action. If no mapping exists, returns an empty array.
lektra.keymap.get = function(name) end
