// SPDX-License-Identifier: GPL-3.0-only
// Run the real XAML tree in a hidden island. No launch, user log or clipboard.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
static LSTATUS settingStatus=ERROR_FILE_NOT_FOUND;
static unsigned clipboardCalls=0, opens=0, historyReads=0;
static LSTATUS WINAPI TestRead(HKEY,LPCWSTR,LPCWSTR name,DWORD,LPDWORD,PVOID data,LPDWORD size) {
    if (!name || wcscmp(name,L"NoticeFailureLog") || !size || *size!=sizeof(DWORD)) return ERROR_ACCESS_DENIED;
    if (settingStatus==ERROR_SUCCESS) *static_cast<DWORD*>(data)=0;
    return settingStatus;
}
static BOOL WINAPI TestClipboard(HWND) { ++clipboardCalls; return FALSE; }
static BOOL WINAPI TestShell(SHELLEXECUTEINFOW*) { ++opens; return FALSE; }
static HRESULT WINAPI TestFolder(REFKNOWNFOLDERID,DWORD,HANDLE,PWSTR*) { ++historyReads; return E_FAIL; }
#define RegGetValueW TestRead
#define OpenClipboard TestClipboard
#define ShellExecuteExW TestShell
#define SHGetKnownFolderPath TestFolder
#include "../src/NoticeWindow.cpp"
#undef SHGetKnownFolderPath
#undef ShellExecuteExW
#undef OpenClipboard
#undef RegGetValueW

namespace notice {
static bool CheckPreview(HWND window, Frame& frame, hosting::DesktopWindowXamlSource& host) {
    Report input;
    if (!Decode(L"v1|3|0|1|Sensitive Name;failed;runtime-missing;2;15",input)) return false;
    const auto view=Present(std::move(input));
    Display page(window,&view,1,frame,true);
    host.Content(page.root);
    if (!frame.target) frame.Attach(window,hosting::ElementCompositionPreview::GetElementVisual(page.root).Compositor());
    frame.Fit(window);
    page.ApplyTheme();
    page.Navigate(1,true);
    for (int i=0;i<3;++i) {
        page.ReportPage(true,true);
        const std::wstring text=page.previewText.Text().c_str();
        if (!page.reporting || page.send.IsEnabled() || page.open.IsEnabled() ||
            page.logs.Visibility()!=x::Visibility::Collapsed || page.back.Visibility()!=x::Visibility::Visible ||
            page.dock.Visibility()!=x::Visibility::Collapsed || text.find(L"Sensitive")!=text.npos ||
            text.find(L"runtime-missing")==text.npos) return false;
        MSG escape{};
        escape.message=WM_KEYDOWN; escape.wParam=VK_ESCAPE;
        if (!page.Handle(escape) || page.reporting || !page.previewText.Text().empty() ||
            page.body.Visibility()!=x::Visibility::Visible || page.back.Visibility()!=x::Visibility::Collapsed ||
            page.dock.Visibility()!=x::Visibility::Visible || page.report.Visibility()!=x::Visibility::Visible) return false;
    }
    settingStatus=ERROR_FILE_NOT_FOUND;
    page.ReportPage(true,false);
    if (!page.reporting || page.included || page.logs.Visibility()!=x::Visibility::Visible || historyReads) return false;
    // A second window turns logging off between rendering and copying.
    page.included=true;
    page.previewText.Text(L"fixture-history");
    settingStatus=ERROR_SUCCESS;
    page.OpenIssue(true,false);
    if (page.included || page.logs.Visibility()!=x::Visibility::Collapsed ||
        page.previewText.Text()==L"fixture-history" || page.statusText.Text()!=l10n::Text("feedback.changed") ||
        clipboardCalls || opens || historyReads) return false;
    settingStatus=ERROR_ACCESS_DENIED;
    page.Preview(true,false);
    if (page.logs.Visibility()!=x::Visibility::Collapsed || page.statusText.Text()!=l10n::Text("feedback.unknown") ||
        historyReads) return false;
    page.ReportPage(false);
    host.Content(nullptr);
    return true;
}
static bool Exercise() {
    auto manager=hosting::WindowsXamlManager::InitializeForCurrentThread();
    HWND window=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,580,480,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!window) return false;
    Frame frame{nullptr,false};
    hosting::DesktopWindowXamlSource host;
    auto interop=host.as<IDesktopWindowXamlSourceNative2>();
    winrt::check_hresult(interop->AttachToWindow(window));
    winrt::check_hresult(interop->get_WindowHandle(&frame.island));
    bool ok=true;
    for (auto tag : {L"zh-CN",L"en-US",L"ja-JP"}) {
        l10n::Select(tag);
        frame.light=!frame.light;
        if (!CheckPreview(window,frame,host)) { ok=false; break; }
    }
    if (frame.target) frame.target.Close();
    host.Close();
    DestroyWindow(window);
    manager.Close();
    return ok;
}
}
int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    const bool ok=notice::Exercise();
    winrt::uninit_apartment();
    return ok ? 0 : 1;
} catch (const winrt::hresult_error& e) { return e.code(); }
  catch (...) { return 70; }
