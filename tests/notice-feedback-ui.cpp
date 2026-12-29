// SPDX-License-Identifier: GPL-3.0-only
// Run the real XAML tree in a hidden island. No launch, user log or clipboard.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
static LSTATUS settingStatus=ERROR_FILE_NOT_FOUND;
static unsigned clipboardCalls=0, opens=0, historyReads=0;
static bool controlDown=false;
static SHORT WINAPI TestKeyState(int key) { return key==VK_CONTROL && controlDown ? -32768 : 0; }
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
#define GetKeyState TestKeyState
#include "../src/NoticeWindow.cpp"
#undef GetKeyState
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#undef SHGetKnownFolderPath
#undef ShellExecuteExW
#undef OpenClipboard
#undef RegGetValueW

namespace notice {
template<class Ready> static bool PumpUntil(Ready ready) {
    const auto start=GetTickCount64();
    do {
        MSG event{};
        while (PeekMessageW(&event,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&event);
            DispatchMessageW(&event);
        }
        if (ready()) return true;
        MsgWaitForMultipleObjectsEx(0,nullptr,10,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    } while (GetTickCount64()-start<2000);
    return false;
}
template<class Operation> static bool Completed(const Operation& op) {
    using Status=winrt::Windows::Foundation::AsyncStatus;
    return PumpUntil([&]{ return op.Status()!=Status::Started; }) && op.Status()==Status::Completed;
}
// A correctly positioned Path can still be transparent. Read only the synthetic
// 18-DIP symbol, never the screen, report text or another window.
static bool Painted(const c::Grid& glyph) {
    x::Media::Imaging::RenderTargetBitmap image;
    const auto render=image.RenderAsync(glyph);
    if (!Completed(render)) return false;
    render.GetResults();
    const auto read=image.GetPixelsAsync();
    if (!Completed(read)) return false;
    const auto bytes=read.GetResults();
    const auto data=bytes.data();
    unsigned ink=0;
    for (unsigned i=3;i<bytes.Length();i+=4) ink+=data[i]>32;
    return ink>16;
}
static bool CheckTiming() {
    // Interrupt in both directions. Sample the same position and velocity at
    // the join, bound the braking distance, and finish exactly at the endpoint.
    for (bool forward : {false,true}) {
        for (int i=1;i<100;++i) {
            ReportTiming path;
            const double origin=forward ? 0.0 : 1.0, end=1-origin;
            const double ms=path.Begin(origin,forward,false);
            const double at=path.Sample(origin,end,i/100.0,ms), incoming=path.speed;
            const double duration=path.Begin(at,!forward,true);
            if (!(duration>0 && duration<=ReportTiming::EnterMs+25)) return false;
            double previous=at;
            for (int j=0;j<=100;++j) {
                const double p=path.Sample(at,origin,j/100.0,duration);
                if (!j && (p!=at || (path.bend>0 && std::abs(path.speed-incoming)>1e-9))) return false;
                if (!std::isfinite(p) || p<0 || p>1 || std::abs(p-previous)>duration/100/ReportTiming::LeaveMs+1e-9 ||
                    (forward ? p-at : at-p)>0.025) return false;
                previous=p;
            }
            if (previous!=origin) return false;
        }
    }
    return true;
}
static bool CheckInterrupts(Display& page) {
    if (!MotionEnabled()) return true;
    MSG escape{}; escape.message=WM_KEYDOWN; escape.wParam=VK_ESCAPE;
    // Cancel before the second frame. No abandoned overlay or blocked buttons.
    page.ReportPage(true,true);
    if (!page.Handle(escape) || page.motion.phase!=Phase::Idle || !page.stage.IsHitTestVisible()) return false;
    page.ReportPage(true,true);
    page.DrawReport(0.34);
    const auto left=page.surfaceOffset.X(), top=page.bugTransform.TranslateY();
    const auto text=page.previewText.Text();
    for (int n=0;n<12;++n) {
        if (!page.Handle(escape) || page.reporting || page.motion.duration>=ReportTiming::LeaveMs) return false;
        page.ReportPage(true,true);
        if (!page.motion.ReportTransition() || !page.reporting || page.reportShown ||
            page.surfaceOffset.X()!=left || page.bugTransform.TranslateY()!=top || page.previewText.Text()!=text) return false;
    }
    // Minimize freezes this frame. Simulate restore without showing the host.
    page.DrawWindow(1,false);
    page.Exit(true);
    if (!page.settleReportOnRestore || page.reportShown || page.surfaceOffset.X()!=left) return false;
    page.Open(true); page.Tick(true);
    if (page.settleReportOnRestore || !page.reportShown || page.previewText.Text()!=text) return false;
    // Reverse after the scroll viewer has already switched back to details.
    page.previewText.Text(std::wstring(80,L'\n'));
    page.root.UpdateLayout();
    page.scroll.ChangeView(nullptr,80.0,nullptr,true);
    if (!PumpUntil([&]{ page.root.UpdateLayout(); return page.scroll.VerticalOffset()>60; })) return false;
    const double y=page.scroll.VerticalOffset();
    page.ReportPage(false);
    page.DrawReport(0.29);
    if (page.reportShown || page.previewText.Text().empty()) return false;
    page.ReportPage(true,true);
    page.Tick(true);
    if (!PumpUntil([&]{ page.root.UpdateLayout(); return std::abs(page.scroll.VerticalOffset()-y)<1; })) return false;
    page.ReportPage(false);
    MSG tab{}; tab.message=WM_KEYDOWN; tab.wParam=VK_TAB;
    page.Handle(tab);
    return !page.reporting && !page.reportShown && !page.rail->suspended &&
        page.motion.phase==Phase::Idle && page.stage.IsHitTestVisible() && page.previewText.Text().empty();
}
static bool CheckFlight(Display& page) {
    if (page.flight.Visibility()!=x::Visibility::Visible || page.report.Opacity()!=0) return false;
    page.DrawReport(0);
    const auto origin=page.report.TransformToVisual(page.flight).TransformPoint({0,0});
    if (std::abs(page.surfaceOffset.X()-origin.X)>0.5 || std::abs(page.surfaceOffset.Y()-origin.Y)>0.5 ||
        page.flightSurface.Width()!=page.report.ActualWidth() || page.flightSurface.Height()!=page.report.ActualHeight() ||
        page.flightPanel.RadiusX()!=page.report.CornerRadius().TopLeft) return false;
    page.DrawReport(0.3);
    page.root.UpdateLayout();
    if (page.flightSurface.Width()<=page.report.ActualWidth() || page.flightSurface.Width()>=page.stage.ActualWidth() ||
        page.flightSurface.Height()<=page.report.ActualHeight() || !Painted(page.flyingBug)) return false;
    page.DrawReport(Display::LandAt);
    page.root.UpdateLayout();
    const auto at=page.badge.TransformToVisual(page.flight).TransformPoint({0,0});
    return page.reportShown && page.card.Opacity()==1 && page.flightSurface.Opacity()==0 &&
        std::abs(page.bugTransform.TranslateX()+page.flyingBug.Width()/2-at.X-page.badge.ActualWidth()/2)<=0.5 &&
        std::abs(page.bugTransform.TranslateY()+page.flyingBug.Height()/2-at.Y-page.badge.ActualHeight()/2)<=0.5;
}
static bool Centered(const x::FrameworkElement& item,const x::FrameworkElement& row) {
    const auto top=item.TransformToVisual(row).TransformPoint({0,0}).Y;
    return item.ActualHeight()>0 && std::abs(top+(item.ActualHeight()-row.ActualHeight())/2)<=1.0;
}
static bool CheckLabels(const Display& page) {
    const auto heading=page.Get<c::TextBlock>(L"FeedbackTitle");
    const auto logsLabel=page.Get<c::TextBlock>(L"LogsLabel");
    for (const auto& label : {heading,page.openLabel,page.sendLabel,logsLabel,page.hintText}) {
        // A geometrically centered cap-height box can still clip descenders and
        // make two wrapped lines collide. Require a full line for every label.
        if (label.LineHeight()<label.FontSize()*1.25) return false;
    }
    return Centered(heading,page.reportHeader) && Centered(page.sendLabel,page.send) &&
        Centered(page.openLabel,page.open) && Centered(logsLabel,page.logs) &&
        Centered(page.Get<c::TextBlock>(L"Caption"),page.Get<c::Grid>(L"DragArea"));
}
static bool CheckPreview(HWND window, Frame& frame, hosting::DesktopWindowXamlSource& host) {
    Report input;
    if (!Decode(L"v1|3|0|1|Sensitive Name;failed;runtime-missing;2;15",input)) return false;
    const auto view=Present(std::move(input));
    Display page(window,&view,1,frame,true);
    host.Content(page.root);
    if (!frame.target) frame.Attach(window,hosting::ElementCompositionPreview::GetElementVisual(page.root).Compositor());
    SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(&frame));
    frame.Fit(window);
    page.ApplyTheme();
    page.Navigate(1,true);
    if (!PumpUntil([&]{ page.root.UpdateLayout(); return page.report.ActualWidth()>0 && page.stage.ActualWidth()>0; })) return false;
    RECT natural{};
    if (!GetWindowRect(window,&natural)) return false;
    const auto light=frame.light;
    page.SwitchTheme();
    HIGHCONTRASTW contrast{sizeof(contrast)};
    const bool animated=MotionEnabled() && SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0)
        && !(contrast.dwFlags&HCF_HIGHCONTRASTON);
    if (frame.light==light || bool(page.themeFade)!=animated) return false;
    page.SwitchTheme();
    if (frame.light!=light) return false;
    for (int i=0;i<3;++i) {
        page.ReportPage(true,true);
        if (page.motion.ReportTransition()) {
            if (!i && !CheckFlight(page)) return false;
            if (i==1) {
                // Reverse before swapping the pages, then re-enter from that frame.
                page.DrawReport(0.3);
                const auto x=page.surfaceOffset.X(), y=page.bugTransform.TranslateY();
                MSG cancel{}; cancel.message=WM_KEYDOWN; cancel.wParam=VK_ESCAPE;
                if (!page.Handle(cancel) || page.reporting || page.reportShown ||
                    std::abs(page.surfaceOffset.X()-x)>0.5 || std::abs(page.bugTransform.TranslateY()-y)>0.5) return false;
                page.ReportPage(true,true);
                if (!page.reporting || std::abs(page.surfaceOffset.X()-x)>0.5) return false;
            }
            page.DrawReport(0.81);
            if (!page.reportShown || page.viewport.Opacity()<=0 || page.viewport.Opacity()>=1) return false;
        }
        page.Tick(true);
        RECT current{};
        if (!GetWindowRect(window,&current) || !EqualRect(&current,&page.motion.after) ||
            page.flight.Visibility()!=x::Visibility::Collapsed || page.viewport.Opacity()!=1 || !page.stage.IsHitTestVisible()) return false;
        const std::wstring text=page.previewText.Text().c_str();
        if (!page.reporting || page.send.IsEnabled() || page.open.IsEnabled() ||
            page.logs.Visibility()!=x::Visibility::Collapsed || page.back.Visibility()!=x::Visibility::Visible ||
            page.dock.Visibility()!=x::Visibility::Collapsed || text.find(L"Sensitive")!=text.npos ||
            text.find(L"runtime-missing")==text.npos) return false;
        MSG escape{};
        escape.message=WM_KEYDOWN; escape.wParam=VK_ESCAPE;
        if (!page.Handle(escape) || page.reporting) return false;
        if (page.motion.ReportTransition()) {
            page.DrawReport(0.78);
            if (page.previewText.Text()!=text || page.viewport.Opacity()>=1 || page.flyingBug.Opacity()<=0) return false;
            if (!i) {
                page.ReportPage(true,true);
                page.Tick(true);
                if (!page.reporting || page.previewText.Text()!=text) return false;
                page.ReportPage(false);
            }
        }
        page.Tick(true);
        if (!GetWindowRect(window,&current) || !EqualRect(&natural,&current) ||
            page.flight.Visibility()!=x::Visibility::Collapsed || page.report.Opacity()!=1 ||
            page.motion.phase!=Phase::Idle || !page.previewText.Text().empty() ||
            page.body.Visibility()!=x::Visibility::Visible || page.back.Visibility()!=x::Visibility::Collapsed ||
            page.dock.Visibility()!=x::Visibility::Visible || page.report.Visibility()!=x::Visibility::Visible) return false;
    }
    if (!CheckInterrupts(page)) return false;
    settingStatus=ERROR_FILE_NOT_FOUND;
    page.ReportPage(true,false);
    page.Tick(true);
    if (!page.reporting || page.included || page.logs.Visibility()!=x::Visibility::Visible || historyReads) return false;
    // Dismiss the preview's context menu without invoking the clipboard.
    const auto action=page.selection.Content().as<c::Button>();
    Display::ShowCopy(page.selection,page.previewText,p::FlyoutShowOptions{});
    if (winrt::unbox_value_or<winrt::hstring>(action.Tag(),L"")!=page.previewText.Text()) return false;
    page.selection.Hide();
    if (!PumpUntil([&]{ return !action.Tag(); }) || clipboardCalls) return false;
    for (int width : {360,580}) {
        SetWindowPos(window,nullptr,0,0,Scale(window,width),Scale(window,420),SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
        frame.Fit(window);
        // XAML delivers the island's new size after the host's WM_SIZE.
        if (!PumpUntil([&]{
            page.root.UpdateLayout();
            const auto actual=page.reportActions.ActualWidth();
            return actual>0 && (actual<396)==(width==360);
        })) return false;
        MSG resized{}; resized.hwnd=window; resized.message=EndResize;
        page.Handle(resized);
        if (page.fitReport || page.sendLabel.Text()!=l10n::Text(width==360 ? "notice.copyshort" : "feedback.copy") ||
            page.openLabel.Text()!=l10n::Text(width==360 ? "notice.openshort" : "feedback.open") ||
            page.scroll.ActualHeight()<=0 || page.reportActions.ActualWidth()<=0 || !CheckLabels(page)) return false;
    }
    // A second window turns logging off between rendering and copying.
    page.included=true;
    page.previewText.Text(L"fixture-history");
    Display::ShowCopy(page.selection,page.previewText,p::FlyoutShowOptions{});
    if (!page.selection.IsOpen() || !action.Tag()) return false;
    settingStatus=ERROR_SUCCESS;
    page.CopySelection();
    if (!PumpUntil([&]{ return !action.Tag(); }) || page.included || clipboardCalls || opens || historyReads ||
        page.previewText.Text()==L"fixture-history" || page.statusText.Text()!=l10n::Text("feedback.changed")) return false;
    page.included=true;
    page.previewText.Text(L"fixture-history");
    page.OpenIssue(true,false);
    if (page.included || page.logs.Visibility()!=x::Visibility::Collapsed ||
        page.previewText.Text()==L"fixture-history" || page.statusText.Text()!=l10n::Text("feedback.changed") ||
        clipboardCalls || opens || historyReads) return false;
    settingStatus=ERROR_ACCESS_DENIED;
    for (auto key : {int('C'),VK_INSERT}) {
        page.included=true;
        page.previewText.Text(L"fixture-history");
        MSG copyKey{}; copyKey.message=WM_KEYDOWN; copyKey.wParam=key;
        controlDown=true;
        const bool blocked=page.Handle(copyKey);
        controlDown=false;
        if (!blocked || page.included || page.previewText.Text()==L"fixture-history" ||
            clipboardCalls || opens || historyReads) return false;
    }
    page.Preview(true,false);
    if (page.logs.Visibility()!=x::Visibility::Collapsed || page.statusText.Text()!=l10n::Text("feedback.unknown") ||
        historyReads) return false;
    page.root.UpdateLayout();
    const auto box=page.feedbackPane.Children().GetAt(1).as<c::Border>();
    const double gap=page.statusText.TransformToVisual(box).TransformPoint({0,0}).Y-box.ActualHeight();
    if (std::abs(gap-12)>1) return false;
    page.ReportPage(false);
    page.Tick(true);
    page.title.Text(L"First line\nSecond line");
    page.root.UpdateLayout();
    if (page.title.ActualHeight()<2*page.title.FontSize() ||
        !Centered(page.headline.Children().GetAt(0).as<c::Border>(),page.headline) ||
        !Centered(page.title,page.headline)) return false;
    // Even with a short summary, a tall window should not leave a large gap.
    SetWindowPos(window,nullptr,0,0,Scale(window,580),Scale(window,740),SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
    RECT tall{},compact{};
    if (!GetWindowRect(window,&tall)) return false;
    page.ReportPage(true,true);
    page.Tick(true);
    if (!GetWindowRect(window,&compact) || compact.bottom-compact.top>=tall.bottom-tall.top) return false;
    page.ReportPage(false);
    page.Tick(true);
    // Reopening feedback must respect a manually set height.
    RECT before{},after{};
    if (!GetWindowRect(window,&before) || !EqualRect(&before,&tall)) return false;
    frame.userSized=true;
    page.ReportPage(true,true);
    page.Tick(true);
    if (!GetWindowRect(window,&after) || !EqualRect(&before,&after)) return false;
    frame.userSized=false;
    page.ReportPage(false);
    page.Tick(true);
    // Drag during a height change. Release the temporary child size before
    // interactive resizing, and never restore a stale rectangle on Back.
    page.ReportPage(true,true);
    if (page.motion.ReportTransition()) {
        page.DrawReport(0.64);
        if (frame.layered && !EqualRect(&page.motion.before,&page.motion.after) && !frame.heldPaper) return false;
        SendMessageW(window,WM_ENTERSIZEMOVE,0,0);
        if (!frame.moving || frame.heldPaper || !std::isnan(page.paper.Height())) return false;
        SetWindowPos(window,nullptr,0,0,Scale(window,482),Scale(window,526),SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
        SendMessageW(window,WM_EXITSIZEMOVE,0,0);
        MSG resized{};
        if (!PeekMessageW(&resized,window,EndResize,EndResize,PM_REMOVE) || !page.Handle(resized) ||
            page.motion.ReportTransition() || page.fitReport || !GetWindowRect(window,&before)) return false;
        page.ReportPage(false);
        page.Tick(true);
        if (!GetWindowRect(window,&after) || !EqualRect(&before,&after)) return false;
    }
    host.Content(nullptr);
    return true;
}
static bool CheckQuit(bool expected) {
    // PostQuitMessage is delivered when older window messages have drained.
    // Use a bounded pump so a missing quit fails instead of hanging the test.
    MSG msg{};
    const auto start=GetTickCount64();
    bool quit=false;
    while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
        if (msg.message==WM_QUIT) {
            if (quit || msg.wParam) return false;
            quit=true;
        } else {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (GetTickCount64()-start>1000) return false;
    }
    return quit==expected;
}
static bool Exercise() {
    auto manager=hosting::WindowsXamlManager::InitializeForCurrentThread();
    WNDCLASSW cls{};
    cls.lpfnWndProc=WindowProc; cls.hInstance=GetModuleHandleW(nullptr); cls.lpszClassName=ClassName;
    if (!RegisterClassW(&cls)) return false;
    HWND window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP,ClassName,L"",WS_POPUP,0,0,580,480,nullptr,nullptr,cls.hInstance,nullptr);
    if (!window) return false;
    Frame frame{nullptr,false};
    hosting::DesktopWindowXamlSource host;
    auto interop=host.as<IDesktopWindowXamlSourceNative2>();
    winrt::check_hresult(interop->AttachToWindow(window));
    winrt::check_hresult(interop->get_WindowHandle(&frame.island));
    SetWindowLongPtrW(frame.island,GWL_EXSTYLE,GetWindowLongPtrW(frame.island,GWL_EXSTYLE)|WS_EX_LAYERED);
    bool ok=true;
    for (auto tag : {L"zh-CN",L"en-US",L"ja-JP"}) {
        l10n::Select(tag);
        frame.light=!frame.light;
        if (!CheckPreview(window,frame,host)) { ok=false; break; }
        // No transition or deferred hint may keep waking the host after
        // Display releases its XAML callbacks.
        for (auto timer : {MotionTimer,HintTimer,FeedbackTimer,ScrollTimer})
            if (KillTimer(window,timer)) ok=false;
    }
    SetWindowLongPtrW(window,GWLP_USERDATA,0);
    if (frame.target) frame.target.Close();
    host.Close();
    DestroyWindow(window);
    // Normal cleanup must not inject a second quit into a later message loop.
    if (!CheckQuit(false)) ok=false;
    // Simulate losing the hidden host without WM_CLOSE. No XAML island or
    // active timer remains to wake a thread blocked in GetMessageW.
    HWND lost=CreateWindowExW(0,ClassName,L"",WS_POPUP,0,0,1,1,nullptr,nullptr,cls.hInstance,nullptr);
    if (!lost) ok=false;
    else {
        Frame binding{};
        SetWindowLongPtrW(lost,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(&binding));
        if (!DestroyWindow(lost) || !CheckQuit(true)) ok=false;
    }
    UnregisterClassW(ClassName,cls.hInstance);
    manager.Close();
    return ok;
}
}
int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) try {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    const bool ok=notice::CheckTiming() && notice::Exercise();
    winrt::uninit_apartment();
    return ok ? 0 : 1;
} catch (const winrt::hresult_error& e) { return e.code(); }
  catch (...) { return 70; }
