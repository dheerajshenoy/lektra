#pragma once

#include <QImage>
#include <QString>
#include <memory>

// Gives the frames of an animated image one after another. Not tied to a
// thread, but only one may use it at a time.
class FrameSource
{
public:
    // Opens an animated GIF, WebP or APNG; null if the file is not one. (JPEG
    // XL has JxlAnimation::load().)
    static std::shared_ptr<FrameSource> open(const QString &path);

    virtual ~FrameSource() = default;

    // The next frame, fully composited; null on failure. After the last frame
    // it starts again from the first and sets *wrapped. *delayMs is how long
    // to show it.
    virtual QImage nextFrame(int *delayMs = nullptr, bool *wrapped = nullptr)
        = 0;
    // How many times the file asks to be played (0 is for ever). Known once a
    // frame has been read.
    virtual int playCount() const = 0;
};
