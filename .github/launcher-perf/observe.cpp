// SPDX-License-Identifier: GPL-3.0-only
#include "fixture.h"
#include <cwchar>
#include <vector>

namespace {
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};
struct JobAttribute {
    std::vector<BYTE> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = nullptr;
    HANDLE job = nullptr;

    bool Init(HANDLE value) {
        job = value;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) return false;
        storage.resize(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return false;
        attributes = list;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
            &job, sizeof(job), nullptr, nullptr) != FALSE;
    }
    ~JobAttribute() { if (attributes) DeleteProcThreadAttributeList(attributes); }
};
}

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR args, _In_ int) try {
    const auto trial = TrialDirectory();
    if (trial.empty() || *args != L'"') return 96;
    const wchar_t* end = wcschr(args + 1, L'"');
    if (!end || end[1] != L' ') return 96;
    const std::wstring launcher(args + 1, static_cast<size_t>(end - (args + 1)));
    if (launcher != EnvironmentValue(L"CGL_PERF_PROGRAM")) return 96;
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JobAttribute attribute;
    if (!job.value || !attribute.Init(job.value)) return 97;

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attribute.attributes;
    PROCESS_INFORMATION process{};
    const auto start = Ticks();
    if (!CreateProcessW(launcher.c_str(), args, nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT,
            nullptr, trial.c_str(), &startup.StartupInfo, &process)) return 98;
    Handle child{process.hProcess};
    CloseHandle(process.hThread);
    if (WaitForSingleObject(child.value, 15000) != WAIT_OBJECT_0) return 99;
    const auto launcherExit = Ticks();
    DWORD exitCode = 0;
    if (!GetExitCodeProcess(child.value, &exitCode)) return 100;

    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    const auto deadline = GetTickCount64() + 12000;
    for (;;) {
        if (!QueryInformationJobObject(job.value, JobObjectBasicAccountingInformation,
                &accounting, sizeof(accounting), nullptr)) return 101;
        if (accounting.ActiveProcesses == 0) break;
        if (GetTickCount64() >= deadline) return 102;
        Sleep(1);
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION memory{};
    if (!QueryInformationJobObject(job.value, JobObjectExtendedLimitInformation,
            &memory, sizeof(memory), nullptr)) return 103;
    const LONGLONG samples[]{start, launcherExit, Ticks(),
        accounting.TotalUserTime.QuadPart + accounting.TotalKernelTime.QuadPart,
        static_cast<LONGLONG>(memory.PeakJobMemoryUsed), accounting.TotalProcesses};
    return Publish(trial + L"\\tree.bin", samples, sizeof(samples)) ? static_cast<int>(exitCode) : 104;
} catch (...) {
    return 105;
}

