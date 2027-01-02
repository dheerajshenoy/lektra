#include "GraphicsView.hpp"

#include "Annotation.hpp"
#include "Config.hpp"
#include "GraphicsImageItem.hpp"
#include "PageShadow.hpp"
#include "utils.hpp"

#include <QApplication>
#include <QDir>
#include <QDrag>
#include <QGraphicsItem>
#include <QGuiApplication>
#include <QLineF>
#include <QMenu>
#include <QMimeData>
#include <QNativeGestureEvent>
#include <QOpenGLContext>
#include <QOpenGLWidget>
#include <QScroller>
#include <QTemporaryFile>
#include <QUrl>
#include <QtMath>
#include <algorithm>
#include <qsurfaceformat.h>
#include <utility>

GraphicsView::GraphicsView(const Config &config, QWidget *parent)
    : QGraphicsView(parent), m_config(config)
{
    setMouseTracking(true);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setAcceptDrops(false);
    setContentsMargins(0, 0, 0, 0);

    setRenderHint(QPainter::Antialiasing,
                  m_config.rendering.antialiasing.enabled);
    setRenderHint(QPainter::SmoothPixmapTransform,
                  m_config.rendering.smooth_pixmap_transform);
    setRenderHint(QPainter::TextAntialiasing,
                  m_config.rendering.text_antialiasing);

    // Overlay scrollbars - no reserved space
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_scrollbar_hide_timer.setSingleShot(true);
    connect(&m_scrollbar_hide_timer, &QTimer::timeout, this, [this]()
    {
        if (!m_autoHide)
            return;
        // Don't hide while actively dragging a scrollbar
        if (m_activeScrollbar)
        {
            m_scrollbar_hide_timer.start();
            return;
        }
        // Don't hide if any mouse button is pressed (fast scrolling protection)
        if (QGuiApplication::mouseButtons() != Qt::NoButton)
        {
            m_scrollbar_hide_timer.start();
            return;
        }
        // Don't hide if mouse is over a scrollbar
        if (scrollbarAt(mapFromGlobal(QCursor::pos())))
        {
            m_scrollbar_hide_timer.start();
            return;
        }
        hideScrollbars();
    });

    bindScrollbarActivity(verticalScrollBar(), horizontalScrollBar());

    // Enable gesture events on the viewport (important for QGraphicsView)
    viewport()->setAttribute(Qt::WA_AcceptTouchEvents, true);

    // Qt gesture framework (often touchscreens; sometimes trackpads depending
    // on platform/plugin)
    grabGesture(Qt::PinchGesture);
    grabGesture(Qt::SwipeGesture);

    if (!m_rubberBand)
        m_rubberBand = new QRubberBand(QRubberBand::Rectangle, this);
    m_rubberBand->hide();

    if (m_config.behavior.auto_scroll)
    {
        m_autoscroll_timer.setInterval(16);
        connect(&m_autoscroll_timer, &QTimer::timeout, this,
                &GraphicsView::applyAutoScroll);
    }

    applyBackend();
    updateTouchScrolling();
}

void
GraphicsView::bindScrollbarActivity(QScrollBar *vertical,
                                    QScrollBar *horizontal) noexcept
{
    // When the range of a scrollbar changes (zooming, a new layout...) Qt
    // shows or hides it by itself, queued, without knowing that these are
    // overlays that are placed by updateScrollbars(): a bar that is turned off
    // in the config would show up in the top left corner. This runs right
    // after that (same receiver, so in order) and puts things right again.
    constexpr auto queuedUnique
        = Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection);

    if (vertical)
    {
        connect(vertical, &QScrollBar::valueChanged, this,
                &GraphicsView::onScrollbarActivity, Qt::UniqueConnection);
        connect(vertical, &QScrollBar::rangeChanged, this,
                &GraphicsView::updateScrollbars, queuedUnique);
    }
    if (horizontal)
    {
        connect(horizontal, &QScrollBar::valueChanged, this,
                &GraphicsView::onScrollbarActivity, Qt::UniqueConnection);
        connect(horizontal, &QScrollBar::rangeChanged, this,
                &GraphicsView::updateScrollbars, queuedUnique);
    }
}

void
GraphicsView::onScrollbarActivity() noexcept
{
    showScrollbars();
    restartHideTimer();
}

void
GraphicsView::clearRubberBand() noexcept
{
    if (!m_rubberBand)
        return;
    m_rubberBand->hide();
    const QRect old = std::exchange(m_rect, QRect());
    if (isShapeDragMode() && !old.isEmpty())
        updateShapeArea(old);
}

bool
GraphicsView::isDrawingShape() const noexcept
{
    return (isShapeDragMode() && !m_rect.isEmpty())
           || (m_mode == Mode::AnnotPolygon && !m_polygon_points.isEmpty());
}

bool
GraphicsView::cancelShape() noexcept
{
    if (!isDrawingShape())
        return false;
    if (m_mode == Mode::AnnotPolygon)
    {
        cancelPolygon();
        return true;
    }
    m_selecting = false; // the release of the button draws nothing
    m_dragging  = false;
    clearRubberBand();
    return true;
}

GraphicsView::ShapeStyle
GraphicsView::shapeStyle() const
{
    ShapeStyle style
        = m_shape_style ? m_shape_style(m_mode) : ShapeStyle{Qt::black, 1.0};
    style.line_width *= std::abs(transform().m11());
    return style;
}

// Repaints `area` of the viewport and the lines around it.
void
GraphicsView::updateShapeArea(const QRect &area)
{
    // At least the dots at the corners of a polygon
    const int margin = qCeil(std::max(shapeStyle().line_width, 4.0)) + 2;
    viewport()->update(area.adjusted(-margin, -margin, margin, margin));
}

// The shape that is being drawn, as it will look on the page.
void
GraphicsView::drawShapePreview(QPainter &painter) const
{
    const ShapeStyle style = shapeStyle();
    const qreal width      = style.line_width;
    const bool filled      = width <= 0.0;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(filled ? QBrush(style.color) : QBrush(Qt::NoBrush));
    painter.setPen(filled ? QPen(Qt::NoPen)
                          : QPen(style.color, width, Qt::SolidLine, Qt::FlatCap,
                                 Qt::MiterJoin));

    if (m_mode == Mode::AnnotPolygon)
    {
        QPolygon line;
        for (const QPointF &p : m_polygon_points)
            line << mapFromScene(p);
        const QPolygon corners = line;
        line << m_polygon_cursor;

        // Round joins: a sharp corner must not reach out of the repainted area
        QPen pen = painter.pen();
        pen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawPolyline(line);

        painter.setPen(Qt::NoPen);
        painter.setBrush(style.color);
        for (const QPoint &p : corners)
            painter.drawEllipse(p, 3, 3);
    }
    else
    {
        // The line of the annotation is inside of its rectangle
        const qreal inset = width / 2.0;
        QRectF rect(m_rect);
        rect.adjust(inset, inset, -inset, -inset);
        rect.setWidth(std::max(rect.width(), 1.0));
        rect.setHeight(std::max(rect.height(), 1.0));
        if (m_mode == Mode::AnnotEllipse)
            painter.drawEllipse(rect);
        else
            painter.drawRect(rect);
    }
    painter.restore();
}

bool
GraphicsView::isTextMarkupMode() const noexcept
{
    return m_mode == Mode::TextHighlight || m_mode == Mode::TextUnderline
           || m_mode == Mode::TextSquiggly || m_mode == Mode::TextStrikeOut;
}

bool
GraphicsView::isShapeDragMode() const noexcept
{
    return m_mode == Mode::AnnotRect || m_mode == Mode::AnnotEllipse
           || m_mode == Mode::AnnotNote || m_mode == Mode::AnnotRedact;
}

bool
GraphicsView::isPlacingMode() const noexcept
{
    return m_mode == Mode::RegionSelection || m_mode == Mode::AnnotPolygon
           || m_mode == Mode::AnnotPopup || isShapeDragMode();
}

void
GraphicsView::addPolygonPoint(const QPointF &scenePos) noexcept
{
    // A click on the first corner closes the polygon.
    if (m_polygon_points.size() >= 3)
    {
        const QPoint first = mapFromScene(m_polygon_points.first());
        const QPoint here  = mapFromScene(scenePos);
        if ((first - here).manhattanLength() <= 10)
        {
            finishPolygon();
            return;
        }
    }

    m_polygon_points.push_back(scenePos);
    m_polygon_cursor = mapFromScene(scenePos);
    viewport()->update();
}

void
GraphicsView::finishPolygon() noexcept
{
    const QVector<QPointF> points = m_polygon_points;
    cancelPolygon();
    if (points.size() >= 3)
        emit annotPolygonRequested(points);
}

void
GraphicsView::cancelPolygon() noexcept
{
    m_polygon_points.clear();
    viewport()->update();
}

void
GraphicsView::updateCursorForMode() noexcept
{
#ifndef NDEBUG
    qDebug() << "GraphicsView::updateCursorForMode(): Updating cursor for "
             << "mode:" << static_cast<int>(m_mode);
#endif
    if (isPlacingMode())
        setCursor(Qt::CrossCursor);
    else if (isTextMarkupMode()
             || (m_selecting && m_mode == Mode::TextSelection))
        setCursor(Qt::IBeamCursor);
    else
        unsetCursor();
}

// Qt sets the cursor of a link on the viewport, and when the pointer leaves it
// again, the one from before. That may belong to a mode that has ended since.
void
GraphicsView::dropStaleCursor() noexcept
{
    if (m_panning || m_mode == Mode::AnnotSelect
        || !viewport()->testAttribute(Qt::WA_SetCursor))
        return;

    // Links cannot be clicked while placing something
    const Qt::CursorShape shape = viewport()->cursor().shape();
    if (isPlacingMode() || shape == Qt::ArrowCursor || shape == Qt::CrossCursor
        || shape == Qt::IBeamCursor)
        viewport()->unsetCursor();
}

void
GraphicsView::setMode(Mode mode) noexcept
{
    m_selecting = false;

    if (m_annot_manip)
    {
        m_annot_manip = false;
        emit annotManipCancelled();
    }
    viewport()->unsetCursor();

    switch (m_mode)
    {
        case Mode::RegionSelection:
        case Mode::AnnotRect:
        case Mode::AnnotRedact:
        case Mode::AnnotEllipse:
        case Mode::AnnotNote:
            clearRubberBand();
            break;

        case Mode::AnnotPolygon:
            cancelPolygon();
            break;

        case Mode::TextSelection:
        case Mode::TextHighlight:
        case Mode::TextUnderline:
        case Mode::TextSquiggly:
        case Mode::TextStrikeOut:
            emit textSelectionDeletionRequested();
            break;

        case Mode::AnnotSelect:
            emit annotSelectClearRequested();
            break;

        case Mode::VisualLine:
            break;

        default:
            break;
    }

    const bool changed = m_mode != mode;
    m_mode             = mode;
    updateCursorForMode();
    updateTouchScrolling();
    if (changed)
        emit modeChanged(mode);
}

void
GraphicsView::updateTouchScrolling() noexcept
{
    QWidget *vp   = viewport();
    const bool on = m_config.behavior.kinetic_scroll
                    && (m_mode == Mode::None || m_mode == Mode::TextSelection
                        || m_mode == Mode::VisualLine);
    if (on == m_touch_scroll)
        return;
    m_touch_scroll = on;

    if (!on)
    {
        QScroller::scroller(vp)->stop();
        QScroller::ungrabGesture(vp);
        return;
    }

    QScroller::grabGesture(vp, QScroller::TouchGesture);
    QScroller *scroller      = QScroller::scroller(vp);
    QScrollerProperties prop = scroller->scrollerProperties();
    for (const auto metric : {QScrollerProperties::VerticalOvershootPolicy,
                              QScrollerProperties::HorizontalOvershootPolicy})
        prop.setScrollMetric(metric, QVariant::fromValue(
                                         QScrollerProperties::OvershootAlwaysOff));
    scroller->setScrollerProperties(prop);
}

void
GraphicsView::mousePressEvent(QMouseEvent *event)
{
    // Scrollbar
    // TODO: Sometimes the contents are overlay by the scrollbar (e.g., when
    // zoomed in) and texts becomes unclickable.
    if (QScrollBar *bar = scrollbarAt(event->pos()))
    {
        if (event->button() == Qt::LeftButton)
        {
            m_activeScrollbar = bar;
            m_scrollbar_hide_timer.stop();
            forwardMouseEvent(bar, event);
        }
        return;
    }

    // Drag-image-out: works in the normal reading modes only.
    // RegionSelection/AnnotRect/AnnotSelect have their own deliberate
    // drag meaning (the user switched into that mode for it), so leave
    // those alone. itemAt() is a cheap early-out for clicks that don't land
    // on any page content (gutters, background) before asking the model.
    if (event->button() == Qt::LeftButton && m_imageDragProvider
        && m_config.behavior.drag_image_out
        && (m_mode == Mode::None || m_mode == Mode::TextSelection
            || isTextMarkupMode())
        && itemAt(event->pos()))
    {
        const QImage img = m_imageDragProvider(mapToScene(event->pos()));
        if (!img.isNull())
        {
            m_pendingDragImage    = img;
            m_pendingDragStartPos = event->pos();
            event->accept();
            return;
        }
    }

    // Necessary to check mode before button, otherwise right-click context menu
    // won’t work

    if (m_mode == Mode::None)
    {
        QGraphicsView::mousePressEvent(event);
        return;
    }

    const MouseAction action
        = resolveMouseAction(event->button(), event->modifiers());

    if (action == MouseAction::Pan)
    {
        m_panning    = true;
        m_lastPanPos = event->pos();
        viewport()->setCursor(Qt::ClosedHandCursor);

        event->accept();
        return;
    }

    const QPointF scenePos = mapToScene(event->pos());

#ifdef WITH_SYNCTEX
    // --- SynctexJump (only valid in TextSelection mode) ---
    if (action == MouseAction::SynctexJump && m_mode == Mode::TextSelection)
    {
        if (!m_config.synctex.enabled)
            return; // bound, but disabled in config, so ignore

        emit synctexJumpRequested(scenePos);
        m_ignore_next_release = true;
        event->accept();
        return;
    }
#endif

    // --- Link actions (TextSelection / TextHighlight / TextUnderline modes) ---
    // Checked before the generic non-left-button early return so that middle
    // click (and other explicit link actions) are caught even when the button
    // has no configured MouseAction binding.
    if (m_mode == Mode::TextSelection || isTextMarkupMode())
    {
        if (QGraphicsItem *item = itemAt(event->pos()))
        {
            if (item->data(0).toString() == "link")
            {
                if (action == MouseAction::Portal)
                    emit linkCtrlClickRequested(scenePos);
                else if (action == MouseAction::Preview)
                    emit linkPreviewRequested(scenePos);
                else if (event->button() == Qt::MiddleButton)
                    emit linkMiddleClickRequested(scenePos);
                else
                    QGraphicsView::mousePressEvent(event);
                event->accept();
                return;
            }
        }
    }

    // Unbound button — let the base class handle it (e.g. right-click context
    // menu).
    if (action == MouseAction::None && event->button() != Qt::LeftButton)
    {
        QGraphicsView::mousePressEvent(event);
        return;
    }

    // --- Select action dispatched per mode ---
    switch (m_mode)
    {
        case Mode::TextSelection:
        {
            // Multi-click tracking
            const bool timerOk
                = m_clickTimer.isValid()
                  && m_clickTimer.elapsed() < MULTI_CLICK_INTERVAL;
            const QPointF d    = event->pos() - m_lastClickPos;
            const double dist2 = d.x() * d.x() + d.y() * d.y();
            m_clickCount       = (timerOk
                                  && dist2 < CLICK_DISTANCE_THRESHOLD
                                                 * CLICK_DISTANCE_THRESHOLD)
                                     ? qMin(m_clickCount + 1, 4)
                                     : 1;
            m_lastClickPos     = event->pos();
            m_clickTimer.restart();
            emit clickRequested(m_clickCount, scenePos);

            [[fallthrough]];
        }

        case Mode::TextHighlight:
        case Mode::TextUnderline:
        case Mode::TextSquiggly:
        case Mode::TextStrikeOut:
        {
            m_selecting       = true;
            m_mousePressPos   = scenePos;
            m_selection_start = scenePos;
            m_lastMovePos     = event->pos();
            m_start           = event->pos();
            updateCursorForMode();
            event->accept();
            return;
        }

        case Mode::VisualLine:
        {
            emit clickRequested(1, scenePos);
            event->accept();
            return;
        }

        case Mode::AnnotPopup:
        {
            emit annotPopupRequested(scenePos);
            event->accept();
            return;
        }

        case Mode::AnnotPolygon:
            // Only the Select action adds a corner (the same one that starts
            // a drag in the other annotation modes).
            addPolygonPoint(scenePos);
            event->accept();
            return;

        case Mode::AnnotSelect:
            if (event->button() == Qt::LeftButton && m_annotGrab
                && m_annotGrab(scenePos))
            {
                m_annot_manip = true;
                event->accept();
                return;
            }
            [[fallthrough]];

        case Mode::RegionSelection:
        case Mode::AnnotRect:
        case Mode::AnnotRedact:
        case Mode::AnnotEllipse:
        case Mode::AnnotNote:
            m_start     = event->pos();
            m_rect      = QRect();
            m_dragging  = false;
            m_selecting = true;
            if (!isShapeDragMode()) // those draw the shape itself
            {
                m_rubberBand->setGeometry(QRect(m_start, QSize()));
                m_rubberBand->show();
            }
            event->accept();
            return;

        default:
            break;
    }

    QGraphicsView::mousePressEvent(event);
}

void
GraphicsView::mouseMoveEvent(QMouseEvent *event)
{
    // Forward to active scrollbar if dragging
    if (m_panning)
    {
        const QPoint delta = event->pos() - m_lastPanPos;
        m_lastPanPos       = event->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value()
                                        - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
        return;
    }

    if (m_activeScrollbar)
    {
        forwardMouseEvent(m_activeScrollbar, event);
        return;
    }

    if (!m_pendingDragImage.isNull())
    {
        if ((event->pos() - m_pendingDragStartPos).manhattanLength()
            > m_drag_threshold)
            startImageDrag();
        event->accept();
        return;
    }

    if (m_mode == Mode::None)
    {
        QGraphicsView::mouseMoveEvent(event);
        return;
    }

    if (m_annot_manip)
    {
        emit annotManipMoved(mapToScene(event->pos()),
                             event->modifiers() & Qt::ShiftModifier);
        event->accept();
        return;
    }

    if (m_mode == Mode::AnnotSelect && !m_selecting && m_annotCursor)
    {
        const Qt::CursorShape shape = m_annotCursor(mapToScene(event->pos()));
        if (shape == Qt::ArrowCursor)
            viewport()->unsetCursor();
        else
            viewport()->setCursor(shape);
    }

    // If we are selecting text/highlight, throttle signals
    if ((m_mode == Mode::TextSelection || isTextMarkupMode())
        && m_selecting)
    {
        // After a double/triple click the word/line is already selected: a
        // slight movement of the hand must not replace it with a character
        // range, only a real drag may.
        if (m_mode == Mode::TextSelection && m_clickCount >= 2
            && (event->pos() - m_start).manhattanLength()
                   <= CLICK_DISTANCE_THRESHOLD)
        {
            event->accept();
            return;
        }

        m_last_mouse_pos     = event->pos();
        bool isAutoScrolling = false;
        if (m_config.behavior.auto_scroll)
            isAutoScrolling = updateAutoScroll(event->pos());

        if (!isAutoScrolling
            && (event->pos() - m_lastMovePos).manhattanLength()
                   < MOVE_EMIT_THRESHOLD_PX)
        {
            event->accept();
            return;
        }

        m_lastMovePos = event->pos();

        const QRect vpRect = viewport()->rect();
        const int clampedX
            = std::clamp(event->pos().x(), 0, vpRect.width() - 1);
        const int clampedY
            = std::clamp(event->pos().y(), 0, vpRect.height() - 1);
        const QPointF scenePos = mapToScene(QPoint(clampedX, clampedY));

        if (m_mode == Mode::TextSelection || isTextMarkupMode())
            emit textSelectionRequested(m_selection_start, scenePos);

        event->accept();
        return;
    }

    // Rubber band modes: no mapToScene needed during drag
    // m_selecting is only set when a bound Select action started the drag,
    // so no need to re-check the button here.
    if ((m_mode == Mode::AnnotSelect || m_mode == Mode::RegionSelection
         || isShapeDragMode())
        && m_selecting)
    {
        if (!m_dragging
            && (event->pos() - m_start).manhattanLength() > m_drag_threshold)
        {
            m_dragging = true;
        }

        if (m_dragging)
        {
            const QRect old = m_rect;
            m_rect          = QRect(m_start, event->pos()).normalized();
            if (isShapeDragMode())
                updateShapeArea(old.united(m_rect));
            else
                m_rubberBand->setGeometry(m_rect);
        }

        event->accept();
        return;
    }

    // The line from the last corner of a polygon to the pointer
    if (m_mode == Mode::AnnotPolygon && !m_polygon_points.isEmpty())
    {
        const QPoint old  = std::exchange(m_polygon_cursor, event->pos());
        const QPoint last = mapFromScene(m_polygon_points.last());
        updateShapeArea(QRect(last, old).normalized().united(
            QRect(last, m_polygon_cursor).normalized()));
    }

    QGraphicsView::mouseMoveEvent(event);
}

// Qt delivers the second press of a double click as a double-click event
// instead of a press, so without this the click count would lag behind (a
// double click would count as one click, a triple click as two).
void
GraphicsView::mouseDoubleClickEvent(QMouseEvent *event)
{
    // The first click of the double click already added its corner.
    if (m_mode == Mode::AnnotPolygon && event->button() == Qt::LeftButton)
    {
        finishPolygon();
        event->accept();
        return;
    }

    // Double click on an annotation: edit it.
    if (event->button() == Qt::LeftButton
        && (m_mode == Mode::None || m_mode == Mode::TextSelection))
    {
        for (QGraphicsItem *item = itemAt(event->pos()); item;
             item                = item->parentItem())
        {
            // No RTTI: annotations tag themselves.
            if (item->data(0).toString() == "annotation")
            {
                emit annotEditRequested(static_cast<Annotation *>(item));
                event->accept();
                return;
            }
        }
    }

    mousePressEvent(event);
}

void
GraphicsView::mouseReleaseEvent(QMouseEvent *event)
{
    // A pending image drag that never crossed the threshold was just a
    // plain click — discard it instead of starting a selection retroactively.
    if (!m_pendingDragImage.isNull())
    {
        m_pendingDragImage = QImage();
        event->accept();
        return;
    }

    if (m_annot_manip && event->button() == Qt::LeftButton)
    {
        m_annot_manip = false;
        emit annotManipFinished(mapToScene(event->pos()));
        event->accept();
        return;
    }

    if (m_panning
        && resolveMouseAction(event->button(), event->modifiers())
               == MouseAction::Pan)
    {
        m_panning = false;
        viewport()->unsetCursor();
        event->accept();
        return;
    }

    if (m_activeScrollbar)
    {
        forwardMouseEvent(m_activeScrollbar, event);
        m_activeScrollbar = nullptr;
        restartHideTimer();
        return;
    }

    // Handle Ignored Release (e.g., after context menu)
    if (m_ignore_next_release)
    {
        m_ignore_next_release = false;
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }

    if (m_mode == Mode::None || !m_selecting)
    {
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }

    // Reset state BEFORE emitting signals to prevent recursive triggers
    m_selecting      = false;
    bool wasDragging = m_dragging;
    m_dragging       = false;
    stopAutoScroll();
    event->accept();

    const QPointF scenePos = mapToScene(event->pos());
    // Use viewport (screen) coordinates for text-selection drag detection so
    // that the threshold stays consistent regardless of zoom level.
    const int dist         = (event->pos() - m_start).manhattanLength();
    const bool isDrag      = dist > m_drag_threshold;

    if (m_mode == Mode::TextSelection || isTextMarkupMode())
    {
        updateCursorForMode();

        if (m_mode == Mode::TextSelection)
        {
            if (isDrag && m_selection_start != scenePos)
                emit textSelectionRequested(m_selection_start, scenePos);
            emit textSelectionFinished();
        }
        else // Mode::TextHighlight or Mode::TextUnderline
        {
            // Don't gate on isDrag: the handler checks hasTextSelection()
            // internally, so a click with no movement produces no annotation.
            // Gating on isDrag causes highlights to fail for short
            // adjacent-line selections whose screen distance falls below the
            // threshold.
            emit textSelectionRequested(m_selection_start, scenePos);
            emit textSelectionFinished();
            if (m_mode == Mode::TextUnderline)
                emit textUnderlineRequested(m_selection_start, scenePos);
            else if (m_mode == Mode::TextSquiggly)
                emit textSquigglyRequested(m_selection_start, scenePos);
            else if (m_mode == Mode::TextStrikeOut)
                emit textStrikeOutRequested(m_selection_start, scenePos);
            else
                emit textHighlightRequested(m_selection_start, scenePos);
        }
        return;
    }

    if (m_mode == Mode::RegionSelection || isShapeDragMode()
        || m_mode == Mode::AnnotSelect)
    {
        const QRectF sceneRect  = mapToScene(m_rect).boundingRect();
        const bool hasSelection = wasDragging && !sceneRect.isEmpty();

        // Fix: Always clear rubber band if we aren't specifically keeping a
        // region selection visible
        if (m_mode != Mode::RegionSelection || !hasSelection)
            clearRubberBand();

        if (m_mode == Mode::AnnotSelect)
        {
            if (!wasDragging)
                emit annotSelectRequested(scenePos); // Single click selection
            else if (hasSelection)
                emit annotSelectRequested(sceneRect); // Area selection
        }
        else if (hasSelection)
        {
            if (m_mode == Mode::RegionSelection)
                emit regionSelectRequested(sceneRect);
            else if (m_mode == Mode::AnnotRect)
                emit annotRectRequested(sceneRect);
            else if (m_mode == Mode::AnnotRedact)
                emit annotRedactRequested(sceneRect);
            else if (m_mode == Mode::AnnotEllipse)
                emit annotEllipseRequested(sceneRect);
            else if (m_mode == Mode::AnnotNote)
                emit annotNoteRequested(sceneRect);
        }

        return;
    }

    QGraphicsView::mouseReleaseEvent(event);
}

void
GraphicsView::wheelEvent(QWheelEvent *event)
{
    // Ctrl + Wheel for zooming (mouse wheel)
    if (Qt::KeyboardModifiers(Qt::ControlModifier) & event->modifiers())
    {
        const QPointF anchorScenePos = mapToScene(event->position().toPoint());

        // Touchpad sends small pixelDelta/angleDelta values, a mouse wheel
        // sends whole notches (multiples of 120). Some mice also report a
        // pixelDelta, so check for notches first.
        const int angle  = event->angleDelta().y();
        const bool notch = angle != 0 && angle % 120 == 0;
        float factor     = 1.0f;
        if (!notch && !event->pixelDelta().isNull())
        {
            // Touchpad: smooth zoom based on pixel delta
            factor = 1.0f + event->pixelDelta().y() * 0.001f;
        }
        else
        {
            // Mouse wheel: use zoom factor from config as a multiplier
            // angleDelta is typically 120 per wheel notch
            const float steps = event->angleDelta().y() / 120.0f;
            factor            = std::pow(m_config.zoom.factor, steps);
        }

        emit zoomRequested(factor, anchorScenePos);
        event->accept();
        return;
    }
    QGraphicsView::wheelEvent(event);
}

void
GraphicsView::contextMenuEvent(QContextMenuEvent *event)
{
    // Let annotations and links show their own context menu instead of the
    // generic one.
    for (QGraphicsItem *item = itemAt(event->pos()); item;
         item                = item->parentItem())
    {
        if (item->type() == Annotation::Type_
            || item->data(0).toString() == QLatin1String("link"))
        {
            QGraphicsView::contextMenuEvent(event);
            return;
        }
    }

    bool handled = false;
    emit contextMenuRequested(event->globalPos(), &handled);
    if (handled)
    {
        event->accept();
        return;
    }

    QGraphicsView::contextMenuEvent(event);
}

void
GraphicsView::setAutoHideScrollbars(bool enabled)
{
    m_autoHide = enabled;
    if (enabled)
    {
        hideScrollbars();
        m_scrollbar_hide_timer.start();
    }
    else
    {
        m_scrollbar_hide_timer.stop();
        showScrollbars();
    }
}

bool
GraphicsView::viewportEvent(QEvent *event)
{
    // Also without a mouse move, e.g. when the view is resized
    if (event->type() == QEvent::CursorChange)
        dropStaleCursor();

    if (m_autoHide)
    {
        switch (event->type())
        {
            case QEvent::Wheel:
            case QEvent::MouseMove:
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonRelease:
            case QEvent::KeyPress:
            case QEvent::KeyRelease:
            case QEvent::TouchBegin:
            case QEvent::TouchUpdate:
            case QEvent::TouchEnd:
            case QEvent::NativeGesture:
            case QEvent::Gesture:
            case QEvent::GestureOverride:
            case QEvent::ScrollPrepare:
            case QEvent::Scroll:
                showScrollbars();
                restartHideTimer();
                break;
            default:
                break;
        }
    }

    if (event->type() == QEvent::ScrollPrepare)
    {
        // A finger on a scroll bar drags that
        const auto *prepare = static_cast<QScrollPrepareEvent *>(event);
        if (scrollbarAt(prepare->startPos().toPoint()))
        {
            event->ignore();
            return true;
        }
        m_touch_scroll_pos
            = {horizontalScrollBar()->value(), verticalScrollBar()->value()};
    }

    if (event->type() == QEvent::Scroll)
    {
        m_tap_possible = false;
        m_touch_scroll_clock.start();

        // Something else moved the view (a page jump, a key, a zoom): leave it
        // there instead of pulling it back.
        const auto pos = [this] {
            return QPoint(horizontalScrollBar()->value(),
                          verticalScrollBar()->value());
        };
        if (pos() != m_touch_scroll_pos)
        {
            QScroller::scroller(viewport())->stop();
            return true;
        }
        const bool handled = QGraphicsView::viewportEvent(event);
        m_touch_scroll_pos = pos();
        return handled;
    }

    if ((event->type() == QEvent::TouchBegin
         || event->type() == QEvent::TouchUpdate
         || event->type() == QEvent::TouchEnd
         || event->type() == QEvent::TouchCancel)
        && handleTouchScroll(static_cast<QTouchEvent *>(event)))
        return true;

    if (event->type() == QEvent::NativeGesture)
        return handleTouchpadGesture(static_cast<QNativeGestureEvent *>(event));

    return QGraphicsView::viewportEvent(event);
}

bool
GraphicsView::handleTouchScroll(QTouchEvent *event)
{
    if (!m_touch_scroll || event->points().isEmpty())
        return false;

    const QPointF pos = event->points().constFirst().position();

    if (event->type() == QEvent::TouchBegin)
    {
        if (scrollbarAt(pos.toPoint()))
            return false;
        // A touch that stops a flick is not a tap
        m_tap_possible = !m_touch_scroll_clock.isValid()
                         || m_touch_scroll_clock.elapsed() > 100;
        m_tap_pos      = pos;
    }

    if (event->points().size() > 1
        || (pos - m_tap_pos).manhattanLength()
               > QApplication::startDragDistance())
        m_tap_possible = false;

    if (event->type() == QEvent::TouchEnd && m_tap_possible)
        sendTap(event->modifiers());
    if (event->type() == QEvent::TouchEnd
        || event->type() == QEvent::TouchCancel)
        m_tap_possible = false;

    // Accepted, so that Qt does not turn the drag into one of the mouse, which
    // would select text.
    event->accept();
    return true;
}

void
GraphicsView::sendTap(Qt::KeyboardModifiers mods)
{
    const bool isDouble
        = m_last_tap_clock.isValid()
          && m_last_tap_clock.elapsed() < QApplication::doubleClickInterval()
          && (m_tap_pos - m_last_tap_pos).manhattanLength()
                 < QApplication::startDragDistance() * 2;
    if (isDouble)
        m_last_tap_clock.invalidate();
    else
        m_last_tap_clock.start();
    m_last_tap_pos = m_tap_pos;

    QPointer<QWidget> vp = viewport();
    const QPointF pos    = m_tap_pos;
    const QPointF global = vp->mapToGlobal(pos);
    const auto send      = [&](QEvent::Type type, Qt::MouseButton button,
                          Qt::MouseButtons buttons)
    {
        if (!vp) // a tap can close the document
            return;
        QMouseEvent e(type, pos, global, button, buttons, mods);
        QCoreApplication::sendEvent(vp, &e);
    };
    send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
    send(isDouble ? QEvent::MouseButtonDblClick : QEvent::MouseButtonPress,
         Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
}

void
GraphicsView::enterEvent(QEnterEvent *event)
{
    QGraphicsView::enterEvent(event);
    if (m_autoHide)
    {
        showScrollbars();
        restartHideTimer();
    }
}

void
GraphicsView::leaveEvent(QEvent *event)
{
    QGraphicsView::leaveEvent(event);
    if (m_autoHide)
        restartHideTimer();
}

void
GraphicsView::updateScrollbars()
{
    QScrollBar *vbar = verticalScrollBar();
    QScrollBar *hbar = horizontalScrollBar();

    // layoutScrollbars() below bails out (leaving whatever geometry the
    // scrollbar widgets last had — the Qt default top-left corner if they've
    // never been positioned yet) when the viewport has no real size. Don't
    // let a scrollbar become visible in that state, or it flashes at (0,0)
    // until the next resize repositions it.
    QWidget *vp              = viewport();
    const bool validViewport = vp && vp->width() > 0 && vp->height() > 0;

    const bool vNeeded = vbar && vbar->maximum() > vbar->minimum();
    const bool hNeeded = hbar && hbar->maximum() > hbar->minimum();
    const bool showV
        = validViewport && m_scrollbarsVisible && m_vbarEnabled && vNeeded
          && barsAllowed();
    const bool showH
        = validViewport && m_scrollbarsVisible && m_hbarEnabled && hNeeded
          && barsAllowed();

    if (vbar)
        vbar->setVisible(showV);
    if (hbar)
        hbar->setVisible(showH);

    if (showV || showH)
        layoutScrollbars();
}

void
GraphicsView::layoutScrollbars()
{
    QWidget *vp = viewport();
    if (!vp || vp->width() <= 0 || vp->height() <= 0)
        return;

    const int w      = vp->width();
    const int h      = vp->height();
    QScrollBar *vbar = verticalScrollBar();
    QScrollBar *hbar = horizontalScrollBar();
    const bool showV = vbar->isVisible();
    const bool showH = hbar->isVisible();

    // Position scrollbars as overlays on the viewport
    // Don't change parent - let Qt manage the scrollbar internally
    if (showV)
    {
        const int bottom
            = showH ? m_scrollbarSize + SCROLLBAR_MARGIN : SCROLLBAR_MARGIN;
        // Position relative to viewport
        vbar->setGeometry(w - m_scrollbarSize - SCROLLBAR_MARGIN,
                          SCROLLBAR_MARGIN, m_scrollbarSize,
                          h - SCROLLBAR_MARGIN - bottom);
        vbar->raise();
    }
    if (showH)
    {
        const int right
            = showV ? m_scrollbarSize + SCROLLBAR_MARGIN : SCROLLBAR_MARGIN;
        // Position relative to viewport
        hbar->setGeometry(SCROLLBAR_MARGIN,
                          h - m_scrollbarSize - SCROLLBAR_MARGIN,
                          w - SCROLLBAR_MARGIN - right, m_scrollbarSize);
        hbar->raise();
    }
}

void
GraphicsView::startImageDrag() noexcept
{
    const QImage img   = m_pendingDragImage;
    m_pendingDragImage = QImage();

    if (img.isNull())
        return;

    auto *mime = new QMimeData();
    mime->setImageData(img);

    // Also write a real file and offer it as a URL — apps that only accept
    // file drops (most file managers, some chat clients) need this; raw
    // image/png mime data alone isn't enough for those. Left behind in the
    // temp dir rather than deleted immediately after exec() returns, since
    // the drop target may read it asynchronously.
    auto *tmp = new QTemporaryFile(
        QDir::temp().filePath(QStringLiteral("lektra-image-XXXXXX.png")), this);
    tmp->setAutoRemove(false);
    if (tmp->open())
    {
        img.save(tmp, "PNG");
        tmp->close();
        mime->setUrls({QUrl::fromLocalFile(tmp->fileName())});
    }
    tmp->deleteLater();

    auto *drag = new QDrag(this);
    drag->setMimeData(mime);

    const QPixmap thumb = QPixmap::fromImage(
        img.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    drag->setPixmap(thumb);
    drag->setHotSpot(thumb.rect().center());

    drag->exec(Qt::CopyAction);
}

void
GraphicsView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    // (also hides the bars that Qt shows again after a resize)
    updateScrollbars();
    if (m_scrollbarsVisible)
        layoutScrollbars();
    emit viewChanged();
}

void
GraphicsView::scrollContentsBy(int dx, int dy)
{
    QGraphicsView::scrollContentsBy(dx, dy);

    // Scrolling moves the pixels of the shape, but not the pointer it ends at
    if (isDrawingShape())
        viewport()->update();
    if (m_scrollbarsVisible)
        layoutScrollbars();
    emit viewChanged();
}

bool
GraphicsView::updateAutoScroll(const QPoint &pos) noexcept
{
    const QRect vpRect = viewport()->rect();
    if (vpRect.isEmpty())
    {
        stopAutoScroll();
        return false;
    }

    constexpr int edge     = 32;
    constexpr int maxSpeed = 30;

    auto speedFor = [maxSpeed](int dist)
    {
        return std::clamp(dist, 1, maxSpeed);
    };

    int dx = 0;
    int dy = 0;

    if (pos.x() < edge)
        dx = -speedFor(edge - pos.x());
    else if (pos.x() > vpRect.width() - 1 - edge)
        dx = speedFor(pos.x() - (vpRect.width() - 1 - edge));

    if (pos.y() < edge)
        dy = -speedFor(edge - pos.y());
    else if (pos.y() > vpRect.height() - 1 - edge)
        dy = speedFor(pos.y() - (vpRect.height() - 1 - edge));

    m_autoscroll_dx = dx;
    m_autoscroll_dy = dy;

    if (dx != 0 || dy != 0)
    {
        if (!m_autoscroll_timer.isActive())
            m_autoscroll_timer.start();
        return true;
    }

    stopAutoScroll();
    return false;
}

void
GraphicsView::applyAutoScroll() noexcept
{
    if (!m_selecting
        || (m_mode != Mode::TextSelection && !isTextMarkupMode()))
    {
        stopAutoScroll();
        return;
    }

    if (m_autoscroll_dx != 0)
    {
        auto *bar = horizontalScrollBar();
        if (bar)
            bar->setValue(bar->value() + m_autoscroll_dx);
    }

    if (m_autoscroll_dy != 0)
    {
        auto *bar = verticalScrollBar();
        if (bar)
            bar->setValue(bar->value() + m_autoscroll_dy);
    }

    const QRect vpRect = viewport()->rect();
    if (vpRect.isEmpty())
        return;

    const int clampedX
        = std::clamp(m_last_mouse_pos.x(), 0, vpRect.width() - 1);
    const int clampedY
        = std::clamp(m_last_mouse_pos.y(), 0, vpRect.height() - 1);
    const QPointF scenePos = mapToScene(QPoint(clampedX, clampedY));
    emit textSelectionRequested(m_selection_start, scenePos);
}

void
GraphicsView::stopAutoScroll() noexcept
{
    m_autoscroll_dx = 0;
    m_autoscroll_dy = 0;
    if (m_autoscroll_timer.isActive())
        m_autoscroll_timer.stop();
}

QScrollBar *
GraphicsView::scrollbarAt(const QPoint &pos) const noexcept
{
    QScrollBar *vbar = verticalScrollBar();
    if (vbar && vbar->isVisible() && vbar->geometry().contains(pos))
        return vbar;
    QScrollBar *hbar = horizontalScrollBar();
    if (hbar && hbar->isVisible() && hbar->geometry().contains(pos))
        return hbar;
    return nullptr;
}

void
GraphicsView::forwardMouseEvent(QScrollBar *bar, QMouseEvent *event)
{
    QMouseEvent e(event->type(), bar->mapFromParent(event->pos()),
                  event->globalPosition(), event->button(), event->buttons(),
                  event->modifiers());
    QApplication::sendEvent(bar, &e);
    event->accept();
}

void
GraphicsView::drawBackground(QPainter *painter, const QRectF & /*rect*/)
{
    // Fill the full viewport in scene coordinates so the gutter (the space
    // around pages) always shows the configured background colour.  Qt only
    // calls drawBackground() for dirty regions; if we relied on the brush
    // mechanism the gutter would never be repainted by item-change events and
    // would show the system palette colour instead.
    const QColor bg = rgbaToQColor(m_config.window.bg);
    painter->fillRect(mapToScene(viewport()->rect()).boundingRect(),
                      bg.alpha() > 0 ? bg
                                     : viewport()->palette().window().color());
    // (Narrowed, the pages outside must not cast one into the region)
    drawPageShadows(painter, m_is_narrow_clip ? m_narrow_scene_rect : QRectF());
}

void
GraphicsView::drawPageShadows(QPainter *painter, const QRectF &within)
{
    const auto &shadow = m_config.rendering.page_shadow;
    if (!shadow.enabled || !scene())
        return;

    // Shadows go under every page, in viewport pixels so that their size does
    // not change with the zoom. They reach past the page, so look a little
    // beyond the viewport for the pages that cast one.
    const int reach = shadow.radius + std::abs(shadow.offset_y);
    const QRectF visible(viewport()->rect());
    const QRectF around
        = mapToScene(viewport()->rect().adjusted(-reach, -reach, reach, reach))
              .boundingRect();
    const QTransform toViewport = viewportTransform();
    const QColor color          = rgbaToQColor(shadow.color);
    const qreal dpr             = viewport()->devicePixelRatioF();

    painter->save();
    painter->resetTransform();
    for (QGraphicsItem *item : scene()->items(around))
    {
        if (item->type() != GraphicsImageItem::Type || !item->isVisible())
            continue;
        QRectF page = item->sceneBoundingRect();
        if (!within.isNull())
            page = page.intersected(within);
        page = toViewport.mapRect(page);
        if (page.width() < 0.5 || page.height() < 0.5)
            continue; // outside, or it just touches the edge
        pageshadow::draw(painter, page, visible, shadow.radius, shadow.offset_y,
                         color, dpr);
    }
    painter->restore();
}

void
GraphicsView::paintEvent(QPaintEvent *event)
{
    QGraphicsView::paintEvent(event);

    QPainter painter(viewport());

    // Narrow-to-region: paint over everything outside the narrow rect with
    // the scene background so the region truly appears as the full content.
    if (m_is_narrow_clip && m_narrow_scene_rect.isValid())
    {
        const QRect narrowVp = viewportTransform()
                                   .mapRect(m_narrow_scene_rect)
                                   .toRect()
                                   .intersected(viewport()->rect());
        const QRect vp       = viewport()->rect();
        const QColor bgColor = rgbaToQColor(m_config.window.bg);
        const QColor bg      = bgColor.alpha() > 0
                                   ? bgColor
                                   : viewport()->palette().window().color();

        // Top strip
        if (narrowVp.top() > vp.top())
            painter.fillRect(vp.left(), vp.top(), vp.width(),
                             narrowVp.top() - vp.top(), bg);
        // Bottom strip
        if (narrowVp.bottom() < vp.bottom())
            painter.fillRect(vp.left(), narrowVp.bottom() + 1, vp.width(),
                             vp.bottom() - narrowVp.bottom(), bg);
        // Left strip (between top/bottom strips)
        if (narrowVp.left() > vp.left())
            painter.fillRect(vp.left(), narrowVp.top(),
                             narrowVp.left() - vp.left(), narrowVp.height(),
                             bg);
        // Right strip
        if (narrowVp.right() < vp.right())
            painter.fillRect(narrowVp.right() + 1, narrowVp.top(),
                             vp.right() - narrowVp.right(), narrowVp.height(),
                             bg);

        // That also covered the shadows
        painter.save();
        painter.setClipRegion(QRegion(vp) - narrowVp);
        drawPageShadows(&painter, m_narrow_scene_rect);
        painter.restore();
    }

    // --- Dimming Logic ---
    bool shouldDim = m_config.split.dim_inactive.enabled && !m_is_active;

    // If it's a portal, we override the dimming based on the new config
    if (m_is_portal && !m_config.portal.dim_inactive)
    {
        shouldDim = false;
    }

    if (shouldDim && m_config.split.dim_inactive.opacity > 0)
    {
        QColor dimColor(
            0, 0, 0,
            static_cast<int>(m_config.split.dim_inactive.opacity * 255));
        painter.fillRect(event->rect(), dimColor);
    }

    if (isDrawingShape())
        drawShapePreview(painter);

    if (m_mode == Mode::VisualLine)
    {
        if (m_visual_line_rect.isValid())
        {
            if (m_visual_line_rect.isValid())
            {
                QRect viewRect
                    = mapFromScene(m_visual_line_rect).boundingRect();
                viewRect.adjust(-4, -2, 4,
                                2); // left, top, right, bottom padding
                QPainterPath path;
                path.setFillRule(Qt::OddEvenFill);
                path.addRect(viewport()->rect());
                path.addRect(viewRect);
                painter.fillPath(path, QColor(0, 0, 0, 120));
            }
        }
    }

    if (m_config.split.focus_border.enabled
        && m_config.split.focus_border.width > 0 && m_is_active && !m_is_portal)
    {
        painter.setRenderHint(QPainter::Antialiasing, false);
        QPen pen(rgbaToQColor(m_config.split.focus_border.color),
                 m_config.split.focus_border.width);
        painter.setPen(pen);
        painter.drawRect(viewport()->rect().adjusted(1, 1, -1, -1));
    }

    if (m_is_split_maximized && m_config.split.maximize_indicator.enabled)
    {
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        static const QString label = QStringLiteral("⊠");
        QFont f                    = painter.font();
        f.setPixelSize(13);
        f.setBold(true);
        painter.setFont(f);
        QFontMetrics fm(f);
        constexpr int pad = 4;
        const QRect tr    = fm.boundingRect(label);
        const int bw      = tr.width() + pad * 2;
        const int bh      = tr.height() + pad * 2;
        const QRect badge(viewport()->rect().right() - bw - 6,
                          viewport()->rect().top() + 6, bw, bh);

        const QColor bg = rgbaToQColor(m_config.split.maximize_indicator.color);
        painter.setBrush(bg);
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(badge, 4, 4);

        QColor fg = bg.lightness() > 128 ? QColor(0, 0, 0, 220)
                                         : QColor(255, 255, 255, 220);
        painter.setPen(fg);
        painter.drawText(badge, Qt::AlignCenter, label);
    }

    if (!m_open_failed_message.isEmpty())
    {
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setPen(QColor(Qt::red));
        QFont f = painter.font();
        f.setPointSize(f.pointSize() + 1);
        painter.setFont(f);
        painter.drawText(viewport()->rect().adjusted(20, 20, -20, -20),
                         Qt::AlignCenter | Qt::TextWordWrap,
                         m_open_failed_message);
    }

    if (m_config.portal.border_width > 0 && m_config.portal.enabled
        && m_is_portal)
    {
        painter.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(rgbaToQColor(m_config.portal.border_color),
                 m_config.portal.border_width);
        painter.setPen(pen);
        painter.drawRect(viewport()->rect().adjusted(1, 1, -1, -1));
    }
}

bool
GraphicsView::handleTouchpadGesture(QNativeGestureEvent *e)
{
    switch (e->gestureType())
    {
        case Qt::BeginNativeGesture:
            m_inNativeGesture = true;
            return true;

        case Qt::EndNativeGesture:
            m_inNativeGesture = false;
            return true;

        case Qt::ZoomNativeGesture:
        {
            // Use the gesture position as the zoom anchor point
            const QPointF anchorScenePos = mapToScene(e->position().toPoint());
            emit zoomRequested(1 + e->value(), anchorScenePos);
            return true;
        }

        case Qt::PanNativeGesture:
        case Qt::SwipeNativeGesture:
        case Qt::RotateNativeGesture:
            // During a pinch-zoom gesture, trackpads often send pan/swipe
            // events simultaneously. Suppress these to prevent unwanted
            // scrolling while zooming.
            if (m_inNativeGesture)
                return true;
            break;

        default:
            break;
    }

    return QGraphicsView::viewportEvent(e);
}

void
GraphicsView::applyBackend() noexcept
{
    bool useGL = false;
    switch (m_config.rendering.backend)
    {
        case Config::Rendering::Backend::OpenGL:
            useGL = true;
            break;
        case Config::Rendering::Backend::Raster:
            useGL = false;
            break;
        default: // Auto: probe whether an OpenGL context can actually be
                 // created.
            // supportsThreadedOpenGL() is intentionally not used here — it
            // tests multi-thread GL support, not basic GL availability, and
            // returns false on many Linux drivers even when the GPU works fine
            // on the main thread.
            QOpenGLContext probe;
            useGL = probe.create();
            break;
    }

    if (useGL)
    {
        QSurfaceFormat format;
        // MSAA is wasteful for a document viewer: page text and images are
        // already antialiased by MuPDF at the CPU level, and MSAA multiplies
        // GPU/system framebuffer memory by its sample count.
        format.setSamples(0);
        QOpenGLWidget *glWidget = new QOpenGLWidget(this);
        glWidget->setFormat(format);
        setViewport(glWidget);
        viewport()->setAttribute(Qt::WA_AcceptTouchEvents, true);
        setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
        // CacheBackground allocates a redundant full-viewport pixmap for what
        // is typically a solid-color background — not worth the memory cost.
        setCacheMode(QGraphicsView::CacheNone);
    }
    else
    {
        setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
        setCacheMode(QGraphicsView::CacheNone);
    }
}

GraphicsView::MouseAction
GraphicsView::resolveMouseAction(Qt::MouseButton button,
                                 Qt::KeyboardModifiers mods) const noexcept
{
    for (const auto &binding : m_config.mousebinds)
    {
        if (binding.isValid() && binding.button == button
            && binding.modifiers == mods)
            return binding.action;
    }
    return MouseAction::None;
}
