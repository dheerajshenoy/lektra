#pragma once

#include <QColorSpace>
#include <QImage>

// The image in sRGB, which is what everything else is drawn in and what the
// window system expects. An image without a color profile is taken to be sRGB
// already, and one that cannot be converted is returned as it is.
inline QImage
toSrgb(QImage image)
{
    const QColorSpace from = image.colorSpace();
    const QColorSpace srgb(QColorSpace::SRgb);
    if (!image.isNull() && from.isValid() && from != srgb)
        image.convertToColorSpace(srgb); // in place: it can be a large image
    return image;
}
