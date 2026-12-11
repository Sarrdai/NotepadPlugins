// Unit tests of the platform independent core (run on any platform).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "../src/core/imaging.h"
#include "../src/core/stack.h"
#include "../src/core/tiff.h"
#include "../src/core/xml.h"

namespace fs = std::filesystem;

static int g_failed = 0;
static int g_total = 0;

static std::string show(const std::string& s) {
    return "\"" + s + "\"";
}
static std::string show(bool b) {
    return b ? "true" : "false";
}
static std::string show(int n) {
    return std::to_string(n);
}
static std::string show(size_t n) {
    return std::to_string(n);
}
static std::string show(const std::vector<bool>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) out += std::string(i ? ", " : "") + (v[i] ? "1" : "0");
    return out + "]";
}
static std::string show(const std::vector<std::string>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) out += (i ? ", " : "") + show(v[i]);
    return out + "]";
}
static std::string show(const std::pair<int, int>& p) {
    return "(" + std::to_string(p.first) + ", " + std::to_string(p.second) + ")";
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
#define EXPECT_CONTAINS(text, part) \
    expectEq((text).find(part) != std::string::npos, true, #text " contains " #part, __LINE__)

// --- minimal 4x4 16-bit gray TIFFs with an optional XML tag ---------------------------------------------------------

class Writer {
public:
    explicit Writer(bool littleEndian) : le_(littleEndian) {}
    void bytes(const std::string& b) { data += b; }
    void u16(uint16_t v) { ordered(v, 2); }
    void u32(uint32_t v) { ordered(v, 4); }
    void u64(uint64_t v) { ordered(v, 8); }
    std::string data;

private:
    bool le_;
    void ordered(uint64_t v, int size) {
        for (int i = 0; i < size; ++i) {
            const int shift = le_ ? 8 * i : 8 * (size - 1 - i);
            data += static_cast<char>((v >> shift) & 0xFF);
        }
    }
};

static std::string classicTiff(bool littleEndian, uint16_t xmlTag, uint16_t xmlType, const std::string* xml) {
    Writer w(littleEndian);
    w.bytes(littleEndian ? "II" : "MM");
    w.u16(42);
    w.u32(8 + 32);                   // IFD after the pixel data
    w.bytes(std::string(32, '\0'));  // 4x4 pixels, 16 bit
    struct Entry {
        uint16_t id, type;
        uint32_t count, value;
    };
    std::vector<Entry> entries = {{256, 3, 1, 4}, {257, 3, 1, 4}, {258, 3, 1, 16}, {273, 4, 1, 8}, {279, 4, 1, 32}};
    if (xml) entries.push_back({xmlTag, xmlType, static_cast<uint32_t>(xml->size()), 0});
    const size_t ifdSize = 2 + entries.size() * 12 + 4;
    const uint32_t dataOffset = static_cast<uint32_t>(w.data.size() + ifdSize);
    w.u16(static_cast<uint16_t>(entries.size()));
    for (const Entry& e : entries) {
        w.u16(e.id);
        w.u16(e.type);
        w.u32(e.count);
        if (xml && e.id == xmlTag) {
            w.u32(dataOffset);
        } else if (e.type == 3) {
            w.u16(static_cast<uint16_t>(e.value));
            w.u16(0);
        } else {
            w.u32(e.value);
        }
    }
    w.u32(0);
    if (xml) w.bytes(*xml);
    return w.data;
}

static std::string bigTiff(uint16_t xmlTag, const std::string& xml) {
    Writer w(true);
    w.bytes("II");
    w.u16(43);
    w.u16(8);
    w.u16(0);
    w.u64(16);
    w.u64(2);
    w.u16(256);
    w.u16(3);
    w.u64(1);
    w.u64(4);
    w.u16(xmlTag);
    w.u16(1);
    w.u64(xml.size());
    w.u64(16 + 8 + 2 * 20 + 8);
    w.u64(0);
    w.bytes(xml);
    return w.data;
}

class TempDir {
public:
    TempDir() {
        std::random_device random;
        path = fs::temp_directory_path() / ("TiffPlusPlusTests_" + std::to_string(random()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        for (auto& entry : fs::recursive_directory_iterator(path, ec))
            fs::permissions(entry.path(), fs::perms::owner_write, fs::perm_options::add, ec);
        fs::remove_all(path, ec);
    }
    fs::path write(const std::string& name, const std::string& data) const {
        const fs::path file = path / name;
        std::ofstream(file, std::ios::binary) << data;
        return file;
    }
    fs::path path;
};

static const std::string kXml = "<ImageRemarks><Info><Voltage>120</Voltage></Info></ImageRemarks>";

// --- tests ----------------------------------------------------------------------------------------------------------

static void testTiffReader() {
    struct Case {
        bool littleEndian;
        uint16_t type;
    };
    for (const Case& c : {Case{true, 6}, Case{false, 2}, Case{true, 7}}) {
        const std::string xml = kXml + std::string(1, '\0');
        const tiff::Metadata meta = tiff::readBytes(classicTiff(c.littleEndian, 50635, c.type, &xml));
        EXPECT_TRUE(meta.isTiff);
        EXPECT_EQ(meta.xmlBlocks.size(), size_t(1));
        if (!meta.xmlBlocks.empty()) {
            EXPECT_EQ(meta.xmlBlocks[0].xml, kXml);
            EXPECT_CONTAINS(meta.xmlBlocks[0].source, "50635");
        }
    }

    const tiff::Metadata big = tiff::readBytes(bigTiff(700, kXml));
    EXPECT_TRUE(big.isBigTiff);
    EXPECT_EQ(big.xmlBlocks.size(), size_t(1));
    if (!big.xmlBlocks.empty()) EXPECT_EQ(big.xmlBlocks[0].xml, kXml);

    std::string appended = classicTiff(true, 0, 2, nullptr) + "<?xml version=\"1.0\"?>" + kXml + std::string(2, '\0');
    const tiff::Metadata tail = tiff::readBytes(appended);
    EXPECT_EQ(tail.xmlBlocks.size(), size_t(1));
    if (!tail.xmlBlocks.empty()) EXPECT_EQ(tail.xmlBlocks[0].source.rfind("Appended", 0), size_t(0));

    const tiff::Metadata none = tiff::readBytes(classicTiff(true, 0, 2, nullptr), "x.tiff");
    const std::string text = tiff::buildDocument(none);
    EXPECT_TRUE(none.xmlBlocks.empty());
    EXPECT_CONTAINS(text, "NO XML FOUND");
    EXPECT_CONTAINS(text, "name=\"ImageWidth\">4<");
    EXPECT_CONTAINS(text, "<TiffInfo byteOrder=\"II\" bigTiff=\"false\" fileSize=\"");
    EXPECT_CONTAINS(text, "\r\n  <Tag ifd=\"0\" id=\"273\" name=\"StripOffsets\">8</Tag>\r\n");

    const std::string notTiff = tiff::buildDocument(tiff::readBytes("not a tiff file"));
    EXPECT_CONTAINS(notTiff, "NO XML FOUND");
    EXPECT_CONTAINS(notTiff, "byte-order");

    // Reading from a file, also through the public entry point.
    TempDir dir;
    const std::string xml = kXml;
    const fs::path file = dir.write("a.tiff", classicTiff(true, 50635, 2, &xml));
    EXPECT_EQ(tiff::buildDocument(tiff::read(file)),
              std::string("<ImageRemarks>\r\n  <Info>\r\n    <Voltage>120</Voltage>\r\n  </Info>\r\n</ImageRemarks>"));
    EXPECT_CONTAINS(tiff::read(dir.path / "missing.tif").error, "does not exist");

    const char* sample = std::getenv("TIFFPP_SAMPLE");  // optional check against a real file
    if (sample && *sample) {
        const tiff::Metadata real = tiff::read(sample);
        EXPECT_TRUE(!real.xmlBlocks.empty());
        EXPECT_EQ(tiff::buildDocument(real).substr(0, 1), std::string("<"));
    }

    EXPECT_TRUE(tiff::isTiffPath("x.tiff"));
    EXPECT_TRUE(tiff::isTiffPath("x.TIFF"));
    EXPECT_TRUE(tiff::isTiffPath("x.tif"));
    EXPECT_TRUE(tiff::isTiffPath("x.Tif"));
    EXPECT_TRUE(!tiff::isTiffPath("x.xml"));
    EXPECT_TRUE(!tiff::isTiffPath("tif"));
}

static void testPrettyPrint() {
    EXPECT_EQ(xml::prettyPrint("<a><b>1</b></a>"), std::string("<a>\r\n  <b>1</b>\r\n</a>"));
    EXPECT_CONTAINS(xml::prettyPrint("<a><b>"), "<a><b>");
    EXPECT_CONTAINS(xml::prettyPrint("<a><b>"), "<!-- XML is not well-formed (");
    // Declaration kept, empty elements, attributes re-quoted and escaped, entities decoded and encoded again.
    EXPECT_EQ(
        xml::prettyPrint("<?xml version='1.0' encoding='utf-8'?>\n<r a='x&quot;y' b=\"&lt;\"><e/><f></f><g>a &amp; "
                         "b</g></r>"),
        std::string("<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<r a=\"x&quot;y\" b=\"&lt;\">\r\n  <e />\r\n"
                    "  <f></f>\r\n  <g>a &amp; b</g>\r\n</r>"));
    // Mixed content is not indented; comments and whitespace.
    EXPECT_EQ(xml::prettyPrint("<r>\n  <!-- c -->\n  <p>t<b>x</b>u</p>\n</r>"),
              std::string("<r>\r\n  <!-- c -->\r\n  <p>t<b>x</b>u</p>\r\n</r>"));
    EXPECT_EQ(xml::prettyPrint("<r><![CDATA[<x>]]></r>"), std::string("<r><![CDATA[<x>]]></r>"));
    EXPECT_EQ(xml::prettyPrint("<r>&#65;&#x42;</r>"), std::string("<r>AB</r>"));
    // Errors.
    EXPECT_CONTAINS(xml::prettyPrint("<a></b>"), "does not match");
    EXPECT_CONTAINS(xml::prettyPrint("<a/><b/>"), "multiple root");
    EXPECT_CONTAINS(xml::prettyPrint("<a>&foo;</a>"), "undeclared entity");
    EXPECT_CONTAINS(xml::prettyPrint("text"), "root level");
    EXPECT_CONTAINS(xml::prettyPrint("<a x='1' x='2'/>"), "duplicate");

    EXPECT_EQ(xml::sanitizeUtf8("a\xFF"
                                "b",
                                false),
              std::string("a\xEF\xBF\xBD"
                          "b"));
    EXPECT_EQ(xml::sanitizeUtf8(std::string("a\x01\tb\xC3\xA4", 6), true), std::string("a\tb\xC3\xA4"));
}

static void testStackHelpers() {
    std::vector<std::string> names = {"img10.tif", "img2.tif", "IMG1.tif", "img02b.tif"};
    std::stable_sort(names.begin(), names.end(),
                     [](const std::string& a, const std::string& b) { return tiff::naturalCompare(a, b) < 0; });
    EXPECT_EQ(names, (std::vector<std::string>{"IMG1.tif", "img2.tif", "img02b.tif", "img10.tif"}));

    const std::vector<std::string> previous = {"<a>", "<v>1</v>", "<w>2</w>", "</a>"};
    const std::vector<std::string> current = {"<a>", "<v>5</v>", "<w>2</w>", "<x>3</x>", "</a>"};
    EXPECT_EQ(tiff::changedLines(previous, current), (std::vector<bool>{false, true, false, true, false}));

    EXPECT_EQ(tiff::splitLines("a\r\nb\nc"), (std::vector<std::string>{"a", "b", "c"}));

    double value = 0;
    EXPECT_TRUE(tiff::parseNumber(" 1.5 ", value) && value == 1.5);
    EXPECT_TRUE(tiff::parseNumber("-2e3", value) && value == -2000);
    EXPECT_TRUE(tiff::parseNumber("+7", value) && value == 7);
    EXPECT_TRUE(!tiff::parseNumber("1,5", value));
    EXPECT_TRUE(!tiff::parseNumber("abc", value));
    EXPECT_EQ(tiff::formatNumber(1234567.0), std::string("1.23457e+06"));
    EXPECT_EQ(tiff::formatNumber(0.5), std::string("0.5"));
    EXPECT_EQ(tiff::csvField("a;b"), std::string("\"a;b\""));
    EXPECT_EQ(tiff::csvField("x\"y"), std::string("\"x\"\"y\""));
    EXPECT_EQ(tiff::csvField("plain"), std::string("plain"));
    EXPECT_EQ(tiff::sanitizeFileName("a:b/c*?"), std::string("abc"));
}

static void testValuePath() {
    const std::string slice1 =
        "<R>\r\n  <Pos>\r\n    <X>1.5</X>\r\n  </Pos>\r\n  <Pos>\r\n    <X>7</X>\r\n  </Pos>\r\n</R>";
    const std::string slice2 =
        "<R>\r\n  <Pos>\r\n    <X>2.5</X>\r\n  </Pos>\r\n  <Pos>\r\n    <X>8</X>\r\n  </Pos>\r\n</R>";
    const auto path = tiff::ValuePath::fromLine(slice1, 5);  // second <X>
    EXPECT_TRUE(path.has_value());
    if (path) {
        EXPECT_EQ(path->fullName(), std::string("/R/Pos[2]/X"));
        EXPECT_EQ(path->shortName(), std::string("Pos[2]/X"));
        EXPECT_EQ(path->evaluate(slice2).value_or("<none>"), std::string("8"));
    }
    EXPECT_TRUE(!tiff::ValuePath::fromLine(slice1, 1).has_value());  // <Pos> has child elements, no value

    const std::string text = "<?xml version=\"1.0\"?>\r\n<!-- block 1 -->\r\n<A><V>3</V></A>\r\n<B><V>4</V></B>";
    const auto multi = tiff::ValuePath::fromLine(text, 3);
    EXPECT_TRUE(multi.has_value());
    if (multi) {
        EXPECT_EQ(multi->fullName(), std::string("/B/V"));
        EXPECT_EQ(multi->evaluate(text).value_or("<none>"), std::string("4"));
        EXPECT_TRUE(!multi->evaluate("<A/>").has_value());
    }
}

static void testStack() {
    TempDir dir;
    auto write = [&](const std::string& name, const std::string& xml) {
        return dir.write(name, classicTiff(true, 50635, 2, &xml));
    };
    write("s10.tiff", "<R><V>10</V><T>x</T></R>");
    write("s2.tiff", "<R><V>2</V><T>x</T></R>");
    write("s1.TIF", "<R><V>1</V><T>x</T></R>");
    dir.write("notes.txt", "ignored");

    const auto stack = tiff::Stack::create("Test", tiff::Stack::filesInFolder(dir.path), 1);
    std::vector<std::string> names;
    for (const fs::path& file : stack->files()) names.push_back(tiff::fileNameText(file));
    EXPECT_EQ(names, (std::vector<std::string>{"s1.TIF", "s2.tiff", "s10.tiff"}));
    EXPECT_EQ(stack->displayText(1).rfind("<!-- Tiff++ stack \"Test\": slice 2 / 3 - s2.tiff -->\r\n<R>", 0),
              size_t(0));
    EXPECT_EQ(stack->changedLinesComparedToPrevious(1), (std::vector<bool>{false, true, false, false}));  // <V>

    const auto restored = tiff::Stack::deserialize("\xEF\xBB\xBF" + stack->serialize());
    EXPECT_TRUE(restored != nullptr);
    if (restored) {
        EXPECT_EQ(restored->files() == stack->files(), true);
        EXPECT_EQ(restored->index(), 1);
        EXPECT_EQ(restored->name(), std::string("Test"));
    }
    EXPECT_EQ(tiff::Stack::nameForFiles(stack->files()), dir.path.filename().string() + " (3 files)");

    stack->setIndex(99);
    EXPECT_EQ(stack->index(), 2);
}

static void testViewFiles() {
    TempDir dir;
    const tiff::ViewFiles views(dir.path / "views");
    const std::string xml = kXml;
    const fs::path image = dir.write("img 1.tif", classicTiff(true, 50635, 2, &xml));

    const fs::path view = views.write(image, "<x/>");
    EXPECT_EQ(view.filename().string(), std::string("img 1.tif.xml"));
    EXPECT_EQ(views.viewPath(image) == view, true);
    bool ok = false;
    EXPECT_EQ(tiff::readTextFile(view, ok), std::string("<x/>"));
    EXPECT_EQ(views.resolveImagePath(view).value_or("") == image, true);
    EXPECT_EQ(views.resolveImagePath(image).value_or("") == image, true);
    EXPECT_TRUE(!views.resolveImagePath(dir.path / "other.xml").has_value());
    views.write(image, "<y/>");  // overwrites the read-only file
    EXPECT_EQ(tiff::readTextFile(view, ok), std::string("<y/>"));

    const auto stack =
        tiff::Stack::create("My: Stack", {image, dir.write("img 2.tif", classicTiff(true, 50635, 2, &xml))});
    const fs::path stackView = views.writeStack(*stack, stack->displayText(0));
    EXPECT_EQ(stackView.filename().string(), std::string("My Stack [stack].xml"));
    EXPECT_TRUE(views.isStackView(stackView));
    EXPECT_TRUE(!views.isStackView(view));
    const auto loaded = views.loadStack(stackView);
    EXPECT_TRUE(loaded && loaded->count() == 2);

    views.cleanup(14);  // recent: kept
    EXPECT_TRUE(fs::exists(view));
    views.cleanup(-1);  // everything is older than "tomorrow"
    EXPECT_TRUE(!fs::exists(view));
}

static void testImaging() {
    imaging::Image image;
    image.width = 4;
    image.height = 2;
    image.gray = true;
    image.sourceBitsPerPixel = 16;
    image.gray16 = {100, 200, 300, 400, 500, 600, 700, 800};
    const imaging::Stats stats = imaging::computeStats(image);
    EXPECT_EQ(stats.min, 100);
    EXPECT_EQ(stats.max, 800);
    EXPECT_EQ(imaging::percentiles(stats.histogram.data(), stats.histogram.size(), 8, 0), std::make_pair(100, 800));
    EXPECT_EQ(imaging::percentiles(stats.histogram.data(), stats.histogram.size(), 8, 20), std::make_pair(200, 700));
    EXPECT_EQ(imaging::regionWindow(image, 1, 0, 2, 2, 0), std::make_pair(200, 700));

    imaging::Window window;
    window.lo = 100;
    window.hi = 800;
    std::vector<uint32_t> out;
    imaging::render(image, window, out);
    EXPECT_EQ(static_cast<int>(out[0]), static_cast<int>(0xFF000000u));
    EXPECT_EQ(static_cast<int>(out[7]), static_cast<int>(0xFFFFFFFFu));
    window.invert = true;
    imaging::render(image, window, out);
    EXPECT_EQ(static_cast<int>(out[0]), static_cast<int>(0xFFFFFFFFu));

    const std::vector<uint8_t> lut = imaging::buildLut(256, imaging::Window{0, 255, 2.0, false});
    EXPECT_EQ(static_cast<int>(lut[64]), 128);  // (64/255)^(1/2) * 255

    imaging::Image color;
    color.width = 1;
    color.height = 1;
    color.gray = false;
    color.bgra = {10, 20, 30, 255};
    imaging::render(color, imaging::Window{0, 255, 1.0, false}, out);
    EXPECT_EQ(static_cast<int>(out[0]), static_cast<int>(0xFF1E140Au));

    std::vector<uint64_t> bins;
    EXPECT_EQ(static_cast<int>(imaging::accumulate(image, bins)), 8);
    EXPECT_EQ(imaging::percentiles(bins, 8, 0), std::make_pair(100, 800));

    imaging::Image eight = image;
    eight.sourceBitsPerPixel = 8;
    EXPECT_EQ(eight.valueScale(), 257);
}

int main() {
    testTiffReader();
    testPrettyPrint();
    testStackHelpers();
    testValuePath();
    testStack();
    testViewFiles();
    testImaging();
    std::printf("%d/%d checks passed\n", g_total - g_failed, g_total);
    return g_failed == 0 ? 0 : 1;
}
