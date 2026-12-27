// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionRunner.h"
#include "LaunchFallback.h"
#include "NoticeReport.h"
namespace chain {
void NotifyLaunch(const RunOptions& options, notice::Stage stage, DWORD code, const Json* report=nullptr, DWORD resultError=0) noexcept;
struct Invocation {
    enum class Mode { Normal, Check, Info, Chain } mode = Mode::Normal;
    PCWSTR forwarded = nullptr;
    std::wstring cloudProxy;
    launch::Fallback fallback = launch::DefaultFallback;
    RunOptions options;
    automation::ResultFile output;
    DWORD writeError = ERROR_SUCCESS;
    int Parse(PCWSTR raw) noexcept;
    int Info() noexcept;
    // Zero without a report means the client started but dispatch threw.
    int Finish(DWORD nativeError, Json* chainReport=nullptr) noexcept;
};
}
