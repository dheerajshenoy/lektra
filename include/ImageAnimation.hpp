#pragma once

#include <QFutureWatcher>
#include <QImage>
#include <QObject>
#include <QTimer>
#include <memory>

class FrameSource;

// Plays an animated image. Each frame is decoded in the background while the
// one before it is showing, so only two are kept in memory.
class ImageAnimation : public QObject
{
    Q_OBJECT
public:
    // `first` is the first frame of `source`, which has already been read, and
    // is shown for `delayMs`.
    ImageAnimation(std::shared_ptr<FrameSource> source, QImage first,
                   int delayMs, QObject *parent = nullptr);
    ~ImageAnimation() override;

    bool isRunning() const
    {
        return m_running;
    }
    void start();
    void stop();
    // The frame that is showing now.
    QImage currentImage() const
    {
        return m_frame;
    }

signals:
    // A new frame is showing.
    void frameChanged();

private:
    struct Frame
    {
        QImage image;
        int delayMs  = 100;
        bool wrapped = false; // the first frame of another round
    };

    void decodeNext();
    void advance();

    std::shared_ptr<FrameSource> m_source;
    QFutureWatcher<Frame> m_decoder; // the next frame
    QTimer m_timer;
    QImage m_frame;
    int m_delayMs    = 100;
    int m_roundsDone = 0;
    bool m_requested = false; // m_decoder has, or is getting, the next frame
    bool m_due       = false; // the frame has been showing for long enough
    bool m_running   = false;
    bool m_finished  = false; // one that plays a set number of times has
                              // played them all
};
