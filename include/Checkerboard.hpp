#pragma once

#include <QImage>
#include <QPainter>

// What is drawn behind an image, for its transparent parts
enum class Checkerboard
{
    None,
    Light,
    Dark, // for inverted colors
};

// Fills `area` with squares that have the same size on screen at any zoom. They
// start at `origin`, so that they move along with what is drawn over them.
inline void
paintCheckerboard(QPainter *painter, const QRectF &area, const QPointF &origin,
                  Checkerboard board)
{
    if (board == Checkerboard::None)
        return;

    constexpr int SQUARE = 8;
    const auto tile      = [](QRgb a, QRgb b)
    {
        QImage image(2 * SQUARE, 2 * SQUARE, QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                image.setPixel(x, y, (x / SQUARE + y / SQUARE) % 2 ? b : a);
        return image;
    };
    static const QImage light = tile(qRgb(255, 255, 255), qRgb(204, 204, 204));
    static const QImage dark  = tile(qRgb(30, 30, 30), qRgb(60, 60, 60));

    const QTransform toScreen = painter->worldTransform();
    painter->save();
    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setBrushOrigin(toScreen.map(origin).toPoint());
    painter->fillRect(toScreen.mapRect(area),
                      QBrush(board == Checkerboard::Dark ? dark : light));
    painter->restore();
}
