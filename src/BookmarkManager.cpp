#include "BookmarkManager.hpp"

#include "SharedFileLock.hpp"

#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>

void
BookmarkManager::addBookmark(const Bookmark &bookmark)
{
    m_bookmarks.push_back(bookmark);
    m_added.insert(bookmark.id());
    m_removed.remove(bookmark.id());
}

void
BookmarkManager::removeBookmark(Bookmark::BookmarkId id)
{
    m_bookmarks.erase(std::remove_if(m_bookmarks.begin(), m_bookmarks.end(),
                                     [&id](const Bookmark &bookmark)
    { return bookmark.id() == id; }),
                      m_bookmarks.end());
    m_added.remove(id);
    m_removed.insert(id); // it may be in the file already
}

QString
BookmarkManager::getBookmark(const Bookmark::BookmarkId &id) const
{
    for (const auto &bookmark : m_bookmarks)
    {
        if (bookmark.id() == id)
        {
            return bookmark.filePath();
        }
    }

    return QString();
}

bool
BookmarkManager::saveBookmarks(const QString &file_path) const
{
    QJsonArray json_array;
    for (const auto &bookmark : m_bookmarks)
    {
        QJsonObject json_object;
        json_object["id"]        = bookmark.id();
        json_object["file_path"] = bookmark.filePath();
        json_object["location"]  = bookmark.location().toJson();
        json_object["added_on"]  = bookmark.createdAt().toString(Qt::ISODate);
        json_array.append(json_object);
    }

    QJsonDocument json_doc(json_array);
    QSaveFile file(file_path); // written to a temp file, then renamed
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(json_doc.toJson());
    return file.commit(); // false if the write failed too
}

std::vector<Bookmark>
BookmarkManager::fromJson(const QJsonArray &array, int *skipped)
{
    std::vector<Bookmark> bookmarks;
    int invalid = 0;
    for (const auto &value : array)
    {
        if (!value.isObject())
        {
            ++invalid;
            continue;
        }

        const QJsonObject obj  = value.toObject();
        const QString filePath = obj["file_path"].toString();
        PageLocation loc;
        try
        {
            loc = PageLocation::fromJson(obj["location"].toArray());
        }
        catch (const std::exception &)
        {
            ++invalid;
            continue;
        }

        // One without an id gets the same one each time the file is read
        QString id = obj["id"].toString();
        if (id.isEmpty())
            id = QUuid::createUuidV5(
                     QUuid(), QJsonDocument(obj).toJson(QJsonDocument::Compact))
                     .toString();

        bookmarks.emplace_back(
            filePath, loc,
            QDateTime::fromString(obj["added_on"].toString(), Qt::ISODate), id);
    }

    if (skipped)
        *skipped = invalid;
    return bookmarks;
}

bool
BookmarkManager::saveChanges(const QString &file_path)
{
    const SharedFileLock lock(file_path);

    QFile file(file_path);
    if (file.exists())
    {
        // Not to be replaced by the bookmarks of this window alone
        if (!file.open(QIODevice::ReadOnly))
            return false;

        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        file.close();

        // A damaged file was kept as a backup when it was loaded
        if (doc.isArray())
        {
            std::vector<Bookmark> merged = fromJson(doc.array());
            std::erase_if(merged, [this](const Bookmark &bookmark)
            {
                return m_removed.contains(bookmark.id())
                       || m_added.contains(bookmark.id());
            });
            for (const Bookmark &bookmark : m_bookmarks)
                if (m_added.contains(bookmark.id()))
                    merged.push_back(bookmark);
            m_bookmarks = std::move(merged);
        }
    }

    if (!saveBookmarks(file_path))
        return false;

    m_added.clear();
    m_removed.clear();
    return true;
}
