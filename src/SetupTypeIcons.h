// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "StartupApps.h"
#include <array>
#include <iterator>
#include <mutex>
#include <string_view>

namespace setup::ui {
// Only generic SHGFI_USEFILEATTRIBUTES images. Never store an application
// path, a custom resource, handles, or the result of a trust check.
class TypeIconCache {
    struct Slot {
        std::wstring png;
        ULONGLONG loaded = 0;
        int pixels = 0;
    };
    std::array<Slot, std::size(companions::Formats)> slots{};
    std::mutex mutex;
public:
    static constexpr ULONGLONG LifetimeMs = 30000;
    static constexpr size_t MaxChars = 4096;

    template<class Load>
    std::wstring Get(std::wstring_view extension, int pixels, ULONGLONG now, Load load) {
        size_t i = 0;
        while (i < slots.size() && extension != companions::Formats[i].ext) ++i;
        if (i == slots.size()) return load();
        {
            std::lock_guard lock(mutex);
            const auto& slot = slots[i];
            if (!slot.png.empty() && pixels == slot.pixels && now >= slot.loaded && now - slot.loaded < LifetimeMs)
                return slot.png;
        }
        // Shell and COM calls may reenter or block. Never run them under the lock.
        auto png = load();
        if (!png.empty() && png.size() <= MaxChars) {
            std::lock_guard lock(mutex);
            auto& slot = slots[i];
            if (now >= slot.loaded) {
                slot.png = png;
                slot.pixels = pixels;
                slot.loaded = now;
            }
        }
        return png;
    }
};
}
