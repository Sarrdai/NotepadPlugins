// JSON messages for the trail page (trail.html), built from the event log. Platform independent.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "trail_core.h"

namespace trail {

struct PanelQuery {
    std::wstring range = L"week";  // hotspot time span: today, week or all
    double halfLifeHours = 24;
    int64_t nowUtc = 0;
    std::function<int64_t(int64_t)> toLocal;  // UTC seconds -> local seconds
};

// {"type":"data", range, history:[{day, files:[...]}], projects:[...], working:[...]}.
// `shownPaths` receives the file paths of the history (for the existence check).
std::wstring dataMessage(const std::vector<TrailEvent>& events, const PanelQuery& query,
                         std::vector<std::wstring>* shownPaths);

// {"type":"search", query, results:[...]}; an empty query yields no results.
std::wstring searchMessage(const std::vector<TrailEvent>& events, const std::wstring& searchText,
                           const PanelQuery& query, std::vector<std::wstring>* shownPaths);

// {"type":"missing", paths:[...]}
std::wstring missingMessage(const std::vector<std::wstring>& paths);

}  // namespace trail
