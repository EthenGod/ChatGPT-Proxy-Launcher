// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AutomationJson.h"
#include <functional>
#include <variant>

namespace automation {
// A fixed set of ordered fields for immediate serialization. All inputs are
// borrowed until WriteBoundedObject returns. No field contains raw JSON.
struct JsonField;
struct JsonFields {
    const JsonField* data;
    size_t count;
    template<size_t N> JsonFields(const JsonField (&fields)[N]) : data(fields), count(N) {}
};
struct JsonField {
    using Value = std::reference_wrapper<const Json>;
    using Strings = std::reference_wrapper<const std::vector<std::wstring>>;
    std::wstring_view name;
    std::variant<std::wstring_view, Value, Strings, JsonFields> value;
    bool present = true;
};
std::string WriteBoundedObject(JsonFields fields, size_t maximum, const char* tooLarge);
}
