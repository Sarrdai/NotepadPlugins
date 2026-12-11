#include "tiff.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <fstream>
#include <set>
#include <system_error>

#include "xml.h"

namespace tiff {

namespace {

constexpr int kMaxIfds = 64;
constexpr uint64_t kMaxTagsPerIfd = 4096;
constexpr uint64_t kMaxXmlBytes = 64ull * 1024 * 1024;
constexpr uint64_t kTailScanBytes = 4ull * 1024 * 1024;

// Random access to the file content (a file or, for tests, a byte string).
class Source {
public:
    virtual ~Source() = default;
    virtual uint64_t length() const = 0;
    virtual std::string bytes(uint64_t offset, uint64_t count) = 0;  // shorter at the end of the data
};

class FileSource : public Source {
public:
    explicit FileSource(const std::filesystem::path& path) : file_(path, std::ios::binary) {
        if (file_) {
            file_.seekg(0, std::ios::end);
            length_ = static_cast<uint64_t>(file_.tellg());
        }
    }
    bool ok() const { return static_cast<bool>(file_); }
    uint64_t length() const override { return length_; }
    std::string bytes(uint64_t offset, uint64_t count) override {
        if (offset >= length_) return {};
        count = std::min(count, length_ - offset);
        std::string out(static_cast<size_t>(count), '\0');
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(offset));
        file_.read(&out[0], static_cast<std::streamsize>(count));
        out.resize(static_cast<size_t>(std::max<std::streamsize>(0, file_.gcount())));
        return out;
    }

private:
    std::ifstream file_;
    uint64_t length_ = 0;
};

class MemorySource : public Source {
public:
    explicit MemorySource(const std::string& data) : data_(data) {}
    uint64_t length() const override { return data_.size(); }
    std::string bytes(uint64_t offset, uint64_t count) override {
        if (offset >= data_.size()) return {};
        return data_.substr(static_cast<size_t>(offset), static_cast<size_t>(std::min<uint64_t>(count, data_.size())));
    }

private:
    const std::string& data_;
};

class EndianReader {
public:
    explicit EndianReader(Source& source) : source_(source) {}
    bool littleEndian = true;
    uint64_t length() const { return source_.length(); }
    std::string bytes(uint64_t offset, uint64_t count) { return source_.bytes(offset, count); }

    uint16_t u16(uint64_t offset) { return u16(bytes(offset, 2), 0); }
    uint32_t u32(uint64_t offset) { return u32(bytes(offset, 4), 0); }
    uint64_t u64(uint64_t offset) { return u64(bytes(offset, 8), 0); }

    uint16_t u16(const std::string& b, size_t o) const {
        if (b.size() < o + 2) return 0;
        const auto* d = reinterpret_cast<const unsigned char*>(b.data()) + o;
        return static_cast<uint16_t>(littleEndian ? d[0] | d[1] << 8 : d[0] << 8 | d[1]);
    }
    uint32_t u32(const std::string& b, size_t o) const {
        if (b.size() < o + 4) return 0;
        const auto* d = reinterpret_cast<const unsigned char*>(b.data()) + o;
        return littleEndian ? static_cast<uint32_t>(d[0]) | static_cast<uint32_t>(d[1]) << 8 |
                                  static_cast<uint32_t>(d[2]) << 16 | static_cast<uint32_t>(d[3]) << 24
                            : static_cast<uint32_t>(d[3]) | static_cast<uint32_t>(d[2]) << 8 |
                                  static_cast<uint32_t>(d[1]) << 16 | static_cast<uint32_t>(d[0]) << 24;
    }
    uint64_t u64(const std::string& b, size_t o) const {
        if (b.size() < o + 8) return 0;
        const uint64_t lo = u32(b, littleEndian ? o : o + 4);
        const uint64_t hi = u32(b, littleEndian ? o + 4 : o);
        return hi << 32 | lo;
    }

private:
    Source& source_;
};

int typeSize(uint16_t type) {
    switch (type) {
        case 1:
        case 2:
        case 6:
        case 7:
            return 1;
        case 3:
        case 8:
            return 2;
        case 4:
        case 9:
        case 11:
        case 13:
            return 4;
        case 5:
        case 10:
        case 12:
        case 16:
        case 17:
        case 18:
            return 8;
        default:
            return 0;
    }
}

// Text of a byte payload: trailing NULs and a UTF-8 BOM removed, invalid UTF-8 replaced.
std::string decodeText(const std::string& bytes) {
    size_t length = bytes.size();
    while (length > 0 && bytes[length - 1] == '\0') --length;
    const size_t offset = length >= 3 && bytes.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    return xml::sanitizeUtf8(bytes.substr(offset, length - offset), false);
}

template <typename T>
std::string number(T value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return std::string(buffer, result.ptr);
}

std::string formatNumber(const EndianReader& r, const std::string& d, size_t o, uint16_t type) {
    switch (type) {
        case 3:
            return number(r.u16(d, o));
        case 8:
            return number(static_cast<int16_t>(r.u16(d, o)));
        case 4:
        case 13:
            return number(r.u32(d, o));
        case 9:
            return number(static_cast<int32_t>(r.u32(d, o)));
        case 5:
            return number(r.u32(d, o)) + "/" + number(r.u32(d, o + 4));
        case 10:
            return number(static_cast<int32_t>(r.u32(d, o))) + "/" + number(static_cast<int32_t>(r.u32(d, o + 4)));
        case 11: {
            const uint32_t bits = r.u32(d, o);
            float value;
            std::memcpy(&value, &bits, sizeof(value));
            return number(value);
        }
        case 12: {
            const uint64_t bits = r.u64(d, o);
            double value;
            std::memcpy(&value, &bits, sizeof(value));
            return number(value);
        }
        case 16:
        case 18:
            return number(r.u64(d, o));
        case 17:
            return number(static_cast<int64_t>(r.u64(d, o)));
        default:
            return "?";
    }
}

std::string trimPipes(const std::string& text) {
    size_t begin = 0, end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '|')) ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '|')) --end;
    return text.substr(begin, end - begin);
}

void readTagValue(EndianReader& r, Tag& tag, uint64_t byteCount, Metadata& result) {
    const bool isBytes = tag.type == 1 || tag.type == 2 || tag.type == 6 || tag.type == 7;
    if (isBytes) {
        const std::string probe = r.bytes(tag.valueOffset, std::min<uint64_t>(byteCount, 64));
        if (byteCount >= 2 && looksLikeXml(reinterpret_cast<const unsigned char*>(probe.data()), probe.size()) &&
            byteCount <= kMaxXmlBytes) {
            result.xmlBlocks.push_back(
                {"TIFF tag " + number(tag.id) + " (" + tagName(tag.id) + "), IFD " + number(tag.ifd),
                 decodeText(r.bytes(tag.valueOffset, byteCount))});
            tag.preview = "<XML, " + number(byteCount) + " bytes>";
        } else if (tag.type == 2) {
            std::string text = decodeText(r.bytes(tag.valueOffset, std::min<uint64_t>(byteCount, 512)));
            std::string replaced;
            for (char c : text) {
                if (c == '\0')
                    replaced += " | ";
                else
                    replaced += c;
            }
            tag.preview = trimPipes(replaced);
        } else {
            tag.preview = "<" + number(byteCount) + " bytes>";
        }
        return;
    }

    const uint64_t shown = std::min<uint64_t>(tag.count, 16);
    const size_t size = static_cast<size_t>(typeSize(tag.type));
    const std::string data = r.bytes(tag.valueOffset, shown * size);
    std::string preview;
    for (size_t i = 0; i < shown && (i + 1) * size <= data.size(); ++i) {
        if (i > 0) preview += ", ";
        preview += formatNumber(r, data, i * size, tag.type);
    }
    if (tag.count > shown) preview += ", ... (" + number(tag.count) + " values)";
    tag.preview = preview;
}

bool readHeader(EndianReader& r, Metadata& result, uint64_t& firstIfd) {
    firstIfd = 0;
    if (r.length() < 8) {
        result.error = "File too small for a TIFF header.";
        return false;
    }
    const std::string head = r.bytes(0, 4);
    if (head[0] == 'I' && head[1] == 'I') {
        r.littleEndian = true;
    } else if (head[0] == 'M' && head[1] == 'M') {
        r.littleEndian = false;
    } else {
        result.error = "No TIFF byte-order mark (II/MM).";
        return false;
    }
    const uint16_t magic = r.u16(2);
    if (magic == 42) {
        firstIfd = r.u32(4);
    } else if (magic == 43) {
        result.isBigTiff = true;
        firstIfd = r.u64(8);
    } else {
        result.error = "Unknown TIFF version " + number(magic) + ".";
        return false;
    }
    result.isTiff = true;
    result.littleEndian = r.littleEndian;
    return true;
}

void readIfds(EndianReader& r, Metadata& result, uint64_t ifdOffset) {
    const bool big = result.isBigTiff;
    const uint64_t entrySize = big ? 20 : 12;
    std::set<uint64_t> visited;
    for (int ifd = 0; ifd < kMaxIfds && ifdOffset > 0 && ifdOffset < r.length() && visited.insert(ifdOffset).second;
         ++ifd) {
        const uint64_t count = big ? r.u64(ifdOffset) : r.u16(ifdOffset);
        if (count == 0 || count > kMaxTagsPerIfd) break;
        const uint64_t entriesStart = ifdOffset + (big ? 8 : 2);
        const std::string entries = r.bytes(entriesStart, count * entrySize);
        if (entries.size() < count * entrySize) break;

        for (uint64_t i = 0; i < count; ++i) {
            const size_t e = static_cast<size_t>(i * entrySize);
            Tag tag;
            tag.ifd = ifd;
            tag.id = r.u16(entries, e);
            tag.type = r.u16(entries, e + 2);
            tag.count = big ? r.u64(entries, e + 4) : r.u32(entries, e + 4);
            const int size = typeSize(tag.type);
            const uint64_t inlineSize = big ? 8 : 4;
            const bool overflow = size > 0 && tag.count > UINT64_MAX / static_cast<uint64_t>(size);
            const uint64_t byteCount = overflow ? UINT64_MAX : tag.count * static_cast<uint64_t>(size);
            const uint64_t fieldPos = entriesStart + e + (big ? 12 : 8);
            tag.valueOffset =
                byteCount <= inlineSize ? fieldPos : (big ? r.u64(entries, e + 12) : r.u32(entries, e + 8));
            if (size == 0 || overflow || tag.valueOffset > r.length() || byteCount > r.length() - tag.valueOffset) {
                tag.preview = "<invalid>";
                result.tags.push_back(std::move(tag));
                continue;
            }
            readTagValue(r, tag, byteCount, result);
            result.tags.push_back(std::move(tag));
        }
        const uint64_t nextPos = entriesStart + count * entrySize;
        ifdOffset = big ? r.u64(nextPos) : r.u32(nextPos);
    }
}

// Fallback for XML simply appended after the TIFF structure.
void scanTailForXml(EndianReader& r, Metadata& result) {
    const uint64_t start = r.length() > kTailScanBytes ? r.length() - kTailScanBytes : 0;
    const std::string buffer = r.bytes(start, r.length() - start);
    const size_t xmlStart = buffer.find("<?xml");
    if (xmlStart == std::string::npos) return;
    const size_t xmlEnd = buffer.rfind('>');
    if (xmlEnd == std::string::npos || xmlEnd <= xmlStart) return;
    result.xmlBlocks.push_back({"Appended data at file offset " + number(start + xmlStart),
                                decodeText(buffer.substr(xmlStart, xmlEnd - xmlStart + 1))});
}

std::string previewText(const std::string& preview) {
    std::string text = xml::sanitizeUtf8(preview, true);
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());  // escapeText writes CRLF
    return xml::escapeText(text);
}

void readFrom(Source& source, Metadata& result) {
    result.fileSize = source.length();
    EndianReader reader(source);
    uint64_t firstIfd = 0;
    if (readHeader(reader, result, firstIfd)) readIfds(reader, result, firstIfd);
    if (result.xmlBlocks.empty()) scanTailForXml(reader, result);
}

}  // namespace

bool isTiffPath(const std::filesystem::path& path) {
    const auto ext = path.extension().native();  // wide on Windows: no conversion that could fail
    if (ext.size() != 4 && ext.size() != 5) return false;
    static const char kTiff[] = ".tiff";
    for (size_t i = 0; i < ext.size(); ++i) {
        auto c = ext[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<decltype(c)>(c + 32);
        if (c != static_cast<decltype(c)>(kTiff[i])) return false;
    }
    return true;
}

const char* tagName(uint16_t id) {
    switch (id) {
        case 254:
            return "NewSubfileType";
        case 256:
            return "ImageWidth";
        case 257:
            return "ImageLength";
        case 258:
            return "BitsPerSample";
        case 259:
            return "Compression";
        case 262:
            return "PhotometricInterpretation";
        case 266:
            return "FillOrder";
        case 269:
            return "DocumentName";
        case 270:
            return "ImageDescription";
        case 271:
            return "Make";
        case 272:
            return "Model";
        case 273:
            return "StripOffsets";
        case 274:
            return "Orientation";
        case 277:
            return "SamplesPerPixel";
        case 278:
            return "RowsPerStrip";
        case 279:
            return "StripByteCounts";
        case 280:
            return "MinSampleValue";
        case 281:
            return "MaxSampleValue";
        case 282:
            return "XResolution";
        case 283:
            return "YResolution";
        case 284:
            return "PlanarConfiguration";
        case 296:
            return "ResolutionUnit";
        case 305:
            return "Software";
        case 306:
            return "DateTime";
        case 315:
            return "Artist";
        case 316:
            return "HostComputer";
        case 317:
            return "Predictor";
        case 320:
            return "ColorMap";
        case 322:
            return "TileWidth";
        case 323:
            return "TileLength";
        case 324:
            return "TileOffsets";
        case 325:
            return "TileByteCounts";
        case 338:
            return "ExtraSamples";
        case 339:
            return "SampleFormat";
        case 340:
            return "SMinSampleValue";
        case 341:
            return "SMaxSampleValue";
        case 700:
            return "XMP";
        case 33432:
            return "Copyright";
        case 33723:
            return "IPTC";
        case 34377:
            return "Photoshop";
        case 34665:
            return "ExifIFD";
        case 34675:
            return "ICCProfile";
        default:
            return id >= 32768 ? "Private" : "Unknown";
    }
}

bool looksLikeXml(const unsigned char* d, size_t size) {
    size_t i = 0;
    if (size >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) i = 3;
    while (i < size && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) ++i;
    if (i + 1 >= size || d[i] != '<') return false;
    const unsigned char c = d[i + 1];
    return c == '?' || c == '!' || c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80;
}

Metadata read(const std::filesystem::path& path) {
    Metadata result;
    result.path = path;
    FileSource source(path);
    if (!source.ok()) {
        std::error_code ec;
        result.error = std::filesystem::exists(path, ec) ? "The file cannot be opened." : "The file does not exist.";
        return result;
    }
    readFrom(source, result);
    return result;
}

Metadata readBytes(const std::string& bytes, const std::filesystem::path& path) {
    Metadata result;
    result.path = path;
    MemorySource source(bytes);
    readFrom(source, result);
    return result;
}

std::string pathText(const std::filesystem::path& path) {
#if defined(_WIN32)
    const std::wstring wide = path.wstring();
    std::string out;
    for (size_t i = 0; i < wide.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < wide.size()) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<uint32_t>(wide[++i]) - 0xDC00);
        }
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
#else
    return path.string();
#endif
}

std::string buildDocument(const Metadata& meta) {
    if (meta.xmlBlocks.size() == 1) return xml::prettyPrint(meta.xmlBlocks[0].xml);

    std::string out;
    if (meta.xmlBlocks.size() > 1) {
        for (const XmlBlock& block : meta.xmlBlocks) {
            out += "<!-- " + xml::escapeComment(block.source) + " -->\r\n";
            out += xml::prettyPrint(block.xml) + "\r\n\r\n";
        }
        return out;
    }

    // No XML found: say so clearly and list the basic TIFF tags instead.
    const std::string reason =
        meta.error.empty() ? "This file contains no embedded XML." : "Could not read TIFF structure: " + meta.error;
    out += "<!--\r\n";
    out += "  NO XML FOUND\r\n";
    out += "  File:   " + xml::escapeComment(pathText(meta.path)) + "\r\n";
    out += "  Reason: " + xml::escapeComment(reason) + "\r\n";
    out += "-->\r\n";
    if (meta.isTiff) {
        out += std::string("<TiffInfo byteOrder=\"") + (meta.littleEndian ? "II" : "MM") + "\" bigTiff=\"" +
               (meta.isBigTiff ? "true" : "false") + "\" fileSize=\"" + number(meta.fileSize) + "\"";
        if (meta.tags.empty()) return out + " />";
        out += ">";
        for (const Tag& tag : meta.tags) {
            out += "\r\n  <Tag ifd=\"" + number(tag.ifd) + "\" id=\"" + number(tag.id) + "\" name=\"" +
                   tagName(tag.id) + "\">" + previewText(tag.preview) + "</Tag>";
        }
        out += "\r\n</TiffInfo>";
    }
    return out;
}

}  // namespace tiff
