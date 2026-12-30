#pragma once

#include "Bookmark.hpp"

#include <QJsonArray>
#include <QSet>
#include <QString>
#include <vector>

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

    // Writes all bookmarks to a file, in place of what it has (for exports).
    // Returns false if the file could not be written; an existing file is then
    // left as it was.
    [[nodiscard]] bool saveBookmarks(const QString &file_path) const;

    // Writes the bookmarks added and removed here to the bookmarks file. What
    // other windows changed in it meanwhile is kept, and taken over here.
    // Returns false if that failed; the changes then wait for the next call.
    [[nodiscard]] bool saveChanges(const QString &file_path);
    bool hasUnsavedChanges() const noexcept
    {
        return !m_added.isEmpty() || !m_removed.isEmpty();
    }

    // Reads bookmarks as saveBookmarks() writes them. Counts the entries that
    // are not valid in `skipped`.
    static std::vector<Bookmark> fromJson(const QJsonArray &array,
                                          int *skipped = nullptr);

private:
    // Ids of the bookmarks changed here but not written yet
    QSet<Bookmark::BookmarkId> m_added;
    QSet<Bookmark::BookmarkId> m_removed;
    std::vector<Bookmark> m_bookmarks;
};
