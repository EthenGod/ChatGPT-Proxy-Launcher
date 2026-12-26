// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionManifest.h"
#include <set>

// Only declared values enter the existing argv/context channels. No script or command template.
namespace chain::settings {
using automation::Invalid;
inline void Require(bool ok) { if (!ok) throw Invalid("invalid-companion-settings"); }
inline bool Key(const std::wstring& key) {
    if (key.empty() || key.size() > 48 || key.front() < L'a' || key.front() > L'z' ||
        key.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != key.npos) return false;
    for (auto name : {L"requestElevation",L"priority",L"entry",L"arguments",L"hostPath",L"workingDirectory",
        L"runtime",L"command",L"executable",L"dependsOn",L"constructor",L"prototype"})
        if (!_wcsicmp(name,key.c_str())) return false;
    return true;
}
inline const std::wstring& Text(const Json& j, size_t limit, bool empty = false) {
    const auto& value = j.String(limit);
    Require(empty || value.find_first_not_of(L" \u3000") != value.npos);
    for (auto c : value) Require(c >= 32 && !(c >= 127 && c <= 159) && !(c >= 0x2028 && c <= 0x202e) && !(c >= 0x2066 && c <= 0x2069));
    return value;
}
inline void Validate(const Json& field, const Json& value) {
    const auto& type = field.At(L"type").String();
    const bool choices = type == L"select" || type == L"multi";
    Require(choices == field.Has(L"choices") && (type == L"number") == field.Has(L"min") &&
        (type == L"number") == field.Has(L"max"));
    if (choices) {
        const auto& items = field.At(L"choices").array;
        Require(!items.empty() && items.size() <= 32);
        std::set<std::wstring_view> allowed;
        for (const auto& item : items) {
            item.Fields({L"value",L"label"});
            Text(item.At(L"label"),80);
            Require(allowed.insert(Text(item.At(L"value"),80)).second);
        }
        if (type == L"select") Require(allowed.count(value.String()) == 1);
        else {
            Require(value.type == Json::Type::Array && value.array.size() <= items.size());
            for (const auto& option : value.array) Require(allowed.erase(option.String()) == 1);
        }
    } else if (type == L"switch") value.Bool();
    else if (type == L"number") {
        const auto low = field.At(L"min").Integer(INT_MIN, INT_MAX);
        value.Integer(low, field.At(L"max").Integer(low, INT_MAX));
    } else if (type == L"text") Text(value,512,true);
    else if (type == L"file") {
        const auto& path = Text(value,1024,true);
        if (!path.empty()) Require(companions::LocalPath(path.c_str()) && path.find(L':',2) == path.npos);
    } else throw Invalid("invalid-setting-type");
}
inline std::wstring Argument(const Json& value) {
    if (value.type == Json::Type::Boolean) return value.Bool() ? L"true" : L"false";
    if (value.type == Json::Type::Number) return std::to_wstring(value.Integer(INT_MIN,INT_MAX));
    const auto& text = value.String();
    Require(text.empty() || (text.front() != L'-' && text.front() != L'/' && text.front() != L'@'));
    return text;
}
inline void Resolve(Entry& entry, const Json& manifest, const Json& overrides) {
    const bool changed = overrides.Has(L"settings");
    if (!manifest.Has(L"settings")) {
        if (changed) throw Invalid("undeclared-settings");
        return;
    }
    Require(entry.schema == automation::contract::PrioritySchema && !overrides.Has(L"config") && !overrides.Has(L"arguments"));
    const auto& fields = manifest.At(L"settings").array;
    Require(!fields.empty() && fields.size() <= 32);
    std::set<long long> slots;
    std::map<std::wstring, const Json*> earlier;
    std::set<std::wstring> hidden;
    const Json* supplied = changed ? &overrides.At(L"settings") : nullptr;
    size_t consumed = 0;
    for (const auto& f : fields) {
        f.Fields({L"key",L"type",L"label",L"group",L"help",L"default",L"apply",L"min",L"max",L"choices",L"when",L"argument"});
        const auto& key = f.At(L"key").String(48);
        Require(Key(key) && !earlier.count(key));
        Text(f.At(L"label"),80);
        if (f.Has(L"group")) Text(f.At(L"group"),80);
        if (f.Has(L"help")) Text(f.At(L"help"),256);
        const auto& mode = f.At(L"apply").String();
        Require(mode == L"next" || mode == L"restart" || mode == L"immediate");
        const auto& fallback = f.At(L"default");
        Validate(f,fallback);
        const bool provided = supplied && supplied->Has(key.c_str());
        const auto& value = provided ? supplied->At(key.c_str()) : fallback;
        if (provided) { Validate(f,value); ++consumed; }
        if (f.Has(L"when")) {
            const auto& when = f.At(L"when");
            when.Fields({L"key",L"equals"});
            const auto& parent = when.At(L"key").String();
            const auto prior = earlier.find(parent);
            Require(prior != earlier.end() && !prior->second->Has(L"argument"));
            const auto& type = prior->second->At(L"type").String();
            Require(type == L"switch" || type == L"select");
            Validate(*prior->second, when.At(L"equals"));
            if (hidden.count(parent) || automation::WriteJson(entry.config.At(parent.c_str())) != automation::WriteJson(when.At(L"equals")))
                hidden.insert(key);
        }
        earlier.emplace(key,&f);
        if (f.Has(L"argument")) {
            const auto slot = f.At(L"argument").Integer(0,automation::contract::Arguments - 1);
            Require(entry.kind == companions::Kind::Exe && slots.insert(slot).second &&
                static_cast<size_t>(slot) < entry.arguments.size() && Argument(fallback) == entry.arguments[slot]);
            const auto argument = Argument(value);
            if (!hidden.count(key)) entry.arguments[slot] = argument;
        } else {
            Require(!entry.config.Has(key.c_str()));
            entry.config[key.c_str()] = hidden.count(key) ? fallback : value;
        }
    }
    Require(!supplied || (supplied->type == Json::Type::Object && consumed == supplied->object.size()));
}
}
