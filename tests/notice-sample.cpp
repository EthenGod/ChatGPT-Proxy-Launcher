// SPDX-License-Identifier: GPL-3.0-only
// No launcher, Windows notification registration or user settings in the simulator.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include "../src/NoticeView.h"

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    struct Apartment { ~Apartment(){ winrt::uninit_apartment(); } } apartment;
    l10n::Select(L"zh-CN");
    constexpr PCWSTR examples[] = {
        L"v1|3|0|3|Workspace Sync;timeout-running;ready-timeout;2;15000|Local Tools;failed;runtime-missing;1;18|Quick Notes;skipped-dependency;dependency-unavailable;0;0",
        L"v1|0|1168|0",
        L"v1|1|5|0",
        L"v1|2|183|0",
        L"v1|3|0|14|Workspace Sync;timeout-running;ready-timeout;2;15000|Local Tools;failed;runtime-missing;1;18|Quick Notes;skipped-dependency;dependency-unavailable;0;0|Projects;failed;exit-code-12;1;1100|Daily Report;skipped-budget;budget-exhausted;0;0|Documents;tracking-unknown;exit-query-failed;1;690|Browser Link;failed;legacy-entry-conflict;0;0|Toolbox;failed;create-process-5;1;4|Workspace Agent;failed;exited-before-ready;1;227",
        L"v2|112|3|0|2|Notes.lnk;failed;shortcut-invalid;0;0|Workspace Sync;failed;invalid-utf8;0;0"
    };
    std::vector<notice::View> views;
    views.reserve(_countof(examples));
    for (const auto payload : examples) {
        notice::Report report;
        if (!notice::Decode(payload, report)) return 20;
        views.push_back(notice::Present(report));
    }
    return notice::ShowExamples(views);
} catch (const winrt::hresult_error& e) { return e.code(); }
  catch (...) { return 70; }
