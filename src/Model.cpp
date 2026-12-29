#include "Model.hpp"

#include "BrowseLinkItem.hpp"
#include "Commands/TextHighlightAnnotationCommand.hpp"
#include "Config.hpp"
#include "DjVuLib.hpp"
#include "utils.hpp"

#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMovie>
#include <QPainter>
#include <QSvgRenderer>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <limits>
#include <map>
#include <qbytearrayview.h>
#include <qregularexpression.h>
#include <qstyle.h>
#include <qtextformat.h>
#include <unordered_map>
#include <unordered_set>
#ifdef HAVE_FONTCONFIG

    #include <fontconfig/fontconfig.h>
#endif
#ifdef HAVE_FONTCONFIG
#else // !HAVE_FONTCONFIG

    #include <QDirIterator>
#endif
#ifdef HAVE_FONTCONFIG
#else // !HAVE_FONTCONFIG
    #include <QFile>
#endif
#ifdef HAVE_FONTCONFIG
#else // !HAVE_FONTCONFIG
    #include <QStandardPaths>
#endif
#ifdef HAVE_LIBARCHIVE

    #include <archive.h>
#endif
#ifdef HAVE_LIBARCHIVE
    #include <archive_entry.h>
#endif

Model::Model(const Config &config, QObject *parent) noexcept
    : QObject(parent), m_config(config)
{
    if (m_config.behavior.max_image_size_mb >= 0)
    {
        QImageReader::setAllocationLimit(m_config.behavior.max_image_size_mb);
    }

    initMuPDF();
    m_render_pool.setMaxThreadCount(qBound(2, QThread::idealThreadCount(), 4));
    m_aux_pool.setMaxThreadCount(1);
    m_undo_stack = new QUndoStack(this);
    setUrlLinkRegex(m_config.links.url_regex);

    setTextCacheCapacity(m_config.behavior.text_cache_size);
    setCacheCapacity(m_config.behavior.cache_pages);
    m_page_lru_cache.setCallback([this](PageCacheEntry &entry)
    {
        const int pageno = entry.pageno;
        if (entry.display_list)
        {
            fz_drop_display_list(m_ctx, entry.display_list);
            entry.display_list = nullptr;
        }

        m_text_cache.remove(pageno);
    });

    setStextPageCacheCapacity(m_config.behavior.stext_page_cache_size);
    m_stext_page_cache.setCallback([this](fz_stext_page *stext_page)
    {
        if (!stext_page)
            return;

        if (m_ctx)
            fz_drop_stext_page(m_ctx, stext_page);
    });

    connect(m_undo_stack, &QUndoStack::cleanChanged, this,
            [this](bool isClean) { emit undoStackCleanChanged(isClean); });
}

Model::~Model() noexcept
{
#ifndef NDEBUG
    PPRINT("Model destructor called");
#endif
    // Open and password tasks hold a raw `this` and post back to it; they must
    // all be done before any member goes away.
    for (QFuture<void> &f : m_open_futures)
        f.waitForFinished();
    m_outline_future.waitForFinished();
    cancelBackgroundWork();

    m_render_cancelled.store(true);
    waitForPendingRenders();

    // A document still waiting for its password
    clearPending();

    if (m_filetype == FileType::DJVU)
    {
        cleanup_djvu();
    }
    else if (m_is_image)
    {
        cleanup_image();
    }
    else
    {
        cleanup_mupdf();
    }

    if (m_ctx)
        fz_drop_context(m_ctx);
}

// PSD, JPEG 2000 and PAM images (read through MuPDF) by their first bytes.
Model::FileType
Model::sniffMuPdfImage(const QString &path) noexcept
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return FileType::NONE;
    const QByteArray head = file.read(12);
    auto at               = [&](int i)
    {
        return i < head.size() ? static_cast<unsigned char>(head[i]) : 0;
    };

    // Photoshop: "8BPS" and version 1 (2 is the big format, PSB)
    if (head.startsWith("8BPS") && at(4) == 0 && at(5) == 1)
        return FileType::PSD;
    // JPEG 2000: the JP2 signature box, or a bare codestream (FF4F FF51)
    static const unsigned char jp2[12]
        = {0x00, 0x00, 0x00, 0x0C, 'j', 'P', ' ', ' ', 0x0D, 0x0A, 0x87, 0x0A};
    if (head.size() >= 12 && memcmp(head.constData(), jp2, 12) == 0)
        return FileType::JP2;
    if (at(0) == 0xFF && at(1) == 0x4F && at(2) == 0xFF && at(3) == 0x51)
        return FileType::JP2;
    // Netpbm "P7": the arbitrary map (Qt only reads P1 to P6)
    if (head.startsWith("P7")
        && (at(2) == '\n' || at(2) == ' ' || at(2) == '\r' || at(2) == '\t'))
        return FileType::PAM;
    return FileType::NONE;
}

Model::FileType
Model::getFileType(const QString &path) noexcept
{
    // HTML/Markdown/plain text/CBZ have no reliable content "magic" (unlike
    // PDF/EPUB/DjVu), so MatchContent sniffing below can't identify them —
    // go by extension instead, mirroring the extension lists MuPDF's own
    // html/md/txt document handlers use internally. CBZ in particular is
    // just a plain ZIP of images with no internal marker distinguishing it
    // from a generic zip, so content-only sniffing always reports it as
    // "application/zip", never "application/vnd.comicbook+zip" — the mime
    // type below is glob-registered only, matching *.cbz by name.
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "html" || suffix == "htm" || suffix == "xhtml")
        return FileType::HTML;
    if (suffix == "md")
        return FileType::MD;
    if (suffix == "txt" || suffix == "text" || suffix == "log")
        return FileType::TXT;
    if (suffix == "docx")
        return FileType::DOCX;
    if (suffix == "xlsx")
        return FileType::XLSX;
    if (suffix == "pptx")
        return FileType::PPTX;
    // Not every shared-mime-info database knows image/jxl yet
    if (suffix == "jxl")
        return FileType::JXL;
    // Formats Qt has no plugin for, which MuPDF reads: told by their magic
    // number, not the extension or the mime database
    if (const FileType ft = sniffMuPdfImage(path); ft != FileType::NONE)
        return ft;
    // Comic archives: MuPDF reads zip (cbz), tar (cbt), and rar/7z (cbr, cb7)
    // via libarchive. Archives have no content marker that says "comic", so
    // go by extension.
    if (suffix == "cbz" || suffix == "cbr" || suffix == "cb7"
        || suffix == "cbt")
        return FileType::CBZ;

    const QMimeType mime
        = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
    const QString name = mime.name();

    // Documents
    if (name == "application/pdf")
        return FileType::PDF;
    if (name == "application/epub+zip")
        return FileType::EPUB;
    if (name == "application/vnd.ms-xpsdocument" || name == "application/oxps")
        return FileType::XPS;
    if (name == "application/x-mobipocket-ebook")
        return FileType::MOBI;
    if (name == "application/vnd.comicbook+zip" || name == "application/x-cbz")
        return FileType::CBZ;
    if (name == "application/x-tar")
        return FileType::CBZ; // cbt
    if (name == "application/x-fictionbook+xml"
        || name == "application/x-fictionbook")
        return FileType::FB2;
    // The name goes first: DjVuLib::get() loads djvulibre, which other files
    // have no use for.
    if ((name == "image/vnd.djvu" || name == "image/vnd.djvu+multipage"
         || name == "image/x-djvu")
        && DjVuLib::get().ok)
        return FileType::DJVU;

    // Images
    if (name == "image/jpeg")
        return FileType::JPG;
    if (name == "image/jxl")
        return FileType::JXL;
    if (name == "image/png" || name == "image/apng")
        return FileType::PNG; // APNG shares PNG mime on most systems
    if (name == "image/tiff")
        return FileType::TIFF;
    if (name == "image/svg+xml" || name == "image/svg")
        return FileType::SVG;

    if (name == "image/bmp" || name == "image/x-bmp")
        return FileType::BMP;
    if (name == "image/gif")
        return FileType::GIF;
    if (name == "image/webp")
        return FileType::WEBP;
    if (name == "image/x-tga" || name == "image/x-targa")
        return FileType::TGA;
    if (name == "image/vnd.microsoft.icon" || name == "image/x-ico")
        return FileType::ICO;
    if (name == "image/x-portable-pixmap")
        return FileType::PPM;
    if (name == "image/x-portable-graymap")
        return FileType::PGM;
    if (name == "image/x-portable-bitmap")
        return FileType::PBM;

    return FileType::NONE;
}

void
Model::waitForPendingRenders() noexcept
{
    m_render_cancelled.store(true, std::memory_order_release);
    // Waits for queued renders too, not only the running ones. They return as
    // soon as they see the flag.
    m_render_pool.waitForDone();
}

QString
Model::fileTypeToString() const noexcept
{
    return fileTypeName(m_filetype, m_filepath);
}

QString
Model::fileTypeName(FileType type, const QString &filepath) noexcept
{
    switch (type)
    {
        case FileType::PDF:
            // Adobe Illustrator files are PDF-compatible (valid PDF under
            // the hood, opened via the same PDF path) and have no distinct
            // content "magic" of their own to detect by — recognized here
            // by extension purely for a more accurate label.
            if (filepath.endsWith(".ai", Qt::CaseInsensitive))
                return "AI";
            return "PDF";
        case FileType::EPUB:
            return "EPUB";
        case FileType::XPS:
            return "XPS";
        case FileType::MOBI:
            return "MOBI";
        case FileType::CBZ:
            return "CBZ/CBT";
        case FileType::FB2:
            return "FB2";
        case FileType::HTML:
            return "HTML";
        case FileType::MD:
            return "Markdown";
        case FileType::TXT:
            return "Text";
        case FileType::DOCX:
            return "DOCX";
        case FileType::XLSX:
            return "XLSX";
        case FileType::PPTX:
            return "PPTX";
        case FileType::DJVU:
            return "DJVU";
        case FileType::JPG:
            return "JPEG";
        case FileType::JXL:
            return "JPEG XL";
        case FileType::PNG:
            return "PNG";
        case FileType::TIFF:
            return "TIFF";
        case FileType::SVG:
            return "SVG";
        case FileType::BMP:
            return "BMP";
        case FileType::GIF:
            return "GIF";
        case FileType::WEBP:
            return "WEBP";
        case FileType::TGA:
            return "TGA";
        case FileType::ICO:
            return "ICO";
        case FileType::PPM:
            return "PPM";
        case FileType::PGM:
            return "PGM";
        case FileType::PBM:
            return "PBM";
        case FileType::PAM:
            return "PAM";
        case FileType::PSD:
            return "PSD";
        case FileType::JP2:
            return "JPEG 2000";
        default:
            return "Unknown";
    }
}

Model::FileSize
Model::computeFileSize() noexcept
{
    QFileInfo fileInfo(m_filepath);
    return fileInfo.size();
}

QString
Model::fileSizeToString() const noexcept
{
    static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    int unitIndex              = 0;
    double displaySize         = static_cast<double>(m_filesize);

    while (displaySize >= 1024 && unitIndex < 4)
    {
        displaySize /= 1024;
        ++unitIndex;
    }

    return QString::number(displaySize, 'f', 2) + " " + units[unitIndex];
}
