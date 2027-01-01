#include "KeyCount.hpp"

#include <QApplication>
#include <QKeyEvent>
#include <QWidget>

namespace
{
constexpr int kMaxCount = 999999;

bool
isModifier(int key) noexcept
{
    switch (key)
    {
        case Qt::Key_Shift:
        case Qt::Key_Control:
        case Qt::Key_Alt:
        case Qt::Key_AltGr:
        case Qt::Key_Meta:
        case Qt::Key_CapsLock:
        case Qt::Key_NumLock:
            return true;
        default:
            return false;
    }
}
} // namespace

KeyCount::KeyCount(QWidget *window) noexcept
    : QObject(window), m_window(window)
{
}

int
KeyCount::digitOf(const QKeyEvent *event) noexcept
{
    if (event->modifiers()
        & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return -1;

    // The text and not the key: some layouts have the digits on Shift
    const QString text = event->text();
    if (text.size() != 1 || text.at(0) < QLatin1Char('0')
        || text.at(0) > QLatin1Char('9'))
        return -1;
    return text.at(0).unicode() - '0';
}

bool
KeyCount::handleEvent(QEvent *event, bool digitIsBound) noexcept
{
    // Arrives before the keybindings are looked up, except within a sequence
    // like `g,g`. If it is accepted they are not.
    if (event->type() == QEvent::ShortcutOverride)
    {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (isModifier(keyEvent->key()))
            return false;

        m_eat_escape = false;
        if (m_key_seen)
            clear();

        const int digit = digitOf(keyEvent);
        if (digit >= 0)
        {
            if (m_count == 0 && (digit == 0 || digitIsBound))
                return false;
            if (m_count <= (kMaxCount - digit) / 10)
                set(m_count * 10 + digit);
            event->accept();
            return true;
        }

        if (m_count == 0)
        {
            updateFilter();
            return false;
        }

        if (keyEvent->key() == Qt::Key_Escape)
        {
            m_eat_escape = true;
            clear();
            event->accept();
            return true;
        }

        m_key_seen = true;
        return false;
    }

    // Only keys that no keybinding has used arrive as a key press
    if (event->type() == QEvent::KeyPress && m_count > 0)
    {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (!isModifier(keyEvent->key()) && digitOf(keyEvent) < 0)
            clear();
    }
    return false;
}

int
KeyCount::take() noexcept
{
    const int count = m_count;
    clear();
    return count;
}

void
KeyCount::clear() noexcept
{
    m_key_seen = false;
    set(0);
}

void
KeyCount::set(int count) noexcept
{
    const bool differs = m_count != count;
    m_count            = count;
    updateFilter();
    if (differs)
        emit changed(count);
}

void
KeyCount::updateFilter() noexcept
{
    const bool needed = m_count > 0 || m_eat_escape;
    if (needed == m_filtering)
        return;
    m_filtering = needed;
    if (needed)
        qApp->installEventFilter(this);
    else
        qApp->removeEventFilter(this);
}

bool
KeyCount::eventFilter(QObject *object, QEvent *event)
{
    switch (event->type())
    {
        case QEvent::MouseButtonPress:
            clear();
            break;

        case QEvent::WindowDeactivate:
            if (object == m_window)
            {
                m_eat_escape = false;
                clear();
            }
            break;

        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        {
            const auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (!m_eat_escape || keyEvent->key() != Qt::Key_Escape)
                break;
            if (event->type() == QEvent::KeyRelease
                && !keyEvent->isAutoRepeat())
            {
                m_eat_escape = false;
                updateFilter();
            }
            return true;
        }

        default:
            break;
    }
    return QObject::eventFilter(object, event);
}
