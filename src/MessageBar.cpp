#include "MessageBar.hpp"

#include "ElidableLabel.hpp"

#include <QColor>
#include <QHBoxLayout>
#include <algorithm>

namespace
{
// How many messages wait behind the one on screen
constexpr int kMaxWaiting   = 2;
// How long a message stays when another one is waiting
constexpr int kMinVisibleMs = 1000;

int
toMs(float sec) noexcept
{
    return static_cast<int>(std::clamp(sec, 0.0f, 86400.0f) * 1000);
}
} // namespace

MessageBar::MessageBar(QWidget *parent)
    : QFrame(parent), m_label(new ElidableLabel(this))
{
    setObjectName("messageBar");
    // Messages quote file names and patterns, which are not markup
    m_label->setTextFormat(Qt::PlainText);
    QHBoxLayout *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_label);
    setLayout(layout);
    setFixedHeight(0);

    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this]() { showNext(); });
}

void
MessageBar::showMessage(const QString &msg, float sec,
                        MessageLog::Level level) noexcept
{
    const MessageItem item{.message = msg, .duration = sec, .level = level};

    if (!m_showing)
    {
        m_queue.enqueue(item);
        showNext();
        return;
    }

    if (m_queue.isEmpty() && item == m_current)
    {
        m_shown.start();
        m_timer.start(toMs(sec));
        return;
    }

    m_queue.removeAll(item);
    m_queue.enqueue(item);
    while (m_queue.size() > kMaxWaiting)
        m_queue.dequeue();

    const int left
        = std::max(0, kMinVisibleMs - static_cast<int>(m_shown.elapsed()));
    if (left < m_timer.remainingTime())
        m_timer.start(left);
}

bool
MessageBar::dismiss() noexcept
{
    if (!m_showing)
        return false;
    showNext();
    return true;
}

void
MessageBar::showNext() noexcept
{
    m_timer.stop();

    if (m_queue.isEmpty())
    {
        m_showing = false;
        setFixedHeight(0);
        setStyleSheet({});
        m_label->setFullText({});
        m_label->setToolTip({});
        return;
    }

    m_showing = true;
    m_current = m_queue.dequeue();

    applyLevel(m_current.level);
    m_label->setFullText(m_current.message);
    m_label->setToolTip(QStringLiteral("<span>%1</span>")
                            .arg(m_current.message.toHtmlEscaped()));
    setFixedHeight(30);

    int ms = toMs(m_current.duration);
    if (!m_queue.isEmpty())
        ms = std::min(ms, kMinVisibleMs);
    m_shown.start();
    m_timer.start(ms);
}

void
MessageBar::applyLevel(MessageLog::Level level) noexcept
{
    QColor color;
    switch (level)
    {
        case MessageLog::Level::Warning:
            color = QColor(230, 160, 20);
            break;
        case MessageLog::Level::Error:
            color = QColor(220, 60, 60);
            break;
        case MessageLog::Level::Info:
            color = palette().color(QPalette::Highlight);
            break;
    }
    setStyleSheet(
        QString("QFrame#messageBar { background: rgba(%1, %2, %3, 45); "
                "border-left: 3px solid rgb(%1, %2, %3); }")
            .arg(color.red())
            .arg(color.green())
            .arg(color.blue()));
}
