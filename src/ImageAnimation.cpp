#include "ImageAnimation.hpp"

#include "FrameSource.hpp"

#include <QtConcurrent/QtConcurrent>

ImageAnimation::ImageAnimation(std::shared_ptr<FrameSource> source,
                               QImage first, int delayMs, QObject *parent)
    : QObject(parent), m_source(std::move(source)), m_frame(std::move(first)),
      m_delayMs(delayMs)
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, [this]
    {
        m_due = true;
        advance();
    });
    connect(&m_decoder, &QFutureWatcher<Frame>::finished, this,
            &ImageAnimation::advance);
}

// A frame that is still being decoded keeps the source alive by itself.
ImageAnimation::~ImageAnimation() = default;

void
ImageAnimation::start()
{
    if (m_running || m_finished)
        return;
    m_running = true;
    m_due     = false;
    m_timer.start(m_delayMs);
    decodeNext();
}

void
ImageAnimation::stop()
{
    // The frame that was asked for is kept for when it is started again
    m_running = false;
    m_timer.stop();
}

void
ImageAnimation::decodeNext()
{
    if (m_requested)
        return;
    m_requested = true;
    m_decoder.setFuture(QtConcurrent::run([source = m_source]
    {
        Frame frame;
        frame.image = source->nextFrame(&frame.delayMs, &frame.wrapped);
        return frame;
    }));
}

// Shows the next frame once it is both decoded and due.
void
ImageAnimation::advance()
{
    if (!m_running || !m_due || !m_requested || !m_decoder.isFinished())
        return;

    const Frame next = m_decoder.result();
    m_requested      = false;
    m_due            = false;
    if (next.image.isNull())
    {
        stop();
        return;
    }

    if (next.wrapped)
    {
        // A round has been played. A file can ask for a set number of rounds
        // (0 is for ever); after the last one the animation stays on its last
        // frame, which is still the one showing.
        ++m_roundsDone;
        const int playCount = m_source->playCount();
        if (playCount > 0 && m_roundsDone >= playCount)
        {
            m_finished = true;
            stop();
            return;
        }
    }

    m_frame   = next.image;
    m_delayMs = next.delayMs;
    emit frameChanged();
    if (m_running)
    {
        m_timer.start(m_delayMs);
        decodeNext();
    }
}
