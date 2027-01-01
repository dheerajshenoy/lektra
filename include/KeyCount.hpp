#pragma once

#include <QObject>

class QKeyEvent;

// The number typed before a key, like 5 in `5j`. It collects the digits that
// no text field and no keybinding wants, until a keybinding takes the count.
class KeyCount : public QObject
{
    Q_OBJECT
public:
    // `window` is the one whose keybindings take the count.
    explicit KeyCount(QWidget *window) noexcept;

    // For the key events that arrive at the window. True if the event was part
    // of the count, and nothing else may use it. `digitIsBound` tells whether a
    // keybinding starts with the digit: it then cannot start a count.
    bool handleEvent(QEvent *event, bool digitIsBound) noexcept;

    // The digit that the key press types, or -1
    static int digitOf(const QKeyEvent *event) noexcept;

    // The count, which is then used up; 0 if none was typed.
    int take() noexcept;
    void clear() noexcept;
    int value() const noexcept
    {
        return m_count;
    }

signals:
    void changed(int count); // 0 for none

protected:
    // Installed on the application only while there is a count
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    void set(int count) noexcept;
    void updateFilter() noexcept;

    QWidget *m_window;
    int m_count = 0;
    // A key other than a digit came after the count. If another one starts
    // and the count is still there, the first was not a keybinding.
    bool m_key_seen = false;
    // The Escape that cancelled the count does nothing else
    bool m_eat_escape = false;
    bool m_filtering  = false;
};
