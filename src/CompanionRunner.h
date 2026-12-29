// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "CompanionManifest.h"

namespace chain {
std::wstring RootDirectory();
Json DeploymentInfo(const std::wstring& root);
struct RunOptions {
    std::wstring root, launcher;
    int feedback = -1; // Resolved once per run. -1 policy, 0 quiet, 1 notify.
    bool needResult = true; // Explicit runs need the full report. Ordinary starts only need failures.
};
// A successful ordinary launch returns an empty object. Building other reports
// can allocate. The launcher owns the final exception boundary.
Json Run(RunOptions& options, PCWSTR chat, companions::Start legacyStart);
}
