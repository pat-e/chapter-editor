#ifndef CHAPTER_EDITOR_ICONS_HPP
#define CHAPTER_EDITOR_ICONS_HPP

#include <QIcon>

enum class IconKind {
    Play, Pause, FramePrev, FrameNext, KeyframePrev, KeyframeNext, ChapterPrev, ChapterNext,
    Add, Remove, Rename, MoveHere, Volume, Muted, Audio, Subtitles, SaveXml, Export,
};

// Vector icons drawn with QPainter so they look identical on every platform and theme.
QIcon makeIcon(IconKind kind);

// The application icon (same artwork as resources/chapter-editor.svg).
QIcon appIcon();

#endif // CHAPTER_EDITOR_ICONS_HPP
