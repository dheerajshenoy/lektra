---@meta
lektra = lektra or {}
lektra.fs = {}

---@class DirEntry
---@field name string The name alone, e.g. "paper.pdf".
---@field path string The name with the folder that was listed in front.
---@field type "file"|"dir"|"other" What it is, or what it leads to if it is a symbolic link. "other" for a link that leads nowhere and for sockets and the like.
local DirEntry = {}

---@class FileStat
---@field type "file"|"dir"|"other"
---@field size integer Size in bytes.
---@field mtime integer When it was last changed, in seconds like `os.time()`.
---@field is_symlink boolean True if the path itself is a symbolic link. The other fields are about what it leads to.
---@field readable boolean
---@field writable boolean
local FileStat = {}

--- Lists a folder, sorted by name, with hidden files but without "." and "..". A leading `~` is the home folder. Returns a list of `DirEntry`, or nil and the error if the folder cannot be read.
--- Without `callback` the window waits for the disk, which can take a while for a network folder. With it, the folder is read in the background and the function returns nothing at once; the callback gets the list, or nil and the error. Inside `lektra.async`: `local files, err = lektra.await(function(resume) lektra.fs.list_dir(path, resume) end)`
---@param path string
---@param callback? fun(entries?: DirEntry[], error?: string)
---@return DirEntry[]? entries nil if the folder cannot be read.
---@return string? error
lektra.fs.list_dir = function(path, callback) end

--- Whether there is a file or folder at a path. False for a symbolic link that leads nowhere. A leading `~` is the home folder.
---@param path string
---@return boolean
lektra.fs.exists = function(path) end

--- Whether a path is a folder, or a symbolic link to one. A leading `~` is the home folder.
---@param path string
---@return boolean
lektra.fs.is_dir = function(path) end

--- Size, date and type of a file or folder. A leading `~` is the home folder. Returns a `FileStat`, or nil and the error if it does not exist.
---@param path string
---@return FileStat? stat nil if it does not exist.
---@return string? error
lektra.fs.stat = function(path) end

--- Joins parts of a path with "/". Empty parts are left out, and an absolute part drops everything before it. Does not look at the disk.
---@param ... string
---@return string path
lektra.fs.join = function(...) end

--- The folder part of a path: "/a" for "/a/b.pdf", "." for "b.pdf". Slashes at the end do not count. Does not look at the disk.
---@param path string
---@return string
lektra.fs.dirname = function(path) end

--- The last part of a path: "b.pdf" for "/a/b.pdf", "b" for "/a/b/". Does not look at the disk.
---@param path string
---@return string
lektra.fs.basename = function(path) end

--- The extension of a path, without the dot and as it is written: "gz" for "b.tar.gz". Empty if there is none, as for ".bashrc". Does not look at the disk.
---@param path string
---@return string
lektra.fs.ext = function(path) end
