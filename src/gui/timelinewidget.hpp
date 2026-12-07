#ifndef CHAPTER_EDITOR_TIMELINEWIDGET_HPP
#define CHAPTER_EDITOR_TIMELINEWIDGET_HPP

#include <QStringList>
#include <QWidget>

#include <memory>
#include <vector>

// Timeline with colored chapter segments, draggable chapter markers, keyframe ticks and playhead.
//
// Mouse: click/drag = seek/scrub, drag a marker = move chapter (snaps to keyframes when enabled;
// hold Shift to invert snapping), wheel = zoom around cursor, Shift+wheel / middle-drag = pan,
// right-click = context menu.
class TimelineWidget final : public QWidget {
    Q_OBJECT

public:
    explicit TimelineWidget(QWidget* parent = nullptr);

    void setDuration(double seconds);
    void setPosition(double seconds);
    void setChapters(const std::vector<double>& starts, const QStringList& titles);
    void setSelectedChapter(int index);
    void setKeyframes(std::shared_ptr<const std::vector<double>> keyframes);
    void setSnapToKeyframes(bool snap) { snap_ = snap; }

    void zoomBy(double factor, double anchorTime);
    void zoomIn();
    void zoomOut();
    void zoomToFit();

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void seekRequested(double seconds, bool exact);
    void chapterSelected(int index);
    void chapterDragging(int index, double seconds);
    void chapterMoveRequested(int index, double seconds);
    void addChapterRequested(double seconds);
    void renameChapterRequested(int index);
    void deleteChapterRequested(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    enum class DragMode { None, Scrub, Marker, Pan };

    double timeAt(double x) const;
    double xAt(double t) const;
    double clampTime(double t) const;
    int markerAt(double x) const;
    int segmentAt(double t) const;
    double snapped(double t, bool invert) const;
    void setViewStart(double start);
    void keepVisible(double t);

    void paintRuler(class QPainter& p, const QRect& r) const;
    void paintSegments(class QPainter& p, const QRect& r) const;
    void paintKeyframes(class QPainter& p, const QRect& r) const;

    double duration_ = 0.0;
    double position_ = 0.0;
    double viewStart_ = 0.0;
    double viewSpan_ = 0.0;
    std::vector<double> starts_;
    QStringList titles_;
    int selected_ = -1;
    std::shared_ptr<const std::vector<double>> keyframes_;
    bool snap_ = false;

    DragMode drag_ = DragMode::None;
    int dragIndex_ = -1;
    double dragTime_ = 0.0;
    bool dragMoved_ = false;
    double pressX_ = 0.0;
    double panStartView_ = 0.0;
    double lastScrubTime_ = -1.0;
    double hoverX_ = -1.0;
};

#endif // CHAPTER_EDITOR_TIMELINEWIDGET_HPP
