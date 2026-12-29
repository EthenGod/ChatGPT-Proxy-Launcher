// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <notificationactivationcallback.h>
#include <wrl.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>
#include "NativeMemory.h"
#include "NoticeView.h"
#include "NoticeLog.h"

namespace notice {
namespace {
namespace toasts = winrt::Windows::UI::Notifications;
namespace dom = winrt::Windows::Data::Xml::Dom;
using namespace Microsoft::WRL;
constexpr wchar_t AppId[] = L"Community.ChatGPTLauncher.Notifications";
constexpr wchar_t SummaryOnly[] = L"summary-v1";
constexpr wchar_t ClassId[] = L"{69EAC63E-1493-4A19-A54E-F71F85F2A39B}";

// Register only on a real notification, never at setup or successful launch.
// The activation command is fixed. Notification contents never become a command.
bool RegisterToast(DWORD* lastError=nullptr) {
    wchar_t path[MAX_PATH]{};
    const auto length = GetModuleFileNameW(nullptr, path, _countof(path));
    if (!length || length >= _countof(path) || path[1] != L':' || path[2] != L'\\') return false;
    // Every field except the module is fixed. Keep the frequent, already
    // registered case allocation-free, including the command comparison.
    wchar_t server[128], app[128], command[MAX_PATH+32];
    if (swprintf_s(server,L"Software\\Classes\\CLSID\\%s\\LocalServer32",ClassId)<0 ||
        swprintf_s(app,L"Software\\Classes\\AppUserModelId\\%s",AppId)<0 ||
        swprintf_s(command,L"\"%s\" --activate",path)<0) return false;
    const auto set = [lastError](PCWSTR key, PCWSTR name, PCWSTR value) {
        wchar_t existing[MAX_PATH+32];
        const auto size=static_cast<DWORD>((wcslen(value)+1)*sizeof(wchar_t));
        DWORD bytes=sizeof(existing);
        if (RegGetValueW(HKEY_CURRENT_USER,key,name,RRF_RT_REG_SZ,nullptr,existing,&bytes)==ERROR_SUCCESS &&
            bytes==size && bytes<=sizeof(existing) && !memcmp(existing,value,bytes)) return true;
        const auto status=RegSetKeyValueW(HKEY_CURRENT_USER,key,name,REG_SZ,value,size);
        if (lastError) *lastError=status;
        return status==ERROR_SUCCESS;
    };
    return set(server, nullptr, command)
        && set(app, L"CustomActivator", ClassId)
        && set(app, L"DisplayName", l10n::Text("common.launcher"));
}
dom::XmlDocument ToastXml(std::wstring_view payload, const View& view) {
    dom::XmlDocument xml;
    xml.LoadXml(L"<toast><visual><binding template=\"ToastGeneric\"><text/><text/></binding></visual></toast>");
    xml.DocumentElement().SetAttribute(L"launch",payload);
    const auto lines = xml.GetElementsByTagName(L"text");
    lines.Item(0).InnerText(view.title);
    if (payload == SummaryOnly && !view.rows.empty()) {
        const auto& row = view.rows.front();
        std::wstring text;
        if (!row.name.empty()) text.append(row.name).append(L"  ").append(row.problem).append(L"\n");
        text.append(row.cause).append(L" ").append(row.fix);
        if (!row.code.empty()) text += L"\n" + row.CodeLine();
        if (view.resultError) text.append(L"\n").append(l10n::Text("notice.output")).append(L" ").append(std::to_wstring(view.resultError));
        lines.Item(1).InnerText(text);
    } else lines.Item(1).InnerText(l10n::Text("notice.open"));
    return xml;
}
using journal::Event;
journal::Delivery SendToast(std::wstring_view payload,const View& view) noexcept try {
    DWORD registrationError=ERROR_BAD_PATHNAME;
    if (!RegisterToast(&registrationError)) return {Event::RegistrationFailed,registrationError};
    auto sender = toasts::ToastNotificationManager::CreateToastNotifier(AppId);
    const auto setting=sender.Setting();
    if (setting!=toasts::NotificationSetting::Enabled) return {Event::Disabled,static_cast<DWORD>(setting)};
    toasts::ToastNotification toast(ToastXml(payload,view));
    toast.ExpirationTime(winrt::clock::now() + std::chrono::hours(12));
    sender.Show(toast);
    return {Event::Accepted};
} catch (const winrt::hresult_error& e) { return {Event::SendFailed,static_cast<DWORD>(e.code().value)}; }
  catch (const std::bad_alloc&) { return {Event::SendFailed,ERROR_NOT_ENOUGH_MEMORY}; }
  catch (...) { return {Event::SendFailed,ERROR_GEN_FAILURE}; }

// One short-lived local COM server per click. No polling or resident tray icon.
struct Click final : RuntimeClass<RuntimeClassFlags<ClassicCom>, INotificationActivationCallback> {
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SRWLOCK lock=SRWLOCK_INIT;
    struct Guard {
        SRWLOCK& value;
        explicit Guard(SRWLOCK& v) noexcept : value(v) { AcquireSRWLockExclusive(&value); }
        ~Guard() { ReleaseSRWLockExclusive(&value); }
        Guard(const Guard&)=delete;
        Guard& operator=(const Guard&)=delete;
    };
    Report result;
    bool delivered = false, summaryOnly = false, consumed = false;
    ~Click() { if (ready) CloseHandle(ready); }
    bool Take(Report& report,bool& summary) noexcept {
        Guard guard(lock);
        if (!delivered || consumed) return false;
        consumed=true;
        report=std::move(result);
        summary=summaryOnly;
        return true;
    }
    HRESULT STDMETHODCALLTYPE Activate(PCWSTR app, PCWSTR arguments,
        const NOTIFICATION_USER_INPUT_DATA*, ULONG count) noexcept override {
        try {
            if (!ready || !app || wcscmp(app,AppId) || !arguments || count) return E_INVALIDARG;
            {
                Guard guard(lock);
                if (delivered) return E_INVALIDARG;
            }
            const size_t length=wcsnlen_s(arguments,Limit+1);
            if (length>Limit) return E_INVALIDARG;
            const std::wstring_view payload(arguments,length);
            const bool summary=payload==SummaryOnly;
            Report parsed;
            if (!summary && !Decode(payload,parsed)) return E_INVALIDARG;
            // Publish a complete result exactly once. Do not hold the lock during
            // parsing, COM calls or the wait on the apartment thread.
            Guard guard(lock);
            if (delivered) return E_INVALIDARG;
            result=std::move(parsed);
            summaryOnly=summary;
            delivered=true;
            if (!SetEvent(ready)) {
                delivered=summaryOnly=false;
                parsed=std::move(result); // Drop the rejected payload after releasing the lock.
                return E_FAIL;
            }
            return S_OK;
        } catch (...) { return E_OUTOFMEMORY; }
    }
};
struct Factory final : RuntimeClass<RuntimeClassFlags<ClassicCom>, IClassFactory> {
    ComPtr<Click> click = Make<Click>();
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** out) noexcept override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        return click ? click->QueryInterface(iid,out) : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
};
HRESULT Receive(Report& result, bool& summaryOnly) {
    auto factory = Make<Factory>();
    if (!factory || !factory->click || !factory->click->ready) return E_OUTOFMEMORY;
    CLSID cls{}; DWORD cookie = 0, index = 0;
    HRESULT status=CLSIDFromString(ClassId,&cls);
    if (FAILED(status)) return status;
    status=CoRegisterClassObject(cls,factory.Get(),CLSCTX_LOCAL_SERVER,REGCLS_SINGLEUSE,&cookie);
    if (FAILED(status)) return status;
    const HRESULT hr = CoWaitForMultipleHandles(COWAIT_DISPATCH_CALLS, 20000, 1, &factory->click->ready, &index);
    CoRevokeClassObject(cookie);
    if (FAILED(hr)) return hr;
    return factory->click->Take(result,summaryOnly) ? S_OK : E_UNEXPECTED;
}
bool LightTheme() noexcept {
    DWORD light = 0, size = sizeof(light);
    return RegGetValueW(HKEY_CURRENT_USER,l10n::PreferenceKey,L"LightTheme",RRF_RT_REG_DWORD,
        nullptr,&light,&size) == ERROR_SUCCESS && light == 1;
}
struct Runtime {
    Runtime() { winrt::init_apartment(winrt::apartment_type::single_threaded); }
    ~Runtime() { winrt::uninit_apartment(); }
    Runtime(const Runtime&)=delete;
    Runtime& operator=(const Runtime&)=delete;
};
}
// Tests substitute delivery and click callbacks without touching Windows notifications.
template<class Apartment=Runtime>
static int RunWith(int argc,PWSTR* argv,decltype(&SendToast) send,decltype(&Receive) receive) {
    if (argc < 2) return 20;
    const std::wstring_view mode = argv[1];
    if (mode==L"--log-on" || mode==L"--log-off") {
        if (argc!=2) return 20;
        return journal::Configure(mode==L"--log-on") ? 0 : 50;
    }
    if (mode==L"--record") {
        Report event;
        PayloadRows rows;
        if (argc!=3 || !DecodeSummary(argv[2],event,&rows)) return 20;
        return journal::Record(event,{},&rows) ? 0 : 50;
    }
    const bool sample = mode == L"--preview-chain" || mode == L"--preview-launch";
    const bool previewLight = sample && argc == 3 && !wcscmp(argv[2],L"--light");
    // Reject malformed commands before entering WinRT. Keep the apartment
    // alive through delivery, any fallback window and its final cleanup.
    std::optional<Apartment> apartment;
    Report report;
    if (sample) {
        if (argc > 2 && !previewLight) return 20;
        l10n::Select(L"zh-CN");
        const auto fixture = mode == L"--preview-chain"
            ? L"v1|3|0|3|Workspace Sync;timeout-running;ready-timeout;2;15000|Local Tools;failed;runtime-missing;1;18|Quick Notes;skipped-dependency;dependency-unavailable;0;0"
            : L"v1|0|1168|0";
        if (!Decode(fixture,report)) return 20;
        apartment.emplace();
    } else {
        if (mode == L"--activate" && (argc == 2 || (argc == 3 && !_wcsicmp(argv[2],L"-Embedding")))) {
            apartment.emplace();
            bool summaryOnly = false;
            const auto received=receive(report,summaryOnly);
            if (FAILED(received)) {
                journal::Diagnostic(Event::ActivationFailed,static_cast<DWORD>(received));
                return 50;
            }
            if (summaryOnly) return 0;
            l10n::Initialize();
        } else if (mode == L"--notify" && argc == 3) {
            const std::wstring_view payload=argv[2];
            PayloadRows rows;
            if (!DecodeSummary(payload,report,&rows)) {
                journal::Diagnostic(Event::InvalidPayload,ERROR_INVALID_DATA);
                return 20;
            }
            apartment.emplace();
            l10n::Initialize();
            View summary;
            summary.title=Title(report);
            const auto delivery=send(payload,summary);
            // Dispatch the notification before optional disk I/O. Activation,
            // fallback summaries and previews never repeat the original failure.
            // The fallback view may run out of memory while copying private
            // strings. Log the redacted failure before allocating that view.
            journal::Record(report,delivery,&rows);
            if (delivery.Sent()) return 0;
            if (report.total) report.items=rows.Details();
        } else return 20;
    }
    const auto view = Present(std::move(report));
    const int status = ShowDetails(view,sample,sample ? previewLight : LightTheme());
    // A failed click may still use the working notification channel. Never loop on the summary.
    if (status && !sample) {
        journal::Diagnostic(Event::DetailsFailed,static_cast<DWORD>(status));
        if (mode==L"--activate") {
            const auto fallback=send(SummaryOnly,view);
            if (!fallback.Sent()) journal::Diagnostic(Event::SummaryFailed,fallback.error);
        }
    }
    return status;
}
int Run(int argc,PWSTR* argv) { return RunWith(argc,argv,SendToast,Receive); }
} // namespace notice

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) try {
    int argc = 0;
    native::LocalPtr<LPWSTR> argv(CommandLineToArgvW(GetCommandLineW(),&argc));
    if (!argv) return 20;
    const auto mode=argc>=2 ? std::wstring_view(argv.get()[1]) : std::wstring_view{};
    if (mode==L"--log-on" || mode==L"--log-off" || mode==L"--record")
        return notice::Run(argc,argv.get());
    const auto failed=[mode](DWORD code) {
        if (mode==L"--notify" || mode==L"--activate")
            notice::journal::Diagnostic(notice::journal::Event::InitializationFailed,code);
    };
    try {
        return notice::Run(argc,argv.get());
    } catch (const winrt::hresult_error& e) {
        failed(static_cast<DWORD>(e.code().value));
        return e.code();
    } catch (const std::bad_alloc&) { failed(ERROR_NOT_ENOUGH_MEMORY); return 70; }
      catch (...) { failed(ERROR_GEN_FAILURE); return 70; }
} catch (...) { return 70; }
