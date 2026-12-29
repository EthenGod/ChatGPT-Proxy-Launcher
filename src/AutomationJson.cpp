// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "JsonFields.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <emmintrin.h>
#include <intrin.h>

namespace automation {
Json Json::Number(long long value) { Json j; j.type = Type::Number; j.text = std::to_wstring(value); return j; }
Json Json::Object() { Json j; j.type = Type::Object; return j; }
Json Json::Array() { Json j; j.type = Type::Array; return j; }
Json::Members::Members(const Members& other)
    : entries(other.empty() ? nullptr : std::make_unique<Map>(*other.entries)) {}
Json::Members::Map& Json::Members::Ensure() {
    if (!entries) entries = std::make_unique<Map>();
    return *entries;
}
const Json* Json::Members::Find(const wchar_t* key) const {
    if (!entries) return nullptr;
    const auto it = entries->find(key);
    return it == entries->end() ? nullptr : &it->second;
}
void Json::Members::erase(const wchar_t* key) {
    if (!entries) return;
    const auto it = entries->find(key);
    if (it != entries->end()) entries->erase(it);
}
void Json::Swap(Json& other) noexcept {
    std::swap(type, other.type);
    std::swap(boolean, other.boolean);
    text.swap(other.text);
    array.swap(other.array);
    object.entries.swap(other.object.entries);
}
bool Json::Insert(std::wstring&& key, Json&& value) {
    if (type != Type::Object) throw Invalid("expected-object");
    return object.Ensure().emplace(std::move(key), std::move(value)).second;
}
bool Json::Has(const wchar_t* key) const { return type == Type::Object && object.Find(key); }
const Json& Json::At(const wchar_t* key) const {
    if (type == Type::Object) {
        if (const auto value = object.Find(key)) return *value;
    }
    throw Invalid("missing-field");
}
Json& Json::operator[](const wchar_t* key) {
    if (type != Type::Object) throw Invalid("expected-object");
    auto& fields = object.Ensure();
    const auto found = fields.lower_bound(key);
    if (found != fields.end() && found->first == key) return found->second;
    return fields.try_emplace(found, key)->second;
}
const std::wstring& Json::String(size_t maximum) const {
    if (type != Type::String || text.size() > maximum || text.find(L'\0') != text.npos) throw Invalid("invalid-string");
    return text;
}
bool Json::Bool() const { if (type != Type::Boolean) throw Invalid("expected-boolean"); return boolean; }
// A validated JSON integer has no leading zeroes. Any 19 decimal digits fit in
// uint64_t, so check the signed range once, including the asymmetric lower limit.
static long long BoundedInteger(std::wstring_view digits, bool negative, long long minimum, long long maximum) {
    if (digits.empty() || digits.size() > 19) throw Invalid("integer-out-of-range");
    unsigned long long magnitude = 0;
    for (const auto c : digits) {
        const unsigned digit = c - L'0';
        if (digit > 9) throw Invalid("integer-out-of-range");
        magnitude = magnitude * 10 + digit;
    }
    constexpr auto lowest = std::numeric_limits<long long>::min();
    constexpr auto sign = 1ull << 63;
    if (magnitude > sign || (magnitude == sign && !negative)) throw Invalid("integer-out-of-range");
    const auto value = magnitude == sign ? lowest :
        negative ? -static_cast<long long>(magnitude) : static_cast<long long>(magnitude);
    if (value < minimum || value > maximum) throw Invalid("integer-out-of-range");
    return value;
}
long long Json::Integer(long long minimum, long long maximum) const {
    if (type != Type::Number) throw Invalid("expected-integer");
    // Work in decimal, not floating point: 1.00000000000000001 must not become version 1.
    const bool negative = !text.empty() && text[0] == L'-';
    if (text.find_first_of(L".eE") == text.npos)
        return BoundedInteger(std::wstring_view(text).substr(negative ? 1 : 0), negative, minimum, maximum);
    const auto exponentAt = text.find_first_of(L"eE");
    auto digits = text.substr(negative ? 1 : 0, exponentAt == text.npos ? text.npos : exponentAt - (negative ? 1 : 0));
    const auto dot = digits.find(L'.');
    int scale = dot == digits.npos ? 0 : -static_cast<int>(digits.size() - dot - 1);
    if (dot != digits.npos) digits.erase(dot, 1);
    const auto nonzero = digits.find_first_not_of(L'0');
    if (nonzero == digits.npos) { if (minimum > 0 || maximum < 0) throw Invalid("integer-out-of-range"); return 0; }
    digits.erase(0, nonzero);
    if (exponentAt != text.npos) {
        const auto exponent = text.substr(exponentAt + 1);
        if (exponent.size() > 6) throw Invalid("integer-out-of-range");
        scale += _wtoi(exponent.c_str());
    }
    while (scale < 0 && digits.back() == L'0') { digits.pop_back(); ++scale; }
    if (scale < 0 || scale > 19 || digits.size() + scale > 19) throw Invalid("integer-out-of-range");
    digits.append(static_cast<size_t>(scale), L'0');
    return BoundedInteger(digits, negative, minimum, maximum);
}
void Json::Fields(std::initializer_list<const wchar_t*> allowed) const {
    if (type != Type::Object) throw Invalid("expected-object");
    for (const auto& item : object)
        if (std::none_of(allowed.begin(), allowed.end(), [&](const wchar_t* name) { return item.first == name; }))
            throw Invalid("unknown-field");
}
std::wstring FromUtf8(std::string_view text) {
    if (text.empty()) return {};
    if (text.size() > INT_MAX) throw Invalid("text-too-large");
    if (text.size() <= 128) {
        wchar_t shortText[128];
        const int used = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
            static_cast<int>(text.size()), shortText, _countof(shortText));
        if (!used) throw Invalid("invalid-utf8");
        return std::wstring(shortText, used);
    }
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (!n) throw Invalid("invalid-utf8");
    std::wstring out(n, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), n)) throw Invalid("invalid-utf8");
    return out;
}
static int Utf8Size(const std::wstring& text) {
    if (text.empty()) return 0;
    if (text.size() > INT_MAX) throw Invalid("text-too-large");
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (!n) throw Invalid("invalid-unicode");
    return n;
}
static void Encode(const std::wstring& text, char* output, int n) {
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), output, n, nullptr, nullptr) != n)
        throw Invalid("invalid-unicode");
}
std::string Utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const auto n = Utf8Size(text);
    std::string out(n, '\0');
    Encode(text, out.data(), n);
    return out;
}
namespace {
// Skip only complete ASCII blocks. The first unexamined block may begin
// with more ASCII, but never inside a valid multi-byte character.
size_t AsciiBlocks(std::string_view bytes) {
    size_t i = 0;
    for (; bytes.size() - i >= 64; i += 64) {
        const auto* src = reinterpret_cast<const __m128i*>(bytes.data() + i);
        const auto a = _mm_or_si128(_mm_loadu_si128(src), _mm_loadu_si128(src + 1));
        const auto b = _mm_or_si128(_mm_loadu_si128(src + 2), _mm_loadu_si128(src + 3));
        if (_mm_movemask_epi8(_mm_or_si128(a, b))) return i;
    }
    for (; bytes.size() - i >= 16; i += 16)
        if (_mm_movemask_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes.data() + i)))) return i;
    for (; i < bytes.size(); ++i) if (static_cast<unsigned char>(bytes[i]) >= 128) return i;
    return i;
}
// The Windows x64 target has SSE2. Stop at any escape, quote or control byte. UTF-8 continuation
// bytes cannot match these delimiters. Only load complete blocks.
size_t PlainEnd(std::string_view input, size_t pos, bool& ascii) {
    auto seen = _mm_setzero_si128();
    for (; input.size() - pos >= 16; pos += 16) {
        const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(input.data() + pos));
        const auto control = _mm_cmpeq_epi8(_mm_subs_epu8(v, _mm_set1_epi8(31)), _mm_setzero_si128());
        const auto quotes = _mm_or_si128(_mm_cmpeq_epi8(v, _mm_set1_epi8('"')),
            _mm_cmpeq_epi8(v, _mm_set1_epi8('\\')));
        const auto end = _mm_movemask_epi8(_mm_or_si128(control, quotes));
        if (end) {
            unsigned long first;
            _BitScanForward(&first, end);
            ascii = !_mm_movemask_epi8(seen) && !(_mm_movemask_epi8(v) & ((1 << first) - 1));
            return pos + first;
        }
        seen = _mm_or_si128(v, seen);
    }
    ascii = !_mm_movemask_epi8(seen);
    while (pos < input.size()) {
        const auto c = static_cast<unsigned char>(input[pos]);
        if (c < 32 || c == '"' || c == '\\') break;
        if (c >= 128) ascii = false;
        ++pos;
    }
    return pos;
}
// Count each non-continuation byte once and every four-byte lead once
// more for its surrogate pair. This only chooses the destination size.
// Windows still validates the complete token, including all continuations.
std::wstring WideText(std::string_view text) {
    if (text.size() < 256) return FromUtf8(text);
    auto sums = _mm_setzero_si128();
    size_t i = 0;
    for (; text.size() - i >= 16; i += 16) {
        const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(text.data() + i));
        // Signed bytes -128..-65 are the 0x80..0xbf continuations.
        const auto lead = _mm_cmpgt_epi8(v, _mm_set1_epi8(-65));
        const auto high = _mm_set1_epi8(-16); // 0xf0
        const auto pair = _mm_cmpeq_epi8(_mm_and_si128(v, high), high);
        const auto units = _mm_sub_epi8(_mm_setzero_si128(), _mm_add_epi8(lead, pair));
        sums = _mm_add_epi64(sums, _mm_sad_epu8(units, _mm_setzero_si128()));
    }
    size_t length = _mm_cvtsi128_si64(_mm_add_epi64(sums, _mm_srli_si128(sums, 8)));
    for (; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        length += ((c & 0xc0) != 0x80) + (c >= 0xf0);
    }
    if (!length || length > text.size()) throw Invalid("invalid-utf8");
    std::wstring out(length, L'\0');
    const auto n = static_cast<int>(length);
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), n) != n)
        throw Invalid("invalid-utf8");
    return out;
}
std::wstring PlainText(std::string_view bytes, size_t length, bool ascii) {
    // Most keys fit in one block. Only load it if all sixteen bytes are
    // inside the input. Only the validated prefix belongs to this token.
    if (ascii && length < 16 && bytes.size() >= 16) {
        wchar_t small[16];
        const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes.data()));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(small), _mm_unpacklo_epi8(v, _mm_setzero_si128()));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(small + 8), _mm_unpackhi_epi8(v, _mm_setzero_si128()));
        return std::wstring(small, length);
    }
    const auto text = bytes.substr(0, length);
    if (!ascii) return WideText(text);
    std::wstring out(text.size(), L'\0');
    size_t i = 0;
    for (; text.size() - i >= 16; i += 16) {
        const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(text.data() + i));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data() + i), _mm_unpacklo_epi8(v, _mm_setzero_si128()));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data() + i + 8), _mm_unpackhi_epi8(v, _mm_setzero_si128()));
    }
    for (; i < text.size(); ++i) out[i] = text[i];
    return out;
}
class Reader {
    std::string_view s;
    size_t p = 0;
    void CheckEncoding() const {
        const size_t skip = AsciiBlocks(s);
        if (skip < s.size() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                s.data() + skip, static_cast<int>(s.size() - skip), nullptr, 0))
            throw Invalid("invalid-utf8");
    }
    char Peek() const { return p < s.size() ? s[p] : 0; }
    char Take() { if (p == s.size()) throw Invalid("incomplete-json"); return s[p++]; }
    void Space() {
        while (Peek() == ' ' || Peek() == '\t' || Peek() == '\r' || Peek() == '\n') ++p;
    }
    void Expect(char c) { if (Take() != c) throw Invalid("invalid-json"); }
    template<class Text>
    static wchar_t Hex(const Text& text, size_t& pos, bool closed) {
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            if (pos == text.size()) throw Invalid(closed ? "invalid-unicode-escape" : "incomplete-json");
            const wchar_t c = text[pos++];
            const unsigned digit = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : 16;
            if (digit == 16) throw Invalid("invalid-unicode-escape");
            value = value * 16 + digit;
        }
        return static_cast<wchar_t>(value);
    }
    std::wstring String() {
        Expect('"');
        const size_t start = p;
        bool ascii;
        p = PlainEnd(s, p, ascii);
        if (Peek() == '"') {
            const auto n = p - start;
            ++p;
            return PlainText(s.substr(start), n, ascii);
        }
        if (Peek() != '\\') throw Invalid(p == s.size() ? "incomplete-json" : "invalid-json-string");

        // Convert an escaped token once, even if it contains many short runs of
        // non-ASCII text. Quotes following an odd run of backslashes are escaped.
        // Byte offsets also count UTF-16 units only for a pure ASCII prefix.
        const size_t prefix = ascii ? p - start : 0;
        size_t stop = p;
        for (;;) {
            stop = s.find('"', stop);
            if (stop == s.npos) break;
            size_t slash = stop;
            while (slash - start >= 16 && s[slash - 1] == '\\') {
                const auto run = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s.data() + slash - 16));
                if (_mm_movemask_epi8(_mm_cmpeq_epi8(run, _mm_set1_epi8('\\'))) != 0xffff) break;
                slash -= 16;
            }
            while (slash > start && s[slash - 1] == '\\') --slash;
            if ((stop - slash) % 2 == 0) break;
            ++stop;
        }
        const auto token = s.substr(start, stop - start);
        auto out = PlainText(s.substr(start), token.size(), ascii && AsciiBlocks(token.substr(prefix)) == token.size() - prefix);
        size_t used = prefix;
        bool unicodeEscape = false;
        for (size_t i = prefix; i < out.size();) {
            auto c = out[i++];
            if (c < 32) throw Invalid("invalid-json-string");
            if (c == L'\\') {
                if (i == out.size()) throw Invalid("incomplete-json");
                c = out[i++];
                switch (c) {
                case L'"': case L'\\': case L'/': break;
                case L'b': c = L'\b'; break; case L'f': c = L'\f'; break;
                case L'n': c = L'\n'; break; case L'r': c = L'\r'; break; case L't': c = L'\t'; break;
                case L'u': c = Hex(out, i, stop != s.npos); unicodeEscape = true; break;
                default: throw Invalid("invalid-json-escape");
                }
                if (!c) throw Invalid("nul-string");
            }
            out[used++] = c;
            // Check one block periodically on the scalar path. Do not load a
            // full vector for every single slash in escape-heavy text.
            if ((i & 7) == 0 && out.size() - i >= 8 && out[i] != L'\\') {
                do {
                    const auto units = _mm_loadu_si128(reinterpret_cast<const __m128i*>(out.data() + i));
                    const auto control = _mm_cmpeq_epi16(_mm_subs_epu16(units, _mm_set1_epi16(31)), _mm_setzero_si128());
                    const auto slash = _mm_cmpeq_epi16(units, _mm_set1_epi16('\\'));
                    if (_mm_movemask_epi8(_mm_or_si128(control, slash))) break;
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data() + used), units);
                    i += 8;
                    used += 8;
                } while (out.size() - i >= 8);
            }
        }
        if (stop == s.npos) throw Invalid("incomplete-json");
        out.resize(used);
        p = stop + 1;
        // FromUtf8 already checked the literal text. Only \u escapes can introduce lone surrogates.
        if (!unicodeEscape) return out;
        for (size_t i = 0; i < out.size(); ++i) {
            const unsigned c = out[i];
            if (c >= 0xd800 && c <= 0xdbff) {
                if (++i == out.size() || out[i] < 0xdc00 || out[i] > 0xdfff) throw Invalid("invalid-surrogate");
            } else if (c >= 0xdc00 && c <= 0xdfff) throw Invalid("invalid-surrogate");
        }
        return out;
    }
    // Selected replies have already passed a whole-input UTF-8 check. Scan
    // unused text without expanding release notes to UTF-16. A high surrogate
    // can only pair with another escape. Literal UTF-8 cannot contain either half.
    void SkipText() {
        size_t at = p + 1;
        while (at < s.size()) {
            bool ascii;
            at = PlainEnd(s, at, ascii);
            if (at < s.size() && s[at] == '"') { p = at + 1; return; }
            if (at + 1 >= s.size()) throw Invalid("incomplete-json");
            if (s[at] != '\\') throw Invalid("invalid-json-string");
            const auto escape = s[at + 1];
            at += 2;
            if (escape == 'u') {
                const auto unit = Hex(s, at, false);
                if (!unit) throw Invalid("nul-string");
                if (unit < 0xd800 || unit > 0xdfff) continue;
                if (unit >= 0xdc00 || s.substr(at, 2) != "\\u") throw Invalid("invalid-surrogate");
                at += 2;
                const auto low = Hex(s, at, false);
                if (low < 0xdc00 || low > 0xdfff) throw Invalid("invalid-surrogate");
            } else if (std::string_view("\"\\/bfnrt").find(escape) == s.npos) throw Invalid("invalid-json-escape");
        }
        throw Invalid("incomplete-json");
    }
    bool Digit() const { return Peek() >= '0' && Peek() <= '9'; }
    struct Selection {
        std::initializer_list<std::wstring_view> fields;
        size_t remaining;
        size_t keyLimit;
        // Share capacity across siblings. A child only compares and erases
        // its own suffix, even if growing the vector relocated the parent.
        std::vector<std::wstring> omitted;
        void Finish(size_t start) {
            if (omitted.size() == start) return;
            if (omitted.size() > start + 1) {
                const auto begin = omitted.begin() + start;
                std::sort(begin, omitted.end());
                if (std::adjacent_find(begin, omitted.end()) != omitted.end()) throw Invalid("duplicate-key");
            }
            omitted.resize(start);
        }
    };
    template<bool filter>
    Json Value(unsigned depth, Selection* selection, bool keep = true) {
        Space(); if (depth > contract::JsonDepth) throw Invalid("json-too-deep");
        const char c = Peek();
        if constexpr (filter) {
            if (keep) {
                if (!selection->remaining) throw Invalid("json-too-many-values");
                --selection->remaining;
            } else if (c == '"') { SkipText(); return {}; }
        }
        if (c == '"') return Json(String());
        if (c == '{' || c == '[') {
            ++p; Space(); const bool object = c == '{'; const char end = object ? '}' : ']';
            Json j = object ? Json::Object() : Json::Array();
            if (Peek() == end) { ++p; return j; }
            // A decoded key belongs to exactly one group. Keep the names of
            // discarded fields only until this particular object is closed.
            const size_t start = filter ? selection->omitted.size() : 0;
            for (;;) {
                Space();
                if (object) {
                    auto key = String(); Space(); Expect(':');
                    bool include = true;
                    if constexpr (filter) {
                        const auto fields = selection->fields;
                        include = keep && std::find(fields.begin(), fields.end(), key) != fields.end();
                        if (!include) {
                            if (selection->omitted.size() >= selection->keyLimit) throw Invalid("json-too-many-keys");
                            selection->omitted.push_back(std::move(key));
                        }
                    }
                    auto value = Value<filter>(depth + 1, selection, include);
                    if (include && !j.Insert(std::move(key), std::move(value))) throw Invalid("duplicate-key");
                } else {
                    auto value = Value<filter>(depth + 1, selection, keep);
                    if (keep) j.array.push_back(std::move(value));
                }
                Space(); const char sep = Take(); if (sep == end) break;
                if (sep != ',') throw Invalid("invalid-json-separator");
            }
            if constexpr (filter) selection->Finish(start);
            return j;
        }
        for (const std::string_view literal : {"null", "true", "false"}) {
            const auto n = literal.size();
            if (s.compare(p, n, literal) == 0) { p += n; return literal[0] == 'n' ? Json{} : Json(literal[0] == 't'); }
        }
        const size_t start = p;
        if (Peek() == '-') ++p;
        if (Peek() == '0') ++p;
        else { if (!Digit()) throw Invalid("invalid-number"); while (Digit()) ++p; }
        if (Peek() == '.') { ++p; if (!Digit()) throw Invalid("invalid-number"); while (Digit()) ++p; }
        if (Peek() == 'e' || Peek() == 'E') {
            ++p; if (Peek() == '+' || Peek() == '-') ++p;
            if (!Digit()) throw Invalid("invalid-number"); while (Digit()) ++p;
        }
        if constexpr (filter) { if (!keep) return {}; }
        Json j;
        j.type = Json::Type::Number;
        j.text = PlainText(s.substr(start), p - start, true);
        return j;
    }
public:
    explicit Reader(std::string_view text) : s(text) {}
    template<bool filter = false>
    Json Read(std::initializer_list<std::wstring_view> fields = {}, size_t budget = 0) {
        if (s.substr(0, 3) == "\xef\xbb\xbf") p += 3;
        // Each extra sibling requires a comma. Reject a bad tail before a
        // large list expands. Commas in strings only cause an extra check.
        // All strings still pass through the strict decoder on either path.
        const bool precheck = filter || (s.size() >= 4096 && std::count(s.begin(), s.end(), ',') >= 256);
        if (precheck) CheckEncoding();
        try {
            Selection selection{fields, budget, budget, {}};
            auto value = Value<filter>(0, filter ? &selection : nullptr);
            Space();
            if (p != s.size()) throw Invalid("json-trailing-data");
            return value;
        } catch (const Invalid&) {
            // Retain the protocol's encoding error even outside string literals.
            if (!precheck) CheckEncoding();
            throw;
        }
    }
};
// Compare parsed values directly. Object keys are sorted by Members. Number
// spelling and array order matter, just as they do in the serialized form.
bool Equal(const Json& a, const Json& b, unsigned depth) {
    if (depth > contract::OutputDepth) throw Invalid("json-too-deep");
    if (a.type != b.type) return false;
    switch (a.type) {
    case Json::Type::Null: return true;
    case Json::Type::Boolean: return a.boolean == b.boolean;
    case Json::Type::String:
    case Json::Type::Number: return a.text == b.text;
    case Json::Type::Array:
        if (a.array.size() != b.array.size()) return false;
        for (size_t i = 0; i < a.array.size(); ++i)
            if (!Equal(a.array[i], b.array[i], depth + 1)) return false;
        return true;
    case Json::Type::Object: {
        if (a.object.size() != b.object.size()) return false;
        auto it = b.object.begin();
        for (const auto& item : a.object) {
            if (item.first != it->first || !Equal(item.second, it->second, depth + 1)) return false;
            ++it;
        }
        return true;
    }
    }
    return false;
}

struct ByteCount {
    size_t size = 0;
    void operator+=(char) { ++size; }
    void operator+=(const char* s) { size += strlen(s); }
    void operator+=(const std::wstring& number) { size += number.size(); }
};
size_t Sum(__m128i total) {
    return _mm_cvtsi128_si64(total) + _mm_cvtsi128_si64(_mm_srli_si128(total, 8));
}
// A control needs five extra bytes. A quote or backslash needs one.
// Count UTF-8 only on the sizing pass. A valid surrogate pair uses
// one extra byte per code unit. The two masks must line up across blocks.
template<bool includeUtf8>
size_t ExtraBytes(std::wstring_view text) {
    const auto zero = _mm_setzero_si128();
    const auto one = _mm_set1_epi16(1);
    auto total = zero;
    unsigned pending = 0; // Two bits per UTF-16 unit in movemask_epi8.
    size_t i = 0;
    for (; text.size() - i >= 8; i += 8) {
        const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(text.data() + i));
        const auto control = _mm_cmpeq_epi16(_mm_subs_epu16(v, _mm_set1_epi16(31)), zero);
        const auto quotes = _mm_or_si128(_mm_cmpeq_epi16(v, _mm_set1_epi16('"')), _mm_cmpeq_epi16(v, _mm_set1_epi16('\\')));
        auto add = _mm_or_si128(_mm_and_si128(control, _mm_set1_epi16(5)), _mm_and_si128(quotes, one));
        if constexpr (includeUtf8) {
            const auto ascii = _mm_cmpeq_epi16(_mm_srli_epi16(v, 7), zero);
            if (pending || _mm_movemask_epi8(ascii) != 0xffff) {
                const auto high = _mm_cmpeq_epi16(_mm_srli_epi16(v, 10), _mm_set1_epi16(0xd800 >> 10));
                const auto low = _mm_cmpeq_epi16(_mm_srli_epi16(v, 10), _mm_set1_epi16(0xdc00 >> 10));
                const unsigned next = (static_cast<unsigned>(_mm_movemask_epi8(high)) << 2) | pending;
                if ((next & 0xffff) != static_cast<unsigned>(_mm_movemask_epi8(low))) throw Invalid("invalid-unicode");
                pending = next >> 16;
                const auto small = _mm_cmpeq_epi16(_mm_srli_epi16(v, 11), zero);
                add = _mm_or_si128(add, _mm_andnot_si128(ascii, one));
                add = _mm_add_epi16(add, _mm_andnot_si128(_mm_or_si128(small, _mm_or_si128(high, low)), one));
            }
        }
        total = _mm_add_epi64(total, _mm_sad_epu8(add, zero));
    }
    size_t extra = Sum(total);
    for (; i < text.size(); ++i) {
        const auto c = text[i];
        if constexpr (includeUtf8) {
            if ((pending != 0) != (c >= 0xdc00 && c <= 0xdfff)) throw Invalid("invalid-unicode");
            pending = c >= 0xd800 && c <= 0xdbff;
            if (c >= 128) extra += (c < 2048 || (c >= 0xd800 && c <= 0xdfff)) ? 1 : 2;
        }
        if (c < 32) extra += 5;
        else if (c == L'"' || c == L'\\') ++extra;
    }
    if (pending) throw Invalid("invalid-unicode");
    return extra;
}
void AppendString(ByteCount& out, std::wstring_view value) {
    if (value.size() > INT_MAX) throw Invalid("text-too-large");
    out.size += 2 + value.size() + ExtraBytes<true>(value);
}

// The UTF-8 output is sized before allocating. Check space at each write too:
// an incorrect size or a malformed hand-built value must not escape the buffer.
struct TooSmall {};
class Writer {
    char* p;
    char* const end;
    void Require(size_t n) const {
        if (n > static_cast<size_t>(end - p)) throw TooSmall{};
    }
public:
    Writer(char* start, size_t capacity) : p(start), end(start + capacity) {}
    void operator+=(char c) { Require(1); *p++ = c; }
    void operator+=(const char* literal) {
        const auto length = strlen(literal);
        Require(length);
        memcpy(p, literal, length);
        p += length;
    }
    void operator+=(const std::wstring& number) {
        Require(number.size());
        for (const auto c : number) {
            if (c >= 128) throw Invalid("invalid-number");
            *p++ = static_cast<char>(c);
        }
    }
private:
    static constexpr char hex[] = "0123456789abcdef";
    static void EscapeControl(char* dest, unsigned c) {
        memcpy(dest, "\\u00", 4);
        dest[4] = hex[c >> 4];
        dest[5] = hex[c & 15];
    }
    void UnicodeTail(std::wstring_view value) {
        // Encode once even if every character is followed by an escape.
        // UTF-8 never uses control bytes, quotes or backslashes inside a multibyte sequence.
        Require(value.size());
        const auto n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), p, static_cast<int>(end - p), nullptr, nullptr);
        if (!n) {
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) throw TooSmall{};
            throw Invalid("invalid-unicode");
        }
        auto* const begin = p;
        p += n;
        auto extra = ExtraBytes<false>(value);
        Require(extra);
        auto* read = p;
        p += extra;
        // Expand backwards into the remaining reserved bytes. Once the gap
        // reaches zero, the untouched prefix is already at the correct offset.
        while (extra) {
            if (read == begin) throw Invalid("incorrect-json-size");
            const auto c = static_cast<unsigned char>(*--read);
            const size_t more = c < 32 ? 5 : (c == '"' || c == '\\');
            if (extra < more) throw Invalid("incorrect-json-size");
            extra -= more;
            auto* dest = read + extra;
            if (c < 32) EscapeControl(dest, c);
            else {
                if (more) *dest++ = '\\';
                *dest = static_cast<char>(c);
            }
        }
    }
public:
    void String(std::wstring_view value) {
        if (value.size() > INT_MAX) throw Invalid("text-too-large");
        *this += '"';
        for (size_t i = 0; i < value.size();) {
            if (value.size() - i >= 8 && value[i] >= 32 && value[i] < 128) {
                // Signed negative words saturate to zero. Positive values above
                // ASCII pack to a byte with its sign bit set. Both stop the run.
                const auto* src = reinterpret_cast<const __m128i*>(value.data() + i);
                const auto a = _mm_loadu_si128(src);
                const bool pair = value.size() - i >= 16;
                const auto bytes = _mm_packus_epi16(a, pair ? _mm_loadu_si128(src + 1) : a);
                const auto quotes = _mm_or_si128(_mm_cmpeq_epi8(bytes, _mm_set1_epi8('"')),
                    _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\\')));
                const int mask = _mm_movemask_epi8(_mm_or_si128(quotes, _mm_cmplt_epi8(bytes, _mm_set1_epi8(32))));
                const size_t n = pair ? 16 : 8;
                Require(n);
                if (pair) _mm_storeu_si128(reinterpret_cast<__m128i*>(p), bytes);
                else _mm_storel_epi64(reinterpret_cast<__m128i*>(p), bytes);
                if (!mask) { i += n; p += n; continue; }
                unsigned long first;
                _BitScanForward(&first, mask);
                i += first;
                p += first;
            }
            const wchar_t c = value[i];
            if (c >= 128) {
                UnicodeTail(std::wstring_view(value).substr(i));
                break;
            }
            if (c < 32) {
                Require(6);
                EscapeControl(p, c);
                p += 6;
            } else {
                if (c == '\\' || c == '"') {
                    do {
                        Require(2);
                        *p++ = '\\';
                        *p++ = static_cast<char>(value[i++]);
                    } while (i < value.size() && (value[i] == '\\' || value[i] == '"'));
                    continue;
                }
                *this += static_cast<char>(c);
            }
            ++i;
        }
        *this += '"';
    }
    char* Finish() { *this += '\n'; return p; }
};
void AppendString(Writer& out, std::wstring_view value) { out.String(value); }
template<class Output>
void Append(Output& out, const Json& j, unsigned depth) {
    if (depth > contract::OutputDepth) throw Invalid("json-too-deep");
    switch (j.type) {
    case Json::Type::Null: out += "null"; break;
    case Json::Type::Boolean: out += j.boolean ? "true" : "false"; break;
    case Json::Type::Number: out += j.text; break;
    case Json::Type::String: AppendString(out, j.text); break;
    case Json::Type::Array:
        out += '[';
        for (size_t i = 0; i < j.array.size(); ++i) {
            if (i) out += ',';
            Append(out, j.array[i], depth + 1);
        }
        out += ']';
        break;
    case Json::Type::Object:
        out += '{';
        bool first = true;
        for (const auto& kv : j.object) {
            if (!first) out += ',';
            first = false;
            AppendString(out, kv.first);
            out += ':';
            Append(out, kv.second, depth + 1);
        }
        out += '}';
        break;
    }
}
// Match the normal object's sorted keys, string escaping and depth limits.
// Size and output make the same walk over the immutable fields.
template<class Output>
void Append(Output& out, JsonFields fields, unsigned depth) {
    if (depth > contract::OutputDepth) throw Invalid("json-too-deep");
    out += '{';
    const JsonField* previous = nullptr;
    for (size_t i = 0; i < fields.count; ++i) {
        const auto& field = fields.data[i];
        if (!field.present) continue;
        if (previous) {
            if (previous->name >= field.name) throw Invalid("unordered-json-fields");
            out += ',';
        }
        previous = &field;
        AppendString(out, field.name);
        out += ':';
        if (depth == contract::OutputDepth) throw Invalid("json-too-deep");
        if (const auto text = std::get_if<std::wstring_view>(&field.value)) AppendString(out, *text);
        else if (const auto item = std::get_if<JsonField::Value>(&field.value)) Append(out, item->get(), depth + 1);
        else if (const auto list = std::get_if<JsonField::Strings>(&field.value)) {
            if (depth + 1 >= contract::OutputDepth && !list->get().empty()) throw Invalid("json-too-deep");
            out += '[';
            for (size_t k = 0; k < list->get().size(); ++k) {
                if (k) out += ',';
                AppendString(out, list->get()[k]);
            }
            out += ']';
        } else Append(out, std::get<JsonFields>(field.value), depth + 1);
    }
    out += '}';
}
}
Json ParseJson(std::string_view bytes, size_t maximum) {
    if (bytes.empty() || bytes.size() > maximum) throw Invalid("invalid-json-size");
    if (bytes.size() > INT_MAX) throw Invalid("text-too-large");
    return Reader(bytes).Read();
}
Json ParseSelectedJson(std::string_view bytes, size_t maximum,
                       std::initializer_list<std::wstring_view> fields, size_t maxValues) {
    if (bytes.empty() || bytes.size() > maximum) throw Invalid("invalid-json-size");
    if (bytes.size() > INT_MAX) throw Invalid("text-too-large");
    return Reader(bytes).Read<true>(fields, maxValues);
}
bool SameJson(const Json& a, const Json& b) { return Equal(a, b, 0); }
template<class Value>
static size_t EncodedSize(const Value& value) {
    ByteCount count;
    Append(count, value, 0);
    count += '\n';
    return count.size;
}
size_t JsonSize(const Json& value) { return EncodedSize(value); }
template<class Value>
static size_t WriteTo(const Value& value, char* data, size_t size) {
    Writer writer(data, size);
    try { Append(writer, value, 0); return writer.Finish() - data; }
    catch (const TooSmall&) { return 0; }
}
std::string WriteJson(const Json& value) { return WriteBoundedJson(value, INT_MAX, "text-too-large"); }
template<class Value>
static std::string EncodeBounded(const Value& value, size_t maximum, const char* tooLarge) {
    const auto size = EncodedSize(value);
    if (size > maximum || size > INT_MAX) throw Invalid(tooLarge);
    std::string bytes(size, '\0');
    if (WriteTo(value, bytes.data(), size) != size) throw Invalid("incorrect-json-size");
    return bytes;
}
std::string WriteBoundedJson(const Json& value, size_t maximum, const char* tooLarge) {
    return EncodeBounded(value, maximum, tooLarge);
}
std::string WriteBoundedObject(JsonFields fields, size_t maximum, const char* tooLarge) {
    return EncodeBounded(fields, maximum, tooLarge);
}
JsonBuffer WriteJsonBuffer(const Json& value, size_t maximum, size_t hint) {
    // Try the already counted list budget up to 1 MiB. Discard a short buffer
    // before measuring the exact size. Never return a partial response.
    if (hint && hint <= maximum && hint <= 1024 * 1024) {
        std::unique_ptr<uint8_t[]> bytes(new uint8_t[hint]);
        const auto used = WriteTo(value, reinterpret_cast<char*>(bytes.get()), hint);
        if (used) return {std::move(bytes), used};
    }
    const auto size = JsonSize(value);
    if (size > maximum || size > INT_MAX) return {};
    std::unique_ptr<uint8_t[]> bytes(new uint8_t[size]);
    if (WriteTo(value, reinterpret_cast<char*>(bytes.get()), size) != size) throw Invalid("incorrect-json-size");
    return {std::move(bytes), size};
}
}
