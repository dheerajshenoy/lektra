#include "PageExport.hpp"

#include "ImageColor.hpp"
#include "Model.hpp"

#include <QCoreApplication>
#include <QImageReader>
#include <QImageWriter>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSaveFile>

namespace
{
QString
tr(const char *text)
{
    return QCoreApplication::translate("DocumentView", text);
}

// A page as a picture. A document with pages is drawn at the resolution that
// was asked for; an image document keeps its own pixels.
QImage
pageImage(Model *model, const PageExport &plan, int pageno,
          const std::shared_ptr<RenderCancel> &cancel)
{
    QImage image;
    if (!plan.imageFile.isEmpty())
    {
        QImageReader reader(plan.imageFile);
        reader.setAutoTransform(true);
        image = reader.read();
    }
    else
        image = model->renderPtsRegion(pageno, QRectF(),
                                       static_cast<float>(plan.dpi), cancel);
    return image.isNull() ? plan.screen.value(pageno) : image;
}
} // namespace

PageExportResult
runPageExport(Model *model, const PageExport &plan,
              const std::shared_ptr<RenderCancel> &cancel,
              const std::function<void()> &pageDone) noexcept
{
    PageExportResult result;
    const auto stopped = [&cancel] { return cancel && cancel->cancelled(); };
    const auto done    = [&pageDone]
    {
        if (pageDone)
            pageDone();
    };

    // Writes the pages of one file; says what went wrong in result.error.
    const auto writeFile
        = [&](const PageExport::File &file, QSaveFile &out) -> bool
    {
        const auto fail = [&result](const QString &message)
        {
            result.error = message;
            return false;
        };

        if (plan.kind == PageExport::Kind::Writer)
            return model->exportWithWriter(file.pages, out, plan.format,
                                           &result.error, cancel, done);

        if (plan.kind == PageExport::Kind::Picture)
        {
            const int p  = file.pages.front();
            QImage image = pageImage(model, plan, p, cancel);
            if (stopped())
                return false;
            if (image.isNull())
                return fail(tr("Page %1 could not be rendered").arg(p + 1));
            // The color profile is kept where the file can have it: not in a
            // BMP, and one for CMYK not in a PNG or WebP, which are RGB
            const bool cmyk = image.pixelFormat().colorModel()
                              == QPixelFormat::CMYK;
            if (plan.format == QLatin1String("bmp")
                || (cmyk
                    && (plan.format == QLatin1String("png")
                        || plan.format == QLatin1String("webp"))))
                image = toSrgb(std::move(image));
            QImageWriter writer(&out, plan.format.toLatin1());
            if (!writer.write(image))
                return fail(
                    tr("Page %1: %2").arg(p + 1).arg(writer.errorString()));
            done();
            return true;
        }

        QPdfWriter pdf(&out);
        pdf.setResolution(plan.dpi);
        pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
        QPainter painter;
        for (const int p : file.pages)
        {
            // The PDF does not get the color profile
            const QImage image = toSrgb(pageImage(model, plan, p, cancel));
            if (stopped())
                return false;
            if (image.isNull())
                return fail(tr("Page %1 could not be rendered").arg(p + 1));
            pdf.setPageSize(QPageSize(QSizeF(image.width() * 72.0 / plan.dpi,
                                             image.height() * 72.0 / plan.dpi),
                                      QPageSize::Point));
            if (!painter.isActive())
            {
                if (!painter.begin(&pdf))
                    return fail(tr("Could not write %1").arg(file.path));
            }
            else
                pdf.newPage();
            painter.drawImage(QRect(0, 0, pdf.width(), pdf.height()), image);
            done();
        }
        painter.end();
        return true;
    };

    for (const PageExport::File &file : plan.files)
    {
        // Until commit() the new content is in a temporary file next to the
        // old one, which goes away if it is not completed.
        QSaveFile out(file.path);
        out.setDirectWriteFallback(true); // a folder that is not writable
        bool ok = false;
        if (!stopped())
        {
            if (out.open(QIODevice::WriteOnly))
                ok = writeFile(file, out);
            else
                result.error = tr("Could not write %1").arg(file.path)
                               + QStringLiteral(": ") + out.errorString();
        }
        if (stopped())
        {
            out.cancelWriting();
            result.cancelled = true;
            result.error.clear();
            return result;
        }
        if (ok && !out.commit())
        {
            ok           = false;
            result.error = tr("Could not write %1").arg(file.path)
                           + QStringLiteral(": ") + out.errorString();
        }
        if (!ok)
        {
            out.cancelWriting();
            return result;
        }
        result.written << file.path;
    }
    result.ok = true;
    return result;
}
