// Platform independent string, time and JSON helpers of the PathTrail core.
#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace text {

std::string toUtf8(const std::wstring& wide);
std::wstring fromUtf8(const std::string& bytes);

// Simple case folding (ASCII, Latin-1, Latin Extended-A, Greek, Cyrillic) for case-insensitive paths.
wchar_t fold(wchar_t c);
std::wstring folded(const std::wstring& s);
bool equalsNoCase(const std::wstring& a, const std::wstring& b);
bool containsNoCase(const std::wstring& haystack, const std::wstring& needle);
std::wstring trim(const std::wstring& s);

// Quoted JSON string literal (lone surrogates are replaced).
std::wstring jsonString(const std::wstring& value);
std::wstring jsonNumber(double value, int decimals);

// Parses a flat JSON object ({"type":"x","value":3}); strings are unescaped, other values kept as written.
// Returns false if the text is not such an object.
bool parseFlatJsonObject(const std::wstring& json, std::map<std::wstring, std::wstring>& out);

}  // namespace text

// Times are seconds since 1970-01-01 UTC (the log has second precision).
namespace timeutil {

int64_t daysFromCivil(int year, int month, int day);
void civilFromDays(int64_t days, int& year, int& month, int& day);
int64_t floorDiv(int64_t a, int64_t b);

std::string formatIsoUtc(int64_t seconds);  // 2026-11-14T09:30:05Z
bool parseIsoUtc(const std::string& s, int64_t& seconds);
std::wstring formatDate(int64_t days);  // 2026-11-14

}  // namespace timeutil
