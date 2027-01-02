#include "StdinFile.hpp"
#include "DocumentView.hpp"

#include <QDir>
#include <QFileInfo>
#include "ImageAnimation.hpp"

#include "Config.hpp"
#include "DispatchType.hpp"
#include "DocumentContainer.hpp"
#include "GraphicsImageItem.hpp"
#include "GraphicsView.hpp"
#include "Lektra.hpp"
#include "PropertiesWidget.hpp"
#include "WaitingSpinnerWidget.hpp"
#include "utils.hpp"

#include <QFileDialog>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QScopedValueRollback>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <qdebug.h>
#include <qnamespace.h>
#include <qpoint.h>
#ifdef WITH_SYNCTEX

void
DocumentView::initSynctex() noexcept
{
    if (m_model->fileType() != Model::FileType::PDF)
        return;

    const quint64 gen = ++m_synctex_generation;

    if (m_synctex_scanner)
    {
        synctex_scanner_free(m_synctex_scanner);
        m_synctex_scanner = nullptr;
    }

    const QString filePath = m_model->filePath();
    if (filePath.isEmpty())
        return;

    const QPointer<DocumentView> self(this);
    (void)QtConcurrent::run([self, filePath, gen]()
    {
        const QByteArray pathBytes = filePath.toUtf8();
        const std::string filePathStr(pathBytes.constData(), pathBytes.size());
        synctex_scanner_p scanner = synctex_scanner_new_with_output_file(
            filePathStr.c_str(), nullptr, 1);
        if (!scanner)
            return;

        if (!self)
        {
            synctex_scanner_free(scanner);
            return;
        }

        // Ensures the scanner is freed if the view is destroyed before the
        // queued call executes on the GUI thread.
        auto owned = std::shared_ptr<synctex_scanner_p>(
            new synctex_scanner_p(scanner), [](synctex_scanner_p *p)
            {
                if (*p)
                    synctex_scanner_free(*p);
                delete p;
            });

        QMetaObject::invokeMethod(
            self, [self, filePath, gen, owned]()
            {
                if (!self || gen != self->m_synctex_generation)
                    return;

                if (self->m_synctex_scanner)
                    synctex_scanner_free(self->m_synctex_scanner);
                self->m_synctex_scanner = std::exchange(*owned, nullptr);

    #ifndef NDEBUG
                qDebug() << "DocumentView::initSynctex(): Initialized SyncTeX "
                            "scanner for file"
                         << filePath;
    #endif
            },
            Qt::QueuedConnection);
    });
}
#endif

void
DocumentView::connectModelFailureSignals() noexcept
{
    connect(m_model, &Model::openFileFailed, this,
            &DocumentView::handleOpenFileFailed, Qt::UniqueConnection);

    connect(m_model, &Model::passwordRequired, this,
            &DocumentView::handle_password_required, Qt::UniqueConnection);

    connect(m_model, &Model::wrongPassword, this,
            &DocumentView::handle_wrong_password, Qt::UniqueConnection);
}

void
DocumentView::openAsync(const QString &filePath,
                        const OpenOptions &options) noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::openAsync(): Opening file:" << filePath;
#endif

    CloseFile();
    m_open_options = options;

    if (StdinFile::isStdinFile(filePath))
        StdinFile::removeOnExit(filePath);

    // CloseFile() -> resetConnections() does a blanket
    // m_model->disconnect(this) that also severs these — re-establish them for
    // this open attempt.
    connectModelFailureSignals();

    m_gview->forceHideScrollbars();
    startSpinner();

    const QString path
        = filePath.isEmpty() ? filePath : QFileInfo(filePath).absoluteFilePath();
    m_model->prepareOpen(QDir::cleanPath(path));

    // Not here: it reads the file, which a network folder can hold up
    m_probing = true;
    m_probe_watcher.disconnect(this);
    connect(&m_probe_watcher, &QFutureWatcher<Model::FileProbe>::finished,
            this, &DocumentView::finishProbe);
    m_probe_watcher.setFuture(
        QtConcurrent::run(&Model::probeFile, m_model->filePath()));
}

void
DocumentView::startSpinner() noexcept
{
    m_spinner_timer->start();
}

void
DocumentView::stopSpinner() noexcept
{
    m_spinner_timer->stop();
    m_spinner->stop();
}

void
DocumentView::finishProbe() noexcept
{
    if (!std::exchange(m_probing, false))
        return;
    openProbed(m_probe_watcher.future().result()); // waits for it
}

void
DocumentView::openProbed(const Model::FileProbe &file) noexcept
{
    // Options for this kind of document must be in place before it opens:
    // MuPDF styles reflowable text (EPUB font, line spacing) while loading.
    applyFiletypeOverrides(file);
    m_model->setReflowStyle(m_config.reflow.font_family,
                            m_config.reflow.line_spacing);
    m_reflow_style_key = QString("%1|%2")
                             .arg(m_config.reflow.font_family)
                             .arg(m_config.reflow.line_spacing);

    // Order matters: disconnect any previous watcher connection FIRST, then
    // establish the new one, THEN attach the future. If setFuture ran
    // before we reconnected, a rapid consecutive openAsync could see the
    // previous watcher's `finished` race the new connect and either fire
    // handleOpenFileFinished twice or against stale model state.
    m_open_future_watcher.disconnect(this);
    connect(&m_open_future_watcher, &QFutureWatcher<void>::finished, this,
            &DocumentView::handleOpenFileFinished, Qt::SingleShotConnection);
    // Another font size lays the document out again right away, and a jump to a
    // later page needs all of them.
    const bool early = m_open_options.first_page_early && !m_thumbnail_mode
                       && m_pending_page <= 0
                       && qFuzzyCompare(m_config.reflow.font_size,
                                        kReflowFontSizeDefault);
    QFuture<void> future = m_model->openAsync(file, early);
    m_open_future_watcher.setFuture(future);
}

void
DocumentView::handleOpenFileFailed() noexcept
{
    m_pending_page = -1;
    stopSpinner();
    m_gview->forceHideScrollbars();

    // Captured before emitting openFileFailed(this) below — Lektra's
    // handler for that signal calls CloseFile(), which clears the model's
    // filepath, so the name must be grabbed now to show in the tab's
    // content area.
    const QString name = fileName();
    m_gview->setOpenFailedMessage(
        name.isEmpty()
            ? tr("Failed to open file.\nPlease check if it exists and is a "
                 "supported format.")
            : tr("Failed to open \"%1\".\nPlease check if it exists and is "
                 "a supported format.")
                  .arg(name));

    // No blocking modal dialog here anymore — the failure is already
    // visible in-place (this message, plus the red tab title Lektra sets in
    // response to the signal below), without stalling the whole app on a
    // dismiss click.
    emit openFileFailed(this);
}

// The zoom and fit a document opens with.
void
DocumentView::applyInitialZoom() noexcept
{
    const QScopedValueRollback initial(m_applying_initial_state, true);

    if (m_open_options.zoom)
    {
        // Not fitted, so that resizing the window keeps this zoom
        m_fit_mode = FitMode::COUNT;
        setZoom(*m_open_options.zoom, false);
        reportViewState();
        return;
    }

    // Start from the configured zoom; the fit mode is applied on top of it
    setZoom(m_config.zoom.level, false);
    setFitMode(m_open_options.fit.value_or(m_config.layout.initial_fit), false);
}

void
DocumentView::handleOpenFileFinished() noexcept
{
#ifndef NDEBUG
    qDebug()
        << "DocumentView::handleOpenFileFinished(): File opened successfully";
#endif

    // This future-watcher slot fires whenever the QFuture completes,
    // including the trivial no-op future used by Model::openAsync()'s
    // FileType::NONE fast-fail path — i.e. it fires for failed opens too,
    // racing handleOpenFileFailed() (which sets the message below). Only
    // clear it here once we know this was an actual success.
    if (!m_model->success())
    {
        stopSpinner();
        m_pending_page = -1;
        return;
    }

    m_gview->setOpenFailedMessage(QString());

    stopGifPlayback();

    m_pageno = 0;

    if (m_model->isImage())
    {
        {
            const QScopedValueRollback initial(m_applying_initial_state, true);
            setLayoutMode(LayoutMode::SINGLE);
        }
        initConnections();

        applyInitialZoom();

        if (m_model->isAnimated())
        {
            startGifPlayback();
        }

        // Image rendering above happens synchronously, so content is
        // already showing by this point.
        stopSpinner();
    }
    else
    {
        // Block scroll signals to prevent jumping during layout swap
        m_vscroll->blockSignals(true);
        m_hscroll->blockSignals(true);

        clearDocumentItems();
        invalidateVisiblePagesCache();
        if (!m_thumbnail_mode)
        {
            const QScopedValueRollback initial(m_applying_initial_state, true);
            setLayoutMode(m_config.layout.mode);
        }

        m_vscroll->blockSignals(false);
        m_hscroll->blockSignals(false);

        initConnections();

        // Rendering the first page is dispatched asynchronously below, so
        // keep the spinner up until that first page image actually arrives
        // (see startNextRenderJob()) instead of hiding it now, which would
        // leave a blank view (just scrollbars) for however long the render
        // takes.
        m_awaiting_first_render = true;

        // Always defer fitmode to next event loop tick so geometry is settled
        QTimer::singleShot(0, this, [this]()
        {
            applyInitialZoom();
            renderPages();
            if (m_pending_page >= 0)
            {
                GotoPage(m_pending_page);
                m_pending_page = -1;
            }
        });

        // Reflowable documents (EPUB/FB2/MOBI) start at MuPDF's built-in
        // default layout (420x595pt @ 11pt em) until the user explicitly
        // asks for a different font size via
        // ReflowFontSizeIncrease()/Decrease() — reflow is opt-in, not
        // automatic.
        m_reflow_em = kReflowFontSizeDefault;
        applyReflowStyle(true);

#ifdef WITH_SYNCTEX
        if (m_model->fileType() == Model::FileType::PDF)
        {
            initSynctex();
        }
#endif
    }

    if (m_model->countingPages())
    {
        // Started when the first page is on screen, but do not rely on that
        QTimer::singleShot(500, m_model, &Model::countPagesAsync);
        emit openFileStarted(this);
        return; // handlePagesCounted() goes on
    }
    finishOpening();
}

// All pages of a document that was shown early are known.
void
DocumentView::handlePagesCounted() noexcept
{
    if (m_asleep)
        handlePageSizesChanged(); // laid out when it wakes up
    else
        relayoutKeepingView();
    emit totalPageCountChanged(m_model->numPages());

    finishOpening();

    for (const auto &fn : std::exchange(m_after_page_count, {}))
        fn();
}

bool
DocumentView::waitForPageCount(std::function<void()> fn) noexcept
{
    if (!m_model->countingPages())
        return false;
    m_after_page_count.push_back(std::move(fn));
    m_model->countPagesAsync();
    return true;
}

// The part of opening that needs the whole document.
void
DocumentView::finishOpening() noexcept
{
    setAutoReload(m_config.behavior.auto_reload);

    // Prepare the outline in the background, so that opening the outline
    // picker later is instant and this does not hold up the document.
    if (m_config.outline.preload && m_model->supports_outline())
        m_model->prefetchOutlineAsync();

    startSleepTimer(); // it may have been opened in the background

    emit openFileFinished(this, m_model->fileType());

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnFileOpen);
#endif
}

void
DocumentView::startGifPlayback() noexcept
{
    if (m_thumbnail_mode || !m_model->isAnimated())
        return;

    ImageAnimation *movie = m_model->movie();
    if (!movie || movie->isRunning())
        return;

    connect(movie, &ImageAnimation::frameChanged, this,
            [this]() { renderImage(); });
    movie->start();
}

void
DocumentView::stopGifPlayback() noexcept
{
    ImageAnimation *movie = m_model->movie();
    if (!movie)
        return;

    movie->stop();
    movie->disconnect(this);
}

void
DocumentView::resetConnections() noexcept
{
#ifndef NDEBUG
    qDebug() << "DocumentView::resetConnections(): Clearing existing "
                "connections";
#endif

    // Disconnect specific objects that signal INTO this DocumentView
    if (m_model)
    {
        m_model->disconnect(this);
    }

    if (m_gview)
    {
        m_gview->disconnect(this);
    }

    // Disconnect UI elements that are layout-dependent
    if (m_hscroll)
    {
        m_hscroll->disconnect(this);
        // Also disconnect it from the timer if it was connected there
        m_hscroll->disconnect(m_scroll_page_update_timer);
    }

    if (m_vscroll)
    {
        m_vscroll->disconnect(this);
        m_vscroll->disconnect(m_scroll_page_update_timer);
    }

    if (m_hq_render_timer)
    {
        m_hq_render_timer->disconnect(this);
    }

    if (m_scroll_page_update_timer)
    {
        m_scroll_page_update_timer->disconnect(this);
    }
}

void
DocumentView::initConnections() noexcept
{
    resetConnections();

    // (here and not in initGui(): resetConnections() drops every connection
    // from the view)
    if (m_minimap)
        connect(m_gview, &GraphicsView::viewChanged, this,
                &DocumentView::updateMinimapMarker);

#ifndef NDEBUG
    qDebug() << "DocumentView::initConnections(): Initializing connections";
#endif

#ifdef WITH_SYNCTEX
    connect(m_gview, &GraphicsView::synctexJumpRequested, this,
            &DocumentView::handleSynctexJumpRequested);
#endif

    // Another mode ends a selection that is waiting
    connect(m_gview, &GraphicsView::modeChanged, this,
            [this](GraphicsView::Mode mode)
    {
        if (mode != GraphicsView::Mode::RegionSelection)
            dropRegionSelect();
    });

#ifdef WITH_LUA
    connect(m_gview, &GraphicsView::modeChanged, this,
            [this](GraphicsView::Mode)
    { dispatchLuaEvent(DispatchType::OnModeChanged); });
#endif

    if (m_model->isImage())
    {
        connect(m_hq_render_timer, &QTimer::timeout, this,
                &DocumentView::renderImage);

        connect(m_gview, &GraphicsView::zoomInRequested, this,
                &DocumentView::ZoomIn);

        // Pinch zoom
        connect(m_gview, &GraphicsView::zoomRequested, this,
                [this](float factor, QPointF anchorScenePos)
        { setZoomAnchored(m_current_zoom * factor, anchorScenePos); });

        connect(m_gview, &GraphicsView::zoomOutRequested, this,
                &DocumentView::ZoomOut);

        connect(m_gview, &GraphicsView::regionSelectRequested, this,
                &DocumentView::handleRegionSelectRequested);

        return;
    }

    if (m_thumbnail_mode)
    {
        connect(m_vscroll, &QScrollBar::valueChanged, this,
                &DocumentView::handleVScrollValueChanged);
        connect(m_hq_render_timer, &QTimer::timeout, this,
                &DocumentView::renderPages);
        connect(m_scroll_page_update_timer, &QTimer::timeout, this,
                &DocumentView::refreshVisiblePages);
        return;
    }

    // Only wire up what this kind of document can produce.
    if (m_model->supports_annotations())
        connect(m_model, &Model::undoStackCleanChanged, this,
                [this](bool clean) { setModified(!clean); });

    if (m_model->supports_text_search())
    {
        connect(m_model, &Model::searchResultsReady, this,
                &DocumentView::handleSearchResults);

        connect(m_model, &Model::searchPartialResultsReady, this,
                &DocumentView::handlePartialSearchResults);

        connect(m_model, &Model::textLayerChecked, this,
                &DocumentView::handleTextLayerChecked);

        connect(m_model, &Model::textPageFound, this,
                &DocumentView::handleTextPageFound);
    }

    if (m_model->supports_links())
        connect(m_model, &Model::urlLinksReady, this,
                [this](int pageno)
        {
            // Placed for the picture of the page that is there. If there is
            // none, the next render brings the links along.
            const auto it = m_page_render_keys.constFind(pageno);
            if (it != m_page_render_keys.cend()
                && !m_placeholder_pages.contains(pageno))
                renderLinks(pageno,
                            m_model->urlLinks(pageno, it->zoom, it->rotation,
                                              it->flip_h, it->flip_v),
                            true);
        });

    connect(m_model, &Model::reloadRequested, this,
            &DocumentView::handleReloadRequested, Qt::UniqueConnection);

    connect(m_model, &Model::reloadFinished, this,
            &DocumentView::handleReloadFinished, Qt::UniqueConnection);

    connect(m_model, &Model::reloadPasswordRequired, this,
            &DocumentView::handleReloadPasswordRequired, Qt::UniqueConnection);

    connect(m_model, &Model::documentRelayouted, this,
            &DocumentView::handleDocumentRelayouted, Qt::UniqueConnection);

    connect(m_model, &Model::pageSizesChanged, this,
            &DocumentView::handlePageSizesChanged, Qt::UniqueConnection);

    connect(m_model, &Model::pagesCounted, this,
            &DocumentView::handlePagesCounted, Qt::UniqueConnection);

    // A deeply zoomed page is only rendered around the visible part, so
    // panning along the axis the layout does not scroll in (sideways in a
    // vertical layout, up/down in a horizontal one) can leave that part and
    // needs a fresh render too; otherwise the new part stays blank.
    auto refreshRegions = [this]
    {
        invalidateVisiblePagesCache();
        for (int pageno : getVisiblePages())
        {
            if (regionNeedsRefresh(pageno))
            {
                m_scroll_page_update_timer->start();
                return;
            }
        }
    };

    if (m_layout_mode == LayoutMode::HORIZONTAL)
    {
        connect(m_vscroll, &QScrollBar::valueChanged, this, refreshRegions);
        connect(m_hscroll, &QScrollBar::valueChanged, this,
                &DocumentView::handleHScrollValueChanged, Qt::UniqueConnection);

        connect(m_hq_render_timer, &QTimer::timeout, this,
                &DocumentView::renderPages, Qt::UniqueConnection);

        connect(m_scroll_page_update_timer, &QTimer::timeout, this,
                &DocumentView::refreshVisiblePages, Qt::UniqueConnection);
    }
    else if (m_layout_mode == LayoutMode::VERTICAL
             || m_layout_mode == LayoutMode::BOOK
             || m_layout_mode == LayoutMode::GRID)
    {
        connect(m_hscroll, &QScrollBar::valueChanged, this, refreshRegions);
        connect(m_vscroll, &QScrollBar::valueChanged, this,
                &DocumentView::handleVScrollValueChanged, Qt::UniqueConnection);

        connect(m_hq_render_timer, &QTimer::timeout, this,
                &DocumentView::renderPages, Qt::UniqueConnection);

        connect(m_scroll_page_update_timer, &QTimer::timeout, this,
                &DocumentView::refreshVisiblePages, Qt::UniqueConnection);
    }

    else if (m_layout_mode == LayoutMode::SINGLE)
    {
        connect(m_hq_render_timer, &QTimer::timeout, this,
                &DocumentView::renderPage, Qt::UniqueConnection);

        // Zooming only rescales the page that is already there; the sharp
        // render follows once the zoom settles.
        connect(m_scroll_page_update_timer, &QTimer::timeout, this,
                &DocumentView::refreshVisiblePages, Qt::UniqueConnection);

        // A deeply zoomed page is only rendered around the visible part, so
        // scrolling can leave that part and needs a fresh render.
        auto refreshRegion = [this]
        {
            if (regionNeedsRefresh(m_pageno))
                m_scroll_page_update_timer->start();
        };
        connect(m_vscroll, &QScrollBar::valueChanged, this, refreshRegion);
        connect(m_hscroll, &QScrollBar::valueChanged, this, refreshRegion);
    }

    // Markup is written as PDF annotations, so only PDFs can take it.
    if (m_model->supports_text_selection() && m_model->supports_annotations())
    {
        connect(m_gview, &GraphicsView::textHighlightRequested, this,
                &DocumentView::handleTextHighlightRequested);
        connect(m_gview, &GraphicsView::textUnderlineRequested, this,
                &DocumentView::handleTextUnderlineRequested);
        connect(m_gview, &GraphicsView::textSquigglyRequested, this,
                &DocumentView::handleTextSquigglyRequested);
        connect(m_gview, &GraphicsView::textStrikeOutRequested, this,
                &DocumentView::handleTextStrikeOutRequested);
    }

    connect(m_gview, &GraphicsView::zoomInRequested, this,
            &DocumentView::ZoomIn);

    // Pinch zoom
    connect(m_gview, &GraphicsView::zoomRequested, this,
            [this](float factor, QPointF anchorScenePos)
    { setZoomAnchored(m_current_zoom * factor, anchorScenePos); });

    connect(m_gview, &GraphicsView::zoomOutRequested, this,
            &DocumentView::ZoomOut);

    // Annotation handlers are only wired up for documents that can have
    // annotations; otherwise the signals have no receiver at all.
    if (m_model->supports_annotations())
    {
        connect(m_gview,
                QOverload<QRectF>::of(&GraphicsView::annotSelectRequested),
                this, [this](QRectF sceneRect)
        { handleAnnotSelectRequested(sceneRect); });

        connect(m_gview,
                QOverload<QPointF>::of(&GraphicsView::annotSelectRequested),
                this, [this](QPointF scenePos)
        { handleAnnotSelectRequested(scenePos); });

        connect(m_gview, &GraphicsView::annotSelectClearRequested, this,
                &DocumentView::handleAnnotSelectClearRequested);

        connect(m_gview, &GraphicsView::annotRectRequested, this,
                &DocumentView::handleAnnotRectRequested);
        connect(m_gview, &GraphicsView::annotRedactRequested, this,
                &DocumentView::handleAnnotRedactRequested);
        m_gview->setShapeStyleProvider([this](GraphicsView::Mode mode)
        { return shapeStyle(mode); });
        m_gview->setAnnotManipulator(
            [this](QPointF p) { return grabAnnotation(p); },
            [this](QPointF p) { return annotationCursor(p); });
        connect(m_gview, &GraphicsView::annotManipMoved, this,
                &DocumentView::dragAnnotation);
        connect(m_gview, &GraphicsView::annotManipFinished, this,
                &DocumentView::dropAnnotation);
        connect(m_gview, &GraphicsView::annotManipCancelled, this,
                &DocumentView::cancelAnnotationDrag);
        connect(m_gview, &GraphicsView::annotEllipseRequested, this,
                &DocumentView::handleAnnotEllipseRequested);
        connect(m_gview, &GraphicsView::annotPolygonRequested, this,
                &DocumentView::handleAnnotPolygonRequested);
        connect(m_gview, &GraphicsView::annotNoteRequested, this,
                &DocumentView::handleAnnotNoteRequested);
        connect(m_gview, &GraphicsView::annotEditRequested, this,
                [this](Annotation *annot)
        {
            m_gview->setMode(GraphicsView::Mode::AnnotSelect);
            emit selectionModeChanged(GraphicsView::Mode::AnnotSelect);
            annot->setSelected(true);
        });

        connect(m_gview, &GraphicsView::annotPopupRequested, this,
                &DocumentView::handleAnnotPopupRequested);
    }

    if (m_model->supports_text_selection())
    {
        connect(m_gview, &GraphicsView::textSelectionRequested, this,
                &DocumentView::handleTextSelection);

        connect(m_gview, &GraphicsView::textSelectionFinished, this, [this]
        {
            if (std::exchange(m_yank_pending, false) && hasTextSelection())
                reportSelectionYank(selectionText(true));
        });

        connect(m_gview, &GraphicsView::textSelectionDeletionRequested, this,
                &DocumentView::ClearTextSelection);

        connect(m_gview, &GraphicsView::clickRequested, this,
                &DocumentView::handleClickSelection);
    }

    connect(m_gview, &GraphicsView::contextMenuRequested, this,
            &DocumentView::handleContextMenuRequested);

    connect(m_gview, &GraphicsView::regionSelectRequested, this,
            &DocumentView::handleRegionSelectRequested);

    if (m_model->supports_links())
    {
        connect(m_gview, &GraphicsView::linkCtrlClickRequested, this,
                &DocumentView::handleLinkCtrlClickRequested);

        connect(m_gview, &GraphicsView::linkPreviewRequested, this,
                &DocumentView::handleLinkPreviewRequested);

        connect(m_gview, &GraphicsView::linkMiddleClickRequested, this,
                &DocumentView::handleLinkMiddleClickRequested);
    }
}
#ifdef WITH_SYNCTEX

void
DocumentView::handleSynctexJumpRequested(QPointF scenePos) noexcept
{
    #ifndef NDEBUG
    qDebug() << "DocumentView::handleSynctexJumpRequested(): Handling "
             << "SyncTeX jump to scene position" << scenePos;
    #endif

    if (m_synctex_scanner)
    {
        int pageIndex               = -1;
        GraphicsImageItem *pageItem = nullptr;

        if (!pageAtScenePos(scenePos, pageIndex, pageItem))
            return;

        // Map to page-local coordinates
        const fz_point pdfPos
            = m_model->toPDFSpace(pageIndex, pageItem->mapFromScene(scenePos));

        if (synctex_edit_query(m_synctex_scanner, pageIndex + 1, pdfPos.x,
                               pdfPos.y)
            > 0)
        {
            // The results are sorted, best match first
            if (synctex_node_p node
                = synctex_scanner_next_result(m_synctex_scanner))
            {
                const char *name = synctex_node_get_name(node);
                const int line   = synctex_node_line(node);

    #ifdef WITH_LUA
                // tell lektra.event.register("OnSynctexJumpRequested", ...)
                // listeners where the jump goes, then open the editor as usual
                if (auto *lektra = qobject_cast<Lektra *>(window()))
                {
                    SynctexJumpRequest request;
                    request.view        = this;
                    request.source_file = QString::fromUtf8(name);
                    request.line        = line;
                    request.col         = synctex_node_column(node);
                    lektra->dispatchLuaEvent(
                        DispatchType::OnSynctexJumpRequested, &request);
                }
    #endif
                synctexLocateInDocument(name, line);
            }
        }
        else
        {
            showNotice(tr("SyncTeX: no matching source found"), 4.0f,
                       MessageLog::Level::Warning);
        }
    }
    else
    {
        showNotice(tr("SyncTeX: this document has no valid SyncTeX data"), 4.0f,
                   MessageLog::Level::Warning);
    }
}
#endif
#ifdef WITH_SYNCTEX

void
DocumentView::synctexLocateInDocument(const char *texFileName,
                                      int line) noexcept
{
    QString tmp = m_config.synctex.editor_command;
    if (!tmp.contains("%f") || !tmp.contains("%l"))
    {
        QMessageBox::critical(this, tr("SyncTeX error"),
                              tr("Invalid SyncTeX editor command: missing "
                                 "placeholders (%l and/or %f)."));
        return;
    }

    auto args   = QProcess::splitCommand(tmp);
    auto editor = args.takeFirst();
    args.replaceInStrings("%l", QString::number(line));
    args.replaceInStrings("%f", texFileName);

    if (!QProcess::startDetached(editor, args))
        if (auto *lektra = qobject_cast<Lektra *>(window()))
            lektra->showMessage(tr("SyncTeX: could not start the editor "
                                   "\"%1\" (see synctex.editor_command)")
                                    .arg(editor),
                                6.0f, MessageLog::Level::Warning);
}
#endif
#ifdef WITH_SYNCTEX

void
DocumentView::synctexForwardSearch(const QString &texPath, int line,
                                   int col) noexcept
{
    // In the message bar: editors can ask for this at every save, so a dialog
    // would be in the way.
    const auto fail = [this](const QString &message)
    {
        if (auto *lektra = qobject_cast<Lektra *>(window()))
            lektra->showMessage(message, 6.0f, MessageLog::Level::Warning);
    };

    if (!m_synctex_scanner)
    {
        fail(tr("SyncTeX: %1 has no SyncTeX data (compile it with -synctex=1)")
                 .arg(fileName()));
        return;
    }

    const int hits = synctex_display_query(
        m_synctex_scanner, texPath.toUtf8().constData(), line, col, -1);

    synctex_node_p node
        = hits > 0 ? synctex_scanner_next_result(m_synctex_scanner) : nullptr;
    if (!node)
    {
        fail(tr("SyncTeX: nothing found for %1, line %2")
                 .arg(QFileInfo(texPath).fileName(), QString::number(line)));
        return;
    }

    const int page = synctex_node_page(node) - 1; // 0-based
    const float x  = synctex_node_box_visible_h(node);
    const float y  = synctex_node_box_visible_v(node);

    GotoLocation({page, x, y});
}
#endif

void
DocumentView::showNotice(const QString &message, float duration,
                         MessageLog::Level level) noexcept
{
    if (auto *lektra = qobject_cast<Lektra *>(window()))
        lektra->showMessage(message, duration, level);
    else
        MessageLog::instance().add(level, message);
}

void
DocumentView::FileProperties() noexcept
{
    const auto props = m_model->properties();
    if (props.empty())
    {
        showNotice(tr("No metadata properties available for this file."), 4.0f);
        return;
    }
    PropertiesWidget *propsWidget = new PropertiesWidget(this);
    propsWidget->setProperties(props);
    propsWidget->exec();
}

bool
DocumentView::SaveFile() noexcept
{
    if (!m_is_modified)
        return true;
    if (!m_model->supports_save() || !canSaveNow())
        return false;

    if (m_config.behavior.save_mode != Config::Behavior::SaveMode::Overwrite
        && !m_save_redirected)
    {
        const NewFileSave result = saveToNewFile();
        if (result != NewFileSave::Original)
            return result == NewFileSave::Saved;
    }

    return saveInPlace();
}

// Save into the open file itself
bool
DocumentView::saveInPlace() noexcept
{
    if (!m_is_modified)
        return true;
    if (!canSaveNow()) // a reload may have started while a dialog was open
        return false;

#ifndef NDEBUG
    qDebug() << "DocumentView::saveInPlace(): Saving file with unsaved changes.";
#endif

    stopPendingRenders();

    if (m_model->SaveChanges())
    {
        {
            invalidateVisiblePagesCache();
            renderPages();
        }

        m_model->undoStack()->setClean();
        noteOwnSave();

        // The file was rewritten (redactions), so the open document is stale
        if (m_model->takeReloadAfterSave())
            reloadFile();

#ifndef NDEBUG
        qDebug() << "DocumentView::saveInPlace(): Save successful";
#endif
#ifdef WITH_LUA
        dispatchLuaEvent(DispatchType::OnFileSaved);
#endif
        return true;
    }

    QMessageBox::critical(
        this, tr("Saving failed"),
        tr("Could not save the current file. Try 'Save As' instead."));
    return false;
}

// Save into a new file (behavior.save_mode), and follow it.
DocumentView::NewFileSave
DocumentView::saveToNewFile() noexcept
{
    const QFileInfo info(filePath());
    const QString suggestion
        = info.absoluteDir().filePath(info.completeBaseName() + "_annotated."
                                      + info.suffix());

    QString target;
    if (m_config.behavior.save_mode == Config::Behavior::SaveMode::Suffix
        && !QFileInfo::exists(suggestion))
        target = suggestion;
    else
        target = QFileDialog::getSaveFileName(this, tr("Save as"), suggestion);

    if (target.isEmpty())
        return NewFileSave::Cancelled;

    if (QFileInfo(target).absoluteFilePath() == info.absoluteFilePath())
        return NewFileSave::Original;

    return saveAndFollow(target) ? NewFileSave::Saved : NewFileSave::Cancelled;
}

// Save into `target` and go on with it: the open document becomes that file,
// so the original is not written to, now or by later saves.
bool
DocumentView::saveAndFollow(const QString &target) noexcept
{
    if (!canSaveNow())
        return false;

    stopPendingRenders();

    // Redactions renumber the objects, so the undo steps no longer match
    const bool redacted = m_model->isRedacted();

    if (!m_model->SaveAs(target))
    {
        QMessageBox::critical(this, tr("Saving failed"),
                              tr("Could not save to %1.").arg(target));
        invalidateVisiblePagesCache();
        renderPages();
        return false;
    }

    m_model->setFilePath(QFileInfo(target).canonicalFilePath());
    m_save_redirected = true;

    if (redacted)
        m_model->undoStack()->clear();
    m_model->undoStack()->setClean();

    watchFile();

    // Read the saved file, which is what the view is now
    noteOwnSave();
    reloadFile();

    emit fileNameChanged(fileName());
#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnFileSaved);
#endif
    return true;
}

bool
DocumentView::SaveAsFile(const QString &path) noexcept
{
    if (!m_model->supports_save())
        return false;

    // The open file, maybe by another name (a symbolic link)
    const auto isOpenFile = [this](const QFileInfo &file)
    { return file.exists() && file == QFileInfo(filePath()); };

    QString target = path;
    if (target.isEmpty())
    {
        // A document from stdin is in a temporary file, which is no place to
        // suggest
        target = QFileDialog::getSaveFileName(
            this, tr("Save as"),
            StdinFile::isStdinFile(filePath()) ? QDir::homePath()
                                               : filePath());
        if (target.isEmpty())
            return false;
    }
    else
    {
        if (target == QLatin1String("~") || target.startsWith("~/"))
            target = QDir::homePath() + target.mid(1);
        target = QDir::cleanPath(QFileInfo(target).absoluteFilePath());

        const QFileInfo file(target);
        if (file.isDir())
        {
            QMessageBox::critical(this, tr("Saving failed"),
                                  tr("%1 is a folder.").arg(target));
            return false;
        }
        if (!file.absoluteDir().exists())
        {
            QMessageBox::critical(
                this, tr("Saving failed"),
                tr("The folder %1 does not exist.").arg(file.absolutePath()));
            return false;
        }
        // The dialog asks this itself
        if (file.exists() && !isOpenFile(file)
            && QMessageBox::question(
                   this, tr("Save as"),
                   tr("%1 already exists. Do you want to replace it?")
                       .arg(target),
                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                   != QMessageBox::Yes)
            return false;
    }

    return isOpenFile(QFileInfo(target)) ? saveInPlace()
                                         : saveAndFollow(target);
}

// Permanently remove what is under the redaction marks
void
DocumentView::ApplyRedactions() noexcept
{
    if (!m_model || !m_model->supports_save())
        return;

    const int marks = m_model->redactionCount();
    if (marks <= 0)
    {
        showNotice(
            tr("There are no redaction marks. Mark areas with the redact "
               "mode first."),
            4.0f);
        return;
    }

    const bool toNewFile = m_config.annotations.redact.save_to_new_file;
    QMessageBox box(
        QMessageBox::Warning, tr("Apply redactions"),
        tr("This permanently removes the text, images and drawings under %n "
           "redaction mark(s).",
           nullptr, marks),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setInformativeText(
        toNewFile
            ? tr("It cannot be undone. The original file is not changed: you "
                 "will be asked where to save the redacted copy.")
            : tr("It cannot be undone once the file is saved. Until then, "
                 "closing without saving (or reloading) brings the original "
                 "back."));
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;

    stopPendingRenders();
    const int applied = m_model->applyRedactions();
    if (applied < 0)
    {
        QMessageBox::critical(
            this, tr("Apply redactions"),
            tr("Redacting failed. Do not save this file; reload it from "
               "disk."));
        invalidateVisiblePagesCache();
        renderPages();
        return;
    }

    // The old undo steps refer to marks that are gone, and applying cannot be
    // undone. Keep the document modified so that it is not closed unsaved
    // without asking.
    m_model->undoStack()->clear();
    m_model->undoStack()->resetClean();
    invalidateVisiblePagesCache();
    renderPages();

    if (!toNewFile)
        return;

    const QFileInfo info(filePath());
    const QString suggestion
        = info.absoluteDir().filePath(info.completeBaseName() + "_redacted."
                                      + info.suffix());
    for (;;)
    {
        const QString filename = QFileDialog::getSaveFileName(
            this, tr("Save redacted copy"), suggestion);

        if (filename.isEmpty())
        {
            QMessageBox::information(
                this, tr("Apply redactions"),
                tr("The redactions are applied but not saved. Use Save As to "
                   "keep a redacted copy, or close without saving to get the "
                   "original back."));
            return;
        }

        if (QFileInfo(filename).absoluteFilePath() == info.absoluteFilePath())
        {
            QMessageBox::warning(
                this, tr("Apply redactions"),
                tr("Choose a different file than the original."));
            continue;
        }

        if (!canSaveNow())
            return;

        if (!m_model->SaveAs(filename))
        {
            QMessageBox::critical(this, tr("Saving as failed"),
                                  tr("Could not save the redacted copy."));
            return;
        }
#ifdef WITH_LUA
        dispatchLuaEvent(DispatchType::OnFileSaved);
#endif
        return;
    }
}

void
DocumentView::CloseFile() noexcept
{
    stopGifPlayback();

    // Disconnect watcher before cancelling to prevent handleOpenFileFinished
    // firing for the old future
    m_open_future_watcher.cancel();
    m_probing = false;
    m_after_page_count.clear();
    stopSpinner(); // it may still have been loading

    // A reload still waiting for the old file must not hit the next one
    m_reload_pending = false;
    ++m_reload_generation;
    m_reload_running = false;
    m_reload_again   = false;
    m_own_save_size  = -1;
#ifdef WITH_SYNCTEX
    ++m_synctex_generation;
#endif

    // The undo steps belong to this file. Cleared while still connected, so
    // the view stops being modified too.
    m_model->undoStack()->clear();
    m_model->undoStack()->setClean();
    setModified(false);

    stopPendingRenders();
    clearDocumentItems();
    resetConnections();
    m_model->close();
    m_layout_anchor = {};
    m_trim_boxes.clear();
    m_new_trim_boxes.clear();
    m_search_waiting = false;
    m_caret_waiting  = false;
    m_caret_waiting_motion = nullptr;
    m_caret_text_page      = {};
    setSearchBusy(false); // a search going on was cancelled
    clearSearchHits();
    m_search_term.clear();
    m_search_quiet      = false;
    m_typed_search      = {};
    m_search_from_typed = false;
    if (m_current_search_hit_item) // thumbnails have none
        m_current_search_hit_item->setPath(QPainterPath());
    emit searchClearRequested();
    m_awaiting_first_render = false;
    m_save_redirected       = false;

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnFileClose);
#endif
}

// Re-paginate a reflowable document (EPUB/FB2/MOBI) at the given font
// size (layout_em, in points), saving the current reading position as a
// fraction so handleDocumentRelayouted() can restore roughly the same
// place once the new pagination is live. Only called explicitly, from
// ReflowFontSizeIncrease()/Decrease() — not wired to resize or
// document-open, so a document's pagination never changes underneath the
// user without them asking for it. Deliberately keeps the page box size
// (width/height) exactly as it currently is — Model::layoutWidthPts()/
// layoutHeightPts() — so changing text size never also changes the page
// size; only em varies.
void
DocumentView::applyReflow(float em) noexcept
{
    if (!m_model || !m_model->supports_reflow())
        return;

    if (waitForPageCount([this, em] { applyReflow(em); }))
        return;

    const int pageCount = m_model->numPages();
    m_relayout_saved_fraction
        = pageCount > 0 ? double(m_pageno) / double(pageCount) : 0.0;

    m_model->relayoutForViewport(m_model->layoutWidthPts(),
                                 m_model->layoutHeightPts(), em);
}

// Applies the [reflow] options (font, size, line spacing). At open it does
// nothing unless something differs from MuPDF's defaults, so documents are
// only re-paginated when the user asked for a style.
void
DocumentView::applyReflowStyle(bool atOpen) noexcept
{
    if (!m_model || !m_model->supports_reflow())
        return;

    const auto &e = m_config.reflow;
    if (atOpen && qFuzzyCompare(e.font_size, kReflowFontSizeDefault))
        return;

    m_reflow_em
        = std::clamp(e.font_size, kReflowFontSizeMin, kReflowFontSizeMax);

    // Font and line spacing are applied while MuPDF loads the text, so
    // changing them on an open document means loading it again.
    const QString key = QString("%1|%2").arg(e.font_family).arg(e.line_spacing);
    if (!atOpen && key != m_reflow_style_key)
    {
        m_model->setReflowStyle(e.font_family, e.line_spacing);
        m_reflow_style_key = key;
        reloadFile();
        return;
    }

    applyReflow(m_reflow_em);
}

void
DocumentView::ReflowFontSizeIncrease() noexcept
{
    if (!m_model || !m_model->supports_reflow())
        return;

    m_reflow_em = std::clamp(m_reflow_em + kReflowFontSizeStep,
                             kReflowFontSizeMin, kReflowFontSizeMax);
    applyReflow(m_reflow_em);
}

void
DocumentView::ReflowFontSizeDecrease() noexcept
{
    if (!m_model || !m_model->supports_reflow())
        return;

    m_reflow_em = std::clamp(m_reflow_em - kReflowFontSizeStep,
                             kReflowFontSizeMin, kReflowFontSizeMax);
    applyReflow(m_reflow_em);
}

void
DocumentView::ReflowFontSizeReset() noexcept
{
    if (!m_model || !m_model->supports_reflow())
        return;

    m_reflow_em = std::clamp(m_config.reflow.font_size, kReflowFontSizeMin,
                             kReflowFontSizeMax);
    applyReflow(m_reflow_em);
}

void
DocumentView::handleDocumentRelayouted() noexcept
{
    const int newPageCount = m_model->numPages();
    m_trim_boxes.clear(); // the text is on other pages now
    m_new_trim_boxes.clear();
    emit totalPageCountChanged(newPageCount);

    const int targetPage
        = newPageCount > 0
              ? qBound(0, qRound(m_relayout_saved_fraction * newPageCount),
                       newPageCount - 1)
              : 0;

    m_vscroll->blockSignals(true);
    m_hscroll->blockSignals(true);

    clearDocumentItems();
    invalidateVisiblePagesCache();
    cachePageStride();
    updateSceneRect();

    m_vscroll->blockSignals(false);
    m_hscroll->blockSignals(false);

    m_pageno = -1; // force GotoPage to actually move under the new layout
    GotoPage(targetPage);
    renderPages();
}

void
DocumentView::setModified(bool modified) noexcept
{
    if (!m_model->supports_save())
        return;

    if (m_is_modified == modified)
        return;

    m_is_modified = modified;
    QString fileName;
    if (m_global.statusbar.component.filename.full_path)
        fileName = filePath();
    else
        fileName = this->fileName();
    if (modified)
        fileName.append("*");

    emit statusbarNameChanged(fileName);
    emit modifiedChanged(modified);

#ifndef NDEBUG
    qDebug() << "DocumentView::setModified(): Setting modified state to"
             << modified;
#endif
}

bool
DocumentView::EncryptDocument() noexcept
{
    if (!m_model->supports_encryption())
        return false;

    // Asked for twice: the file is replaced, so a typo would lock it for good
    QString password;
    QString prompt = tr("Enter password:");
    while (true)
    {
        bool ok  = false;
        password = QInputDialog::getText(this, tr("Encrypt Document"), prompt,
                                         QLineEdit::Password, QString(), &ok);
        if (!ok || password.isEmpty())
            return false;
        if (password.toUtf8().size() > Model::MAX_PASSWORD_BYTES)
        {
            QMessageBox::warning(this, tr("Encrypt Document"),
                                 tr("The password is too long."));
            return false;
        }

        const QString repeated = QInputDialog::getText(
            this, tr("Encrypt Document"), tr("Enter the password again:"),
            QLineEdit::Password, QString(), &ok);
        if (!ok)
            return false;
        if (repeated == password)
            break;
        prompt = tr("The passwords did not match. Enter password:");
    }

    if (!canSaveNow())
        return false;

    Model::EncryptInfo encryptInfo;
    encryptInfo.user_password = password;
    stopPendingRenders();
    return finishEncryptionChange(m_model->encrypt(encryptInfo));
}

// The file was written with other encryption, or could not be.
bool
DocumentView::finishEncryptionChange(bool saved) noexcept
{
    if (!saved)
    {
        invalidateVisiblePagesCache();
        renderPages();
        QMessageBox::critical(this, tr("Saving failed"),
                              tr("Could not change the encryption of the file. "
                                 "It was left as it was."));
        return false;
    }

    noteOwnSave();
    (void)m_model->takeReloadAfterSave(); // reloaded in any case
    reloadFile();
#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnFileSaved);
#endif
    return true;
}

bool
DocumentView::DecryptDocument() noexcept
{
    if (!m_model->supports_decryption())
        return false;

    if (m_model->needsPassword())
    {
        bool ok;
        QString password;
        QString prompt = tr("Enter password:");

        while (true)
        {
            password = QInputDialog::getText(
                this, tr("Decrypt Document"), prompt,
                QLineEdit::Password, QString(), &ok);
            if (!ok)
                return false;

            if (m_model->authenticate(password))
            {
                if (!canSaveNow())
                    return false;
                stopPendingRenders();
                return finishEncryptionChange(m_model->decrypt());
            }
            prompt = tr("Wrong password. Enter password:");
        }
    }
    return true;
}

void
DocumentView::setAutoReload(bool state) noexcept
{
    m_auto_reload = state;
    if (m_auto_reload)
    {
        if (!m_file_watcher)
            m_file_watcher = new QFileSystemWatcher(this);

        watchFile();

        connect(m_file_watcher, &QFileSystemWatcher::fileChanged, this,
                &DocumentView::onFileReloadRequested, Qt::UniqueConnection);
        connect(m_file_watcher, &QFileSystemWatcher::directoryChanged, this,
                &DocumentView::onFolderChanged, Qt::UniqueConnection);
    }
    else
    {
        if (m_file_watcher)
        {
            m_file_watcher->disconnect(this);
            m_file_watcher->deleteLater();
            m_file_watcher = nullptr;
        }
    }
}

// Watches the open file, and its folder: a file that is deleted is no longer
// watched itself, and only the folder tells when it is there again.
void
DocumentView::watchFile() noexcept
{
    if (!m_file_watcher)
        return;

    const QStringList watched
        = m_file_watcher->files() + m_file_watcher->directories();
    if (!watched.isEmpty())
        m_file_watcher->removePaths(watched);

    m_file_gone        = false;
    const QString path = m_model->filePath();
    if (path.isEmpty())
        return;
    if (QFileInfo::exists(path))
        m_file_watcher->addPath(path);
    m_file_watcher->addPath(QFileInfo(path).absolutePath());
}

// Something in the folder of the file changed. That only matters if the file
// was gone and is back; other changes of it are reported for the file itself.
void
DocumentView::onFolderChanged() noexcept
{
    const QString path = m_model->filePath();
    if (path.isEmpty() || m_reload_pending || !m_file_watcher)
        return;

    if ((m_file_gone || !m_file_watcher->files().contains(path))
        && QFileInfo::exists(path))
        onFileReloadRequested(path);
}

// Slot to handle file change notifications for auto-reload
void
DocumentView::onFileReloadRequested(const QString &path) noexcept
{
    if (path != m_model->filePath())
        return;

    // Let it finish first: a file that keeps changing would never be shown
    if (m_reload_running)
    {
        m_reload_again = true;
        return;
    }

    if (m_reload_pending)
        return;

    m_reload_pending            = true;
    ++m_reload_generation;
    m_reload_automatic          = true;
    m_last_reload_observed_size = -1;
    tryReloadLater(0);
}

void
DocumentView::reloadFile() noexcept
{
    if (waitForPageCount([this] { reloadFile(); }))
        return;

    const QString path = m_model->filePath();
    if (path.isEmpty())
        return;

    // Nobody is expected to be writing the file, so its size counts as stable
    // once the async stat returns it (handled in handleReloadStat).
    m_reload_pending            = true;
    ++m_reload_generation;
    m_reload_automatic          = false;
    m_last_reload_observed_size = -1;
    tryReloadLater(0);
}

// Remember the file as we just saved it
void
DocumentView::noteOwnSave() noexcept
{
    // What a reload is reading is out of date now
    m_model->cancelReload();
    m_reload_running = false;

    const QFileInfo file(m_model->filePath());
    m_own_save_size     = file.size();
    m_own_save_time     = file.lastModified();
    m_own_save_reloaded = false;
}

bool
DocumentView::isOwnSave(const ReloadFileInfo &file) const noexcept
{
    return m_own_save_size >= 0 && file.size == m_own_save_size
           && file.lastModified == m_own_save_time;
}

// Try to reload the document. While the file is being written, wait and try
// again. If it stays missing or empty, stop: the file watcher starts this again
// once there is something to read.
// We compare the file size across two consecutive attempts to detect when the
// write has stabilised — a single non-zero size reading is not enough because
// tools like latexmk first truncate the file to 0 bytes and then write to it.
void
DocumentView::tryReloadLater(int attempt) noexcept
{
    const QString filepath   = m_model->filePath();
    const quint64 generation = m_reload_generation;
    const QPointer<DocumentView> self(this);

    (void)QtConcurrent::run([self, filepath, attempt, generation]()
    {
        const QFileInfo fi(filepath);
        ReloadFileInfo info;
        info.exists       = fi.exists();
        info.size         = info.exists ? fi.size() : 0;
        info.lastModified = info.exists ? fi.lastModified() : QDateTime();
        info.fileName     = fi.fileName();

        if (!self)
            return;

        QMetaObject::invokeMethod(
            self, [self, attempt, generation, info = std::move(info)]()
            {
                if (self)
                    self->handleReloadStat(attempt, generation, info);
            },
            Qt::QueuedConnection);
    });
}

void
DocumentView::handleReloadStat(int attempt, quint64 generation,
                               const ReloadFileInfo &info) noexcept
{
    if (!m_reload_pending || generation != m_reload_generation)
        return;

    const QString filepath = m_model->filePath();

    // If the file was replaced, the old one is still what is watched. Done
    // before looking at the size, so that no change goes unnoticed in between.
    m_file_gone = !info.exists;
    if (m_file_watcher && !m_file_gone)
    {
        m_file_watcher->removePath(filepath);
        m_file_watcher->addPath(filepath);
    }

    const qint64 currentSize = info.exists ? info.size : 0;

    if (attempt > 15 && currentSize <= 0) // ~15 * 100ms = 1.5s
    {
        m_reload_pending = false;

        if (!m_reload_automatic) // asked for, so say that it failed
        {
            QMessageBox::warning(
                this, tr("Reload failed"),
                info.exists
                    ? tr("Could not reload the document.")
                    : tr("The file was moved, renamed or deleted:\n%1")
                          .arg(filepath));
            return;
        }

        // It may be in a tab that is not even shown, and a program that is
        // still building the file is nothing to interrupt the user for.
        if (auto *lektra = qobject_cast<Lektra *>(window()))
            lektra->showMessage(
                (info.exists ? tr("%1 is empty. It is reloaded once it is "
                                  "written.")
                             : tr("%1 is gone. It is reloaded once it is "
                                  "back."))
                    .arg(info.fileName),
                4.0f, MessageLog::Level::Warning);
        return;
    }

    // For a manual reload on the first check, no program is expected to be
    // writing the file, so a non-empty file counts as stable immediately.
    const bool stable
        = currentSize > 0
          && (currentSize == m_last_reload_observed_size
              || (!m_reload_automatic && attempt == 0));
    m_last_reload_observed_size = currentSize;

    if (!stable)
    {
        QTimer::singleShot(100, this, [this, attempt, generation]()
        {
            if (m_reload_pending && generation == m_reload_generation)
                tryReloadLater(attempt + 1);
        });
        return;
    }

    m_reload_pending = false;

    // The change was our own save. What is open has all of it, and reading the
    // file again only makes the next save incremental: not worth losing an edit
    // made since, or asking for a password.
    const bool ownSave = isOwnSave(info);
    if (ownSave && m_reload_automatic)
    {
        const bool passwordMissing
            = m_model->needsPassword()
              && (!m_config.behavior.cache_password
                  || m_model->m_cached_password.isEmpty());
        if (m_own_save_reloaded || m_is_modified || passwordMissing)
            return;
    }

    startReload(ownSave);
}

void
DocumentView::startReload(bool ownSave) noexcept
{
    m_reload_running = true;
    m_reload_own     = ownSave;
    m_reload_again   = false;

    // After our own save the file is what is open, so an edit made while it is
    // read is worth more than reading it. Otherwise the file wins.
    m_model->reloadAsync([this, ownSave, wasModified = m_is_modified]()
    { return !ownSave || wasModified || !m_is_modified; });
}

void
DocumentView::handleReloadFinished(bool reloaded) noexcept
{
    m_reload_running = false;

    // Later, once this one is done
    if (std::exchange(m_reload_again, false))
        QMetaObject::invokeMethod(this, [this, path = m_model->filePath()]()
        {
            if (m_auto_reload)
                onFileReloadRequested(path);
        }, Qt::QueuedConnection);

    if (!reloaded)
        return;

    if (m_reload_own)
        m_own_save_reloaded = true;

    // Unsaved edits are not in what was read, so there is nothing left to save
    // or undo. (After a save without new edits, the undo steps still match.)
    if (m_is_modified)
    {
        m_model->undoStack()->clear();
        m_model->undoStack()->setClean();
        setModified(false);
    }

    m_search_waiting = false;
    m_caret_waiting  = false;
    m_caret_waiting_motion = nullptr;
    m_caret_text_page      = {};

    if (m_model->isImage())
    {
        renderImage();
        startGifPlayback(); // of the new file, if it is an animation
    }
    else
    {
#ifdef WITH_SYNCTEX
        initSynctex();
#endif
        clearDocumentItems();
        cachePageStride();
        updateSceneRect();
        invalidateVisiblePagesCache();
        renderPages();
        emit totalPageCountChanged(m_model->m_page_count);
    }
    repeatSearch();

#ifdef WITH_LUA
    dispatchLuaEvent(DispatchType::OnFileReloaded);
#endif
}

// While a file changed by another program is read, what is open is out of date:
// saving it would overwrite that change, or damage the file.
bool
DocumentView::canSaveNow() noexcept
{
    if (!m_reload_running || m_reload_own)
        return true;

    if (auto *lektra = qobject_cast<Lektra *>(window()))
        lektra->showMessage(tr("%1 is being reloaded and was not saved")
                                .arg(fileName()),
                            4.0f, MessageLog::Level::Warning);
    return false;
}

void
DocumentView::handle_password_required() noexcept
{
    // The first open attempt ended without a document, which is not a failure:
    // the open goes on in submitPassword().
    m_open_future_watcher.disconnect(this);
    stopSpinner();

    bool ok                = false;
    const QString password = QInputDialog::getText(
        this, tr("Password Required"), tr("Enter password:"),
        QLineEdit::Password, {}, &ok);

    if (!ok)
    {
        // user cancelled → abort open cleanly
        m_pending_page = -1;
        m_model->cancelOpen();
        CloseFile();
        return;
    }

    // fire-and-forget; result comes via signals
    connect(m_model, &Model::openFileFinished, this,
            &DocumentView::handleOpenFileFinished,
            static_cast<Qt::ConnectionType>(Qt::UniqueConnection
                                            | Qt::SingleShotConnection));
    startSpinner();
    m_model->submitPassword(password);
}

void
DocumentView::handle_wrong_password() noexcept
{
    QMessageBox::warning(this, tr("Incorrect Password"),
                         tr("The password you entered is incorrect."));

    handle_password_required();
}

void
DocumentView::localConfigChanged(const QString &section) noexcept
{
    const bool first = m_pending_config_sections.isEmpty();
    m_pending_config_sections.insert(section);
    // Batch: several option writes in one Lua chunk or one event-loop tick
    // cost a single apply (and at most one re-render).
    if (first)
        QTimer::singleShot(0, this, &DocumentView::applyLocalConfigChanges);
}

Config
DocumentView::freshLocalConfig() const noexcept
{
    Config fresh = m_global;
    if (!m_thumbnail_mode && m_global.filetype_overrides
        && !m_override_type.empty())
    {
        const auto it = m_global.filetype_overrides->find(m_override_type);
        if (it != m_global.filetype_overrides->end())
            it->second(fresh);
    }
    return fresh;
}

void
DocumentView::applyFiletypeOverrides(const Model::FileProbe &file) noexcept
{
    if (m_thumbnail_mode || !m_global.filetype_overrides)
        return;

    const std::string type
        = Model::fileTypeName(file.type, file.path)
              .toLower()
              .toStdString();
    if (type == m_override_type)
        return;

    // Switching file type in a view that already took another type's
    // overrides: start again from the defaults.
    if (!m_override_type.empty())
        *m_local_config = m_global;
    m_override_type = type;

    const auto it = m_global.filetype_overrides->find(type);
    if (it == m_global.filetype_overrides->end())
        return;

    it->second(*m_local_config);
    for (const char *section :
         {"page", "behavior", "rendering", "scrollbars", "selection", "search",
          "jump_marker", "annotations", "links", "layout"})
        localConfigChanged(section);
}

// Pushes changed options into the objects that copied them at construction.
// Options that are read on use (zoom step, link hint keys, ...) need nothing.
void
DocumentView::applyLocalConfigChanges() noexcept
{
    const QSet<QString> sections = std::exchange(m_pending_config_sections, {});
    if (sections.isEmpty())
        return;

    bool rerender = false;
    bool relayout = false;

    if (sections.contains("page"))
    {
        m_model->setBackgroundColor(m_config.page.bg);
        m_model->setForegroundColor(m_config.page.fg);
        rerender = true;
    }

    if (sections.contains("behavior"))
    {
        m_vscroll->setSmooth(m_config.behavior.smooth_scroll);
        m_hscroll->setSmooth(m_config.behavior.smooth_scroll);
        m_gview->updateTouchScrolling();
        m_model->setInvertColor(m_config.behavior.invert_mode);
        m_model->setCacheCapacity(m_config.behavior.cache_pages);
        m_model->setTextCacheCapacity(m_config.behavior.text_cache_size);
        m_model->setStextPageCacheCapacity(
            m_config.behavior.stext_page_cache_size);
        m_model->undoStack()->setUndoLimit(m_config.behavior.undo_limit);
        rerender = true;
    }

    if (sections.contains("reflow"))
        applyReflowStyle(false);

    if (sections.contains("rendering"))
    {
        if (m_model)
            m_model->applyAntialiasing();
        updateCheckerboard();
        updateMinimap();
        m_gview->viewport()->update();
        m_gview->setRenderHint(QPainter::Antialiasing,
                               m_config.rendering.antialiasing.enabled);
        m_gview->setRenderHint(QPainter::SmoothPixmapTransform,
                               m_config.rendering.smooth_pixmap_transform);
        m_gview->setRenderHint(QPainter::TextAntialiasing,
                               m_config.rendering.text_antialiasing);
        rerender = true;
    }

    if (sections.contains("scrollbars"))
    {
        m_vscroll->setSize(m_config.scrollbars.size);
        m_hscroll->setSize(m_config.scrollbars.size);
        m_gview->setScrollbarSize(m_config.scrollbars.size);
        m_gview->setScrollbarIdleTimeout(m_config.scrollbars.hide_timeout
                                         * 1000);
        m_gview->setVerticalScrollbarEnabled(m_config.scrollbars.vertical);
        m_gview->setHorizontalScrollbarEnabled(m_config.scrollbars.horizontal);
        m_gview->setScrollbarsOnlyWithHits(m_config.scrollbars.only_with_hits);
        m_gview->setAutoHideScrollbars(m_config.scrollbars.auto_hide);
    }

    if (sections.contains("selection"))
    {
        m_gview->setSelectionDragThreshold(m_config.selection.drag_threshold);
        m_model->setSelectionColor(rgbaToQColor(m_config.selection.color));
        if (m_selection_path_item)
            m_selection_path_item->setBrush(
                QBrush(rgbaToQColor(m_config.selection.color)));
    }

    if (sections.contains("search") && m_current_search_hit_item)
        m_current_search_hit_item->setBrush(
            rgbaToQColor(m_config.search.index_color));

    if (sections.contains("jump_marker") && m_jump_marker)
    {
        m_jump_marker->setColor(rgbaToQColor(m_config.jump_marker.color));
        m_jump_marker->setFadeDuration(m_config.jump_marker.fade_duration);
    }

    if (sections.contains("annotations"))
    {
        m_model->setAnnotRectColor(
            rgbaToQColor(m_config.annotations.rect.color).toRgb());
        m_model->setHighlightColor(
            rgbaToQColor(m_config.annotations.highlight.color));
    }

    if (sections.contains("links"))
    {
        m_model->setLinkBoundary(m_config.links.boundary);
        m_model->setDetectUrlLinks(m_config.links.detect_urls);
        m_model->setUrlLinkRegex(m_config.links.url_regex);
        rerender = true;
    }

    bool regotoPage = false;
    if (sections.contains("layout"))
    {
        m_auto_resize = m_config.layout.auto_resize;
        if (m_spacing != m_config.layout.spacing)
        {
            m_spacing = m_config.layout.spacing;
            relayout  = true;
        }
        const int columns = std::clamp(m_config.layout.grid_columns, 1, 32);
        if (columns != m_grid_columns)
        {
            m_grid_columns = columns;
            if (m_layout_mode == LayoutMode::GRID)
            {
                // pages change rows: the pages and the layout start over
                clearDocumentItems();
                invalidateVisiblePagesCache();
                relayout    = true;
                regotoPage  = true;
            }
        }
    }

    if (relayout && !m_model->isImage())
    {
        cachePageStride();
        updateSceneRect();
        repositionPages();
        rerender = true;
    }

    if (rerender)
    {
        m_model->invalidatePageCaches();
        m_page_render_keys.clear();
        if (m_model->isImage())
            renderImage();
        else
            renderPages();
    }

    if (regotoPage && m_model->numPages() > 0)
        GotoPage(std::clamp(m_pageno, 0, m_model->numPages() - 1));

    m_gview->viewport()->update();
}

void
DocumentView::handleReloadRequested(int pageno) noexcept
{
    if (pageno == -1)
        return;

#ifndef NDEBUG
    qDebug() << "DocumentView::handleReloadRequested(): Reload requested for "
             << "page:" << pageno;
#endif
    ++m_page_revisions[pageno]; // its backdrop is out of date
    requestPageRender(pageno, true);
}

void
DocumentView::handleReloadPasswordRequired() noexcept
{
    const QString msg
        = m_config.behavior.cache_password
              ? tr("Auto-reload failed: the document is password-protected "
                   "and the cached password no longer works.")
              : tr("Auto-reload failed: the document is password-protected. "
                   "Enable \"cache_password\" in the config to allow "
                   "automatic re-authentication on reload.");
    QMessageBox::warning(this, tr("Auto-reload failed"), msg);
}

void
DocumentView::setPortal(DocumentView *portal) noexcept
{
    m_portal_view = portal;
    portal->set_source(this);
    portal->m_gview->setPortal(true);
}

void
DocumentView::clearPortal() noexcept
{
    if (m_portal_view)
    {
        m_portal_view->clear_source();
        m_portal_view->m_gview->setPortal(false);
        m_portal_view = nullptr;
    }

    // TODO: Maybe notify views that the portal was cleared
}

void
DocumentView::setDPR(float dpr) noexcept
{
    m_model->setDPR(dpr);
    renderPages();
}

void
DocumentView::updateDPR(float dpr) noexcept
{
    if (m_model->DPR() == dpr)
        return;

    m_model->setDPR(dpr);
    if (!m_model->success())
        return; // nothing drawn yet

    if (isVisible())
        renderPages();
    else
        m_dpr_outdated = true;
}

bool
DocumentView::detachToWindow(bool confirm) noexcept
{
    auto *lektra = qobject_cast<Lektra *>(window());
    if (!lektra || !m_container || m_container->getViewCount() < 2
        || filePath().isEmpty())
        return false;

    // The file is opened again from disk, so ask before that
    if (confirm && !lektra->confirmClose({this}))
        return false;

    if (!lektra->startNewWindow(filePath(), pageNo() + 1))
        return false;

    // closeView() deletes the view later, so it is fine to call it on `this`
    m_container->closeView(this);
    return true;
}

bool
DocumentView::detachToTab(bool confirm) noexcept
{
    auto *lektra = qobject_cast<Lektra *>(window());
    if (!lektra || !m_container || m_container->getViewCount() < 2
        || filePath().isEmpty())
        return false;

    if (confirm && !lektra->confirmClose({this}))
        return false;

    const int page = pageNo();
    lektra->OpenFileInNewTab(filePath(), [page](void *ptr)
    {
        if (auto *doc = static_cast<Lektra *>(ptr)->currentDocument())
            doc->GotoPage(page);
    });
    m_container->closeView(this);
    return true;
}

#ifdef WITH_LUA

void
DocumentView::dispatchLuaEvent(DispatchType type, void *arg) noexcept
{
    // Most events carry just the view; the rest bring their own payload
    void *payload = arg ? arg : this;

    // Copy so a callback can unregister itself without invalidating iteration
    const auto callbacks = m_lua_event_dispatcher[type];
    for (const auto &callback : callbacks)
        callback.invoker(this, payload);

    // Also forward to the global lektra.event.register/once(...) listener
    // list, not just this view's own view:register(...) listeners. Every
    // event routed through here previously only ever reached the latter —
    // a script with no view handle yet (e.g. init.lua, which runs before
    // any document is open) had no way to observe any of these events.
    // Centralised here rather than at each of the ~12 call sites so a
    // future new event routed through dispatchLuaEvent can't silently
    // reintroduce the same gap.
    if (auto *lektra = qobject_cast<Lektra *>(window()))
        lektra->dispatchLuaEvent(type, payload);
}
#endif
#ifdef WITH_LUA

void
DocumentView::removeEventListener(DispatchType type, int handle) noexcept
{
    auto &listeners = m_lua_event_dispatcher[type];
    listeners.erase(std::remove_if(listeners.begin(), listeners.end(),
                                   [handle](const ViewEventCallback &cb)
    { return cb.ref == handle; }),
                    listeners.end());
}
#endif
#ifdef WITH_LUA

void
DocumentView::removeContextMenuListener(ContextMenuType type,
                                        int handle) noexcept
{
    auto &listeners = m_lua_context_menu_dispatcher[type];
    listeners.erase(std::remove_if(listeners.begin(), listeners.end(),
                                   [handle](const MenuCallback &cb)
    { return cb.ref == handle; }),
                    listeners.end());
}
#endif
#ifdef WITH_LUA

void
DocumentView::applyLuaContextMenu(ContextMenuType type, QMenu *menu) noexcept
{
    if (!menu)
        return;

    auto &listeners = m_lua_context_menu_dispatcher[type];
    if (listeners.empty())
        return;

    QPointer<QMenu> guardedMenu(menu);
    std::vector<int> handlesToRemove;

    for (const auto &cb : listeners)
    {
        if (!guardedMenu)
            break;
        cb.invoker(this, guardedMenu.data());
        if (cb.is_once)
            handlesToRemove.push_back(cb.ref);
    }

    if (!handlesToRemove.empty())
    {
        for (const int handle : handlesToRemove)
            removeContextMenuListener(type, handle);
    }
}
#endif
