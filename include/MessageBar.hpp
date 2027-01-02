#pragma once

#include "Config.hpp"
#include "MessageLog.hpp"

#include <QElapsedTimer>
#include <QFrame>
#include <QPointer>
#include <QQueue>
#include <QTimer>

class ElidableLabel;
class QHBoxLayout;
class QLabel;
class QPushButton;

// Shows a message for a few seconds, in a popup that floats over the document
// or in one line above the statusbar. It never takes focus. A new message does not wait for the full time of the
// ones before it: they are cut short, and the oldest are dropped when several
// queue up.
class MessageBar : public QFrame
{
public:
    MessageBar(QWidget *parent = nullptr);
    // Floats in a corner of `area`, which has to be inside the parent of this
    // widget. Without an area it is a line, for the parent's layout to place.
    void setStyle(QWidget *area, Config::MessageBar::Position position) noexcept;
    // The bar is tinted according to `level`.
    void showMessage(const QString &msg, float sec = 2.0f,
                     MessageLog::Level level = MessageLog::Level::Info) noexcept;
    // Closes the message on screen and shows the next one, if any. Returns
    // whether there was a message.
    bool dismiss() noexcept;
    // Shown in place of the messages until it is set to an empty text. It is
    // for what is being typed, and neither waits nor ends by itself.
    void setPendingInput(const QString &text) noexcept;
    // Tells the user what the running command waits for. It stays until it is
    // set to an empty text; messages are shown over it for their time. Mouse
    // events go through it, as the document below may be what is asked for.
    void setPrompt(const QString &text) noexcept;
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

protected:
    // Follows the size of the area
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    void showNext() noexcept;
    // Shows m_current, or nothing, in the style that is set.
    void display() noexcept;
    // Sizes the popup for its message and puts it in its corner.
    void place() noexcept;
    void applyLevel(MessageLog::Level level) noexcept;

    // The text to show now
    const QString &text() const noexcept
    {
        if (!m_pending_input.isEmpty())
            return m_pending_input;
        return m_showing ? m_current.message : m_prompt;
    }
    bool hasText() const noexcept
    {
        return m_showing || !m_pending_input.isEmpty() || !m_prompt.isEmpty();
    }
    bool isPromptShown() const noexcept
    {
        return !m_showing && m_pending_input.isEmpty() && !m_prompt.isEmpty();
    }

    bool m_showing = false;
    QString m_pending_input;
    QString m_prompt;
    MessageItem m_current{};
    QQueue<MessageItem> m_queue;
    QTimer m_timer;        // ends the message on screen
    QElapsedTimer m_shown; // since the message on screen appeared
    QHBoxLayout *m_layout  = nullptr;
    ElidableLabel *m_label = nullptr; // the text in the line
    QLabel *m_popup_label  = nullptr; // the text in the popup, on several lines
    QPushButton *m_close   = nullptr; // only in the popup
    QPointer<QWidget> m_area;         // null for the line
    Config::MessageBar::Position m_position
        = Config::MessageBar::Position::BottomLeft;
};
