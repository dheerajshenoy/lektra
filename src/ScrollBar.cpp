#include "ScrollBar.hpp"

#include <QApplication>
#include <QPointingDevice>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

static constexpr int GLIDE_MS = 150;

ScrollBar::ScrollBar(Qt::Orientation o, QWidget *parent) noexcept
    : QScrollBar(o, parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setContextMenuPolicy(Qt::NoContextMenu);

    m_glide.setStartValue(0.0);
    m_glide.setEndValue(1.0);
    m_glide.setDuration(GLIDE_MS);
    m_glide.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_glide, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &v) { glideStep(v.toDouble()); });
    connect(this, &QScrollBar::valueChanged, this, [this]
    {
        if (!m_gliding)
            m_glide.stop();
    });
    connect(this, &QScrollBar::sliderPressed, &m_glide,
            &QVariantAnimation::stop);
}

void
ScrollBar::setSmooth(bool smooth) noexcept
{
    m_smooth = smooth;
    if (!smooth)
        m_glide.stop();
}

void
ScrollBar::scrollBy(int delta) noexcept
{
    if (!m_smooth)
    {
        setValue(value() + delta);
        return;
    }

    int start = value();
    if (m_glide.state() == QAbstractAnimation::Running
        && (m_target > start) == (delta > 0))
        start = m_target;

    m_glide.stop();
    m_from   = value();
    m_target = std::clamp(start + delta, minimum(), maximum());
    if (m_target != m_from)
        m_glide.start();
}

void
ScrollBar::glideStep(double progress) noexcept
{
    if (m_glide.state() != QAbstractAnimation::Running)
        return;

    const int pos
        = m_from + static_cast<int>(std::lround((m_target - m_from) * progress));
    m_gliding = true;
    setValue(pos);
    m_gliding = false;

    // Something moved the view on the way, or the document got shorter.
    if (value() != pos)
        m_glide.stop();
}

void
ScrollBar::wheelEvent(QWheelEvent *event)
{
    const QPoint angle = event->angleDelta();
    const int delta
        = std::abs(angle.x()) > std::abs(angle.y()) ? angle.x() : angle.y();

    // Only the notches of a mouse wheel: a touchpad scrolls smoothly already.
    const bool notch = delta != 0 && delta % 120 == 0
                       && event->phase() == Qt::NoScrollPhase
                       && event->device()->type()
                              != QInputDevice::DeviceType::TouchPad;
    if (!m_smooth || !notch)
    {
        QScrollBar::wheelEvent(event);
        return;
    }

    // The distance Qt scrolls
    const int notches = delta / 120;
    const bool byPage
        = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    const int step = byPage ? pageStep()
                            : QApplication::wheelScrollLines() * singleStep();
    scrollBy(-std::clamp(notches * step, -pageStep(), pageStep()));
    event->accept();
}

void
ScrollBar::setSize(int size) noexcept
{
    if (m_size != size)
    {
        m_size = size;
    }
}

void
ScrollBar::setSearchMarkers(std::vector<double> markers) noexcept
{
    if (markers.empty())
    {
        if (m_markers.empty())
            return;
        m_markers.clear();
    }
    else
    {
        if (markers == m_markers)
            return;
        m_markers = std::move(markers);
    }
    update();
}

void
ScrollBar::paintEvent(QPaintEvent *event)
{
    QScrollBar::paintEvent(event);

    if (m_markers.empty())
        return;

    QStyleOptionSlider opt;
    initStyleOption(&opt);

    const QRect groove = style()->subControlRect(
        QStyle::CC_ScrollBar, &opt, QStyle::SC_ScrollBarGroove, this);
    if (!groove.isValid())
        return;

    const int range = maximum() - minimum();
    if (range <= 0)
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(255, 200, 0, 200), 2));

    const int minv = minimum();
    const int maxv = maximum();

    if (orientation() == Qt::Vertical)
    {
        const int top = groove.top();
        const int h   = groove.height() - 1;
        for (const double mv : m_markers)
        {
            if (mv < minv || mv > maxv)
                continue;
            const int y = top + static_cast<int>((mv - minv) / range * h);
            p.drawLine(groove.left(), y, groove.right(), y);
        }
    }
    else
    {
        const int left = groove.left();
        const int w    = groove.width() - 1;
        for (const double mv : m_markers)
        {
            if (mv < minv || mv > maxv)
                continue;
            const int x = left + static_cast<int>((mv - minv) / range * w);
            p.drawLine(x, groove.top(), x, groove.bottom());
        }
    }
}
