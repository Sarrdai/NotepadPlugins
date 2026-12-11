#include "text.h"

#include <cmath>
#include <cstdio>
#include <cwctype>

namespace text {

std::string toUtf8(const std::wstring& wide) {
    std::string out;
    out.reserve(wide.size());
    for (size_t i = 0; i < wide.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(wide[i]);
        if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp <= 0xDBFF && i + 1 < wide.size()) {
            const uint32_t low = static_cast<uint32_t>(wide[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            }
        }
        if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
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
}

std::wstring fromUtf8(const std::string& bytes) {
    std::wstring out;
    out.reserve(bytes.size());
    size_t i = 0;
    const size_t n = bytes.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        uint32_t cp = 0xFFFD;
        size_t len = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0) {
            len = 2;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
        }
        if (len > 1) {
            if (i + len > n) {
                len = 1;
            } else {
                cp = c & (0xFF >> (len + 1));
                for (size_t k = 1; k < len; ++k) {
                    const unsigned char cc = static_cast<unsigned char>(bytes[i + k]);
                    if ((cc & 0xC0) != 0x80) {
                        cp = 0xFFFD;
                        len = k;
                        break;
                    }
                    cp = (cp << 6) | (cc & 0x3F);
                }
            }
        }
        i += len;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
        if (sizeof(wchar_t) == 2 && cp >= 0x10000) {
            cp -= 0x10000;
            out += static_cast<wchar_t>(0xD800 + (cp >> 10));
            out += static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
        } else {
            out += static_cast<wchar_t>(cp);
        }
    }
    return out;
}

wchar_t fold(wchar_t c) {
    const uint32_t u = static_cast<uint32_t>(c);
    if (u < 0x80) return (u >= 'a' && u <= 'z') ? static_cast<wchar_t>(u - 32) : c;
    if (u >= 0xE0 && u <= 0xFE && u != 0xF7) return static_cast<wchar_t>(u - 0x20);
    if (u >= 0x100 && u <= 0x17F) {
        if (u == 0x131 || u == 0x138 || u == 0x149 || u == 0x17F) return c;
        const bool oddLower = (u >= 0x139 && u <= 0x148) || (u >= 0x179 && u <= 0x17E);
        if (oddLower) return (u % 2 == 0) ? static_cast<wchar_t>(u - 1) : c;
        return (u % 2 == 1) ? static_cast<wchar_t>(u - 1) : c;
    }
    if (u >= 0x3B1 && u <= 0x3C9 && u != 0x3C2) return static_cast<wchar_t>(u - 0x20);
    if (u >= 0x430 && u <= 0x44F) return static_cast<wchar_t>(u - 0x20);
    if (u >= 0x450 && u <= 0x45F) return static_cast<wchar_t>(u - 0x50);
    return c;
}

std::wstring folded(const std::wstring& s) {
    std::wstring out(s);
    for (auto& c : out) c = fold(c);
    return out;
}

bool equalsNoCase(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (fold(a[i]) != fold(b[i])) return false;
    }
    return true;
}

bool containsNoCase(const std::wstring& haystack, const std::wstring& needle) {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && fold(haystack[i + k]) == fold(needle[k])) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}

std::wstring trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::iswspace(s[a])) ++a;
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring jsonString(const std::wstring& value) {
    static const wchar_t* const hex = L"0123456789abcdef";
    std::wstring out;
    out.reserve(value.size() + 2);
    out += L'"';
    for (size_t i = 0; i < value.size(); ++i) {
        const wchar_t c = value[i];
        switch (c) {
            case L'"':
                out += L"\\\"";
                break;
            case L'\\':
                out += L"\\\\";
                break;
            case L'\n':
                out += L"\\n";
                break;
            case L'\r':
                out += L"\\r";
                break;
            case L'\t':
                out += L"\\t";
                break;
            default:
                if (static_cast<uint32_t>(c) < 0x20) {
                    out += L"\\u00";
                    out += hex[(c >> 4) & 0xF];
                    out += hex[c & 0xF];
                } else if (sizeof(wchar_t) == 2 && c >= 0xD800 && c <= 0xDBFF) {
                    if (i + 1 < value.size() && value[i + 1] >= 0xDC00 && value[i + 1] <= 0xDFFF) {
                        out += c;
                        out += value[++i];
                    } else {
                        out += L'\xFFFD';
                    }
                } else if (c >= 0xD800 && c <= 0xDFFF) {
                    out += L'\xFFFD';
                } else {
                    out += c;
                }
        }
    }
    out += L'"';
    return out;
}

std::wstring jsonNumber(double value, int decimals) {
    if (!std::isfinite(value)) return L"0";
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    std::string s = buffer;
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return std::wstring(s.begin(), s.end());
}

namespace {

void skipSpace(const std::wstring& s, size_t& i) {
    while (i < s.size() && (s[i] == L' ' || s[i] == L'\t' || s[i] == L'\r' || s[i] == L'\n')) ++i;
}

int hexValue(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

bool parseString(const std::wstring& s, size_t& i, std::wstring& out) {
    if (i >= s.size() || s[i] != L'"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        const wchar_t c = s[i++];
        if (c == L'"') return true;
        if (c != L'\\') {
            out += c;
            continue;
        }
        if (i >= s.size()) return false;
        const wchar_t e = s[i++];
        switch (e) {
            case L'n':
                out += L'\n';
                break;
            case L'r':
                out += L'\r';
                break;
            case L't':
                out += L'\t';
                break;
            case L'b':
                out += L'\b';
                break;
            case L'f':
                out += L'\f';
                break;
            case L'u': {
                if (i + 4 > s.size()) return false;
                uint32_t cp = 0;
                for (int k = 0; k < 4; ++k) {
                    const int h = hexValue(s[i + k]);
                    if (h < 0) return false;
                    cp = cp * 16 + static_cast<uint32_t>(h);
                }
                i += 4;
                out += static_cast<wchar_t>(cp);  // surrogate pairs stay pairs on 16-bit wchar_t
                break;
            }
            default:
                out += e;  // \" \\ \/
        }
    }
    return false;
}

// Skips a nested value (object or array) without interpreting it.
bool skipNested(const std::wstring& s, size_t& i) {
    int depth = 0;
    std::wstring ignored;
    while (i < s.size()) {
        const wchar_t c = s[i];
        if (c == L'"') {
            if (!parseString(s, i, ignored)) return false;
            continue;
        }
        if (c == L'{' || c == L'[') ++depth;
        if (c == L'}' || c == L']') {
            --depth;
            if (depth == 0) {
                ++i;
                return true;
            }
        }
        ++i;
    }
    return false;
}

}  // namespace

bool parseFlatJsonObject(const std::wstring& json, std::map<std::wstring, std::wstring>& out) {
    out.clear();
    size_t i = 0;
    skipSpace(json, i);
    if (i >= json.size() || json[i] != L'{') return false;
    ++i;
    skipSpace(json, i);
    if (i < json.size() && json[i] == L'}') return true;
    while (i < json.size()) {
        std::wstring key;
        skipSpace(json, i);
        if (!parseString(json, i, key)) return false;
        skipSpace(json, i);
        if (i >= json.size() || json[i] != L':') return false;
        ++i;
        skipSpace(json, i);
        if (i >= json.size()) return false;
        std::wstring value;
        if (json[i] == L'"') {
            if (!parseString(json, i, value)) return false;
        } else if (json[i] == L'{' || json[i] == L'[') {
            const size_t start = i;
            if (!skipNested(json, i)) return false;
            value = json.substr(start, i - start);
        } else {
            const size_t start = i;
            while (i < json.size() && json[i] != L',' && json[i] != L'}') ++i;
            value = trim(json.substr(start, i - start));
        }
        out[key] = value;
        skipSpace(json, i);
        if (i < json.size() && json[i] == L',') {
            ++i;
            continue;
        }
        if (i < json.size() && json[i] == L'}') return true;
        return false;
    }
    return false;
}

}  // namespace text

namespace timeutil {

int64_t floorDiv(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

// Howard Hinnant's civil calendar algorithms.
int64_t daysFromCivil(int year, int month, int day) {
    const int64_t y = static_cast<int64_t>(year) - (month <= 2 ? 1 : 0);
    const int64_t era = floorDiv(y, 400);
    const int64_t yoe = y - era * 400;
    const int64_t mp = (month + 9) % 12;
    const int64_t doy = (153 * mp + 2) / 5 + day - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void civilFromDays(int64_t days, int& year, int& month, int& day) {
    const int64_t z = days + 719468;
    const int64_t era = floorDiv(z, 146097);
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    year = static_cast<int>(yoe + era * 400 + (month <= 2 ? 1 : 0));
}

std::string formatIsoUtc(int64_t seconds) {
    const int64_t days = floorDiv(seconds, 86400);
    const int64_t rest = seconds - days * 86400;
    int y = 0, m = 0, d = 0;
    civilFromDays(days, y, m, d);
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, static_cast<int>(rest / 3600),
                  static_cast<int>(rest / 60 % 60), static_cast<int>(rest % 60));
    return buffer;
}

bool parseIsoUtc(const std::string& s, int64_t& seconds) {
    // exactly yyyy-MM-ddTHH:mm:ssZ
    if (s.size() != 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z')
        return false;
    auto num = [&s](size_t pos, size_t len, int& value) {
        value = 0;
        for (size_t k = pos; k < pos + len; ++k) {
            if (s[k] < '0' || s[k] > '9') return false;
            value = value * 10 + (s[k] - '0');
        }
        return true;
    };
    int y, mo, d, h, mi, se;
    if (!num(0, 4, y) || !num(5, 2, mo) || !num(8, 2, d) || !num(11, 2, h) || !num(14, 2, mi) || !num(17, 2, se))
        return false;
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return false;
    seconds = daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
    return true;
}

std::wstring formatDate(int64_t days) {
    int y = 0, m = 0, d = 0;
    civilFromDays(days, y, m, d);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", y, m, d);
    const std::string s = buffer;
    return std::wstring(s.begin(), s.end());
}

}  // namespace timeutil
