// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "NoticeErrors.h"
#include "Localization.h"

namespace notice {
struct Row {
    std::wstring name;
    // These three views refer exclusively to immutable, process-lifetime catalogs.
    std::wstring_view problem, cause, fix;
    std::wstring code, meaning, attempts, elapsed;
    void AppendMeaning(std::wstring& out,std::wstring_view pattern) const {
        if (meaning.empty()) return;
        constexpr std::wstring_view token=L"{meaning}";
        const auto pos=pattern.find(token);
        if (pos==pattern.npos) { out+=pattern; return; }
        out.append(pattern.substr(0,pos)).append(meaning).append(pattern.substr(pos+token.size()));
    }
    std::wstring CodeLabel() const { return std::wstring(l10n::Text("notice.code")) + L" "; }
    std::wstring CodeMeaning() const {
        std::wstring text;
        text.reserve(meaning.size()+2);
        AppendMeaning(text,l10n::Text("notice.code.meaning"));
        return text;
    }
    std::wstring CodeLine() const { return CodeLabel() + code + CodeMeaning(); }
};
struct View {
    std::wstring title, more;
    std::vector<Row> rows;
    uint32_t resultError=0;
    // Only catalog identifiers and integers survive for the public preview.
    struct Detail {
        const ItemRule* rule=nullptr;
        unsigned attempts=0, elapsed=0;
        std::optional<uint32_t> win32, exit;
    };
    Stage stage{};
    uint32_t error=0, total=0;
    Detail details[3]{};
    std::wstring CopyText() const {
        const std::wstring_view label=l10n::Text("notice.code"), pattern=l10n::Text("notice.code.meaning");
        size_t capacity=title.size()+more.size()+2;
        for (const auto& row : rows)
            capacity+=row.name.size()+row.problem.size()+row.cause.size()+row.fix.size()+row.code.size()+
                row.meaning.size()+row.attempts.size()+row.elapsed.size()+label.size()+pattern.size()+20;
        std::wstring text;
        text.reserve(capacity);
        text+=title;
        for (const auto& row : rows) {
            if (!row.name.empty()) text.append(L"\r\n\r\n").append(row.name).append(L"  ").append(row.problem);
            text.append(L"\r\n").append(row.cause).append(L"\r\n").append(row.fix);
            if (!row.code.empty()) {
                text.append(L"\r\n").append(label).append(L" ").append(row.code);
                row.AppendMeaning(text,pattern);
            }
            if (!row.attempts.empty()) text.append(L"\r\n").append(row.attempts);
            if (!row.elapsed.empty()) text.append(L"  ").append(row.elapsed);
        }
        if (!more.empty()) text.append(L"\r\n").append(more);
        return text;
    }
};
inline std::wstring Title(const Report& report) {
    if (report.total) return l10n::Format("notice.chain", {{"count",std::to_wstring(report.total)}});
    return l10n::Text(std::string("notice.") + Problem(report));
}
inline Row Describe(const char* problem) {
    std::string key;
    key.reserve(32);
    key.append("notice.").append(problem);
    const size_t prefix=key.size();
    auto lookup=[&](std::string_view suffix) {
        key.resize(prefix);
        return l10n::Text(key.append(suffix));
    };
    return {{},lookup(""),lookup(".cause"),lookup(".fix"),{},lookup(".meaning"),{},{}};
}
inline std::wstring SystemMeaning(DWORD code) {
    wchar_t buffer[512]{};
    auto count = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
        code,l10n::SystemLanguage(),buffer,_countof(buffer),nullptr);
    while (count && iswspace(buffer[count-1])) --count;
    return std::wstring(buffer,count);
}
inline View Primary(Report& report) {
    View view;
    view.title = Title(report);
    view.stage=report.stage;
    view.error=report.error;
    view.total=report.total;
    view.rows.reserve(std::max<size_t>(1,report.items.size())+(report.resultError!=0));
    if (report.items.empty()) {
        auto row = Describe(Problem(report));
        if (report.error) {
            row.code = std::to_wstring(report.error);
            if (report.error != ERROR_NOT_FOUND &&
                !(report.stage == Stage::Activation && report.error == ERROR_ALREADY_EXISTS)) {
                auto system=SystemMeaning(report.error);
                if (!system.empty()) row.meaning=std::move(system);
            }
        }
        view.rows.push_back(std::move(row));
        return view;
    }
    std::string_view previous;
    DWORD lastSystem=0;
    const Failure* last=nullptr;
    Row description;
    for (auto& item : report.items) {
        const auto& match=MatchFailure(item);
        if (view.rows.size()<std::size(view.details)) {
            view.details[view.rows.size()]={&match,item.attempts,item.elapsed,
                NumericSuffix(item.code,L"create-process-"),NumericSuffix(item.code,L"exit-code-")};
        }
        const auto topic=match.topic;
        if (previous!=topic) {
            description=Describe(topic);
            previous=topic;
        }
        auto row=description;
        if (match.meaning) row.meaning=l10n::Text(match.meaning);
        // Reuse only successful system lookups in this one localized view.
        const auto value=NumericSuffix(item.code,L"create-process-").value_or(0);
        if (value && value==lastSystem) row.meaning=view.rows.back().meaning;
        else {
            auto system=value ? SystemMeaning(value) : std::wstring{};
            lastSystem=system.empty() ? 0 : value;
            if (lastSystem) row.meaning=std::move(system);
        }
        row.name = item.name == L"-" ? l10n::Text("notice.config") : std::move(item.name);
        row.code = std::move(item.code == L"-" ? item.status : item.code);
        if (item.attempts) row.attempts = last && item.attempts==last->attempts ? view.rows.back().attempts
            : l10n::Format("notice.tries",{{"n",std::to_wstring(item.attempts)}});
        if (item.elapsed) row.elapsed = last && item.elapsed==last->elapsed ? view.rows.back().elapsed
            : l10n::Format("notice.elapsed",{{"n",std::to_wstring(item.elapsed)}});
        last=&item;
        view.rows.push_back(std::move(row));
    }
    if (report.total > view.rows.size())
        view.more = l10n::Format("notice.more", {{"count",std::to_wstring(report.total-view.rows.size())}});
    return view;
}
// Take ownership once reporting is complete. Release the parsed records before
// the details window is shown, keeping only the display fields in the view.
inline View Present(Report report) {
    auto view=Primary(report);
    if (report.resultError) {
        view.resultError=report.resultError;
        // Output failure is independent of whether ChatGPT or companions started.
        const Report output{Stage::Result,report.resultError,0,{}};
        auto row=Describe(Problem(output));
        row.name=l10n::Text("common.launcher");
        row.code=std::to_wstring(report.resultError);
        auto meaning=SystemMeaning(report.resultError);
        if (!meaning.empty()) row.meaning=std::move(meaning);
        view.rows.push_back(std::move(row));
    }
    return view;
}
int ShowDetails(const View& view, bool sample, bool light);
int ShowExamples(const std::vector<View>& views);
} // namespace notice
