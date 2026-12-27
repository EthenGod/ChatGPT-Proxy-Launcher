// SPDX-License-Identifier: GPL-3.0-only
#include "../src/SetupCore.h"
#include <shlobj.h>
#include <stdio.h>
#include <type_traits>
#include "MemoryFault.h"
#include "GuardedInput.h"
#include "json-benchmark.h"
#include "../src/SetupTypeIcons.h"
#include <atomic>
#include <thread>

static int taskAllocations = 0, localAllocations = 0;
static HRESULT WINAPI TestKnownFolder(REFKNOWNFOLDERID, DWORD, HANDLE, PWSTR* path) {
    constexpr wchar_t fake[] = L"C:\\Synthetic long folder for allocation failure tests";
    *path = static_cast<PWSTR>(CoTaskMemAlloc(sizeof(fake)));
    if (!*path) return E_OUTOFMEMORY;
    CopyMemory(*path, fake, sizeof(fake)); ++taskAllocations;
    return S_OK;
}
static void WINAPI TestTaskFree(void* value) {
    if (value) --taskAllocations;
    CoTaskMemFree(value);
}
static HLOCAL WINAPI TestLocalFree(HLOCAL value) {
    if (value) --localAllocations;
    return LocalFree(value);
}
static DWORD WINAPI TestFormat(DWORD, LPCVOID, DWORD, DWORD, LPWSTR output, DWORD, va_list*) {
    constexpr wchar_t text[] = L"Synthetic Windows error message for allocation testing\r\n";
    auto value = static_cast<PWSTR>(LocalAlloc(LMEM_FIXED, sizeof(text)));
    if (!value) return 0;
    CopyMemory(value, text, sizeof(text));
    *reinterpret_cast<PWSTR*>(output) = value; ++localAllocations;
    return _countof(text) - 1;
}
#define SHGetKnownFolderPath TestKnownFolder
#define CoTaskMemFree TestTaskFree
#define LocalFree TestLocalFree
#define FormatMessageW TestFormat
// Keep instrumented deleters distinct from production inline definitions in linked objects.
#define native memory_test_native
#include "../src/SetupCore.cpp"
#undef native
#undef SHGetKnownFolderPath
#undef CoTaskMemFree
#undef LocalFree
#undef FormatMessageW

#define REQUIRE(x) do { if (!(x)) { printf("FAIL memory line %d: %s\n", __LINE__, #x); return 20; } } while (0)
static_assert(!std::is_copy_constructible_v<memory_test_native::TaskPtr<wchar_t>>);
static_assert(!std::is_copy_constructible_v<memory_test_native::LocalPtr<wchar_t>>);

static int JsonStorage() {
    using automation::Json;
    using automation::ParseJson;
    using automation::WriteJson;
    static_assert(std::is_nothrow_move_constructible_v<Json> && std::is_nothrow_move_assignable_v<Json>);
    {
        memory_fault::Scope fault(0);
        auto empty = Json::Object();
        empty.object.erase(L"absent");
        REQUIRE(empty.object.empty() && empty.object.begin() == empty.object.end() && !empty.Has(L"absent"));
        REQUIRE(Json(true).Bool() && Json(L"short").String() == L"short" && Json::Array().array.empty());
        REQUIRE(memory_fault::calls == 0);
    }
    auto source = ParseJson(R"({"nested":{"field":true},"array":[1,2]})");
    auto copy = source;
    copy[L"nested"][L"field"] = Json(false);
    copy[L"array"].array.clear();
    REQUIRE(source.At(L"nested").At(L"field").Bool() && source.At(L"array").array.size() == 2);
    auto target = std::move(copy);
    copy[L"reused"] = Json(true);
    const auto previous = WriteJson(target);
    bool failed = false;
    try { memory_fault::Scope fault(0); target = source; }
    catch (const std::bad_alloc&) { failed = true; }
    REQUIRE(failed && WriteJson(target) == previous && !target.Has(L"reused"));
    REQUIRE(WriteJson(source) == "{\"array\":[1,2],\"nested\":{\"field\":true}}\n");
    const auto invalid = [](const std::string& s) {
        try { ParseJson(s); } catch (const automation::Invalid&) { return true; }
        return false;
    };
    REQUIRE(invalid(R"({"x":true,"\u0078":false})"));
    for (size_t length = 0; length <= 33; ++length) {
        const std::wstring pad(length, L'a');
        const auto value = pad + L"\"\\\n中😀" + pad + L"\t" + std::wstring(64, L'字');
        REQUIRE(ParseJson(WriteJson(Json(value))).String() == value);
        const auto prefix = "\"" + std::string(length, 'x');
        REQUIRE(invalid(prefix) && invalid(prefix + "\\") && invalid(prefix + "\\u0000\""));
        REQUIRE(invalid(prefix + "\\ud800\"") && invalid(prefix + "\\udc00\""));
        for (int c = 0; c < 32; ++c)
            REQUIRE(invalid(prefix + static_cast<char>(c) + "more than a block\""));
    }
    auto numbers = Json::Array();
    for (int i = 0; i < 128; ++i) numbers.array.push_back(Json::Number(i));
    const auto wire = WriteJson(numbers);
    {
        memory_fault::Scope count;
        const auto decoded = ParseJson(wire);
        const auto duplicate = decoded;
        REQUIRE(WriteJson(duplicate) == wire);
        REQUIRE(memory_fault::calls < 80 && memory_fault::bytes < 80000);
        printf("PASS JSON storage, failure recovery and string boundaries: 128 numbers, %zu allocations, %zu requested bytes\n",
            memory_fault::calls, memory_fault::bytes);
    }
    return 0;
}

static int TextAllocations() {
    setup::Options options;
    options.extra = L"\"\" \"中文 参数\"";
    for (int i = 0; i < 96; ++i) options.extra += L" --synthetic-option=" + std::to_wstring(i);
    std::wstring command;
    size_t previewCalls = 0;
    {
        memory_fault::Scope count;
        REQUIRE(setup::BuildArguments(options, command) && command == options.extra);
        previewCalls = memory_fault::calls;
    }
    REQUIRE(previewCalls < 64); // Plain tokens borrow their text. Only quoted tokens need decoding.

    const std::string document = "{\"note\":\"" + std::string(24000, 'x') + "\",\"other\":[\"路径\",\"tail\\\\\",\"\\\"\",\"😀\"]}\n";
    size_t jsonBytes = 0;
    {
        memory_fault::Scope count;
        REQUIRE(automation::WriteJson(automation::ParseJson(document)) == document);
        jsonBytes = memory_fault::bytes;
    }
    REQUIRE(jsonBytes < document.size() * 13); // Includes both encodings and the parsed tree.
    std::string escaped = "\"", canonical = "\"";
    for (int i = 0; i < 300; ++i) {
        escaped += R"(\t\\\"😀\u4e2d)";
        canonical += R"(\u0009\\\"😀中)";
    }
    escaped += '"';
    canonical += "\"\n";
    size_t escapeCalls = 0;
    {
        memory_fault::Scope count;
        REQUIRE(automation::WriteJson(automation::ParseJson(escaped)) == canonical);
        escapeCalls = memory_fault::calls;
    }
    REQUIRE(escapeCalls < 16);
    printf("PASS text allocations: %zu allocations for argument preview, %zu requested bytes for 24 KB JSON, %zu allocations for dense escapes\n",
        previewCalls, jsonBytes, escapeCalls);
    return 0;
}

static int TypeIcons() {
    using Cache = setup::ui::TypeIconCache;
    Cache cache;
    size_t calls = 0;
    auto load = [&] { return std::to_wstring(++calls); };
    REQUIRE(cache.Get(L".cmd", 32, 100, load) == L"1");
    REQUIRE(cache.Get(L".cmd", 32, 99 + Cache::LifetimeMs, load) == L"1");
    REQUIRE(cache.Get(L".cmd", 32, 100 + Cache::LifetimeMs, load) == L"2");
    REQUIRE(cache.Get(L".cmd", 48, 101 + Cache::LifetimeMs, load) == L"3");
    REQUIRE(cache.Get(L".unknown", 32, 100, load) == L"4");
    REQUIRE(cache.Get(L".unknown", 32, 100, load) == L"5");
    REQUIRE(cache.Get(L".ps1", 32, 100, [] { return std::wstring{}; }).empty());
    REQUIRE(cache.Get(L".ps1", 32, 101, [] { return std::wstring(Cache::MaxChars + 1, L'a'); }).size() == Cache::MaxChars + 1);
    REQUIRE(cache.Get(L".ps1", 32, 102, load) == L"6");
    // A late producer must not overwrite a newer completion. The loader runs outside the lock.
    const auto delayed = cache.Get(L".bat", 32, 10, [&] {
        const auto newer = cache.Get(L".bat", 32, 20, load);
        return newer + L"-old";
    });
    REQUIRE(delayed == L"7-old" && cache.Get(L".bat", 32, 21, load) == L"7" && calls == 7);

    std::atomic<bool> valid{true};
    const auto worker = [&](int pixels) {
        const auto expected = std::to_wstring(pixels);
        for (unsigned i = 0; i < 1000; ++i)
            if (cache.Get(L".py", pixels, 1000 + i, [&] { return expected; }) != expected) valid = false;
    };
    std::thread other(worker, 32);
    worker(48);
    other.join();
    REQUIRE(valid);
    puts("PASS type icon cache size, lifetime, rejection, late writes and concurrent refreshes");
    return 0;
}

// Independent byte reference: let Windows encode the text, then quote
// literal ASCII bytes. No production sizing, block scan or writer is used.
static std::string ReferenceString(const std::wstring& text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string bytes = "\"";
    for (const unsigned char c : automation::Utf8(text)) {
        if (c < 32) {
            bytes += "\\u00";
            bytes += hex[c >> 4];
            bytes += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') bytes += '\\';
            bytes += static_cast<char>(c);
        }
    }
    bytes += "\"\n";
    return bytes;
}

static int StringBoundaries(GuardedInput& pages, const std::wstring& text) {
    using namespace automation;
    const auto wire = ReferenceString(text);
    REQUIRE(WriteJson(Json(text)) == wire && ParseJson(wire).text == text);
    for (const bool atEnd : {false, true}) {
        for (size_t n = 0; n <= wire.size(); ++n) {
            const auto input = pages.Place(std::string_view(wire).substr(0, n), atEnd);
            if (n + 1 >= wire.size()) REQUIRE(ParseJson(input).text == text);
            else try { ParseJson(input); REQUIRE(false); } catch (const Invalid&) {}
        }
    }
    return 0;
}

static int JsonBoundaries() {
    using namespace automation;
    GuardedInput pages;
    for (size_t start = 0; start < 32; ++start) {
        // Every UTF-16 code unit as data, with all surrogate halves in valid
        // pairs. Vary alignment at the 8- and 16-unit block boundaries.
        std::wstring raw(start, L'a');
        for (size_t c = start; c <= 0xffff; c += 32) {
            if (c >= 0xd800 && c <= 0xdbff) {
                raw += static_cast<wchar_t>(c);
                raw += static_cast<wchar_t>(c + 0x400);
            } else if (c < 0xdc00 || c > 0xdfff) raw += static_cast<wchar_t>(c);
        }
        raw += L"末尾😀\n\"\\\\\t";
        const auto expected = ReferenceString(raw);
        const Json value(raw);
        REQUIRE(JsonSize(value) == expected.size() && WriteJson(value) == expected);
        for (size_t hint : {size_t{1}, expected.size() / 2, expected.size() - 1, expected.size(), expected.size() + 9, SIZE_MAX}) {
            auto output = WriteJsonBuffer(value, expected.size() + 9, hint);
            REQUIRE(output.bytes && output.size == expected.size());
            REQUIRE(!std::memcmp(output.bytes.get(), expected.data(), output.size));
        }
        if (raw.find(L'\0') == raw.npos) REQUIRE(ParseJson(expected).text == raw);
        else try { ParseJson(expected); REQUIRE(false); }
        catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "nul-string"); }

        for (const wchar_t bad : {wchar_t(0xd800), wchar_t(0xdc00)}) {
            const Json invalid(std::wstring(start, L'x') + bad + L"中\"\\\nabcdefgh");
            try { JsonSize(invalid); REQUIRE(false); } catch (const Invalid&) {}
            try { WriteJsonBuffer(invalid, 256, 256); REQUIRE(false); } catch (const Invalid&) {}
            try { WriteJsonBuffer(invalid, 4, 4); REQUIRE(false); } catch (const Invalid&) {}
        }
        const std::wstring prefix(start, L'x');
        for (const auto& suffix : {L"中😀", L"é\"\\\\\n", L"😀\t🌐", L"\\\"\\\\\\\"😀", L"\"\r"}) {
            const auto text = prefix + suffix + prefix;
            REQUIRE(StringBoundaries(pages, text) == 0);
        }
    }
    // Runs at the end of a string are even on the wire. The extra escape
    // before a literal quote makes them odd, including across 16-byte blocks.
    for (const int count : {7, 8, 9, 15, 16, 17, 31, 32, 33}) {
        const std::wstring run(count, L'\\');
        REQUIRE(StringBoundaries(pages, run) == 0);
        REQUIRE(StringBoundaries(pages, run + L"\"tail") == 0);
    }
    // Long non-ASCII strings count UTF-16 units before asking Windows to
    // decode. Include every SIMD alignment and split the last code point.
    for (size_t pad = 240; pad <= 271; ++pad) {
        const auto text = std::wstring(pad, L'z') + L"é中文😀";
        const auto wire = ReferenceString(text);
        for (const bool atEnd : {false, true}) {
            REQUIRE(ParseJson(pages.Place(wire, atEnd)).text == text);
            for (size_t missing = 1; missing <= 3; ++missing) {
                const auto bad = wire.substr(0, wire.size() - 2 - missing) + "\"";
                try { ParseJson(pages.Place(bad, atEnd)); REQUIRE(false); }
                catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "invalid-utf8"); }
            }
        }
    }
    // Commas inside a string can trigger the early encoding check. Both
    // paths must return identical values and retain UTF-8 error priority.
    for (size_t commas = 255; commas <= 257; ++commas) {
        const auto text = std::wstring(commas, L',') + L"😀中";
        const auto token = ReferenceString(text);
        const auto wire = std::string(4096 - token.size(), ' ') + token;
        for (const bool atEnd : {false, true}) {
            REQUIRE(ParseJson(pages.Place(wire, atEnd)).text == text);
            auto bad = wire;
            bad.front() = '!';
            bad.back() = '\x80';
            try { ParseJson(pages.Place(bad, atEnd)); REQUIRE(false); }
            catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "invalid-utf8"); }
        }
    }
    // The reader only borrows the input for the duration of the call.
    for (const bool atEnd : {false, true}) {
        Json saved;
        {
            GuardedInput temporary;
            const std::string encoded = R"({"transient-username":"中文\\ab\t😀","time":12345678901234567890})";
            const auto input = temporary.Place(encoded, atEnd);
            saved = ParseJson(input);
            REQUIRE(input == encoded);
            temporary.Place(std::string(encoded.size(), '!'), atEnd);
        }
        REQUIRE(saved.At(L"transient-username").text == L"中文\\ab\t😀");
        REQUIRE(saved.At(L"time").text == L"12345678901234567890");
        REQUIRE(SameJson(ParseJson(WriteJson(saved)), saved));
    }
    // A bad final byte must be rejected before an array of small values
    // can expand to a multi-megabyte tree.
    std::string values = "[";
    for (size_t i = 0; i < 32766; ++i) values += "0,";
    values += "0]\xff";
    size_t requested = 0;
    {
        memory_fault::Scope count;
        try { ParseJson(values); REQUIRE(false); }
        catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "invalid-utf8"); }
        requested = memory_fault::bytes;
    }
    REQUIRE(requested < 128 * 1024);
    values.pop_back();
    REQUIRE(ParseJson(values).array.size() == 32767);
    for (size_t bytes = 4092; bytes <= 4100; ++bytes) {
        const std::string prefix(bytes - 2, ' ');
        REQUIRE(ParseJson(prefix + "\"\\t中文\\\\尾部😀\"").text == L"\t中文\\尾部😀");
        try { ParseJson(prefix + "!\xff"); REQUIRE(false); }
        catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "invalid-utf8"); }
        try { ParseJson(prefix + "!]"); REQUIRE(false); }
        catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "invalid-number"); }
    }
    for (const auto ch : {'\\', '"', '\r', '\n', '\t'}) {
        for (size_t prefix = 0; prefix <= 24; ++prefix) {
            const auto text = std::wstring(prefix, L'x') + static_cast<wchar_t>(ch) +
                std::wstring(257, L'y') + std::wstring(1024, ch) + L"末";
            const auto wire = ReferenceString(text);
            REQUIRE(WriteJson(Json(text)) == wire && ParseJson(wire).text == text);
            auto malformed = wire;
            malformed[97] = '\x1f';
            try { ParseJson(malformed); REQUIRE(false); }
            catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "invalid-json-string"); }
        }
    }
    for (const auto bytes : {"\xc0\xaf", "\xff", "\xed\xa0\x80", "\xf0\x90\x80", "\xf4\x90\x80\x80"}) {
        for (const auto& prefix : {"", "\"", "\"escaped\\n", "{\"x\":123}"}) {
            try { ParseJson(std::string(prefix) + bytes + '"'); REQUIRE(false); }
            catch (const Invalid& error) { REQUIRE(std::string_view(error.what()) == "invalid-utf8"); }
        }
    }
    REQUIRE(ParseJson("\xef\xbb\xbf\"\\ud83d\\ude00\"").text == L"😀");
    puts("PASS UTF-8 bytes, all UTF-16 code units, truncated inputs, escaping and size hint recovery");
    return 0;
}

static int JsonOutput() {
    using namespace automation;
    // Parsed equivalence is exact, including numeric spelling, types and array order.
    const char* samples[] = {
        "null", "true", "false", "0", "-0", "1", "1.0", "1e0", "1E+0", "\"1\"", "\"\"",
        "{}", "[]", "[1,2]", "[2,1]", "[1]", R"({"a":1})", R"({"b":1})",
        R"({"a":1,"b":[null,false,{}]})", R"({"b":[null, false, {}],"\u0061":1})",
        R"({"b":[null, true, {}],"a":1})", R"({"中":"😀"})", R"({"\u4e2d":"\ud83d\ude00"})"
    };
    for (const auto left : samples) {
        const auto a = ParseJson(left);
        const auto wire = WriteJson(a);
        REQUIRE(JsonSize(a) == wire.size());
        for (const auto right : samples) {
            const auto b = ParseJson(right);
            const bool match = wire == WriteJson(b);
            memory_fault::Scope fail(0);
            REQUIRE(SameJson(a, b) == match);
        }
    }
    for (size_t length = 0; length < 32; ++length) {
        std::wstring text(length, L'a');
        text += L"\"\\\u007f\u0080\u07ff\u0800中😀\U0010ffff";
        for (wchar_t c = 0; c < 32; ++c) text += c;
        text.append(length, L'z');
        auto row = Json::Object();
        REQUIRE(row.Insert(std::wstring(text), Json(text)));
        const auto wire = WriteJson(row);
        {
            memory_fault::Scope fail(0);
            REQUIRE(JsonSize(row) == wire.size());
        }
        REQUIRE(WriteBoundedJson(row, wire.size(), "limit") == wire);
        try { WriteBoundedJson(row, wire.size() - 1, "limit"); REQUIRE(false); }
        catch (const Invalid& ex) { REQUIRE(std::string_view(ex.what()) == "limit"); }
        auto limited = WriteJsonBuffer(row, wire.size() - 1, SIZE_MAX);
        REQUIRE(!limited.bytes && !limited.size);
        for (const size_t hint : {size_t{}, wire.size()}) {
            auto buffer = WriteJsonBuffer(row, wire.size(), hint);
            REQUIRE(buffer.bytes && buffer.size == wire.size());
            REQUIRE(std::memcmp(buffer.bytes.get(), wire.data(), wire.size()) == 0);
        }
    }
    for (const auto c : {0xd800, 0xdc00}) {
        Json bad(std::wstring(16, static_cast<wchar_t>(c)));
        try { JsonSize(bad); REQUIRE(false); } catch (const Invalid&) {}
        try { WriteBoundedJson(bad, 1024, "limit"); REQUIRE(false); } catch (const Invalid&) {}
        try { WriteJsonBuffer(bad, 1024); REQUIRE(false); } catch (const Invalid&) {}
    }
    Json nested;
    for (unsigned i = 0; i <= contract::OutputDepth; ++i) {
        auto parent = Json::Array();
        parent.array.push_back(std::move(nested));
        nested = std::move(parent);
    }
    try { JsonSize(nested); REQUIRE(false); } catch (const Invalid&) {}
    try { SameJson(nested, nested); REQUIRE(false); } catch (const Invalid&) {}
    const Json payload(std::wstring(24000, L'a'));
    const auto size = JsonSize(payload);
    try {
        memory_fault::Scope fail(0);
        WriteBoundedJson(payload, size, "limit");
        REQUIRE(false);
    } catch (const std::bad_alloc&) {}
    try {
        memory_fault::Scope fail(0);
        WriteJsonBuffer(payload, size, size);
        REQUIRE(false);
    } catch (const std::bad_alloc&) {}
    try {
        memory_fault::Scope fail(1);
        WriteJsonBuffer(payload, size, size - 1); // First estimate fits in memory. Retry allocation fails.
        REQUIRE(false);
    } catch (const std::bad_alloc&) {}
    {
        memory_fault::Scope count;
        auto result = WriteJsonBuffer(payload, size, size);
        REQUIRE(result.bytes && result.size == size && memory_fault::calls == 1);
    }
    {
        memory_fault::Scope count;
        REQUIRE(WriteBoundedJson(payload, size, "limit").size() == size && memory_fault::calls == 1);
    }
    REQUIRE(WriteJsonBuffer(payload, size, 1).size == size);
    puts("PASS JSON exact comparison, allocation-free sizes, bounded buffers and failure recovery");
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "--benchmark-json")) return json_benchmark::Measure();
    if (argc != 1) return 2;
    REQUIRE(TypeIcons() == 0);
    REQUIRE(JsonBoundaries() == 0);
    REQUIRE(JsonOutput() == 0);
    REQUIRE(JsonStorage() == 0);
    REQUIRE(TextAllocations() == 0);
    unsigned failedPaths = 0, succeededPaths = 0, failedErrors = 0;
    for (int fail = 0; fail < 40; ++fail) {
        setup::Paths paths;
        try { memory_fault::Scope fault(fail); setup::GetPaths(paths); ++succeededPaths; }
        catch (const std::bad_alloc&) { ++failedPaths; }
        REQUIRE(taskAllocations == 0);
    }
    for (int fail = 0; fail < 16; ++fail) {
        try { memory_fault::Scope fault(fail); setup::ErrorText(ERROR_ACCESS_DENIED); }
        catch (const std::bad_alloc&) { ++failedErrors; }
        REQUIRE(localAllocations == 0);
    }
    REQUIRE(failedPaths && succeededPaths && failedErrors);
    printf("PASS system memory ownership: 56 allocation-failure positions, zero outstanding API buffers, no user paths accessed\n");
    // Reading existing fields must still work when no further heap allocation is possible.
    auto value = automation::Json::Object();
    constexpr wchar_t key[] = L"long-existing-json-field";
    value[key] = automation::Json(true);
    size_t lookupAllocations = 0;
    bool lookupCorrect = true;
    {
        memory_fault::Scope count;
        for (unsigned i = 0; i < 1000; ++i) {
            lookupCorrect = lookupCorrect && value.Has(key) && !value.Has(L"long-missing-json-field")
                && value.At(key).Bool() && value[key].Bool();
        }
        lookupAllocations = memory_fault::calls;
    }
    printf("JSON field lookup: %zu allocations in 1000 rounds\n", lookupAllocations);
    REQUIRE(lookupCorrect && lookupAllocations == 0 && value.object.size() == 1);
    {
        memory_fault::Scope fault(0);
        REQUIRE(value.Has(key) && !value.Has(L"missing-field") && value.At(key).Bool() && value[key].Bool());
    }
    bool missing = false;
    try { value.At(L"long-missing-json-field"); } catch (const automation::Invalid&) { missing = true; }
    REQUIRE(missing && value.object.size() == 1);
    value[L"new-field"] = automation::Json(false);
    REQUIRE(!value.At(L"new-field").Bool() && value.object.size() == 2);
    const auto roundTrip = automation::ParseJson(automation::WriteJson(value));
    REQUIRE(roundTrip.At(key).Bool() && !roundTrip.At(L"new-field").Bool());
    const std::wstring text(200, L'x');
    size_t literalAllocations = 0, stringAllocations = 0;
    {
        memory_fault::Scope count;
        const automation::Json literal(text.c_str());
        REQUIRE(literal.String() == text);
        literalAllocations = memory_fault::calls;
    }
    {
        memory_fault::Scope count;
        const automation::Json string(text);
        REQUIRE(string.String() == text);
        stringAllocations = memory_fault::calls;
    }
    REQUIRE(literalAllocations == stringAllocations);
    puts("PASS JSON lookup: no temporary allocations, missing fields unchanged and insertion/round trip preserved");
    const std::wstring input = L"C:\\Synthetic long folder\\configuration\\..\\中文 path\\discovery.json";
    const std::wstring expected = L"C:\\Synthetic long folder\\中文 path\\discovery.json";
    REQUIRE(automation::FullPath(input) == expected);
    size_t pathAllocations = 0, pathBytes = 0;
    bool pathsCorrect = true;
    constexpr unsigned rounds = 20000;
    LARGE_INTEGER frequency{}, start{}, finish{};
    QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&start);
    {
        memory_fault::Scope count;
        for (unsigned i = 0; i < rounds; ++i) pathsCorrect = pathsCorrect && automation::FullPath(input) == expected;
        pathAllocations = memory_fault::calls; pathBytes = memory_fault::bytes;
    }
    QueryPerformanceCounter(&finish);
    printf("Path normalization: %.2f allocations, %.0f requested bytes, %.3f us per call (%u synthetic rounds)\n",
        static_cast<double>(pathAllocations) / rounds, static_cast<double>(pathBytes) / rounds,
        static_cast<double>(finish.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart / rounds, rounds);
    REQUIRE(automation::FullPath(L"C:\\") == L"C:\\");
    REQUIRE(automation::FullPath(L"C:\\one\\..\\two\\.\\") == L"C:\\two");
    for (const size_t length : {size_t(259), size_t(260), size_t(261), size_t(4096), size_t(32766)}) {
        const std::wstring longPath = L"C:\\" + std::wstring(length - 3, L'x');
        REQUIRE(automation::FullPath(longPath) == longPath);
    }
    for (const auto& invalid : {L"relative\\file", L"C:file", L"C:\\con.txt", L"C:\\a\\Nul", L"C:\\Com1.log",
        L"C:\\lPt9", L"C:\\COM\u00b9.txt", L"C:\\LPT\u00b2", L"C:\\COM\u00b3", L"C:\\file:stream", L"C:\\a*", L"\\\\server\\share"}) {
        bool rejected = false;
        try { automation::FullPath(invalid); } catch (const automation::Invalid&) { rejected = true; }
        REQUIRE(rejected);
    }
    bool rejected = false;
    try { automation::FullPath(L"C:\\" + std::wstring(32764, L'x')); } catch (const automation::Invalid&) { rejected = true; }
    REQUIRE(rejected);
    REQUIRE(automation::FullPath(L"C:\\COM10.txt") == L"C:\\COM10.txt");
    REQUIRE(pathsCorrect && pathBytes / rounds < 4096);
    puts("PASS path normalization: short/long buffer boundaries, Unicode, parent segments and reserved/invalid names");
    return 0;
}
