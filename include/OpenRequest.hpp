#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// Files to open and what to do with them, as asked for on the command line or
// by another instance over IPC.
struct OpenRequest
{
    QStringList files;
    int page       = -1; // 1-based, for the first file; not used for splits
    bool vsplit    = false;
    bool hsplit    = false;
    bool syncViews = false;
    QString commands; // separated by ';'

    bool hasCommands() const noexcept
    {
        return syncViews || !commands.isEmpty();
    }

    // The keys are also read and written by other versions of Lektra.
    QJsonObject toJson() const
    {
        return {{"files", QJsonArray::fromStringList(files)},
                {"page", page},
                {"vsplit", vsplit},
                {"hsplit", hsplit},
                {"sync_views", syncViews},
                {"command", commands}};
    }

    static OpenRequest fromJson(const QJsonObject &json)
    {
        OpenRequest request;
        for (const auto &file : json["files"].toArray())
            request.files.push_back(file.toString());
        request.page      = json["page"].toInt(-1);
        request.vsplit    = json["vsplit"].toBool();
        request.hsplit    = json["hsplit"].toBool();
        request.syncViews = json["sync_views"].toBool();
        request.commands  = json["command"].toString();
        return request;
    }
};
