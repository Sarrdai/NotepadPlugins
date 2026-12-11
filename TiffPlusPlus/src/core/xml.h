// Small non-validating XML parser and pretty printer (UTF-8). Enough for the XML embedded in TIFF files: elements,
// attributes, text, CDATA, comments, processing instructions and a DOCTYPE kept verbatim.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace xml {

struct Node {
    enum class Kind { Element, Text, CData, Comment, ProcessingInstruction, DocType };

    Kind kind = Kind::Element;
    std::string name;   // element: qualified name; processing instruction: target
    std::string value;  // text: decoded text; CDATA/comment/PI: raw content; DOCTYPE: complete markup
    std::vector<std::pair<std::string, std::string>> attributes;  // decoded values
    std::vector<Node> children;
    bool selfClosing = false;  // written as <a/> in the source
    int line = 0;              // 1-based line of the '<' of an element

    bool hasElementChildren() const;
};

struct Document {
    std::string declaration;  // normalized <?xml ...?>, empty if there was none
    std::vector<Node> nodes;  // top level nodes (comments, PIs, DOCTYPE, the root element)
};

// Parses a complete document (exactly one root element). Returns false and an error message (with line) on
// malformed input.
bool parseDocument(const std::string& text, Document& doc, std::string& error);

// Parses element content: any number of elements and text, no DOCTYPE. XML declarations anywhere in the text are
// ignored. Used to read several concatenated XML blocks at once.
bool parseFragment(const std::string& text, std::vector<Node>& nodes, std::string& error);

// Re-indents well-formed XML (two spaces, CRLF, like .NET's XmlWriter with Indent = true). Malformed XML is returned
// unchanged after a comment that names the problem.
std::string prettyPrint(const std::string& xml);

// Concatenated text of an element and all its descendants.
std::string textContent(const Node& node);

std::string escapeText(const std::string& text);       // & < >, newlines as CRLF
std::string escapeAttribute(const std::string& text);  // & < > " and whitespace as character references
std::string escapeComment(const std::string& text);    // "--" is not allowed inside comments

// Replaces invalid UTF-8 sequences by U+FFFD and drops characters that are not allowed in XML.
std::string sanitizeUtf8(const std::string& text, bool dropInvalidXmlChars);

}  // namespace xml
