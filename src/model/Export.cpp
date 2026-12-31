#include "Model.hpp"

#include <QIODevice>
#include <QtConcurrent/QtConcurrent>

namespace
{
// Runs `fn` with MuPDF's errors turned into a message; false if there was one.
// Nothing with a destructor may live inside `fn`: an error jumps over it.
template <typename Fn>
bool
guarded(fz_context *ctx, QString &problem, Fn &&fn)
{
    volatile bool ok = false;
    fz_try(ctx)
    {
        fn();
        ok = true;
    }
    fz_catch(ctx)
    {
        problem = QString::fromUtf8(fz_caught_message(ctx));
        fz_ignore_error(ctx);
    }
    return ok;
}

// An output that writes to `device`. Throws MuPDF errors.
fz_output *
outputTo(fz_context *ctx, QIODevice &device)
{
    fz_output *out = fz_new_output(
        ctx, 1 << 16, &device,
        [](fz_context *ctx, void *state, const void *data, size_t n)
    {
        const auto size = static_cast<qint64>(n);
        if (static_cast<QIODevice *>(state)->write(
                static_cast<const char *>(data), size)
            != size)
            fz_throw(ctx, FZ_ERROR_SYSTEM, "Could not write the file");
    }, nullptr, nullptr);
    out->tell = [](fz_context *, void *state) -> int64_t
    { return static_cast<QIODevice *>(state)->pos(); };
    return out;
}
} // namespace

// Writes pages with MuPDF's document writers: pdf, text, html, xhtml, cbz,
// docx, odt, and svg (a single page). Runs on any thread: it has its own
// context, and holds the document only while it reads a page, so the view can
// go on using it.
bool
Model::exportWithWriter(const std::vector<int> &pages, QIODevice &device,
                        const QString &format, QString *error,
                        const std::shared_ptr<RenderCancel> &cancel,
                        const std::function<void()> &pageDone) noexcept
{
    auto fail = [error](const QString &message)
    {
        if (error)
            *error = message;
        return false;
    };

    QString fmt = format.toLower();
    if (fmt == QLatin1String("txt"))
        fmt = QStringLiteral("text");
    static const QStringList known
        = {"pdf", "text", "html", "xhtml", "cbz", "docx", "odt", "svg"};
    if (!known.contains(fmt))
        return fail(tr("Cannot write \"%1\" files").arg(format));
    if (pages.empty())
        return fail(tr("No pages were given"));
    if (fmt == QLatin1String("svg") && pages.size() != 1)
        return fail(tr("One file name is needed for each page"));

    fz_context *ctx = cloneContext();
    if (!ctx)
        return fail(tr("Writing failed"));

    const auto stopped = [&cancel] { return cancel && cancel->cancelled(); };
    fz_cookie *cookie  = cancel ? &cancel->cookie : nullptr;
    QString problem;
    bool ok = true;

    // Reads one page with the document locked; `read` may throw MuPDF errors.
    // False if that failed or the export was cancelled.
    const auto withDocument = [&](auto &&read)
    {
        std::lock_guard<std::mutex> lock(m_doc_mutex);
        if (stopped())
            return false;
        if (!supportsWriterExport())
        {
            problem = tr("This kind of document cannot be written in that "
                         "format");
            return false;
        }
        return guarded(ctx, problem, read) && !stopped();
    };

    bool isPdf = false;
    {
        std::lock_guard<std::mutex> lock(m_doc_mutex);
        isPdf = m_pdf_doc != nullptr;
    }

    if (fmt == QLatin1String("pdf") && isPdf)
    {
        // A PDF from a PDF: copy the original pages, which keeps their fonts
        // (so the text can still be selected and searched), links and
        // annotations. Drawing them again with a document writer would lose
        // the text mapping.
        pdf_document *copy = nullptr;
        pdf_graft_map *map = nullptr;
        ok                 = guarded(ctx, problem, [&]
        {
            copy = pdf_create_document(ctx);
            map  = pdf_new_graft_map(ctx, copy);
        });
        for (const int pageno : pages)
        {
            ok = ok && withDocument([&]
            { pdf_graft_mapped_page(ctx, map, -1, m_pdf_doc, pageno); });
            if (!ok)
                break;
            if (pageDone)
                pageDone();
        }
        {
            std::lock_guard<std::mutex> lock(m_doc_mutex);
            pdf_drop_graft_map(ctx, map); // lets go of the document
        }
        // The copy has everything it needs, so the document is free again
        fz_output *out = nullptr;
        ok             = ok && guarded(ctx, problem, [&]
        {
            pdf_write_options options = pdf_default_write_options;
            options.do_garbage        = 1;
            out                       = outputTo(ctx, device);
            pdf_write_document(ctx, copy, out, &options);
            fz_close_output(ctx, out);
        });
        fz_drop_output(ctx, out);
        pdf_drop_document(ctx, copy);
    }
    else
    {
        const QByteArray fmtBytes  = fmt.toLatin1();
        fz_document_writer *writer = nullptr;
        ok                         = guarded(ctx, problem, [&]
        {
            // The writer takes the output
            writer = fz_new_document_writer_with_output(
                ctx, outputTo(ctx, device), fmtBytes.constData(), "");
        });
        for (const int pageno : pages)
        {
            fz_page *page = nullptr;
            fz_var(page);
            ok = ok && withDocument([&]
            {
                fz_try(ctx)
                {
                    page = fz_load_page(ctx, m_doc, pageno);
                    fz_device *device
                        = fz_begin_page(ctx, writer, fz_bound_page(ctx, page));
                    fz_try(ctx)
                    {
                        fz_run_page(ctx, page, device, fz_identity, cookie);
                    }
                    fz_always(ctx)
                    {
                        fz_end_page(ctx, writer); // also closes the device
                    }
                    fz_catch(ctx)
                    {
                        fz_rethrow(ctx);
                    }
                }
                fz_always(ctx)
                {
                    fz_drop_page(ctx, page);
                }
                fz_catch(ctx)
                {
                    fz_rethrow(ctx);
                }
            });
            if (!ok)
                break;
            if (pageDone)
                pageDone();
        }
        ok = ok && guarded(ctx, problem, [&]
        { fz_close_document_writer(ctx, writer); });
        fz_drop_document_writer(ctx, writer);
    }

    fz_drop_context(ctx);

    if (ok)
        return true;
    return fail(stopped()             ? QString()
                : problem.isEmpty() ? tr("Writing failed")
                                    : problem);
}

// Runs an export on another thread. `cancel` is told to stop, and waited for,
// when the document goes away.
QFuture<void>
Model::startExport(std::function<void()> task,
                   const std::shared_ptr<RenderCancel> &cancel) noexcept
{
    {
        std::lock_guard<std::mutex> lock(m_work_mutex);
        std::erase_if(m_export_cancels,
                      [](const auto &c) { return c.expired(); });
        m_export_cancels.push_back(cancel);
    }
    QFuture<void> future = QtConcurrent::run(std::move(task));
    trackWork(future);
    return future;
}
