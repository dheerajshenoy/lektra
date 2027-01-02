---@meta
lektra = lektra or {}
lektra.clipboard = {}

--- The text on the clipboard ("" if there is none).
---@return string text
lektra.clipboard.get = function() end

--- Puts text on the clipboard.
---@param text string
lektra.clipboard.set = function(text) end

--- Returns true if there is an image on the clipboard.
---@return boolean has_image
lektra.clipboard.has_image = function() end

--- The image on the clipboard, as the bytes of a PNG file: write them to a file opened with `io.open(path, "wb")` to save it. nil if there is no image, or nil and the error if it cannot be read.
---@return string? png
---@return string? error
lektra.clipboard.get_image = function() end
