#include "Model.hpp"

#include <QCryptographicHash>
#include <QSaveFile>
#include <cstring>
#include <set>

namespace
{
// A PDF of a few MB can unpack to far more; stop before it fills the disk.
constexpr qint64 MAX_ATTACHMENT_BYTES = qint64{2} << 30;

struct FoundFile
{
    pdf_obj *spec; // the file specification, kept
    int page;      // 0-based, -1 for the document
};

// The stream with the contents of a file specification, null if it only names
// a file outside of the PDF. (Not pdf_is_embedded_file(): that wants a /Type,
// which many PDFs leave out.)
pdf_obj *
embeddedStream(fz_context *ctx, pdf_obj *spec)
{
    pdf_obj *ef = pdf_dict_get(ctx, spec, PDF_NAME(EF));
    for (pdf_obj *key : {PDF_NAME(UF), PDF_NAME(F), PDF_NAME(Unix),
                         PDF_NAME(DOS), PDF_NAME(Mac)})
    {
        pdf_obj *file = pdf_dict_get(ctx, ef, key);
        if (pdf_is_stream(ctx, file))
            return file;
    }
    return nullptr;
}

void
addFile(fz_context *ctx, std::vector<FoundFile> &found, pdf_obj *spec, int page)
{
    if (embeddedStream(ctx, spec))
        found.push_back({pdf_keep_obj(ctx, spec), page});
}

void
addFiles(fz_context *ctx, std::vector<FoundFile> &found, pdf_obj *specs,
         int page)
{
    const int count = pdf_array_len(ctx, specs);
    for (int i = 0; i < count; ++i)
        addFile(ctx, found, pdf_array_get(ctx, specs, i), page);
}
} // namespace

// The name comes from the PDF, so it can hold anything: a path, characters
// that hide its real ending, or a name that is special to the system.
QString
Model::safeFileName(const QString &name) noexcept
{
    QString path = name;
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));

    QString safe;
    for (const QChar c : path.mid(path.lastIndexOf(QLatin1Char('/')) + 1))
    {
        const ushort u = c.unicode();
        const bool direction
            = u == 0x061C || u == 0x200E || u == 0x200F
              || (u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069);
        if (c.category() == QChar::Other_Control || direction
            || u == 0x2028 || u == 0x2029)
            continue;
        safe += QStringLiteral("<>:\"|?*").contains(c) ? QLatin1Char('_') : c;
    }

    // No hidden files, and Windows drops dots and spaces at the end
    qsizetype start = 0;
    qsizetype end   = safe.size();
    const auto isEdge
        = [&](qsizetype i) { return safe[i] == u'.' || safe[i].isSpace(); };
    while (start < end && isEdge(start))
        ++start;
    while (end > start && isEdge(end - 1))
        --end;
    safe = safe.mid(start, end - start);

    // File systems allow 255 bytes; this leaves room for a " (2)"
    constexpr qsizetype MAX_BYTES = 200;
    if (safe.toUtf8().size() > MAX_BYTES)
    {
        const qsizetype dot  = safe.lastIndexOf(QLatin1Char('.'));
        const QString suffix = dot > 0 && safe.size() - dot <= 16
                                   ? safe.mid(dot)
                                   : QString();
        safe.chop(suffix.size());
        while (safe.toUtf8().size() + suffix.toUtf8().size() > MAX_BYTES)
            safe.chop(safe.back().isLowSurrogate() ? 2 : 1);
        safe += suffix;
    }

    static const QRegularExpression reserved(
        QStringLiteral("^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])(\\.|$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(safe).hasMatch())
        safe.prepend(QLatin1Char('_'));

    return safe.isEmpty() ? QStringLiteral("attachment") : safe;
}

std::vector<Model::EmbeddedFile>
Model::embeddedFiles() noexcept
{
    std::lock_guard<std::mutex> lock(m_doc_mutex);

    std::vector<EmbeddedFile> files;
    if (!m_pdf_doc)
        return files;

    std::vector<FoundFile> found;
    int pages     = 0;
    pdf_obj *tree = nullptr;
    fz_var(tree);
    fz_var(pages);

    // Each part on its own, so that a damaged one does not hide the others.
    fz_try(m_ctx)
    {
        tree = pdf_load_name_tree(m_ctx, m_pdf_doc, PDF_NAME(EmbeddedFiles));
        const int count = pdf_dict_len(m_ctx, tree);
        for (int i = 0; i < count; ++i)
            addFile(m_ctx, found, pdf_dict_get_val(m_ctx, tree, i), -1);
    }
    fz_always(m_ctx)
    {
        pdf_drop_obj(m_ctx, tree);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "Could not read the attachments:"
                   << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
    }

    fz_try(m_ctx)
    {
        addFiles(m_ctx, found,
                 pdf_dict_getp(m_ctx, pdf_trailer(m_ctx, m_pdf_doc),
                               "Root/AF"),
                 -1);
        pages = pdf_count_pages(m_ctx, m_pdf_doc);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "Could not read the associated files:"
                   << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
    }

    // Only the page objects are looked at, so no page has to be loaded.
    for (int page = 0; page < pages; ++page)
    {
        fz_try(m_ctx)
        {
            pdf_obj *obj    = pdf_lookup_page_obj(m_ctx, m_pdf_doc, page);
            pdf_obj *annots = pdf_dict_get(m_ctx, obj, PDF_NAME(Annots));
            const int count = pdf_array_len(m_ctx, annots);
            for (int i = 0; i < count; ++i)
            {
                pdf_obj *annot = pdf_array_get(m_ctx, annots, i);
                if (pdf_name_eq(m_ctx,
                                pdf_dict_get(m_ctx, annot, PDF_NAME(Subtype)),
                                PDF_NAME(FileAttachment)))
                    addFile(m_ctx, found,
                            pdf_dict_get(m_ctx, annot, PDF_NAME(FS)), page);
            }
            addFiles(m_ctx, found, pdf_dict_get(m_ctx, obj, PDF_NAME(AF)),
                     page);
        }
        fz_catch(m_ctx)
        {
            qWarning() << "Could not read the attachments of page" << page + 1
                       << ":" << fz_caught_message(m_ctx);
            fz_ignore_error(m_ctx);
        }
    }

    // The same file is often listed in several of these places.
    std::set<std::pair<int, QString>> seen;
    for (const FoundFile &file : found)
    {
        const char *name = nullptr;
        int stream       = 0;
        int size         = -1;
        fz_var(name);
        fz_var(stream);
        fz_var(size);
        fz_try(m_ctx)
        {
            pdf_obj *contents = embeddedStream(m_ctx, file.spec);
            stream            = pdf_to_num(m_ctx, contents);

            pdf_filespec_params params;
            pdf_get_filespec_params(m_ctx, file.spec, &params);
            name = params.filename;

            pdf_obj *bytes = pdf_dict_getl(m_ctx, contents, PDF_NAME(Params),
                                           PDF_NAME(Size), nullptr);
            if (pdf_is_int(m_ctx, bytes))
                size = pdf_to_int(m_ctx, bytes);
        }
        fz_catch(m_ctx)
        {
            qWarning() << "Could not read an attachment:"
                       << fz_caught_message(m_ctx);
            fz_ignore_error(m_ctx);
            stream = 0;
        }

        if (stream > 0)
        {
            const QString safe = safeFileName(QString::fromUtf8(name));
            if (seen.emplace(stream, safe).second)
                files.push_back({safe, size, file.page, stream});
        }
        pdf_drop_obj(m_ctx, file.spec);
    }

    return files;
}

Model::EmbeddedFileResult
Model::saveEmbeddedFile(const EmbeddedFile &file, const QString &path) noexcept
{
    std::lock_guard<std::mutex> lock(m_doc_mutex);

    if (!m_pdf_doc)
        return EmbeddedFileResult::Failed;

    QSaveFile out(path); // a failure leaves an existing file as it was
    if (!out.open(QIODevice::WriteOnly))
    {
        qWarning() << "Could not write" << path << ":" << out.errorString();
        return EmbeddedFileResult::Failed;
    }

    QCryptographicHash md5(QCryptographicHash::Md5);
    std::vector<unsigned char> buffer(256 * 1024);
    unsigned char checksum[16];
    bool hasChecksum  = false;
    qint64 written    = 0;
    bool ok           = false;
    fz_stream *stream = nullptr;
    fz_var(hasChecksum);
    fz_var(written);
    fz_var(ok);
    fz_var(stream);

    // Written piece by piece, so a large file does not have to fit in memory.
    fz_try(m_ctx)
    {
        pdf_obj *ref = pdf_new_indirect(m_ctx, m_pdf_doc, file.stream, 0);
        fz_try(m_ctx)
        {
            size_t length     = 0;
            const char *value = pdf_to_string(
                m_ctx,
                pdf_dict_getl(m_ctx, ref, PDF_NAME(Params), PDF_NAME(CheckSum),
                              nullptr),
                &length);
            hasChecksum = length == sizeof(checksum);
            if (hasChecksum)
                std::memcpy(checksum, value, sizeof(checksum));
        }
        fz_always(m_ctx)
        {
            pdf_drop_obj(m_ctx, ref);
        }
        fz_catch(m_ctx)
        {
            fz_rethrow(m_ctx);
        }

        stream = pdf_open_stream_number(m_ctx, m_pdf_doc, file.stream);
        for (;;)
        {
            const size_t n
                = fz_read(m_ctx, stream, buffer.data(), buffer.size());
            if (n == 0)
                break;
            written += static_cast<qint64>(n);
            if (written > MAX_ATTACHMENT_BYTES)
                fz_throw(m_ctx, FZ_ERROR_LIMIT, "the file is too large");
            const auto *data = reinterpret_cast<const char *>(buffer.data());
            // Qt 6.2 has no addData(QByteArrayView).
            md5.addData(
                QByteArray::fromRawData(data, static_cast<qsizetype>(n)));
            if (out.write(data, static_cast<qint64>(n))
                != static_cast<qint64>(n))
                fz_throw(m_ctx, FZ_ERROR_SYSTEM, "the file cannot be written");
        }
        ok = true;
    }
    fz_always(m_ctx)
    {
        fz_drop_stream(m_ctx, stream);
    }
    fz_catch(m_ctx)
    {
        qWarning() << "Could not save the attachment" << file.name << ":"
                   << fz_caught_message(m_ctx);
        fz_ignore_error(m_ctx);
    }

    if (!ok)
    {
        out.cancelWriting();
        return EmbeddedFileResult::Failed;
    }
    if (!out.commit())
    {
        qWarning() << "Could not write" << path << ":" << out.errorString();
        return EmbeddedFileResult::Failed;
    }

    // MuPDF reads what it can of damaged data without an error.
    const bool intact
        = hasChecksum ? md5.result()
                            == QByteArrayView(
                                reinterpret_cast<const char *>(checksum),
                                sizeof(checksum))
                      : file.size <= 0 || file.size == written;
    return intact ? EmbeddedFileResult::Saved : EmbeddedFileResult::Damaged;
}
