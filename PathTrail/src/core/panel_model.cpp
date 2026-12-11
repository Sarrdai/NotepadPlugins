#include "panel_model.h"

#include <cmath>
#include <limits>

#include "text.h"

namespace trail {

namespace {

std::wstring iso(int64_t utc) {
    const std::string s = timeutil::formatIsoUtc(utc);
    return text::jsonString(std::wstring(s.begin(), s.end()));
}

std::wstring segmentsJson(const std::wstring& p) {
    std::wstring json = L"[";
    bool first = true;
    for (const auto& s : path::split(p)) {
        if (!first) json += L",";
        first = false;
        json += L"{\"label\":" + text::jsonString(s.label) + L",\"path\":" + text::jsonString(s.fullPath) + L"}";
    }
    return json + L"]";
}

std::wstring fileJson(const FileEntry& f) {
    return L"{\"path\":" + text::jsonString(f.path) + L",\"segments\":" + segmentsJson(f.path) + L",\"last\":" +
           iso(f.lastUtc) + L",\"opens\":" + std::to_wstring(f.opens) + L",\"seconds\":" +
           text::jsonNumber(std::round(f.seconds), 0) + L"}";
}

std::wstring folderJson(const FolderEntry& f) {
    return L"{\"path\":" + text::jsonString(f.path) + L",\"segments\":" + segmentsJson(f.path) + L",\"last\":" +
           iso(f.lastUtc) + L",\"files\":" + std::to_wstring(f.files) + L",\"subfolders\":" +
           std::to_wstring(f.activeSubfolders) + L",\"score\":" + text::jsonNumber(f.score, 2) + L"}";
}

template <typename T, typename F>
std::wstring list(const std::vector<T>& items, F toJson) {
    std::wstring json = L"[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) json += L",";
        json += toJson(items[i]);
    }
    return json + L"]";
}

}  // namespace

std::wstring dataMessage(const std::vector<TrailEvent>& events, const PanelQuery& query,
                         std::vector<std::wstring>* shownPaths) {
    const int64_t now = query.nowUtc;
    int64_t since = std::numeric_limits<int64_t>::min();
    if (query.range == L"today") {
        const int64_t local = query.toLocal(now);
        since = timeutil::floorDiv(local, 86400) * 86400 - (local - now);  // local midnight in UTC
    } else if (query.range == L"week") {
        since = now - 7 * 86400;
    }
    std::vector<TrailEvent> recent;
    for (const auto& e : events) {
        if (e.timeUtc >= since) recent.push_back(e);
    }
    HotspotOptions options;
    options.halfLifeHours = query.halfLifeHours;
    const Hotspots spots = findHotspots(recent, now, options);

    std::wstring historyJson = L"[";
    bool firstDay = true;
    for (const auto& day : history(events, query.toLocal)) {
        if (!firstDay) historyJson += L",";
        firstDay = false;
        historyJson += L"{\"day\":" + text::jsonString(timeutil::formatDate(day.day)) + L",\"files\":" +
                       list(day.files, fileJson) + L"}";
        if (shownPaths) {
            for (const auto& f : day.files) shownPaths->push_back(f.path);
        }
    }
    historyJson += L"]";

    return L"{\"type\":\"data\",\"range\":" + text::jsonString(query.range) + L",\"history\":" + historyJson +
           L",\"projects\":" + list(spots.projects, folderJson) + L",\"working\":" +
           list(spots.workingFolders, folderJson) + L"}";
}

std::wstring searchMessage(const std::vector<TrailEvent>& events, const std::wstring& searchText,
                           const PanelQuery& query, std::vector<std::wstring>* shownPaths) {
    std::vector<FileEntry> results;
    if (!text::trim(searchText).empty()) results = search(events, searchText, query.nowUtc, query.halfLifeHours);
    if (shownPaths) {
        for (const auto& f : results) shownPaths->push_back(f.path);
    }
    return L"{\"type\":\"search\",\"query\":" + text::jsonString(searchText) + L",\"results\":" +
           list(results, fileJson) + L"}";
}

std::wstring missingMessage(const std::vector<std::wstring>& paths) {
    return L"{\"type\":\"missing\",\"paths\":" +
           list(paths, [](const std::wstring& p) { return text::jsonString(p); }) + L"}";
}

}  // namespace trail
