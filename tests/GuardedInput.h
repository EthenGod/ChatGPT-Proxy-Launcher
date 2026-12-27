// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string_view>

// Use one writable page between two inaccessible pages. Copy the exact
// bytes, without a terminator, against either boundary of the writable page.
class GuardedInput {
    char* pages;
    size_t page;
public:
    GuardedInput() {
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        page = system.dwPageSize;
        pages = static_cast<char*>(VirtualAlloc(nullptr, 3 * page, MEM_RESERVE, PAGE_NOACCESS));
        if (!pages) throw std::bad_alloc();
        if (!VirtualAlloc(pages + page, page, MEM_COMMIT, PAGE_READWRITE)) {
            VirtualFree(pages, 0, MEM_RELEASE);
            throw std::bad_alloc();
        }
    }
    ~GuardedInput() { VirtualFree(pages, 0, MEM_RELEASE); }
    GuardedInput(const GuardedInput&) = delete;
    GuardedInput& operator=(const GuardedInput&) = delete;

    std::string_view Place(std::string_view input, bool atEnd) {
        if (input.size() > page) throw std::length_error("input exceeds test page");
        char* start = pages + page + (atEnd ? page - input.size() : 0);
        if (!input.empty()) std::memcpy(start, input.data(), input.size());
        return {start, input.size()};
    }
};
