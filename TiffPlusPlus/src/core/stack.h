// Stacks of TIFF files shown in a single tab, the values of one XML element across all slices and the temp files
// that give Notepad++ a proper tab name.
#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tiff {

// Orders "img2" before "img10" (digit runs compared numerically, case insensitive). Returns <0, 0, >0.
int naturalCompare(const std::string& a, const std::string& b);

std::vector<std::string> splitLines(const std::string& text);  // CRLF or LF

// Marks every line of `current` that is not part of the longest common subsequence with `previous`, i.e. changed or
// inserted lines. Huge documents fall back to a positional comparison.
std::vector<bool> changedLines(const std::vector<std::string>& previous, const std::vector<std::string>& current);

// Path to a value element (e.g. /ImageRemarks/ImageInfo/XrayInfo/Voltage), determined from a line of the displayed
// XML and evaluated on the XML of every slice of a stack.
class ValuePath {
public:
    // The element without child elements that starts on `line` (0-based); nullopt if there is none. Several root
    // elements (multiple XML blocks) and XML declarations are allowed.
    static std::optional<ValuePath> fromLine(const std::string& xmlText, int line);

    std::string fullName() const;   // "/ImageRemarks/ImageInfo/Position[2]/Xo"
    std::string shortName() const;  // last two segments, e.g. "Position[2]/Xo"

    // Trimmed element text, or nullopt if the path does not exist in this XML.
    std::optional<std::string> evaluate(const std::string& xmlText) const;

private:
    std::vector<std::pair<std::string, int>> steps_;  // element name, index among siblings of that name
    std::string join(size_t first) const;
};

// A virtual stack of TIFF files. Only the XML of requested slices is read (header/IFD/tag) and cached; pixel data is
// never touched here. Thread safe.
class Stack {
public:
    static constexpr int kHeaderLineCount = 1;

    // Keeps TIFF files only, removes duplicates and sorts them naturally by file name, then by path.
    static std::shared_ptr<Stack> create(const std::string& name, const std::vector<std::filesystem::path>& files,
                                         int index = 0);
    static std::vector<std::filesystem::path> filesInFolder(const std::filesystem::path& folder);  // no recursion
    static std::string nameForFiles(const std::vector<std::filesystem::path>& files);  // "<folder> (n files)"

    const std::string& name() const { return name_; }
    const std::vector<std::filesystem::path>& files() const { return files_; }
    int count() const { return static_cast<int>(files_.size()); }
    int index() const;
    void setIndex(int index);  // clamped

    std::string sliceText(int index) const;                             // formatted XML of one slice (cached)
    std::string displayText(int index) const;                           // header comment + XML, as shown in the tab
    std::vector<bool> changedLinesComparedToPrevious(int index) const;  // body lines (without header)

    // Persistence next to the view file (session restore): name, index and files, one per line.
    std::string serialize() const;
    static std::shared_ptr<Stack> deserialize(const std::string& text);

private:
    Stack(std::string name, std::vector<std::filesystem::path> files);
    std::string name_;
    std::vector<std::filesystem::path> files_;
    mutable std::mutex mutex_;
    mutable std::vector<std::optional<std::string>> texts_;
    int index_ = 0;
};

// The XML is shown through a read-only temp file "<image name>.xml", so Notepad++ gets a proper tab name and XML
// highlighting. A ".source" sidecar remembers the original TIFF, a ".stack" sidecar the stack (survive a session
// restore).
class ViewFiles {
public:
    explicit ViewFiles(std::filesystem::path root) : root_(std::move(root)) {}
    const std::filesystem::path& root() const { return root_; }

    std::filesystem::path viewPath(const std::filesystem::path& tiffPath) const;
    std::filesystem::path write(const std::filesystem::path& tiffPath, const std::string& content) const;

    std::filesystem::path stackViewPath(const Stack& stack) const;  // "<name> [stack].xml"
    std::filesystem::path writeStack(const Stack& stack, const std::string& content) const;
    void saveStack(const std::filesystem::path& viewPath, const Stack& stack) const;
    std::shared_ptr<Stack> loadStack(const std::filesystem::path& viewPath) const;
    bool isStackView(const std::filesystem::path& documentPath) const;

    // The TIFF behind a view file, or the path itself if it is a TIFF.
    std::optional<std::filesystem::path> resolveImagePath(const std::filesystem::path& documentPath) const;

    // Removes view folders not written for `maxAgeDays` (files may still be open in another instance: ignored).
    void cleanup(int maxAgeDays) const;

private:
    std::filesystem::path root_;
    bool isInside(const std::filesystem::path& path) const;
};

// --- helpers for the values window ---------------------------------------------------------------------------------

bool parseNumber(const std::string& text, double& value);     // invariant culture, e.g. "1.5", "-2e3"
std::string formatNumber(double value, int precision = 6);    // like .NET "G6"
std::string csvField(const std::string& value);               // quoted if it contains ; " or a line break
std::string fileNameText(const std::filesystem::path& path);  // UTF-8
std::filesystem::path pathFromUtf8(const std::string& text);
std::string sanitizeFileName(const std::string& name);  // removes characters not allowed in file names

std::string readTextFile(const std::filesystem::path& path, bool& ok);  // UTF-8, BOM removed
bool writeTextFile(const std::filesystem::path& path, const std::string& text, bool bom);

}  // namespace tiff
