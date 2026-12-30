#include "RecentFilesStore.hpp"

#include "SharedFileLock.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonValue>
#include <algorithm>

namespace
{
QDateTime
parseTimestamp(const QJsonValue &value)
{
    if (value.isString())
    {
        QDateTime ts = QDateTime::fromString(value.toString(), Qt::ISODate);
        if (ts.isValid())
            return ts;
    }
    if (value.isDouble())
    {
        return QDateTime::fromMSecsSinceEpoch(
            static_cast<qint64>(value.toDouble()));
    }
    return {};
}

QString
normalizePath(const QString &path)
{
    QFileInfo info(path);
    if (info.exists())
    {
        const QString can = info.canonicalFilePath();
        if (!can.isEmpty())
            return QDir::cleanPath(can);
        return QDir::cleanPath(info.absoluteFilePath());
    }
    return QDir::cleanPath(info.absoluteFilePath());
}
} // namespace

RecentFilesStore::RecentFilesStore(const QString &filePath)
    : m_file_path(filePath)
{
}

void
RecentFilesStore::setFilePath(const QString &filePath) noexcept
{
    m_file_path = filePath;
}

bool
RecentFilesStore::readFile(std::vector<RecentFileEntry> &entries) const noexcept
{
    entries.clear();

    if (!QFile::exists(m_file_path))
        return true;

    QFile file(m_file_path);
    if (!file.open(QIODevice::ReadOnly))
        return false;

    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError)
        return false;

    QJsonArray entriesArray;
    if (doc.isObject())
        entriesArray = doc.object().value("entries").toArray();
    else if (doc.isArray())
        entriesArray = doc.array();

    for (const auto &value : std::as_const(entriesArray))
    {
        if (!value.isObject())
            continue;
        RecentFileEntry entry = parseEntry(value.toObject());
        if (!entry.file_path.isEmpty())
            entries.push_back(std::move(entry));
    }
    return true;
}

bool
RecentFilesStore::load() noexcept
{
    m_entries.clear();
    m_changed.clear();
    m_removed.clear();

    if (m_file_path.isEmpty())
        return false;

    const bool ok = readFile(m_entries);
    sortByAccessedDesc();
    return ok;
}

bool
RecentFilesStore::save() noexcept
{
    if (m_file_path.isEmpty())
        return false;

    const SharedFileLock lock(m_file_path);

    std::vector<RecentFileEntry> merged;
    if (!QFile::exists(m_file_path) || !readFile(merged))
    {
        // Nothing to merge with
        merged = m_entries;
    }
    else
    {
        // Removed here, unless another window used the file again since
        std::erase_if(merged, [this](const RecentFileEntry &entry)
        {
            const auto it = m_removed.constFind(entry.file_path);
            return it != m_removed.cend() && entry.last_accessed <= *it;
        });

        for (const RecentFileEntry &entry : m_entries)
        {
            if (!m_changed.contains(entry.file_path))
                continue;

            const auto same = [&entry](const RecentFileEntry &other)
            { return other.file_path == entry.file_path; };

            // The file has whole seconds
            const bool newerThere
                = std::ranges::any_of(merged, [&](const RecentFileEntry &other)
            {
                return same(other)
                       && other.last_accessed.toSecsSinceEpoch()
                              > entry.last_accessed.toSecsSinceEpoch();
            });
            if (newerThere)
                continue;
            std::erase_if(merged, same);
            merged.push_back(entry);
        }
    }

    QJsonArray entriesArray;
    for (const RecentFileEntry &entry : merged)
        entriesArray.append(serializeEntry(entry));

    QJsonObject root;
    root.insert("version", 1);
    root.insert("entries", entriesArray);

    QSaveFile file(m_file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;

    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    if (!file.commit())
        return false; // the changes stay, for the next try

    m_entries = std::move(merged);
    sortByAccessedDesc();
    m_changed.clear();
    m_removed.clear();
    return true;
}

const std::vector<RecentFileEntry> &
RecentFilesStore::entries() const noexcept
{
    return m_entries;
}

void
RecentFilesStore::setRecentLimit(int limit) noexcept
{
    m_recent_limit = limit;
}

std::vector<RecentFileEntry>
RecentFilesStore::recentEntries() const
{
    if (m_recent_limit < 0
        || m_entries.size() <= static_cast<size_t>(m_recent_limit))
        return m_entries;
    return {m_entries.begin(), m_entries.begin() + m_recent_limit};
}

QStringList
RecentFilesStore::recentFiles() const
{
    QStringList files;
    for (const RecentFileEntry &entry : recentEntries())
        files.push_back(entry.file_path);
    return files;
}

void
RecentFilesStore::applyEdits(const std::vector<RecentFileEntry> &before,
                             const std::vector<RecentFileEntry> &after) noexcept
{
    const auto find = [](const std::vector<RecentFileEntry> &list,
                         const QString &path)
    {
        return std::ranges::find_if(list, [&path](const RecentFileEntry &entry)
        { return entry.file_path == path; });
    };

    for (const RecentFileEntry &entry : before)
        if (find(after, entry.file_path) == after.end())
            removeEntry(entry.file_path);

    for (const RecentFileEntry &entry : after)
    {
        const auto old = find(before, entry.file_path);
        if (old != before.end() && *old == entry)
            continue;
        // Asked for by the user, so it replaces the stored one even if the
        // time was set back
        removeEntry(entry.file_path);
        m_entries.push_back(entry);
        m_changed.insert(entry.file_path);
    }
    sortByAccessedDesc();
}

void
RecentFilesStore::removeEntry(const QString &path) noexcept
{
    std::erase_if(m_entries, [this, &path](const RecentFileEntry &entry)
    {
        if (entry.file_path != path)
            return false;
        QDateTime &time = m_removed[path];
        if (!time.isValid() || time < entry.last_accessed)
            time = entry.last_accessed;
        return true;
    });
    m_changed.remove(path);
}

void
RecentFilesStore::upsert(const QString &filePath, int pageNumber,
                         const QDateTime &accessed) noexcept
{
    // Only the text of the paths is compared: looking the files up can take
    // very long on a network mount that is gone.
    const QString path = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());

    // An entry can be there twice, if it was stored under another path before
    std::erase_if(m_entries, [&path](const RecentFileEntry &entry)
    { return entry.file_path == path; });

    m_entries.push_back({path, pageNumber, accessed});
    m_changed.insert(path);
    sortByAccessedDesc();
}

void
RecentFilesStore::trim(int maxEntries) noexcept
{
    if (maxEntries < 0)
        return;

    while (static_cast<int>(m_entries.size()) > maxEntries)
        removeEntry(QString(m_entries.back().file_path));
}

int
RecentFilesStore::removeMissingFiles() noexcept
{
    QStringList missing;
    for (const RecentFileEntry &entry : m_entries)
        if (!QFile::exists(entry.file_path))
            missing << entry.file_path;

    for (const QString &path : std::as_const(missing))
        removeEntry(path);
    return static_cast<int>(missing.size());
}

void
RecentFilesStore::sortByAccessedDesc() noexcept
{
    std::sort(m_entries.begin(), m_entries.end(),
              [](const RecentFileEntry &a, const RecentFileEntry &b)
    { return a.last_accessed > b.last_accessed; });
}

RecentFileEntry
RecentFilesStore::parseEntry(const QJsonObject &obj) noexcept
{
    RecentFileEntry entry;
    entry.file_path     = obj.value("file_path").toString();
    entry.page_number   = obj.value("page_number").toVariant().toInt();
    entry.last_accessed = parseTimestamp(obj.value("last_accessed"));
    if (!entry.last_accessed.isValid())
        entry.last_accessed = QDateTime::fromMSecsSinceEpoch(0);
    return entry;
}

QJsonObject
RecentFilesStore::serializeEntry(const RecentFileEntry &entry)
{
    QJsonObject obj;
    obj.insert("file_path", entry.file_path);
    obj.insert("page_number", entry.page_number);
    obj.insert("last_accessed", entry.last_accessed.toString(Qt::ISODate));
    return obj;
}

int
RecentFilesStore::pageNumber(const QString &filePath) noexcept
{
    // Only the file that was asked for is looked up, not the stored ones: one
    // of those may be on a network mount that is gone.
    const QString path = normalizePath(filePath);
    for (const RecentFileEntry &entry : m_entries)
    {
        if (entry.file_path == path || entry.file_path == filePath)
        {
            const int page = entry.page_number;
            if (entry.file_path != path) // it was stored as a link
            {
                const RecentFileEntry renamed{path, page, entry.last_accessed};
                removeEntry(QString(entry.file_path));
                removeEntry(path);
                m_entries.push_back(renamed);
                m_changed.insert(path);
                sortByAccessedDesc();
            }
            return page;
        }
    }
    return 0;
}
