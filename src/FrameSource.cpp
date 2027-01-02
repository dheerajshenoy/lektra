#include "FrameSource.hpp"

#include "ApngDecoder.hpp"
#include "ImageColor.hpp"

#include <QFile>
#include <QImageReader>
#include <algorithm>

namespace
{
// GIF and animated WebP, which Qt reads frame by frame.
class ReaderFrames : public FrameSource
{
public:
    explicit ReaderFrames(const QString &path) : m_file(path) {}

    // False if the file is not an animation with several frames.
    bool open()
    {
        if (!m_file.open(QIODevice::ReadOnly) || !rewind())
            return false;
        // (A TIFF or an icon can have several images too, but does not play.)
        return m_reader->supportsAnimation() && m_reader->imageCount() > 1;
    }

    QImage nextFrame(int *delayMs, bool *wrapped) override
    {
        if (wrapped)
            *wrapped = false;
        QImage image = read();
        if (image.isNull() && m_started)
        {
            // Past the last frame: play again from the first
            if (!rewind())
                return {};
            image = read();
            if (wrapped)
                *wrapped = true;
        }
        if (image.isNull())
            return {};
        if (!m_started)
        {
            m_started = true;
            // Qt counts the repeats after the first round, -1 is for ever
            const int loops = m_reader->loopCount();
            m_plays         = loops < 0 ? 0 : loops + 1;
        }
        if (delayMs)
            *delayMs = std::max(10, m_reader->nextImageDelay());
        return image;
    }

    int playCount() const override
    {
        return m_plays;
    }

private:
    QImage read()
    {
        return m_reader->canRead() ? toSrgb(m_reader->read()) : QImage();
    }

    bool rewind()
    {
        m_reader.reset();
        if (!m_file.seek(0))
            return false;
        m_reader = std::make_unique<QImageReader>(&m_file);
        m_reader->setAutoTransform(true);
        return m_reader->canRead();
    }

    QFile m_file;
    std::unique_ptr<QImageReader> m_reader;
    int m_plays    = 0;
    bool m_started = false;
};
} // namespace

std::shared_ptr<FrameSource>
FrameSource::open(const QString &path)
{
    // Qt reports one frame for an APNG, so those are looked at first
    if (ApngDecoder::isAnimated(path))
        return ApngDecoder::load(path);
    auto frames = std::make_shared<ReaderFrames>(path);
    return frames->open() ? frames : nullptr;
}
