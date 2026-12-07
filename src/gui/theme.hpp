#ifndef CHAPTER_EDITOR_THEME_HPP
#define CHAPTER_EDITOR_THEME_HPP

#include <QColor>

class QApplication;

// Muted segment colors (LosslessCut-like), shared by the timeline and the chapter list.
inline QColor chapterColor(int index) {
    static const QColor kPalette[] = {
        QColor(0xA8, 0x66, 0x58), QColor(0x8E, 0x70, 0x40), QColor(0x5A, 0x8C, 0x3E),
        QColor(0x3F, 0x7C, 0x8C), QColor(0x6B, 0x5E, 0x9C), QColor(0x9C, 0x5A, 0x7E),
        QColor(0x8C, 0x84, 0x3A), QColor(0x3E, 0x8C, 0x6C),
    };
    constexpr int kCount = static_cast<int>(sizeof(kPalette) / sizeof(kPalette[0]));
    return kPalette[((index % kCount) + kCount) % kCount];
}

// Applies the dark Fusion theme used on every platform.
void applyDarkTheme(QApplication& app);

#endif // CHAPTER_EDITOR_THEME_HPP
