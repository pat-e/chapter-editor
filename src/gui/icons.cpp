#include "icons.hpp"

#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace {

constexpr int kCanvas = 48;

QPainterPath triangle(qreal x, qreal y, qreal w, qreal h, bool right) {
    QPainterPath p;
    if (right) {
        p.moveTo(x, y);
        p.lineTo(x + w, y + h / 2);
        p.lineTo(x, y + h);
    } else {
        p.moveTo(x + w, y);
        p.lineTo(x, y + h / 2);
        p.lineTo(x + w, y + h);
    }
    p.closeSubpath();
    return p;
}

QPainterPath diamond(qreal cx, qreal cy, qreal r) {
    QPainterPath p;
    p.moveTo(cx, cy - r);
    p.lineTo(cx + r, cy);
    p.lineTo(cx, cy + r);
    p.lineTo(cx - r, cy);
    p.closeSubpath();
    return p;
}

void drawSpeaker(QPainter& p, const QColor& c) {
    QPainterPath s;
    s.moveTo(6, 18);
    s.lineTo(14, 18);
    s.lineTo(24, 9);
    s.lineTo(24, 39);
    s.lineTo(14, 30);
    s.lineTo(6, 30);
    s.closeSubpath();
    p.fillPath(s, c);
}

void paintIcon(QPainter& p, IconKind kind) {
    const QColor c(0xE4, 0xE4, 0xE4);
    QPen pen(c, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    switch (kind) {
        case IconKind::Play:
            p.fillPath(triangle(13, 8, 26, 32, true), c);
            break;
        case IconKind::Pause:
            p.fillRect(QRectF(12, 9, 8, 30), c);
            p.fillRect(QRectF(28, 9, 8, 30), c);
            break;
        case IconKind::FrameNext:
            p.fillPath(triangle(12, 12, 18, 24, true), c);
            p.fillRect(QRectF(32, 12, 5, 24), c);
            break;
        case IconKind::FramePrev:
            p.fillRect(QRectF(11, 12, 5, 24), c);
            p.fillPath(triangle(18, 12, 18, 24, false), c);
            break;
        case IconKind::KeyframeNext:
            p.fillPath(diamond(15, 24, 9), c);
            p.fillPath(triangle(28, 14, 14, 20, true), c);
            break;
        case IconKind::KeyframePrev:
            p.fillPath(triangle(6, 14, 14, 20, false), c);
            p.fillPath(diamond(33, 24, 9), c);
            break;
        case IconKind::ChapterNext:
            p.fillPath(triangle(6, 12, 15, 24, true), c);
            p.fillPath(triangle(20, 12, 15, 24, true), c);
            p.fillRect(QRectF(37, 12, 5, 24), c);
            break;
        case IconKind::ChapterPrev:
            p.fillRect(QRectF(6, 12, 5, 24), c);
            p.fillPath(triangle(13, 12, 15, 24, false), c);
            p.fillPath(triangle(27, 12, 15, 24, false), c);
            break;
        case IconKind::Add:
            p.setPen(pen);
            p.drawLine(QPointF(24, 10), QPointF(24, 38));
            p.drawLine(QPointF(10, 24), QPointF(38, 24));
            break;
        case IconKind::Remove:
            p.setPen(pen);
            p.drawLine(QPointF(10, 24), QPointF(38, 24));
            break;
        case IconKind::Rename: {
            p.setPen(pen);
            p.drawLine(QPointF(14, 34), QPointF(34, 14));
            p.drawLine(QPointF(10, 40), QPointF(18, 40));
            QPainterPath tip;
            tip.moveTo(9, 39);
            tip.lineTo(11, 31);
            tip.lineTo(17, 37);
            tip.closeSubpath();
            p.fillPath(tip, c);
            break;
        }
        case IconKind::MoveHere:
            p.setPen(pen);
            p.drawLine(QPointF(8, 24), QPointF(28, 24));
            p.fillPath(triangle(24, 15, 12, 18, true), c);
            p.drawLine(QPointF(40, 8), QPointF(40, 40));
            break;
        case IconKind::Volume:
        case IconKind::Audio:
            drawSpeaker(p, c);
            p.setPen(QPen(c, 3.5, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(QRectF(20, 15, 14, 18), -60 * 16, 120 * 16);
            if (kind == IconKind::Volume) p.drawArc(QRectF(18, 9, 24, 30), -60 * 16, 120 * 16);
            break;
        case IconKind::Muted:
            drawSpeaker(p, c);
            p.setPen(QPen(QColor(0xFF, 0x6B, 0x6B), 3.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(30, 18), QPointF(42, 30));
            p.drawLine(QPointF(42, 18), QPointF(30, 30));
            break;
        case IconKind::Subtitles:
            p.setPen(QPen(c, 3.5));
            p.drawRoundedRect(QRectF(5, 10, 38, 28), 5, 5);
            p.setPen(QPen(c, 3.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(12, 24), QPointF(26, 24));
            p.drawLine(QPointF(30, 24), QPointF(36, 24));
            p.drawLine(QPointF(12, 31), QPointF(20, 31));
            p.drawLine(QPointF(24, 31), QPointF(36, 31));
            break;
        case IconKind::SaveXml: {
            p.setPen(QPen(c, 3.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPainterPath doc;
            doc.moveTo(11, 6);
            doc.lineTo(29, 6);
            doc.lineTo(38, 15);
            doc.lineTo(38, 42);
            doc.lineTo(11, 42);
            doc.closeSubpath();
            p.drawPath(doc);
            p.drawLine(QPointF(19, 24), QPointF(15, 29));
            p.drawLine(QPointF(15, 29), QPointF(19, 34));
            p.drawLine(QPointF(30, 24), QPointF(34, 29));
            p.drawLine(QPointF(34, 29), QPointF(30, 34));
            break;
        }
        case IconKind::Export: {
            p.setPen(QPen(c, 3.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawRoundedRect(QRectF(7, 16, 34, 26), 4, 4);
            p.drawLine(QPointF(24, 6), QPointF(24, 31));
            p.drawLine(QPointF(16, 14), QPointF(24, 6));
            p.drawLine(QPointF(32, 14), QPointF(24, 6));
            break;
        }
    }
}

}  // namespace

QIcon makeIcon(IconKind kind) {
    QIcon icon;
    for (int size : {24, 48}) {
        QPixmap pm(kCanvas * size / 24, kCanvas * size / 24);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.scale(static_cast<qreal>(pm.width()) / kCanvas, static_cast<qreal>(pm.height()) / kCanvas);
        paintIcon(p, kind);
        p.end();
        icon.addPixmap(pm);
        // Disabled state: dimmed copy.
        QPixmap dim(pm.size());
        dim.fill(Qt::transparent);
        QPainter d(&dim);
        d.setOpacity(0.35);
        d.drawPixmap(0, 0, pm);
        d.end();
        icon.addPixmap(dim, QIcon::Disabled);
    }
    return icon;
}

QIcon appIcon() {
    // resources/chapter-editor.svg (compiled in via resources.qrc) is the single source of the app icon.
    // It needs Qt's SVG image plugin at runtime; without it, a painted copy of the same design is used.
    if (QImageReader::supportedImageFormats().contains("svg")) {
        QIcon svg(QStringLiteral(":/icons/chapter-editor.svg"));
        if (!svg.pixmap(64, 64).isNull()) return svg;
    }
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.scale(size / 64.0, size / 64.0);
        QLinearGradient bg(0, 0, 0, 64);
        bg.setColorAt(0, QColor(0x3A, 0x3F, 0x4B));
        bg.setColorAt(1, QColor(0x1E, 0x21, 0x28));
        QPainterPath frame;
        frame.addRoundedRect(QRectF(2, 2, 60, 60), 12, 12);
        p.fillPath(frame, bg);
        // Play symbol.
        p.fillPath(triangle(24, 12, 20, 24, true), QColor(0xF2, 0xF2, 0xF2));
        // Chapter segments.
        p.fillRect(QRectF(8, 44, 15, 10), QColor(0xA8, 0x66, 0x58));
        p.fillRect(QRectF(23, 44, 19, 10), QColor(0x8E, 0x70, 0x40));
        p.fillRect(QRectF(42, 44, 14, 10), QColor(0x5A, 0x8C, 0x3E));
        // Marker.
        p.fillRect(QRectF(41, 40, 2.5, 18), QColor(0xFF, 0xD8, 0x66));
        QPainterPath head;
        head.moveTo(37.5, 38);
        head.lineTo(46.5, 38);
        head.lineTo(42.2, 43);
        head.closeSubpath();
        p.fillPath(head, QColor(0xFF, 0xD8, 0x66));
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}
