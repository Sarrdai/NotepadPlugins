// Unit tests of the platform independent core (run on any platform).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "../src/core/panel_model.h"
#include "../src/core/text.h"
#include "../src/core/trail_core.h"

using namespace trail;

static int g_failed = 0;
static int g_total = 0;

static std::string show(const std::wstring& s) {
    return "\"" + text::toUtf8(s) + "\"";
}
static std::string show(const std::string& s) {
    return "\"" + s + "\"";
}
static std::string show(const std::vector<std::wstring>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) out += (i ? ", " : "") + show(v[i]);
    return out + "]";
}
static std::string show(bool b) {
    return b ? "true" : "false";
}
static std::string show(int64_t n) {
    return std::to_string(n);
}
static std::string show(int n) {
    return std::to_string(n);
}
static std::string show(size_t n) {
    return std::to_string(n);
}
static std::string show(double d) {
    return std::to_string(d);
}

template <typename T, typename U>
static void expectEq(const T& actual, const U& expected, const char* expr, int line) {
    ++g_total;
    const T exp(expected);
    if (actual == exp) return;
    ++g_failed;
    std::printf("FAIL line %d: %s\n  actual:   %s\n  expected: %s\n", line, expr, show(actual).c_str(),
                show(exp).c_str());
}
#define EXPECT_EQ(actual, expected) expectEq((actual), (expected), #actual, __LINE__)
#define EXPECT_TRUE(cond) expectEq(static_cast<bool>(cond), true, #cond, __LINE__)

static std::vector<std::wstring> labels(const std::vector<PathSegment>& segments) {
    std::vector<std::wstring> out;
    for (const auto& s : segments) out.push_back(s.label);
    return out;
}

static std::filesystem::path tempDir(const char* name) {
    std::random_device rd;
    auto dir = std::filesystem::temp_directory_path() / (std::string(name) + std::to_string(rd()));
    std::filesystem::create_directories(dir);
    return dir;
}

static std::wstring wide(const std::filesystem::path& p) {
    return text::fromUtf8(p.string());
}

static const int64_t kNow = timeutil::daysFromCivil(2026, 11, 14) * 86400 + 12 * 3600;  // 14.11.2026 12:00 UTC

static TrailEvent openEvent(const std::wstring& p, double hoursAgo = 1) {
    TrailEvent e;
    e.timeUtc = kNow - static_cast<int64_t>(hoursAgo * 3600);
    e.kind = EventKind::Open;
    e.path = p;
    return e;
}

static void testPaths() {
    auto segments = path::split(L"D:\\Data\\Exp\\run1\\result.csv");
    EXPECT_EQ(labels(segments), (std::vector<std::wstring>{L"D:", L"Data", L"Exp", L"run1", L"result.csv"}));
    EXPECT_EQ(segments[0].fullPath, std::wstring(L"D:\\"));
    EXPECT_EQ(segments[2].fullPath, std::wstring(L"D:\\Data\\Exp"));
    EXPECT_EQ(segments[4].fullPath, std::wstring(L"D:\\Data\\Exp\\run1\\result.csv"));

    segments = path::split(L"\\\\server\\share\\a\\b.txt");
    EXPECT_EQ(labels(segments), (std::vector<std::wstring>{L"\\\\server\\share", L"a", L"b.txt"}));
    EXPECT_EQ(segments[1].fullPath, std::wstring(L"\\\\server\\share\\a"));

    EXPECT_EQ(path::parent(L"C:\\a\\b\\c.txt"), std::wstring(L"C:\\a\\b"));
    EXPECT_EQ(path::parent(L"C:\\a"), std::wstring(L"C:\\"));
    EXPECT_EQ(path::parent(L"C:\\"), std::wstring());
    EXPECT_EQ(path::name(L"C:\\a\\b\\c.txt"), std::wstring(L"c.txt"));

    EXPECT_TRUE(path::isFilePath(L"C:\\x.txt"));
    EXPECT_TRUE(path::isFilePath(L"\\\\srv\\share\\x.txt"));
    EXPECT_TRUE(!path::isFilePath(L"new 1"));
    EXPECT_TRUE(!path::isFilePath(L""));
}

static void testText() {
    EXPECT_EQ(text::fromUtf8(text::toUtf8(L"C:\\a b\\\u00e4\u00df\u20ac.txt")),
              std::wstring(L"C:\\a b\\\u00e4\u00df\u20ac.txt"));
    EXPECT_TRUE(text::equalsNoCase(L"C:\\\u00c4BC.txt", L"c:\\\u00e4bc.TXT"));
    EXPECT_TRUE(text::containsNoCase(L"D:\\Results\\x", L"RESULTS"));
    EXPECT_EQ(text::jsonString(L"a\"b\\c\n"), std::wstring(L"\"a\\\"b\\\\c\\n\""));
    EXPECT_EQ(text::jsonNumber(12.0, 2), std::wstring(L"12"));
    EXPECT_EQ(text::jsonNumber(0.126, 2), std::wstring(L"0.13"));

    std::map<std::wstring, std::wstring> obj;
    EXPECT_TRUE(
        text::parseFlatJsonObject(L"{\"type\":\"folder\",\"path\":\"C:\\\\a \\u00e4\",\"n\":3,\"b\":true}", obj));
    EXPECT_EQ(obj[L"type"], std::wstring(L"folder"));
    EXPECT_EQ(obj[L"path"], std::wstring(L"C:\\a \u00e4"));
    EXPECT_EQ(obj[L"n"], std::wstring(L"3"));
    EXPECT_EQ(obj[L"b"], std::wstring(L"true"));
    EXPECT_TRUE(!text::parseFlatJsonObject(L"\"ready\"", obj));

    int64_t t = 0;
    EXPECT_TRUE(timeutil::parseIsoUtc("2026-11-14T09:30:05Z", t));
    EXPECT_EQ(timeutil::formatIsoUtc(t), std::string("2026-11-14T09:30:05Z"));
    EXPECT_EQ(timeutil::formatDate(timeutil::daysFromCivil(2024, 2, 29)), std::wstring(L"2024-02-29"));
    EXPECT_TRUE(!timeutil::parseIsoUtc("2026-11-14 09:30:05", t));
}

static void testLog() {
    TrailEvent e;
    e.timeUtc = timeutil::daysFromCivil(2026, 11, 14) * 86400 + 9 * 3600 + 30 * 60 + 5;
    e.kind = EventKind::Active;
    e.path = L"C:\\a b\\\u00e4.txt";
    e.seconds = 12.34;
    TrailEvent parsed;
    EXPECT_TRUE(TrailLog::parse(TrailLog::format(e), parsed));
    EXPECT_EQ(parsed.timeUtc, e.timeUtc);
    EXPECT_TRUE(parsed.kind == EventKind::Active);
    EXPECT_EQ(parsed.seconds, 12.3);
    EXPECT_EQ(parsed.path, e.path);
    EXPECT_TRUE(TrailLog::parse("2026-11-14T09:30:05Z\tOPEN\t0\tC:\\x.txt", parsed));  // case-insensitive kind
    EXPECT_TRUE(!TrailLog::parse("garbage", parsed));
    EXPECT_TRUE(!TrailLog::parse("2026-11-14T09:30:05Z\topen\t0\t", parsed));

    const auto dir = tempDir("pathtrail_log_");
    const std::wstring file = wide(dir / "trail.log");
    {
        TrailLog log(file);
        log.append(openEvent(L"C:\\old.txt", 40 * 24));
        log.append(openEvent(L"C:\\new.txt", 24));
        std::ofstream(std::filesystem::path(file), std::ios::app | std::ios::binary) << "garbage\n";
    }
    TrailLog reloaded(file);
    EXPECT_TRUE(!reloaded.loaded());
    reloaded.ensureLoaded(kNow, 30);
    EXPECT_EQ(reloaded.events().size(), size_t(1));
    EXPECT_EQ(reloaded.events()[0].path, std::wstring(L"C:\\new.txt"));
    std::string content = readFile(file);
    EXPECT_EQ(static_cast<int>(std::count(content.begin(), content.end(), '\n')), 1);

    // appended after loading: kept in memory and on disk
    reloaded.append(openEvent(L"C:\\third.txt", 0));
    EXPECT_EQ(reloaded.events().size(), size_t(2));
    TrailLog again(file);
    again.ensureLoaded(kNow, 30);
    EXPECT_EQ(again.events().size(), size_t(2));

    again.clear();
    EXPECT_TRUE(again.events().empty());
    EXPECT_TRUE(!std::filesystem::exists(std::filesystem::path(file)));
    std::filesystem::remove_all(dir);
}

static void testHistory() {
    std::vector<TrailEvent> events = {openEvent(L"C:\\a.txt", 50), openEvent(L"C:\\a.txt", 2),
                                      openEvent(L"C:\\b.txt", 1), openEvent(L"c:\\A.TXT", 0.5), openEvent(L"new 1", 0)};
    const auto days = history(events, [](int64_t t) { return t; });
    EXPECT_EQ(days.size(), size_t(2));
    EXPECT_EQ(days[0].day, timeutil::floorDiv(kNow, 86400));
    EXPECT_EQ(days[1].day, timeutil::floorDiv(kNow, 86400) - 2);  // 50 h before 14.11. 12:00 = 12.11.
    std::vector<std::wstring> paths;
    for (const auto& f : days[0].files) paths.push_back(f.path);
    EXPECT_EQ(paths, (std::vector<std::wstring>{L"c:\\A.TXT", L"C:\\b.txt"}));
    EXPECT_EQ(days[0].files[0].opens, 2);
}

static void testSearch() {
    std::vector<TrailEvent> events = {openEvent(L"D:\\results\\x\\data.csv"), openEvent(L"D:\\other\\results.csv"),
                                      openEvent(L"D:\\misc\\notes.txt")};
    std::vector<std::wstring> paths;
    for (const auto& h : search(events, L"RESULTS csv", kNow, 24)) paths.push_back(h.path);
    EXPECT_EQ(paths, (std::vector<std::wstring>{L"D:\\other\\results.csv", L"D:\\results\\x\\data.csv"}));
    EXPECT_TRUE(search(events, L"   ", kNow, 24).empty());
}

static void testHotspots() {
    std::vector<TrailEvent> events;
    for (const wchar_t* run : {L"run01", L"run02", L"run03"}) {
        for (int i = 0; i < 3; ++i)
            events.push_back(openEvent(std::wstring(L"D:\\Data\\Exp_2026_11\\") + run + L"\\raw\\file" +
                                       std::to_wstring(i) + L".csv"));
    }
    events.push_back(openEvent(L"C:\\Users\\me\\notes.txt"));
    Hotspots spots = findHotspots(events, kNow, HotspotOptions());
    EXPECT_TRUE(!spots.projects.empty());
    EXPECT_EQ(spots.projects[0].path, std::wstring(L"D:\\Data\\Exp_2026_11"));
    EXPECT_EQ(spots.projects[0].activeSubfolders, 3);
    EXPECT_EQ(spots.projects[0].files, 9);
    bool parentListed = false, rawListed = false;
    for (const auto& p : spots.projects) parentListed |= p.path == L"D:\\Data" || p.path == L"D:\\";
    for (const auto& w : spots.workingFolders) rawListed |= w.path == L"D:\\Data\\Exp_2026_11\\run02\\raw";
    EXPECT_TRUE(!parentListed);
    EXPECT_TRUE(rawListed);

    // common parent of two projects is suppressed
    events.clear();
    for (const wchar_t* exp : {L"ExpA", L"ExpB"}) {
        for (const wchar_t* run : {L"r1", L"r2"})
            events.push_back(openEvent(std::wstring(L"D:\\Data\\") + exp + L"\\" + run + L"\\x.csv"));
    }
    std::vector<std::wstring> projects;
    for (const auto& p : findHotspots(events, kNow, HotspotOptions()).projects) projects.push_back(p.path);
    std::sort(projects.begin(), projects.end());
    EXPECT_EQ(projects, (std::vector<std::wstring>{L"D:\\Data\\ExpA", L"D:\\Data\\ExpB"}));

    // recent activity outweighs old activity
    events.clear();
    for (const wchar_t* run : {L"a", L"b"}) {
        events.push_back(openEvent(std::wstring(L"D:\\Old\\") + run + L"\\x.csv", 24 * 7));
        events.push_back(openEvent(std::wstring(L"D:\\Old\\") + run + L"\\y.csv", 24 * 7));
        events.push_back(openEvent(std::wstring(L"D:\\New\\") + run + L"\\x.csv", 1));
    }
    EXPECT_EQ(findHotspots(events, kNow, HotspotOptions()).projects[0].path, std::wstring(L"D:\\New"));

    TrailEvent glance = openEvent(L"C:\\a", 0);
    glance.kind = EventKind::Active;
    glance.seconds = 5;
    TrailEvent work = glance;
    work.seconds = 1200;
    TrailEvent close = glance;
    close.kind = EventKind::Close;
    EXPECT_TRUE(weight(glance) < 0.3);
    EXPECT_TRUE(std::abs(weight(work) - 1.0) < 1e-6);
    EXPECT_EQ(weight(close), 0.0);
}

static void testImport() {
    const auto dir = tempDir("pathtrail_import_");
    const auto config = dir / "config.xml";
    const auto session = dir / "session.xml";
    std::ofstream(config)
        << "<?xml version=\"1.0\"?>\n<NotepadPlus><History nbMaxFile=\"10\"><File filename=\"C:\\a.txt\" />"
           "<File filename=\"C:\\b&amp;c.txt\" /></History>\n"
           "<FindHistory><File filename=\"C:\\ignored.txt\" /></FindHistory></NotepadPlus>";
    std::ofstream(session) << "<NotepadPlus><Session activeView=\"0\"><mainView><File filename=\"c:\\B&amp;C.TXT\" />"
                              "<File filename=\"new 1\" />\n<File filename=\"D:\\c.csv\"></File></mainView></Session>"
                              "</NotepadPlus>";
    auto paths = readNppHistory(wide(config), wide(session));
    EXPECT_EQ(paths, (std::vector<std::wstring>{L"C:\\a.txt", L"C:\\b&c.txt", L"D:\\c.csv"}));

    const auto events = importEvents(paths, kNow);
    EXPECT_TRUE(events[0].timeUtc > events[1].timeUtc);
    EXPECT_TRUE(events[2].kind == EventKind::Import);

    const auto broken = dir / "broken.xml";
    std::ofstream(broken) << "<NotepadPlus><History><File filename=\"C:\\x.txt\" />";
    EXPECT_TRUE(readNppHistory(wide(broken), wide(dir / "missing.xml")).empty());
    std::filesystem::remove_all(dir);
}

static void testTracker() {
    const auto dir = tempDir("pathtrail_tracker_");
    int64_t now = timeutil::daysFromCivil(2026, 11, 14) * 86400 + 8 * 3600;
    {
        TrailLog log(wide(dir / "t.log"));
        log.ensureLoaded(now, 30);
        Tracker tracker(log, [&now] { return now; });
        int changes = 0;
        tracker.changed = [&changes] { ++changes; };

        tracker.opened(L"C:\\a.txt");
        tracker.activated(L"C:\\a.txt");
        now += 90;
        tracker.activated(L"C:\\b.txt");  // passed through quickly
        now += 1;
        tracker.activated(L"new 1");
        now += 30;
        tracker.activated(L"C:\\a.txt");
        now += 10;
        tracker.closing(L"C:\\a.txt");

        std::vector<double> active;
        for (const auto& e : log.events()) {
            if (e.kind == EventKind::Active) {
                active.push_back(e.seconds);
                EXPECT_EQ(e.path, std::wstring(L"C:\\a.txt"));
            }
        }
        EXPECT_EQ(active.size(), size_t(2));
        EXPECT_EQ(active[0], 90.0);
        EXPECT_EQ(active[1], 10.0);
        EXPECT_TRUE(log.events().back().kind == EventKind::Close);
        EXPECT_EQ(changes, static_cast<int>(log.events().size()));
    }
    {
        TrailLog log(wide(dir / "t2.log"));
        log.ensureLoaded(now, 30);
        Tracker tracker(log, [&now] { return now; });
        tracker.activated(L"C:\\old.txt");
        now += 20;
        tracker.saved(L"D:\\new.txt");
        now += 40;
        tracker.endActivation();
        std::vector<std::wstring> seen;
        for (const auto& e : log.events())
            seen.push_back(std::wstring(e.kind == EventKind::Active ? L"active " : L"save ") + e.path);
        EXPECT_EQ(seen, (std::vector<std::wstring>{L"active C:\\old.txt", L"save D:\\new.txt", L"active D:\\new.txt"}));
    }
    std::filesystem::remove_all(dir);
}

static void testPanelModel() {
    std::vector<TrailEvent> events = {openEvent(L"C:\\a\\x.txt", 1)};
    PanelQuery query;
    query.nowUtc = kNow;
    query.toLocal = [](int64_t t) { return t; };
    std::vector<std::wstring> shown;
    const std::wstring data = dataMessage(events, query, &shown);
    EXPECT_TRUE(data.find(L"\"type\":\"data\"") != std::wstring::npos);
    EXPECT_TRUE(data.find(L"\"day\":\"2026-11-14\"") != std::wstring::npos);
    EXPECT_TRUE(data.find(L"{\"label\":\"C:\",\"path\":\"C:\\\\\"}") != std::wstring::npos);
    EXPECT_TRUE(data.find(L"\"last\":\"2026-11-14T11:00:00Z\"") != std::wstring::npos);
    EXPECT_EQ(shown, (std::vector<std::wstring>{L"C:\\a\\x.txt"}));

    shown.clear();
    const std::wstring found = searchMessage(events, L"x.t", query, &shown);
    EXPECT_TRUE(found.find(L"\"query\":\"x.t\"") != std::wstring::npos);
    EXPECT_EQ(shown.size(), size_t(1));
    EXPECT_EQ(missingMessage({L"C:\\q"}), std::wstring(L"{\"type\":\"missing\",\"paths\":[\"C:\\\\q\"]}"));
}

int main() {
    testPaths();
    testText();
    testLog();
    testHistory();
    testSearch();
    testHotspots();
    testImport();
    testTracker();
    testPanelModel();
    std::printf("%d/%d checks passed\n", g_total - g_failed, g_total);
    return g_failed == 0 ? 0 : 1;
}
