#include "chapterlist.hpp"

#include "chapters.hpp"
#include "theme.hpp"

#include <QApplication>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace {
constexpr int kCardMargin = 4;
constexpr int kCardPadding = 8;
constexpr int kBadgeSize = 18;
}  // namespace

QString formatDuration(double seconds) {
    const int64_t totalMs = static_cast<int64_t>(std::llround(std::max(0.0, seconds) * 1000.0));
    const int64_t ms = totalMs % 1000;
    const int64_t secs = (totalMs / 1000) % 60;
    const int64_t mins = (totalMs / 60000) % 60;
    const int64_t hours = totalMs / 3600000;
    if (hours > 0) {
        return QStringLiteral("%1:%2:%3.%4")
            .arg(hours)
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'))
            .arg(ms, 3, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2.%3").arg(mins).arg(secs, 2, 10, QLatin1Char('0')).arg(ms, 3, 10, QLatin1Char('0'));
}

void ChapterListModel::setRows(std::vector<ChapterRow> rows) {
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

int ChapterListModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant ChapterListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= rowCount()) return {};
    const ChapterRow& r = rows_[static_cast<size_t>(index.row())];
    switch (role) {
        case Qt::DisplayRole:
            return r.title.isEmpty() ? r.autoTitle : r.title;
        case Qt::EditRole:
        case RawTitleRole:
            return r.title;
        case Qt::ToolTipRole:
            return tr("Double-click or F2 to rename. Leave empty for an automatic name.");
        case StartRole:
            return r.start;
        case EndRole:
            return r.end;
        case AutoTitleRole:
            return r.autoTitle;
        case LanguageRole:
            return r.language;
        default:
            return {};
    }
}

bool ChapterListModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || role != Qt::EditRole) return false;
    emit titleEdited(index.row(), value.toString());
    return true;
}

Qt::ItemFlags ChapterListModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) return Qt::NoItemFlags;
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable;
}

QRect ChapterCardDelegate::titleRect(const QRect& itemRect, const QFontMetrics& fm) {
    const QRect card = itemRect.adjusted(kCardMargin, kCardMargin / 2, -kCardMargin, -kCardMargin / 2);
    const int top = card.top() + kCardPadding + kBadgeSize + 4;
    return QRect(card.left() + kCardPadding, top, card.width() - 2 * kCardPadding, fm.height() + 4);
}

QSize ChapterCardDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& /*index*/) const {
    const QFontMetrics fm(option.font);
    const int h = kCardMargin + 2 * kCardPadding + kBadgeSize + 4 + (fm.height() + 4) + fm.height() + 2;
    return {200, h};
}

void ChapterCardDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);

    const bool selected = option.state & QStyle::State_Selected;
    const bool hovered = option.state & QStyle::State_MouseOver;
    const QColor color = chapterColor(index.row());
    const QRectF card = QRectF(option.rect).adjusted(kCardMargin, kCardMargin / 2.0, -kCardMargin, -kCardMargin / 2.0);

    QPainterPath path;
    path.addRoundedRect(card, 5, 5);
    p->fillPath(path, selected ? QColor(0x3A, 0x3A, 0x3A) : (hovered ? QColor(0x30, 0x30, 0x30) : QColor(0x28, 0x28, 0x28)));
    p->setPen(QPen(selected ? color.lighter(150) : QColor(0x3A, 0x3A, 0x3A), selected ? 2 : 1));
    p->drawPath(path);

    // Number badge.
    const QRectF badge(card.left() + kCardPadding, card.top() + kCardPadding, kBadgeSize, kBadgeSize);
    QPainterPath badgePath;
    badgePath.addRoundedRect(badge, 3, 3);
    p->fillPath(badgePath, color);
    QFont small = option.font;
    small.setPointSizeF(option.font.pointSizeF() * 0.85);
    QFont bold = small;
    bold.setBold(true);
    p->setFont(bold);
    p->setPen(Qt::white);
    p->drawText(badge, Qt::AlignCenter, QString::number(index.row() + 1));

    // Time range.
    const double start = index.data(ChapterListModel::StartRole).toDouble();
    const double end = index.data(ChapterListModel::EndRole).toDouble();
    p->setFont(small);
    p->setPen(QColor(0xD0, 0xD0, 0xD0));
    const QString range = QString::fromStdString(formatTimeDisplay(start)) + QStringLiteral("  –  ") +
                          QString::fromStdString(formatTimeDisplay(end));
    p->drawText(QRectF(badge.right() + 8, badge.top(), card.right() - badge.right() - 16, badge.height()),
                Qt::AlignVCenter | Qt::AlignLeft, range);

    // Title.
    const QFontMetrics fm(option.font);
    const QRect titleR = titleRect(option.rect, fm);
    const QString raw = index.data(ChapterListModel::RawTitleRole).toString();
    QFont titleFont = option.font;
    titleFont.setBold(!raw.isEmpty());
    titleFont.setItalic(raw.isEmpty());
    p->setFont(titleFont);
    p->setPen(raw.isEmpty() ? QColor(0x99, 0x99, 0x99) : color.lighter(175));
    const QString title = index.data(Qt::DisplayRole).toString();
    p->drawText(titleR, Qt::AlignVCenter | Qt::AlignLeft,
                QFontMetrics(titleFont).elidedText(title, Qt::ElideRight, titleR.width()));

    // Duration + language.
    p->setFont(small);
    p->setPen(QColor(0x8C, 0x8C, 0x8C));
    const QRectF info(titleR.left(), titleR.bottom() + 1, titleR.width(), QFontMetrics(small).height() + 2);
    p->drawText(info, Qt::AlignVCenter | Qt::AlignLeft, tr("Duration %1").arg(formatDuration(end - start)));
    const QString lang = index.data(ChapterListModel::LanguageRole).toString();
    if (!lang.isEmpty()) p->drawText(info, Qt::AlignVCenter | Qt::AlignRight, lang);

    p->restore();
}

QWidget* ChapterCardDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem& /*option*/,
                                           const QModelIndex& index) const {
    auto* edit = new QLineEdit(parent);
    edit->setPlaceholderText(index.data(ChapterListModel::AutoTitleRole).toString() + tr(" (automatic name)"));
    edit->setFrame(true);
    return edit;
}

void ChapterCardDelegate::setEditorData(QWidget* editor, const QModelIndex& index) const {
    auto* edit = static_cast<QLineEdit*>(editor);
    edit->setText(index.data(ChapterListModel::RawTitleRole).toString());
    edit->selectAll();
}

void ChapterCardDelegate::setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const {
    model->setData(index, static_cast<QLineEdit*>(editor)->text(), Qt::EditRole);
}

void ChapterCardDelegate::updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option,
                                               const QModelIndex& /*index*/) const {
    const QFontMetrics fm(option.font);
    editor->setGeometry(titleRect(option.rect, fm).adjusted(-3, -2, 3, 2));
}
