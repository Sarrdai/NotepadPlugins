#include "trail_core.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "text.h"

namespace trail {

// =================================================================================================
// paths
// =================================================================================================

namespace path {

std::vector<PathSegment> split(const std::wstring& path) {
    std::vector<PathSegment> result;
    if (path.empty()) return result;

    std::wstring normalized = path;
    std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
    size_t start = 0;
    std::wstring root;
    if (normalized.compare(0, 2, L"\\\\") == 0) {
        // UNC: the share is the root, \\server alone cannot be opened.
        const size_t server = normalized.find(L'\\', 2);
        const size_t share = server == std::wstring::npos ? std::wstring::npos : normalized.find(L'\\', server + 1);
        if (share == std::wstring::npos) {
            root = normalized;
            while (!root.empty() && root.back() == L'\\') root.pop_back();
            start = normalized.size();
        } else {
            root = normalized.substr(0, share);
            start = share + 1;
        }
        result.push_back({root, root});
    } else {
        const size_t first = normalized.find(L'\\');
        root = first == std::wstring::npos ? normalized : normalized.substr(0, first);
        start = first == std::wstring::npos ? normalized.size() : first + 1;
        // A drive root is only a valid folder with its backslash ("C:" is the current dir of C).
        const bool drive = !root.empty() && root.back() == L':';
        result.push_back({root, drive ? root + L"\\" : root});
    }

    std::wstring current = root;
    size_t pos = start;
    while (pos <= normalized.size()) {
        size_t end = normalized.find(L'\\', pos);
        if (end == std::wstring::npos) end = normalized.size();
        if (end > pos) {
            const std::wstring part = normalized.substr(pos, end - pos);
            current += L"\\" + part;
            result.push_back({part, current});
        }
        pos = end + 1;
    }
    return result;
}

std::wstring parent(const std::wstring& path) {
    const auto segments = split(path);
    return segments.size() < 2 ? std::wstring() : segments[segments.size() - 2].fullPath;
}

std::wstring name(const std::wstring& path) {
    const auto segments = split(path);
    return segments.empty() ? path : segments.back().label;
}

bool isFilePath(const std::wstring& path) {
    if (path.empty()) return false;
    if (path.compare(0, 2, L"\\\\") == 0) return true;
    return path.size() > 2 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

std::wstring key(const std::wstring& path) {
    return text::folded(path);
}

}  // namespace path

// =================================================================================================
// log
// =================================================================================================

namespace {

const char* kindName(EventKind kind) {
    switch (kind) {
        case EventKind::Open:
            return "open";
        case EventKind::Active:
            return "active";
        case EventKind::Save:
            return "save";
        case EventKind::Close:
            return "close";
        case EventKind::Import:
            return "import";
    }
    return "open";
}

bool parseKind(std::string s, EventKind& kind) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "open")
        kind = EventKind::Open;
    else if (s == "active")
        kind = EventKind::Active;
    else if (s == "save")
        kind = EventKind::Save;
    else if (s == "close")
        kind = EventKind::Close;
    else if (s == "import")
        kind = EventKind::Import;
    else
        return false;
    return true;
}

// Locale independent decimal parser ("12.3", "-0.5", "90").
bool parseDecimal(const std::string& s, double& value) {
    if (s.empty()) return false;
    size_t i = 0;
    bool negative = false;
    if (s[i] == '-' || s[i] == '+') negative = s[i++] == '-';
    double result = 0;
    bool digits = false;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        result = result * 10 + (s[i++] - '0');
        digits = true;
    }
    if (i < s.size() && s[i] == '.') {
        ++i;
        double scale = 0.1;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            result += (s[i++] - '0') * scale;
            scale /= 10;
            digits = true;
        }
    }
    if (!digits || i != s.size()) return false;
    value = negative ? -result : result;
    return true;
}

std::filesystem::path fsPath(const std::wstring& p) {
    return std::filesystem::path(p);
}

void writeAll(const std::wstring& file, const std::string& content, bool append) {
    std::error_code ec;
    const auto target = fsPath(file);
    if (target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), ec);
    std::ofstream out(target, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

}  // namespace

std::string readFile(const std::wstring& path) {
    if (path.empty()) return {};
    std::ifstream in(fsPath(path), std::ios::binary);
    if (!in) return {};
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::string TrailLog::format(const TrailEvent& e) {
    const std::wstring seconds = text::jsonNumber(std::round(e.seconds * 10) / 10, 1);
    return timeutil::formatIsoUtc(e.timeUtc) + "\t" + kindName(e.kind) + "\t" + text::toUtf8(seconds) + "\t" +
           text::toUtf8(e.path);
}

bool TrailLog::parse(const std::string& line, TrailEvent& e) {
    size_t t1 = line.find('\t');
    if (t1 == std::string::npos) return false;
    size_t t2 = line.find('\t', t1 + 1);
    if (t2 == std::string::npos) return false;
    size_t t3 = line.find('\t', t2 + 1);
    if (t3 == std::string::npos || t3 + 1 >= line.size()) return false;

    TrailEvent result;
    if (!timeutil::parseIsoUtc(line.substr(0, t1), result.timeUtc)) return false;
    if (!parseKind(line.substr(t1 + 1, t2 - t1 - 1), result.kind)) return false;
    if (!parseDecimal(line.substr(t2 + 1, t3 - t2 - 1), result.seconds)) return false;
    result.path = text::fromUtf8(line.substr(t3 + 1));
    e = std::move(result);
    return true;
}

void TrailLog::ensureLoaded(int64_t nowUtc, int retentionDays) {
    if (loaded_) return;
    loaded_ = true;
    // Events appended before the first load are part of the file as well.
    events_.clear();

    std::string content = readFile(file_);
    if (content.empty()) return;
    if (content.compare(0, 3, "\xEF\xBB\xBF") == 0) content.erase(0, 3);

    const int64_t cutoff = nowUtc - static_cast<int64_t>(std::max(1, retentionDays)) * 86400;
    size_t lines = 0;
    size_t pos = 0;
    while (pos < content.size()) {
        size_t end = content.find('\n', pos);
        if (end == std::string::npos) end = content.size();
        std::string line = content.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        ++lines;
        TrailEvent e;
        if (parse(line, e) && e.timeUtc >= cutoff) events_.push_back(std::move(e));
        pos = end + 1;
    }
    if (events_.size() != lines) rewrite();
}

void TrailLog::append(const TrailEvent& e) {
    if (loaded_) events_.push_back(e);
    writeAll(file_, format(e) + "\n", true);
}

void TrailLog::clear() {
    events_.clear();
    loaded_ = true;
    std::error_code ec;
    std::filesystem::remove(fsPath(file_), ec);
}

void TrailLog::rewrite() {
    std::string content;
    for (const auto& e : events_) content += format(e) + "\n";
    const std::wstring temp = file_ + L".tmp";
    writeAll(temp, content, false);
    std::error_code ec;
    std::filesystem::copy_file(fsPath(temp), fsPath(file_), std::filesystem::copy_options::overwrite_existing, ec);
    std::filesystem::remove(fsPath(temp), ec);
}

// =================================================================================================
// tracker
// =================================================================================================

namespace {
constexpr double kMinActiveSeconds = 2;  // shorter activations are tab switching on the way to another tab
}

void Tracker::opened(const std::wstring& p) {
    write(EventKind::Open, p);
}

void Tracker::saved(const std::wstring& p) {
    // "Save As" moves the active tab to a new path.
    if (!p.empty() && !activePath_.empty() && !text::equalsNoCase(p, activePath_)) activated(p);
    write(EventKind::Save, p);
}

void Tracker::closing(const std::wstring& p) {
    if (!p.empty() && text::equalsNoCase(p, activePath_)) endActivation();
    write(EventKind::Close, p);
}

void Tracker::activated(const std::wstring& p) {
    if (!p.empty() && text::equalsNoCase(p, activePath_)) return;
    endActivation();
    activePath_ = path::isFilePath(p) ? p : std::wstring();
    activeSinceUtc_ = clock_();
}

void Tracker::endActivation() {
    if (activePath_.empty()) return;
    const double seconds = static_cast<double>(clock_() - activeSinceUtc_);
    TrailEvent e;
    e.timeUtc = activeSinceUtc_;
    e.kind = EventKind::Active;
    e.path = activePath_;
    e.seconds = seconds;
    activePath_.clear();
    if (seconds >= kMinActiveSeconds) append(e);
}

void Tracker::write(EventKind kind, const std::wstring& p) {
    if (!path::isFilePath(p)) return;
    TrailEvent e;
    e.timeUtc = clock_();
    e.kind = kind;
    e.path = p;
    append(e);
}

void Tracker::append(const TrailEvent& e) {
    log_.append(e);
    if (changed) changed();
}

// =================================================================================================
// read models
// =================================================================================================

double weight(const TrailEvent& e) {
    switch (e.kind) {
        case EventKind::Open:
        case EventKind::Save:
            return 1;
        case EventKind::Import:
            return 0.5;
        case EventKind::Active:
            return 0.2 + 0.8 * std::min(e.seconds, 600.0) / 600;  // saturates after 10 minutes
        default:
            return 0;
    }
}

double frecency(const TrailEvent& e, int64_t nowUtc, double halfLifeHours) {
    const double ageHours = std::max(0.0, static_cast<double>(nowUtc - e.timeUtc) / 3600.0);
    return weight(e) * std::pow(0.5, ageHours / std::max(0.1, halfLifeHours));
}

bool matchPath(const std::wstring& p, const std::wstring& query, double& score) {
    std::vector<std::wstring> terms;
    std::wstring current;
    for (const wchar_t c : query) {
        if (std::iswspace(c)) {
            if (!current.empty()) terms.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    if (!current.empty()) terms.push_back(current);
    if (terms.empty()) return false;

    const std::wstring fileName = path::name(p);
    score = 0;
    for (const auto& term : terms) {
        if (!text::containsNoCase(p, term)) return false;
        if (text::containsNoCase(fileName, term)) score += 1;  // prefer file name hits
    }
    return true;
}

namespace {

// Groups events by path (first appearance order) into file entries.
std::vector<FileEntry> summarize(const std::vector<const TrailEvent*>& events, bool withScore, int64_t nowUtc,
                                 double halfLifeHours) {
    std::vector<FileEntry> files;
    std::unordered_map<std::wstring, size_t> index;
    std::vector<int64_t> lastTimes;
    for (const TrailEvent* e : events) {
        const std::wstring k = path::key(e->path);
        auto it = index.find(k);
        if (it == index.end()) {
            it = index.emplace(k, files.size()).first;
            files.push_back(FileEntry{});
            files.back().lastUtc = std::numeric_limits<int64_t>::min();
        }
        FileEntry& f = files[it->second];
        if (e->timeUtc >= f.lastUtc) {  // latest event (and latest spelling of the path)
            f.lastUtc = e->timeUtc;
            f.path = e->path;
        }
        if (e->kind == EventKind::Open) ++f.opens;
        if (e->kind == EventKind::Active) f.seconds += e->seconds;
        if (withScore) f.score += frecency(*e, nowUtc, halfLifeHours);
    }
    return files;
}

}  // namespace

std::vector<DayGroup> history(const std::vector<TrailEvent>& events, const std::function<int64_t(int64_t)>& toLocal) {
    std::vector<int64_t> dayOrder;
    std::unordered_map<int64_t, std::vector<const TrailEvent*>> byDay;
    for (const auto& e : events) {
        if (!path::isFilePath(e.path)) continue;
        const int64_t day = timeutil::floorDiv(toLocal(e.timeUtc), 86400);
        auto& list = byDay[day];
        if (list.empty()) dayOrder.push_back(day);
        list.push_back(&e);
    }
    std::sort(dayOrder.begin(), dayOrder.end(), std::greater<int64_t>());

    std::vector<DayGroup> result;
    for (const int64_t day : dayOrder) {
        DayGroup group;
        group.day = day;
        group.files = summarize(byDay[day], false, 0, 1);
        std::stable_sort(group.files.begin(), group.files.end(),
                         [](const FileEntry& a, const FileEntry& b) { return a.lastUtc > b.lastUtc; });
        result.push_back(std::move(group));
    }
    return result;
}

std::vector<FileEntry> search(const std::vector<TrailEvent>& events, const std::wstring& query, int64_t nowUtc,
                              double halfLifeHours, size_t maxResults) {
    std::vector<const TrailEvent*> fileEvents;
    for (const auto& e : events) {
        if (path::isFilePath(e.path)) fileEvents.push_back(&e);
    }
    std::vector<std::pair<FileEntry, double>> hits;
    for (auto& f : summarize(fileEvents, true, nowUtc, halfLifeHours)) {
        double match = 0;
        if (matchPath(f.path, query, match)) hits.emplace_back(std::move(f), match);
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        if (a.first.score != b.first.score) return a.first.score > b.first.score;
        return a.first.lastUtc > b.first.lastUtc;
    });
    std::vector<FileEntry> result;
    for (size_t i = 0; i < hits.size() && i < maxResults; ++i) result.push_back(std::move(hits[i].first));
    return result;
}

namespace {

struct FolderNode {
    std::wstring path;
    int depth = 0;
    double score = 0;
    double directScore = 0;
    int64_t lastUtc = std::numeric_limits<int64_t>::min();
    std::unordered_set<std::wstring> files;
    std::vector<FolderNode*> children;
};

int activeSubfolders(const FolderNode& node, const HotspotOptions& options) {
    int count = 0;
    for (const FolderNode* child : node.children) {
        if (child->score >= options.significantShare * node.score) ++count;
    }
    return count;
}

bool isProject(const FolderNode& node, const HotspotOptions& options) {
    if (node.depth < options.minDepth || node.score <= 0) return false;
    if (node.directScore >= options.dominantShare * node.score) return false;
    for (const FolderNode* child : node.children) {
        if (child->score >= options.dominantShare * node.score) return false;
    }
    return activeSubfolders(node, options) >= 2;
}

double topmostDescendantScore(const FolderNode& node, const std::unordered_set<const FolderNode*>& set) {
    double sum = 0;
    for (const FolderNode* child : node.children) {
        sum += set.count(child) ? child->score : topmostDescendantScore(*child, set);
    }
    return sum;
}

FolderEntry toEntry(const FolderNode& n, const HotspotOptions& options, double score) {
    FolderEntry entry;
    entry.path = n.path;
    entry.score = score;
    entry.lastUtc = n.lastUtc;
    entry.files = static_cast<int>(n.files.size());
    entry.activeSubfolders = activeSubfolders(n, options);
    return entry;
}

}  // namespace

Hotspots findHotspots(const std::vector<TrailEvent>& events, int64_t nowUtc, const HotspotOptions& options) {
    FolderNode root;
    std::vector<std::unique_ptr<FolderNode>> nodes;  // insertion order
    std::unordered_map<std::wstring, FolderNode*> byKey;

    for (const auto& e : events) {
        if (!path::isFilePath(e.path)) continue;
        const double w = frecency(e, nowUtc, options.halfLifeHours);
        const std::wstring fileKey = path::key(e.path);
        FolderNode* parent = &root;
        const auto segments = path::split(e.path);
        for (size_t i = 0; i + 1 < segments.size(); ++i) {
            const std::wstring& folder = segments[i].fullPath;
            const std::wstring k = path::key(folder);
            FolderNode* node = nullptr;
            const auto it = byKey.find(k);
            if (it == byKey.end()) {
                nodes.push_back(std::make_unique<FolderNode>());
                node = nodes.back().get();
                node->path = folder;
                node->depth = static_cast<int>(i) + 1;
                byKey.emplace(k, node);
                parent->children.push_back(node);
            } else {
                node = it->second;
            }
            node->score += w;
            node->files.insert(fileKey);
            if (e.timeUtc > node->lastUtc) node->lastUtc = e.timeUtc;
            if (i + 2 == segments.size()) node->directScore += w;
            parent = node;
        }
    }

    std::vector<const FolderNode*> projects;
    for (const auto& n : nodes) {
        if (isProject(*n, options)) projects.push_back(n.get());
    }
    const std::unordered_set<const FolderNode*> projectSet(projects.begin(), projects.end());

    Hotspots result;
    // A project whose activity is (almost) fully explained by sub-projects is just their common parent.
    std::vector<const FolderNode*> kept;
    for (const FolderNode* p : projects) {
        if (topmostDescendantScore(*p, projectSet) < options.dominantShare * p->score) kept.push_back(p);
    }
    std::stable_sort(kept.begin(), kept.end(),
                     [](const FolderNode* a, const FolderNode* b) { return a->score > b->score; });
    for (size_t i = 0; i < kept.size() && i < options.maxResults; ++i)
        result.projects.push_back(toEntry(*kept[i], options, kept[i]->score));

    std::vector<const FolderNode*> working;
    for (const auto& n : nodes) {
        if (n->directScore > 0) working.push_back(n.get());
    }
    std::stable_sort(working.begin(), working.end(),
                     [](const FolderNode* a, const FolderNode* b) { return a->directScore > b->directScore; });
    for (size_t i = 0; i < working.size() && i < options.maxResults; ++i)
        result.workingFolders.push_back(toEntry(*working[i], options, working[i]->directScore));
    return result;
}

// =================================================================================================
// Notepad++ history import
// =================================================================================================

namespace {

std::string decodeEntities(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out += s[i];
            continue;
        }
        const size_t end = s.find(';', i);
        if (end == std::string::npos) {
            out += s[i];
            continue;
        }
        const std::string name = s.substr(i + 1, end - i - 1);
        if (name == "amp") {
            out += '&';
        } else if (name == "lt") {
            out += '<';
        } else if (name == "gt") {
            out += '>';
        } else if (name == "quot") {
            out += '"';
        } else if (name == "apos") {
            out += '\'';
        } else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const unsigned long cp = std::strtoul(name.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10);
            out += text::toUtf8(std::wstring(1, static_cast<wchar_t>(cp)));
        } else {
            out += s.substr(i, end - i + 1);
        }
        i = end;
    }
    return out;
}

bool isNameChar(char c) {
    return c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '/' && c != '>' && c != '=' && c != '\0';
}

}  // namespace

bool xmlFileNames(const std::string& xml, const char* container, std::vector<std::wstring>& out) {
    std::vector<std::string> open;
    int containerDepth = 0;
    bool sawRoot = false;
    size_t i = 0;
    const size_t n = xml.size();
    while (true) {
        i = xml.find('<', i);
        if (i == std::string::npos) break;
        if (xml.compare(i, 4, "<!--") == 0) {
            const size_t end = xml.find("-->", i + 4);
            if (end == std::string::npos) return false;
            i = end + 3;
            continue;
        }
        if (xml.compare(i, 9, "<![CDATA[") == 0) {
            const size_t end = xml.find("]]>", i + 9);
            if (end == std::string::npos) return false;
            i = end + 3;
            continue;
        }
        if (xml.compare(i, 2, "<?") == 0) {
            const size_t end = xml.find("?>", i + 2);
            if (end == std::string::npos) return false;
            i = end + 2;
            continue;
        }
        if (xml.compare(i, 2, "<!") == 0) {
            const size_t end = xml.find('>', i + 2);
            if (end == std::string::npos) return false;
            i = end + 1;
            continue;
        }
        if (xml.compare(i, 2, "</") == 0) {
            const size_t end = xml.find('>', i + 2);
            if (end == std::string::npos) return false;
            std::string name = xml.substr(i + 2, end - i - 2);
            while (!name.empty() &&
                   (name.back() == ' ' || name.back() == '\t' || name.back() == '\r' || name.back() == '\n'))
                name.pop_back();
            if (open.empty() || open.back() != name) return false;
            open.pop_back();
            if (name == container) --containerDepth;
            i = end + 1;
            continue;
        }

        // start tag
        size_t p = i + 1;
        const size_t nameStart = p;
        while (p < n && isNameChar(xml[p])) ++p;
        const std::string name = xml.substr(nameStart, p - nameStart);
        if (name.empty()) return false;
        if (open.empty() && sawRoot) return false;  // a second root element
        std::string fileName;
        bool hasFileName = false;
        bool empty = false;
        while (true) {
            while (p < n && (xml[p] == ' ' || xml[p] == '\t' || xml[p] == '\r' || xml[p] == '\n')) ++p;
            if (p >= n) return false;
            if (xml[p] == '/') {
                if (p + 1 >= n || xml[p + 1] != '>') return false;
                empty = true;
                p += 2;
                break;
            }
            if (xml[p] == '>') {
                ++p;
                break;
            }
            const size_t attrStart = p;
            while (p < n && isNameChar(xml[p])) ++p;
            const std::string attr = xml.substr(attrStart, p - attrStart);
            while (p < n && (xml[p] == ' ' || xml[p] == '\t' || xml[p] == '\r' || xml[p] == '\n')) ++p;
            if (attr.empty() || p >= n || xml[p] != '=') return false;
            ++p;
            while (p < n && (xml[p] == ' ' || xml[p] == '\t' || xml[p] == '\r' || xml[p] == '\n')) ++p;
            if (p >= n || (xml[p] != '"' && xml[p] != '\'')) return false;
            const char quote = xml[p++];
            const size_t valueEnd = xml.find(quote, p);
            if (valueEnd == std::string::npos) return false;
            if (attr == "filename") {
                fileName = decodeEntities(xml.substr(p, valueEnd - p));
                hasFileName = true;
            }
            p = valueEnd + 1;
        }
        if (name == "File" && containerDepth > 0 && hasFileName) out.push_back(text::fromUtf8(fileName));
        if (!empty) {
            open.push_back(name);
            if (name == container) ++containerDepth;
        }
        sawRoot = true;
        i = p;
    }
    return sawRoot && open.empty();
}

std::vector<std::wstring> readNppHistory(const std::wstring& configXml, const std::wstring& sessionXml) {
    std::vector<std::wstring> paths;
    std::unordered_set<std::wstring> seen;
    auto addFrom = [&](const std::wstring& file, const char* container) {
        std::string content = readFile(file);
        if (content.compare(0, 3, "\xEF\xBB\xBF") == 0) content.erase(0, 3);
        std::vector<std::wstring> names;
        if (!xmlFileNames(content, container, names)) return;  // locked or broken files are simply skipped
        for (const auto& name : names) {
            if (path::isFilePath(name) && seen.insert(path::key(name)).second) paths.push_back(name);
        }
    };
    addFrom(configXml, "History");
    addFrom(sessionXml, "Session");
    return paths;
}

std::vector<TrailEvent> importEvents(const std::vector<std::wstring>& paths, int64_t nowUtc) {
    std::vector<TrailEvent> events;
    for (size_t i = 0; i < paths.size(); ++i) {
        TrailEvent e;
        e.timeUtc = nowUtc - static_cast<int64_t>(i) * 60;
        e.kind = EventKind::Import;
        e.path = paths[i];
        events.push_back(std::move(e));
    }
    return events;
}

}  // namespace trail
