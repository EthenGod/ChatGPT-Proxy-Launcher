// SPDX-License-Identifier: GPL-3.0-only
// Run the real XAML tree in a hidden island. No launch, user log or clipboard.
#include "../src/NoticeWindow.cpp"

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
