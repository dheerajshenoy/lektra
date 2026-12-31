#pragma once
#include <QPainter>
#include <QScrollBar>
#include <QStyleOptionSlider>
#include <QVariantAnimation>
#include <vector>

class ScrollBar : public QScrollBar
{
    Q_OBJECT
public:
    explicit ScrollBar(Qt::Orientation o, QWidget *parent = nullptr) noexcept;
    void setSize(int size) noexcept;

    // Glide to the new position with scrollBy() and the mouse wheel instead of
    // jumping there (`behavior.smooth_scroll`).
    void setSmooth(bool smooth) noexcept;

    // Moves by `delta`, on top of what is left of a glide in that direction.
    // Anything else that moves the scroll bar ends the glide.
    void scrollBy(int delta) noexcept;

    void setSearchMarkers(std::vector<double> markers) noexcept;

protected:
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void glideStep(double progress) noexcept;

    bool m_smooth  = false;
    bool m_gliding = false; // glideStep() is moving the scroll bar
    int m_from     = 0;
    int m_target   = 0;
    QVariantAnimation m_glide;
    int m_size = 12;
    std::vector<double> m_markers;
};
