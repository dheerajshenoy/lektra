#include "RecentFilesStore.hpp"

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
RecentFilesStore::load() noexcept
{
    m_entries.clear();

    if (m_file_path.isEmpty())
        return false;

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
    {
        entriesArray = doc.object().value("entries").toArray();
    }
    else if (doc.isArray())
    {
        entriesArray = doc.array();
    }

    for (const auto &value : entriesArray)
    {
        if (!value.isObject())
            continue;
        RecentFileEntry entry = parseEntry(value.toObject());
        if (entry.file_path.isEmpty())
            continue;
        m_entries.push_back(entry);
    }

    sortByAccessedDesc();
    return true;
}

bool
RecentFilesStore::save() const noexcept
{
    if (m_file_path.isEmpty())
        return false;

    QJsonArray entriesArray;
    for (const RecentFileEntry &entry : m_entries)
        entriesArray.append(serializeEntry(entry));

    QJsonObject root;
    root.insert("version", 1);
    root.insert("entries", entriesArray);

    QSaveFile file(m_file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;

    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return file.commit();
}

const std::vector<RecentFileEntry> &
RecentFilesStore::entries() const noexcept
{
    return m_entries;
}

QStringList
RecentFilesStore::files() noexcept
{
    QStringList file_paths;
    file_paths.reserve(m_entries.size());
    for (RecentFileEntry &entry : m_entries)
        file_paths.push_back(entry.file_path);
    return file_paths;
}

void
RecentFilesStore::setEntries(std::vector<RecentFileEntry> entries) noexcept
{
    m_entries = std::move(entries);
    sortByAccessedDesc();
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
    sortByAccessedDesc();
}

void
RecentFilesStore::trim(int maxEntries) noexcept
{
    if (maxEntries < 0)
        return;

    if ((int)m_entries.size() > maxEntries)
        m_entries.resize(maxEntries);
}

int
RecentFilesStore::removeMissingFiles() noexcept
{
    const size_t before = m_entries.size();
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(),
                                   [](const RecentFileEntry &entry)
    { return !QFile::exists(entry.file_path); }),
                    m_entries.end());
    return static_cast<int>(before - m_entries.size());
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
    for (RecentFileEntry &entry : m_entries)
    {
        if (entry.file_path == path || entry.file_path == filePath)
        {
            entry.file_path = path; // it may have been stored as a link
            return entry.page_number;
        }
    }
    return 0;
}
