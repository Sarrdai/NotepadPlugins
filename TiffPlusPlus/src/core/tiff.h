// TIFF metadata: header, image file directories and embedded XML. Pixel data is never read, so even huge images are
// processed in milliseconds.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tiff {

struct Tag {
    int ifd = 0;
    uint16_t id = 0;
    uint16_t type = 0;
    uint64_t count = 0;
    uint64_t valueOffset = 0;  // absolute file offset of the value (or of the inline value field)
    std::string preview;       // short textual representation (numbers or truncated text), UTF-8
};

struct XmlBlock {
    std::string source;  // where it was found, e.g. "TIFF tag 50635 (Private), IFD 0"
    std::string xml;     // UTF-8
};

struct Metadata {
    std::filesystem::path path;
    uint64_t fileSize = 0;
    bool isTiff = false;
    bool isBigTiff = false;
    bool littleEndian = true;
    std::string error;  // empty if the structure could be read
    std::vector<Tag> tags;
    std::vector<XmlBlock> xmlBlocks;
};

bool isTiffPath(const std::filesystem::path& path);  // *.tif, *.tiff (case insensitive)
const char* tagName(uint16_t id);
bool looksLikeXml(const unsigned char* data, size_t size);

Metadata read(const std::filesystem::path& path);
Metadata readBytes(const std::string& bytes, const std::filesystem::path& path = {});

// The text shown in Notepad++ for a TIFF file: the pretty printed XML, several blocks separated by comments, or a
// "NO XML FOUND" comment with the list of TIFF tags.
std::string buildDocument(const Metadata& meta);

// UTF-8 text of a path (for display and the XML view).
std::string pathText(const std::filesystem::path& path);

}  // namespace tiff
