#ifndef CHAPTER_EDITOR_KEYFRAMES_HPP
#define CHAPTER_EDITOR_KEYFRAMES_HPP

#include <functional>
#include <string>
#include <vector>

struct KeyframeScanResult {
    std::vector<double> times;  // Sorted, unique keyframe timestamps (seconds, container time base).
    bool fromIndex = false;     // True if read from the container index (MKV cues / MP4 stss).
    bool cancelled = false;
    std::string error;
};

// Called with 0..100 during a packet scan. Return false to cancel.
using KeyframeProgressCallback = std::function<bool(int percent)>;

// Collects the keyframe timestamps of the file's main video stream. Uses the container index when
// it covers the whole file, otherwise scans all packets (no decoding). Safe to call on any thread.
KeyframeScanResult scanKeyframes(const std::string& utf8Path, const KeyframeProgressCallback& progress = {});

// Returns the keyframe nearest to `t` (or `t` itself if the list is empty).
double nearestKeyframe(const std::vector<double>& keyframes, double t);

#endif // CHAPTER_EDITOR_KEYFRAMES_HPP
