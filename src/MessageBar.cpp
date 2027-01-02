#include "MessageBar.hpp"

#include "ElidableLabel.hpp"

#include <QColor>
#include <QEvent>
#include <QHBoxLayout>
#include <QPushButton>
#include <QTextLayout>
#include <algorithm>
#include <cmath>

namespace
{
// How many messages wait behind the one on screen
constexpr int kMaxWaiting   = 2;
// How long a message stays when another one is waiting
constexpr int kMinVisibleMs = 1000;
// The popup: space around it, and the most its text may take
constexpr int kPopupMargin    = 12;
constexpr int kPopupBorder    = 1;
constexpr int kPopupTextWidth = 440;
constexpr int kPopupMaxLines  = 5;

int
toMs(float sec) noexcept
{
    return static_cast<int>(std::clamp(sec, 0.0f, 86400.0f) * 1000);
}

// Breaks the text into lines of at most `width`, also inside long words such
// as file names. The last line ends in "…" if there is more.
QString
wrapped(QString text, const QFont &font, int width)
{
    text = text.trimmed();
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(QLatin1Char('\n'), QChar::LineSeparator);

    QTextLayout layout(text, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);

    QStringList lines;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid();
         line           = layout.createLine())
    {
        line.setLineWidth(width);
        const int start = line.textStart();
        if (lines.size() == kPopupMaxLines - 1
            && start + line.textLength() < text.size())
        {
            QString rest = text.mid(start);
            rest.replace(QChar::LineSeparator, QLatin1Char(' '));
            lines << QFontMetrics(font).elidedText(rest, Qt::ElideRight, width);
            break;
        }
        QString part = text.mid(start, line.textLength());
        part.remove(QChar::LineSeparator);
        lines << part.trimmed();
    }
    layout.endLayout();
    return lines.join(QLatin1Char('\n'));
}

// `amount` of `color` on `base`
QColor
mixed(const QColor &base, const QColor &color, double amount)
{
    const auto mix = [amount](int from, int to)
    { return static_cast<int>(std::lround(from + (to - from) * amount)); };
    return QColor(mix(base.red(), color.red()),
                  mix(base.green(), color.green()),
                  mix(base.blue(), color.blue()));
}
} // namespace

MessageBar::MessageBar(QWidget *parent)
    : QFrame(parent), m_layout(new QHBoxLayout(this)),
      m_label(new ElidableLabel(this)), m_popup_label(new QLabel(this)),
      m_close(new QPushButton(QStringLiteral("×"), this))
{
    setObjectName("messageBar");
    // Messages quote file names and patterns, which are not markup
    m_label->setTextFormat(Qt::PlainText);
    m_popup_label->setTextFormat(Qt::PlainText);

    m_close->setObjectName("messageClose");
    m_close->setFlat(true);
    m_close->setFocusPolicy(Qt::NoFocus);
    m_close->setCursor(Qt::PointingHandCursor);
    m_close->setToolTip(tr("Close"));
    m_close->setAccessibleName(tr("Close"));
    m_close->setFixedSize(22, 22);
    connect(m_close, &QPushButton::clicked, this, [this]() { dismiss(); });

    m_layout->addWidget(m_label);
    m_layout->addWidget(m_popup_label);
    m_layout->addWidget(m_close, 0, Qt::AlignTop);
    setStyle(nullptr, m_position);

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
        m_current = {};
        display();
        return;
    }

    m_showing = true;
    m_current = m_queue.dequeue();
    display();

    int ms = toMs(m_current.duration);
    if (!m_queue.isEmpty())
        ms = std::min(ms, kMinVisibleMs);
    m_shown.start();
    m_timer.start(ms);
}

void
MessageBar::setStyle(QWidget *area,
                     Config::MessageBar::Position position) noexcept
{
    if (m_area)
        m_area->removeEventFilter(this);
    m_area     = area;
    m_position = position;
    if (m_area)
        m_area->installEventFilter(this);

    const bool floating = m_area != nullptr;
    m_label->setVisible(!floating);
    m_popup_label->setVisible(floating);
    m_layout->setSpacing(8);
    if (floating)
        m_layout->setContentsMargins(12, 6, 6, 6);
    else
        m_layout->setContentsMargins(8, 0, 8, 0);
    display();
}

void
MessageBar::setPendingInput(const QString &text) noexcept
{
    if (m_pending_input == text)
        return;
    m_pending_input = text;
    display();
}

void
MessageBar::setPrompt(const QString &text) noexcept
{
    if (m_prompt == text)
        return;
    m_prompt = text;
    if (!text.isEmpty())
    {
        // Older messages must not hide what is asked for now
        m_timer.stop();
        m_queue.clear();
        m_showing = false;
        m_current = {};
    }
    display();
}

void
MessageBar::display() noexcept
{
    const bool prompt = isPromptShown();
    setAttribute(Qt::WA_TransparentForMouseEvents, prompt);
    m_close->setVisible(m_area && !prompt);

    if (hasText())
    {
        applyLevel(m_showing && m_pending_input.isEmpty()
                       ? m_current.level
                       : MessageLog::Level::Info);
        setToolTip(QStringLiteral("<span>%1</span>")
                       .arg(text().toHtmlEscaped()));
    }
    else
    {
        setStyleSheet({});
        setToolTip({});
    }

    if (m_area)
    {
        place();
        setVisible(hasText());
        return;
    }

    m_label->setFullText(text());
    setMinimumWidth(0);
    setMaximumWidth(QWIDGETSIZE_MAX);
    // Without a message it is there, but has no height
    setFixedHeight(hasText() ? 30 : 0);
    show();
}

void
MessageBar::place() noexcept
{
    if (!m_area || !hasText())
        return;

    const QRect area(m_area->mapTo(parentWidget(), QPoint(0, 0)),
                     m_area->size());
    const QMargins inside = m_layout->contentsMargins();
    const int around      = inside.left() + inside.right() + m_layout->spacing()
                       + m_close->width() + 2 * kPopupBorder;
    const int width = std::clamp(area.width() - 2 * kPopupMargin - around, 40,
                                 kPopupTextWidth);
    m_popup_label->ensurePolished();
    m_popup_label->setText(
        wrapped(text(), m_popup_label->font(), width));
    m_layout->invalidate();
    // The border takes its space from the layout
    setFixedSize(m_layout->sizeHint()
                 + QSize(2 * kPopupBorder, 2 * kPopupBorder));

    using Position  = Config::MessageBar::Position;
    const bool left = m_position == Position::TopLeft
                      || m_position == Position::BottomLeft;
    const bool top = m_position == Position::TopLeft
                     || m_position == Position::TopRight;
    move(left ? area.x() + kPopupMargin
              : area.x() + area.width() - this->width() - kPopupMargin,
         top ? area.y() + kPopupMargin
             : area.y() + area.height() - height() - kPopupMargin);
    raise();
}

bool
MessageBar::eventFilter(QObject *object, QEvent *event)
{
    if (object == m_area
        && (event->type() == QEvent::Resize || event->type() == QEvent::Move))
        place();
    return QFrame::eventFilter(object, event);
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
    if (m_area)
    {
        // Solid, to be readable over a page
        const QColor window = palette().color(QPalette::Window);
        setStyleSheet(QString("QFrame#messageBar { background: %1; "
                              "border: %3px solid %2; border-radius: 6px; }")
                          .arg(mixed(window, color, 45 / 255.0).name(),
                               mixed(window, color, 0.45).name())
                          .arg(kPopupBorder));
        return;
    }
    setStyleSheet(
        QString("QFrame#messageBar { background: rgba(%1, %2, %3, 45); }")
            .arg(color.red())
            .arg(color.green())
            .arg(color.blue()));
}
