#ifndef CHAPTER_EDITOR_CHAPTERLIST_HPP
#define CHAPTER_EDITOR_CHAPTERLIST_HPP

#include <QAbstractListModel>
#include <QStyledItemDelegate>

#include <vector>

struct ChapterRow {
    double start = 0.0;
    double end = 0.0;
    QString title;       // Raw title; empty means auto-named.
    QString autoTitle;   // "Chapter N"
    QString language;
};

// Read-mostly model of the chapter list. Title edits are reported via titleEdited() so the owner
// can apply them through ChapterManager (keeping undo history) and then call setRows().
class ChapterListModel final : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles { StartRole = Qt::UserRole + 1, EndRole, AutoTitleRole, LanguageRole, RawTitleRole };

    using QAbstractListModel::QAbstractListModel;

    void setRows(std::vector<ChapterRow> rows);
    const std::vector<ChapterRow>& rows() const { return rows_; }

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

signals:
    void titleEdited(int row, const QString& title);

private:
    std::vector<ChapterRow> rows_;
};

// Paints each chapter as a card: number badge, time range, title, duration.
class ChapterCardDelegate final : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                          const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override;
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option,
                              const QModelIndex& index) const override;

private:
    static QRect titleRect(const QRect& itemRect, const QFontMetrics& fm);
};

QString formatDuration(double seconds);

#endif // CHAPTER_EDITOR_CHAPTERLIST_HPP
