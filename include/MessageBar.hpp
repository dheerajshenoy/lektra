#pragma once

#include "MessageLog.hpp"

#include <QElapsedTimer>
#include <QFrame>
#include <QQueue>
#include <QTimer>

class ElidableLabel;

// One line above the statusbar that shows a message for a few seconds. It
// never takes focus. A new message does not wait for the full time of the
// ones before it: they are cut short, and the oldest are dropped when several
// queue up.
class MessageBar : public QFrame
{
public:
    MessageBar(QWidget *parent = nullptr);
    // The bar is tinted according to `level`.
    void showMessage(const QString &msg, float sec = 2.0f,
                     MessageLog::Level level = MessageLog::Level::Info) noexcept;
    // Closes the message on screen and shows the next one, if any. Returns
    // whether there was a message.
    bool dismiss() noexcept;
    bool isShowing() const noexcept
    {
        return m_showing;
    }

    struct MessageItem
    {
        QString message;
        float duration;
        MessageLog::Level level;

        bool operator==(const MessageItem &other) const noexcept
        {
            return message == other.message && level == other.level;
        }
    };

private:
    void showNext() noexcept;
    void applyLevel(MessageLog::Level level) noexcept;

    bool m_showing = false;
    MessageItem m_current{};
    QQueue<MessageItem> m_queue;
    QTimer m_timer;        // ends the message on screen
    QElapsedTimer m_shown; // since the message on screen appeared
    ElidableLabel *m_label = nullptr;
};
