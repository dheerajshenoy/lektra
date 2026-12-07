#pragma once

// Support for `lektra -`: the piped document is saved to a temporary file,
// which the Lektra instance that opens it deletes when it quits.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSet>
#include <QString>
#include <QTemporaryFile>
#include <cstdio>

#ifdef _WIN32
    #include <fcntl.h>
    #include <io.h>
#else
    #include <unistd.h>
#endif

namespace StdinFile
{

inline const QString prefix = QStringLiteral("lektra-stdin-");

inline bool
isStdinFile(const QString &path)
{
    const QFileInfo info(path);
    return info.fileName().startsWith(prefix)
           && info.absolutePath() == QDir(QDir::tempPath()).absolutePath();
}

// Reads all of stdin into a temporary file and returns its path. Returns an
// empty string and sets `error` on failure.
inline QString
spool(QString &error)
{
#ifdef _WIN32
    const bool isTerminal = _isatty(_fileno(stdin));
    _setmode(_fileno(stdin), _O_BINARY);
#else
    const bool isTerminal = isatty(fileno(stdin));
#endif
    if (isTerminal)
    {
        error = QStringLiteral("stdin is a terminal; pipe a document into it");
        return {};
    }

    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly))
    {
        error = in.errorString();
        return {};
    }
    const QByteArray data = in.readAll();
    if (data.isEmpty())
    {
        error = QStringLiteral("no data on stdin");
        return {};
    }

    // The extension tells the rest of Lektra what kind of document this is
    const QMimeType mime = QMimeDatabase().mimeTypeForData(data);
    QString suffix       = mime.preferredSuffix();
    if (mime.name() == QLatin1String("application/zip"))
        suffix = QStringLiteral("cbz");
    else if (mime.name() == QLatin1String("text/plain"))
        suffix = QStringLiteral("txt");
    if (mime.isDefault() || suffix.isEmpty())
    {
        error = QStringLiteral("unrecognised file type on stdin");
        return {};
    }

    QTemporaryFile out(QDir::temp().filePath(prefix + "XXXXXX." + suffix));
    out.setAutoRemove(false);
    if (!out.open() || out.write(data) != data.size() || !out.flush())
    {
        error = out.errorString();
        out.setAutoRemove(true);
        return {};
    }
    return out.fileName();
}

inline QSet<QString> &
pendingRemovals()
{
    static QSet<QString> paths;
    return paths;
}

inline void
removePending()
{
    for (const QString &path : std::as_const(pendingRemovals()))
        QFile::remove(path);
}

inline void
removeOnExit(const QString &path)
{
    static const bool registered = (qAddPostRoutine(removePending), true);
    Q_UNUSED(registered);
    pendingRemovals().insert(path);
}

} // namespace StdinFile
