#pragma once

#include <QDebug>
#include <QElapsedTimer>
#include <QGestureEvent>
#include <QGraphicsView>
#include <QImage>
#include <QMouseEvent>
#include <QRubberBand>
#include <QScrollBar>
#include <QTimer>
#include <functional>

struct Config;

class Annotation;
class GraphicsPixmapItem;

class GraphicsView : public QGraphicsView
{
    Q_OBJECT
public:
    enum class Mode
    {
        None = 0,
        VisualLine,
        RegionSelection,
        TextSelection,
        TextHighlight,
        AnnotSelect,
        AnnotRect,
        AnnotPopup,
        TextUnderline, // like TextHighlight, but makes underlines
        AnnotEllipse,
        AnnotPolygon, // click the corners, double click to finish
        AnnotNote,    // an inline note, written on the page
        TextSquiggly,  // like TextHighlight, but makes squiggly underlines
        TextStrikeOut, // like TextHighlight, but makes strikeouts
        AnnotRedact,   // drag to mark an area for redaction
        COUNT
    };

    enum class MouseAction
    {
        None = 0,
#ifdef WITH_SYNCTEX
        SynctexJump,
#endif
        Portal,
        Preview,
        Pan,
    };

    explicit GraphicsView(const Config &config, QWidget *parent = nullptr);

    void set_visual_line_rect(const QRectF &sceneRect)
    {
        m_visual_line_rect = sceneRect;
        viewport()->update();
    }

    void setAnnotManipulator(
        std::function<bool(QPointF)> grab,
        std::function<Qt::CursorShape(QPointF)> cursor) noexcept
    {
        m_annotGrab   = std::move(grab);
        m_annotCursor = std::move(cursor);
    }

    // How a shape looks while it is drawn, as the annotation it becomes
    struct ShapeStyle
    {
        QColor color;
        qreal line_width = 0.0; // in scene units; 0 for a filled shape
    };

    // Asked on every paint while a shape is drawn in the given mode
    void
    setShapeStyleProvider(std::function<ShapeStyle(Mode)> provider) noexcept
    {
        m_shape_style = std::move(provider);
    }

    void setNarrowRect(const QRectF &sceneRect) noexcept
    {
        m_narrow_scene_rect = sceneRect;
        m_is_narrow_clip    = true;
        viewport()->update();
    }

    void clearNarrowRect() noexcept
    {
        m_narrow_scene_rect = {};
        m_is_narrow_clip    = false;
        viewport()->update();
    }

    bool isNarrowClip() const noexcept
    {
        return m_is_narrow_clip;
    }

    void setPortal(bool state) noexcept
    {
        m_is_portal = state;
    }

    bool isPortal() const noexcept
    {
        return m_is_portal;
    }

    const Config &config() const noexcept
    {
        return m_config;
    }

    QPointF selectionStart() const noexcept
    {
        return m_selection_start;
    }

    Mode mode() const noexcept
    {
        return m_mode;
    }

    void setSelectionDragThreshold(int value) noexcept
    {
        m_drag_threshold = value;
    }

    // Supplies the decoded embedded image at a scene position, or a null
    // QImage if there isn't one there — set by DocumentView (backed by
    // Model::imageAt()) so pressing and dragging on an image in the document
    // starts an OS-level drag carrying that image out (e.g. onto a file
    // manager or another app), instead of starting a text selection.
    void
    setImageDragProvider(std::function<QImage(QPointF)> provider) noexcept
    {
        m_imageDragProvider = std::move(provider);
    }

    QPointF getCursorPos() const noexcept
    {
        return mapToScene(mapFromGlobal(QCursor::pos()));
    }

    Mode getNextMode() noexcept
    {
        return static_cast<Mode>((static_cast<int>(m_mode) + 1)
                                 % static_cast<int>(Mode::COUNT));
    }

    void setDefaultMode(Mode mode) noexcept
    {
        m_default_mode = mode;
    }

    Mode getDefaultMode() const noexcept
    {
        return m_default_mode;
    }

    void setScrollbarIdleTimeout(int ms)
    {
        m_scrollbar_hide_timer.setInterval(ms);
    }

    void setScrollbarSize(int size) noexcept
    {
        m_scrollbarSize = size;
    }

    void flashScrollbars()
    {
        // Both are turned off in the config: there is nothing to flash, but
        // make sure they are hidden (Qt may have shown them, see
        // bindScrollbarActivity()).
        if ((!m_vbarEnabled && !m_hbarEnabled) || !barsAllowed())
        {
            updateScrollbars();
            return;
        }

        showScrollbars();
        // Force viewport update to recalculate scrollbar ranges
        if (viewport())
            viewport()->update();
        // Delay layout to let Qt process the update and recalculate ranges
        QTimer::singleShot(0, this, [this]()
        {
            updateScrollbars();
            restartHideTimer();
        });
    }

    void setVerticalScrollbarEnabled(bool enabled) noexcept
    {
        if (m_vbarEnabled != enabled)
        {
            m_vbarEnabled = enabled;
            updateScrollbars();
        }
    }

    void setHorizontalScrollbarEnabled(bool enabled) noexcept
    {
        if (m_hbarEnabled != enabled)
        {
            m_hbarEnabled = enabled;
            updateScrollbars();
        }
    }

    // scrollbars.only_with_hits: the scrollbars may only show while the
    // view has search hits.
    void setScrollbarsOnlyWithHits(bool enabled) noexcept
    {
        if (m_barsOnlyWithHits != enabled)
        {
            m_barsOnlyWithHits = enabled;
            updateScrollbars();
        }
    }

    void setHasSearchHits(bool has) noexcept
    {
        if (m_hasSearchHits != has)
        {
            m_hasSearchHits = has;
            updateScrollbars();
        }
    }

    void setMode(Mode mode) noexcept;
    void setAutoHideScrollbars(bool enabled);

    void bindScrollbarActivity(QScrollBar *vertical,
                               QScrollBar *horizontal) noexcept;
    void clearRubberBand() noexcept;
    // Drops the shape that is being drawn, but stays in the mode. Returns
    // whether there was one.
    bool cancelShape() noexcept;
    // Whether the mouse button that selects is held down
    [[nodiscard]] bool isSelecting() const noexcept
    {
        return m_selecting;
    }
    void applyBackend() noexcept;

    // Lets a finger drag and flick the page (`behavior.kinetic_scroll`) in the
    // modes where dragging has no other use than selecting text.
    void updateTouchScrolling() noexcept;

signals:
    void modeChanged(Mode mode);
    void textSelectionRequested(QPointF a, QPointF b);
    // The button was released: no textSelectionRequested() of this drag follows
    void textSelectionFinished();
    void textHighlightRequested(QPointF a, QPointF b);
    void textUnderlineRequested(QPointF a, QPointF b);
    void textSquigglyRequested(QPointF a, QPointF b);
    void textStrikeOutRequested(QPointF a, QPointF b);
    void linkCtrlClickRequested(QPointF scenePos);
    void linkPreviewRequested(QPointF scenePos);
    void linkMiddleClickRequested(QPointF scenePos);
    void annotRectRequested(QRectF sceneRect);
    void annotRedactRequested(QRectF sceneRect);
    void annotManipMoved(QPointF scenePos, bool keepAspect);
    void annotManipFinished(QPointF scenePos);
    void annotManipCancelled();
    void annotEllipseRequested(QRectF sceneRect);
    void annotNoteRequested(QRectF sceneRect);
    // Double click on an annotation, in a mode where it is not edited
    void annotEditRequested(Annotation *annot);
    void annotPolygonRequested(QVector<QPointF> scenePoints);
    void annotPopupRequested(QPointF scenePos);
    void regionSelectRequested(QRectF sceneRect);
    void annotSelectRequested(QRectF sceneRect);
    void annotSelectRequested(QPointF scenePos);
    void annotSelectClearRequested();
    // The visible part of the scene changed (scrolled or resized).
    void viewChanged();
    void zoomInRequested();
    void zoomRequested(float factor, QPointF anchorScenePos);
    void textSelectionDeletionRequested();
    void zoomOutRequested();
    void contextMenuRequested(QPoint globalPos, bool *handled);
    void clickRequested(int count, QPointF scenePos);
    void rightClickRequested(QPointF scenePos);
    void smartJumpRequested(QPointF scenePos);

#ifdef WITH_SYNCTEX
    void synctexJumpRequested(QPointF scenePos);
#endif

protected:
    void drawBackground(QPainter *painter, const QRectF &rect) override;
    // Draws the shadows of the pages that are in view, or if `within` (scene
    // coordinates) is given, of the part of each page that is inside it.
    void drawPageShadows(QPainter *painter, const QRectF &within = {});
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    bool viewportEvent(QEvent *event) override;

private slots:
    bool handleTouchpadGesture(QNativeGestureEvent *event);

private:
    void setActive(bool state) noexcept
    {
        m_is_active = state;
    }

    bool isActive() const noexcept
    {
        return m_is_active;
    }

    void setSplitMaximized(bool state) noexcept
    {
        m_is_split_maximized = state;
    }

    // Centered red message drawn over the viewport in paintEvent() — used
    // for "failed to open this file" (empty string hides it again). Drawn
    // directly in this widget's own paint cycle (like the maximize-indicator
    // badge below) rather than via a separate overlay widget, since a
    // sibling QLabel child ends up painted under the viewport in this
    // environment regardless of raise()/lower() calls.
    void setOpenFailedMessage(const QString &message) noexcept
    {
        m_open_failed_message = message;
        viewport()->update();
    }

    bool isSplitMaximized() const noexcept
    {
        return m_is_split_maximized;
    }

    void showScrollbars()
    {
        // The config can turn the scrollbars off (scrollbars.vertical and
        // scrollbars.horizontal): none of the events that ask for them (zoom,
        // scroll, mouse movement...) may bring them back then.
        if ((!m_vbarEnabled && !m_hbarEnabled) || !barsAllowed())
        {
            updateScrollbars();
            return;
        }

        if (!m_scrollbarsVisible)
        {
            m_scrollbarsVisible = true;
            updateScrollbars();
        }
    }

    void hideScrollbars()
    {
        if (m_scrollbarsVisible && !m_scrollbarsPinned)
        {
            m_scrollbarsVisible = false;
            updateScrollbars();
        }
    }

    void setScrollbarsPinned(bool pinned)
    {
        m_scrollbarsPinned = pinned;
        if (pinned)
            showScrollbars();
    }

public:
    // Forces the scrollbars off right now, regardless of pin/auto-hide
    // state — used when a document fails to open so a leftover/transient
    // scrollbar doesn't linger over an empty view until the idle auto-hide
    // timer eventually kicks it away.
    void forceHideScrollbars() noexcept
    {
        m_scrollbarsPinned  = false;
        m_scrollbarsVisible = false;
        updateScrollbars();
    }

private:
    void restartHideTimer()
    {
        if (m_autoHide && !m_activeScrollbar)
            m_scrollbar_hide_timer.start();
    }

    QPointF scenePosFromEvent(QMouseEvent *event) const
    {
        return mapToScene(event->pos());
    }

    void updateCursorForMode() noexcept;
    void dropStaleCursor() noexcept;
    void onScrollbarActivity() noexcept;
    void updateScrollbars();
    void layoutScrollbars();
    QScrollBar *scrollbarAt(const QPoint &pos) const noexcept;
    void forwardMouseEvent(QScrollBar *bar, QMouseEvent *event);
    MouseAction resolveMouseAction(Qt::MouseButton button,
                                   Qt::KeyboardModifiers mods) const noexcept;
    bool updateAutoScroll(const QPoint &pos) noexcept;
    void applyAutoScroll() noexcept;
    void stopAutoScroll() noexcept;

    QRect m_rect;
    QPoint m_start;
    QPointF m_mousePressPos;
    QPointF m_selection_start;
    QPoint m_last_mouse_pos;

    // Multi-click tracking
    QElapsedTimer m_clickTimer;
    QPointF m_lastClickPos;
    QPoint m_lastMovePos;

    QPoint m_lastPanPos;

    bool m_panning             = false;
    bool m_selecting           = false;
    bool m_dragging            = false;
    bool m_ignore_next_release = false;
    Mode m_mode                = Mode::TextSelection;
    Mode m_default_mode        = Mode::None;
    QRubberBand *m_rubberBand  = nullptr;

    // Polygon annotation mode: the corners so far (drawn in paintEvent).
    QVector<QPointF> m_polygon_points;
    void addPolygonPoint(const QPointF &scenePos) noexcept;
    void finishPolygon() noexcept;
    void cancelPolygon() noexcept;
    QPoint m_polygon_cursor; // where the next corner would go (viewport)
    // Modes where dragging draws a shape (in m_rect)
    bool isShapeDragMode() const noexcept;
    std::function<ShapeStyle(Mode)> m_shape_style;
    bool isDrawingShape() const noexcept;
    ShapeStyle shapeStyle() const;
    void updateShapeArea(const QRect &area);
    void drawShapePreview(QPainter &painter) const;
    bool isTextMarkupMode() const noexcept;
    // Modes that wait for a click or a drag to say where something goes
    bool isPlacingMode() const noexcept;
    int m_drag_threshold       = 50;

    // Drag-image-out state: set in mousePressEvent() when the press landed
    // on an embedded image; consumed in mouseMoveEvent() once the drag
    // threshold is crossed (or discarded on release, for a plain click).
    std::function<QImage(QPointF)> m_imageDragProvider;

    // Annotation select mode: moving and resizing of the selected annotation.
    // `grab` is asked on a press and says whether it started one; `cursor`
    // says what the mouse is over.
    std::function<bool(QPointF)> m_annotGrab;
    std::function<Qt::CursorShape(QPointF)> m_annotCursor;
    bool m_annot_manip = false;
    QImage m_pendingDragImage;
    QPoint m_pendingDragStartPos;
    void startImageDrag() noexcept;
    int m_clickCount                                 = 0;
    static constexpr int SCROLLBAR_MARGIN            = 2;
    static constexpr int MULTI_CLICK_INTERVAL        = 400;
    static constexpr double CLICK_DISTANCE_THRESHOLD = 5.0;
    static constexpr int MOVE_EMIT_THRESHOLD_PX      = 2;
    // ~12% “gesture energy” per step (tweak)
    static constexpr qreal ZOOM_STEP_TRIGGER         = 0.12;
    // pixels of trackpad scroll per page (tweak)
    static constexpr qreal PAGE_SCROLL_TRIGGER       = 900.0;
    // Gesture state
    qreal m_lastPinchScale                           = 1.0;
    // accumulate pinch/native zoom deltas to trigger steps
    qreal m_zoomAccum                                = 0.0;
    // accumulate trackpad scroll to trigger page flips
    qreal m_scrollAccumY                             = 0.0;
    // tracks if we're in a native gesture sequence
    bool m_inNativeGesture                           = false;
    QScrollBar *m_activeScrollbar                    = nullptr;
    int m_scrollbarSize                              = 12;
    bool m_autoHide                                  = false;
    bool m_scrollbarsVisible                         = false;
    bool m_scrollbarsPinned                          = false;
    bool m_barsOnlyWithHits                          = false;
    bool m_hasSearchHits                             = false;
    bool barsAllowed() const noexcept
    {
        return !m_barsOnlyWithHits || m_hasSearchHits;
    }
    bool m_vbarEnabled                               = true;
    bool m_hbarEnabled                               = true;
    bool m_is_active                                 = false;
    bool m_is_portal                                 = false;
    bool m_is_split_maximized                        = false;
    QString m_open_failed_message;
    bool m_is_narrow_clip = false;
    QRectF m_narrow_scene_rect;
    const Config &m_config;
    QRectF m_visual_line_rect;
    QTimer m_scrollbar_hide_timer;
    QTimer m_autoscroll_timer;

    // Touch scrolling. A tap is sent on as a click.
    bool handleTouchScroll(QTouchEvent *event);
    void sendTap(Qt::KeyboardModifiers mods);
    bool m_touch_scroll = false; // the viewport has the gesture
    QPoint m_touch_scroll_pos; // where the last touch scroll left the view
    QElapsedTimer m_touch_scroll_clock;
    bool m_tap_possible = false;
    QPointF m_tap_pos;
    QPointF m_last_tap_pos;
    QElapsedTimer m_last_tap_clock;
    int m_autoscroll_dx = 0;
    int m_autoscroll_dy = 0;

    friend class DocumentView;
};
