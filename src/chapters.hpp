#ifndef CHAPTER_EDITOR_CHAPTERS_HPP
#define CHAPTER_EDITOR_CHAPTERS_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct Chapter {
    double time = 0.0;
    std::string title;     // Empty means auto-generated ("Chapter N")
    std::string language;  // Empty means default language (e.g. "eng")

    bool operator==(const Chapter& other) const {
        return time == other.time && title == other.title && language == other.language;
    }
    bool operator!=(const Chapter& other) const { return !(*this == other); }
};

// Chapters closer together than this are treated as the same marker.
constexpr double kChapterDedupToleranceSec = 0.1;

// Converts seconds to Matroska XML format HH:MM:SS.nnnnnnnnn using integer nanosecond rounding.
std::string formatTimeXML(double totalSeconds);

// Converts seconds to display format HH:MM:SS.mmm using integer millisecond rounding.
std::string formatTimeDisplay(double totalSeconds);

// Parses HH:MM:SS[.fraction] into seconds (locale-independent). Returns false if malformed.
bool parseTime(const std::string& timeStr, double& outSeconds);

// Escapes special XML characters (&, <, >, ", ').
std::string xmlEscape(const std::string& input);

// Unescapes standard XML entities and decimal/hex numeric character references in a single pass.
std::string xmlUnescape(const std::string& input);

// Returns true only if title strictly matches "Chapter <digits>" (e.g., "Chapter 1").
bool isGenericChapterTitle(const std::string& title);

// Sorts chapters by time and deduplicates entries within dedupTolerance, preserving non-empty metadata.
void sanitizeChapters(std::vector<Chapter>& chapters, double dedupTolerance = kChapterDedupToleranceSec);

// Exports chapters to a Matroska XML file. The file is written to a temporary sibling and then
// renamed over the target, so a failed write never leaves a truncated/corrupted XML behind.
bool exportXML(const std::vector<Chapter>& chapters,
               const std::string& filename,
               const std::string& defaultLang,
               std::string& errorMsg);

// Loads and merges chapters from a Matroska XML file into `chapters`.
bool loadXML(std::vector<Chapter>& chapters,
             const std::string& filename,
             int& loadedCount,
             std::string& errorMsg);

// Escapes text for safe inclusion inside mpv's osd-status-msg (escapes '\', '$', and newlines).
std::string escapeMpvOsdText(const std::string& text);

// Appends a Unicode codepoint encoded as UTF-8.
void appendUtf8(std::string& out, uint32_t codepoint);

// Removes the last UTF-8 codepoint from a string.
void popLastUtf8Codepoint(std::string& str);

// Manages chapter markers along with bounded undo/redo history.
//
// Every distinct chapter state carries a revision number. Undo/redo restore the revision of the
// state they return to, so callers can detect unsaved edits by comparing revision() against the
// revision that was last written to disk (undoing back to the saved state clears "unsaved").
class ChapterManager {
public:
    static constexpr size_t kMaxUndoHistory = 100;

    enum class MoveResult {
        Moved,
        Unchanged,     // Target time equals the chapter's current time.
        Collision,     // Another chapter already sits at (or within tolerance of) the target time.
        InvalidIndex
    };

    const std::vector<Chapter>& chapters() const { return chapters_; }
    uint64_t revision() const { return revision_; }

    // Replaces all chapters. With recordUndo=false the history is reset (used for initial load).
    void replaceAll(std::vector<Chapter> next, bool recordUndo = false);

    std::string displayTitle(size_t index) const;
    int findActiveChapterIndex(double timeSec) const;
    int findNearestChapterIndex(double timeSec, double maxDistance) const;

    // Returns false (and records nothing) if a chapter already exists at this time.
    bool addChapter(double timeSec, const std::string& title = "", const std::string& lang = "");
    bool removeNearestChapter(double timeSec, double tolerance, Chapter& removedOut);
    bool removeChapterAt(int index);
    // Removes all chapters (recorded as one undoable step).
    bool clearAll();
    MoveResult moveChapter(int index, double newTime);
    // Returns true only if the stored title actually changed.
    bool renameChapter(int index, const std::string& newTitle);
    // Returns false on read errors. Records an undo step only if the merge changed anything.
    bool mergeFromXML(const std::string& filename, int& loadedCount, std::string& errorMsg);

    bool canUndo() const { return !undoStack_.empty(); }
    bool canRedo() const { return !redoStack_.empty(); }
    bool undo();
    bool redo();

private:
    struct Snapshot {
        std::vector<Chapter> chapters;
        uint64_t revision = 0;
    };

    // Stores `next` as the new current state (recording undo history) if it differs from the current one.
    bool commit(std::vector<Chapter> next);

    std::vector<Chapter> chapters_;
    uint64_t revision_ = 0;
    uint64_t nextRevision_ = 1;
    std::vector<Snapshot> undoStack_;
    std::vector<Snapshot> redoStack_;
};

#endif // CHAPTER_EDITOR_CHAPTERS_HPP
