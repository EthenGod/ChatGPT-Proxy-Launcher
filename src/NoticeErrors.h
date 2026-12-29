// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "NoticeReport.h"
#include <windows.h>
#include <optional>

namespace notice {
// Stage is part of the identity: 1168 while finding a package and 1168
// while opening an execution alias require different corrective actions.
struct StageRule { Stage stage; DWORD code; const char* topic; };
inline constexpr StageRule StageErrors[]={
    {Stage::Find,ERROR_NOT_FOUND,"find"},
    {Stage::Find,APPMODEL_ERROR_NO_PACKAGE,"find"},
    {Stage::Find,ERROR_FILE_NOT_FOUND,"find"},
    {Stage::Find,ERROR_PATH_NOT_FOUND,"find"},
    {Stage::Find,ERROR_ACCESS_DENIED,"denied"},
    {Stage::Find,ERROR_NOT_ENOUGH_MEMORY,"memory"},
    {Stage::Find,0,"find"},
    {Stage::Start,ERROR_ACCESS_DENIED,"denied"},
    {Stage::Start,ERROR_NOT_ENOUGH_MEMORY,"memory"},
    {Stage::Start,ERROR_FILENAME_EXCED_RANGE,"args"},
    {Stage::Start,ERROR_NOT_FOUND,"alias"},
    {Stage::Start,ERROR_FILE_NOT_FOUND,"launch"},
    {Stage::Start,ERROR_PATH_NOT_FOUND,"launch"},
    {Stage::Start,ERROR_BAD_EXE_FORMAT,"launch"},
    {Stage::Start,ERROR_SHARING_VIOLATION,"launch"},
    {Stage::Start,0,"launch"},
    {Stage::Activation,ERROR_ALREADY_EXISTS,"existing"},
    {Stage::Activation,ERROR_INVALID_DATA,"unknown"},
    {Stage::Activation,ERROR_PROCESS_ABORTED,"unknown"},
    {Stage::Activation,0,"unknown"},
    {Stage::Chain,ERROR_BUSY,"busy"},
    {Stage::Chain,ERROR_GEN_FAILURE,"chainfailed"},
    {Stage::Chain,0,"chainfailed"},
    {Stage::Result,ERROR_DISK_FULL,"space"},
    {Stage::Result,ERROR_HANDLE_DISK_FULL,"space"},
    {Stage::Result,ERROR_ACCESS_DENIED,"output"},
    {Stage::Result,ERROR_NOT_ENOUGH_MEMORY,"output"},
    {Stage::Result,0,"output"},
    {Stage::Options,ERROR_INVALID_PARAMETER,"options"},
    {Stage::Options,0,"options"}
};
enum class Origin { Status, Runner, Legacy, Manifest, Input, Reply };
struct ItemRule {
    Origin origin;
    std::wstring_view code;
    const char* topic;
    const char* meaning=nullptr;
};
inline constexpr ItemRule ItemErrors[]={
    {Origin::Status,L"skipped-dependency","dependency"},
    {Origin::Status,L"skipped-budget","budget"},
    {Origin::Runner,L"ready-timeout","timeout"},
    {Origin::Runner,L"runtime-missing","runtime"},
    {Origin::Runner,L"dependency-unavailable","dependency"},
    {Origin::Runner,L"budget-exhausted","budget"},
    {Origin::Runner,L"exited-before-ready","exit"},
    {Origin::Runner,L"exited-after-ready","unstable"},
    {Origin::Runner,L"task-left-children","children"},
    {Origin::Runner,L"create-process-5","forbidden"},
    {Origin::Runner,L"create-process-2","missing"},
    {Origin::Runner,L"create-process-3","missing"},
    {Origin::Runner,L"create-process-267","directory"},
    {Origin::Runner,L"create-process-N","process"},
    {Origin::Runner,L"exit-code-N","exitcode"},
    {Origin::Runner,L"process-query-failed","tracking","notice.detail.processqueryfailed"},
    {Origin::Runner,L"exit-query-failed","tracking","notice.detail.exitqueryfailed"},
    {Origin::Runner,L"wait-failed","tracking","notice.detail.waitfailed"},
    {Origin::Runner,L"tracking-unknown","tracking"},
    {Origin::Runner,L"tracking-unavailable","job"},
    {Origin::Runner,L"reply-watch-unavailable","watch","notice.detail.replywatchunavailable"},
    {Origin::Runner,L"reply-watch-failed","watch","notice.detail.replywatchfailed"},
    {Origin::Runner,L"temporary-path-unavailable","watch","notice.detail.temporarypathunavailable"},
    {Origin::Runner,L"context-too-large","context"},
    {Origin::Runner,L"command-too-long","arguments","notice.detail.commandtoolong"},
    {Origin::Runner,L"random-unavailable","prepare","notice.detail.randomunavailable"},
    {Origin::Runner,L"launch-error","prepare"},
    {Origin::Runner,L"chain-lock-failed","lock"},
    {Origin::Runner,L"chain-requires-standard-user","standarduser"},
    {Origin::Runner,L"launcher-path-unavailable","launcherpath"},
    {Origin::Runner,L"chain-read-failed","chainfailed"},
    {Origin::Runner,L"invalid-policy","policy"},
    {Origin::Runner,L"invalid-graph","graph"},
    {Origin::Runner,L"registry-read-failed","registry"},
    {Origin::Legacy,L"legacy-entry-conflict","duplicate"},
    {Origin::Legacy,L"start-failed","process"},
    {Origin::Legacy,L"shortcut-invalid","shortcut"},
    {Origin::Legacy,L"legacy-read-failed","folder"},
    {Origin::Legacy,L"invalid-startup-directory","folder"},
    {Origin::Manifest,L"entry-missing","missing"},
    {Origin::Manifest,L"working-directory-missing","directory"},
    {Origin::Manifest,L"read-failed","registry","notice.detail.readfailed"},
    {Origin::Manifest,L"manifest-drive-unavailable","registry","notice.detail.manifestdriveunavailable"},
    {Origin::Manifest,L"entry-limit","limit"},
    {Origin::Manifest,L"invalid-registration-file","registry","notice.detail.invalidregistrationfile"},
    {Origin::Manifest,L"foreign-registration","registry","notice.detail.foreignregistration"},
    {Origin::Manifest,L"manifest-id-changed","registry","notice.detail.manifestidchanged"},
    {Origin::Manifest,L"invalid-relative-path","path","notice.detail.invalidrelativepath"},
    {Origin::Manifest,L"path-escapes-package","path","notice.detail.pathescapespackage"},
    {Origin::Manifest,L"empty-directory","directory"},
    {Origin::Manifest,L"unknown-runtime","mismatch","notice.detail.unknownruntime"},
    {Origin::Manifest,L"unexpected-host-path","mismatch","notice.detail.unexpectedhostpath"},
    {Origin::Manifest,L"runtime-file-mismatch","mismatch","notice.detail.runtimefilemismatch"},
    {Origin::Manifest,L"unsupported-capability","capability","notice.detail.unsupportedcapability"},
    {Origin::Manifest,L"missing-ready-capability","capability","notice.detail.missingreadycapability"},
    {Origin::Manifest,L"unsupported-schema-version","capability","notice.detail.unsupportedschemaversion"},
    {Origin::Manifest,L"unsafe-retry","retry"},
    {Origin::Manifest,L"invalid-arguments","arguments"},
    {Origin::Manifest,L"invalid-version","manifest","notice.detail.invalidversion"},
    {Origin::Manifest,L"version-overflow","manifest","notice.detail.versionoverflow"},
    {Origin::Manifest,L"config-must-be-object","manifest","notice.detail.configmustbeobject"},
    {Origin::Manifest,L"invalid-id","manifest","notice.detail.invalidid"},
    {Origin::Manifest,L"empty-name","manifest","notice.detail.emptyname"},
    {Origin::Manifest,L"invalid-capabilities","manifest","notice.detail.invalidcapabilities"},
    {Origin::Manifest,L"duplicate-capability","manifest","notice.detail.duplicatecapability"},
    {Origin::Manifest,L"invalid-window-mode","manifest","notice.detail.invalidwindowmode"},
    {Origin::Manifest,L"invalid-dependencies","manifest","notice.detail.invaliddependencies"},
    {Origin::Manifest,L"invalid-dependency-id","manifest","notice.detail.invaliddependencyid"},
    {Origin::Manifest,L"invalid-readiness","manifest","notice.detail.invalidreadiness"},
    {Origin::Manifest,L"invalid-exit-codes","manifest","notice.detail.invalidexitcodes"},
    {Origin::Manifest,L"duplicate-exit-code","manifest","notice.detail.duplicateexitcode"},
    {Origin::Input,L"redirected-path","path","notice.detail.redirectedpath"},
    {Origin::Input,L"invalid-local-path","path","notice.detail.invalidlocalpath"},
    {Origin::Input,L"invalid-path-component","path","notice.detail.invalidpathcomponent"},
    {Origin::Input,L"not-plain-file","path","notice.detail.notplainfile"},
    {Origin::Input,L"file-too-large","json","notice.detail.filetoolarge"},
    {Origin::Input,L"duplicate-key","json","notice.detail.duplicatekey"},
    {Origin::Input,L"missing-field","json","notice.detail.missingfield"},
    {Origin::Input,L"unknown-field","json","notice.detail.unknownfield"},
    {Origin::Input,L"expected-boolean","json","notice.detail.expectedboolean"},
    {Origin::Input,L"expected-integer","json","notice.detail.expectedinteger"},
    {Origin::Input,L"expected-object","json","notice.detail.expectedobject"},
    {Origin::Input,L"integer-out-of-range","json","notice.detail.integeroutofrange"},
    {Origin::Input,L"incomplete-json","json","notice.detail.incompletejson"},
    {Origin::Input,L"invalid-json","json","notice.detail.invalidjson"},
    {Origin::Input,L"invalid-json-escape","json","notice.detail.invalidjsonescape"},
    {Origin::Input,L"invalid-json-separator","json","notice.detail.invalidjsonseparator"},
    {Origin::Input,L"invalid-json-size","json","notice.detail.invalidjsonsize"},
    {Origin::Input,L"invalid-json-string","json","notice.detail.invalidjsonstring"},
    {Origin::Input,L"invalid-number","json","notice.detail.invalidnumber"},
    {Origin::Input,L"invalid-string","json","notice.detail.invalidstring"},
    {Origin::Input,L"invalid-surrogate","json","notice.detail.invalidsurrogate"},
    {Origin::Input,L"invalid-utf8","encoding"},
    {Origin::Input,L"invalid-unicode","json","notice.detail.invalidunicode"},
    {Origin::Input,L"invalid-unicode-escape","json","notice.detail.invalidunicodeescape"},
    {Origin::Input,L"json-too-deep","json","notice.detail.jsontoodeep"},
    {Origin::Input,L"json-trailing-data","json","notice.detail.jsontrailingdata"},
    {Origin::Input,L"nul-string","json","notice.detail.nulstring"},
    {Origin::Input,L"text-too-large","json","notice.detail.texttoolarge"},
    {Origin::Reply,L"permission-denied","forbidden"},
    {Origin::Reply,L"invalid-config","manifest"},
    // Prefer specific failures, including a failed exit-code query or a running child.
    {Origin::Status,L"tracking-unknown","tracking"},
    {Origin::Status,L"timeout-running","timeout"},
    {Origin::Reply,L"*","config"}
};
inline std::optional<uint32_t> NumericSuffix(std::wstring_view value,std::wstring_view prefix) noexcept {
    if (value.substr(0,prefix.size())!=prefix) return {};
    value.remove_prefix(prefix.size());
    uint32_t number=0;
    if (!UnsignedField(value,number)) return {};
    return number;
}
inline constexpr ItemRule RegistryFailure{Origin::Manifest,L"*","registry"};
inline const ItemRule& MatchFailure(FailureView f) noexcept {
    for (const auto& rule : ItemErrors) {
        if (rule.origin==Origin::Status) {
            if (f.status==rule.code) return rule;
        } else if (rule.code.back()==L'N') {
            if (NumericSuffix(f.code,rule.code.substr(0,rule.code.size()-1))) return rule;
        } else if (f.code==rule.code) return rule;
    }
    return f.name==L"registry" ? RegistryFailure : ItemErrors[std::size(ItemErrors)-1];
}
inline const ItemRule& MatchFailure(const Failure& f) noexcept { return MatchFailure(f.Fields()); }
inline const char* Problem(const Failure& failure) noexcept {
    return MatchFailure(failure).topic;
}
inline const char* Problem(const Report& report) noexcept {
    for (const auto& rule : StageErrors)
        if (rule.stage==report.stage && (!rule.code || rule.code==report.error)) return rule.topic;
    return "launch";
}
} // namespace notice
