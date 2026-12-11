#include "stack.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <system_error>

#include "tiff.h"
#include "xml.h"

namespace fs = std::filesystem;

namespace tiff {

namespace {

constexpr uint64_t kMaxLcsCells = 16000000;

char upper(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
}

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

std::string folded(const std::string& text) {
    std::string out = text;
    for (char& c : out) c = upper(c);
    return out;
}

std::string trim(const std::string& text) {
    size_t begin = 0, end = text.size();
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; };
    while (begin < end && space(text[begin])) ++begin;
    while (end > begin && space(text[end - 1])) --end;
    return text.substr(begin, end - begin);
}

std::string hashText(const std::string& text) {
    uint64_t hash = 14695981039346656037ull;  // FNV-1a
    for (char c : folded(text)) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull;
    }
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (int shift = 60; shift >= 16; shift -= 4) out += kHex[(hash >> shift) & 0xF];
    return out;  // 12 hex digits
}

fs::path withSuffix(const fs::path& path, const char* suffix) {
    fs::path out = path;
    out += suffix;
    return out;
}

fs::path absolutePath(const fs::path& path) {
    std::error_code ec;
    fs::path full = fs::absolute(path, ec);
    return (ec ? path : full).lexically_normal();
}

void writeReadOnly(const fs::path& path, const std::string& content) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (fs::exists(path, ec)) fs::permissions(path, fs::perms::owner_write, fs::perm_options::add, ec);
    writeTextFile(path, content, true);
    // Read-only file: Notepad++ opens it locked, which protects against accidental edits.
    fs::permissions(path, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove, ec);
}

// Pre-order search for the first leaf element on `line`; fills `steps` with its path.
bool findLeaf(const std::vector<xml::Node>& nodes, int line, std::vector<std::pair<std::string, int>>& steps) {
    for (size_t i = 0; i < nodes.size(); ++i) {
        const xml::Node& node = nodes[i];
        if (node.kind != xml::Node::Kind::Element) continue;
        int index = 0;
        for (size_t k = 0; k < i; ++k) {
            if (nodes[k].kind == xml::Node::Kind::Element && nodes[k].name == node.name) ++index;
        }
        steps.emplace_back(node.name, index);
        if (!node.hasElementChildren() && node.line == line) return true;
        if (findLeaf(node.children, line, steps)) return true;
        steps.pop_back();
    }
    return false;
}

}  // namespace

int naturalCompare(const std::string& x, const std::string& y) {
    size_t i = 0, j = 0;
    while (i < x.size() && j < y.size()) {
        if (isDigit(x[i]) && isDigit(y[j])) {
            const size_t si = i, sj = j;
            while (i < x.size() && isDigit(x[i])) ++i;
            while (j < y.size() && isDigit(y[j])) ++j;
            std::string a = x.substr(si, i - si), b = y.substr(sj, j - sj);
            a.erase(0, std::min(a.find_first_not_of('0'), a.size()));
            b.erase(0, std::min(b.find_first_not_of('0'), b.size()));
            if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
            const int c = a.compare(b);
            if (c != 0) return c < 0 ? -1 : 1;
        } else {
            const auto a = static_cast<unsigned char>(upper(x[i])), b = static_cast<unsigned char>(upper(y[j]));
            if (a != b) return a < b ? -1 : 1;
            ++i;
            ++j;
        }
    }
    const size_t restX = x.size() - i, restY = y.size() - j;
    if (restX != restY) return restX < restY ? -1 : 1;
    const int c = folded(x).compare(folded(y));
    return c < 0 ? -1 : c > 0 ? 1 : 0;
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        const size_t lf = text.find('\n', start);
        if (lf == std::string::npos) {
            lines.push_back(text.substr(start));
            break;
        }
        size_t end = lf;
        if (end > start && text[end - 1] == '\r') --end;
        lines.push_back(text.substr(start, end - start));
        start = lf + 1;
    }
    return lines;
}

std::vector<bool> changedLines(const std::vector<std::string>& previous, const std::vector<std::string>& current) {
    const size_t n = previous.size(), m = current.size();
    std::vector<bool> changed(m, true);
    if (static_cast<uint64_t>(n) * m > kMaxLcsCells) {
        // Huge documents: positional comparison is good enough and bounded in cost.
        for (size_t j = 0; j < m; ++j) changed[j] = j >= n || previous[j] != current[j];
        return changed;
    }
    // lcs[i * w + j] = LCS length of previous[i..] and current[j..]
    const size_t w = m + 1;
    std::vector<int> lcs((n + 1) * w, 0);
    for (size_t i = n; i-- > 0;) {
        for (size_t j = m; j-- > 0;) {
            lcs[i * w + j] = previous[i] == current[j] ? lcs[(i + 1) * w + j + 1] + 1
                                                       : std::max(lcs[(i + 1) * w + j], lcs[i * w + j + 1]);
        }
    }
    for (size_t i = 0, j = 0; i < n && j < m;) {
        if (previous[i] == current[j]) {
            changed[j] = false;
            ++i;
            ++j;
        } else if (lcs[(i + 1) * w + j] >= lcs[i * w + j + 1]) {
            ++i;
        } else {
            ++j;
        }
    }
    return changed;
}

// --- ValuePath ------------------------------------------------------------------------------------------------------

std::optional<ValuePath> ValuePath::fromLine(const std::string& xmlText, int line) {
    if (xmlText.empty() || line < 0) return std::nullopt;
    std::vector<xml::Node> nodes;
    std::string error;
    if (!xml::parseFragment(xmlText, nodes, error)) return std::nullopt;
    ValuePath path;
    if (!findLeaf(nodes, line + 1, path.steps_)) return std::nullopt;
    return path;
}

std::string ValuePath::join(size_t first) const {
    std::string out;
    for (size_t i = first; i < steps_.size(); ++i) {
        if (i > first) out += '/';
        const std::string& qualified = steps_[i].first;
        const size_t colon = qualified.find(':');
        out += colon == std::string::npos ? qualified : qualified.substr(colon + 1);  // local name
        if (steps_[i].second > 0) out += "[" + std::to_string(steps_[i].second + 1) + "]";
    }
    return out;
}

std::string ValuePath::fullName() const {
    return "/" + join(0);
}

std::string ValuePath::shortName() const {
    return join(steps_.size() > 2 ? steps_.size() - 2 : 0);
}

std::optional<std::string> ValuePath::evaluate(const std::string& xmlText) const {
    if (xmlText.empty()) return std::nullopt;
    std::vector<xml::Node> nodes;
    std::string error;
    if (!xml::parseFragment(xmlText, nodes, error)) return std::nullopt;
    const std::vector<xml::Node>* level = &nodes;
    const xml::Node* current = nullptr;
    for (const auto& step : steps_) {
        current = nullptr;
        int seen = 0;
        for (const xml::Node& node : *level) {
            if (node.kind == xml::Node::Kind::Element && node.name == step.first && seen++ == step.second) {
                current = &node;
                break;
            }
        }
        if (!current) return std::nullopt;
        level = &current->children;
    }
    if (!current) return std::nullopt;
    return trim(xml::textContent(*current));
}

// --- Stack ----------------------------------------------------------------------------------------------------------

Stack::Stack(std::string name, std::vector<fs::path> files)
    : name_(std::move(name)), files_(std::move(files)), texts_(files_.size()) {}

std::shared_ptr<Stack> Stack::create(const std::string& name, const std::vector<fs::path>& files, int index) {
    struct Entry {
        fs::path path;
        std::string text;      // UTF-8 full path
        std::string fileName;  // UTF-8 file name
    };
    std::vector<Entry> entries;
    for (const fs::path& file : files) {
        if (!isTiffPath(file)) continue;
        Entry entry;
        entry.path = absolutePath(file);
        entry.text = pathText(entry.path);
        entry.fileName = fileNameText(entry.path);
        entries.push_back(std::move(entry));
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        const int c = naturalCompare(a.fileName, b.fileName);
        return c != 0 ? c < 0 : naturalCompare(a.text, b.text) < 0;
    });
    std::vector<fs::path> sorted;
    std::vector<std::string> seen;
    for (const Entry& entry : entries) {
        const std::string key = folded(entry.text);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        sorted.push_back(entry.path);
    }
    std::shared_ptr<Stack> stack(new Stack(name, std::move(sorted)));
    stack->setIndex(index);
    return stack;
}

std::vector<fs::path> Stack::filesInFolder(const fs::path& folder) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code typeError;
        if (it->is_regular_file(typeError) && isTiffPath(it->path())) files.push_back(it->path());
    }
    return files;
}

std::string Stack::nameForFiles(const std::vector<fs::path>& files) {
    std::vector<std::string> folders;
    std::string folderName;
    for (const fs::path& file : files) {
        const fs::path folder = absolutePath(file).parent_path();
        const std::string key = folded(pathText(folder));
        if (std::find(folders.begin(), folders.end(), key) == folders.end()) {
            folders.push_back(key);
            folderName = fileNameText(folder);
        }
    }
    const std::string folder = folders.size() == 1 ? folderName : "Mixed folders";
    return folder + " (" + std::to_string(files.size()) + " files)";
}

int Stack::index() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return index_;
}

void Stack::setIndex(int index) {
    std::lock_guard<std::mutex> lock(mutex_);
    index_ = std::max(0, std::min(static_cast<int>(files_.size()) - 1, index));
}

std::string Stack::sliceText(int index) const {
    if (index < 0 || index >= count()) return {};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (texts_[static_cast<size_t>(index)]) return *texts_[static_cast<size_t>(index)];
    }
    std::string text = buildDocument(read(files_[static_cast<size_t>(index)]));  // outside the lock: file I/O
    std::lock_guard<std::mutex> lock(mutex_);
    texts_[static_cast<size_t>(index)] = text;
    return text;
}

std::string Stack::displayText(int index) const {
    const std::string info = "Tiff++ stack \"" + name_ + "\": slice " + std::to_string(index + 1) + " / " +
                             std::to_string(count()) + " - " + fileNameText(files_[static_cast<size_t>(index)]);
    return "<!-- " + xml::escapeComment(info) + " -->\r\n" + sliceText(index);
}

std::vector<bool> Stack::changedLinesComparedToPrevious(int index) const {
    if (index <= 0 || index >= count()) return {};
    return changedLines(splitLines(sliceText(index - 1)), splitLines(sliceText(index)));
}

std::string Stack::serialize() const {
    std::string out = name_ + "\n" + std::to_string(index()) + "\n";
    for (const fs::path& file : files_) out += pathText(file) + "\n";
    return out;
}

std::shared_ptr<Stack> Stack::deserialize(const std::string& input) {
    const std::string text = input.compare(0, 3, "\xEF\xBB\xBF") == 0 ? input.substr(3) : input;
    std::vector<std::string> lines;
    for (const std::string& line : splitLines(text)) {
        if (!line.empty()) lines.push_back(line);
    }
    if (lines.size() < 3) return nullptr;
    int index = 0;
    const auto result = std::from_chars(lines[1].data(), lines[1].data() + lines[1].size(), index);
    if (result.ec != std::errc() || result.ptr != lines[1].data() + lines[1].size()) return nullptr;
    std::vector<fs::path> files;
    for (size_t i = 2; i < lines.size(); ++i) files.push_back(pathFromUtf8(lines[i]));
    return create(lines[0], files, index);
}

// --- ViewFiles ------------------------------------------------------------------------------------------------------

fs::path ViewFiles::viewPath(const fs::path& tiffPath) const {
    const fs::path full = absolutePath(tiffPath);
    return root_ / hashText(pathText(full)) / withSuffix(full.filename(), ".xml");
}

fs::path ViewFiles::write(const fs::path& tiffPath, const std::string& content) const {
    const fs::path path = viewPath(tiffPath);
    writeReadOnly(path, content);
    writeTextFile(withSuffix(path, ".source"), pathText(absolutePath(tiffPath)), false);
    return path;
}

fs::path ViewFiles::stackViewPath(const Stack& stack) const {
    std::string joined;
    for (const fs::path& file : stack.files()) joined += (joined.empty() ? "" : "|") + pathText(file);
    return root_ / hashText(joined) / pathFromUtf8(sanitizeFileName(stack.name()) + " [stack].xml");
}

fs::path ViewFiles::writeStack(const Stack& stack, const std::string& content) const {
    const fs::path path = stackViewPath(stack);
    writeReadOnly(path, content);
    saveStack(path, stack);
    return path;
}

void ViewFiles::saveStack(const fs::path& viewPath, const Stack& stack) const {
    writeTextFile(withSuffix(viewPath, ".stack"), stack.serialize(), false);
}

std::shared_ptr<Stack> ViewFiles::loadStack(const fs::path& viewPath) const {
    bool ok = false;
    const std::string text = readTextFile(withSuffix(viewPath, ".stack"), ok);
    return ok ? Stack::deserialize(text) : nullptr;
}

bool ViewFiles::isInside(const fs::path& path) const {
    const std::string root = folded(pathText(root_.lexically_normal()));
    const std::string text = folded(pathText(path.lexically_normal()));
    return text.size() > root.size() && text.compare(0, root.size(), root) == 0 &&
           (text[root.size()] == '\\' || text[root.size()] == '/');
}

bool ViewFiles::isStackView(const fs::path& documentPath) const {
    std::error_code ec;
    return !documentPath.empty() && isInside(documentPath) && fs::exists(withSuffix(documentPath, ".stack"), ec);
}

std::optional<fs::path> ViewFiles::resolveImagePath(const fs::path& documentPath) const {
    if (documentPath.empty()) return std::nullopt;
    if (isTiffPath(documentPath)) return documentPath;
    if (!isInside(documentPath)) return std::nullopt;
    bool ok = false;
    const std::string text = trim(readTextFile(withSuffix(documentPath, ".source"), ok));
    if (!ok || text.empty()) return std::nullopt;
    return pathFromUtf8(text);
}

void ViewFiles::cleanup(int maxAgeDays) const {
    std::error_code ec;
    const auto limit = fs::file_time_type::clock::now() - std::chrono::hours(24) * maxAgeDays;
    for (fs::directory_iterator it(root_, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code itemError;
        if (!it->is_directory(itemError)) continue;
        const auto written = fs::last_write_time(it->path(), itemError);
        if (itemError || written > limit) continue;
        for (fs::directory_iterator file(it->path(), itemError), fileEnd; !itemError && file != fileEnd;
             file.increment(itemError)) {
            std::error_code permError;
            fs::permissions(file->path(), fs::perms::owner_write, fs::perm_options::add, permError);
        }
        fs::remove_all(it->path(), itemError);
    }
}

// --- helpers --------------------------------------------------------------------------------------------------------

bool parseNumber(const std::string& input, double& value) {
    std::string text = trim(input);
    if (!text.empty() && text[0] == '+') text.erase(0, 1);
    if (text.empty()) return false;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
    return result.ec == std::errc() && result.ptr == text.data() + text.size();
}

std::string formatNumber(double value, int precision) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general, precision);
    return std::string(buffer, result.ptr);
}

std::string csvField(const std::string& value) {
    if (value.find_first_of(";\"\r\n") == std::string::npos) return value;
    std::string out = "\"";
    for (char c : value) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

std::string fileNameText(const fs::path& path) {
    return pathText(path.filename());
}

fs::path pathFromUtf8(const std::string& text) {
#if defined(_WIN32)
    std::wstring wide;
    const auto* s = reinterpret_cast<const unsigned char*>(text.data());
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = s[i];
        size_t length = 1;
        if (cp >= 0xF0 && i + 3 < text.size()) {
            cp = ((cp & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
            length = 4;
        } else if (cp >= 0xE0 && i + 2 < text.size()) {
            cp = ((cp & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
            length = 3;
        } else if (cp >= 0xC0 && i + 1 < text.size()) {
            cp = ((cp & 0x1F) << 6) | (s[i + 1] & 0x3F);
            length = 2;
        }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            wide += static_cast<wchar_t>(0xD800 + (cp >> 10));
            wide += static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
        } else {
            wide += static_cast<wchar_t>(cp);
        }
        i += length;
    }
    return fs::path(wide);
#else
    return fs::path(text);
#endif
}

std::string sanitizeFileName(const std::string& name) {
    std::string out;
    for (char c : name) {
        if (static_cast<unsigned char>(c) < 32 || std::string("\"<>|:*?\\/").find(c) != std::string::npos) continue;
        out += c;
    }
    return out;
}

std::string readTextFile(const fs::path& path, bool& ok) {
    std::ifstream file(path, std::ios::binary);
    ok = static_cast<bool>(file);
    if (!ok) return {};
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    return text;
}

bool writeTextFile(const fs::path& path, const std::string& text, bool bom) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    if (bom) file << "\xEF\xBB\xBF";
    file << text;
    return static_cast<bool>(file);
}

}  // namespace tiff
