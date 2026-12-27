// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "SetupCore.h"
#include "AutomationJson.h"

namespace setup::ui {
struct ProgramIconSource { std::wstring target; LinkIcon shortcut; bool builtin = false; };
enum class ProgramDrive { Local, Missing, Unverified };
ProgramDrive ClassifyProgramDrive(const std::wstring& path);
// One PNG per resource or extension. Rows refer to the result by index.
// Deduct both PNG text and row references from the caller's byte budget.
automation::Json ProgramIcons(automation::Json& rows, const std::vector<ProgramIconSource>& sources,
    size_t& remainingBytes, const std::wstring& isolatedRoot);
}
