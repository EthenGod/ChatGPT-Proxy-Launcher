// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include "MemoryFault.h"
#include "../src/AutomationJson.h"

namespace json_benchmark {
using namespace automation;

template<class F>
void Run(const char* label, size_t iterations, F operation) {
    using Clock = std::chrono::steady_clock;
    const size_t expected = operation();
    std::array<double, 31> samples{};
    size_t calls = 0, bytes = 0;
    for (auto& sample : samples) {
        const auto start = Clock::now();
        size_t check = 0;
        {
            memory_fault::Scope count;
            for (size_t i = 0; i < iterations; ++i) check += operation();
            calls = memory_fault::calls;
            bytes = memory_fault::bytes;
        }
        sample = std::chrono::duration<double, std::micro>(Clock::now() - start).count() / iterations;
        if (check != iterations * expected || !expected) throw Invalid("benchmark-output");
    }
    std::sort(samples.begin(), samples.end());
    std::printf("JSON %s median=%.3f us p95=%.3f us allocations=%zu requested=%zu B result=%zu\n",
        label, samples[15], samples[29], calls / iterations, bytes / iterations, expected);
}

// Same row fields and size budget as the native list, without shell icons or disk I/O.
inline int Measure() {
    auto response = Json::Object();
    auto& rows = response[L"entries"] = Json::Array();
    response[L"incomplete"] = Json(false);
    for (unsigned i = 0; i < 192; ++i) {
        auto row = Json::Object();
        const auto id = std::to_wstring(1000 + i);
        row[L"id"] = Json(L"ordinary-" + id);
        row[L"name"] = Json(L"工具 " + id + L".cmd");
        row[L"path"] = Json(L"C:\\Sample\\Applications\\StartupApps\\" + id + L".cmd");
        row[L"status"] = Json(L"ordinary");
        row[L"arguments"] = Json(L"");
        row[L"revision"] = Json(L"file:" + std::wstring(64, L'a'));
        rows.array.push_back(std::move(row));
    }
    auto registration = ParseJson(R"({"program":"fixture","enabled":true,"overrides":{"config":{}}})");
    registration[L"overrides"][L"config"][L"data"] = Json(std::wstring(24 * 1024, L'x'));
    const auto document = WriteJson(registration);
    const auto other = ParseJson(document);
    const auto list = WriteJson(response);
    // Report the first series before long-string fixtures change the heap.
    // Keep the steady-state series separate and use the same document.
    const auto parseList = [&] { return ParseJson(list).At(L"entries").array.size(); };
    Run("parse-192-early", 10, parseList);
    for (unsigned i = 0; i < 512; ++i)
        if (parseList() != 192) throw Invalid("benchmark-output");
    Run("parse-192", 10, parseList);
    std::wstring escapes, mixed;
    for (int i = 0; i < 2048; ++i) {
        escapes += L"\n中\\文\t😀\"";
        mixed += L"中📡文";
    }
    const Json dense(std::move(escapes)), unicode(std::move(mixed));
    const auto wire = WriteJson(dense);
    // Sparse escape with a long plain tail, and entirely escaped ASCII.
    const Json prefix(L"\\" + std::wstring(24 * 1024, L'x'));
    const Json slashes(std::wstring(16 * 1024, L'\\'));
    const auto prefixWire = WriteJson(prefix), slashWire = WriteJson(slashes);
    Run("parse-early-escape", 30, [&] { return ParseJson(prefixWire).text.size(); });
    Run("parse-slashes", 15, [&] { return ParseJson(slashWire).text.size(); });
    Run("write-slashes", 15, [&] { return WriteJson(slashes).size(); });
    const auto configDense = R"({"overrides":{"config":{"name":"我的扩展","data":)" + wire + "}}}";
    const auto configMixed = R"({"overrides":{"config":{"data":)" + WriteJson(unicode) + "}}}";
    auto paths = Json::Array();
    for (int i = 0; i < 192; ++i)
        paths.array.emplace_back(L"C:\\Sample\\工具箱\\脚本目录\\应用包\\依赖文件\\启动 " + std::to_wstring(i) + L".cmd");
    const auto pathList = WriteJson(paths);
    Run("parse-config-dense", 15, [&] { return ParseJson(configDense).At(L"overrides").At(L"config").At(L"data").text.size(); });
    Run("parse-config-mixed", 30, [&] { return ParseJson(configMixed).At(L"overrides").At(L"config").At(L"data").text.size(); });
    Run("parse-paths", 25, [&] { return ParseJson(pathList).array.size(); });
    Run("parse-dense", 15, [&] { return ParseJson(wire).text.size(); });
    Run("write-dense", 20, [&] { return WriteJson(dense).size(); });
    Run("write-mixed", 50, [&] { return WriteJson(unicode).size(); });
    std::string malformed = "[";
    for (size_t i = 0; i < 32766; ++i) malformed += "0,";
    malformed += "0]\xff";
    Run("reject-tail-64KiB", 1, [&] {
        try { ParseJson(malformed); }
        catch (const Invalid& error) { return std::string_view(error.what()) == "invalid-utf8"; }
        return false;
    });
    Run("parse-24KiB", 100, [&] { return ParseJson(document).At(L"overrides").At(L"config").At(L"data").text.size(); });
    Run("bound-24KiB", 100, [&] { return WriteBoundedJson(registration, contract::JsonBytes, "limit").size(); });
    Run("compare-24KiB", 500, [&] { return SameJson(registration, other); });
    Run("write-24KiB", 500, [&] { return WriteJson(registration).size(); });
    Run("write-192", 50, [&] { return WriteJson(response).size(); });
    Run("prepare-192", 50, [&] {
        size_t budget = 64;
        for (const auto& row : rows.array) budget += JsonSize(row) + 1;
        auto result = WriteJsonBuffer(response, 1024 * 1024, budget);
        return result.bytes ? budget + result.size : size_t{};
    });
    return 0;
}
}
