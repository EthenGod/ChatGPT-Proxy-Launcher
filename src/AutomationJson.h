// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationContract.h"
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <stdexcept>
#include <initializer_list>

// Small bounded JSON value layer for local automation contracts. No I/O or COM.
namespace automation {
struct Invalid : std::runtime_error { explicit Invalid(const char* message) : runtime_error(message) {} };
struct Json {
    enum class Type { Null, Boolean, Number, String, Array, Object } type = Type::Null;
    bool boolean = false;
    std::wstring text;
    std::vector<Json> array;
    // MSVC allocates a sentinel even for an empty map. Only objects with
    // members need the tree. Moving a JSON value never allocates.
    class Members {
        friend struct Json;
        using Map = std::map<std::wstring, Json, std::less<>>;
        std::unique_ptr<Map> entries;
        Map& Ensure();
        const Json* Find(const wchar_t* key) const;
    public:
        Members() = default;
        Members(const Members& other);
        Members(Members&&) noexcept = default;
        size_t size() const noexcept;
        bool empty() const noexcept { return size() == 0; }
        void clear() noexcept { entries.reset(); }
        void erase(const wchar_t* key);
        auto begin() const;
        auto end() const;
    } object;
    Json() = default;
    Json(const Json&) = default;
    Json(Json&&) noexcept = default;
    void Swap(Json& other) noexcept;
    Json& operator=(Json other) noexcept { Swap(other); return *this; }
    bool Insert(std::wstring&& key, Json&& value);
    explicit Json(bool value) : type(Type::Boolean), boolean(value) {}
    explicit Json(std::wstring value) : type(Type::String), text(std::move(value)) {}
    explicit Json(const wchar_t* value) : type(Type::String), text(value) {}
    static Json Number(long long value);
    static Json Object();
    static Json Array();
    bool Has(const wchar_t* key) const;
    const Json& At(const wchar_t* key) const;
    Json& operator[](const wchar_t* key);
    const std::wstring& String(size_t maximum = 32767) const;
    bool Bool() const;
    long long Integer(long long minimum, long long maximum) const;
    void Fields(std::initializer_list<const wchar_t*> allowed) const;
};
inline auto Json::Members::begin() const { return entries ? entries->cbegin() : Map::const_iterator{}; }
inline auto Json::Members::end() const { return entries ? entries->cend() : Map::const_iterator{}; }
inline size_t Json::Members::size() const noexcept { return entries ? entries->size() : 0; }
std::wstring FromUtf8(std::string_view text);
std::string Utf8(const std::wstring& text);
Json ParseJson(std::string_view bytes, size_t maximum = contract::JsonBytes);
// For large public API replies only. Apply the same field list to every
// object. Omitted values still undergo UTF-8, syntax, depth and duplicate
// checks. maxValues separately bounds retained nodes and live omitted keys.
// Never use with signed documents or a schema rejecting unknown keys.
Json ParseSelectedJson(std::string_view bytes, size_t maximum,
    std::initializer_list<std::wstring_view> fields, size_t maxValues);
// For validated JSON values only. Does not normalize numeric spellings.
bool SameJson(const Json& a, const Json& b);
// Encoded byte counts include the final newline, without a NUL terminator.
size_t JsonSize(const Json& value);
std::string WriteJson(const Json& value);
// Enforce the wire limit before allocating the UTF-8 output.
std::string WriteBoundedJson(const Json& value, size_t maximum, const char* tooLarge);
struct JsonBuffer {
    std::unique_ptr<uint8_t[]> bytes;
    size_t size = 0;
};
// The hint may size a first attempt. Excess output returns an empty buffer.
JsonBuffer WriteJsonBuffer(const Json& value, size_t maximum, size_t hint = 0);
}
