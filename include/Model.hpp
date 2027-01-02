#pragma once

#include "Annotation.hpp"
#include "BrowseLinkItem.hpp"
#include "LRUCache.hpp"

#include <QColor>
#include <QFuture>
#include <QPixmap>
#include <QRectF>
#include <QRegularExpression>
#include <QString>
#include <QUndoStack>
#include <atomic>
#include <memory>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

extern "C"
{
#include <mupdf/fitz.h>
#include <mupdf/fitz/geometry.h>
#include <mupdf/fitz/image.h>
#include <mupdf/pdf.h>
}

// Cancels a render, including one that is already drawing: besides the flag
// the worker polls between phases, the MuPDF cookie is handed to the display
// list replay, which polls it while drawing and stops early.
struct RenderCancel
{
    std::atomic<bool> flag{false};
    fz_cookie cookie{};

    void cancel() noexcept
    {
        flag.store(true, std::memory_order_release);
        std::atomic_ref<int>(cookie.abort).store(1, std::memory_order_relaxed);
    }
    [[nodiscard]] bool cancelled() const noexcept
    {
        return flag.load(std::memory_order_acquire);
    }
};

namespace shared_images
{
struct Image;
}

class FrameSource;
class ImageAnimation;
class SvgSource;
class TextHighlightAnnotationCommand;
class TextAnnotationCommand;
class DocumentView;

struct Config;

class Model : public QObject
{
    Q_OBJECT
public:
    using Properties = std::vector<std::pair<QString, QString>>;
    using FileSize   = uint64_t;

    Model(const Config &config, QObject *parent = nullptr) noexcept;
    ~Model() noexcept override;

    enum class FileType
    {
        NONE = 0,
        PDF,
        DJVU,
        XPS,
        CBZ,
        EPUB,
        FB2,
        MOBI,
        HTML,
        MD,
        TXT,
        DOCX,
        XLSX,
        PPTX,
        // Images
        JPG,
        JXL,
        PNG,
        SVG,
        APNG,
        BMP,
        GIF,
        WEBP,
        TIFF,
        TGA,
        ICO,
        PPM,
        PGM,
        PBM,
        // Read by MuPDF, which Qt has no plugin for
        PAM,
        PSD,
        JP2,
    };

    struct LinkInfo
    {
        QString uri;
        fz_link_dest dest;
        BrowseLinkItem::LinkType type = BrowseLinkItem::LinkType::External;
        int target_page               = -1;
        BrowseLinkItem::PageLocation target_loc = {0, 0, 0};
        BrowseLinkItem::PageLocation source_loc = {0, 0, 0};
        int source_page                         = -1;
    };

    // A link on a page: where it is (page space, points) and where it goes.
    struct PageLink
    {
        QRectF rect;
        LinkInfo info;
    };

    // Links of a page, in the order the document lists them. Loads the page
    // if needed, so it can take a moment on a page that was never shown.
    // Empty for formats without links or an out-of-range page.
    [[nodiscard]] std::vector<PageLink> pageLinks(int pageno) noexcept;

    // Page size in points (before rotation and zoom). `known` is false when
    // the page was never loaded and the size is the document default;
    // `exact` loads the page first so the size is always real.
    [[nodiscard]] QSizeF pageSizePts(int pageno, bool exact = false,
                                     bool *known = nullptr) noexcept
    {
        if (exact)
            ensurePageCached(pageno);
        if (known)
            *known = page_dimension_known(pageno);
        const PageDimension d = page_dimension_pts(pageno);
        return {d.width_pts, d.height_pts};
    }

    struct SearchHit
    {
        int page;
        fz_quad quad; // the match, or the part of it on its first line
        int index;
        std::vector<fz_quad> more_lines; // the rest, one box for each line
        int last = 0; // index of the last character, as `index` is of the first
    };

    // What findText() looks for, and where
    struct TextQuery
    {
        QString text;
        bool regex         = false;
        bool caseSensitive = false;
        bool wholeWord     = false;
        std::vector<int> pages; // in this order
        int limit = 0;          // stop after this many matches; 0 for all
    };

    struct TextMatch
    {
        int page;
        std::vector<fz_rect> rects; // one for each line, in page points
        QString text;
        QString context; // the whole line or lines it is on
    };

    // One line of text that matches a grep
    struct GrepHit
    {
        int page;
        fz_quad quad; // the matched part of the line
        QString line;
    };

    struct HighlightText
    {
        int page;
        QString text;
        QString comment;
        fz_quad quad;
    };

    struct AnnotCommentInfo
    {
        int page;
        QString comment;
        fz_rect rect;
    };

    // One annotation of a page, in page coordinates (points, y down).
    struct AnnotationInfo
    {
        int objNum               = -1; // identifies it on its page
        enum pdf_annot_type type = PDF_ANNOT_UNKNOWN;
        fz_rect rect{};
        std::vector<fz_quad> quads; // highlights: one per line
        QColor color;               // with the opacity as its alpha
        QString contents;           // the comment
        QString text;               // highlights: the text under it
    };

    // What is known about an image file (see imageMetadata()).
    struct ImageMetadata
    {
        int width = 0, height = 0; // pixels
        QString format;            // "png", "jpeg", ...
        bool animated = false;
        int frames    = 1;           // frames of an animation, pages of a TIFF
        double dpi_x = 0, dpi_y = 0; // 0: not stored in the file
        Properties exif;             // tag name -> value
    };

    struct EncryptInfo
    {
        QString user_password;
        QString owner_password;
        int perm_flags = 0;
        int enc_level  = 128; // 40, 128, 256
    };

    struct RenderJob
    {
        int pageno;
        double zoom;
        int rotation;
        double dpi;
        double dpr;
        bool invert_color;
        bool flip_h               = false;
        bool flip_v               = false;
        fz_colorspace *colorspace = nullptr;
        QString filepath; // path to PDF
        // Part of the page (fractions of its width/height) that should be
        // sharp. Only used when the whole page would be too many pixels to
        // render in one go.
        QRectF clip_frac;
        bool has_clip = false;
        // The part to draw (pixels) of a page that is `fullW` x `fullH` pixels
        // as shown, or an empty rect to draw all of it.
        [[nodiscard]] QRect regionToRender(int fullW, int fullH) const noexcept;
        // Antialiasing bits for this render only; -1 uses the configured level.
        int aa_bits   = -1;
    };

    struct RenderLink
    {
        QRectF rect;
        QString uri;
        BrowseLinkItem::LinkType type = BrowseLinkItem::LinkType::External;
        bool boundary                 = false;
        int target_page               = -1;
        BrowseLinkItem::PageLocation target_loc = {0, 0, 0};
        BrowseLinkItem::PageLocation source_loc = {0, 0, 0};
    };

    struct RenderAnnotation
    {
        QRectF rect;
        std::vector<QRectF> rects; // per-line rects for highlight annotations
        enum pdf_annot_type type;
        QColor color;
        QString text;
        int index   = -1;
        // An image: `rect` is the image before it is turned by `angle`
        // (degrees, clockwise), around the centre of `rect`.
        qreal angle = 0;
    };

    struct PageRenderResult
    {
        QImage image;
        // When the page was too large to render whole, `image` only covers
        // `region` (device pixels) of a `full_size` page.
        QSize full_size;
        QRect region;
        bool partial     = false;
        // Set when the render was skipped (document closing/reloading or
        // the caller cancelled it); `image` is null in that case.
        bool cancelled   = false;
        // Timing of the render, for LEKTRA_RENDER_TRACE (ms).
        double queue_ms  = 0; // waiting for a worker thread
        double cache_ms  = 0; // loading the page into the page cache
        double render_ms = 0; // drawing it
        std::vector<RenderLink> links;
        std::vector<RenderAnnotation> annotations;
    };

    // Capability queries

    // This is useful for `dont_invert_images` config option.
    [[nodiscard]] bool supports_image_blocks() const noexcept
    {
        switch (m_filetype)
        {
            case FileType::PDF:
            case FileType::EPUB:
            case FileType::XPS:
            case FileType::FB2:
            case FileType::MOBI:
            case FileType::HTML:
            case FileType::MD:
            case FileType::DOCX:
            case FileType::XLSX:
            case FileType::PPTX:
                return true;
            default:
                return false;
        }
    }

    [[nodiscard]] bool supports_links() const noexcept
    {
        switch (m_filetype)
        {
            case FileType::PDF:
            case FileType::EPUB:
            case FileType::XPS:
            case FileType::FB2:
            case FileType::HTML:
            case FileType::MD:
            case FileType::DOCX:
            case FileType::XLSX:
            case FileType::PPTX:
                return true;
            default:
                return false;
        }
    }

    [[nodiscard]] bool supports_text_selection() const noexcept
    {
        switch (m_filetype)
        {
            case FileType::PDF:
            case FileType::EPUB:
            case FileType::XPS:
            case FileType::FB2:
            case FileType::MOBI:
            case FileType::HTML:
            case FileType::MD:
            case FileType::TXT:
            case FileType::DOCX:
            case FileType::XLSX:
            case FileType::PPTX:
            case FileType::DJVU:
                return true;
            default:
                return false;
        }
    }

    [[nodiscard]] bool supports_text_search() const noexcept
    {
        return supports_text_selection();
    }

    // Whether at least one page has text. Unknown until checkTextLayer() has
    // looked, and again after the document changes.
    enum class TextLayer
    {
        Unknown,
        No,
        Yes,
    };
    [[nodiscard]] TextLayer textLayer() const noexcept
    {
        return m_text_layer;
    }
    // Looks through the pages for text on a worker thread, then emits
    // textLayerChecked(). Does nothing if a check is running already. Closing
    // or reloading the document cancels it, without a signal. GUI thread only.
    void checkTextLayer() noexcept;
    // Goes up whenever the text of a page, or of all, may have changed
    [[nodiscard]] quint64 textGeneration() const noexcept;
    // Looks on a worker thread for the nearest page with text, from `first` on
    // in the direction `step` (1 or -1), then emits textPageFound(). Replaces
    // a search for another page. Closing or reloading the document cancels it,
    // without a signal. GUI thread only.
    void findTextPage(int first, int step) noexcept;

    [[nodiscard]] bool supports_outline() const noexcept
    {
        return m_filetype == FileType::PDF || m_filetype == FileType::EPUB
               || m_filetype == FileType::XPS || m_filetype == FileType::FB2
               || m_filetype == FileType::DJVU || m_filetype == FileType::MOBI
               || m_filetype == FileType::HTML || m_filetype == FileType::MD
               || m_filetype == FileType::DOCX || m_filetype == FileType::XLSX
               || m_filetype == FileType::PPTX;
    }

    // True for HTML-backed formats whose pagination MuPDF computes by
    // actually reflowing text into a page box of a given size
    // (fz_layout_document). XPS is chaptered the same way EPUB is but is
    // a fixed-layout format — its pages are not reflowable — so it is
    // deliberately excluded here. HTML/Markdown/plain text are all opened
    // via the same shared HTML-document backend as EPUB (MuPDF converts
    // Markdown/text to HTML internally before laying it out), so they
    // reflow the same way.
    [[nodiscard]] bool supports_reflow() const noexcept
    {
        return m_filetype == FileType::EPUB || m_filetype == FileType::FB2
               || m_filetype == FileType::MOBI || m_filetype == FileType::HTML
               || m_filetype == FileType::MD || m_filetype == FileType::TXT
               || m_filetype == FileType::DOCX || m_filetype == FileType::XLSX
               || m_filetype == FileType::PPTX;
    }

    [[nodiscard]] bool supports_annotations() const noexcept
    {
        return m_filetype == FileType::PDF;
    }

    // Whether pages can be written with MuPDF's document writers (not for
    // DjVu or image documents).
    [[nodiscard]] bool supportsWriterExport() const noexcept
    {
        return m_doc != nullptr && !m_is_image && m_filetype != FileType::DJVU;
    }
    // Writes pages (0-based) as pdf, text (txt), html, xhtml, cbz, docx, odt
    // or svg (only one page) to `device`. On failure returns false with the
    // reason in `error`, which is empty if it was stopped with `cancel`. May
    // run on any thread; `pageDone` is called after each page.
    bool exportWithWriter(const std::vector<int> &pages, QIODevice &device,
                          const QString &format, QString *error = nullptr,
                          const std::shared_ptr<RenderCancel> &cancel = nullptr,
                          const std::function<void()> &pageDone = {}) noexcept;
    // Runs `task` on another thread. The model cancels it (with `cancel`) and
    // waits for it when the document is closed or loaded again.
    QFuture<void>
    startExport(std::function<void()> task,
                const std::shared_ptr<RenderCancel> &cancel) noexcept;

    [[nodiscard]] bool supports_save() const noexcept
    {
        return supports_annotations();
    }

    [[nodiscard]] bool supports_encryption() const noexcept
    {
        return supports_annotations();
    }

    [[nodiscard]] bool supports_decryption() const noexcept
    {
        return supports_annotations();
    }

    [[nodiscard]] fz_context *cloneContext() const noexcept
    {
        return fz_clone_context(m_ctx);
    }

    void setRotation(float angle) noexcept
    {
        m_rotation = angle;
    }

    [[nodiscard]] bool isFlippedH() const noexcept
    {
        return m_flip_h;
    }
    [[nodiscard]] bool isFlippedV() const noexcept
    {
        return m_flip_v;
    }

    void setFlipH(bool v) noexcept
    {
        m_flip_h = v;
    }
    void setFlipV(bool v) noexcept
    {
        m_flip_v = v;
    }
    void toggleFlipH() noexcept
    {
        m_flip_h = !m_flip_h;
    }
    void toggleFlipV() noexcept
    {
        m_flip_v = !m_flip_v;
    }

    [[nodiscard]] bool isAnimated() const noexcept
    {
        return m_is_animated;
    }

    [[nodiscard]] bool isImage() const noexcept
    {
        return m_is_image;
    }

    // Whether the file asked for a password when it was read. Asking MuPDF
    // again would try an empty password and lose the key of the document.
    [[nodiscard]] bool needsPassword() const noexcept
    {
        return m_needs_password;
    }

    [[nodiscard]] float rotation() const noexcept
    {
        return m_rotation;
    }

    [[nodiscard]] float zoom() const noexcept
    {
        return m_zoom;
    }

    [[nodiscard]] int searchMatchesCount() const noexcept
    {
        return m_search_match_count;
    }

    [[nodiscard]] const QString &filePath() const noexcept
    {
        return m_filepath;
    }
    // Makes `path` the file of this document (call reloadAsync() after, to
    // read it)
    void setFilePath(const QString &path) noexcept
    {
        m_filepath = path;
        m_saved_since_load = true; // m_doc was read from another file
    }
    // Redactions were applied and not saved yet
    [[nodiscard]] bool isRedacted() const noexcept
    {
        return m_redacted;
    }

    // Text of one page with its line breaks (for scanning it, e.g. for a DOI)
    [[nodiscard]] QString pageText(int pageno) noexcept
    {
        return QString::fromStdString(getTextInPage(pageno, true));
    }

    [[nodiscard]] int numPages() const noexcept
    {
        return m_page_count;
    }

    [[nodiscard]] QUndoStack *undoStack() const noexcept
    {
        return m_undo_stack;
    }

    void setInvertColor(bool invert) noexcept
    {
        m_invert_color = invert;
    }

    [[nodiscard]] bool invertColor() const noexcept
    {
        return m_invert_color;
    }

    [[nodiscard]] float DPI() const noexcept
    {
        return m_dpi;
    }

    void setDPR(float dpr) noexcept
    {
        m_dpr     = dpr;
        m_inv_dpr = 1.0f / dpr;
    }

    [[nodiscard]] float DPR() const noexcept
    {
        return m_dpr;
    }

    void setDPI(float dpi) noexcept
    {
        m_dpi = dpi;
    }

    [[nodiscard]] float invDPR() const noexcept
    {
        return m_inv_dpr;
    }

    [[nodiscard]] bool success() const noexcept
    {
        return m_success;
    }

    [[nodiscard]] QColor highlightAnnotColor() const noexcept
    {
        return QColor(qRound(m_highlight_color[0] * 255),
                      qRound(m_highlight_color[1] * 255),
                      qRound(m_highlight_color[2] * 255),
                      qRound(m_highlight_color[3] * 255));
    }

    // This is the "Logical" scale for the UI
    [[nodiscard]] float logicalScale() const noexcept
    {
        return m_zoom * (m_dpi / 72.0f);
    }

    // This is the "Physical" scale for the actual pixels
    [[nodiscard]] float physicalScale() const noexcept
    {
        return logicalScale() * m_dpr;
    }

    void setLinkBoundary(bool state) noexcept
    {
        m_link_show_boundary = state;
    }

    void setDetectUrlLinks(bool state) noexcept
    {
        m_detect_url_links = state;
    }

    [[nodiscard]] size_t pageCacheSize() const noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        return m_page_lru_cache.size();
    }

    // The caches keep at least one page: a page that is not cached cannot be
    // drawn. Lowering a capacity frees the pages that no longer fit.
    void setCacheCapacity(const int n) noexcept
    {
        m_djvu_page_capacity.store(qMax(1, n));
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        m_page_lru_cache.setCapacity(static_cast<size_t>(qMax(1, n)));
    }

    void setTextCacheCapacity(const int n) noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        m_text_cache.setCapacity(static_cast<size_t>(qMax(1, n)));
    }

    void setStextPageCacheCapacity(const int n) noexcept
    {
        std::lock_guard<std::recursive_mutex> lock(m_page_cache_mutex);
        m_stext_page_cache.setCapacity(static_cast<size_t>(qMax(1, n)));
    }

    void setBackgroundColor(const uint32_t bg) noexcept
    {
        m_bg_color = bg;
    }

    void setForegroundColor(const uint32_t fg) noexcept
    {
        m_fg_color = fg;
    }

    [[nodiscard]] uint32_t backgroundColor() const noexcept
    {
        return m_bg_color;
    }

    [[nodiscard]] uint32_t foregroundColor() const noexcept
    {
        return m_fg_color;
    }

    [[nodiscard]] const float *annotRectColor() const noexcept
    {
        return m_annot_rect_color;
    }

    [[nodiscard]] FileType fileType() const noexcept
    {
        return m_filetype;
    }

    void rotateClock() noexcept;
    void rotateAnticlock() noexcept;
    void setZoom(float zoom) noexcept;
    void setUrlLinkRegex(const QString &pattern) noexcept;
    // Links for the URLs found in the text of a page, placed for a page that
    // is shown like this. Empty while they are not known. GUI thread only.
    [[nodiscard]] std::vector<RenderLink>
    urlLinks(int pageno, double zoom, float rotation, bool flip_h,
             bool flip_v) const noexcept;
    void clearPending() noexcept;
    void clearPageCache() noexcept;
    // Frees everything that can be made again from the open document: cached
    // pages, their text and decoded images. False, with nothing freed, if the
    // document is in use. GUI thread only.
    [[nodiscard]] bool releaseCaches() noexcept;
    // Frees most of what MuPDF keeps decoded, the largest items first, but
    // nothing that is in use. Also safe while the document is being read. GUI
    // thread only.
    void shrinkStore() noexcept;
    // Reads the page into the page cache unless it is there. The result does
    // not depend on the zoom or on who asked, so it is not stopped when
    // `cancel`, the token of the caller, is cancelled: most of the time the
    // page is asked for again. See keepPageLoads().
    void ensurePageCached(int pageno,
                          const RenderCancel *cancel = nullptr) noexcept;
    // Stops the running page load if it is for none of `pages` and the caller
    // that started it has cancelled.
    void keepPageLoads(const std::vector<int> &pages) noexcept;
    RenderJob createRenderJob(int pageno) const noexcept;
    // `cancel` (optional) is polled by the worker; once set, the render is
    // abandoned and `callback` receives a result with `cancelled ==
    // true`.
    void
    requestPageRender(const RenderJob &job,
                      const std::function<void(PageRenderResult)> &callback,
                      std::shared_ptr<RenderCancel> cancel = nullptr) noexcept;
    QImage requestImageRender(bool highQuality = false) noexcept;

    // What it takes to draw the open SVG as it is shown now. It does not refer
    // to the model, so it can be drawn on any thread.
    struct SvgRenderJob
    {
        std::shared_ptr<SvgSource> source;
        QSize size;             // in pixels, before the rotation
        bool capped    = false; // smaller than the zoom asks for
        float rotation = 0.0f;
        float dpr      = 1.0f;
        bool flip_h    = false;
        bool flip_v    = false;
        bool invert    = false;
    };
    [[nodiscard]] SvgRenderJob createSvgRenderJob() const noexcept;
    [[nodiscard]] static QImage renderSvg(const SvgRenderJob &job) noexcept;
    // The SVG drawn at its own size but otherwise as it is shown, to stretch
    // until the sharp one is ready.
    [[nodiscard]] QImage svgPreview() const noexcept;
    // Null unless the open document is an SVG.
    [[nodiscard]] const std::shared_ptr<SvgSource> &svgSource() const noexcept
    {
        return m_svg;
    }
    // Rasterizes a page (plus its links/annotations) off the GUI
    // thread. `cancel` (optional) is polled between the render
    // phases; once set the remaining phases are skipped and the
    // result comes back with `cancelled == true` and a null
    // image. The display list replay polls the token's MuPDF cookie, so a
    // render already drawing stops early too.
    PageRenderResult
    renderPageWithExtrasAsync(const RenderJob &job,
                              const std::shared_ptr<RenderCancel> &cancel
                              = nullptr) noexcept;
    [[nodiscard]] QImage renderRegionAtDPI(int pageno, QRectF logicalRect,
                                           float targetDPI) noexcept;
    // Renders a rectangle of a page, given in page-space points (an empty one
    // is the whole page), at the given DPI (with the document's current
    // rotation, flips and colours). Loads the page if needed and uses its own
    // MuPDF context, so it may run off the GUI thread. Null for image
    // documents, and when it is stopped with `cancel` (optional), which also
    // ends a render that is already drawing.
    [[nodiscard]] QImage
    renderPtsRegion(int pageno, QRectF ptsRect, float targetDPI,
                    const std::shared_ptr<RenderCancel> &cancel
                    = nullptr) noexcept;
    // renderPtsRegion on the render pool, after any page renders that are
    // waiting there. The model waits for it when it closes.
    [[nodiscard]] QFuture<QImage>
    renderPtsRegionAsync(int pageno, QRectF ptsRect, float targetDPI,
                         std::shared_ptr<RenderCancel> cancel) noexcept;
    // What a link destination at `pt` (page-space points; x may be NaN) most
    // likely points at. All rects are in page-space points and null if there
    // is no text there. Uses its own MuPDF context, so it may run off the GUI
    // thread.
    struct LinkTarget
    {
        QRectF line;   // the first line at or just below the destination
        QRectF block;  // the entry or paragraph starting at that line
        QRectF column; // the text around it in the same column
    };
    [[nodiscard]] LinkTarget linkTarget(int pageno, QPointF pt) noexcept;
    // Renders the whole page for a printer at `dpi`: the page as the document
    // defines it, on white, whatever the view shows. Unlike renderPtsRegion it
    // leaves out the view's colours (tint, invert, high contrast), rotation and
    // flips, and it can be asked to stop (`cancel`) between and during pages.
    // The image covers the page (getPageDimensions() points) so it can be
    // drawn into a rectangle of that size; its dots per meter give its real
    // resolution. Image files are returned at most at `dpi` (never enlarged;
    // the current frame of an animated one) and the transparency is flattened
    // on white. DjVu pages are also returned at most at `dpi`, or at the
    // resolution of the scan if that is lower. Null when the image would be too
    // big (about 512 MB). Loads the page if needed and uses its own MuPDF
    // context, so it may run off the GUI thread.
    // `paperPts` is the printable area the page will be fitted to, turned to
    // match it. If given, SVG and DjVu pages are drawn so that they have `dpi`
    // there instead of at their own size.
    [[nodiscard]] QImage
    renderPageForPrint(int pageno, float dpi, bool grayscale = false,
                       const std::shared_ptr<RenderCancel> &cancel = nullptr,
                       const QSizeF &paperPts = {}) noexcept;
    // renderPageForPrint on the render pool. The model waits for it when it
    // closes, so the caller need not keep the document alive; a cancelled or
    // refused render gives a null image.
    [[nodiscard]] QFuture<QImage>
    renderPageForPrintAsync(int pageno, float dpi, bool grayscale,
                            std::shared_ptr<RenderCancel> cancel,
                            const QSizeF &paperPts = {}) noexcept;
    // False if the document forbids printing (a PDF's permissions).
    [[nodiscard]] bool canPrint() const noexcept;
    // Whether renderPageForPrint() may make an image this large.
    [[nodiscard]] static bool printSizeAllowed(qint64 width, qint64 height,
                                               int components) noexcept;
    // How much larger a page gets when it is fitted to the paper, which is
    // turned to match it; 1 if either size is empty.
    [[nodiscard]] static double printScale(const QSizeF &pagePts,
                                           const QSizeF &paperPts) noexcept;

    // Without `signatures` the digital signatures of a PDF are left out.
    Properties properties(bool signatures = true) noexcept;
    // False if the document is not an image.
    bool imageMetadata(ImageMetadata &out) noexcept;
    fz_outline *getOutline() noexcept;
    fz_outline *getGeneratedOutline() noexcept
    {
        return m_generated_outline;
    }
    // Makes an outline from the lines in a larger font, on a worker thread, and
    // calls `done` on the GUI thread with it (null if there are none). `done` is
    // not called if the document was closed, reloaded or laid out again
    // meanwhile. Returns false if one is being generated already. GUI thread
    // only.
    bool generateOutlineAsync(float min_ratio, int max_levels,
                              std::function<void(fz_outline *)> done) noexcept;

    // The outline as a flat list (one entry per node, in document order, with
    // the document-wide page of each). Built once and kept, so opening the
    // outline picker does not have to walk and resolve the outline again.
    // Uses the embedded outline, or the generated one if there is none.
    struct OutlineEntry
    {
        QString title;
        int depth;
        int page; // 0-based
        QPointF location;
        bool isHeading; // has children
    };
    const std::vector<OutlineEntry> &outlineEntries() noexcept;

    // A file that is attached to a PDF.
    struct EmbeddedFile
    {
        QString name; // without a path, and safe to use as a file name
        qint64 size;  // as the PDF states it, -1 if it does not
        int page;     // 0-based, -1 if it belongs to the whole document
        int stream;   // number of the object with the contents

        bool operator==(const EmbeddedFile &) const = default;
    };
    enum class EmbeddedFileResult
    {
        Saved,
        Damaged, // saved, but it is not what the PDF says it should be
        Failed,
    };
    // Both take m_doc_mutex. The file to save must be one of embeddedFiles()
    // of the document as it is now: after a reload its number can belong to
    // another object.
    std::vector<EmbeddedFile> embeddedFiles() noexcept;
    EmbeddedFileResult saveEmbeddedFile(const EmbeddedFile &file,
                                        const QString &path) noexcept;
    static QString safeFileName(const QString &name) noexcept;

    // Loads the embedded outline and builds the entries on a worker thread, so
    // opening the outline picker later is instant and the GUI is never held up.
    // Does nothing if they are already built or being built.
    void prefetchOutlineAsync() noexcept;
    // The entries of any outline of this document (not kept).
    std::vector<OutlineEntry> buildOutlineEntries(fz_outline *outline) noexcept;
    bool exportOutlineToFile(const QString &path, fz_outline *outline) noexcept;
    fz_outline *loadOutlineFromFile(const QString &path) noexcept;

    // Resolve an fz_outline node's actual target: document-wide (0-based)
    // page index, with the in-page x/y position written to *x/*y when
    // given. Every fz_outline consumer must go through this rather than reading
    // node->page.page: for chaptered formats (EPUB) that is only the page
    // within the chapter. For most formats (PDF, XPS, FB2, MOBI) MuPDF already
    // resolves node->page/x/y while loading the outline. EPUB's loader
    // does NOT: it leaves node->page as the sentinel {-1, -1} and x/y
    // unset, expecting the caller to resolve the destination from
    // node->uri via fz_resolve_link() (this is how MuPDF's own reference
    // viewers, e.g. platform/gl, do it). Without a fz_document (DjVu, which has
    // no chapters) node->page.page is already the global index. -1 if it cannot
    // be resolved. Takes m_doc_mutex, so do not call it with that held.
    [[nodiscard]] int resolveOutlineNode(fz_outline *node, float *x = nullptr,
                                         float *y = nullptr) const noexcept;

    // Re-paginate a reflowable document (EPUB/FB2/MOBI) to fit a page box
    // of the given size in points, e.g. following a viewport resize. No-op
    // for formats where supports_reflow() is false, or when (w, h, em)
    // match the last-applied layout (fz_layout_document + the page-count
    // recompute it forces is real work, proportional to chapter count —
    // don't repeat it for a no-change resize tick). Runs the MuPDF work
    // off the calling thread; emits documentRelayouted() once the new
    // page count / dimensions are live. See TODO.md for the known
    // limitation this introduces for PageLocation-based bookmarks/history.
    QFuture<void> relayoutForViewport(float widthPts, float heightPts,
                                      float emPts) noexcept;

    // Font family and line spacing (multiple of the font size) used for
    // reflowable documents; empty / 0 keep the document's own. Takes effect
    // at the next layout, so follow it with relayoutForViewport().
    void setReflowStyle(const QString &fontFamily, float lineSpacing) noexcept;

    // Starts indexing the system fonts in the background (platforms without
    // fontconfig), so a configured font_family is ready by the time a
    // document needs it. Safe to call repeatedly.
    static void prewarmFontIndex() noexcept;

    // Current reflow page-box size in points — the last size passed to
    // relayoutForViewport(), or MuPDF's own default (FZ_DEFAULT_LAYOUT_W/H,
    // 420x595) when the document hasn't been laid out yet. Font-size
    // commands should reuse these rather than deriving a size from the
    // viewport, so changing text size does not also change the page size.
    [[nodiscard]] float layoutWidthPts() const noexcept
    {
        return m_layout_w > 0.0f ? m_layout_w : float(FZ_DEFAULT_LAYOUT_W);
    }
    [[nodiscard]] float layoutHeightPts() const noexcept
    {
        return m_layout_h > 0.0f ? m_layout_h : float(FZ_DEFAULT_LAYOUT_H);
    }

    void cancelOpen() noexcept;
    // What has to be known of a file before it is opened
    struct FileProbe
    {
        QString path; // canonical, or as given if there is no such file
        FileType type   = FileType::NONE;
        FileSize size   = 0;
    };
    // Reads the file, which can take long on a network folder. Any thread.
    [[nodiscard]] static FileProbe probeFile(const QString &path) noexcept;
    // Makes `path` the file of this document, of a type not known yet. Call
    // openAsync() with what probeFile() finds out.
    void prepareOpen(const QString &path) noexcept;
    // With `first_page_early`, a document with chapters (EPUB) can be shown as
    // soon as its first chapter is laid out: countingPages() is true then, and
    // numPages() only has that chapter until pagesCounted().
    QFuture<void> openAsync(const FileProbe &file,
                            bool first_page_early = false) noexcept;
    bool countingPages() const noexcept
    {
        return m_counting_pages;
    }
    // Counts the rest. It holds up rendering, so call it after the first page
    // is on screen. Does nothing unless countingPages().
    void countPagesAsync() noexcept;

    QFuture<void> openAsync_mupdf(const QString &canonicalPath,
                                  bool first_page_early) noexcept;
    QFuture<void> openAsync_djvu(const QString &canonicalPath) noexcept;
    QFuture<void> openAsync_image(const QString &canonicalPath) noexcept;
    void cleanup_image() noexcept;
    void _continueOpen(fz_context *ctx, fz_document *doc, bool needsPassword,
                       quint64 open_id,
                       bool first_page_early = false) noexcept;

    QFuture<void> submitPassword(const QString &password) noexcept;
    void close() noexcept;
    void cleanup_mupdf() noexcept;
    void cleanup_djvu() noexcept;
    // The longest password (as UTF-8) that MuPDF can encrypt with.
    static constexpr int MAX_PASSWORD_BYTES = 127;
    // Both write the file, with any unsaved changes. The document should be
    // reloaded after that.
    bool decrypt() noexcept;
    bool encrypt(const EncryptInfo &info) noexcept;
    void setPopupColor(const QColor &color) noexcept;
    void setHighlightColor(const QColor &color) noexcept;
    // Colour of the underlines made from now on (default: the config's).
    void setUnderlineColor(const QColor &color) noexcept
    {
        m_underline_color = color;
    }
    // Colour of the squiggly underlines and strikeouts made from now on
    // (default: red).
    void setSquigglyColor(const QColor &color) noexcept
    {
        m_squiggly_color = color;
    }
    void setStrikeOutColor(const QColor &color) noexcept
    {
        m_strikeout_color = color;
    }
    void setSelectionColor(const QColor &color) noexcept;
    void setAnnotRectColor(const QColor &color) noexcept;
    bool SaveChanges() noexcept;
    bool SaveAs(const QString &newFilePath) noexcept;
    // Redaction marks (see addRedactAnnotation) left in the document
    [[nodiscard]] int redactionCount() noexcept;
    // Permanently removes what is under every redaction mark. Not undoable;
    // returns the number of marks applied, or -1 if it failed.
    int applyRedactions() noexcept;
    // True once after SaveChanges rewrote the file on disk, which the open
    // document no longer matches: reload it
    [[nodiscard]] bool takeReloadAfterSave() noexcept
    {
        return std::exchange(m_reload_after_save, false);
    }
    QPointF toPixelSpace(int pageno, fz_point pt) const noexcept;
    fz_point toPDFSpace(int pageno, QPointF pt) const noexcept;

    // The selection functions take a part of a page: without a start, from the
    // beginning of its text, and without an end, to the end of it.
    std::vector<QPolygonF>
    computeTextSelectionQuad(int pageno, std::optional<QPointF> start,
                             std::optional<QPointF> end) noexcept;
    std::vector<QPolygonF> selectWordAt(int pageno, fz_point pt) noexcept;
    // Whether there is text at a point of the page (in logical pixels, as for
    // imageAt()). Unlike selectWordAt(), does not go to the nearest word.
    [[nodiscard]] bool hasTextAt(int pageno, QPointF logicalPt) noexcept;
    std::vector<QPolygonF> selectLineAt(int pageno, fz_point pt) noexcept;
    std::vector<QPolygonF> selectParagraphAt(int pageno, fz_point pt) noexcept;

    QString get_selected_text(int pageno, std::optional<QPointF> start,
                              std::optional<QPointF> end,
                              bool formatted) noexcept;
    // What text selection markup annotations are made of.
    enum class TextMarkup
    {
        Highlight,
        Underline,
        Squiggly,
        StrikeOut
    };
    void highlight_text_selection(int pageno, std::optional<QPointF> start,
                                  std::optional<QPointF> end,
                                  const QString &comment = {},
                                  TextMarkup kind
                                  = TextMarkup::Highlight) noexcept;
    void invalidatePageCaches() noexcept;
    void invalidatePageCache(int pageno) noexcept;
    // The results carry `id`. Those of a search that was replaced may still
    // arrive after the next one was started.
    void search(const QString &term, qint64 id, bool caseSensitive = false,
                int pageFrom = -1, bool useRegex = false,
                int pageTo = -1) noexcept;
    void searchCancel() noexcept;
    // Lines of the document that match `pattern` (a regular expression), page
    // by page. Safe to call from a worker thread; `cancelled` is asked before
    // each page, and what was found so far is returned.
    [[nodiscard]] std::vector<GrepHit>
    grep(const QString &pattern, bool caseSensitive,
         const std::function<bool()> &cancelled = {}) noexcept;
    // On a worker thread. Closing the document cancels it and waits for it: the
    // future then has no result.
    [[nodiscard]] QFuture<std::vector<GrepHit>>
    grepAsync(const QString &pattern, bool caseSensitive) noexcept;
    // Matches of a text, without the search bar: nothing is highlighted, and a
    // search that is going on is left alone. As for grep(), on any thread.
    [[nodiscard]] std::vector<TextMatch>
    findText(const TextQuery &query,
             const std::function<bool()> &cancelled = {}) noexcept;
    // As for grepAsync()
    [[nodiscard]] QFuture<std::vector<TextMatch>>
    findTextAsync(const TextQuery &query) noexcept;
    void searchInPage(const int pageno, const QString &term, qint64 id,
                      bool caseSensitive = false) noexcept;

    // `cancelled` is asked before each page; what was found so far is returned.
    std::vector<HighlightText> collectHighlightTexts(
        bool groupByLine                       = true,
        const std::function<bool()> &cancelled = {}) noexcept;
    // On a worker thread. Closing the document cancels it and waits for it: the
    // future then has no result.
    QFuture<std::vector<HighlightText>> collectHighlightTextsAsync() noexcept;
    bool exportTextHighlights(const QString &path) noexcept;

    // The same two for the comments
    std::vector<AnnotCommentInfo> collect_annot_comments(
        const std::function<bool()> &cancelled = {}) noexcept;
    QFuture<std::vector<AnnotCommentInfo>> collectAnnotCommentsAsync() noexcept;
    // `noColor`: take the colour away; only the opacity of `color` is used.
    void annotChangeColor(int pageno, int index, const QColor &color,
                          bool noColor = false) noexcept;
    void removeAnnotComment(const int pageno, const int objNum) noexcept;
    void addAnnotComment(const int pageno, const int objNum,
                         const QString &comment) noexcept;
    QString getAnnotComment(const int pageno, const int objNum) noexcept;
    // The colour of an annotation as RGB, whether it is stored as gray, RGB or
    // CMYK; black, and false, if it has none. Throws MuPDF errors: call it
    // inside fz_try.
    static bool annotColorRgb(fz_context *ctx, pdf_annot *annot, float rgb[3]);
    QColor getAnnotColor(const int pageno, const int index) noexcept;
    QString getHighlightText(const int pageno, const int objNum) noexcept;
    // The annotations of a page (PDF only, empty for other formats).
    std::vector<AnnotationInfo> annotationInfos(int pageno) noexcept;
    QString fileTypeToString() const noexcept;
    [[nodiscard]] static QString fileTypeName(FileType type,
                                              const QString &filepath) noexcept;
    // Pure path->FileType lookup (extension/mime), usable without an open
    // Model instance — e.g. by link-following to decide whether a file://
    // URI points at something Lektra can open locally.
    [[nodiscard]] static FileType
    getFileTypeForPath(const QString &path) noexcept
    {
        return getFileType(path);
    }

signals:
    void undoStackCleanChanged(bool clean);
    // The URLs in the text of a page were found after the page was rendered
    // (see urlLinks()). Later renders bring them along in their links.
    void urlLinksReady(int pageno);
    void passwordRequired();
    void wrongPassword();
    // The end of reloadAsync(); `reloaded` is false if nothing was replaced
    void reloadFinished(bool reloaded);
    void reloadPasswordRequired();
    void openFileFailed();
    void openFileFinished();
    void documentRelayouted();
    // Pages measured in the background turned out not to have the size that
    // page_dimension_pts() gave for them until now.
    void pageSizesChanged();
    // numPages() is complete now, see countPagesAsync()
    void pagesCounted();
    void reloadRequested(int pageno);
    // `id` is the one given to search() or searchInPage()
    void
    searchResultsReady(const QMap<int, std::vector<Model::SearchHit>> &results,
                       qint64 id);
    void searchPartialResultsReady(
        const QMap<int, std::vector<Model::SearchHit>> &results, qint64 id);
    void textLayerChecked(bool found);
    // `page` is -1 without one; it is right as long as textGeneration() is the
    // same as `generation`.
    void textPageFound(int first, int step, int page, quint64 generation);

private:
    struct CachedLink
    {
        fz_rect rect; // page space
        QString uri;
        BrowseLinkItem::LinkType type;

        // optional extras
        int target_page = -1;
        fz_point target_loc;
        fz_point source_loc;
        float zoom = 0.0f;
    };

    struct CachedAnnotation
    {
        fz_rect rect; // for non-highlight annotations
        std::vector<fz_rect>
            quad_rects; // per-line rects for highlight annotations
        enum pdf_annot_type type;
        QColor color;
        QString text;
        int index;
        float opacity;
        // An image: where it is, see AnnotGeometry
        bool framed = false;
        fz_point center{}, ux{}, uy{};
    };

    struct PageDimension
    {
        float width_pts = 0.0f, height_pts = 0.0f;
    };

    // Cache for page dimensions (W, H)
    struct PageDimensionCache
    {
        std::vector<PageDimension> dimensions;
        std::vector<bool> known;

        void reset(int page_count) noexcept
        {
            dimensions.assign(page_count, PageDimension{});
            known.assign(page_count, false);
        }

        [[nodiscard]] bool isKnown(int pageno) const noexcept
        {
            return pageno >= 0 && pageno < static_cast<int>(known.size())
                   && known[pageno] != false;
        }

        void set(int p, float w, float h)
        {
            if (p < 0 || p >= static_cast<int>(dimensions.size()))
                return;

            dimensions[p] = PageDimension{w, h};
            known[p]      = true;
        }

        [[nodiscard]] PageDimension
        getOrDefault(int p, const PageDimension &def) const noexcept
        {
            if (p < 0 || p >= static_cast<int>(dimensions.size()))
                return def;

            return dimensions[p]; // a guess while it is not known
        }

        [[nodiscard]] PageDimension
        get(int p, const PageDimension &fallback) const noexcept
        {
            if (p < 0 || p >= static_cast<int>(dimensions.size()))
                return fallback;

            return dimensions[p];
        }
    };

    [[nodiscard]] PageDimension page_dimension_pts(int pageno) const noexcept
    {
        std::lock_guard<std::mutex> lock(m_page_dim_mutex);
        return m_page_dim_cache.getOrDefault(pageno, m_default_page_dim);
    }

    [[nodiscard]] bool page_dimension_known(int pageno) const noexcept
    {
        std::lock_guard<std::mutex> lock(m_page_dim_mutex);
        return m_page_dim_cache.isKnown(pageno);
    }

    // Tight bounding box of drawn content on a page (points, unrotated page
    // coordinates). "Smart" fit modes use this to fit the content region to
    // the viewport instead of the raw page rectangle, so blank margins get
    // pushed off-screen instead of consuming zoom. Non-PDF documents fall
    // back to the full page rect. Results are cached per page; invalidated
    // on document swap.
    struct ContentBBox
    {
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        [[nodiscard]] bool isEmpty() const noexcept
        {
            return x1 <= x0 || y1 <= y0;
        }
        [[nodiscard]] float width() const noexcept
        {
            return x1 - x0;
        }
        [[nodiscard]] float height() const noexcept
        {
            return y1 - y0;
        }
    };
    [[nodiscard]] ContentBBox contentBBox(int pageno) noexcept;
    // contentBBox() on a worker thread. The future has no result if it was
    // stopped, with `cancel` or because the document is being closed.
    [[nodiscard]] QFuture<ContentBBox>
    contentBBoxAsync(int pageno, std::shared_ptr<RenderCancel> cancel) noexcept;
    // Changes whenever boxes computed before are no longer valid (the document
    // was closed, reloaded or laid out again).
    [[nodiscard]] int contentBBoxGeneration() const noexcept
    {
        std::lock_guard<std::mutex> lock(m_content_bbox_mutex);
        return m_content_bbox_generation;
    }

    // Topmost embedded raster image under a given point, if any — used to
    // let the user drag an image out of the document (e.g. onto a file
    // manager or another app) instead of just copying a rendered region.
    // logicalPt is in the same item-local logical-pixel space as
    // renderRegionAtDPI()'s logicalRect. The image is decoded at its native
    // resolution, independent of the current view zoom.
    struct ImageHit
    {
        bool valid = false;
        QRectF page_rect_pts;
        QImage image;
    };
    [[nodiscard]] ImageHit imageAt(int pageno, QPointF logicalPt) noexcept;

    struct PageCacheEntry
    {
        int pageno;
        fz_display_list *display_list = nullptr;
        fz_rect bounds;

        // For DJVU: without the page colours, drawn for the two values below
        QImage cached_image;
        double image_dpi   = 0; // RenderJob::zoom
        int image_rotation = 0;
        PageDimension dimension;
        // Shared and immutable once built, so a render takes them under the
        // cache lock by copying a pointer, not the vectors. Null when the page
        // has none.
        std::shared_ptr<const std::vector<CachedLink>> links;
        std::shared_ptr<const std::vector<CachedAnnotation>> annotations;
        // See SharedImages.hpp. They belong to display_list.
        std::shared_ptr<const std::vector<shared_images::Image>> repeated_images;
    };

    struct CachedTextChar
    {
        uint32_t rune;
        fz_quad quad;
    };

    // The characters of one page. They never change once extracted, so copies
    // of this share them, and stay valid when the cache drops the page.
    class PageChars
    {
    public:
        PageChars() = default;
        explicit PageChars(std::vector<CachedTextChar> chars)
            : m_chars(std::make_shared<const std::vector<CachedTextChar>>(
                  std::move(chars)))
        {
        }

        operator const std::vector<CachedTextChar> &() const noexcept
        {
            static const std::vector<CachedTextChar> none;
            return m_chars ? *m_chars : none;
        }
        [[nodiscard]] size_t size() const noexcept
        {
            return m_chars ? m_chars->size() : 0;
        }
        [[nodiscard]] bool empty() const noexcept
        {
            return size() == 0;
        }
        const CachedTextChar &operator[](size_t index) const noexcept
        {
            return (*m_chars)[index];
        }

    private:
        std::shared_ptr<const std::vector<CachedTextChar>> m_chars;
    };

    // The text of one page, as handed to a search worker
    struct PageText
    {
        int pageno;
        PageChars chars;
    };

    // Used for hit-testing images on a page
    struct ImageHitTestDevice
    {
        fz_device super;
        fz_point query;
        fz_image *img = nullptr;
    };

    // Used for password handling
    struct PendingOpen
    {
        fz_context *ctx  = nullptr;
        fz_document *doc = nullptr;

        void clear() noexcept
        {
            ctx = nullptr;
            doc = nullptr;
        }
    };
    void initMuPDF() noexcept;

public:
    // Applies rendering.antialiasing.bits to MuPDF's rasteriser. Contexts
    // cloned afterwards (every render) pick it up.
    void applyAntialiasing() noexcept;

private:
    [[nodiscard]] std::string getTextInPage(const int pageno,
                                            bool formatted) noexcept;
    [[nodiscard]] std::string getTextInArea(const int pageno, QPointF start,
                                            QPointF end) noexcept;
    [[nodiscard]] std::tuple<float, float>
    getPageDimensions(int pageno) const noexcept;
    [[nodiscard]] fz_rect pageBoundsPts(fz_context *ctx, int pageno) const;

    QString m_filepath;
    QString m_cached_password;
    QString m_reload_password; // for the next reload only, after encrypting
    bool m_needs_password = false;
    int m_page_count     = 0;
    // GUI thread only, like the two below
    TextLayer m_text_layer = TextLayer::Unknown;
    // The running check, 0 for none; the result of any other one is ignored
    quint64 m_text_layer_check    = 0;
    quint64 m_text_layer_check_id = 0;
    // The running findTextPage(); id 0 for none. GUI thread only.
    struct TextPageSearch
    {
        quint64 id         = 0;
        int first          = 0;
        int step           = 0;
        quint64 generation = 0;
        QFuture<int> future;
    };
    TextPageSearch m_text_page_search;
    quint64 m_text_page_search_id = 0;
    float m_dpr = 1.0f, m_dpi = 96.0f, m_zoom = 1.0f, m_rotation = 0.0f,
          m_inv_dpr     = 1.0f;
    bool m_invert_color = false;
    bool m_flip_h = false, m_flip_v = false;

    // private helper in Model
    [[nodiscard]] std::vector<QPolygonF> selectAtHelper(int pageno, fz_point pt,
                                                        int snapMode) noexcept;

    [[nodiscard]] std::pair<fz_matrix, fz_matrix>
    buildPageTransforms(int pageno) const noexcept;
    void buildPageCache(int pageno, const RenderCancel *cancel) noexcept;

    // A decoded DjVu page, which can be drawn at any size and rotation.
    struct DjvuPage
    {
        std::shared_ptr<void> page; // ddjvu_page_t, released with the last copy
        int dpi    = 0;
        int width  = 0; // pixels at `dpi`, not rotated
        int height = 0;
    };
    // DjVuLibre is not thread-safe: the next three need m_doc_mutex held.
    // Decodes the page unless it is kept from before; `page` is null if it
    // cannot be decoded.
    DjvuPage djvuPage(int pageno) noexcept;
    // Draws `region` of the page when it is `full` pixels large (after the
    // rotation), in the colours of the file.
    QImage drawDjvuPage(const DjvuPage &page, int rotation, QSize full,
                        const QRect &region) noexcept;
    // Gives a drawn page the configured colours and high contrast, and
    // inverts it if asked to.
    void applyDjvuColors(QImage &image, bool invert) const noexcept;
    void clearDjvuPages() noexcept;
    // In points; empty if it cannot be read. Call with m_doc_mutex held.
    PageDimension djvuPageSize(int pageno) const noexcept;
    // The hidden text of the page in MuPDF's form, so that the code for other
    // documents also works with it. Has no text if the page has none; null
    // after an error. Release it with fz_drop_stext_page().
    fz_stext_page *buildDjvuStextPage(fz_context *ctx, int pageno) noexcept;

    void ensureDjvuPageDecoded(int pageno) noexcept;
    PageRenderResult
    renderDjvuPage(const RenderJob &job,
                   const std::shared_ptr<RenderCancel> &cancel) noexcept;
    QImage
    renderDjvuPtsRegion(int pageno, QRectF ptsRect, float targetDPI,
                        const std::shared_ptr<RenderCancel> &cancel) noexcept;
    QImage renderDjvuPageForPrint(
        int pageno, float dpi, bool grayscale,
        const std::shared_ptr<RenderCancel> &cancel,
        const QSizeF &paperPts) noexcept;
    [[nodiscard]] int addRectAnnotation(const int pageno, const fz_rect &rect,
                                        const QString &content = {}) noexcept;
    // A mark for the area to redact; nothing is removed until applyRedactions
    [[nodiscard]] int addRedactAnnotation(const int pageno,
                                          const fz_rect &rect) noexcept;
    // Where an annotation is on its page (PDF space): its rectangle, or the
    // corners of a polygon.
    struct AnnotGeometry
    {
        fz_rect rect{};
        std::vector<fz_point> vertices;
        // An image is not just a rectangle, it can be turned: `center` and the
        // two sides it is drawn along (`ux` the top, `uy` the left, as vectors
        // of the page space). `rect` is then what it covers.
        bool framed = false;
        fz_point center{}, ux{}, uy{};
    };
    // An image placed on the page (a stamp annotation with the image as its
    // appearance). `data` is the file of the image (PNG, JPEG, ...).
    [[nodiscard]] int addImageAnnotation(const int pageno,
                                         const QByteArray &data,
                                         const AnnotGeometry &frame,
                                         const QString &content = {}) noexcept;
    // The image of an image annotation, as PNG (empty if it has none).
    [[nodiscard]] QByteArray annotImageData(int pageno, int objNum) noexcept;
    // An annotation that was added again gets another number; the commands
    // that remember the old one are pointed to the new one.
    void aliasAnnot(int from, int to) noexcept;
    [[nodiscard]] int resolveAnnot(int objNum) const noexcept;
    std::unordered_map<int, int> m_annot_alias;
    // Of an image annotation (see addImageAnnotation).
    static bool isImageAnnot(fz_context *ctx, pdf_annot *annot);
    static pdf_obj *imageOf(fz_context *ctx, pdf_annot *annot);
    static bool readImageFrame(fz_context *ctx, pdf_annot *annot,
                               AnnotGeometry &out);
    static void writeImageAppearance(fz_context *ctx, pdf_annot *annot,
                                     const AnnotGeometry &g, pdf_obj *image);
    static void setAnnotContentsKeepImage(fz_context *ctx, pdf_annot *annot,
                                          const char *text);
    [[nodiscard]] bool annotGeometry(int pageno, int objNum,
                                     AnnotGeometry &out) noexcept;
    void setAnnotGeometry(int pageno, int objNum,
                          const AnnotGeometry &geometry) noexcept;

    // An ellipse (CIRCLE, from `rect`), a polygon (from `vertices`) or an
    // note (FREE_TEXT, `content` is its text, in `rect`).
    [[nodiscard]] int addShapeAnnotation(const int pageno,
                                         const enum pdf_annot_type type,
                                         const fz_rect &rect,
                                         const std::vector<fz_point> &vertices,
                                         const QString &content = {}) noexcept;
    [[nodiscard]] int
    addHighlightAnnotation(const int pageno, const std::vector<fz_quad> &quads,
                           const QColor &color    = QColor(),
                           const QString &content = {}) noexcept;
    // An underline whose look (thickness, position, style) comes from
    // annotations.underline: MuPDF only draws a fixed one, so the appearance
    // stream is written here.
    [[nodiscard]] int
    addUnderlineAnnotation(const int pageno, const std::vector<fz_quad> &quads,
                           const QColor &color    = QColor(),
                           const QString &content = {}) noexcept;
    void writeUnderlineAppearance(pdf_annot *annot) noexcept;
    // A squiggly underline (SQUIGGLY) or a strikeout (STRIKE_OUT), drawn the
    // way MuPDF does.
    [[nodiscard]] int addMarkupAnnotation(const int pageno,
                                          const enum pdf_annot_type type,
                                          const std::vector<fz_quad> &quads,
                                          const QColor &color    = QColor(),
                                          const QString &content = {}) noexcept;
    [[nodiscard]] int addTextAnnotation(const int pageno, const fz_rect &rect,
                                        const QString &text) noexcept;
    void removeAnnotations(const int pageno,
                           const std::vector<int> &objNums) noexcept;
    static void addSearchHit(std::vector<SearchHit> &hits, int pageno,
                             const std::vector<CachedTextChar> &text, int first,
                             int last) noexcept;
    static std::vector<SearchHit>
    searchHelper(int pageno, const std::vector<CachedTextChar> &text,
                 const QString &term, bool caseSensitive) noexcept;
    static std::vector<SearchHit>
    searchHelperRegex(int pageno, const std::vector<CachedTextChar> &text,
                      const QRegularExpression &re) noexcept;
    // The caller must release the page with fz_drop_stext_page() (in
    // fz_always): the cache can drop it at any time, from another thread.
    [[nodiscard]] fz_stext_page *get_or_build_stext_page(fz_context *ctx,
                                                         int pageno) noexcept;
    [[nodiscard]] bool authenticate(const QString &password) noexcept;
    bool saveWithEncryption(const pdf_write_options &opts) noexcept;
    void populatePDFProperties(Properties &props) noexcept;
    void populateCBZProperties(Properties &props) noexcept;
    void populateSignatureProperties(Properties &props) noexcept;
    // A URL in the text of a page, or the part of it on one line.
    struct UrlLink
    {
        fz_rect rect; // page space
        QString uri;
    };
    // Runs on a worker thread. Nothing if it was cancelled or failed, or if
    // the PDF links of the page are not loaded to compare with.
    [[nodiscard]] std::optional<std::vector<UrlLink>>
    detectUrlLinks(int pageno, const QRegularExpression &urlRe,
                   const std::function<bool()> &cancelled) noexcept;
    // Looks for the URLs of a page in the background, unless that is going on.
    void findUrlLinks(int pageno) noexcept;
    // For when the text of a page may have changed; -1: of all pages.
    void forgetUrlLinks(int pageno = -1) noexcept;
    [[nodiscard]] static FileType getFileType(const QString &filepath) noexcept;
    [[nodiscard]] static FileType sniffMuPdfImage(const QString &path) noexcept;
    // Reads the file again on a worker thread and puts it in place of what is
    // open, which stays usable until then, and stays if that fails. `wanted` is
    // asked right before. Ends with reloadFinished(), unless it is cancelled,
    // replaced by another reload or the document is closed. GUI thread only.
    void reloadAsync(std::function<bool()> wanted) noexcept;
    void cancelReload() noexcept
    {
        ++m_reload_id;
    }
    [[nodiscard]] size_t maxSharedImageBytes() const noexcept;
    void waitForPendingRenders() noexcept;
    // Work on a worker thread that uses the document must be tracked: closing
    // cancels it and waits for it, before the document is freed.
    void trackWork(const QFuture<void> &future) noexcept;
    void cancelBackgroundWork() noexcept;
    // Unlike trackWork(), only ~Model() waits for these: closing a document
    // must not block on a slow open.
    void trackOpen(const QFuture<void> &future) noexcept;
    // Emits openFileFailed() from any thread, unless open `open_id` was
    // replaced by another one or the document was closed.
    void postOpenFailed(quint64 open_id) noexcept;
    [[nodiscard]] QString fileSizeToString() const noexcept;
    QUndoStack *m_undo_stack = nullptr;
    QColor m_underline_color; // invalid: use annotations.underline.color
    QColor m_squiggly_color;  // invalid: red
    QColor m_strikeout_color; // invalid: red

    float m_popup_color[4]      = {1.0f, 1.0f, 0.8f, 0.8f},
          m_highlight_color[4]  = {1.0f, 1.0f, 0.0f, 0.5f},
          m_selection_color[4]  = {0.0f, 0.0f, 1.0f, 0.3f},
          m_annot_rect_color[4] = {1.0f, 0.0f, 0.0f, 0.5f};
    uint32_t m_bg_color         = 0;
    uint32_t m_fg_color         = 0;
    bool m_success              = false;

    mutable std::recursive_mutex m_page_cache_mutex;
    LRUCache<int, PageCacheEntry> m_page_lru_cache;
    LRUCache<int, PageChars> m_text_cache;
    LRUCache<int, fz_stext_page *> m_stext_page_cache;
    // Goes up when cached text is dropped because it is not right any more, so
    // that text extracted before is not added afterwards. Guarded by
    // m_page_cache_mutex, like the caches.
    quint64 m_text_generation = 0;

    PageDimensionCache m_page_dim_cache;
    mutable std::mutex m_page_dim_mutex;
    PageDimension m_default_page_dim;
    // The running measurePagesAsync(); sizes from any other one are ignored.
    // GUI thread only.
    quint64 m_page_measure_id = 0;
    // The sizes of all pages, empty for those that are not known. A PDF lists them,
    // so there they take next to no time; other documents have to load each page,
    // which is left to measurePagesAsync(). `first` is the size of the first page.
    [[nodiscard]] static std::vector<PageDimension>
    initialPageSizes(fz_context *ctx, fz_document *doc, int page_count,
                     PageDimension first) noexcept;
    // Takes over the sizes found while opening. The pages that are not measured
    // yet (empty) get the size they have in `guess`, or else that of the first
    // page.
    void setPageSizes(const std::vector<PageDimension> &sizes,
                      const std::vector<PageDimension> &guess = {}) noexcept;
    // Measures the pages that setPageSizes() left out on a worker thread, see
    // pageSizesChanged(). GUI thread only.
    void measurePagesAsync() noexcept;

    // Cache for contentBBox() so we only rasterize the bbox device once per
    // page. Cleared alongside the page-dim cache on document swap.
    std::unordered_map<int, ContentBBox> m_content_bbox_cache;
    mutable std::mutex m_content_bbox_mutex;
    int m_content_bbox_generation = 0; // guarded by m_content_bbox_mutex
    // The one contentBBoxAsync() is working on, to stop it when closing.
    // Guarded by m_work_mutex.
    std::weak_ptr<RenderCancel> m_content_bbox_cancel;
    void clearContentBBoxes() noexcept;
    // Works out and caches the box, with the calling thread's own `ctx`.
    // Nothing if `cancel` stopped it.
    std::optional<ContentBBox>
    computeContentBBox(fz_context *ctx, int pageno, int generation,
                       RenderCancel *cancel) noexcept;

    pdf_write_options m_pdf_write_options = pdf_default_write_options;
    // Redactions were applied: saves must rewrite the whole file (an
    // incremental save keeps the removed content in the earlier revision)
    bool m_redacted                       = false;
    bool m_reload_after_save              = false;
    // The file is no longer the one m_doc was read from (see SaveChanges)
    bool m_saved_since_load = false;
    bool m_link_show_boundary             = false;
    bool m_detect_url_links               = false;
    FileType m_filetype                   = FileType::NONE;
    FileSize m_filesize                   = 0;

    mutable std::mutex m_doc_mutex;
    // The page load that can be stopped, if any. One at a time, as loading
    // needs m_doc_mutex. Guarded by m_page_load_mutex, which is never held
    // while taking another lock; MuPDF polls the cookie without it.
    std::mutex m_page_load_mutex;
    int m_loading_page                 = -1;
    const RenderCancel *m_page_load_by = nullptr;
    fz_cookie m_page_load_cookie{};
    QFuture<void> m_search_future;
    // The running open and password tasks; several when opens overlap. They
    // capture `this`, so ~Model() must wait for them. GUI thread only.
    std::vector<QFuture<void>> m_open_futures;
    // The open going on: what an earlier one, or one that was closed, still
    // posts is dropped. GUI thread only.
    quint64 m_open_id = 0;
    // GUI thread only
    bool m_counting_pages        = false;
    bool m_page_count_running    = false;
    quint64 m_reload_id = 0; // the same for reloadAsync()
    QRegularExpression m_url_link_re;
    // The URLs found so far by page, and the running searches (page, id); the
    // result of one that is not listed any more is ignored. GUI thread only.
    std::unordered_map<int, std::vector<UrlLink>> m_url_links;
    std::unordered_map<int, quint64> m_url_searches;
    quint64 m_url_search_id = 0;
    PendingOpen m_pending;

    // MuPDF core objects
    //
    // Threading: a fz_context is not thread-safe. m_ctx belongs to the GUI
    // thread. Code that runs on a worker thread (m_render_pool, m_aux_pool,
    // QtConcurrent::run) must take its own context from cloneContext() and
    // drop it when done. Clones share m_ctx's store and are synchronised
    // through the m_fz_locks mutexes. m_render_pool does page renders and
    // m_aux_pool (one thread) does URL link detection and content boxes.
    fz_locks_context m_fz_locks;
    //
    // m_base_ctx is the context the others are cloned from. MuPDF frees it too
    // early unless it is dropped last, so it is never used directly, and
    // whatever may outlive the Model with a clone shares ownership of it.
    std::shared_ptr<fz_context> m_base_ctx;
    fz_context *m_ctx               = nullptr;
    fz_document *m_doc              = nullptr;
    pdf_document *m_pdf_doc         = nullptr;
    fz_colorspace *m_colorspace     = nullptr;
    fz_outline *m_outline           = nullptr;
    fz_outline *m_generated_outline = nullptr;
    std::vector<OutlineEntry> m_outline_entries;
    fz_outline *m_outline_entries_src = nullptr; // what they were built from
    bool m_outline_entries_valid      = false;
    int m_outline_generation          = 0; // bumped when the entries go stale
    QFuture<void> m_outline_future;
    // generateOutlineAsync(); GUI thread only
    QFuture<void> m_generate_future;
    // Any thread, with a context of its own. Null if there are no headings, it
    // failed or it was cancelled.
    [[nodiscard]] fz_outline *
    generateOutline(fz_context *ctx, int page_count, float min_ratio,
                    int max_levels,
                    const std::function<bool()> &cancelled) noexcept;
    std::mutex m_work_mutex; // guards m_work_futures and m_export_cancels
    std::vector<std::weak_ptr<RenderCancel>> m_export_cancels;
    std::vector<QFuture<void>> m_work_futures;
    void invalidateOutlineEntries() noexcept
    {
        m_outline_entries.clear();
        m_outline_entries_src   = nullptr;
        m_outline_entries_valid = false;
        ++m_outline_generation;
    }
    void harvestOutline(fz_outline *node, int depth,
                        std::vector<OutlineEntry> &out) noexcept;

    // Last (widthPts, heightPts, emPts) applied via relayoutForViewport(),
    // so an unchanged viewport size doesn't trigger a redundant
    // fz_layout_document + page-count recompute. 0 means "never laid out"
    // (still at fz_open_document's default layout).
    float m_layout_w = 0.0f, m_layout_h = 0.0f, m_layout_em = 0.0f;
    // The stylesheet for reflowable documents (font, line spacing) from
    // setReflowStyle(), applied to a document when it is opened.
    QByteArray m_reflow_css;

    void *m_ddjvu_ctx = nullptr;
    void *m_ddjvu_doc = nullptr;
    // Decoded pages, kept when the zoom, rotation or colours change. Guarded by
    // m_doc_mutex; must be empty before m_ddjvu_doc is released.
    LRUCache<int, DjvuPage> m_djvu_pages;
    std::atomic<int> m_djvu_page_capacity{1};

    // For use with visual line mode
    struct VisualLineInfo
    {
        QRectF bbox; // in page coordinates
        int pageno;
        // Horizontal extent of the paragraph, which a short line does not fill
        float blockLeft;
        float blockRight;
    };

    [[nodiscard]] std::vector<VisualLineInfo>
    get_text_lines(int pageno) noexcept;
    [[nodiscard]] int
    visual_line_index_at_pos(QPointF scenePos,
                             const std::vector<VisualLineInfo> &lines) noexcept;

    // Flat per-page character list (rune + quad, in page-point space), with
    // a synthetic '\n' entry (empty quad) marking each line break. Taken from
    // the text cache, or extracted and added to it. Used for search, grep and
    // caret mode's character-level keyboard navigation. Empty if the page has
    // no text or cannot be read.
    [[nodiscard]] PageChars textCharsForPage(int pageno) noexcept;
    // Whether the page has a visible character; nothing if it cannot be read.
    // On any thread, with a context of that thread.
    [[nodiscard]] std::optional<bool> pageHasText(fz_context *ctx,
                                                  int pageno) noexcept;
    // Drops the text of a page whose content changed, or of all pages. Call
    // with m_page_cache_mutex held.
    void forgetPageText(int pageno) noexcept;
    void forgetText() noexcept;

    friend class TextHighlightAnnotationCommand;
    friend class RectAnnotationCommand;
    friend class RedactAnnotationCommand;
    friend class ShapeAnnotationCommand;
    friend class ImageAnnotationCommand;
    friend class AnnotGeometryCommand;
    friend class TextAnnotationCommand;
    friend class DeleteAnnotationsCommand;
    friend class DocumentView;

    // Dedicated pools so page renders never compete with other work in the
    // global pool, and so URL-link detection can't delay a visible page.
    // `m_band_pool` runs horizontal strip renders for large pages without
    // deadlocking `m_render_pool`.
    QThreadPool m_render_pool;
    QThreadPool m_band_pool;
    QThreadPool m_aux_pool;

    std::atomic<bool> m_render_cancelled  = false;
    std::atomic<int> m_search_match_count = 0;
    std::atomic<bool> m_search_cancelled  = false;

    [[nodiscard]] static QSize cappedImageSize(const QSize &size) noexcept;
    struct DecodedImage
    {
        QImage image; // or the first frame; null if the file cannot be read
        QSize size;   // its own size, which an SVG may be drawn smaller than
        std::shared_ptr<SvgSource> svg;      // only for an SVG
        std::shared_ptr<FrameSource> frames; // only for an animation
        int delayMs = 100;                   // of the first frame
    };
    [[nodiscard]] static DecodedImage decodeImage(const QString &path,
                                                  FileType type) noexcept;
    void installImage(DecodedImage decoded) noexcept;

    QImage m_image_cache;
    std::shared_ptr<SvgSource> m_svg; // m_image_cache has it at its own size
    bool m_is_image         = false;
    bool m_is_animated      = false;
    ImageAnimation *m_movie = nullptr;

    [[nodiscard]] ImageAnimation *movie() const noexcept
    {
        return m_movie;
    }

    const Config &m_config;
};
