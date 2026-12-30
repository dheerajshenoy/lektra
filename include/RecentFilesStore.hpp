#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QHash>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <vector>

struct RecentFileEntry
{
    QString file_path;
    int page_number{0};
    QDateTime last_accessed;
};

inline bool
operator==(const RecentFileEntry &a, const RecentFileEntry &b)
{
    return a.file_path == b.file_path && a.page_number == b.page_number
           && a.last_accessed == b.last_accessed;
}

// The files that were open, each with the page it was left on. Several windows
// use the same file, so save() merges the changes made here into it.
class RecentFilesStore
{
public:
    explicit RecentFilesStore(const QString &filePath = QString());

    // The page a file was last left on, or 0. The path may be relative or go
    // through links; an entry stored as a link gets its real path.
    int pageNumber(const QString &filePath) noexcept;
    void setFilePath(const QString &filePath) noexcept;
    bool load() noexcept;
    // Writes the changes made since the last load() or save() to the file.
    // What other windows changed meanwhile is kept, and taken over here.
    bool save() noexcept;

    // All files whose page is remembered, the last used one first
    const std::vector<RecentFileEntry> &entries() const noexcept;
    // How many of them count as recent files (negative: all)
    void setRecentLimit(int limit) noexcept;
    std::vector<RecentFileEntry> recentEntries() const;
    QStringList recentFiles() const;
    // Takes over the difference between two lists: `before` was made from
    // entries(), and `after` is what the user made of it.
    void applyEdits(const std::vector<RecentFileEntry> &before,
                    const std::vector<RecentFileEntry> &after) noexcept;
    // Adds or updates an entry. `filePath` is the real path of the file, as an
    // open document has it: it is not looked up on disk.
    void upsert(const QString &filePath, int pageNumber,
                const QDateTime &accessed) noexcept;
    void trim(int maxEntries) noexcept;
    // Drops entries whose file_path no longer exists on disk. Returns the
    // number of entries removed; does not save() on its own.
    int removeMissingFiles() noexcept;

private:
    // The entries in the file. False if it is there but cannot be read.
    bool readFile(std::vector<RecentFileEntry> &entries) const noexcept;
    void removeEntry(const QString &path) noexcept;
    void sortByAccessedDesc() noexcept;
    static RecentFileEntry parseEntry(const QJsonObject &obj) noexcept;
    static QJsonObject serializeEntry(const RecentFileEntry &entry);

    QString m_file_path;
    std::vector<RecentFileEntry> m_entries;
    int m_recent_limit{-1};
    // Changed here but not written yet
    QSet<QString> m_changed;
    // Removed here but not written yet, with the time the entry had
    QHash<QString, QDateTime> m_removed;
};
