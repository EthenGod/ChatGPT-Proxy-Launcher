// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "AutomationJson.h"
#include <algorithm>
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
bool IsPlainStringChar(wchar_t c) noexcept { return c >= 32 && c != L'"' && c != L'\\'; }
// x64 includes SSE2. Stop at a quote, backslash or any unsigned code unit
// below U+0020. Never load a block past the input, even on truncated JSON.
int EscapeMask(__m128i block) noexcept {
    const auto control = _mm_cmpeq_epi16(_mm_subs_epu16(block, _mm_set1_epi16(31)), _mm_setzero_si128());
    const auto escape = _mm_or_si128(_mm_cmpeq_epi16(block, _mm_set1_epi16('"')),
        _mm_cmpeq_epi16(block, _mm_set1_epi16('\\')));
    return _mm_movemask_epi8(_mm_or_si128(control, escape));
}
size_t PlainEnd(std::wstring_view value, size_t i) noexcept {
    for (; value.size() - i >= 8; i += 8) {
        const auto block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(value.data() + i));
        if (EscapeMask(block)) break;
    }
    while (i < value.size() && IsPlainStringChar(value[i])) ++i;
    return i;
}
class Reader {
    std::wstring s;
    size_t p = 0;
    wchar_t Peek() const { return p < s.size() ? s[p] : 0; }
    wchar_t Take() { if (p == s.size()) throw Invalid("incomplete-json"); return s[p++]; }
    void Space() { while (Peek() && wcschr(L" \t\r\n", Peek())) ++p; }
    void Expect(wchar_t c) { if (Take() != c) throw Invalid("invalid-json"); }
    wchar_t Hex() {
        unsigned value = 0;
        for (int i = 0; i < 4; ++i) {
            const wchar_t c = Take();
            const unsigned digit = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : 16;
            if (digit == 16) throw Invalid("invalid-unicode-escape");
            value = value * 16 + digit;
        }
        return static_cast<wchar_t>(value);
    }
    std::wstring String() {
        Expect(L'"');
        const size_t start = p;
        p = PlainEnd(s, p);
        // Escapes only shorten text. Decode into the consumed part of our private UTF-16 buffer.
        size_t end = p;
        bool unicodeEscape = false;
        while (Peek() != L'"') {
            wchar_t c = Take();
            if (c < 32) throw Invalid("invalid-json-string");
            if (c == L'\\') {
                c = Take();
                switch (c) {
                case L'"': case L'\\': case L'/': break;
                case L'b': c = L'\b'; break; case L'f': c = L'\f'; break;
                case L'n': c = L'\n'; break; case L'r': c = L'\r'; break; case L't': c = L'\t'; break;
                case L'u': c = Hex(); unicodeEscape = true; break;
                default: throw Invalid("invalid-json-escape");
                }
                if (!c) throw Invalid("nul-string");
                s[end++] = c;
                continue;
            }
            s[end++] = c;
            if (s.size() - p >= 16 && IsPlainStringChar(s[p])) {
                const size_t stop = PlainEnd(s, p);
                std::char_traits<wchar_t>::move(s.data() + end, s.data() + p, stop - p);
                end += stop - p;
                p = stop;
            }
        }
        Expect(L'"');
        auto out = s.substr(start, end - start);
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
    bool Digit() const { return Peek() >= L'0' && Peek() <= L'9'; }
    Json Value(unsigned depth) {
        Space(); if (depth > contract::JsonDepth) throw Invalid("json-too-deep");
        const wchar_t c = Peek();
        if (c == L'"') return Json(String());
        if (c == L'{' || c == L'[') {
            ++p; Space(); const bool object = c == L'{'; const wchar_t end = object ? L'}' : L']';
            Json j = object ? Json::Object() : Json::Array();
            if (Peek() == end) { ++p; return j; }
            for (;;) {
                Space();
                if (object) {
                    auto key = String(); Space(); Expect(L':');
                    auto value = Value(depth + 1);
                    if (!j.Insert(std::move(key), std::move(value))) throw Invalid("duplicate-key");
                } else j.array.push_back(Value(depth + 1));
                Space(); const wchar_t sep = Take(); if (sep == end) break;
                if (sep != L',') throw Invalid("invalid-json-separator");
            }
            return j;
        }
        for (const auto literal : {L"null", L"true", L"false"}) {
            const size_t n = wcslen(literal);
            if (s.compare(p, n, literal) == 0) { p += n; return literal[0] == L'n' ? Json{} : Json(literal[0] == L't'); }
        }
        const size_t start = p;
        if (Peek() == L'-') ++p;
        if (Peek() == L'0') ++p;
        else { if (!Digit()) throw Invalid("invalid-number"); while (Digit()) ++p; }
        if (Peek() == L'.') { ++p; if (!Digit()) throw Invalid("invalid-number"); while (Digit()) ++p; }
        if (Peek() == L'e' || Peek() == L'E') {
            ++p; if (Peek() == L'+' || Peek() == L'-') ++p;
            if (!Digit()) throw Invalid("invalid-number"); while (Digit()) ++p;
        }
        Json j; j.type = Json::Type::Number; j.text = s.substr(start, p - start); return j;
    }
public:
    explicit Reader(std::wstring text) : s(std::move(text)) {}
    Json Read() { if (Peek() == 0xfeff) ++p; auto value = Value(0); Space(); if (p != s.size()) throw Invalid("json-trailing-data"); return value; }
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

void AppendString(std::wstring& out, const std::wstring& value) {
    constexpr wchar_t hex[] = L"0123456789abcdef";
    // Leave room for closing delimiters after a large leaf. A single trailing
    // brace should not force a second allocation of the whole document.
    if (out.capacity() - out.size() < value.size() + 2)
        out.reserve(out.size() + value.size() + 2 + (value.size() >= 256 ? contract::OutputDepth + 1 : 0));
    out += L'"';
    const size_t prefix = PlainEnd(value, 0);
    out.append(value, 0, prefix);
    for (size_t i = prefix; i < value.size(); ++i) {
        const auto c = value[i];
        if (c == L'"' || c == L'\\') { out += L'\\'; out += c; }
        else if (c < 32) { out += L"\\u00"; out += hex[(c >> 4) & 15]; out += hex[c & 15]; }
        else if (value.size() - i >= 16 && IsPlainStringChar(value[i+1])) {
            const auto end = PlainEnd(value, i);
            out.append(value, i, end-i);
            i = end-1;
        } else out += c;
    }
    out += L'"';
}
// Count only. Walk the same keys and delimiters as the writer, and use
// Windows for UTF-8 lengths when text is not purely ASCII.
struct ByteCount {
    size_t units = 0; // Serialized UTF-16 code units, including escapes.
    size_t extra = 0; // Additional bytes required when encoded as UTF-8.
    size_t bytes() const { return units + extra; }
    void operator+=(wchar_t) { ++units; }
    void operator+=(const wchar_t* s) { units += wcslen(s); }
    void operator+=(const std::wstring& number) { units += number.size(); }
};
void AppendString(ByteCount& out, const std::wstring& value) {
    size_t units = value.size() + 2;
    bool ascii = true;
    for (size_t i = 0; i < value.size();) {
        if (value.size() - i >= 8) {
            const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(value.data() + i));
            const auto high = _mm_and_si128(v, _mm_set1_epi16(-128));
            if (_mm_movemask_epi8(_mm_cmpeq_epi16(high, _mm_setzero_si128())) != 0xffff) ascii = false;
            const auto mask = EscapeMask(v);
            if (!mask) { i += 8; continue; }
            unsigned long first;
            _BitScanForward(&first, mask);
            i += first / 2;
        }
        const auto c = value[i++];
        if (c < 32) units += 5;
        else if (c == L'"' || c == L'\\') ++units;
        else if (c >= 128) ascii = false;
    }
    if (!ascii) out.extra += Utf8Size(value) - value.size();
    out.units += units;
}
template<class Output>
void Append(Output& out, const Json& j, unsigned depth) {
    if (depth > contract::OutputDepth) throw Invalid("json-too-deep");
    switch (j.type) {
    case Json::Type::Null: out += L"null"; break;
    case Json::Type::Boolean: out += j.boolean ? L"true" : L"false"; break;
    case Json::Type::Number: out += j.text; break;
    case Json::Type::String: AppendString(out, j.text); break;
    case Json::Type::Array:
        out += L'['; for (size_t i = 0; i < j.array.size(); ++i) { if (i) out += L','; Append(out, j.array[i], depth + 1); } out += L']'; break;
    case Json::Type::Object:
        out += L'{'; bool first = true;
        for (const auto& kv : j.object) { if (!first) out += L','; first = false; AppendString(out, kv.first); out += L':'; Append(out, kv.second, depth + 1); }
        out += L'}'; break;
    }
}
}
Json ParseJson(std::string_view bytes, size_t maximum) {
    if (bytes.empty() || bytes.size() > maximum) throw Invalid("invalid-json-size");
    return Reader(FromUtf8(bytes)).Read();
}
bool SameJson(const Json& a, const Json& b) { return Equal(a, b, 0); }
static ByteCount Measure(const Json& value) {
    ByteCount count;
    Append(count, value, 0);
    count += L'\n';
    return count;
}
size_t JsonSize(const Json& value) { return Measure(value).bytes(); }
static std::wstring Document(const Json& value, size_t reserve = 0) {
    std::wstring out;
    if (reserve) out.reserve(reserve);
    Append(out, value, 0);
    out += L'\n';
    return out;
}
std::string WriteJson(const Json& value) { return Utf8(Document(value)); }
std::string WriteBoundedJson(const Json& value, size_t maximum, const char* tooLarge) {
    const auto count = Measure(value);
    if (count.bytes() > maximum || count.bytes() > INT_MAX) throw Invalid(tooLarge);
    const auto text = Document(value, count.units);
    std::string bytes(count.bytes(), '\0');
    Encode(text, bytes.data(), static_cast<int>(bytes.size()));
    return bytes;
}
JsonBuffer WriteJsonBuffer(const Json& value, size_t maximum, size_t hint) {
    const auto text = Document(value, std::min(maximum, hint));
    const size_t size = Utf8Size(text);
    if (size > maximum) return {};
    std::unique_ptr<uint8_t[]> bytes(new uint8_t[size]);
    Encode(text, reinterpret_cast<char*>(bytes.get()), static_cast<int>(size));
    return {std::move(bytes), size};
}
}
