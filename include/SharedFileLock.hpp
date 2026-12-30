#pragma once

#include <QDebug>
#include <QLockFile>
#include <QString>

// Held while a file that several Lektra windows (processes) write to is read,
// changed and written back, so that none of them loses what another one wrote.
class SharedFileLock
{
public:
    explicit SharedFileLock(const QString &filePath)
        : m_lock(filePath + QStringLiteral(".lock"))
    {
        // Held for a moment only. Going on without it (e.g. a file system
        // without locks) is better than not saving at all.
        if (!m_lock.tryLock(1000))
            qWarning() << "Could not lock" << filePath;
    }

private:
    QLockFile m_lock; // unlocks when destroyed
};
