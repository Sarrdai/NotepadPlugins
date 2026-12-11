#include "xml.h"

#include <cstdint>
#include <cstring>

namespace xml {

namespace {

bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool isNameStart(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == ':' || c >= 0x80;
}

bool isNameChar(unsigned char c) {
    return isNameStart(c) || (c >= '0' && c <= '9') || c == '.' || c == '-';
}

void appendUtf8(std::string& out, uint32_t cp) {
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

// CRLF and lone CR become LF, as an XML parser has to do.
std::string normalizeNewlines(const std::string& text) {
    if (text.find('\r') == std::string::npos) return text;
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            out += '\n';
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string withCrLf(const std::string& text) {
    std::string out;
    out.reserve(text.size() + text.size() / 32);
    for (char c : text) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text) {}

    bool document(Document& doc) {
        if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) p_ = 3;
        if (startsWith("<?xml") && p_ + 5 < s_.size() && (isSpace(s_[p_ + 5]) || s_[p_ + 5] == '?')) {
            if (!declaration(doc.declaration)) return false;
        }
        bool haveRoot = false;
        bool haveDocType = false;
        while (true) {
            skipSpace();
            if (p_ >= s_.size()) break;
            if (startsWith("<!--")) {
                Node node;
                if (!comment(node)) return false;
                doc.nodes.push_back(std::move(node));
            } else if (startsWith("<?")) {
                Node node;
                if (!processingInstruction(node, false)) return false;
                doc.nodes.push_back(std::move(node));
            } else if (startsWith("<!DOCTYPE")) {
                if (haveDocType || haveRoot) return fail("Unexpected DTD declaration.");
                haveDocType = true;
                Node node;
                if (!docType(node)) return false;
                doc.nodes.push_back(std::move(node));
            } else if (s_[p_] == '<' && p_ + 1 < s_.size() && isNameStart(static_cast<unsigned char>(s_[p_ + 1]))) {
                if (haveRoot) return fail("There are multiple root elements.");
                haveRoot = true;
                Node node;
                if (!element(node, false)) return false;
                doc.nodes.push_back(std::move(node));
            } else {
                return fail("Data at the root level is invalid.");
            }
        }
        if (!haveRoot) return fail("Root element is missing.");
        return true;
    }

    bool fragment(std::vector<Node>& nodes) {
        if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) p_ = 3;
        if (!content(nodes, true)) return false;
        if (p_ < s_.size()) return fail("Unexpected end tag.");
        return true;
    }

    const std::string& error() const { return error_; }

private:
    const std::string& s_;
    size_t p_ = 0;
    std::string error_;
    // Incremental line counting (positions only grow).
    size_t countedTo_ = 0;
    int line_ = 1;
    size_t lineStart_ = 0;

    int lineAt(size_t pos) {
        for (; countedTo_ < pos && countedTo_ < s_.size(); ++countedTo_) {
            const char c = s_[countedTo_];
            if (c == '\n' || (c == '\r' && (countedTo_ + 1 >= s_.size() || s_[countedTo_ + 1] != '\n'))) {
                ++line_;
                lineStart_ = countedTo_ + 1;
            }
        }
        return line_;
    }

    bool fail(const std::string& message) {
        if (error_.empty()) {
            const int line = lineAt(p_);
            error_ =
                message + " Line " + std::to_string(line) + ", position " + std::to_string(p_ - lineStart_ + 1) + ".";
        }
        return false;
    }

    bool startsWith(const char* text) const { return s_.compare(p_, std::strlen(text), text) == 0; }

    void skipSpace() {
        while (p_ < s_.size() && isSpace(s_[p_])) ++p_;
    }

    bool name(std::string& out) {
        if (p_ >= s_.size() || !isNameStart(static_cast<unsigned char>(s_[p_]))) return fail("Name expected.");
        const size_t start = p_;
        while (p_ < s_.size() && isNameChar(static_cast<unsigned char>(s_[p_]))) ++p_;
        out = s_.substr(start, p_ - start);
        return true;
    }

    // Decodes entity and character references; `attribute` also turns whitespace into spaces.
    bool decode(size_t begin, size_t end, bool attribute, std::string& out) {
        out.clear();
        out.reserve(end - begin);
        for (size_t i = begin; i < end; ++i) {
            const char c = s_[i];
            if (c == '&') {
                const size_t semi = s_.find(';', i);
                if (semi == std::string::npos || semi >= end || semi - i > 12) {
                    p_ = i;
                    return fail("An entity reference is not terminated.");
                }
                const std::string ref = s_.substr(i + 1, semi - i - 1);
                if (ref == "lt") {
                    out += '<';
                } else if (ref == "gt") {
                    out += '>';
                } else if (ref == "amp") {
                    out += '&';
                } else if (ref == "quot") {
                    out += '"';
                } else if (ref == "apos") {
                    out += '\'';
                } else if (ref.size() > 1 && ref[0] == '#') {
                    uint32_t cp = 0;
                    const bool hex = ref[1] == 'x';
                    const size_t digitsStart = hex ? 2 : 1;
                    if (digitsStart >= ref.size()) {
                        p_ = i;
                        return fail("Invalid character reference.");
                    }
                    for (size_t k = digitsStart; k < ref.size(); ++k) {
                        const char d = ref[k];
                        uint32_t v;
                        if (d >= '0' && d <= '9')
                            v = static_cast<uint32_t>(d - '0');
                        else if (hex && d >= 'a' && d <= 'f')
                            v = static_cast<uint32_t>(d - 'a' + 10);
                        else if (hex && d >= 'A' && d <= 'F')
                            v = static_cast<uint32_t>(d - 'A' + 10);
                        else {
                            p_ = i;
                            return fail("Invalid character reference.");
                        }
                        cp = cp * (hex ? 16 : 10) + v;
                        if (cp > 0x10FFFF) break;
                    }
                    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                        p_ = i;
                        return fail("Invalid character reference.");
                    }
                    appendUtf8(out, cp);
                } else {
                    p_ = i;
                    return fail("Reference to undeclared entity '" + ref + "'.");
                }
                i = semi;
            } else if (attribute && (c == '\t' || c == '\n')) {
                out += ' ';
            } else if (c == '\r') {
                out += attribute ? ' ' : '\n';
                if (i + 1 < end && s_[i + 1] == '\n') ++i;
            } else {
                out += c;
            }
        }
        return true;
    }

    bool declaration(std::string& out) {
        const size_t end = s_.find("?>", p_);
        if (end == std::string::npos) return fail("Unexpected end of file in the XML declaration.");
        // Pseudo attributes version, encoding, standalone; written back in the usual form.
        std::string result = "<?xml";
        size_t i = p_ + 5;
        while (i < end) {
            while (i < end && isSpace(s_[i])) ++i;
            if (i >= end) break;
            const size_t nameStart = i;
            while (i < end && isNameChar(static_cast<unsigned char>(s_[i]))) ++i;
            const std::string key = s_.substr(nameStart, i - nameStart);
            while (i < end && isSpace(s_[i])) ++i;
            if (key.empty() || i >= end || s_[i] != '=') {
                p_ = i;
                return fail("Invalid XML declaration.");
            }
            ++i;
            while (i < end && isSpace(s_[i])) ++i;
            if (i >= end || (s_[i] != '"' && s_[i] != '\'')) {
                p_ = i;
                return fail("Invalid XML declaration.");
            }
            const char quote = s_[i++];
            const size_t valueStart = i;
            while (i < end && s_[i] != quote) ++i;
            if (i >= end) {
                p_ = i;
                return fail("Invalid XML declaration.");
            }
            result += " " + key + "=\"" + s_.substr(valueStart, i - valueStart) + "\"";
            ++i;
        }
        out = result + "?>";
        p_ = end + 2;
        return true;
    }

    bool comment(Node& node) {
        const size_t start = p_ + 4;
        const size_t end = s_.find("--", start);
        if (end == std::string::npos) return fail("Unexpected end of file while parsing Comment.");
        if (end + 2 >= s_.size() || s_[end + 2] != '>') {
            p_ = end;
            return fail("An XML comment cannot contain '--', and '-' cannot be the last character.");
        }
        node.kind = Node::Kind::Comment;
        node.value = normalizeNewlines(s_.substr(start, end - start));
        p_ = end + 3;
        return true;
    }

    // Returns false on error; sets `skipped` for XML declarations inside a fragment.
    bool processingInstruction(Node& node, bool inFragment, bool* skipped = nullptr) {
        p_ += 2;
        std::string target;
        if (!name(target)) return false;
        const size_t end = s_.find("?>", p_);
        if (end == std::string::npos) return fail("Unexpected end of file while parsing processing instruction.");
        if (target.size() == 3 && (target[0] | 0x20) == 'x' && (target[1] | 0x20) == 'm' && (target[2] | 0x20) == 'l') {
            if (!inFragment) return fail("Unexpected XML declaration.");
            if (skipped) *skipped = true;
            p_ = end + 2;
            return true;
        }
        size_t dataStart = p_;
        while (dataStart < end && isSpace(s_[dataStart])) ++dataStart;
        node.kind = Node::Kind::ProcessingInstruction;
        node.name = target;
        node.value = normalizeNewlines(s_.substr(dataStart, end - dataStart));
        p_ = end + 2;
        return true;
    }

    bool docType(Node& node) {
        const size_t start = p_;
        int depth = 0;
        char quote = 0;
        for (size_t i = p_ + 9; i < s_.size(); ++i) {
            const char c = s_[i];
            if (quote) {
                if (c == quote) quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '[') {
                ++depth;
            } else if (c == ']') {
                --depth;
            } else if (c == '>' && depth <= 0) {
                node.kind = Node::Kind::DocType;
                node.value = normalizeNewlines(s_.substr(start, i + 1 - start));
                p_ = i + 1;
                return true;
            }
        }
        return fail("Unexpected end of file while parsing DTD.");
    }

    bool element(Node& node, bool inFragment) {
        node.kind = Node::Kind::Element;
        node.line = lineAt(p_);
        ++p_;  // '<'
        if (!name(node.name)) return false;
        while (true) {
            const size_t before = p_;
            skipSpace();
            if (p_ >= s_.size()) return fail("Unexpected end of file while parsing Name has occurred.");
            if (startsWith("/>")) {
                p_ += 2;
                node.selfClosing = true;
                return true;
            }
            if (s_[p_] == '>') {
                ++p_;
                break;
            }
            if (p_ == before) return fail("'" + std::string(1, s_[p_]) + "' is an unexpected token.");
            std::string attrName;
            if (!name(attrName)) return false;
            skipSpace();
            if (p_ >= s_.size() || s_[p_] != '=') return fail("'=' is expected.");
            ++p_;
            skipSpace();
            if (p_ >= s_.size() || (s_[p_] != '"' && s_[p_] != '\'')) return fail("Attribute value expected.");
            const char quote = s_[p_++];
            const size_t valueStart = p_;
            const size_t valueEnd = s_.find(quote, p_);
            if (valueEnd == std::string::npos) return fail("Unexpected end of file while parsing attribute value.");
            const size_t lt = s_.find('<', valueStart);
            if (lt != std::string::npos && lt < valueEnd) {
                p_ = lt;
                return fail("'<', hexadecimal value 0x3C, is an invalid attribute character.");
            }
            for (const auto& existing : node.attributes) {
                if (existing.first == attrName) return fail("'" + attrName + "' is a duplicate attribute name.");
            }
            std::string value;
            if (!decode(valueStart, valueEnd, true, value)) return false;
            node.attributes.emplace_back(attrName, std::move(value));
            p_ = valueEnd + 1;
        }
        if (!content(node.children, inFragment)) return false;
        // content() stops at "</"
        if (!startsWith("</"))
            return fail("Unexpected end of file has occurred. The element '" + node.name + "' is not closed.");
        p_ += 2;
        std::string endName;
        if (!name(endName)) return false;
        if (endName != node.name) {
            return fail("The '" + node.name + "' start tag on line " + std::to_string(node.line) +
                        " does not match the end tag of '" + endName + "'.");
        }
        skipSpace();
        if (p_ >= s_.size() || s_[p_] != '>') return fail("'>' is expected.");
        ++p_;
        return true;
    }

    // Element content up to (not including) the next end tag or the end of the text.
    bool content(std::vector<Node>& out, bool inFragment) {
        while (p_ < s_.size()) {
            if (s_[p_] != '<') {
                const size_t start = p_;
                const size_t lt = s_.find('<', p_);
                const size_t end = lt == std::string::npos ? s_.size() : lt;
                bool whitespace = true;
                for (size_t i = start; i < end && whitespace; ++i) whitespace = isSpace(s_[i]);
                if (!whitespace) {  // whitespace only text is insignificant and dropped
                    Node text;
                    text.kind = Node::Kind::Text;
                    if (!decode(start, end, false, text.value)) return false;
                    out.push_back(std::move(text));
                }
                p_ = end;
                continue;
            }
            if (startsWith("</")) return true;
            Node node;
            if (startsWith("<!--")) {
                if (!comment(node)) return false;
            } else if (startsWith("<![CDATA[")) {
                const size_t start = p_ + 9;
                const size_t end = s_.find("]]>", start);
                if (end == std::string::npos) return fail("Unexpected end of file while parsing CDATA section.");
                node.kind = Node::Kind::CData;
                node.value = normalizeNewlines(s_.substr(start, end - start));
                p_ = end + 3;
            } else if (startsWith("<?")) {
                bool skipped = false;
                if (!processingInstruction(node, inFragment, &skipped)) return false;
                if (skipped) continue;
            } else if (startsWith("<!")) {
                return fail("Unexpected DTD declaration.");
            } else {
                if (!element(node, inFragment)) return false;
            }
            out.push_back(std::move(node));
        }
        return true;
    }
};

// Indenting writer with the behavior of .NET's XmlWriter (Indent = true): no indentation inside mixed content.
class Writer {
public:
    std::string out;

    void node(const Node& n) {
        switch (n.kind) {
            case Node::Kind::Element:
                element(n);
                break;
            case Node::Kind::Text:
                mixed_ = true;
                out += escapeText(n.value);
                textPos_ = out.size();
                break;
            case Node::Kind::CData:
                mixed_ = true;
                out += "<![CDATA[" + withCrLf(n.value) + "]]>";
                textPos_ = out.size();
                break;
            case Node::Kind::Comment:
                indentIfNeeded();
                out += "<!--" + withCrLf(n.value) + "-->";
                break;
            case Node::Kind::ProcessingInstruction:
                indentIfNeeded();
                out += "<?" + n.name + (n.value.empty() ? "" : " " + withCrLf(n.value)) + "?>";
                break;
            case Node::Kind::DocType:
                indentIfNeeded();
                out += withCrLf(n.value);
                break;
        }
    }

private:
    bool mixed_ = false;
    std::vector<bool> mixedStack_;
    int level_ = 0;
    size_t textPos_ = 0;

    void indentIfNeeded() {
        if (!mixed_ && textPos_ != out.size()) {
            out += "\r\n";
            out.append(static_cast<size_t>(level_) * 2, ' ');
        }
    }

    void element(const Node& n) {
        indentIfNeeded();
        ++level_;
        mixedStack_.push_back(mixed_);
        out += '<';
        out += n.name;
        for (const auto& attribute : n.attributes) {
            out += ' ';
            out += attribute.first;
            out += "=\"";
            out += escapeAttribute(attribute.second);
            out += '"';
        }
        if (n.selfClosing && n.children.empty()) {
            --level_;
            mixed_ = mixedStack_.back();
            mixedStack_.pop_back();
            out += " />";
            return;
        }
        out += '>';
        const size_t contentPos = out.size();
        for (const Node& child : n.children) node(child);
        --level_;
        if (!mixed_ && contentPos != out.size() && textPos_ != out.size()) {
            out += "\r\n";
            out.append(static_cast<size_t>(level_) * 2, ' ');
        }
        mixed_ = mixedStack_.back();
        mixedStack_.pop_back();
        out += "</" + n.name + ">";
    }
};

void textContentInto(const Node& node, std::string& out) {
    for (const Node& child : node.children) {
        if (child.kind == Node::Kind::Text || child.kind == Node::Kind::CData)
            out += child.value;
        else if (child.kind == Node::Kind::Element)
            textContentInto(child, out);
    }
}

}  // namespace

bool Node::hasElementChildren() const {
    for (const Node& child : children) {
        if (child.kind == Kind::Element) return true;
    }
    return false;
}

bool parseDocument(const std::string& text, Document& doc, std::string& error) {
    Parser parser(text);
    doc = Document();
    if (parser.document(doc)) return true;
    error = parser.error();
    return false;
}

bool parseFragment(const std::string& text, std::vector<Node>& nodes, std::string& error) {
    Parser parser(text);
    nodes.clear();
    if (parser.fragment(nodes)) return true;
    error = parser.error();
    return false;
}

std::string prettyPrint(const std::string& xml) {
    Document doc;
    std::string error;
    if (!parseDocument(xml, doc, error))
        return "<!-- XML is not well-formed (" + escapeComment(error) + "); shown unformatted. -->\r\n" + xml;
    Writer writer;
    writer.out = doc.declaration;
    for (const Node& node : doc.nodes) writer.node(node);
    return writer.out;
}

std::string textContent(const Node& node) {
    std::string out;
    textContentInto(node, out);
    return out;
}

std::string escapeText(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 16);
    for (char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '\n':
                out += "\r\n";
                break;
            default:
                out += c;
        }
    }
    return out;
}

std::string escapeAttribute(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 16);
    for (char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '\t':
                out += "&#x9;";
                break;
            case '\n':
                out += "&#xA;";
                break;
            case '\r':
                out += "&#xD;";
                break;
            default:
                out += c;
        }
    }
    return out;
}

std::string escapeComment(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        out += text[i];
        if (text[i] == '-' && i + 1 < text.size() && text[i + 1] == '-') out += ' ';
    }
    return out;
}

std::string sanitizeUtf8(const std::string& text, bool dropInvalidXmlChars) {
    static const char kReplacement[] = "\xEF\xBF\xBD";
    std::string out;
    out.reserve(text.size());
    const auto* s = reinterpret_cast<const unsigned char*>(text.data());
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = s[i];
        uint32_t cp = 0;
        size_t length = 0;
        if (c < 0x80) {
            cp = c;
            length = 1;
        } else if (c >= 0xC2 && c <= 0xDF) {
            cp = c & 0x1F;
            length = 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            cp = c & 0x0F;
            length = 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            cp = c & 0x07;
            length = 4;
        }
        bool valid = length > 0 && i + length <= n;
        for (size_t k = 1; valid && k < length; ++k) {
            if ((s[i + k] & 0xC0) != 0x80)
                valid = false;
            else
                cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        if (valid && length > 1) {
            // Overlong forms, surrogates and values above U+10FFFF are invalid.
            if ((length == 3 && cp < 0x800) || (length == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
                (cp >= 0xD800 && cp <= 0xDFFF))
                valid = false;
        }
        if (!valid) {
            out += kReplacement;
            ++i;
            continue;
        }
        const bool allowed = !dropInvalidXmlChars ||
                             ((cp >= 0x20 || cp == 0x09 || cp == 0x0A || cp == 0x0D) && cp != 0xFFFE && cp != 0xFFFF);
        if (allowed) out.append(text, i, length);
        i += length;
    }
    return out;
}

}  // namespace xml
