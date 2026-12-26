#pragma once

#include "Bookmark.hpp"

#include <QString>

class BookmarkManager
{
public:
    void addBookmark(const Bookmark &bookmark);
    void removeBookmark(Bookmark::BookmarkId id);
    QString getBookmark(const Bookmark::BookmarkId &id) const;

    std::vector<Bookmark> bookmarks() const
    {
        return m_bookmarks;
    }

    void setBookmarks(const std::vector<Bookmark> &bookmarks)
    {
        m_bookmarks = bookmarks;
    }

    // Returns false if the file could not be written; an existing file is then
    // left as it was.
    [[nodiscard]] bool saveBookmarks(const QString &file_path) const;

private:
    std::vector<Bookmark> m_bookmarks;
};
