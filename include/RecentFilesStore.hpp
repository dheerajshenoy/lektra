#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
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

class RecentFilesStore
{
public:
    explicit RecentFilesStore(const QString &filePath = QString());

    // The page a file was last left on, or 0. The path may be relative or go
    // through links; an entry stored as a link gets its real path.
    int pageNumber(const QString &filePath) noexcept;
    void setFilePath(const QString &filePath) noexcept;
    bool load() noexcept;
    bool save() const noexcept;

    const std::vector<RecentFileEntry> &entries() const noexcept;
    QStringList files() noexcept;
    void setEntries(std::vector<RecentFileEntry> entries) noexcept;
    // Adds or updates an entry. `filePath` is the real path of the file, as an
    // open document has it: it is not looked up on disk.
    void upsert(const QString &filePath, int pageNumber,
                const QDateTime &accessed) noexcept;
    void trim(int maxEntries) noexcept;
    // Drops entries whose file_path no longer exists on disk. Returns the
    // number of entries removed; does not save() on its own.
    int removeMissingFiles() noexcept;

private:
    void sortByAccessedDesc() noexcept;
    static RecentFileEntry parseEntry(const QJsonObject &obj) noexcept;
    static QJsonObject serializeEntry(const RecentFileEntry &entry);

    QString m_file_path;
    std::vector<RecentFileEntry> m_entries;
};
