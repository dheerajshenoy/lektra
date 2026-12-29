#pragma once

#include <QImage>
#include <QSize>
#include <QString>
#include <memory>
#include <mutex>

class QSvgRenderer;

// An SVG that stays loaded, so it can be drawn at any size. Drawn by librsvg
// if that is installed, otherwise by Qt. May be used from any thread.
class SvgSource
{
public:
    // Null if the file cannot be read as an SVG.
    static std::shared_ptr<SvgSource> open(const QString &path);

    ~SvgSource();
    SvgSource(const SvgSource &)            = delete;
    SvgSource &operator=(const SvgSource &) = delete;

    // The size the file asks for, in pixels.
    [[nodiscard]] QSize size() const noexcept
    {
        return m_size;
    }

    // The whole drawing, stretched to `size` pixels, on a transparent
    // background. Null on failure.
    [[nodiscard]] QImage render(const QSize &size) const;

private:
    SvgSource() = default;

    mutable std::mutex m_mutex;
    void *m_handle = nullptr; // RsvgHandle; null when Qt draws it
    std::unique_ptr<QSvgRenderer> m_renderer;
    double m_width  = 0.0; // as in the file, not rounded
    double m_height = 0.0;
    QSize m_size;
};
