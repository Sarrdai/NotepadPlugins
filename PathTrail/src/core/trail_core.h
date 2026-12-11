// Platform independent core of PathTrail: event log, tracker, history, search, hotspots and history import.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace trail {

// ---- paths ------------------------------------------------------------------------------------

// One clickable part of a breadcrumb: its label and the full path up to and including it.
struct PathSegment {
    std::wstring label;
    std::wstring fullPath;
};

// String based Windows path helpers (independent of the OS the tests run on).
namespace path {

// Splits "C:\a\b.txt" into C: | a | b.txt and "\\server\share\a" into \\server\share | a.
std::vector<PathSegment> split(const std::wstring& path);
// Parent folder, empty for a root.
std::wstring parent(const std::wstring& path);
std::wstring name(const std::wstring& path);
// Tabs without a file on disk ("new 1") have no folder.
bool isFilePath(const std::wstring& path);
// Key for case-insensitive maps.
std::wstring key(const std::wstring& path);

}  // namespace path

// ---- events -------------------------------------------------------------------------------------

enum class EventKind {
    Open,    // file opened in Notepad++
    Active,  // tab was active for `seconds` (written when the activation ends)
    Save,    // file saved (also covers "Save As" to a new location)
    Close,   // file closed
    Import,  // seeded once from the Notepad++ recent file list and session
};

struct TrailEvent {
    int64_t timeUtc = 0;  // seconds since 1970-01-01 UTC
    EventKind kind = EventKind::Open;
    std::wstring path;
    double seconds = 0;
};

// Append-only, tab separated event log (time, kind, seconds, path). Windows paths never contain tabs or line
// breaks, so no escaping is needed. The file is only read when the events are needed (lazy loading); events
// older than the retention are dropped then.
class TrailLog {
public:
    explicit TrailLog(std::wstring file) : file_(std::move(file)) {}

    const std::wstring& file() const { return file_; }
    bool loaded() const { return loaded_; }
    const std::vector<TrailEvent>& events() const { return events_; }

    // Loads the log once, drops expired and unreadable lines and rewrites the file if anything was dropped.
    void ensureLoaded(int64_t nowUtc, int retentionDays);
    void append(const TrailEvent& e);
    void clear();

    static std::string format(const TrailEvent& e);
    static bool parse(const std::string& line, TrailEvent& e);

private:
    void rewrite();

    std::wstring file_;
    std::vector<TrailEvent> events_;
    bool loaded_ = false;
};

// Turns Notepad++ notifications into trail events. The active tab is timed: its "active" event is written when
// another tab is activated, the file is closed or Notepad++ shuts down.
class Tracker {
public:
    Tracker(TrailLog& log, std::function<int64_t()> clock) : log_(log), clock_(std::move(clock)) {}

    std::function<void()> changed;  // raised after an event was written

    void opened(const std::wstring& path);
    void saved(const std::wstring& path);
    void closing(const std::wstring& path);
    void activated(const std::wstring& path);
    void endActivation();  // writes the running activation, e.g. at shutdown

private:
    void write(EventKind kind, const std::wstring& path);
    void append(const TrailEvent& e);

    TrailLog& log_;
    std::function<int64_t()> clock_;
    std::wstring activePath_;
    int64_t activeSinceUtc_ = 0;
};

// ---- read models --------------------------------------------------------------------------------

struct FileEntry {
    std::wstring path;
    int64_t lastUtc = 0;
    int opens = 0;
    double seconds = 0;
    double score = 0;
};

struct DayGroup {
    int64_t day = 0;  // days since 1970-01-01 (local time)
    std::vector<FileEntry> files;
};

struct FolderEntry {
    std::wstring path;
    double score = 0;
    int64_t lastUtc = 0;
    int files = 0;             // distinct files touched below the folder
    int activeSubfolders = 0;  // subfolders with a significant share of the activity
};

struct HotspotOptions {
    double halfLifeHours = 24;
    double significantShare = 0.1;  // minimum share of a folder's score for a child to count as active
    double dominantShare = 0.8;     // no project if one child (or the direct files) carries this share alone
    int minDepth = 2;               // path depth (drive root = 1) below which folders never count as projects
    size_t maxResults = 15;
};

struct Hotspots {
    std::vector<FolderEntry> projects;        // activity spread over several active subfolders
    std::vector<FolderEntry> workingFolders;  // most activity on the files directly inside
};

double weight(const TrailEvent& e);
double frecency(const TrailEvent& e, int64_t nowUtc, double halfLifeHours);

// Case-insensitive substring search: every whitespace separated term must occur in the path. Returns false for
// no match; `score` counts the terms found in the file name.
bool matchPath(const std::wstring& path, const std::wstring& query, double& score);

// Files grouped by local day, newest day and newest file first. A file appears once per day.
std::vector<DayGroup> history(const std::vector<TrailEvent>& events, const std::function<int64_t(int64_t)>& toLocal);
// Distinct files matching the query, best match first, then by frecency.
std::vector<FileEntry> search(const std::vector<TrailEvent>& events, const std::wstring& query, int64_t nowUtc,
                              double halfLifeHours, size_t maxResults = 200);
Hotspots findHotspots(const std::vector<TrailEvent>& events, int64_t nowUtc, const HotspotOptions& options);

// ---- Notepad++ history import --------------------------------------------------------------------

// Recent files (config.xml, newest first), then session files (session.xml) not already listed. Missing or
// broken files yield nothing.
std::vector<std::wstring> readNppHistory(const std::wstring& configXml, const std::wstring& sessionXml);
// Import events with descending times, so the order of the recent file list is kept.
std::vector<TrailEvent> importEvents(const std::vector<std::wstring>& paths, int64_t nowUtc);

// File names inside <container> elements of an XML document (attribute "filename" of <File> elements).
// Returns false if the document is not well-formed.
bool xmlFileNames(const std::string& xml, const char* container, std::vector<std::wstring>& out);

// Reads a whole file ("" if it cannot be read).
std::string readFile(const std::wstring& path);

}  // namespace trail
