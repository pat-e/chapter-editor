#include "timelinewidget.hpp"

#include "keyframes.hpp"
#include "theme.hpp"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kRulerHeight = 18;
constexpr int kBandHeight = 34;
constexpr int kKeyframeHeight = 7;
constexpr int kMarkerGrabPx = 6;
constexpr double kMinViewSpan = 0.25;

QString formatRulerTime(double t, double step) {
    const int64_t totalMs = static_cast<int64_t>(std::llround(std::max(0.0, t) * 1000.0));
    const int64_t ms = totalMs % 1000;
    const int64_t secs = (totalMs / 1000) % 60;
    const int64_t mins = (totalMs / 60000) % 60;
    const int64_t hours = totalMs / 3600000;
    QString s = hours > 0 ? QStringLiteral("%1:%2:%3")
                                .arg(hours)
                                .arg(mins, 2, 10, QLatin1Char('0'))
                                .arg(secs, 2, 10, QLatin1Char('0'))
                          : QStringLiteral("%1:%2").arg(mins).arg(secs, 2, 10, QLatin1Char('0'));
    if (step < 1.0) s += QStringLiteral(".%1").arg(ms, 3, 10, QLatin1Char('0'));
    return s;
}

}  // namespace

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setToolTip(tr("Click/drag: seek  •  Drag marker: move chapter (Shift inverts snapping)\n"
                  "Wheel: zoom  •  Shift+wheel / middle-drag: pan  •  Right-click: menu"));
}

QSize TimelineWidget::sizeHint() const { return {800, kRulerHeight + kBandHeight + kKeyframeHeight + 4}; }
QSize TimelineWidget::minimumSizeHint() const { return {200, sizeHint().height()}; }

void TimelineWidget::setDuration(double seconds) {
    duration_ = std::max(0.0, seconds);
    zoomToFit();
}

void TimelineWidget::setPosition(double seconds) {
    position_ = seconds;
    if (drag_ == DragMode::None) keepVisible(position_);
    update();
}

void TimelineWidget::setChapters(const std::vector<double>& starts, const QStringList& titles) {
    starts_ = starts;
    titles_ = titles;
    if (drag_ == DragMode::Marker) drag_ = DragMode::None;
    update();
}

void TimelineWidget::setSelectedChapter(int index) {
    selected_ = index;
    if (index >= 0 && static_cast<size_t>(index) < starts_.size()) keepVisible(starts_[index]);
    update();
}

void TimelineWidget::setKeyframes(std::shared_ptr<const std::vector<double>> keyframes) {
    keyframes_ = std::move(keyframes);
    update();
}

void TimelineWidget::zoomBy(double factor, double anchorTime) {
    if (duration_ <= 0.0) return;
    const double newSpan = std::clamp(viewSpan_ / factor, std::min(kMinViewSpan, duration_), duration_);
    const double ratio = viewSpan_ > 0.0 ? (anchorTime - viewStart_) / viewSpan_ : 0.5;
    viewSpan_ = newSpan;
    setViewStart(anchorTime - ratio * newSpan);
}

void TimelineWidget::zoomIn() { zoomBy(1.5, position_); }
void TimelineWidget::zoomOut() { zoomBy(1.0 / 1.5, position_); }

void TimelineWidget::zoomToFit() {
    viewStart_ = 0.0;
    viewSpan_ = duration_;
    update();
}

void TimelineWidget::setViewStart(double start) {
    viewStart_ = std::clamp(start, 0.0, std::max(0.0, duration_ - viewSpan_));
    update();
}

void TimelineWidget::keepVisible(double t) {
    if (viewSpan_ <= 0.0 || viewSpan_ >= duration_) return;
    if (t < viewStart_ || t > viewStart_ + viewSpan_) {
        setViewStart(t - viewSpan_ * 0.1);
    }
}

double TimelineWidget::timeAt(double x) const {
    if (width() <= 0 || viewSpan_ <= 0.0) return 0.0;
    return viewStart_ + (x / width()) * viewSpan_;
}

double TimelineWidget::xAt(double t) const {
    if (viewSpan_ <= 0.0) return 0.0;
    return (t - viewStart_) / viewSpan_ * width();
}

double TimelineWidget::clampTime(double t) const { return std::clamp(t, 0.0, duration_); }

int TimelineWidget::markerAt(double x) const {
    int best = -1;
    double bestDist = kMarkerGrabPx + 1;
    for (size_t i = 0; i < starts_.size(); ++i) {
        double d = std::abs(xAt(starts_[i]) - x);
        // Prefer the selected marker when markers overlap.
        if (d < bestDist || (d <= bestDist && static_cast<int>(i) == selected_)) {
            bestDist = d;
            best = static_cast<int>(i);
        }
    }
    return bestDist <= kMarkerGrabPx ? best : -1;
}

int TimelineWidget::segmentAt(double t) const {
    int idx = -1;
    for (size_t i = 0; i < starts_.size() && starts_[i] <= t; ++i) idx = static_cast<int>(i);
    return idx;
}

double TimelineWidget::snapped(double t, bool invert) const {
    const bool doSnap = snap_ != invert;
    if (doSnap && keyframes_ && !keyframes_->empty()) return nearestKeyframe(*keyframes_, t);
    return t;
}

void TimelineWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(rect(), QColor(0x18, 0x18, 0x18));

    const QRect ruler(0, 0, width(), kRulerHeight);
    const QRect band(0, kRulerHeight, width(), kBandHeight);
    const QRect kfStrip(0, kRulerHeight + kBandHeight, width(), kKeyframeHeight);

    if (duration_ <= 0.0) {
        p.setPen(QColor(0x80, 0x80, 0x80));
        p.drawText(band, Qt::AlignCenter, tr("Open a video to see its chapters here"));
        return;
    }

    paintRuler(p, ruler);
    paintSegments(p, band);
    paintKeyframes(p, kfStrip);

    // Hover line + time bubble.
    if (hoverX_ >= 0 && drag_ == DragMode::None) {
        p.setPen(QColor(255, 255, 255, 60));
        p.drawLine(QPointF(hoverX_, kRulerHeight), QPointF(hoverX_, height()));
    }

    // Playhead.
    const double px = xAt(position_);
    if (px >= -2 && px <= width() + 2) {
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(0xFF, 0x4D, 0x4D), 2));
        p.drawLine(QPointF(px, 0), QPointF(px, height()));
        QPainterPath tri;
        tri.moveTo(px - 5, 0);
        tri.lineTo(px + 5, 0);
        tri.lineTo(px, 7);
        tri.closeSubpath();
        p.fillPath(tri, QColor(0xFF, 0x4D, 0x4D));
        p.setRenderHint(QPainter::Antialiasing, false);
    }

    // Time bubble for hover or marker drag.
    double bubbleX = -1;
    double bubbleTime = 0;
    if (drag_ == DragMode::Marker && dragMoved_) {
        bubbleX = xAt(dragTime_);
        bubbleTime = dragTime_;
    } else if (hoverX_ >= 0 && drag_ == DragMode::None) {
        bubbleX = hoverX_;
        bubbleTime = clampTime(timeAt(hoverX_));
    }
    if (bubbleX >= 0) {
        const QString text = formatRulerTime(bubbleTime, 0.001);
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 0.85);
        p.setFont(f);
        const QFontMetrics fm(f);
        const int w = fm.horizontalAdvance(text) + 8;
        int bx = static_cast<int>(bubbleX) + 6;
        if (bx + w > width()) bx = static_cast<int>(bubbleX) - w - 6;
        const QRect bubble(bx, 1, w, kRulerHeight - 2);
        p.fillRect(bubble, QColor(0, 0, 0, 200));
        p.setPen(Qt::white);
        p.drawText(bubble, Qt::AlignCenter, text);
    }
}

void TimelineWidget::paintRuler(QPainter& p, const QRect& r) const {
    p.fillRect(r, QColor(0x22, 0x22, 0x22));
    static const double kSteps[] = {0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900,
                                    1800, 3600, 7200};
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.8);
    p.setFont(f);
    const QFontMetrics fm(f);
    const double pxPerSec = width() / viewSpan_;
    const int labelWidth = fm.horizontalAdvance(QStringLiteral("0:00:00.000")) + 16;
    double step = kSteps[std::size(kSteps) - 1];
    for (double s : kSteps) {
        if (s * pxPerSec >= labelWidth) {
            step = s;
            break;
        }
    }
    const double minor = step / 5.0;
    const double first = std::floor(viewStart_ / minor) * minor;
    for (double t = first; t <= viewStart_ + viewSpan_ + minor; t += minor) {
        const double x = xAt(t);
        const bool major = std::abs(std::remainder(t, step)) < minor * 0.01;
        p.setPen(major ? QColor(0x90, 0x90, 0x90) : QColor(0x50, 0x50, 0x50));
        p.drawLine(QPointF(x, r.bottom() - (major ? 7 : 3)), QPointF(x, r.bottom()));
        if (major && t >= -1e-9) {
            p.setPen(QColor(0xB0, 0xB0, 0xB0));
            p.drawText(QPointF(x + 3, r.top() + fm.ascent()), formatRulerTime(t, step));
        }
    }
}

void TimelineWidget::paintSegments(QPainter& p, const QRect& r) const {
    p.fillRect(r, QColor(0x26, 0x26, 0x26));
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    p.setFont(f);
    const QFontMetrics fm(f);

    std::vector<double> starts = starts_;
    if (drag_ == DragMode::Marker && dragMoved_ && dragIndex_ >= 0 &&
        static_cast<size_t>(dragIndex_) < starts.size()) {
        starts[dragIndex_] = dragTime_;
    }

    // Segments in time order (a dragged marker may temporarily pass a neighbour).
    std::vector<size_t> order(starts.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return starts[a] < starts[b]; });

    for (size_t k = 0; k < order.size(); ++k) {
        const size_t i = order[k];
        const double s = starts[i];
        const double e = (k + 1 < order.size()) ? starts[order[k + 1]] : duration_;
        double x0 = std::max(0.0, xAt(s));
        double x1 = std::min(static_cast<double>(width()), xAt(e));
        if (x1 <= 0 || x0 >= width() || x1 - x0 < 0.5) continue;
        QColor c = chapterColor(static_cast<int>(i));
        if (static_cast<int>(i) == selected_) c = c.lighter(135);
        const QRectF seg(x0, r.top() + 1, x1 - x0, r.height() - 2);
        p.fillRect(seg, c);
        p.setPen(c.darker(160));
        p.drawRect(seg.adjusted(0, 0, -1, -1));

        const QString label = QStringLiteral("%1  %2").arg(i + 1).arg(i < static_cast<size_t>(titles_.size()) ? titles_[i] : QString());
        const int avail = static_cast<int>(seg.width()) - 10;
        if (avail > 12) {
            p.setPen(QColor(255, 255, 255, 230));
            p.drawText(QRectF(seg.left() + 6, seg.top(), avail, seg.height()), Qt::AlignVCenter | Qt::AlignLeft,
                       fm.elidedText(label, Qt::ElideRight, avail));
        }
    }

    // Markers.
    p.setRenderHint(QPainter::Antialiasing, true);
    for (size_t i = 0; i < starts.size(); ++i) {
        const double x = xAt(starts[i]);
        if (x < -6 || x > width() + 6) continue;
        const bool sel = static_cast<int>(i) == selected_;
        const QColor mc = sel ? QColor(0xFF, 0xD8, 0x66) : QColor(255, 255, 255, 210);
        p.setPen(QPen(mc, sel ? 2.0 : 1.0));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        QPainterPath handle;
        handle.moveTo(x - 5, r.top());
        handle.lineTo(x + 5, r.top());
        handle.lineTo(x, r.top() + 7);
        handle.closeSubpath();
        p.fillPath(handle, mc);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
}

void TimelineWidget::paintKeyframes(QPainter& p, const QRect& r) const {
    p.fillRect(r, QColor(0x1C, 0x1C, 0x1C));
    if (!keyframes_ || keyframes_->empty()) return;
    const auto& kf = *keyframes_;
    auto first = std::lower_bound(kf.begin(), kf.end(), viewStart_);
    auto last = std::upper_bound(kf.begin(), kf.end(), viewStart_ + viewSpan_);
    const auto count = std::distance(first, last);
    if (count <= 0) return;
    // Only draw individual ticks when they are distinguishable.
    if (static_cast<double>(width()) / static_cast<double>(count) < 3.0) {
        p.fillRect(r.adjusted(0, 2, 0, -2), QColor(0x55, 0x55, 0x55));
        return;
    }
    p.setPen(QColor(0x9A, 0x9A, 0x9A));
    for (auto it = first; it != last; ++it) {
        const double x = xAt(*it);
        p.drawLine(QPointF(x, r.top() + 1), QPointF(x, r.bottom()));
    }
}

void TimelineWidget::mousePressEvent(QMouseEvent* event) {
    if (duration_ <= 0.0) return;
    const double x = event->position().x();
    pressX_ = x;
    dragMoved_ = false;

    if (event->button() == Qt::MiddleButton) {
        drag_ = DragMode::Pan;
        panStartView_ = viewStart_;
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() != Qt::LeftButton) return;

    const int marker = event->position().y() >= kRulerHeight ? markerAt(x) : -1;
    if (marker >= 0) {
        drag_ = DragMode::Marker;
        dragIndex_ = marker;
        dragTime_ = starts_[marker];
        emit chapterSelected(marker);
        setCursor(Qt::SizeHorCursor);
        return;
    }

    drag_ = DragMode::Scrub;
    const double t = clampTime(timeAt(x));
    lastScrubTime_ = t;
    const int seg = segmentAt(t);
    if (seg >= 0 && event->position().y() >= kRulerHeight) emit chapterSelected(seg);
    emit seekRequested(t, true);
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* event) {
    const double x = event->position().x();
    hoverX_ = x;
    switch (drag_) {
        case DragMode::Pan:
            setViewStart(panStartView_ - (x - pressX_) / width() * viewSpan_);
            break;
        case DragMode::Marker:
            if (!dragMoved_ && std::abs(x - pressX_) < 3) break;
            dragMoved_ = true;
            dragTime_ = clampTime(snapped(timeAt(x), event->modifiers() & Qt::ShiftModifier));
            emit chapterDragging(dragIndex_, dragTime_);
            break;
        case DragMode::Scrub: {
            const double t = clampTime(timeAt(x));
            if (std::abs(xAt(t) - xAt(lastScrubTime_)) >= 1.0) {
                lastScrubTime_ = t;
                emit seekRequested(t, false);  // Fast keyframe seeks while scrubbing.
            }
            break;
        }
        case DragMode::None:
            setCursor(markerAt(x) >= 0 && event->position().y() >= kRulerHeight ? Qt::SizeHorCursor
                                                                                 : Qt::ArrowCursor);
            break;
    }
    update();
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent* event) {
    const DragMode mode = drag_;
    drag_ = DragMode::None;
    unsetCursor();
    if (mode == DragMode::Marker && dragMoved_) {
        emit chapterMoveRequested(dragIndex_, dragTime_);
    } else if (mode == DragMode::Scrub && event->button() == Qt::LeftButton) {
        emit seekRequested(lastScrubTime_, true);
    }
    dragMoved_ = false;
    update();
}

void TimelineWidget::wheelEvent(QWheelEvent* event) {
    if (duration_ <= 0.0) return;
    const QPoint delta = event->angleDelta();
    const double anchor = timeAt(event->position().x());
    if (delta.x() != 0 || (event->modifiers() & Qt::ShiftModifier)) {
        const int d = delta.x() != 0 ? delta.x() : delta.y();
        setViewStart(viewStart_ - d / 120.0 * viewSpan_ * 0.15);
    } else if (delta.y() != 0) {
        zoomBy(std::pow(1.25, delta.y() / 120.0), anchor);
    }
    event->accept();
}

void TimelineWidget::leaveEvent(QEvent* /*event*/) {
    hoverX_ = -1;
    update();
}

void TimelineWidget::contextMenuEvent(QContextMenuEvent* event) {
    if (duration_ <= 0.0) return;
    const double x = event->pos().x();
    const double t = clampTime(snapped(timeAt(x), false));
    int marker = markerAt(x);
    if (marker < 0) marker = segmentAt(timeAt(x));

    QMenu menu(this);
    menu.addAction(tr("Add chapter here (%1)").arg(formatRulerTime(t, 0.001)), this,
                   [this, t] { emit addChapterRequested(t); });
    if (marker >= 0) {
        menu.addSeparator();
        menu.addAction(tr("Rename chapter %1…").arg(marker + 1), this,
                       [this, marker] { emit renameChapterRequested(marker); });
        menu.addAction(tr("Delete chapter %1").arg(marker + 1), this,
                       [this, marker] { emit deleteChapterRequested(marker); });
    }
    menu.addSeparator();
    menu.addAction(tr("Zoom to fit"), this, &TimelineWidget::zoomToFit);
    menu.exec(event->globalPos());
}
