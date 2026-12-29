// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef GetCurrentTime
#include <windowsx.h>
#include <winrt/Windows.UI.Input.h>
#include <dwmapi.h>
#include <algorithm>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <chrono>
#include <cmath>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <windows.ui.composition.interop.h>
#include <memory>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Documents.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include "NoticeView.h"
#include "NoticeScroll.h"
#include "AppIcon.h"
#include "ProjectLinks.h"
#include "Feedback.h"

namespace notice {
namespace {
namespace x = winrt::Windows::UI::Xaml;
namespace c = x::Controls;
namespace p = c::Primitives;
namespace anim = x::Media::Animation;
namespace hosting = x::Hosting;
using x::Automation::AutomationProperties;
using winrt::check_hresult;
using winrt::check_bool;
constexpr UINT SelectPage = WM_APP+64, ToggleTheme = WM_APP+65, DragWindow = WM_APP+66;
constexpr UINT InputReset = WM_APP+67, RestoreInput = WM_APP+68;
constexpr UINT HintHover=WM_APP+73, HintResize=WM_APP+74;
constexpr UINT MotionTick = WM_APP+69, BeginExit = WM_APP+70, Restored = WM_APP+71, EndResize = WM_APP+72;
constexpr UINT_PTR MotionTimer = 73;
constexpr UINT_PTR FeedbackTimer=71, ScrollTimer=72, HintTimer=74;
constexpr wchar_t ClassName[] = L"Community.ChatGPTLauncher.NoticeWindow";

bool Copy(HWND owner, const std::wstring& text) noexcept {
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!block) return false;
    void* data = GlobalLock(block);
    if (data) {
        memcpy(data,text.c_str(),bytes); GlobalUnlock(block);
        if (OpenClipboard(owner)) {
            const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,block);
            CloseClipboard();
            if (copied) return true;
        }
    }
    GlobalFree(block); return false;
}

namespace comp = winrt::Windows::UI::Composition;
int Scale(HWND window,int units) noexcept { return MulDiv(units,GetDpiForWindow(window),96); }

struct Frame {
    HWND island{};
    bool light{}, active{}, minimized{}, internalMinimize{}, moving{}, userSized{};
    // Draw the resize gutter with a compositor stroke, with no binary window region.
    int lastEdge=0;
    bool layered=true;
    c::Grid heldPaper{nullptr};
    comp::Desktop::DesktopWindowTarget target{nullptr};
    comp::ShapeVisual background{nullptr};
    comp::CompositionColorBrush brush{nullptr};
    comp::CompositionSpriteShape stroke{nullptr};
    comp::CompositionRoundedRectangleGeometry shape{nullptr};

    void Attach(HWND hwnd,const comp::Compositor& compositor) {
        namespace abi=ABI::Windows::UI::Composition::Desktop;
        auto interop=compositor.as<abi::ICompositorDesktopInterop>();
        check_hresult(interop->CreateDesktopWindowTarget(hwnd,FALSE,
            reinterpret_cast<abi::IDesktopWindowTarget**>(winrt::put_abi(target))));
        background=compositor.CreateShapeVisual();
        brush=compositor.CreateColorBrush();
        shape=compositor.CreateRoundedRectangleGeometry();
        stroke=compositor.CreateSpriteShape(shape);
        stroke.StrokeBrush(brush);
        background.Shapes().Append(stroke);
        background.Opacity(0);
        target.Root(background);
    }
    void ReleasePaper() noexcept {
        if (!heldPaper) return;
        try {
            heldPaper.ClearValue(x::FrameworkElement::HeightProperty());
            heldPaper.VerticalAlignment(x::VerticalAlignment::Stretch);
        } catch (...) {}
        heldPaper=nullptr;
    }
    void Fit(HWND hwnd) noexcept {
        RECT bounds{}; GetClientRect(hwnd,&bounds);
        const int edge=Scale(hwnd,4);
        try {
            const winrt::Windows::Foundation::Numerics::float2 size{
                static_cast<float>(bounds.right),static_cast<float>(bounds.bottom)};
            if (edge!=lastEdge) {
                const float inset=edge*0.5f;
                const float radius=edge*2.75f-inset;
                stroke.StrokeThickness(static_cast<float>(edge));
                shape.Offset({inset,inset});
                shape.CornerRadius({radius,radius});
                lastEdge=edge;
            }
            shape.Size({size.x-edge,size.y-edge});
            background.Size(size);
        } catch (...) {}
        if (!heldPaper) MoveWindow(island,edge,edge,bounds.right-2*edge,bounds.bottom-2*edge,FALSE);
    }
    void Fade(double alpha) {
        if (layered && !SetLayeredWindowAttributes(island,0,static_cast<BYTE>(std::lround(alpha*255)),LWA_ALPHA)) {
            // Keep the content visible on desktops without layered child support.
            layered=false;
            const auto ex=GetWindowLongPtrW(island,GWL_EXSTYLE);
            SetWindowLongPtrW(island,GWL_EXSTYLE,ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
        }
        background.Opacity(layered ? static_cast<float>(alpha) : 1.0f);
    }
};

void CancelInput(HWND hwnd) noexcept {
    // A drag or press may have lost its button-up to the application taking focus.
    const auto capture=GetCapture();
    if (capture && (capture==hwnd || IsChild(hwnd,capture))) ReleaseCapture();
    PostMessageW(hwnd,InputReset,0,0);
}
LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto frame=reinterpret_cast<Frame*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    switch (message) {
    // The full rectangle is client area, including the four DIP resize gutter.
    // Let Windows activate the window but never repaint a stock non-client frame.
    case WM_NCCALCSIZE: return 0;
    case WM_NCPAINT: return 0;
    case WM_NCACTIVATE:
        return DefWindowProcW(hwnd,message,wp,IsIconic(hwnd) ? lp : -1);
    case WM_ACTIVATE:
        if (frame) {
            frame->active=LOWORD(wp)!=WA_INACTIVE && !HIWORD(wp);
            if (!frame->active) CancelInput(hwnd);
            else PostMessageW(hwnd,RestoreInput,0,0);
        }
        break;
    case WM_MOUSEACTIVATE: return MA_ACTIVATE;
    case WM_CANCELMODE: if (frame) CancelInput(hwnd); break;
    case WM_SYSCOMMAND:
        if ((wp&0xfff0)==SC_MINIMIZE && frame && !frame->internalMinimize && !IsIconic(hwnd)) {
            if (PostMessageW(hwnd,BeginExit,1,0)) return 0;
        }
        if ((wp&0xfff0)==SC_MOUSEMENU || (wp&0xfff0)==SC_KEYMENU) return 0;
        break;
    case WM_CONTEXTMENU: return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={Scale(hwnd,360),Scale(hwnd,280)};
        return 0;
    case WM_NCHITTEST: {
        RECT bounds{}; GetWindowRect(hwnd,&bounds);
        const int mx=GET_X_LPARAM(lp), my=GET_Y_LPARAM(lp), edge=Scale(hwnd,4);
        const bool left=mx<bounds.left+edge, right=mx>=bounds.right-edge;
        if (my<bounds.top+edge) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (my>=bounds.bottom-edge) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        return left ? HTLEFT : right ? HTRIGHT : HTCLIENT;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (frame && frame->island) {
            if (wp==SIZE_MINIMIZED) {
                frame->minimized=true;
                CancelInput(hwnd);
            } else {
                frame->Fit(hwnd);
                if (frame->minimized) {
                    frame->minimized=false;
                    PostMessageW(hwnd,Restored,0,0);
                }
            }
        }
        return 0;
    case WM_ENTERSIZEMOVE:
        if (frame) {
            frame->moving=true;
            if (frame->heldPaper) { frame->ReleasePaper(); frame->Fit(hwnd); }
        }
        break;
    case WM_SIZING: if (frame) frame->userSized=true; break;
    case WM_EXITSIZEMOVE:
        if (frame) { frame->moving=false; PostMessageW(hwnd,EndResize,0,0); }
        break;
    case WM_DPICHANGED: {
        if (frame) frame->ReleasePaper();
        const auto& r=*reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        if (frame && !frame->moving) PostMessageW(hwnd,EndResize,0,0);
        return 0;
    }
    case WM_SETFOCUS:
        if (frame) PostMessageW(hwnd,RestoreInput,0,0);
        return 0;
    case RestoreInput: {
        // Restore only after default activation finishes. Do not steal focus from a child.
        if (!frame || !frame->island || IsIconic(hwnd) || GetActiveWindow()!=hwnd) return 0;
        frame->active=true;
        auto focus=GetFocus();
        if (!focus || focus==hwnd) SetFocus(frame->island);
        return 0;
    }
    case DragWindow: {
        POINT point{};
        if (frame && frame->active && GetActiveWindow()==hwnd && GetCursorPos(&point) && (GetAsyncKeyState(VK_LBUTTON)&0x8000)) {
            ReleaseCapture();
            SendMessageW(hwnd,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(point.x,point.y));
        }
        return 0;
    }
    case WM_CLOSE:
        if (!frame || !PostMessageW(hwnd,BeginExit,0,0)) PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        // Normal teardown clears the binding before destroying the host. If
        // the host disappeared first, no animation tick can finish the loop.
        if (frame) {
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
            PostQuitMessage(0);
        }
        break;
    }
    return DefWindowProcW(hwnd,message,wp,lp);
}

bool MotionEnabled() noexcept {
    BOOL enabled=FALSE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0) && enabled;
}
c::Grid ReadLayout() {
    const auto resource=FindResourceW(nullptr,MAKEINTRESOURCEW(111),RT_RCDATA);
    const auto loaded=resource ? LoadResource(nullptr,resource) : nullptr;
    const auto data=loaded ? static_cast<PCSTR>(LockResource(loaded)) : nullptr;
    if (!data) winrt::throw_last_error();
    const std::string_view source(data,SizeofResource(nullptr,resource));
    std::string xml;
    if (!MotionEnabled()) {
        xml.assign(source);
        constexpr std::string_view end="</VisualStateGroup.Transitions>";
        size_t start=0;
        while ((start=xml.find("<VisualStateGroup.Transitions>",start))!=xml.npos) {
            const auto last=xml.find(end,start);
            if (last==xml.npos) break;
            xml.erase(start,last+end.size()-start);
        }
    }
    return x::Markup::XamlReader::Load(winrt::to_hstring(xml.empty() ? source : std::string_view(xml))).as<c::Grid>();
}
void Reveal(const x::UIElement& target) {
    if (!MotionEnabled()) return;
    anim::Storyboard storyboard;
    anim::CubicEase ease; ease.EasingMode(anim::EasingMode::EaseOut);
    x::Media::TranslateTransform shift;
    target.RenderTransform(shift);
    auto animate=[&](const x::DependencyObject& object,PCWSTR property,double from,double to) {
        anim::DoubleAnimation animation;
        animation.From(from); animation.To(to); animation.EasingFunction(ease);
        animation.Duration(x::DurationHelper::FromTimeSpan(std::chrono::milliseconds(150)));
        animation.FillBehavior(anim::FillBehavior::Stop);
        anim::Storyboard::SetTarget(animation,object);
        anim::Storyboard::SetTargetProperty(animation,property);
        storyboard.Children().Append(animation);
    };
    animate(shift,L"Y",6,0);
    animate(target,L"Opacity",0,1);
    storyboard.Begin();
}

// Event callbacks keep only weak references. No work is scheduled while idle.
struct ScrollRail : std::enable_shared_from_this<ScrollRail> {
    HWND window;
    c::ScrollViewer scroll;
    c::Canvas track;
    p::Thumb thumb;
    anim::Storyboard fade{nullptr};
    bool overflow=false, visible=false, keyboard=false, suspended=false;
    ULONGLONG until=0;
    using Clock=ThumbTransition::Clock;
    ThumbBounds painted{};
    ThumbTransition tween;
    x::Media::TranslateTransform offset;
    x::Media::CompositionTarget::Rendering_revoker frames;
    double travel=0;
    bool listening=false, pendingLayout=false, activity=false, direct=false;
    double panelHeight=0;

    ScrollRail(HWND hwnd,c::ScrollViewer viewer,c::Canvas rail,p::Thumb handle)
        : window(hwnd),scroll(viewer),track(rail),thumb(handle) { thumb.RenderTransform(offset); }
    void Fade(bool show) {
        if (visible==show) return;
        visible=show;
        const double from=thumb.Opacity(), to=show ? 1.0 : 0.0;
        if (fade) { fade.Stop(); fade=nullptr; }
        thumb.Opacity(to);
        if (from==to || !MotionEnabled()) return;
        anim::CubicEase ease;
        ease.EasingMode(show ? anim::EasingMode::EaseOut : anim::EasingMode::EaseIn);
        anim::DoubleAnimation change;
        change.From(from); change.To(to); change.EasingFunction(ease);
        change.Duration(x::DurationHelper::FromTimeSpan(std::chrono::milliseconds(show ? 250 : 200)));
        change.FillBehavior(anim::FillBehavior::Stop);
        anim::Storyboard::SetTarget(change,thumb);
        anim::Storyboard::SetTargetProperty(change,L"Opacity");
        fade=anim::Storyboard();
        fade.Children().Append(change);
        fade.Begin();
    }
    void Rest() {
        if (until) KillTimer(window,ScrollTimer);
        until=0;
        Fade(false);
    }
    void Pulse() {
        if (!overflow || suspended) return;
        const bool pending=until!=0;
        if (!pending && IsIconic(window)) return;
        Fade(true);
        if (keyboard) return;
        until=GetTickCount64()+500;
        if (!pending && !SetTimer(window,ScrollTimer,500,nullptr)) Rest();
    }
    void Idle() {
        if (!until) return;
        const auto now=GetTickCount64();
        if (now<until) {
            if (!SetTimer(window,ScrollTimer,static_cast<UINT>(until-now),nullptr)) Rest();
            return;
        }
        KillTimer(window,ScrollTimer);
        until=0;
        if (!keyboard && !thumb.IsDragging()) Fade(false);
    }
    void Reset() {
        keyboard=false;
        if (thumb.IsDragging()) thumb.CancelDrag();
        Rest();
    }
    void Paint(ThumbBounds next) {
        if (panelHeight<=20) return;
        next=next.Fit(panelHeight);
        // Keep the round ends and the hit area at their true size. Only translate the thumb.
        if (next.height!=painted.height) thumb.Height(next.height);
        if (next.top!=painted.top) offset.Y(next.top);
        painted=next;
    }
    void StopFrames() noexcept {
        frames.revoke();
        listening=pendingLayout=activity=direct=tween.moving=false;
    }
    void Suspend() {
        suspended=true;
        StopFrames();
        track.IsHitTestVisible(false);
        overflow=false;
        Reset();
    }
    void Measure(Clock::time_point now,bool immediate=false) {
        panelHeight=track.ActualHeight();
        const double viewport=scroll.ViewportHeight(), extent=scroll.ExtentHeight();
        const double range=extent-viewport, height=scroll.ActualHeight()-20;
        const bool needed=height>32 && range>0.5 && viewport>0.5;
        const bool changed=needed!=overflow;
        if (changed) {
            overflow=needed;
            track.IsHitTestVisible(needed);
            if (!needed) Reset();
        }
        // Never paint a transient zero offset or a full-length thumb during fade-out.
        if (!needed) { tween.moving=false; return; }
        const double size=std::clamp(height*viewport/extent,32.0,height);
        travel=height-size;
        const double inset=scroll.TransformToVisual(track).TransformPoint({0,0}).Y+10;
        const double top=inset+travel*std::clamp(scroll.VerticalOffset()/range,0.0,1.0);
        const bool resized=std::abs(tween.target.height-size)>0.5;
        const bool live=immediate || thumb.IsDragging() || (direct && !resized);
        if (changed || live || top!=tween.target.top || size!=tween.target.height) {
            const bool animate=!live && (!changed || thumb.Opacity()>0.001) && MotionEnabled();
            tween.Retarget(painted,{top,size},now,animate);
            if (!tween.moving) Paint(tween.target);
        }
        if (activity || changed || resized) Pulse();
    }
    void Advance() {
        const auto now=Clock::now();
        // Sample the old motion before retargeting, even on consecutive resize frames.
        if (tween.moving) Paint(tween.Sample(now));
        if (pendingLayout) {
            pendingLayout=false;
            Measure(now);
            activity=direct=false;
        }
        if (!tween.moving && !pendingLayout) StopFrames();
    }
    void Update(bool pulse=false,bool follow=false) noexcept try {
        if (suspended) return;
        pendingLayout=true;
        activity|=pulse;
        direct|=follow;
        if (listening) return;
        // Layout and ViewChanged may describe different passes. Sample once after layout.
        frames=x::Media::CompositionTarget::Rendering(winrt::auto_revoke,[weak=weak_from_this()](auto&&,auto&&) noexcept {
            if (auto self=weak.lock()) {
                try { self->Advance(); } catch (...) { self->StopFrames(); }
            }
        });
        listening=true;
    } catch (...) {
        // Keep direct scrolling usable if the compositor rejects a subscription.
        try { Measure(Clock::now(),true); } catch (...) {}
        StopFrames();
    }
    bool Key(WPARAM key) {
        if (!overflow || scroll.FocusState()==x::FocusState::Unfocused) return false;
        if ((GetKeyState(VK_CONTROL)|GetKeyState(VK_SHIFT)|GetKeyState(VK_MENU))&0x8000) return false;
        double y=scroll.VerticalOffset();
        switch (key) {
        case VK_UP: y-=22; break;
        case VK_DOWN: y+=22; break;
        case VK_PRIOR: y-=scroll.ViewportHeight(); break;
        case VK_NEXT: y+=scroll.ViewportHeight(); break;
        case VK_HOME: y=0; break;
        case VK_END: y=scroll.ScrollableHeight(); break;
        default: return false;
        }
        scroll.ChangeView(nullptr,std::clamp(y,0.0,scroll.ScrollableHeight()),nullptr,true);
        Pulse();
        return true;
    }
    void Bind(const c::Grid& headline,const c::Button& floating) {
        auto weak=weak_from_this();
        auto resize=[weak](auto&&,auto&&){ if (auto self=weak.lock()) self->Update(); };
        scroll.SizeChanged(resize);
        track.SizeChanged([weak](auto&&,const x::SizeChangedEventArgs& args){
            if (auto self=weak.lock()) {
                // A departing page keeps its last frame, including across a header change.
                if (self->suspended) return;
                self->panelHeight=args.NewSize().Height;
                if (self->painted.height>0)
                    self->Paint(self->painted.Resize(args.PreviousSize().Height,self->panelHeight));
                self->Update();
            }
        });
        scroll.Content().as<c::Grid>().SizeChanged(resize);
        scroll.ViewChanged([weak](auto&&,const c::ScrollViewerViewChangedEventArgs& args){
            if (auto self=weak.lock()) self->Update(true,args.IsIntermediate());
        });
        scroll.GotFocus([weak](auto&&,auto&&){
            if (auto self=weak.lock()) {
                self->keyboard=self->scroll.FocusState()==x::FocusState::Keyboard;
                if (self->keyboard) self->Pulse();
            }
        });
        scroll.LostFocus([weak](auto&&,auto&&){
            if (auto self=weak.lock(); self && self->keyboard) { self->keyboard=false; self->Pulse(); }
        });
        auto pulse=[weak](auto&&,auto&&){ if (auto self=weak.lock()) self->Pulse(); };
        track.PointerMoved(pulse);
        thumb.DragStarted([weak](auto&&,auto&&){
            if (auto self=weak.lock()) self->Update(true,true);
        });
        thumb.DragCompleted(pulse);
        auto wheel=[weak](auto&&,const x::Input::PointerRoutedEventArgs& args){
            if (auto self=weak.lock()) {
                if (!self->overflow || self->suspended) return;
                auto point=args.GetCurrentPoint(self->track).Properties();
                if (point.IsHorizontalMouseWheel()) return;
                UINT lines=3;
                SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0);
                const double step=lines==WHEEL_PAGESCROLL ? self->scroll.ViewportHeight() : lines*22.0;
                self->scroll.ChangeView(nullptr,self->scroll.VerticalOffset()-step*point.MouseWheelDelta()/WHEEL_DELTA,nullptr,true);
                args.Handled(true);
            }
        };
        track.PointerWheelChanged(wheel);
        headline.PointerWheelChanged(wheel);
        floating.PointerWheelChanged(wheel);
        thumb.DragDelta([weak](auto&&,const p::DragDeltaEventArgs& event){
            if (auto self=weak.lock()) {
                const double distance=self->travel;
                auto& viewer=self->scroll;
                if (distance>0 && self->overflow)
                    viewer.ChangeView(nullptr,viewer.VerticalOffset()+event.VerticalChange()*viewer.ScrollableHeight()/distance,nullptr,true);
            }
        });
    }
};

// One frame clock drives the HWND and XAML together. Unsubscribe as soon as
// the transition settles. A timer also completes it if rendering is suspended.
enum class Phase { Idle, Opening, Restoring, Enter, Leave, Report, Minimize, Close };
struct Motion {
    using Clock=std::chrono::steady_clock;
    using Target=x::Media::CompositionTarget;
    Phase phase=Phase::Idle;
    Target::Rendering_revoker frames;
    Clock::time_point start{}, lastFrame{};
    double duration=0, origin=0;
    RECT before{},after{};
    bool waiting=false;
    bool Page() const { return phase==Phase::Enter || phase==Phase::Leave; }
    bool ReportTransition() const { return phase==Phase::Report; }
    bool Exiting() const { return phase==Phase::Close || phase==Phase::Minimize; }
    void Stop(HWND hwnd) noexcept {
        frames.revoke();
        KillTimer(hwnd,MotionTimer);
        phase=Phase::Idle;
    }
    void Start(HWND hwnd,Phase next,double ms,bool firstFrame=false) {
        Stop(hwnd);
        phase=next;
        start=lastFrame=Clock::now();
        duration=MotionEnabled() ? ms : 0;
        waiting=firstFrame;
        if (!duration && (!waiting || ReportTransition())) return;
        if (!SetTimer(hwnd,MotionTimer,80,nullptr)) {
            duration=0; waiting=false;
            return;
        }
        try {
            // Coalesce expensive resize work on high-refresh displays. The XAML
            // rendering event runs on the UI thread. Never block that thread.
            const auto interval=std::chrono::milliseconds((Page() || ReportTransition()) ? 10 : 7);
            frames=Target::Rendering(winrt::auto_revoke,[hwnd,interval,due=start](auto&&,auto&&) mutable {
                const auto now=Clock::now();
                if (now>=due && PostMessageW(hwnd,MotionTick,0,0)) due=now+interval;
            });
        } catch (...) { duration=0; waiting=false; }
    }
    double Progress() {
        lastFrame=Clock::now();
        if (waiting) {
            waiting=false;
            start=lastFrame;
        }
        const auto elapsed=std::chrono::duration<double,std::milli>(lastFrame-start).count();
        return duration>0 ? std::clamp(elapsed/duration,0.0,1.0) : 1.0;
    }
};
double Mix(double a,double b,double t) noexcept { return a+(b-a)*t; }
double Ease(double t) noexcept { return 1-(1-t)*(1-t)*(1-t); }
double Ramp(double t,double from,double to) noexcept {
    const auto z=std::clamp((t-from)/(to-from),0.0,1.0);
    return z*z*(3-2*z);
}
// Keep position and velocity continuous on reversal. Only the first few
// milliseconds ease into the new speed. The rest follows the same path and
// the same end easing as an uninterrupted trip.
struct ReportTiming {
    static constexpr double SwapAt=0.42, LandAt=0.72;
    static constexpr double EnterMs=300, LeaveMs=250;
    double speed=0, cruise=0, bend=0, offset=0;
    double Begin(double from,bool enter,bool turning) {
        const double target=enter ? 1.0 : 0.0;
        cruise=enter ? 1/EnterMs : -1/LeaveMs;
        if (!turning) speed=cruise;
        const double direct=(target-from)/cruise;
        // Do not coast across a page swap or either end on a late reversal.
        const double limit=speed>0 ? (from<SwapAt ? SwapAt : 1) : (from>=SwapAt ? SwapAt : 0);
        const double room=std::abs(from-limit);
        bend=speed==cruise ? 0 : (std::min)({32.0,direct,room*LeaveMs*2});
        offset=(speed-cruise)*bend/3;
        return direct-offset/cruise;
    }
    double Sample(double from,double target,double progress,double ms) {
        if (progress>=1) { speed=0; return target; }
        const double u=bend>0 ? (std::min)(1.0,progress*ms/bend) : 1.0;
        speed=cruise+(u<1 ? 3*offset/bend*(1-u)*(1-u) : 0);
        return std::clamp(Mix(from,target-offset,progress)+offset*Ease(u),0.0,1.0);
    }
};
struct Anchor {
    double top=0, height=0, textX=0, textY=0, font=17;
};
// One XAML tree for the life of the window. Only the rows change on navigation.
struct Display {
    HWND hwnd;
    const View* views;
    size_t count;
    Frame& frame;
    c::Grid root=ReadLayout();
    template<class T> T Get(PCWSTR key) const { return root.FindName(key).as<T>(); }
    x::Style Style(PCWSTR key) const { return root.Resources().Lookup(winrt::box_value(key)).as<x::Style>(); }
    c::Flyout selection=root.Resources().Lookup(winrt::box_value(L"Selection")).as<c::Flyout>();
    // Stop every callback that can access this instance before detaching XAML.
    ~Display() noexcept {
        selectionHandler.revoke();
        copyHandler.revoke();
        reportHandler.revoke();
        logsHandler.revoke();
        sendHandler.revoke();
        openHandler.revoke();
        frame.heldPaper=nullptr;
        motion.Stop(hwnd);
        KillTimer(hwnd,HintTimer);
        KillTimer(hwnd,FeedbackTimer);
        KillTimer(hwnd,ScrollTimer);
        if (rail) rail->StopFrames();
        rail.reset();
        try { if (hintAnimation) hintAnimation.Stop(); } catch (...) {}
        try { if (themeFade) themeFade.Stop(); } catch (...) {}
        try { if (selection.IsOpen()) selection.Hide(); } catch (...) {}
    }
    static void ShowCopy(const c::Flyout& menu,const c::TextBlock& label,const p::FlyoutShowOptions& options) {
        if (!menu || menu.IsOpen() || !label || !label.IsTextSelectionEnabled()) return;
        auto action=menu.Content().as<c::Button>();
        action.Content().as<c::TextBlock>().Text(l10n::Text("notice.copytext"));
        action.RequestedTheme(label.ActualTheme());
        auto value=label.SelectedText();
        if (value.empty()) value=label.Text();
        menu.ShowAt(label,options);
        action.Tag(winrt::box_value(value));
        Reveal(action);
    }
    // Selection uses the same flyout for local details and public diagnostics.
    void EnableSelection(const c::TextBlock& label) const {
        label.IsTextSelectionEnabled(true);
        label.SelectionFlyout(nullptr);
        // Selected text consumes RightTapped before it reaches the page.
        label.ContextMenuOpening([weak=winrt::make_weak(selection)](const auto& sender,const c::ContextMenuEventArgs& args){
            args.Handled(true);
            ShowCopy(weak.get(),sender.template as<c::TextBlock>(),p::FlyoutShowOptions{});
        });
    }
    c::TextBlock Label(std::wstring_view text,PCWSTR key) const {
        c::TextBlock label;
        label.Style(Style(key)); label.Text(text);
        return label;
    }
    c::StackPanel body=Get<c::StackPanel>(L"BodyPanel"), entries=Get<c::StackPanel>(L"Entries");
    c::ScrollViewer scroll=Get<c::ScrollViewer>(L"Scroll");
    c::TextBlock title=Get<c::TextBlock>(L"Title"), more=Get<c::TextBlock>(L"More");
    c::Button copy=Get<c::Button>(L"Copy"), back=Get<c::Button>(L"Back"), theme=Get<c::Button>(L"ThemeButton");
    c::Button report=Get<c::Button>(L"ReportBug");
    c::StackPanel home=Get<c::StackPanel>(L"Home");
    c::Grid viewport=Get<c::Grid>(L"Viewport"), headline=Get<c::Grid>(L"Headline");
    x::Media::TranslateTransform captionOffset=Get<x::Media::TranslateTransform>(L"CaptionOffset");
    c::Grid stage=Get<c::Grid>(L"Stage"), dock=Get<c::Grid>(L"Dock");
    using Rectangle=x::Shapes::Rectangle;
    Rectangle card=Get<Rectangle>(L"Card");
    c::Canvas morph=Get<c::Canvas>(L"Morph");
    c::TextBlock movingTitle=Get<c::TextBlock>(L"MovingTitle");
    x::Media::CompositeTransform titleTransform=Get<x::Media::CompositeTransform>(L"TitleTransform");
    x::Media::CompositeTransform windowTransform=Get<x::Media::CompositeTransform>(L"WindowTransform");
    Motion motion;
    Anchor from{},to{};
    RECT pendingSize{};
    bool resizeOnRestore=false;
    double windowOpacity=0;
    double pagePosition=0;
    static void Show(const x::UIElement& target,bool visible) {
        target.Visibility(visible ? x::Visibility::Visible : x::Visibility::Collapsed);
    }
    enum Hint : WPARAM { None, Back, ReportBug, Theme, Minimize, Dismiss, CopyDetails };
    c::Canvas hintLayer=Get<c::Canvas>(L"HintLayer");
    c::Grid hint=Get<c::Grid>(L"HintHost");
    c::Border surface=Get<c::Border>(L"HintSurface");
    c::TextBlock hintText=Get<c::TextBlock>(L"HintCurrent"), pastText=Get<c::TextBlock>(L"HintPrevious");
    x::Media::TranslateTransform offset=Get<x::Media::TranslateTransform>(L"HintOffset");
    x::Media::ScaleTransform hintSize=Get<x::Media::ScaleTransform>(L"HintSize");
    anim::Storyboard hintAnimation{nullptr};
    Hint hovered=None, anchor=None;
    const char* feedback=nullptr;
    static constexpr double BodyInset=16;
    static constexpr int ContentInsets=16*2+32+16; // Margins, caption and gap.
    static constexpr int WindowInsets=ContentInsets+8; // Native resize gutter.
    c::Button HintButton(Hint id) const {
        switch (id) {
        case Back: return back;
        case ReportBug: return report;
        case Theme: return theme;
        case Minimize: return Get<c::Button>(L"Minimize");
        case Dismiss: return Get<c::Button>(L"Dismiss");
        default: return copy;
        }
    }
    void BindHint(Hint id) const {
        const auto button=HintButton(id);
        auto enter=[window=hwnd,id](auto&&,auto&&){ PostMessageW(window,HintHover,id,1); };
        auto leave=[window=hwnd,id](auto&&,auto&&){ PostMessageW(window,HintHover,id,0); };
        button.PointerEntered(enter);
        button.PointerExited(leave);
        button.GotFocus([enter](const auto& sender,auto&& args){
            if (sender.template as<c::Button>().FocusState()==x::FocusState::Keyboard) enter(sender,args);
        });
        button.LostFocus(leave);
    }
    bool Neighbors(Hint id) const {
        if (!anchor || !id || hint.Visibility()!=x::Visibility::Visible) return false;
        auto a=HintButton(anchor), b=HintButton(id);
        auto p=a.TransformToVisual(hintLayer).TransformPoint({0,0});
        auto q=b.TransformToVisual(hintLayer).TransformPoint({0,0});
        const auto dx=std::max({0.0,q.X-p.X-a.ActualWidth(),p.X-q.X-b.ActualWidth()});
        const auto dy=std::max({0.0,q.Y-p.Y-a.ActualHeight(),p.Y-q.Y-b.ActualHeight()});
        return dx*dx+dy*dy<=24*24;
    }
    void Tween(const x::DependencyObject& target,PCWSTR property,double initialValue,double endValue,int ms,bool hide=false,int hold=0) {
        if (std::abs(initialValue-endValue)<0.001) return;
        anim::DoubleAnimationUsingKeyFrames track;
        anim::DiscreteDoubleKeyFrame start;
        start.KeyTime(anim::KeyTimeHelper::FromTimeSpan(std::chrono::milliseconds(0)));
        start.Value(initialValue);
        anim::SplineDoubleKeyFrame finish;
        finish.KeyTime(anim::KeyTimeHelper::FromTimeSpan(std::chrono::milliseconds(ms)));
        finish.Value(endValue);
        anim::KeySpline spline;
        if (hide) { spline.ControlPoint1({0.4f,0}); spline.ControlPoint2({1,1}); }
        else { spline.ControlPoint1({0.2f,0.8f}); spline.ControlPoint2({0.2f,1}); }
        finish.KeySpline(spline);
        track.KeyFrames().Append(start);
        if (hold) {
            anim::DiscreteDoubleKeyFrame pause;
            pause.KeyTime(anim::KeyTimeHelper::FromTimeSpan(std::chrono::milliseconds(hold)));
            pause.Value(initialValue);
            track.KeyFrames().Append(pause);
        }
        track.KeyFrames().Append(finish);
        track.FillBehavior(anim::FillBehavior::Stop);
        anim::Storyboard::SetTarget(track,target);
        anim::Storyboard::SetTargetProperty(track,property);
        hintAnimation.Children().Append(track);
    }
    void HideHint(bool animate=true) {
        if (hint.Visibility()!=x::Visibility::Visible) return;
        const double alpha=hint.Opacity(), y=offset.Y(), xPos=offset.X();
        const double sx=hintSize.ScaleX(), sy=hintSize.ScaleY();
        if (hintAnimation) hintAnimation.Stop();
        hint.Opacity(0); offset.X(xPos); offset.Y(y+3);
        hintSize.ScaleX(sx); hintSize.ScaleY(sy);
        if (!animate || alpha<=0.001 || !MotionEnabled()) { Show(hint,false); return; }
        hintAnimation=anim::Storyboard();
        Tween(hint,L"Opacity",alpha,0,200,true);
        Tween(offset,L"Y",y,y+3,200,true);
        hintAnimation.Completed([weak=winrt::make_weak(hint)](auto&&,auto&&){
            if (auto element=weak.get(); element && element.Opacity()==0) element.Visibility(x::Visibility::Collapsed);
        });
        hintAnimation.Begin();
    }
    void ShowHint(Hint id,const char* result=nullptr,bool animate=true) {
        auto button=HintButton(id);
        if (button.Visibility()!=x::Visibility::Visible || button.ActualWidth()==0) return;
        const auto label=result ? winrt::hstring(l10n::Text(result)) : AutomationProperties::GetName(button);
        const double available=hintLayer.ActualWidth();
        const double span=std::min(320.0,available);
        if (span<48) return;

        // Resume from the current painted position, including a partially completed move.
        const bool nearby=Neighbors(id) && hint.Opacity()>0.001;
        const double oldW=surface.Width()*hintSize.ScaleX(), oldH=surface.Height()*hintSize.ScaleY();
        const double cx=offset.X()+hint.Width()/2, cy=offset.Y()+hint.Height()/2;
        const double alpha=hint.Opacity();
        const auto oldText=pastText.Opacity()>hintText.Opacity() ? pastText.Text() : hintText.Text();
        const double oldOpacity=std::max(pastText.Opacity(),hintText.Opacity());
        if (hintAnimation) hintAnimation.Stop();
        anchor=id;
        Show(hint,true);
        hintText.Text(label);
        hintText.MaxWidth(span-24);
        hintText.Measure({static_cast<float>(span-24),1000});
        const auto text=hintText.DesiredSize();
        const double w=std::min(span,std::max(52.0,std::ceil(static_cast<double>(text.Width))+24));
        const double h=std::max(34.0,std::ceil(static_cast<double>(text.Height))+16);
        const auto point=button.TransformToVisual(hintLayer).TransformPoint({0,0});
        const bool floating=id==CopyDetails;
        const double middle=floating ? point.X-6-w/2 : point.X+button.ActualWidth()/2;
        const double left=std::clamp(middle,w/2,available-w/2)-span/2;
        const double top=floating ? point.Y+(button.ActualHeight()-h)/2-(result ? 6 : 0)
                                  : point.Y+button.ActualHeight()+6;
        hint.Width(span); hint.Height(h);
        surface.Width(w); surface.Height(h);
        hintSize.ScaleX(1); hintSize.ScaleY(1);
        offset.X(left); offset.Y(top); hint.Opacity(1);
        hintText.Opacity(1); pastText.Opacity(0);
        if (!animate || !MotionEnabled()) return;
        hintAnimation=anim::Storyboard();
        if (nearby) {
            // Scale only the background. Keep both labels at normal reading size.
            Tween(offset,L"X",cx-span/2,left,200);
            Tween(offset,L"Y",cy-h/2,top,200);
            Tween(hintSize,L"ScaleX",oldW/w,1,200);
            Tween(hintSize,L"ScaleY",oldH/h,1,200);
            Tween(hint,L"Opacity",alpha,1,150);
            if (label!=oldText) {
                pastText.Text(oldText);
                // Stagger the two labels so the letterforms don't print over each other.
                Tween(pastText,L"Opacity",oldOpacity,0,90);
                Tween(hintText,L"Opacity",0,1,200,false,46);
            }
        } else {
            Tween(hint,L"Opacity",0,1,250);
            Tween(offset,L"Y",top+4,top,250);
        }
        if (hintAnimation.Children().Size()) hintAnimation.Begin();
    }
    void Hover(Hint id,bool entered) {
        if (entered) hovered=id;
        else if (hovered==id) hovered=None;
        else return;
        if (feedback || motion.Exiting()) return;
        KillTimer(hwnd,HintTimer);
        if (entered && Neighbors(id)) { ShowHint(id); return; }
        if (entered) HideHint();
        if (!SetTimer(hwnd,HintTimer,entered ? 500 : 100,nullptr)) {
            if (entered) ShowHint(id); else HideHint();
        }
    }
    void ResetHints() {
        KillTimer(hwnd,HintTimer); KillTimer(hwnd,FeedbackTimer);
        hovered=anchor=None; feedback=nullptr;
        Get<c::FontIcon>(L"CopyIcon").Glyph(L"\uE8C8");
        HideHint(false);
    }
    void Feedback(Hint id,const char* message) {
        KillTimer(hwnd,HintTimer);
        feedback=message;
        ShowHint(id,feedback);
        if (!SetTimer(hwnd,FeedbackTimer,id==ReportBug ? 3200 : 1600,nullptr)) ResetHints();
    }
    std::shared_ptr<ScrollRail> rail;
    size_t selected=0, last=0;
    p::ButtonBase::Click_revoker selectionHandler, copyHandler, reportHandler, logsHandler, sendHandler, openHandler;
    bool reporting=false, reportShown=false, included=false, fitReport=false;
    double savedOffset=0, reportOffset=0, reportPosition=0;
    ReportTiming reportTiming;
    bool settleReportOnRestore=false;
    c::Grid reportHeader=Get<c::Grid>(L"FeedbackHeader"), reportActions=Get<c::Grid>(L"FeedbackActions");
    c::Grid paper=Get<c::Grid>(L"WindowPaper");
    c::Canvas flight=Get<c::Canvas>(L"ReportFlight");
    c::Grid flightSurface=Get<c::Grid>(L"ReportSurface"), flyingBug=Get<c::Grid>(L"FlyingBug");
    c::Grid badge=Get<c::Grid>(L"FeedbackBadge");
    Rectangle flightPanel=Get<Rectangle>(L"ReportPanel");
    c::Border flightTint=Get<c::Border>(L"ReportTint");
    x::Media::TranslateTransform surfaceOffset=Get<x::Media::TranslateTransform>(L"SurfaceOffset");
    x::Media::CompositeTransform bugTransform=Get<x::Media::CompositeTransform>(L"BugTransform");
    winrt::Windows::Foundation::Point buttonAt{}, stageAt{}, badgeAt{};
    c::StackPanel feedbackPane=Get<c::StackPanel>(L"FeedbackPane");
    c::TextBlock previewText=Get<c::TextBlock>(L"FeedbackPreview"), statusText=Get<c::TextBlock>(L"FeedbackStatus");
    c::TextBlock sendLabel=Get<c::TextBlock>(L"SendLabel"), openLabel=Get<c::TextBlock>(L"OpenLabel");
    c::Button logs=Get<c::Button>(L"FeedbackLogs"), send=Get<c::Button>(L"FeedbackCopy"), open=Get<c::Button>(L"FeedbackOpen");
    void Status(const wchar_t* message=nullptr) {
        statusText.Text(message ? message : L"");
        Show(statusText,message!=nullptr);
    }
    void Preview(bool include,bool sample) {
        auto text=selected ? diagnostics::Current(views[last]) : diagnostics::Header(L"notice-sample");
        Status();
        bool recording=false, attach=false;
        if (sample) Status(l10n::Text("feedback.sample"));
        else if (include) {
            const auto history=diagnostics::Recent();
            const std::wstring_view status(history.status);
            recording=status!=L"off" && status!=L"unknown";
            if (!history.text.empty()) {
                text+=L"\n\n"; text+=l10n::Text("feedback.logs"); text+=L"\n"; text+=history.text;
                attach=true;
            }
            if (status!=L"ok")
                Status(l10n::Text("feedback."+automation::Utf8(history.status)));
        } else {
            const auto setting=journal::ReadEnabled();
            recording=setting.value_or(false);
            if (!recording) Status(l10n::Text(setting ? "feedback.off" : "feedback.unknown"));
        }
        Show(logs,recording);
        const auto label=l10n::Text(attach ? "feedback.remove" : "feedback.include");
        Get<c::TextBlock>(L"LogsLabel").Text(label);
        Get<c::FontIcon>(L"LogsIcon").Glyph(attach ? L"\uE738" : L"\uE710");
        AutomationProperties::SetName(logs,label);
        // If preparing the replacement fails, keep the copy guard on the old preview.
        previewText.Text(text);
        included=attach;
    }
    // Measure in one coordinate system, including the title bar. The badge is
    // only measurable while the feedback header is in the visual tree.
    void LocateBadge() {
        badgeAt=badge.TransformToVisual(viewport).TransformPoint(
            {static_cast<float>(badge.ActualWidth()/2),static_cast<float>(badge.ActualHeight()/2)});
    }
    static constexpr double SwapAt=ReportTiming::SwapAt, LandAt=ReportTiming::LandAt;
    double buttonWidth=0, buttonHeight=0, stageWidth=0, startRadius=0, endRadius=0;
    double glyphX=0, glyphY=0;
    bool fromButton=false;
    void MeasureFlight() {
        fromButton=reporting;
        root.UpdateLayout();
        buttonAt=report.TransformToVisual(flight).TransformPoint({0,0});
        stageAt=stage.TransformToVisual(flight).TransformPoint({0,0});
        buttonWidth=report.ActualWidth(); buttonHeight=report.ActualHeight();
        stageWidth=stage.ActualWidth();
        startRadius=report.CornerRadius().TopLeft; endRadius=card.RadiusX();
        glyphX=flyingBug.Width()/2; glyphY=flyingBug.Height()/2;
        if (reportShown) LocateBadge();
    }
    void DrawFlight(double p,double previous,double alpha,double panelHeight) {
        // Ease out over the common travel interval. Leave the stroke at one DIP.
        const double z=(std::min)(1.0,p/LandAt);
        const double t=z*z*(3-2*z+1.6*(1-z)*(1-z));
        const double lift=4*t*(1-t);
        const double left=Mix(buttonAt.X,stageAt.X,t);
        const double top=Mix(buttonAt.Y,stageAt.Y,t+0.16*lift);
        const bool moving=p<LandAt, boundary=moving!=(previous<LandAt) || previous==p;
        if (moving) {
            const double right=Mix(buttonAt.X+buttonWidth,stageAt.X+stageWidth,Ramp(p,0.08,LandAt));
            const double bottom=Mix(buttonAt.Y+buttonHeight,stageAt.Y+panelHeight,Ramp(p,0,LandAt));
            const double radius=Mix(startRadius,endRadius,t);
            surfaceOffset.X(left); surfaceOffset.Y(top);
            flightSurface.Width(right-left); flightSurface.Height((std::max)(buttonHeight,bottom-top));
            flightPanel.RadiusX(radius); flightPanel.RadiusY(radius);
            if (p<0.27 || previous<0.27 || boundary) flightPanel.Opacity(Ramp(p,0,0.27));
            if (fromButton && (p<0.48 || previous<0.48 || boundary)) {
                flightTint.CornerRadius({radius,radius,radius,radius});
                flightTint.Opacity(0.075*(1-Ramp(p,0,0.48)));
            } else if (boundary) flightTint.Opacity(0);
        }
        if (boundary) flightSurface.Opacity(moving ? 1 : 0);
        if (boundary || (selected && (p<SwapAt || previous<SwapAt)))
            card.Opacity(moving ? (selected && p<SwapAt ? alpha : 0) : 1);
        // The bug and the badge meet at the same center. Only scale and fade
        // remain after arrival, so no more layout reads or translation writes.
        if (moving || boundary) {
            const double inset=Ramp(p,SwapAt,LandAt);
            bugTransform.TranslateX(left+Mix(buttonWidth/2,badgeAt.X,inset)+12*lift-glyphX);
            bugTransform.TranslateY(top+Mix(buttonHeight/2,badgeAt.Y,inset)+4*lift-glyphY);
        }
        const double handoff=Ramp(p,LandAt,0.96);
        const double scale=1+0.10*lift-0.35*handoff;
        bugTransform.ScaleX(scale); bugTransform.ScaleY(scale);
        if (!moving || boundary) flyingBug.Opacity(1-handoff);
    }
    // Resize the native child just once to fit both endpoints. XAML changes
    // the content height inside it while the outer window follows the curve.
    double SizeReport(double size) {
        const auto dpi=GetDpiForWindow(hwnd);
        const int edge=MulDiv(4,dpi,96);
        if (!frame.heldPaper && frame.layered && !frame.moving && size>0 && size<1) {
            const RECT& a=motion.before;
            const RECT& b=motion.after;
            const auto height=(std::max)(a.bottom-a.top,b.bottom-b.top);
            if (MoveWindow(frame.island,edge,edge,a.right-a.left-2*edge,height-2*edge,FALSE)) {
                frame.heldPaper=paper;
                paper.VerticalAlignment(x::VerticalAlignment::Top);
            }
        }
        const int pixels=Place(size);
        const double content=(pixels-2*edge)*96.0/dpi;
        if (frame.heldPaper) paper.Height(content);
        return content-ContentInsets;
    }
    // One scroll viewer, one accessible page. Hand it over only at zero opacity.
    void DrawReport(double position) {
        const auto previous=reportPosition;
        reportPosition=position;
        const bool next=position>=SwapAt;
        if (reportShown!=next) {
            if (!next) reportOffset=scroll.VerticalOffset();
            viewport.Opacity(0);
            Show(home,!next && !selected); Show(body,!next && selected);
            Show(headline,!next && selected); Show(dock,!next && selected);
            Show(reportHeader,next); Show(feedbackPane,next); Show(reportActions,next);
            viewport.Margin({0,0,0,!next && selected ? BodyInset : 0.0});
            root.UpdateLayout();
            if (next && motion.duration) LocateBadge();
            if (next && fitReport) {
                // The newly arranged preview includes only visible rows. Reuse
                // this layout, without measuring a second, hidden copy.
                const double fixed=stage.ActualHeight()-scroll.ActualHeight();
                const int desired=static_cast<int>(std::ceil(fixed+feedbackPane.ActualHeight()))+WindowInsets+6;
                motion.after=FitHeight(motion.before,std::clamp(desired,360,640));
            }
            scroll.ChangeView(nullptr,next ? reportOffset : savedOffset,nullptr,true);
            reportShown=next;
        }
        double panelHeight=0;
        if (fitReport && !EqualRect(&motion.before,&motion.after)) {
            // WM_SIZE reaches XAML on the next layout pass. Use this frame's
            // requested height and stop touching the HWND on either plateau.
            const double size=Ramp(position,SwapAt,0.91);
            if (size!=Ramp(previous,SwapAt,0.91)) panelHeight=SizeReport(size);
        }
        if (position<LandAt && !panelHeight) panelHeight=stage.ActualHeight();
        const double alpha=next ? Ramp(position,LandAt,1) : 1-Ramp(position,0,SwapAt);
        if (alpha || previous<SwapAt || previous>LandAt) viewport.Opacity(alpha);
        if (selected && !next) dock.Opacity(alpha);
        if (motion.duration) DrawFlight(position,previous,alpha,panelHeight);
        if (!selected || count==1) {
            // Make room before the back arrow appears, including on reversal.
            captionOffset.X(-40*(1-Ramp(position,0,0.46)));
            back.Opacity(Ramp(position,0.38,0.68));
        }
    }
    void FinishReport() {
        if (frame.heldPaper) { frame.ReleasePaper(); frame.Fit(hwnd); }
        Show(flight,false);
        Show(report,!reporting);
        Show(back,reporting || (selected && count>1));
        Show(card,reporting || selected);
        card.Opacity(1); dock.Opacity(1); report.Opacity(1); back.Opacity(1);
        captionOffset.X(0); viewport.Opacity(1);
        if (!reporting) {
            previewText.Text(L""); included=false; Status();
        }
        stage.IsHitTestVisible(true);
        report.IsHitTestVisible(true);
        root.UpdateLayout();
        const double restoreY=reporting ? reportOffset : savedOffset;
        if (restoreY>0) scroll.ChangeView(nullptr,restoreY,nullptr,true);
        if (!reporting) fitReport=false;
        rail->suspended=false;
        rail->Update(true);
        (reporting ? back : report).Focus(x::FocusState::Programmatic);
    }
    void ReportPage(bool visible,bool sample=false) {
        if (visible==reporting || motion.Exiting() || IsIconic(hwnd)) return;
        if (motion.ReportTransition()) {
            // The visible frame is authoritative. Reuse its anchors, preview
            // and frame subscription even when several inputs arrive together.
            reporting=visible;
            motion.origin=reportPosition;
            motion.duration=MotionEnabled() ? reportTiming.Begin(reportPosition,visible,true) : 0;
            motion.start=motion.lastFrame=Motion::Clock::now();
            if (!motion.duration) Tick(true);
            return;
        }
        if (motion.phase!=Phase::Idle) Tick(true);
        if (visible) {
            savedOffset=scroll.VerticalOffset();
            reportOffset=0;
            Preview(false,sample);
            fitReport=!frame.userSized && GetWindowRect(hwnd,&motion.before);
            if (fitReport) motion.after=motion.before;
        }
        if (selection.IsOpen()) selection.Hide();
        ResetHints(); rail->Suspend();
        reporting=visible;
        stage.IsHitTestVisible(false);
        report.IsHitTestVisible(false);
        Show(card,true); Show(back,true); Show(report,true);
        motion.origin=reportPosition;
        motion.Start(hwnd,Phase::Report,reportTiming.Begin(reportPosition,visible,false),true);
        if (motion.duration) {
            report.Opacity(0);
            Show(flight,true);
            MeasureFlight();
        }
        Tick();
    }
    // The keyboard, selection menu and report button must respect the same
    // opt-out, including when the preference changed while the menu was open.
    bool AllowCopy() noexcept try {
        if (!included || journal::Enabled()) return true;
        if (selection.IsOpen()) {
            selection.Content().as<c::Button>().Tag(nullptr);
            selection.Hide();
        }
        Preview(false,false);
        Status(l10n::Text("feedback.changed"));
        return false;
    } catch (...) { return false; }
    void CopySelection() noexcept try {
        if (!selection.IsOpen() || motion.Exiting() || motion.ReportTransition() || !AllowCopy()) return;
        auto action=selection.Content().as<c::Button>();
        auto value=winrt::unbox_value_or<winrt::hstring>(action.Tag(),L"");
        if (!value.empty() && Copy(hwnd,value.c_str())) selection.Hide();
        else action.Content().as<c::TextBlock>().Text(l10n::Text("notice.copyfailed"));
    } catch (...) {}
    void OpenIssue(bool withCopy,bool sample) noexcept try {
        if (!reporting || sample || motion.Exiting() || motion.ReportTransition()) return;
        if (withCopy && !AllowCopy()) return;
        if (withCopy && !Copy(hwnd,previewText.Text().c_str())) {
            Status(l10n::Text("feedback.copyfailed"));
        } else if (!project::Open(hwnd,project::Page::Report)) {
            const auto fallback=std::wstring(l10n::Text("feedback.openfailed"))+L"\n"+project::Report;
            Status(fallback.c_str());
        } else if (withCopy) Status(l10n::Text("feedback.copied"));
        else ReportPage(false);
    } catch (...) {}
    // Tight line bounds use the cap height even for wrapped text. Use full line
    // boxes with room for descenders. The same metrics drive the moving title.
    struct LineHeights { double hint, action, row, feedback, narrow, normal; };
    static LineHeights Typography() noexcept {
        const std::wstring_view tag=l10n::Current().tag;
        const auto language=tag.substr(0,tag.find(L'-'));
        return language==L"zh" || language==L"ja"
            ? LineHeights{19,21,24,30,28,36} : LineHeights{21,22,26,34,30,40};
    }
    Display(HWND window,const View* data,size_t length,Frame& owner,bool sample)
        : hwnd(window),views(data),count(length),frame(owner) {
        scroll.RightTapped([weak=winrt::make_weak(selection)](auto&&,const x::Input::RightTappedRoutedEventArgs& args){
            auto label=args.OriginalSource().try_as<c::TextBlock>();
            if (!label || !label.IsTextSelectionEnabled()) return;
            args.Handled(true);
            p::FlyoutShowOptions options;
            options.Position(args.GetPosition(label));
            ShowCopy(weak.get(),label,options);
        });
        // Dismissing without copying must also release the selected text.
        selection.Closed([](const auto& sender,auto&&) {
            const c::Flyout menu=sender.template as<c::Flyout>();
            if (!menu.IsOpen()) menu.Content().as<c::Button>().Tag(nullptr);
        });
        const auto selectionAction=selection.Content().as<c::Button>();
        selectionHandler=selectionAction.Click(winrt::auto_revoke,[this](auto&&,auto&&) { CopySelection(); });
        const auto heights=Typography();
        auto caption=Get<c::TextBlock>(L"Caption");
        caption.Text(sample ? l10n::Text("notice.sample") : L"ChatGPT Launcher");
        caption.LineHeight(heights.action);
        hintText.LineHeight(heights.hint); pastText.LineHeight(heights.hint);
        selectionAction.Content().as<c::TextBlock>().LineHeight(heights.action);
        sendLabel.LineHeight(heights.action); openLabel.LineHeight(heights.action);
        Get<c::TextBlock>(L"LogsLabel").LineHeight(heights.action);
        Get<c::TextBlock>(L"FeedbackTitle").LineHeight(heights.feedback);
        Get<c::Grid>(L"DragArea").PointerPressed([window](const auto& sender,const x::Input::PointerRoutedEventArgs& args){
            if (args.GetCurrentPoint(sender.template as<x::UIElement>()).Properties().IsLeftButtonPressed()) {
                args.Handled(true);
                PostMessageW(window,DragWindow,0,0);
            }
        });
        auto dismiss=Get<c::Button>(L"Dismiss"), minimize=Get<c::Button>(L"Minimize");
        AutomationProperties::SetName(dismiss,l10n::Text("notice.close"));
        AutomationProperties::SetName(minimize,l10n::Text("notice.minimize"));
        dismiss.Click([window](auto&&,auto&&){PostMessageW(window,WM_CLOSE,0,0);});
        minimize.Click([window](auto&&,auto&&){PostMessageW(window,WM_SYSCOMMAND,SC_MINIMIZE,0);});
        theme.Click([window](auto&&,auto&&){PostMessageW(window,ToggleTheme,0,0);});
        AutomationProperties::SetName(back,l10n::Text("notice.back"));
        AutomationProperties::SetName(copy,l10n::Text("notice.copy"));
        AutomationProperties::SetName(report,l10n::Text("notice.report"));
        back.Click([window](auto&&,auto&&){PostMessageW(window,SelectPage,0,0);});
        for (auto id : {Back,ReportBug,Theme,Minimize,Dismiss,CopyDetails}) BindHint(id);
        hintLayer.SizeChanged([window,weak=winrt::make_weak(hint)](auto&&,auto&&){
            if (auto host=weak.get(); host && host.Visibility()==x::Visibility::Visible)
                PostMessageW(window,HintResize,0,0);
        });
        copyHandler=copy.Click(winrt::auto_revoke,[this](auto&&,auto&&) noexcept {
            if (!selected || reporting || motion.ReportTransition() || motion.Exiting()) return;
            try {
                const bool success=Copy(hwnd,views[last].CopyText());
                Get<c::FontIcon>(L"CopyIcon").Glyph(success ? L"\uE73E" : L"\uE711");
                Feedback(CopyDetails,success ? "notice.copied" : "notice.copyfailed");
            } catch (...) {}
        });
        Get<c::TextBlock>(L"FeedbackTitle").Text(l10n::Text("feedback.title"));
        Get<c::TextBlock>(L"FeedbackIntro").Text(l10n::Text("feedback.intro"));
        Get<c::TextBlock>(L"FeedbackLabel").Text(l10n::Text("feedback.preview"));
        sendLabel.Text(l10n::Text("feedback.copy"));
        openLabel.Text(l10n::Text("feedback.open"));
        reportActions.SizeChanged([primary=winrt::make_weak(sendLabel),secondary=winrt::make_weak(openLabel)]
            (auto&&,const x::SizeChangedEventArgs& e) {
            const bool compact=e.NewSize().Width<396;
            if (compact==(e.PreviousSize().Width<396) && e.PreviousSize().Width>0) return;
            if (auto label=primary.get()) label.Text(l10n::Text(compact ? "notice.copyshort" : "feedback.copy"));
            if (auto label=secondary.get()) label.Text(l10n::Text(compact ? "notice.openshort" : "feedback.open"));
        });
        AutomationProperties::SetName(send,l10n::Text("feedback.copy"));
        AutomationProperties::SetName(open,l10n::Text("feedback.open"));
        send.IsEnabled(!sample); open.IsEnabled(!sample);
        EnableSelection(previewText); EnableSelection(statusText);
        reportHandler=report.Click(winrt::auto_revoke,[this,sample](auto&&,auto&&) noexcept {
            try { ReportPage(true,sample); } catch (...) {
                try { Feedback(ReportBug,"notice.reportfailed"); } catch (...) {}
            }
        });
        logsHandler=logs.Click(winrt::auto_revoke,[this,sample](auto&&,auto&&) noexcept {
            try { if (reporting && !motion.ReportTransition()) Preview(!included,sample); } catch (...) {
                try { ReportPage(false); Feedback(ReportBug,"feedback.unavailable"); } catch (...) {}
            }
        });
        sendHandler=send.Click(winrt::auto_revoke,[this,sample](auto&&,auto&&) { OpenIssue(true,sample); });
        openHandler=open.Click(winrt::auto_revoke,[this,sample](auto&&,auto&&) { OpenIssue(false,sample); });
        rail=std::make_shared<ScrollRail>(window,scroll,Get<c::Canvas>(L"Track"),Get<p::Thumb>(L"Handle"));
        rail->Bind(headline,copy);
        title.LineHeight(heights.normal);
        root.SizeChanged([weak=winrt::make_weak(title),heights](auto&&,const x::SizeChangedEventArgs& args){
            const bool narrow=args.NewSize().Width<470;
            if (narrow==(args.PreviousSize().Width<470) && args.PreviousSize().Width>0) return;
            if (auto label=weak.get()) {
                label.FontSize(narrow ? 19 : 24);
                label.LineHeight(narrow ? heights.narrow : heights.normal);
            }
        });
    }
    anim::Storyboard themeFade{nullptr};
    using Color=winrt::Windows::UI::Color;
    x::ResourceDictionary Palette(bool light) const {
        return root.Resources().ThemeDictionaries().Lookup(winrt::box_value(light ? L"Light" : L"Default")).as<x::ResourceDictionary>();
    }
    static x::Media::SolidColorBrush Paint(const x::ResourceDictionary& colors,PCWSTR name) {
        return colors.Lookup(winrt::box_value(name)).as<x::Media::SolidColorBrush>();
    }
    void ApplyTheme() const {
        const BOOL dark=!frame.light;
        DwmSetWindowAttribute(hwnd,20,&dark,sizeof(dark));
        root.RequestedTheme(frame.light ? x::ElementTheme::Light : x::ElementTheme::Dark);
        Get<c::FontIcon>(L"ThemeIcon").Glyph(frame.light ? L"\uE708" : L"\uE706");
        AutomationProperties::SetName(theme,l10n::Text(frame.light ? "notice.dark" : "notice.light"));
        frame.brush.StopAnimation(L"Color");
        frame.brush.Color(frame.light ? Color{255,244,245,247} : Color{255,17,20,24});
    }
    void SwitchTheme() {
        if (motion.Exiting()) return;
        // Animate shared brushes, not individual controls or bitmaps of private text.
        static constexpr PCWSTR names[]={L"CanvasBrush",L"PanelBrush",L"Ink",L"Secondary",L"Edge",
            L"Accent",L"OnAccent",L"Hover",L"Rail",L"RailActive",L"WarningBG",L"WarningInk"};
        Color previous[_countof(names)]{};
        HIGHCONTRASTW contrast{sizeof(contrast)};
        bool animate=MotionEnabled() && SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0)
            && !(contrast.dwFlags&HCF_HIGHCONTRASTON);
        if (animate) try {
            const auto colors=Palette(frame.light);
            for (size_t i=0;i<_countof(names);++i) previous[i]=Paint(colors,names[i]).Color();
        } catch (...) { animate=false; }
        if (themeFade) { themeFade.Stop(); themeFade=nullptr; }
        frame.light=!frame.light;
        ApplyTheme();
        if (!animate) return;
        try {
            const auto colors=Palette(frame.light);
            constexpr std::chrono::milliseconds duration{210};
            themeFade=anim::Storyboard();
            anim::CubicEase ease; ease.EasingMode(anim::EasingMode::EaseOut);
            for (size_t i=0;i<_countof(names);++i) {
                const auto brush=Paint(colors,names[i]);
                anim::ColorAnimation change;
                change.From(previous[i]); change.To(brush.Color());
                change.Duration(x::DurationHelper::FromTimeSpan(duration));
                change.EasingFunction(ease);
                change.FillBehavior(anim::FillBehavior::Stop);
                anim::Storyboard::SetTarget(change,brush);
                anim::Storyboard::SetTargetProperty(change,L"Color");
                themeFade.Children().Append(change);
            }
            auto composer=frame.brush.Compositor();
            auto edge=composer.CreateColorKeyFrameAnimation();
            edge.Duration(duration);
            edge.InsertKeyFrame(0,previous[0]);
            edge.InsertKeyFrame(1,frame.brush.Color(),composer.CreateCubicBezierEasingFunction({1.0f/3,1},{2.0f/3,1}));
            themeFade.Begin();
            frame.brush.StartAnimation(L"Color",edge);
        } catch (...) {
            if (themeFade) { themeFade.Stop(); themeFade=nullptr; }
        }
    }
    void AddIssue(const Row& row,bool lastLine) const {
        c::StackPanel lines; lines.Spacing(6);
        if (!row.name.empty()) {
            c::Grid header; header.ColumnSpacing(12);
            c::ColumnDefinition status, program;
            status.Width({1,x::GridUnitType::Star});
            program.Width({1,x::GridUnitType::Auto}); program.MaxWidth(154);
            header.ColumnDefinitions().Append(status);
            header.ColumnDefinitions().Append(program);
            auto name=Label(row.name,L"Name");
            EnableSelection(name);
            c::Grid::SetColumn(name,1);
            header.Children().Append(Label(row.problem,L"Heading"));
            header.Children().Append(name);
            lines.Children().Append(header);
        }
        const auto textStyle=row.name.empty() ? L"Heading" : L"Body";
        lines.Children().Append(Label(row.cause,textStyle));
        lines.Children().Append(Label(row.fix,textStyle));
        if (!row.code.empty()) {
            c::StackPanel info; info.Spacing(3); info.Margin({0,4,0,0});
            c::TextBlock meaning;
            meaning.Style(Style(L"Meta"));
            EnableSelection(meaning);
            x::Documents::Run prefix,code,description;
            prefix.Text(row.CodeLabel());
            code.FontFamily(x::Media::FontFamily(L"Consolas"));
            code.FontSize(13);
            code.Text(row.code);
            description.Text(row.CodeMeaning());
            auto inlines=meaning.Inlines();
            inlines.Append(prefix); inlines.Append(code); inlines.Append(description);
            info.Children().Append(meaning);
            if (!row.attempts.empty() || !row.elapsed.empty()) {
                info.Children().Append(Label(row.attempts+(row.attempts.empty()||row.elapsed.empty()?L"":L"    ")+row.elapsed,L"Meta"));
            }
            if (lastLine) {
                // Only the last block needs to clear the floating 44-DIP button.
                c::Grid tail; tail.MinHeight(44); tail.Margin({0,4,56,0});
                info.Margin({0,0,0,0});
                info.VerticalAlignment(x::VerticalAlignment::Center);
                tail.Children().Append(info);
                lines.Children().Append(tail);
            } else lines.Children().Append(info);
        }
        entries.Children().Append(lines);
    }
    void AddChoices() {
        // A detached Button can retain IsPointerOver indefinitely. Rebuild only the
        // demo entries on return, never reuse their pointer/pressed states.
        const auto lineHeight=Typography().row;
        constexpr PCWSTR symbols[]={L"\uE8A9",L"\uE721",L"\uE72E",L"\uE8A7",L"\uE9D2",L"\uE74E"};
        for (size_t i=0;i<count;++i) {
            c::Button option; option.Style(Style(L"Scene"));
            AutomationProperties::SetName(option,views[i].title);
            c::Grid row;
            c::FontIcon leading,arrow;
            leading.Glyph(symbols[i%_countof(symbols)]); leading.FontSize(17);
            leading.HorizontalAlignment(x::HorizontalAlignment::Left);
            arrow.Glyph(L"\uE76C"); arrow.FontSize(12); arrow.HorizontalAlignment(x::HorizontalAlignment::Right);
            c::TextBlock label; label.Style(Style(L"SceneTitle")); label.Text(views[i].title);
            leading.VerticalAlignment(x::VerticalAlignment::Center);
            arrow.VerticalAlignment(x::VerticalAlignment::Center);
            label.LineHeight(lineHeight);
            label.Margin({34,0,24,0}); label.IsHitTestVisible(false);
            row.Children().Append(leading); row.Children().Append(label); row.Children().Append(arrow);
            option.Content(row);
            option.Click([window=hwnd,i](auto&&,auto&&){PostMessageW(window,SelectPage,i+1,0);});
            home.Children().Append(option);
        }
    }
    RECT DesiredWindow(RECT current) const {
        const int dpi=GetDpiForWindow(hwnd);
        const float width=static_cast<float>(MulDiv(current.right-current.left,96,dpi)-40);
        const auto& panel=selected ? body : home;
        panel.Measure({width,100000.0f});
        const double headerHeight=selected ? headline.DesiredSize().Height+BodyInset : 0;
        const auto desired=static_cast<int>(std::ceil(panel.DesiredSize().Height+headerHeight))+WindowInsets;
        return FitHeight(current,std::clamp(desired,280,740));
    }
    RECT FitHeight(RECT current,int heightDip) const {
        MONITORINFO monitor{sizeof(monitor)};
        if (IsZoomed(hwnd) || IsIconic(hwnd) ||
            !GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&monitor)) return current;
        const auto& area=monitor.rcWork;
        const auto height=(std::min<LONG>)(area.bottom-area.top,Scale(hwnd,heightDip));
        const auto y=std::clamp((current.top+current.bottom-height)/2,area.top,area.bottom-height);
        return {current.left,y,current.right,y+height};
    }
    int Place(double position) const {
        const auto& a=motion.before;
        const auto& b=motion.after;
        auto top=std::lround(Mix(a.top,b.top,position));
        auto bottom=std::lround(Mix(a.bottom,b.bottom,position));
        RECT current{};
        const RECT next{b.left,top,b.right,bottom};
        if (!frame.moving && !IsIconic(hwnd) && !IsZoomed(hwnd) &&
            (!GetWindowRect(hwnd,&current) || !EqualRect(&current,&next)))
            SetWindowPos(hwnd,nullptr,b.left,top,b.right-b.left,bottom-top,SWP_NOZORDER|SWP_NOACTIVATE);
        return bottom-top;
    }
    c::Button Choice() const {
        return home.Children().GetAt(static_cast<uint32_t>(last)).as<c::Button>();
    }
    Anchor Locate(bool detail) const {
        auto box=detail ? stage.as<x::FrameworkElement>() : Choice().as<x::FrameworkElement>();
        auto label=detail ? title : Choice().Content().as<c::Grid>().Children().GetAt(1).as<c::TextBlock>();
        auto at=box.TransformToVisual(stage).TransformPoint({0,0});
        auto point=label.TransformToVisual(stage).TransformPoint({0,0});
        return {at.Y,box.ActualHeight(),point.X,point.Y+label.ActualHeight()/2,label.FontSize()};
    }
    // The same path runs in reverse on Back, even for an interrupted entry.
    // Progress is always zero at the selected row and one at the full sheet.
    void DrawPage(double progress) {
        // Let the live button hand off at its measured position, before moving.
        const double t=Ease(std::clamp((progress-0.04)/0.89,0.0,1.0));
        // Use one continuous surface. First it covers the other rows, then
        // the details appear over it. There is no second outline to cross-fade.
        const double top=std::round(from.top*(1-t));
        const double bottom=std::round((stage.ActualHeight()-from.top-from.height)*(1-t));
        const double radius=Mix(14,20,t);
        const bool inFront=progress<0.35;
        const int layer=inFront ? 1 : 0;
        if (c::Canvas::GetZIndex(card)!=layer) c::Canvas::SetZIndex(card,layer);
        card.Margin({0,top,0,bottom});
        card.RadiusX(radius); card.RadiusY(radius);
        const double reveal=Ramp(progress,0.37,0.86);
        const double settle=Ramp(progress,0.86,1);
        home.Opacity(1-Ramp(progress,0,0.34));
        body.Opacity(reveal);
        dock.Opacity(reveal);
        back.Opacity(Ramp(t,0.56,1));
        captionOffset.X(-40*(1-t));
        if ((headline.Visibility()==x::Visibility::Visible)==inFront) Show(headline,!inFront);
        viewport.Margin(inFront ? x::Thickness{} : x::Thickness{0,top,0,bottom+BodyInset});
        dock.Margin({16,16,16,16+bottom});
        card.Opacity(Ramp(progress,0,0.07));
        const double factor=Mix(from.font,to.font,t)/movingTitle.FontSize();
        titleTransform.ScaleX(factor);
        titleTransform.ScaleY(factor);
        titleTransform.TranslateX(Mix(from.textX,to.textX,t));
        const double halfHeight=movingTitle.ActualHeight()/2;
        titleTransform.TranslateY(Mix(from.textY,to.textY,t)-halfHeight*factor);
        const double transfer=Ramp(progress,0,0.07);
        movingTitle.Opacity(transfer*(1-settle));
        title.Opacity(settle);
        Choice().Opacity(1-transfer);
    }
    void FinishPage() {
        const bool detail=selected!=0;
        Show(morph,false);
        home.RenderTransform(nullptr); body.RenderTransform(nullptr);
        captionOffset.X(0);
        viewport.Margin({0,0,0,detail ? BodyInset : 0.0});
        Show(headline,detail);
        Show(home,!detail); Show(body,detail);
        Show(card,detail);
        card.Opacity(1);
        card.Margin({0,0,0,0});
        card.RadiusX(20); card.RadiusY(20);
        c::Canvas::SetZIndex(card,0);
        dock.Margin({16,16,16,16});
        Show(back,detail && count>1); Show(dock,detail);
        home.Opacity(1); body.Opacity(1);
        title.Opacity(1); dock.Opacity(1); back.Opacity(1);
        if (detail) home.Children().Clear();
        else { Choice().Opacity(1); entries.Children().Clear(); }
        stage.IsHitTestVisible(true);
        root.UpdateLayout();
        rail->suspended=false;
        rail->Update(true);
        if (detail && count==1) scroll.Focus(x::FocusState::Programmatic);
        else (detail ? back : Choice()).Focus(x::FocusState::Programmatic);
    }
    void DrawWindow(double alpha,bool minimize) {
        windowOpacity=alpha;
        const double scale=Mix(minimize ? 0.94 : 0.976,1,alpha);
        windowTransform.ScaleX(scale); windowTransform.ScaleY(scale);
        windowTransform.TranslateY((1-alpha)*(minimize ? 28 : 9));
        frame.Fade(alpha);
    }
    void Tick(bool finish=false) {
        if (motion.phase==Phase::Idle) return;
        const double p=finish ? 1.0 : motion.Progress();
        const auto phase=motion.phase;
        if (motion.ReportTransition()) {
            const auto position=reportTiming.Sample(motion.origin,reporting ? 1.0 : 0.0,p,motion.duration);
            DrawReport(position);
            if (p>=1) { motion.Stop(hwnd); FinishReport(); }
            return;
        }
        if (motion.Page()) {
            pagePosition=Mix(motion.origin,phase==Phase::Enter ? 1.0 : 0.0,p);
            if (!EqualRect(&motion.before,&motion.after)) Place(Ramp(pagePosition,0,1));
            if (p<1) { DrawPage(pagePosition); return; }
            motion.Stop(hwnd);
            FinishPage();
            return;
        }
        const bool exiting=motion.Exiting();
        const bool mini=phase==Phase::Minimize || phase==Phase::Restoring;
        DrawWindow(exiting ? motion.origin*(1-p*p) : Ease(p),mini);
        if (p<1) return;
        motion.Stop(hwnd);
        if (phase==Phase::Close) {
            ShowWindow(hwnd,SW_HIDE);
            PostQuitMessage(0);
        } else if (phase==Phase::Minimize) {
            frame.internalMinimize=true;
            ShowWindow(hwnd,SW_MINIMIZE);
            frame.internalMinimize=false;
            if (!IsIconic(hwnd)) Open(true);
        }
    }
    void Open(bool restore) {
        if (motion.phase==Phase::Close) return;
        DrawWindow(0,restore);
        if (restore && (settleReportOnRestore || motion.ReportTransition())) {
            settleReportOnRestore=false;
            DrawReport(reporting ? 1.0 : 0.0);
            FinishReport();
        }
        if (restore && resizeOnRestore) {
            resizeOnRestore=false;
            motion.after=pendingSize;
            Place(1);
            FinishPage();
        }
        motion.Start(hwnd,restore ? Phase::Restoring : Phase::Opening,250,true);
        if (!restore) {
            ShowWindow(hwnd,SW_SHOWNORMAL);
            SetForegroundWindow(hwnd);
        }
        PostMessageW(hwnd,RestoreInput,0,0);
        if (!motion.waiting) Tick(true);
    }
    void Exit(bool minimize) {
        if (motion.phase==Phase::Close || (motion.Exiting() && minimize)) return;
        if (IsIconic(hwnd)) { if (!minimize) PostQuitMessage(0); return; }
        if (selection.IsOpen()) selection.Hide();
        ResetHints();
        // Freeze the visible frame. Settle the destination at zero opacity on
        // restore instead of snapping to it just before the window fades.
        if (minimize && motion.ReportTransition()) settleReportOnRestore=true;
        if (motion.Page() && minimize) {
            // Preserve the intended page height on restore, without showing a size jump.
            pendingSize=selected ? motion.after : motion.before;
            resizeOnRestore=true;
        }
        motion.origin=windowOpacity;
        motion.Start(hwnd,minimize ? Phase::Minimize : Phase::Close,200);
        if (!motion.duration || !windowOpacity) Tick(true);
    }
    void Navigate(size_t next,bool initial=false) {
        if (next>count || (!next && count<2) || reporting || motion.ReportTransition() || motion.Exiting() || IsIconic(hwnd)) return;
        if (!initial && (next!=0)==(selected!=0)) return;
        if (motion.phase==Phase::Enter && !next) {
            selected=0;
            motion.origin=pagePosition;
            motion.Start(hwnd,Phase::Leave,260*pagePosition);
            Tick();
            return;
        }
        if (motion.phase!=Phase::Idle) Tick(true);
        if (selection.IsOpen()) selection.Hide();
        ResetHints();
        rail->Suspend();
        const double previousScroll=scroll.VerticalOffset();
        if (next) last=next-1;
        GetWindowRect(hwnd,&motion.before);
        if (!initial) {
            if (next) ResetButton(Choice());
            from=Locate(!next);
            x::Media::TranslateTransform shift;
            shift.Y(-previousScroll);
            (next ? home : body).RenderTransform(shift);
        }
        selected=next;
        Show(home,!initial || !next); Show(body,!initial || next);
        Show(headline,next!=0);
        if (next) {
            const auto& page=views[last];
            title.Text(page.title);
            for (size_t i=0;i<page.rows.size();++i)
                AddIssue(page.rows[i],i+1==page.rows.size() && page.more.empty());
            Show(more,!page.more.empty());
            more.Text(page.more);
        } else AddChoices();
        root.UpdateLayout();
        if (previousScroll>0) {
            scroll.ChangeView(nullptr,0.0,nullptr,true);
            root.UpdateLayout();
        }
        motion.after=DesiredWindow(motion.before);
        if (initial || !MotionEnabled()) {
            Place(1);
            FinishPage();
            return;
        }
        to=Locate(next!=0);
        if (!next) {
            std::swap(from,to);
            std::swap(motion.before,motion.after);
        }
        motion.origin=next ? 0.0 : 1.0;
        stage.IsHitTestVisible(false);
        Show(card,true); Show(dock,true); Show(back,true);
        Show(morph,true);
        movingTitle.Text(title.Text());
        movingTitle.FontSize(title.FontSize());
        movingTitle.LineHeight(title.LineHeight());
        movingTitle.Width((std::max)(1.0,stage.ActualWidth()-88));
        root.UpdateLayout();
        motion.Start(hwnd,next ? Phase::Enter : Phase::Leave,next ? 310 : 260);
        Tick();
    }
    static void ResetButton(const c::Button& button) {
        if (button.IsPressed()) button.ReleasePointerCaptures();
        x::VisualStateManager::GoToState(button,L"Normal",false);
    }
    bool Handle(const MSG& msg) {
        if (msg.hwnd==hwnd) {
            if (msg.message==MotionTick || (msg.message==WM_TIMER && msg.wParam==MotionTimer)) {
                // A timer is only a fallback for a suspended compositor.
                if (!frame.moving && (msg.message==MotionTick ||
                    Motion::Clock::now()-motion.lastFrame>=std::chrono::milliseconds(65))) Tick();
                return true;
            }
            if (msg.message==BeginExit) { Exit(msg.wParam!=0); return true; }
            if (msg.message==Restored) { Open(true); return true; }
            if (msg.message==EndResize) {
                fitReport=false;
                if (motion.ReportTransition()) Tick(true);
                if (motion.Page()) {
                    GetWindowRect(hwnd,&motion.after);
                    motion.before=motion.after;
                    Tick(true);
                }
                return true;
            }
            if (msg.message==HintHover) {
                if (!motion.Page() && !motion.ReportTransition() && !motion.Exiting() && !IsIconic(hwnd))
                    Hover(static_cast<Hint>(msg.wParam),msg.lParam!=0);
                return true;
            }
            if (msg.message==HintResize) {
                if (anchor && hint.Visibility()==x::Visibility::Visible && hint.Opacity()>0) {
                    if (feedback) ShowHint(anchor,feedback,false);
                    else if (hovered) ShowHint(hovered,nullptr,false);
                }
                return true;
            }
        }
        if (msg.message==WM_KEYDOWN && msg.wParam==VK_ESCAPE) {
            if (selection.IsOpen()) { selection.Hide(); return true; }
            if (!(msg.lParam & (1L<<30))) {
                if (reporting) ReportPage(false);
                else if (motion.ReportTransition()) return true;
                else if (count>1 && selected) Navigate(0); else PostMessageW(hwnd,WM_CLOSE,0,0);
            }
            return true;
        }
        if (msg.message==WM_KEYDOWN && (motion.Page() || motion.ReportTransition())) {
            if (msg.wParam==VK_TAB) Tick(true); else return true;
        }
        if (included && msg.message==WM_KEYDOWN && (msg.wParam=='C' || msg.wParam==VK_INSERT) &&
            (GetKeyState(VK_CONTROL)&0x8000) && !AllowCopy()) return true;
        if (msg.message==WM_KEYDOWN && !selection.IsOpen() && rail->Key(msg.wParam)) return true;
        if (msg.hwnd!=hwnd) return false;
        if (msg.message==InputReset) {
            if (selection.IsOpen()) selection.Hide();
            rail->Reset();
            ResetHints();
            if (!selected) for (const auto& option : home.Children()) ResetButton(option.as<c::Button>());
            for (const auto& control : {copy,back,report,theme,Get<c::Button>(L"Minimize"),Get<c::Button>(L"Dismiss")})
                ResetButton(control);
        } else if (msg.message==SelectPage && reporting) ReportPage(false);
        else if (msg.message==SelectPage && count>1) Navigate(msg.wParam);
        else if (msg.message==ToggleTheme) {
            SwitchTheme();
            if (hovered==Theme && anchor==Theme && !feedback) ShowHint(Theme);
        }
        else if (msg.message==WM_TIMER && msg.wParam==ScrollTimer) rail->Idle();
        else if (msg.message==WM_TIMER && msg.wParam==HintTimer) {
            KillTimer(hwnd,HintTimer);
            if (!feedback && !motion.Page() && !motion.ReportTransition() && !motion.Exiting()) {
                if (hovered) ShowHint(hovered); else HideHint();
            }
        } else if (msg.message==WM_TIMER && msg.wParam==FeedbackTimer) {
            KillTimer(hwnd,FeedbackTimer); feedback=nullptr;
            Get<c::FontIcon>(L"CopyIcon").Glyph(L"\uE8C8");
            if (hovered) ShowHint(hovered); else HideHint();
        } else return false;
        return true;
    }
};

int Run(const View* views,size_t count,bool preview,bool light) try {
    if (!views || !count) return 20;
    auto manager=hosting::WindowsXamlManager::InitializeForCurrentThread();
    struct XamlScope {
        hosting::WindowsXamlManager& value;
        ~XamlScope() noexcept { try { value.Close(); } catch (...) {} }
    } lifetime{manager};
    WNDCLASSW cls{};
    cls.lpfnWndProc=WindowProc; cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpszClassName=ClassName; cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.hIcon=LoadIconW(cls.hInstance,MAKEINTRESOURCEW(IDI_CHATGPT));
    check_bool(RegisterClassW(&cls));
    struct Registration {
        HINSTANCE instance;
        ~Registration() { UnregisterClassW(ClassName,instance); }
    } registration{cls.hInstance};
    const int dpi=GetDpiForSystem();
    RECT area{}; check_bool(SystemParametersInfoW(SPI_GETWORKAREA,0,&area,0));
    const int width=(std::min)(static_cast<int>(area.right-area.left),MulDiv(580,dpi,96));
    const int height=(std::min)(static_cast<int>(area.bottom-area.top),MulDiv(440,dpi,96));
    Frame frame{nullptr,light};
    HWND window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP,ClassName,preview ? l10n::Text("notice.sample") : L"ChatGPT Launcher",
        WS_POPUP|WS_THICKFRAME|WS_MINIMIZEBOX|WS_SYSMENU|WS_CLIPCHILDREN,
        (area.left+area.right-width)/2,(area.top+area.bottom-height)/2,width,height,nullptr,nullptr,cls.hInstance,nullptr);
    if (!window) winrt::throw_last_error();
    struct Owner { HWND h; ~Owner(){ DestroyWindow(h); } } owner{window};
    const BOOL ownTransitions=TRUE;
    DwmSetWindowAttribute(window,DWMWA_TRANSITIONS_FORCEDISABLED,&ownTransitions,sizeof(ownTransitions));
    const DWORD round=DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&round,sizeof(round));
    const COLORREF border=DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(window,DWMWA_BORDER_COLOR,&border,sizeof(border));
    hosting::DesktopWindowXamlSource source;
    struct IslandScope {
        HWND hwnd;
        Frame& frame;
        hosting::DesktopWindowXamlSource& source;
        ~IslandScope() noexcept {
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
            try { if (frame.target) frame.target.Close(); } catch (...) {}
            try { source.Close(); } catch (...) {}
        }
    } island{window,frame,source};
    auto interop=source.as<IDesktopWindowXamlSourceNative2>();
    check_hresult(interop->AttachToWindow(window));
    check_hresult(interop->get_WindowHandle(&frame.island));
    SetWindowLongPtrW(frame.island,GWL_EXSTYLE,GetWindowLongPtrW(frame.island,GWL_EXSTYLE)|WS_EX_LAYERED);
    Display display(window,views,count,frame,preview);
    source.Content(display.root);
    frame.Attach(window,hosting::ElementCompositionPreview::GetElementVisual(display.root).Compositor());
    SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(&frame));
    frame.Fit(window);
    frame.Fade(0);
    display.ApplyTheme();
    ShowWindow(frame.island,SW_SHOWNOACTIVATE);
    display.Navigate(count>1 ? 0 : 1,true);
    display.Open(false);
    MSG msg{}; BOOL result{};
    while ((result=GetMessageW(&msg,nullptr,0,0))>0) {
        if (display.Handle(msg)) continue;
        BOOL handled=FALSE;
        check_hresult(interop->PreTranslateMessage(&msg,&handled));
        if (!handled) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return result<0 ? 50 : 0;
} catch (const winrt::hresult_error& e) {
    if (preview) try {
        const auto text=winrt::to_string(e.message());
        DWORD written=0;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE),text.data(),static_cast<DWORD>(text.size()),&written,nullptr);
    } catch (...) {}
    return e.code();
} catch (...) { return 70; }
}
int ShowExamples(const std::vector<View>& views) { return Run(views.data(),views.size(),true,false); }
int ShowDetails(const View& view,bool sample,bool light) {
    return Run(&view,1,sample,light);
}
} // namespace notice
