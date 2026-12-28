// SPDX-License-Identifier: GPL-3.0-only
#include "../src/StartupIntegration.h"
#include "../src/SetupCommandLine.h"
#include "../src/ProxyDetection.h"
#include "../src/CodexClose.h"
#include <stdio.h>
#include <chrono>
#include <shellapi.h>
#include <uxtheme.h>
#include <atomic>
#include <psapi.h>
static std::atomic<bool> dropCompletionMessages{false};
static bool failWorkerTimer = false;
static HANDLE proxyGate = nullptr, proxyEntered = nullptr, saveGate = nullptr, saveEntered = nullptr;
static BOOL WINAPI TestPostMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (dropCompletionMessages && (message == WM_APP + 1 || message == WM_APP + 3 || message == WM_APP + 4)) {
        SetLastError(ERROR_NOT_ENOUGH_QUOTA); return FALSE;
    }
    return PostMessageW(window, message, wparam, lparam);
}
static UINT_PTR WINAPI TestSetTimer(HWND window, UINT_PTR id, UINT elapsed, TIMERPROC callback) {
    if (failWorkerTimer && (id == 2 || id == 3)) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    return SetTimer(window, id, elapsed, callback);
}
static bool trackPaintBuffer = false;
static RECT paintBufferBounds{};
static HPAINTBUFFER WINAPI TestPaintBuffer(HDC target, const RECT* bounds, BP_BUFFERFORMAT format,
    BP_PAINTPARAMS* parameters, HDC* output) {
    if (trackPaintBuffer) paintBufferBounds = *bounds;
    return BeginBufferedPaint(target, bounds, format, parameters, output);
}
static unsigned disableCalls = 0, settingsCalls = 0, reminderCalls = 0;
static unsigned folderCalls = 0;
static bool openFolderSucceeds = true, folderRequestValid = false;
static std::wstring lastDialog, lastFolder;
static bool settingsAfterReminder = false;
static DWORD settingsError = 0;
static setup::ProxyDetection proxyResult;
static std::atomic<unsigned> proxyCalls{0};
static unsigned codexCloseCalls = 0;
static setup::ChatGPTCloseResult closeResult = setup::ChatGPTCloseResult::Closed;
static std::wstring envFileForClose;
static bool envSavedBeforeClose = true;
static DWORD storedLightTheme = 0;
static LSTATUS themeReadResult = ERROR_FILE_NOT_FOUND, themeWriteResult = ERROR_SUCCESS;
static unsigned themeWrites = 0;
static bool themePathValid = true;
static std::wstring storedLanguage;
static LSTATUS languageWriteResult = ERROR_SUCCESS;
static unsigned languageMenuCalls = 0;
static BOOL WINAPI TestShowWindow(HWND window, int show) {
    wchar_t name[64]{}; GetClassNameW(window, name, _countof(name));
    // Exercise real native controls without displaying test popups over the user's desktop.
    if (!wcscmp(name, L"ChatGPTSetupLanguagePopup")) { ++languageMenuCalls; return TRUE; }
    return ShowWindow(window, show);
}
static BOOL WINAPI TestSetForegroundWindow(HWND) { return TRUE; }
static DWORD storedCodexEnv = 1;
static LSTATUS envReadResult = ERROR_FILE_NOT_FOUND, envWriteResult = ERROR_SUCCESS;
static LSTATUS WINAPI TestThemeRead(HKEY key, LPCWSTR path, LPCWSTR name, DWORD, LPDWORD, PVOID data, LPDWORD size) {
    if (name && !wcscmp(name, L"NoticeFailureLog")) return ERROR_FILE_NOT_FOUND;
    if (name && !wcscmp(name, L"ConfigureCodexEnv")) {
        themePathValid = themePathValid && key == HKEY_CURRENT_USER && path && !wcscmp(path, L"Software\\Community\\ChatGPTLauncherSetup");
        if (envReadResult != ERROR_SUCCESS) return envReadResult;
        if (*size < sizeof(DWORD)) return ERROR_MORE_DATA;
        *static_cast<DWORD*>(data) = storedCodexEnv; *size = sizeof(DWORD); return ERROR_SUCCESS;
    }
    themePathValid = themePathValid && key == HKEY_CURRENT_USER && path && name
        && !wcscmp(path, L"Software\\Community\\ChatGPTLauncherSetup") && !wcscmp(name, L"LightTheme");
    if (themeReadResult != ERROR_SUCCESS) return themeReadResult;
    if (*size < sizeof(DWORD)) return ERROR_MORE_DATA;
    *static_cast<DWORD*>(data) = storedLightTheme; *size = sizeof(DWORD); return ERROR_SUCCESS;
}
static LSTATUS WINAPI TestThemeWrite(HKEY key, LPCWSTR path, LPCWSTR name, DWORD type, LPCVOID data, DWORD size) {
    if (name && !wcscmp(name, L"Language")) {
        if (key != HKEY_CURRENT_USER || !path || wcscmp(path, L"Software\\Community\\ChatGPTLauncherSetup")
            || type != REG_SZ || size < sizeof(wchar_t)) return ERROR_INVALID_DATA;
        if (languageWriteResult != ERROR_SUCCESS) return languageWriteResult;
        storedLanguage = static_cast<PCWSTR>(data); return ERROR_SUCCESS;
    }
    if (name && !wcscmp(name, L"ConfigureCodexEnv")) {
        themePathValid = themePathValid && key == HKEY_CURRENT_USER && path && !wcscmp(path, L"Software\\Community\\ChatGPTLauncherSetup");
        if (type != REG_DWORD || size != sizeof(DWORD)) return ERROR_INVALID_DATA;
        if (envWriteResult != ERROR_SUCCESS) return envWriteResult;
        storedCodexEnv = *static_cast<const DWORD*>(data); envReadResult = ERROR_SUCCESS; return ERROR_SUCCESS;
    }
    ++themeWrites;
    themePathValid = themePathValid && key == HKEY_CURRENT_USER && path && name && type == REG_DWORD && size == sizeof(DWORD)
        && !wcscmp(path, L"Software\\Community\\ChatGPTLauncherSetup") && !wcscmp(name, L"LightTheme");
    if (themeWriteResult != ERROR_SUCCESS) return themeWriteResult;
    storedLightTheme = *static_cast<const DWORD*>(data); themeReadResult = ERROR_SUCCESS; return ERROR_SUCCESS;
}
namespace setup {
// This window uses test paths and a bare launcher. The bridge fixture covers actual registration.
static bool TestProvisionUpdate(const Paths&, const Options*) noexcept { return true; }
ChatGPTCloseResult TryCloseChatGPT() {
    ++codexCloseCalls;
    if (saveGate) { SetEvent(saveEntered); WaitForSingleObject(saveGate, 5000); }
    envSavedBeforeClose = envSavedBeforeClose && GetFileAttributesW(envFileForClose.c_str()) != INVALID_FILE_ATTRIBUTES;
    return closeResult;
}
ProxyDetection DetectProxyPort(const std::wstring&, const std::wstring&) {
    if (proxyGate) { SetEvent(proxyEntered); WaitForSingleObject(proxyGate, 5000); }
    ++proxyCalls; Sleep(20); return proxyResult;
}
StartupReport TryDisableOfficialStartup() { ++disableCalls; return {0, 0, 0, true}; }
Result OpenStartupSettings(HWND) {
    ++settingsCalls; settingsAfterReminder = lastDialog.find(L"不需要再次部署") != std::wstring::npos;
    return {settingsError, settingsError ? L"Settings unavailable" : L""};
}
std::wstring StartupReport::Message() const { return L"Test reminder"; }
}
static int WINAPI TestMessageBox(HWND, LPCWSTR message, LPCWSTR, UINT style) {
    ++reminderCalls; lastDialog = message;
    if (style==(MB_YESNOCANCEL | MB_DEFBUTTON2)) return IDNO; // Decline journal access.
    return IDOK;
}
static BOOL WINAPI TestShellExecute(SHELLEXECUTEINFOW* info) {
    ++folderCalls; lastFolder = info->lpFile;
    folderRequestValid = info->lpVerb && !wcscmp(info->lpVerb, L"open") && !info->lpParameters
        && (info->fMask & SEE_MASK_FLAG_NO_UI) && lastDialog.find(lastFolder) != std::wstring::npos;
    if (!openFolderSucceeds) SetLastError(ERROR_ACCESS_DENIED);
    return openFolderSucceeds;
}
static BOOL popupSelection = 0;
static BOOL WINAPI TestFallbackMenu(HMENU menu, UINT, int, int, int, HWND, const RECT*) {
    return GetMenuItemCount(menu) == 3 ? popupSelection : 0;
}
#include "../src/UpdateRuntime.h"
static HANDLE updateGate = nullptr, updateEntered = nullptr;
static bool updateTimedOut = false, updateCancelled = false, throwInQuery = false;
static std::atomic<unsigned> queries{0};
namespace updates {
static Json TestUpdateQuery(const Json& request, const std::atomic<bool>* stop) {
    ++queries;
    if (updateGate) {
        SetEvent(updateEntered);
        updateTimedOut = WaitForSingleObject(updateGate, 3000) != WAIT_OBJECT_0;
    }
    if (stop->load()) { updateCancelled = true; return {}; }
    if (throwInQuery) throw std::bad_alloc();
    auto result = Json::Object();
    result[L"status"] = Json(L"important");
    const bool manual = request.At(L"manual").Bool();
    result[L"preview"] = Json(!request.Has(L"preview") || request.At(L"preview").Bool());
    result[L"tag"] = Json(manual ? L"v9.9.9" : L"v9.9.8");
    return result;
}
}
#define TrackPopupMenu TestFallbackMenu
#define MessageBoxW TestMessageBox
#define ShellExecuteExW TestShellExecute
#define RegGetValueW TestThemeRead
#define RegSetKeyValueW TestThemeWrite
#define BeginBufferedPaint TestPaintBuffer
#define PostMessageW TestPostMessage
#define SetTimer TestSetTimer
#define wWinMain SetupEntryForTest
#define ShowWindow TestShowWindow
#define SetForegroundWindow TestSetForegroundWindow
#include "../src/SetupUiServices.cpp"
#define ProvisionUpdate TestProvisionUpdate
#define Query TestUpdateQuery
#include "../src/ChatGPTLauncherSetup.cpp"
#undef Query
#undef ProvisionUpdate
#undef TrackPopupMenu
#undef wWinMain
#undef ShowWindow
#undef SetForegroundWindow
#undef MessageBoxW
#undef ShellExecuteExW
#undef RegGetValueW
#undef RegSetKeyValueW
#undef BeginBufferedPaint
#undef PostMessageW
#undef SetTimer
#include "../work/LocalizationData.h"

#define REQUIRE(condition) do { if (!(condition)) { printf("FAIL line %d: %s\n", __LINE__, #condition); return 20; } } while (0)
static int TestUpdateCompletion(App& app) {
    // Keep both handles alive until the update finishes, even if a check fails.
    automation::Handle gate(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    automation::Handle entered(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    REQUIRE(gate && entered);
    const auto drain = [&] {
        MSG m{};
        const auto end = GetTickCount64() + 3000;
        while (app.updateWorker.joinable() && GetTickCount64() < end) {
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
            if (app.updateWorker.joinable()) MsgWaitForMultipleObjectsEx(0, nullptr, 100, QS_ALLINPUT, 0);
        }
        return !app.updateWorker.joinable();
    };
    dropCompletionMessages = true;
    app.CheckUpdates(true, 1);
    REQUIRE(drain());
    dropCompletionMessages = false;
    REQUIRE(queries == 1 && app.updateInfo.At(L"tag").text == L"v9.9.9");
    REQUIRE(!KillTimer(app.window, UpdateTimer));
    const auto previous = app.layoutPasses;
    SendMessageW(app.window, CheckedMessage, 0, 0);
    REQUIRE(app.layoutPasses == previous && app.updateInfo.At(L"tag").text == L"v9.9.9");
    updateGate = gate.value; updateEntered = entered.value;
    app.CheckUpdates(false);
    const bool started = WaitForSingleObject(updateEntered, 3000) == WAIT_OBJECT_0;
    // A delayed notification from the first check must not wait for the new one.
    SendMessageW(app.window, CheckedMessage, 0, 0);
    const bool running = app.updateWorker.joinable();
    SetEvent(updateGate);
    const bool finished = drain();
    if (!finished) app.StopWorkers();
    updateGate = updateEntered = nullptr;
    REQUIRE(started && running && finished && !updateTimedOut && queries == 2);
    REQUIRE(!KillTimer(app.window, UpdateTimer) && app.updateInfo.At(L"tag").text == L"v9.9.8");
    failWorkerTimer = true;
    app.CheckUpdates(true, 1);
    failWorkerTimer = false;
    REQUIRE(!app.updateWorker.joinable() && queries == 2);
    REQUIRE(app.updateInfo.At(L"status").text == L"failed" && !app.updateInfo.Has(L"tag"));
    REQUIRE(app.updateInfo.At(L"preview").Bool() && app.Text(UpdateButton) == l10n::Text("ui.update.check"));
    app.CheckUpdates(true);
    REQUIRE(drain() && app.updateInfo.At(L"tag").text == L"v9.9.9");
    throwInQuery = true;
    app.CheckUpdates(true);
    REQUIRE(drain() && !app.updateInfo.Has(L"tag") && app.updateInfo.At(L"status").text == L"failed");
    throwInQuery = false;
    app.updateInfo = {};
    app.UpdateButtonText();
    return 0;
}
struct ButtonPaintProbe { unsigned paints = 0, captions = 0; };
static LRESULT CALLBACK ProbeButton(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR reference) {
    auto& probe = *reinterpret_cast<ButtonPaintProbe*>(reference);
    if (message == WM_PAINT) ++probe.paints;
    if (message == WM_SETTEXT) ++probe.captions;
    return DefSubclassProc(window, message, wparam, lparam);
}
static bool HasScheduledPaint(HWND button, const ButtonPaintProbe& probe, unsigned previous) {
    return probe.paints > previous || GetUpdateRect(button, nullptr, FALSE);
}
static bool ButtonFillMatches(App& app) {
    const HWND button = app.Get(ApplyButton);
    RECT rect{}; GetClientRect(button, &rect);
    HDC screen = GetDC(button), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, rect.right, rect.bottom);
    HGDIOBJ old = SelectObject(dc, bitmap);
    PatBlt(dc, 0, 0, rect.right, rect.bottom, WHITENESS);
    SendMessageW(button, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
    const COLORREF actual = GetPixel(dc, app.S(10), rect.bottom / 2);
    const bool pressed = (SendMessageW(button, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
    const COLORREF expected = !IsWindowEnabled(button) ? app.FieldColor()
        : pressed ? app.colors.primaryHover : app.colors.primary;
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(button, screen);
    return actual == expected;
}
static bool SegmentFillMatches(App& app, int id) {
    HWND control = app.Get(id);
    RECT rect{}; GetClientRect(control, &rect);
    HDC screen = GetDC(control), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, rect.right, rect.bottom);
    HGDIOBJ old = SelectObject(dc, bitmap);
    SendMessageW(control, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
    const COLORREF fill = GetPixel(dc, app.S(8), rect.bottom / 2);
    const COLORREF corner = GetPixel(dc, 0, 0);
    const COLORREF expected = app.Checked(id) && IsWindowEnabled(control)
        ? app.contrast ? app.colors.selected : app.dark ? app.colors.hover : app.colors.surface : app.FieldColor();
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(control, screen);
    return fill == expected && corner == app.FieldColor();
}
static std::vector<DWORD> ControlPixels(HWND control, bool nativePaint = false) {
    RECT rect{}; GetClientRect(control, &rect);
    BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = rect.right; info.bmiHeader.biHeight = -rect.bottom;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(control), dc = CreateCompatibleDC(screen); DWORD* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    std::vector<DWORD> result;
    if (dc && bitmap) {
        const auto old = SelectObject(dc, bitmap);
        PatBlt(dc, 0, 0, rect.right, rect.bottom, WHITENESS);
        bool painted = true;
        if (nativePaint) {
            DWORD_PTR context = 0;
            painted = GetWindowSubclass(control, StyledControl, 1, &context) && RemoveWindowSubclass(control, StyledControl, 1);
            if (painted) {
                SendMessageW(control, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
                painted = SetWindowSubclass(control, StyledControl, 1, context) != FALSE;
            }
        } else SendMessageW(control, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        GdiFlush();
        if (painted) result.assign(pixels, pixels + static_cast<size_t>(rect.right) * rect.bottom);
        for (auto& color : result) color &= 0xffffff; // GDI alpha is not part of the displayed color.
        SelectObject(dc, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    ReleaseDC(control, screen);
    return result;
}
static bool SwitchFocusMatches(App& app, int id) {
    HWND control = app.Get(id);
    SendMessageW(app.window, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    SetFocus(app.body);
    const auto idle = ControlPixels(control);
    SetFocus(control);
    const auto pointer = ControlPixels(control);
    if (idle.empty() || pointer != idle) { printf("Switch %d: pointer pixels differ (DPI %u, state %lld)\n", id, app.dpi, SendMessageW(control, WM_QUERYUISTATE, 0, 0)); return false; }
    SendMessageW(app.window, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
    const auto keyboard = ControlPixels(control);
    if (keyboard.size() != idle.size() || keyboard == idle) { printf("Switch %d: keyboard ring absent (DPI %u)\n", id, app.dpi); return false; }
    RECT rect{}; GetClientRect(control, &rect);
    // Keyboard focus belongs to the switch, not a rectangular border around the label.
    for (int y = 0; y < rect.bottom; ++y) for (int x = 0; x < rect.right - app.S(60); ++x) {
        const auto pixel = static_cast<size_t>(y) * rect.right + x;
        if (keyboard[pixel] != idle[pixel]) { printf("Switch %d: label pixels differ at %d,%d\n", id, x, y); return false; }
    }
    // Exercise native synchronous painting too, bypassing our WM_PAINT/WM_PRINTCLIENT subclass.
    const bool nativeMatches = ControlPixels(control, true) == keyboard;
    if (!nativeMatches) printf("Switch %d: native paint differs (DPI %u)\n", id, app.dpi);
    return nativeMatches;
}
static LRESULT CALLBACK ProbeOwnerDraw(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR reference) {
    if (message == WM_DRAWITEM) ++*reinterpret_cast<unsigned*>(reference);
    return DefSubclassProc(window, message, wparam, lparam);
}
static bool FooterAligned(App& app) {
    RECT root{}, body{}, status{}, advanced{}, apply{}, close{};
    GetClientRect(app.window, &root); GetClientRect(app.body, &body);
    auto bounds = [&](int id, RECT& rect) { GetWindowRect(app.Get(id), &rect); MapWindowPoints(nullptr, app.window, reinterpret_cast<POINT*>(&rect), 2); };
    bounds(Footer, status); bounds(Advanced, advanced); bounds(ApplyButton, apply); bounds(CloseButton, close);
    return abs((status.top + status.bottom) - (body.bottom + advanced.top)) <= 1 && root.bottom - apply.bottom == app.S(16)
        && advanced.left == status.left && advanced.left == app.S(32) && root.right - apply.right == app.S(32)
        && advanced.top == close.top && close.top == apply.top && apply.bottom - apply.top == app.S(40);
}
static bool SaveBitmap(HBITMAP bitmap, PCWSTR filename) {
    CLSID png{};
    UINT count = 0, bytes = 0;
    Gdiplus::GetImageEncodersSize(&count, &bytes);
    std::vector<BYTE> buffer(bytes);
    auto codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
    Gdiplus::GetImageEncoders(count, bytes, codecs);
    for (UINT i = 0; i < count; ++i) if (!wcscmp(codecs[i].MimeType, L"image/png")) png = codecs[i].Clsid;
    Gdiplus::Bitmap image(bitmap, nullptr);
    return image.Save(filename, &png) == Gdiplus::Ok;
}
static bool Capture(App& app, PCWSTR filename) {
    RECT r{}; GetClientRect(app.window, &r);
    HDC screen = GetDC(app.window), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, r.right, r.bottom);
    HGDIOBJ old = SelectObject(dc, bitmap);
    app.DrawSurface(app.window, dc);
    RECT bodyRect{}; GetClientRect(app.body, &bodyRect);
    int state = SaveDC(dc); IntersectClipRect(dc, 0, 0, bodyRect.right, bodyRect.bottom);
    app.DrawSurface(app.body, dc); RestoreDC(dc, state);
    for (const auto& item : app.controls) {
        if (!(GetWindowLongPtrW(item.window, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT itemRect{}; GetWindowRect(item.window, &itemRect);
        MapWindowPoints(nullptr, app.window, reinterpret_cast<POINT*>(&itemRect), 2);
        state = SaveDC(dc);
        if (GetParent(item.window) == app.body) IntersectClipRect(dc, 0, 0, bodyRect.right, bodyRect.bottom);
        IntersectClipRect(dc, itemRect.left, itemRect.top, itemRect.right, itemRect.bottom);
        SetViewportOrgEx(dc, itemRect.left, itemRect.top, nullptr);
        SendMessageW(item.window, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
        RestoreDC(dc, state);
    }
    SelectObject(dc, old);
    const bool saved = SaveBitmap(bitmap, filename);
    DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(app.window, screen);
    return saved;
}
static bool CheckLanguageMenu(App& app, PCWSTR filename = nullptr) {
    std::vector<MEASUREITEMSTRUCT> sizes;
    const int inset = app.S(LanguageMenuPadding);
    int width = 0, height = inset * 2; bool fits = true;
    HDC screen = GetDC(app.window), dc = CreateCompatibleDC(screen);
    for (size_t i = 0; i <= l10n::Count(); ++i) {
        MEASUREITEMSTRUCT size{}; size.itemData = i; app.MeasureLanguageItem(size);
        HFONT font = app.LanguageMenuFont(i); const auto old = SelectObject(dc, font ? font : app.fonts[0]);
        SIZE text{}; const auto caption = LanguageMenuText(i);
        GetTextExtentPoint32W(dc, caption, static_cast<int>(wcslen(caption)), &text);
        SelectObject(dc, old); if (font) DeleteObject(font);
        fits = fits && text.cx <= static_cast<int>(size.itemWidth) - inset * 2 - app.S(42)
            && text.cy <= static_cast<int>(size.itemHeight) - app.S(i ? 4 : 12);
        width = std::max(width, static_cast<int>(size.itemWidth)); height += size.itemHeight; sizes.push_back(size);
    }
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height); const auto oldBitmap = SelectObject(dc, bitmap);
    RECT frame{0, 0, width, height}; app.DrawLanguageMenu(dc, frame);
    int y = inset;
    for (const auto& size : sizes) {
        DRAWITEMSTRUCT item{}; item.itemData = size.itemData; item.hDC = dc;
        item.rcItem = {inset, y, width - inset, y + static_cast<LONG>(size.itemHeight)}; item.itemState = size.itemData == 0 ? ODS_SELECTED : 0;
        app.DrawLanguageItem(item);
        fits = fits && GetPixel(dc, app.S(3), y + app.S(10)) == app.colors.surface;
        if (LanguageMenuSelected(size.itemData))
            fits = fits && GetPixel(dc, width - inset - app.S(4), y + app.S(20)) == app.colors.selected;
        y += size.itemHeight;
    }
    SelectObject(dc, oldBitmap);
    if (filename) fits = SaveBitmap(bitmap, filename) && fits;
    DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(app.window, screen);
    return fits;
}
static bool PartialSurfaceMatches(App& app, HWND target) {
    RECT rect{}; GetClientRect(target, &rect);
    BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = rect.right; info.bmiHeader.biHeight = -rect.bottom;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(target), dc[2]{};
    HBITMAP bitmap[2]{}; HGDIOBJ previous[2]{}; DWORD* pixels[2]{};
    bool matches = screen != nullptr && rect.right > 0 && rect.bottom > 0;
    for (int i = 0; matches && i < 2; ++i) {
        dc[i] = CreateCompatibleDC(screen);
        bitmap[i] = CreateDIBSection(screen, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels[i]), nullptr, 0);
        if (!dc[i] || !bitmap[i]) { matches = false; break; }
        previous[i] = SelectObject(dc[i], bitmap[i]);
        PatBlt(dc[i], 0, 0, rect.right, rect.bottom, WHITENESS);
    }
    if (matches) {
        app.DrawSurface(target, dc[0]);
        // Tile boundaries deliberately cross card corners, input outlines and the footer.
        for (LONG y = 0; matches && y < rect.bottom; y += 137) {
            for (LONG x = 0; matches && x < rect.right; x += 173) {
                const RECT part{x, y, (std::min)(x + 173, rect.right), (std::min)(y + 137, rect.bottom)};
                HDC buffered = nullptr;
                HPAINTBUFFER paint = BeginBufferedPaint(dc[1], &part, BPBF_COMPATIBLEBITMAP, nullptr, &buffered);
                if (!paint) { matches = false; break; }
                app.DrawSurface(target, buffered);
                matches = SUCCEEDED(EndBufferedPaint(paint, TRUE));
            }
        }
        GdiFlush();
        const size_t count = static_cast<size_t>(rect.right) * rect.bottom;
        for (size_t i = 0; matches && i < count; ++i)
            matches = (pixels[0][i] & 0xffffff) == (pixels[1][i] & 0xffffff);
    }
    for (int i = 0; i < 2; ++i) {
        if (previous[i]) SelectObject(dc[i], previous[i]);
        if (bitmap[i]) DeleteObject(bitmap[i]);
        if (dc[i]) DeleteDC(dc[i]);
    }
    if (screen) ReleaseDC(target, screen);
    return matches;
}
static bool LabelsFit(App& app) {
    for (const auto& item : app.controls) {
        if (!IsWindowVisible(item.window) || IsField(item.id) || item.id == Footer ||
            item.id == ThemeToggle || item.id == ProjectButton || item.id == ReportButton || IsHelp(item.id)) continue;
        RECT bounds{}; GetClientRect(item.window, &bounds);
        HDC dc = GetDC(item.window);
        HGDIOBJ old = SelectObject(dc, app.fonts[item.font]);
        const auto caption = app.Text(item.id);
        SIZE measured{};
        GetTextExtentPoint32W(dc, caption.c_str(), static_cast<int>(caption.size()), &measured);
        SelectObject(dc, old); ReleaseDC(item.window, dc);
        if (item.id == State) {
            if (app.S(app.CaptionHeight(State, item.font, MulDiv(bounds.right, 96, app.dpi))) > bounds.bottom) return false;
            continue;
        }
        const int allowance = IsSwitch(item.id) ? app.S(64) : item.id == Advanced ? app.S(36) : item.id == LanguageButton ? app.S(40) : 0;
        if (measured.cx > bounds.right - allowance || measured.cy > bounds.bottom) return false;
    }
    return true;
}
static bool WaitForSave(App& app) {
    const ULONGLONG until = GetTickCount64() + 10000;
    while (app.busy && GetTickCount64() < until) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        if (app.busy) MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, 0);
    }
    return !app.busy;
}
static bool WrappedTextFits(HWND control, HFONT font, const std::wstring& text) {
    RECT bounds{}; GetClientRect(control, &bounds); RECT measured = bounds;
    HDC dc = GetDC(control); const auto old = SelectObject(dc, font);
    DrawTextW(dc, text.c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old); ReleaseDC(control, dc);
    return measured.bottom <= bounds.bottom;
}
static bool StatusAndPlaceholderFit(App& app) {
    const auto previous = app.Text(Footer); bool fits = true; unsigned failures = 0;
    for (const auto key : l10n::data::Keys) {
        const std::string_view name(key);
        if (name.rfind("setup.status.", 0) && name.rfind("setup.quit.", 0) && name.rfind("proxy.", 0)
            && name.rfind("error.proxy.", 0) && name.rfind("error.arguments.", 0) && name.rfind("error.directory.", 0)) continue;
        const auto text = l10n::Format(key, {{"source", L"Clash for Windows"}});
        app.Set(Footer, text);
        if (!WrappedTextFits(app.Get(Footer), app.fonts[4], text)) {
            if (failures++ < 4) printf("Clipped footer: %ls %u DPI %s\n", l10n::Current().tag, app.dpi, key); fits = false;
        }
    }
    for (const auto key : {"setup.quit.closed", "setup.quit.absent", "setup.quit.manual"}) {
        const std::wstring text = std::wstring(l10n::Text(key)) + l10n::Text("setup.status.envunsaved");
        app.Set(Footer, text);
        if (!WrappedTextFits(app.Get(Footer), app.fonts[4], text)) {
            printf("Clipped combined status: %ls %u DPI %s\n", l10n::Current().tag, app.dpi, key); fits = false;
        }
    }
    app.Set(Footer, previous);
    for (const auto id : {Port, Bypass}) {
        wchar_t cue[256]{}; SendMessageW(app.Get(id), EM_GETCUEBANNER, reinterpret_cast<WPARAM>(cue), _countof(cue));
        HDC dc = GetDC(app.Get(id)); const auto old = SelectObject(dc, app.fonts[5]); SIZE measured{};
        GetTextExtentPoint32W(dc, cue, static_cast<int>(wcslen(cue)), &measured);
        SelectObject(dc, old); ReleaseDC(app.Get(id), dc);
        RECT field{}; GetClientRect(app.Get(id), &field);
        const LRESULT margins = SendMessageW(app.Get(id), EM_GETMARGINS, 0, 0);
        if (measured.cx > field.right - LOWORD(margins) - HIWORD(margins)) {
            printf("Clipped placeholder: %ls %u DPI control %d, text %ld px, client %ld px, margins %u + %u px\n",
                l10n::Current().tag, app.dpi, id, measured.cx, field.right,
                static_cast<unsigned>(LOWORD(margins)), static_cast<unsigned>(HIWORD(margins))); fits = false;
        }
    }
    return fits;
}
static int LanguageTests(App& app, PCWSTR folder) {
    const auto originalDpi = app.dpi;
    app.Check(Proxy, true); app.Check(CodexEnv, true); app.Set(Port, L"12345");
    app.Set(Bypass, L"*.example.test");
    app.Set(Extra, L"--label=\"中文 日本語 spaces\""); app.Refresh(true);
    const auto arguments = app.Text(Preview), directory = app.Text(Directory);
    const auto revision = app.editRevision;
    for (size_t i = 0; i < l10n::Count(); ++i) {
        // Both native Space and dialog Enter must reach the same menu command.
        SetFocus(app.Get(LanguageButton));
        SendMessageW(app.Get(LanguageButton), WM_KEYDOWN, VK_SPACE, 0);
        SendMessageW(app.Get(LanguageButton), WM_KEYUP, VK_SPACE, 0);
        REQUIRE(app.languagePopup);
        HWND list = GetDlgItem(app.languagePopup, LanguageMenuBase);
        REQUIRE(SendMessageW(list, LB_GETCOUNT, 0, 0) == static_cast<LRESULT>(l10n::Count() + 1));
        SendMessageW(list, LB_SETCURSEL, i + 1, 0);
        MSG commit{}; commit.hwnd = list; commit.message = WM_KEYDOWN; commit.wParam = VK_RETURN;
        REQUIRE(app.LanguageMenuMessage(commit) && !app.languagePopup);
        REQUIRE(storedLanguage == l10n::At(i).tag && !l10n::FollowsSystem() && LanguageMenuSelected(i + 1));
        REQUIRE(app.dirty && app.editRevision == revision && app.Text(Preview) == arguments && app.Text(Directory) == directory);
        REQUIRE(app.Text(Startup) == l10n::Text("setup.option.startup") && app.Text(LanguageButton) == l10n::Current().name);
        REQUIRE(app.Text(CodexEnv) == l10n::Text("setup.option.codex") && app.Text(CloudCodex) == l10n::Text("setup.option.cloudcodex"));
        REQUIRE(app.Text(SetupVersion) == l10n::Format("setup.compatibility.version", {{"version", L"" APP_RELEASE_VERSION}}));
        wchar_t tipText[4096]{}; TOOLINFOW tip{TTTOOLINFOW_V2_SIZE}; tip.hwnd = app.body;
        for (int id : {CodexEnvHelp, CloudCodexHelp, ProjectButton, ReportButton}) {
            tip.uId = reinterpret_cast<UINT_PTR>(app.Get(id)); tip.lpszText = tipText;
            SendMessageW(app.tooltip, TTM_GETTEXTW, _countof(tipText), reinterpret_cast<LPARAM>(&tip));
            REQUIRE(!wcscmp(tipText, HelpText(id)));
        }
        const auto cloudHelp = app.Get(CloudCodexHelp);
        REQUIRE(app.Text(CloudCodexHelp) == l10n::Text("setup.help.cloudcodex"));
        REQUIRE(!IsWindowEnabled(app.Get(CloudCodex)) && IsWindowEnabled(cloudHelp));
        const auto dialogs = reminderCalls;
        SetFocus(cloudHelp);
        SendMessageW(cloudHelp, WM_KEYDOWN, VK_SPACE, 0);
        SendMessageW(cloudHelp, WM_KEYUP, VK_SPACE, 0);
        REQUIRE(reminderCalls == dialogs + 1 && lastDialog == l10n::Text("help.cloudcodex"));
        REQUIRE(lastDialog.find(L"Node") != lastDialog.npos && lastDialog.find(L"Punycode") != lastDialog.npos);
        SendMessageW(cloudHelp, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(app.S(12), app.S(12)));
        SendMessageW(cloudHelp, WM_LBUTTONUP, 0, MAKELPARAM(app.S(12), app.S(12)));
        REQUIRE(reminderCalls == dialogs + 2 && app.editRevision == revision);
        const auto heart = app.Get(ProjectButton);
        REQUIRE(app.Text(ProjectButton) == l10n::Text("setup.project.hint"));
        REQUIRE(GetNextDlgTabItem(app.window, heart, FALSE) == app.Get(ReportButton));
        REQUIRE(GetNextDlgTabItem(app.window, app.Get(ReportButton), FALSE) == app.Get(LanguageButton));
        REQUIRE(GetNextDlgTabItem(app.window, app.Get(LanguageButton), FALSE) == app.Get(ThemeToggle));
        const auto opened = folderCalls;
        openFolderSucceeds = true;
        SetFocus(heart);
        SendMessageW(heart, WM_KEYDOWN, VK_SPACE, 0);
        SendMessageW(heart, WM_KEYUP, VK_SPACE, 0);
        REQUIRE(folderCalls == opened + 1 && lastFolder == project::Home);
        REQUIRE(reminderCalls == dialogs + 3 && lastDialog == l10n::Text("setup.project.star"));
        openFolderSucceeds = false;
        MSG projectKey{}; projectKey.hwnd = heart; projectKey.message = WM_KEYDOWN; projectKey.wParam = VK_RETURN;
        REQUIRE(IsDialogMessageW(app.window, &projectKey));
        openFolderSucceeds = true;
        REQUIRE(folderCalls == opened + 2 && reminderCalls == dialogs + 4 && lastDialog.find(project::Home) != std::wstring::npos);
        REQUIRE(lastDialog.find(l10n::Text("setup.project.failed")) != std::wstring::npos && app.editRevision == revision);
        app.Command(ReportButton, BN_CLICKED); // TestMessageBox never approves sharing.
        REQUIRE(reminderCalls == dialogs + 6 && lastDialog.find(L"compatibility | diagnostics/1") != std::wstring::npos);
        REQUIRE(lastDialog.find(l10n::Text("feedback.confirm")) != std::wstring::npos && folderCalls == opened + 2);
        SetFocus(cloudHelp);
        LOGFONTW fieldFont{}; REQUIRE(GetObjectW(reinterpret_cast<HFONT>(SendMessageW(app.Get(Directory), WM_GETFONT, 0, 0)), sizeof(fieldFont), &fieldFont));
        REQUIRE(!wcscmp(fieldFont.lfFaceName, L"Segoe UI"));
        for (UINT dpi : {96u, 120u, 144u, 168u, 192u}) for (int mode : {0, 1, 2}) {
            app.dpi = dpi; app.Theme(mode); app.motionEnabled = false;
            SetWindowPos(app.window, nullptr, 0, 0, app.S(620), app.S(812), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            if (mode == 1) REQUIRE(StatusAndPlaceholderFit(app));
            const auto menuName = setup::Join(folder, L"setup-" + std::wstring(l10n::Current().tag) + (mode ? L"-menu-dark.png" : L"-menu-light.png"));
            REQUIRE(CheckLanguageMenu(app, dpi == 96 && mode != 2 ? menuName.c_str() : nullptr));
            for (bool advanced : {false, true}) {
                app.advanced = advanced; app.Set(Title, l10n::Text(advanced ? "setup.section.advanced" : "common.launcher"));
                app.Set(Advanced, l10n::Text(advanced ? "common.back" : "setup.action.advanced")); app.Layout();
                REQUIRE(LabelsFit(app) && FooterAligned(app) && PartialSurfaceMatches(app, app.body));
                for (const auto& pair : {std::pair{CodexEnv, CodexEnvHelp}, {CloudCodex, CloudCodexHelp}}) {
                    RECT row{}, help{}; GetWindowRect(app.Get(pair.first), &row); GetWindowRect(app.Get(pair.second), &help);
                    REQUIRE(row.left + app.S(app.CaptionWidth(pair.first, 0)) <= help.left && help.right <= row.right - app.S(56));
                    REQUIRE((IsWindowVisible(app.Get(pair.second)) != FALSE) == !advanced);
                }
                RECT env{}, cloud{}, protocol{};
                GetWindowRect(app.Get(CodexEnv), &env); GetWindowRect(app.Get(CloudCodex), &cloud); GetWindowRect(app.Get(ProtocolLabel), &protocol);
                REQUIRE(env.left == cloud.left && env.bottom <= cloud.top && cloud.bottom <= protocol.top);
                for (const auto& pair : {std::pair{ProtocolLabel, ProtocolHelp}, {HostLabel, HostHelp}, {PortLabel, PortHelp}}) {
                    RECT label{}, help{}; GetWindowRect(app.Get(pair.first), &label); GetWindowRect(app.Get(pair.second), &help);
                    REQUIRE(label.right <= help.left);
                }
                RECT title{}, language{}, version{};
                GetWindowRect(app.Get(Title), &title); GetWindowRect(app.Get(LanguageButton), &language); GetWindowRect(app.Get(SetupVersion), &version);
                RECT theme{}, support{}, report{};
                GetWindowRect(app.Get(ReportButton), &report);
                GetWindowRect(app.Get(ThemeToggle), &theme); GetWindowRect(heart, &support);
                REQUIRE(title.right < support.left && (version.bottom <= support.top || version.top >= support.bottom || version.right < support.left));
                REQUIRE(support.right < report.left && report.right < language.left && language.right < theme.left && theme.top == support.top);
                REQUIRE(support.right - support.left == app.S(HeaderButtonHeight) && support.bottom == theme.bottom);
                if (dpi == 96 && mode != 2) {
                    const std::wstring name = L"setup-" + std::wstring(l10n::Current().tag) + (advanced ? L"-advanced" : L"-main") + (mode ? L"-dark.png" : L"-light.png");
                    REQUIRE(Capture(app, setup::Join(folder, name).c_str()));
                }
            }
        }
        const auto normalState = app.Text(State);
        app.Set(State, l10n::Text("setup.notice.startupconflict"));
        REQUIRE(LabelsFit(app));
        app.Set(State, normalState); app.Layout();
        for (const auto key : {"setup.status.saving", "setup.action.saved", "setup.action.save", "setup.action.deploy"}) {
            app.Set(ApplyButton, l10n::Text(key)); REQUIRE(LabelsFit(app) && FooterAligned(app));
        }
        app.Refresh(false);
        app.dpi = 96; app.Theme(1); app.advanced = false;
        app.Set(Title, l10n::Text("common.launcher")); app.Set(Advanced, l10n::Text("setup.action.advanced"));
        SetWindowPos(app.window, nullptr, 0, 0, app.S(620), app.S(500), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        const auto message = std::wstring(l10n::Text("setup.quit.manual")) + l10n::Text("setup.status.envunsaved");
        app.Set(Footer, message);
        REQUIRE(WrappedTextFits(app.Get(Footer), app.fonts[4], message) && FooterAligned(app));
        REQUIRE(Capture(app, setup::Join(folder, L"setup-" + std::wstring(l10n::Current().tag) + L"-long-status.png").c_str()));
        const auto stateBefore = app.Text(State), buttonBefore = app.Text(UpdateButton);
        app.Set(State, L"A"); app.Set(UpdateButton, L"A");
        const auto shortLayouts = app.layoutPasses;
        app.Set(State, L"B"); app.Set(UpdateButton, L"B");
        REQUIRE(app.layoutPasses == shortLayouts);
        app.Set(UpdateButton, L"Update available v123.456.789");
        REQUIRE(app.layoutPasses == shortLayouts + 1);
        app.Set(State, stateBefore); app.Set(UpdateButton, buttonBefore);
        app.Set(Footer, L"A"); const auto layoutCount = app.layoutPasses;
        app.Set(Footer, L"B"); app.Set(Footer, L"B"); REQUIRE(app.layoutPasses == layoutCount);
        app.Refresh(false);
    }
    REQUIRE(languageMenuCalls == l10n::Count());
    MSG enter{}; enter.hwnd = app.Get(LanguageButton); enter.message = WM_KEYDOWN; enter.wParam = VK_RETURN;
    SetFocus(enter.hwnd); REQUIRE(IsDialogMessageW(app.window, &enter));
    REQUIRE(app.languagePopup);
    HWND list = GetDlgItem(app.languagePopup, LanguageMenuBase);
    SendMessageW(list, WM_KEYDOWN, VK_HOME, 0); REQUIRE(SendMessageW(list, LB_GETCURSEL, 0, 0) == 0);
    MSG choose{}; choose.hwnd = list; choose.message = WM_KEYDOWN; choose.wParam = VK_SPACE;
    REQUIRE(app.LanguageMenuMessage(choose) && !app.languagePopup);
    REQUIRE(l10n::FollowsSystem() && storedLanguage == L"auto" && LanguageMenuSelected(0));
    for (const WPARAM key : {VK_ESCAPE, VK_TAB}) {
        app.LanguageMenu(); REQUIRE(app.languagePopup);
        const HWND popup = app.languagePopup;
        list = GetDlgItem(popup, LanguageMenuBase);
        HRGN region = CreateRectRgn(0, 0, 0, 0); REQUIRE(region);
        REQUIRE(GetWindowRgn(popup, region) != ERROR && !PtInRegion(region, 0, 0) && PtInRegion(region, app.S(20), app.S(20)));
        DeleteObject(region);
        REQUIRE((GetWindowLongPtrW(popup, GWL_STYLE) & (WS_BORDER | WS_CAPTION)) == 0);
        SendMessageW(list, WM_KEYDOWN, VK_END, 0); REQUIRE(SendMessageW(list, LB_GETCURSEL, 0, 0) == static_cast<LRESULT>(l10n::Count()));
        REQUIRE(storedLanguage == L"auto"); // Browsing does not change the saved language.
        MSG cancel{}; cancel.hwnd = list; cancel.message = WM_KEYDOWN; cancel.wParam = key;
        REQUIRE(app.LanguageMenuMessage(cancel) && !app.languagePopup && !IsWindow(popup));
        REQUIRE(storedLanguage == L"auto" && GetFocus() == app.Get(LanguageButton));
    }
    app.LanguageMenu(); REQUIRE(app.languagePopup);
    REQUIRE(SendMessageW(app.window, WM_MOUSEACTIVATE, 0, 0) == MA_ACTIVATEANDEAT && !app.languagePopup);
    app.ScrollTo(0); app.LanguageMenu(); REQUIRE(app.languagePopup);
    app.ScrollTo(app.S(32));
    const bool closedOnScroll = !app.languagePopup;
    if (!closedOnScroll) puts("FAIL language popup remained open after its anchor scrolled");
    app.CloseLanguageMenu(false); app.ScrollTo(0);
    app.LanguageMenu(); REQUIRE(app.languagePopup); app.Layout(); REQUIRE(!app.languagePopup);
    app.LanguageMenu(); REQUIRE(app.languagePopup); app.Theme(); REQUIRE(!app.languagePopup);
    app.LanguageMenu(); REQUIRE(app.languagePopup);
    SendMessageW(app.languagePopup, WM_ACTIVATE, WA_INACTIVE, 0); REQUIRE(!app.languagePopup);
    // Click a real list item and commit through the subclass; no menu or selection mock.
    app.LanguageMenu(); REQUIRE(app.languagePopup);
    list = GetDlgItem(app.languagePopup, LanguageMenuBase);
    RECT selected{}; SendMessageW(list, LB_GETITEMRECT, 1, reinterpret_cast<LPARAM>(&selected));
    const LPARAM point = MAKELPARAM(app.S(40), (selected.top + selected.bottom) / 2);
    SendMessageW(list, WM_LBUTTONDOWN, MK_LBUTTON, point); SendMessageW(list, WM_LBUTTONUP, 0, point);
    REQUIRE(!app.languagePopup && storedLanguage == L"zh-CN");
    languageWriteResult = ERROR_ACCESS_DENIED; app.ChangeLanguage(1);
    REQUIRE(app.Text(Footer).find(l10n::Text("setup.language.unsaved")) != std::wstring::npos);
    // A preference warning must not replace the deployment's quit/reopen instruction.
    app.savedThisSession = true; app.dirty = false; app.envPreferenceWarning = true;
    bool completionPreserved = true;
    for (size_t i = 0; i < l10n::Count(); ++i) for (const auto key : {"setup.quit.closed", "setup.quit.manual"}) {
        app.completionKey = key; app.ChangeLanguage(i + 1);
        const auto expected = std::wstring(l10n::Text(key)) + l10n::Text("setup.status.envunsaved") + L"\n" + l10n::Text("setup.language.unsaved");
        completionPreserved = completionPreserved && app.Text(Footer) == expected;
        REQUIRE(WrappedTextFits(app.Get(Footer), app.fonts[4], app.Text(Footer)) && FooterAligned(app));
    }
    if (!completionPreserved) puts("FAIL language preference warning replaced the ChatGPT completion instruction");
    REQUIRE(closedOnScroll && completionPreserved);
    themeWriteResult = ERROR_ACCESS_DENIED;
    for (size_t i = 0; i < l10n::Count(); ++i) for (const auto key : {"setup.quit.closed", "setup.quit.manual"}) {
        app.completionKey = key; app.ChangeLanguage(i + 1); app.Theme(0);
        const auto previous = app.Text(Footer);
        SendMessageW(app.Get(ThemeToggle), BM_CLICK, 0, 0);
        const auto expected = previous + L"\n" + l10n::Text("setup.status.themeunsaved");
        REQUIRE(app.Text(Footer) == expected);
        REQUIRE(WrappedTextFits(app.Get(Footer), app.fonts[4], expected) && FooterAligned(app));
        SendMessageW(app.Get(ThemeToggle), BM_CLICK, 0, 0);
        REQUIRE(app.Text(Footer) == expected); // Repeated failures must not grow the footer indefinitely.
    }
    themeWriteResult = ERROR_SUCCESS;
    app.savedThisSession = false; app.dirty = true; app.envPreferenceWarning = false; app.completionKey.clear();
    languageWriteResult = ERROR_SUCCESS; app.ChangeLanguage(1);
    app.busy = true; app.Refresh(false); app.ChangeLanguage(2);
    REQUIRE(!IsWindowEnabled(app.Get(LanguageButton)) && !wcscmp(l10n::Current().tag, L"zh-CN"));
    app.busy = false; app.detectingPort = true; app.Refresh(false); app.ChangeLanguage(2);
    REQUIRE(!IsWindowEnabled(app.Get(LanguageButton)) && !wcscmp(l10n::Current().tag, L"zh-CN"));
    app.detectingPort = false; app.Refresh(false); REQUIRE(IsWindowEnabled(app.Get(LanguageButton)));
    app.dpi = originalDpi; app.Theme();
    puts("PASS localization UI: three languages, live captions/tooltips, preserved edits, auto/manual preference, failures, rounded popup frame, mouse/keyboard selection, Escape/Tab/outside cancellation, focus return and busy guards; labels/placeholders/statuses at 100/125/150/175/200 percent in dark/light/contrast");
    return 0;
}
static int GuiInstanceTests() {
    const auto windowClass = L"SetupInstanceTest" + std::to_wstring(GetCurrentProcessId());
    automation::Handle session, user, secondSession, secondUser;
    REQUIRE(setup::AcquireGuiInstance(windowClass.c_str(), session.value, user.value) == ERROR_SUCCESS && session && user);
    const auto dialogs = reminderCalls;
    REQUIRE(setup::AcquireGuiInstance(windowClass.c_str(), secondSession.value, secondUser.value) == ERROR_ALREADY_EXISTS);
    REQUIRE(!secondSession && !secondUser && reminderCalls == dialogs);
    // A different login sees the user's mutex but has an empty session namespace.
    session.Reset();
    REQUIRE(setup::AcquireGuiInstance(windowClass.c_str(), secondSession.value, secondUser.value) == ERROR_ALREADY_EXISTS);
    REQUIRE(!secondSession && !secondUser && reminderCalls == dialogs + 1 && lastDialog == l10n::Text("setup.instance.othersession"));
    user.Reset();
    REQUIRE(setup::AcquireGuiInstance(windowClass.c_str(), secondSession.value, secondUser.value) == ERROR_SUCCESS && secondSession && secondUser);
    puts("PASS GUI instances: duplicate in current session, occupied user guard in a separate session scope, reopen after close");
    return 0;
}
static int RunTests(PCWSTR folder) {
    REQUIRE(ReadCodexEnvPreference());
    envReadResult = ERROR_SUCCESS; storedCodexEnv = 9; REQUIRE(ReadCodexEnvPreference());
    storedCodexEnv = 0; REQUIRE(!ReadCodexEnvPreference());
    envReadResult = ERROR_FILE_NOT_FOUND; storedCodexEnv = 1;
    REQUIRE(ReadDarkPreference()); // Missing or malformed preference defaults to dark.
    themeReadResult = ERROR_SUCCESS; storedLightTheme = 9;
    REQUIRE(ReadDarkPreference());
    storedLightTheme = 1; REQUIRE(!ReadDarkPreference());
    themeReadResult = ERROR_FILE_NOT_FOUND;
    // Animation can reverse from the current presentation value and has a bounded lifetime.
    Motion motion;
    motion.Set(1.0f, true, 1000);
    REQUIRE(motion.Value(1000) == 0 && motion.Active(1075));
    const float halfway = motion.Value(1075);
    REQUIRE(halfway > 0 && halfway < 1);
    motion.Set(0.0f, true, 1075);
    REQUIRE(motion.Value(1075) == halfway && motion.Value(1225) == 0 && !motion.Active(1225));
    motion.Set(1.0f, false, 1225);
    REQUIRE(motion.Value(1225) == 1 && !motion.Active(1225));
    App app;
    app.instance = GetModuleHandleW(nullptr);
    const std::wstring root = setup::Join(folder, L"ui-isolated-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    app.paths = {root, setup::Join(root, L"startup.lnk"), setup::Join(root, L"settings.lnk"), setup::Join(root, L"desktop.lnk"), setup::Join(root, L"profile\\.codex\\.env")};
    envFileForClose = app.paths.codexEnvFile;
    WNDCLASSEXW cls{}; cls.cbSize = sizeof(cls); cls.hInstance = app.instance;
    cls.lpfnWndProc = WindowProc; cls.lpszClassName = L"SetupTestWindow"; RegisterClassExW(&cls);
    cls.lpfnWndProc = BodyProc; cls.lpszClassName = L"ChatGPTSetupBody"; RegisterClassExW(&cls);
    REQUIRE(CreateWindowExW(WS_EX_CONTROLPARENT, L"SetupTestWindow", L"Isolated UI test", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        -20000, -20000, 720, 812, nullptr, nullptr, app.instance, &app));
    ShowWindow(app.window, SW_SHOWNOACTIVATE);
    UpdateWindow(app.window);
    // Partial surface invalidation must not allocate a whole-window backing buffer.
    ValidateRect(app.body, nullptr);
    RECT repaint{2, 2, 18, 18};
    InvalidateRect(app.body, &repaint, FALSE);
    trackPaintBuffer = true;
    app.Paint(app.body);
    trackPaintBuffer = false;
    REQUIRE(EqualRect(&repaint, &paintBufferBounds));
    REQUIRE(PartialSurfaceMatches(app, app.window) && PartialSurfaceMatches(app, app.body));
    REQUIRE(app.preferredDark && (app.contrast || app.dark));
    REQUIRE(app.Text(SetupVersion) == L"配置器 v" APP_RELEASE_VERSION);
    REQUIRE(setup::IsCompatibilityCommand(L"--compatibility"));
    REQUIRE(setup::IsCompatibilityCommand(L"\"--compatibility\" \t"));
    for (const auto invalid : {L"", L"--compatibility --headless info", L"--headless info --compatibility",
        L"--compatibility 中文", L"--compatibility \"\"", L"--compatibilityx"}) REQUIRE(!setup::IsCompatibilityCommand(invalid));
    const auto initialArguments = app.Text(Preview);
    const bool initialDirty = app.dirty;
    app.Theme(1);
    SendMessageW(app.Get(ThemeToggle), BM_CLICK, 0, 0);
    REQUIRE(!app.preferredDark && !ReadDarkPreference() && storedLightTheme == 1);
    REQUIRE(app.Text(Preview) == initialArguments && app.dirty == initialDirty);
    app.Theme(); REQUIRE(app.contrast || !app.dark); // Refresh retains explicit selection.
    app.Theme(0);
    SendMessageW(app.Get(ThemeToggle), BM_CLICK, 0, 0);
    REQUIRE(app.preferredDark && ReadDarkPreference() && storedLightTheme == 0 && themeWrites == 2);
    themeWriteResult = ERROR_ACCESS_DENIED;
    app.Theme(1); SendMessageW(app.Get(ThemeToggle), BM_CLICK, 0, 0);
    REQUIRE(!app.preferredDark && app.Text(Footer).find(L"未能记住") != std::wstring::npos);
    themeWriteResult = ERROR_SUCCESS;
    app.Theme(0); SendMessageW(app.Get(ThemeToggle), BM_CLICK, 0, 0);
    REQUIRE(themePathValid);
    REQUIRE(app.Text(ThemeToggle) == L"切换为浅色");
    RECT themeBounds{}; GetClientRect(app.Get(ThemeToggle), &themeBounds);
    REQUIRE(themeBounds.right == themeBounds.bottom && themeBounds.right == app.S(36));
    SetFocus(app.Get(ThemeToggle));
    SendMessageW(app.Get(ThemeToggle), WM_KEYDOWN, VK_SPACE, 0);
    SendMessageW(app.Get(ThemeToggle), WM_KEYUP, VK_SPACE, 0);
    REQUIRE(!app.preferredDark && app.Text(ThemeToggle) == L"切换为深色");
    MSG themeKey{}; themeKey.hwnd = app.Get(ThemeToggle); themeKey.message = WM_KEYDOWN; themeKey.wParam = VK_RETURN;
    REQUIRE(IsDialogMessageW(app.window, &themeKey));
    REQUIRE(app.preferredDark && app.Text(ThemeToggle) == L"切换为浅色" && app.dirty == initialDirty);
    SetFocus(app.body);
    // Reduced-motion mode also makes subsequent rendering comparisons deterministic.
    app.motionEnabled = false;
    std::vector<int> fontSizes;
    for (const auto font : app.fonts) {
        LOGFONTW info{}; REQUIRE(GetObjectW(font, sizeof(info), &info));
        REQUIRE(abs(info.lfHeight) >= app.S(12));
        if (std::find(fontSizes.begin(), fontSizes.end(), info.lfHeight) == fontSizes.end()) fontSizes.push_back(info.lfHeight);
    }
    REQUIRE(fontSizes.size() == 3);
    REQUIRE(app.Checked(Startup) && app.Checked(Silent) && app.savedTarget.empty());
    REQUIRE(app.Text(Preview) == L"--no-startup-window");
    REQUIRE(app.Text(PreviewTitle) == L"启动参数预览");
    REQUIRE(app.Checked(CodexEnv) && !IsWindowVisible(app.Get(CodexEnv)) && !IsWindowVisible(app.Get(CodexEnvHelp)));
    REQUIRE(app.Checked(CloudCodex) && !IsWindowVisible(app.Get(CloudCodex)) && !IsWindowVisible(app.Get(CloudCodexHelp)));
    SendMessageW(app.Get(Proxy), BM_CLICK, 0, 0);
    REQUIRE(IsWindowVisible(app.Get(CodexEnv)) && IsWindowVisible(app.Get(CodexEnvHelp)));
    REQUIRE(app.Options().codexEnv && app.tooltip);
    REQUIRE(IsWindowVisible(app.Get(CloudCodex)) && IsWindowEnabled(app.Get(CloudCodex)) && app.Options().cloudCodex);
    REQUIRE(GetNextDlgTabItem(app.body, app.Get(CodexEnv), FALSE) == app.Get(CloudCodexHelp));
    REQUIRE(GetNextDlgTabItem(app.body, app.Get(CloudCodexHelp), FALSE) == app.Get(CloudCodex));
    REQUIRE(app.Text(CodexEnv) == L"应用于 Codex 环境变量" && app.Text(CloudCodex) == L"修复云端 Codex 对话无法连接");
    REQUIRE(wcsstr(HelpText(CloudCodexHelp), L"绕过") && wcsstr(HelpText(CloudCodexHelp), L"Punycode"));
    REQUIRE(SendMessageW(app.tooltip, TTM_GETTOOLCOUNT, 0, 0) == static_cast<LRESULT>(_countof(TooltipControls)));
    wchar_t helpText[2048]{};
    TOOLINFOW help{TTTOOLINFOW_V2_SIZE}; help.hwnd = app.body;
    help.uId = reinterpret_cast<UINT_PTR>(app.Get(CodexEnvHelp)); help.lpszText = helpText;
    SendMessageW(app.tooltip, TTM_GETTEXTW, _countof(helpText), reinterpret_cast<LPARAM>(&help));
    REQUIRE(!wcscmp(helpText, HelpText(CodexEnvHelp)));
    help.uId = reinterpret_cast<UINT_PTR>(app.Get(FallbackHelp));
    SendMessageW(app.tooltip, TTM_GETTEXTW, _countof(helpText), reinterpret_cast<LPARAM>(&help));
    REQUIRE(!wcscmp(helpText, HelpText(FallbackHelp)) && wcsstr(helpText, L"Skydive"));
    for (int id : {ProtocolHelp, HostHelp, PortHelp}) {
        help.uId = reinterpret_cast<UINT_PTR>(app.Get(id));
        SendMessageW(app.tooltip, TTM_GETTEXTW, _countof(helpText), reinterpret_cast<LPARAM>(&help));
        REQUIRE(!wcscmp(helpText, id == PortHelp ? HelpText(PortHelp) : L"不要更改，除非你知道自己在做什么"));
    }
    for (int id : {CodexEnvHelp, CloudCodexHelp}) {
        RECT helpBounds{}; GetWindowRect(app.Get(id), &helpBounds);
        MapWindowPoints(nullptr, app.body, reinterpret_cast<POINT*>(&helpBounds), 2);
        REQUIRE(ChildWindowFromPointEx(app.body, {(helpBounds.left + helpBounds.right) / 2, (helpBounds.top + helpBounds.bottom) / 2},
            CWP_SKIPINVISIBLE | CWP_SKIPDISABLED) == app.Get(id));
    }
    app.Set(Port, L"12345");
    REQUIRE(app.Text(Footer).find(L"请先保存工作") != std::wstring::npos);
    const auto proxyArguments = app.Text(Preview);
    SendMessageW(app.Get(CodexEnv), BM_CLICK, 0, 0);
    REQUIRE(!app.Options().codexEnv && app.Options().cloudCodex && app.Text(Preview) == proxyArguments);
    SetFocus(app.Get(CloudCodex));
    SendMessageW(app.Get(CloudCodex), WM_KEYDOWN, VK_SPACE, 0);
    SendMessageW(app.Get(CloudCodex), WM_KEYUP, VK_SPACE, 0);
    REQUIRE(!app.Options().cloudCodex && !app.Options().codexEnv && app.Text(Preview) == L"--launcher-no-cloud-proxy " + proxyArguments);
    SendMessageW(app.Get(CodexEnv), BM_CLICK, 0, 0);
    REQUIRE(app.Options().codexEnv && !app.Options().cloudCodex && app.Text(Preview) == L"--launcher-no-cloud-proxy " + proxyArguments);
    app.motionEnabled = true;
    SendMessageW(app.Get(ProtocolSocks), BM_CLICK, 0, 0);
    REQUIRE(!IsWindowEnabled(app.Get(CloudCodex)) && !app.Checked(CloudCodex) && app.Options().codexEnv);
    REQUIRE(IsWindowEnabled(app.Get(CloudCodexHelp)) && GetNextDlgTabItem(app.body, app.Get(CloudCodexHelp), FALSE) != app.Get(CloudCodex));
    REQUIRE(app.cloudDisabled.from == 0 && app.cloudDisabled.to == 1);
    REQUIRE(app.Text(Preview).find(L"socks5://127.0.0.1:12345") != std::wstring::npos);
    const HWND preview = app.Get(Preview);
    SetFocus(preview); SendMessageW(preview, EM_SETSEL, 1, 9);
    app.Refresh(true);
    REQUIRE(GetFocus() == preview && SendMessageW(preview, EM_GETSEL, 0, 0) == MAKELONG(1, 9));
    // Reverse an in-flight availability fade without waiting on a real clock.
    app.cloudDisabled.started = GetTickCount64() - 50;
    SendMessageW(app.Get(ProtocolHttps), BM_CLICK, 0, 0);
    REQUIRE(IsWindowEnabled(app.Get(CloudCodex)) && !app.Checked(CloudCodex));
    REQUIRE(app.cloudDisabled.from > 0 && app.cloudDisabled.to == 0);
    REQUIRE(app.Text(Preview).find(L"https://127.0.0.1:12345") != std::wstring::npos);
    app.motionEnabled = false;
    const auto originalHost = app.Text(Host);
    app.Set(Host, L"例え.test");
    REQUIRE(!IsWindowEnabled(app.Get(CloudCodex)) && IsWindowEnabled(app.Get(CloudCodexHelp)) && !app.Checked(CloudCodex));
    REQUIRE(app.cloudDisabled.from == 1 && app.cloudDisabled.to == 1);
    app.Set(Host, L"xn--r8jz45g.test");
    REQUIRE(IsWindowEnabled(app.Get(CloudCodex)) && !app.Checked(CloudCodex));
    app.Set(Host, originalHost);
    SendMessageW(app.Get(CloudCodex), BM_CLICK, 0, 0);
    app.Set(Bypass, L"*.example.test");
    REQUIRE(!IsWindowEnabled(app.Get(CloudCodex)) && app.Checked(CloudCodex) && IsWindowEnabled(app.Get(CodexEnv)));
    app.Set(Bypass, L" \t\u3000");
    REQUIRE(IsWindowEnabled(app.Get(CloudCodex)) && app.Checked(CloudCodex));
    app.Set(Bypass, L"");
    SendMessageW(app.Get(ProtocolSocks), BM_CLICK, 0, 0);
    REQUIRE(app.Options().cloudCodex && !IsWindowEnabled(app.Get(CloudCodex)));
    SendMessageW(app.Get(Protocol), BM_CLICK, 0, 0);
    REQUIRE(app.Options().cloudCodex);
    SendMessageW(app.Get(Proxy), BM_CLICK, 0, 0);
    REQUIRE(!IsWindowVisible(app.Get(CodexEnv)) && app.Checked(CodexEnv));
    REQUIRE(!IsWindowVisible(app.Get(CloudCodex)) && app.Checked(CloudCodex));
    app.Set(Port, L"");
    REQUIRE(!app.Checked(Desktop) && IsWindowEnabled(app.Get(Desktop)));
    SendMessageW(app.Get(Desktop), BM_CLICK, 0, 0);
    REQUIRE(app.Options().desktop && app.Text(Preview) == L"--no-startup-window");
    SendMessageW(app.Get(Desktop), BM_CLICK, 0, 0);
    REQUIRE(!IsWindowEnabled(app.Get(Silent)));
    REQUIRE(app.Text(Silent).find(L"暂不可用") != std::wstring::npos);
    REQUIRE(!(GetWindowLongPtrW(app.Get(Directory), GWL_STYLE) & WS_VISIBLE));
    REQUIRE(GetParent(app.Get(Advanced)) == app.window);
    REQUIRE(FooterAligned(app));
    setup::Loaded initial; initial.options = app.Options();
    SendMessageW(app.Get(Proxy), BM_CLICK, 0, 0);
    proxyResult = {L"12345", L"已填入测试代理端口"};
    app.Command(Port, EN_SETFOCUS);
    REQUIRE(app.detectingPort);
    app.FinishPortDetection();
    REQUIRE(app.Text(Port) == L"12345" && proxyCalls == 1);
    REQUIRE(app.Text(Preview).find(L"http://127.0.0.1:12345") != std::wstring::npos);
    app.Command(Port, EN_SETFOCUS); // Existing values never get overwritten.
    REQUIRE(!app.detectingPort && proxyCalls == 1);
    app.Set(Port, L"");
    app.Command(Port, EN_SETFOCUS);
    app.Set(Port, L"23456"); // Typing while discovery runs wins.
    app.FinishPortDetection();
    REQUIRE(app.Text(Port) == L"23456");
    app.Set(Port, L"");
    app.Command(Port, EN_SETFOCUS);
    SendMessageW(app.Get(ProtocolSocks), BM_CLICK, 0, 0);
    app.FinishPortDetection();
    REQUIRE(app.Text(Port).empty()); // A result for the old protocol is stale.
    app.Command(Port, EN_SETFOCUS);
    app.Set(Host, L"proxy.example.com");
    app.FinishPortDetection();
    REQUIRE(app.Text(Port).empty());
    app.Set(Host, L"127.0.0.1");
    app.Command(Port, EN_SETFOCUS);
    app.busy = true;
    app.FinishPortDetection();
    REQUIRE(app.Text(Port).empty());
    app.busy = false;
    proxyResult = {};
    app.Command(Port, EN_SETFOCUS); app.FinishPortDetection();
    REQUIRE(app.Text(Port).empty() && app.Text(Footer).find(L"端口设置") != std::wstring::npos);
    REQUIRE(reminderCalls == 0); // No modal prompt that interrupts typing.
    proxyResult = {L"12345", L"已填入测试代理端口"};
    SetFocus(app.Get(Port)); // Keyboard focus and a repeated click both support discovery.
    if (app.detectingPort) app.FinishPortDetection();
    app.Set(Port, L"");
    SendMessageW(app.Get(Port), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
    SendMessageW(app.Get(Port), WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
    MSG detectMessage{};
    while (PeekMessageW(&detectMessage, app.window, DetectPortMessage, DetectPortMessage, PM_REMOVE)) DispatchMessageW(&detectMessage);
    REQUIRE(app.detectingPort);
    app.FinishPortDetection();
    REQUIRE(app.Text(Port) == L"12345");
    // Drain completion messages before running unrelated UI regression checks.
    while (PeekMessageW(&detectMessage, app.window, PortDetectedMessage, PortDetectedMessage, PM_REMOVE)) DispatchMessageW(&detectMessage);
    dropCompletionMessages = true;
    app.Set(Port, L""); app.DetectPort();
    REQUIRE(app.detectingPort);
    const auto detectionDeadline = GetTickCount64() + 3000;
    while (app.detectingPort && GetTickCount64() < detectionDeadline) {
        while (PeekMessageW(&detectMessage, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&detectMessage);
        if (app.detectingPort) MsgWaitForMultipleObjectsEx(0, nullptr, 10, QS_ALLINPUT, 0);
    }
    REQUIRE(!app.detectingPort && !app.portWorker.joinable() && app.Text(Port) == L"12345");
    REQUIRE(!KillTimer(app.window, WorkerTimer)); // No idle polling after completion.
    dropCompletionMessages = false;
    REQUIRE(TestUpdateCompletion(app) == 0);
    SetFocus(app.body);
    app.RestoreOptions(initial);
    puts("PASS async proxy fill, preview, manual input preservation, protocol/host/save invalidation, fallback and click retry (mock discovery)");
    app.Check(Proxy, true); app.Set(Port, L"12345"); app.Refresh(false);
    const auto switchTestDpi = app.dpi;
    for (UINT dpi : {96u, 144u, 192u}) for (int mode : {0, 1, 2}) {
        app.dpi = dpi; app.Theme(mode); app.Layout(); app.motionEnabled = false;
        for (int id : {Startup, Desktop, Proxy, CodexEnv, CloudCodex}) for (bool checked : {false, true}) {
            app.Check(id, checked);
            REQUIRE((GetWindowLongPtrW(app.Get(id), GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX);
            REQUIRE(SwitchFocusMatches(app, id));
        }
    }
    app.dpi = switchTestDpi; app.Theme(1); app.Layout(); app.motionEnabled = false;
    SetFocus(app.Get(CodexEnv));
    REQUIRE(Capture(app, setup::Join(folder, L"setup-switch-keyboard-dark.png").c_str()));
    const bool wasChecked = app.Checked(CodexEnv);
    const HWND envSwitch = app.Get(CodexEnv);
    SendMessageW(envSwitch, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(app.S(5), app.S(15)));
    SendMessageW(envSwitch, WM_LBUTTONUP, 0, MAKELPARAM(app.S(5), app.S(15)));
    REQUIRE(app.Checked(CodexEnv) != wasChecked);
    REQUIRE((SendMessageW(envSwitch, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) != 0);
    REQUIRE(Capture(app, setup::Join(folder, L"setup-switch-pointer-dark.png").c_str()));
    app.Theme(0); app.motionEnabled = false;
    REQUIRE(Capture(app, setup::Join(folder, L"setup-switch-pointer-light.png").c_str()));
    SendMessageW(envSwitch, WM_KEYDOWN, VK_SPACE, 0);
    SendMessageW(envSwitch, WM_KEYUP, VK_SPACE, 0);
    REQUIRE(app.Checked(CodexEnv) == wasChecked);
    REQUIRE((SendMessageW(envSwitch, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0);
    REQUIRE(Capture(app, setup::Join(folder, L"setup-switch-keyboard-light.png").c_str()));
    SendMessageW(app.window, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    MSG switchTab{}; switchTab.hwnd = envSwitch; switchTab.message = WM_KEYDOWN; switchTab.wParam = VK_TAB;
    REQUIRE(IsDialogMessageW(app.window, &switchTab));
    REQUIRE(GetFocus() != envSwitch && IsChild(app.window, GetFocus()) && IsWindowEnabled(GetFocus()));
    REQUIRE((SendMessageW(GetFocus(), WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0);
    app.RestoreOptions(initial);
    puts("PASS switch focus: no pointer rectangle, keyboard ring stays around toggle, native paint matches across themes/DPI, mouse/Space retain checkbox behavior");
    unsigned ownerDraws = 0;
    REQUIRE(SetWindowSubclass(app.window, ProbeOwnerDraw, 3, reinterpret_cast<DWORD_PTR>(&ownerDraws)));
    REQUIRE(SetWindowSubclass(app.body, ProbeOwnerDraw, 3, reinterpret_cast<DWORD_PTR>(&ownerDraws)));
    for (const auto& control : app.controls) if (IsActionButton(control.id))
        REQUIRE((GetWindowLongPtrW(control.window, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW);
    // Native BUTTON can draw directly during WM_SETTEXT, bypassing our WM_PAINT.
    // A changed caption must still schedule (or finish) the styled repaint.
    ButtonPaintProbe probe;
    const HWND apply = app.Get(ApplyButton);
    REQUIRE(SetWindowSubclass(apply, ProbeButton, 2, reinterpret_cast<DWORD_PTR>(&probe)));
    ValidateRect(apply, nullptr);
    unsigned previous = probe.paints;
    SetWindowTextW(apply, L"正在保存…");
    REQUIRE(HasScheduledPaint(apply, probe, previous));
    UpdateWindow(apply);
    REQUIRE(probe.paints > previous);
    app.Refresh(false);
    REQUIRE(app.Text(ApplyButton) == L"部署并保存" && ButtonFillMatches(app));
    const unsigned captions = probe.captions;
    // Rapid edits used to send WM_SETTEXT even when the button caption was unchanged.
    for (int i = 0; i < 40; ++i) {
        SendMessageW(app.Get(Startup), BM_CLICK, 0, 0);
        SendMessageW(app.Get(Proxy), BM_CLICK, 0, 0); // Empty port makes Save unavailable.
        REQUIRE(!IsWindowEnabled(apply) && ButtonFillMatches(app));
        SendMessageW(app.Get(Proxy), BM_CLICK, 0, 0);
        REQUIRE(IsWindowEnabled(apply) && ButtonFillMatches(app));
        REQUIRE(!IsWindowEnabled(app.Get(Silent)) && app.Checked(Silent));
        UpdateWindow(apply);
    }
    REQUIRE(probe.captions == captions);
    for (int mode : {0, 1, 2}) {
        app.Theme(mode);
        app.motionEnabled = false;
        const struct { UINT message; WPARAM wparam; LPARAM lparam; } changes[] = {
            {WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"部署并保存")},
            {BM_SETSTYLE, BS_DEFPUSHBUTTON, TRUE}, {BM_SETSTYLE, BS_PUSHBUTTON, TRUE},
            {WM_SETFONT, reinterpret_cast<WPARAM>(app.fonts[1]), TRUE},
            {WM_UPDATEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0},
            {BM_SETSTATE, TRUE, 0}, {BM_SETSTATE, FALSE, 0}
        };
        for (const auto& change : changes) {
            ValidateRect(apply, nullptr); previous = probe.paints;
            SendMessageW(apply, change.message, change.wparam, change.lparam);
            REQUIRE((GetWindowLongPtrW(apply, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW);
            REQUIRE(HasScheduledPaint(apply, probe, previous));
            UpdateWindow(apply);
            REQUIRE(probe.paints > previous && ButtonFillMatches(app));
        }
        for (BOOL enabled : {FALSE, TRUE}) {
            ValidateRect(apply, nullptr); previous = probe.paints;
            EnableWindow(apply, enabled);
            REQUIRE(HasScheduledPaint(apply, probe, previous));
            UpdateWindow(apply);
            REQUIRE(probe.paints > previous && ButtonFillMatches(app));
        }
    }
    REQUIRE(ownerDraws > 0); // Synchronous native button updates now ask our renderer to draw.
    app.Check(Proxy, true); app.Set(Port, L"12345"); app.Refresh(false);
    for (int mode : {0, 1, 2}) {
        app.Theme(mode); app.motionEnabled = false;
        if (mode == 2) REQUIRE(!IsWindowEnabled(app.Get(ThemeToggle)));
        for (int i = 0; i < 12; ++i) {
            const int selected = Protocol + i % 3;
            SendMessageW(app.Get(selected), BM_CLICK, 0, 0);
            for (int id : {Protocol, ProtocolHttps, ProtocolSocks}) {
                REQUIRE(app.Checked(id) == (id == selected));
                REQUIRE((GetWindowLongPtrW(app.Get(id), GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW);
                REQUIRE(SegmentFillMatches(app, id));
            }
        }
        SetFocus(app.Get(ProtocolSocks));
        SendMessageW(app.Get(ProtocolSocks), WM_KEYDOWN, VK_RIGHT, 0);
        REQUIRE(app.Checked(Protocol) && GetFocus() == app.Get(Protocol));
        SendMessageW(app.Get(Protocol), WM_KEYDOWN, VK_LEFT, 0);
        REQUIRE(app.Checked(ProtocolSocks));
        SetFocus(app.Get(ProtocolHttps));
        SendMessageW(app.Get(ProtocolHttps), WM_KEYDOWN, VK_SPACE, 0);
        SendMessageW(app.Get(ProtocolHttps), WM_KEYUP, VK_SPACE, 0);
        REQUIRE(app.Checked(ProtocolHttps));
        for (int id : {Protocol, ProtocolHttps, ProtocolSocks}) {
            REQUIRE(((GetWindowLongPtrW(app.Get(id), GWL_STYLE) & WS_TABSTOP) != 0) == (id == ProtocolHttps));
            SendMessageW(app.Get(id), BM_SETSTYLE, BS_AUTORADIOBUTTON, TRUE);
            REQUIRE((GetWindowLongPtrW(app.Get(id), GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW);
        }
        SetFocus(app.body);
        REQUIRE(PartialSurfaceMatches(app, app.body));
        REQUIRE(Capture(app, setup::Join(folder, mode == 0 ? L"setup-protocol-light.png"
            : mode == 1 ? L"setup-protocol-dark.png" : L"setup-protocol-contrast.png").c_str()));
    }
    app.RestoreOptions(initial);
    app.Theme(0); app.motionEnabled = false;
    // Exercise dialog navigation, not just BM_CLICK: Enter and Space retain button semantics.
    SetFocus(app.Get(Advanced));
    MSG key{}; key.hwnd = app.Get(Advanced); key.message = WM_KEYDOWN; key.wParam = VK_RETURN;
    const BOOL entered = IsDialogMessageW(app.window, &key);
    REQUIRE(entered && app.advanced);
    SendMessageW(app.Get(Advanced), WM_KEYDOWN, VK_SPACE, 0);
    SendMessageW(app.Get(Advanced), WM_KEYUP, VK_SPACE, 0);
    REQUIRE(!app.advanced);
    for (int i = 0; i < 18; ++i) {
        key.hwnd = GetFocus(); key.wParam = VK_TAB;
        REQUIRE(IsDialogMessageW(app.window, &key));
        REQUIRE(GetFocus() != app.Get(Silent));
        for (const auto& control : app.controls) if (IsActionButton(control.id))
            REQUIRE((GetWindowLongPtrW(control.window, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW);
    }
    SetFocus(app.body);
    REQUIRE(Capture(app, setup::Join(folder, L"setup-main.png").c_str()));
    app.Theme(1); app.motionEnabled = false;
    REQUIRE(Capture(app, setup::Join(folder, L"setup-dark.png").c_str()));
    app.Theme(2);
    REQUIRE(!app.motionEnabled && Capture(app, setup::Join(folder, L"setup-contrast.png").c_str()));
    app.Theme(0); app.motionEnabled = false;
    // Native hover/toggle events start only local, short-lived timers; idle work stops.
    app.motionEnabled = true;
    SendMessageW(app.Get(Advanced), WM_MOUSEMOVE, 0, MAKELPARAM(5, 5));
    REQUIRE(app.TickMotion());
    SendMessageW(app.Get(Advanced), WM_MOUSELEAVE, 0, 0);
    SendMessageW(app.Get(Desktop), BM_CLICK, 0, 0);
    REQUIRE(app.TickMotion());
    for (auto& control : app.controls) { control.hover.started -= 150; control.toggle.started -= 150; }
    REQUIRE(!app.TickMotion());
    app.motionEnabled = false;
    SendMessageW(app.Get(Desktop), BM_CLICK, 0, 0);
    REQUIRE(!app.TickMotion());
    SendMessageW(app.Get(Proxy), BM_CLICK, 0, 0);
    app.Set(Port, L"7897");
    SendMessageW(app.Get(ProtocolSocks), BM_CLICK, 0, 0);
    REQUIRE(app.Text(Preview).find(L"socks5://127.0.0.1:7897") != std::wstring::npos);
    app.Command(Advanced, BN_CLICKED);
    REQUIRE(app.advanced && app.Text(Advanced) == L"返回");
    REQUIRE(IsWindowVisible(app.Get(FallbackChoice)) && IsWindowEnabled(app.Get(FallbackChoice)));
    REQUIRE(app.Options().fallback == launch::Fallback::Stop);
    popupSelection = 2;
    SendMessageW(app.Get(FallbackChoice), BM_CLICK, 0, 0);
    REQUIRE(app.Options().fallback == launch::Fallback::AppId && app.Text(Preview).find(L"--launcher-fallback=app-id ") == 0);
    popupSelection = 3;
    SendMessageW(app.Get(FallbackChoice), BM_CLICK, 0, 0);
    REQUIRE(app.Options().fallback == launch::Fallback::Direct && app.Text(Preview).find(L"--launcher-fallback=direct ") == 0);
    popupSelection = 1;
    SendMessageW(app.Get(FallbackChoice), BM_CLICK, 0, 0);
    REQUIRE(app.Options().fallback == launch::Fallback::Stop && app.Text(Preview).find(L"--launcher-fallback=") == std::wstring::npos);
    REQUIRE(IsWindowVisible(app.Get(AddProgram)) && IsWindowVisible(app.Get(OpenCompanions)));
    const auto previewBeforeFolder = app.Text(Preview);
    const auto revisionBeforeFolder = app.editRevision;
    SendMessageW(app.Get(OpenCompanions), BM_CLICK, 0, 0);
    REQUIRE(folderCalls == 1 && lastFolder == setup::Join(root, L"StartupApps"));
    REQUIRE(GetFileAttributesW(lastFolder.c_str()) != INVALID_FILE_ATTRIBUTES);
    REQUIRE(app.Text(Preview) == previewBeforeFolder && app.editRevision == revisionBeforeFolder);
    folderCalls = 0; // Subsequent counts cover ownership-error handoffs only.
    REQUIRE((GetWindowLongPtrW(app.Get(Directory), GWL_STYLE) & WS_VISIBLE) != 0);
    REQUIRE(!(GetWindowLongPtrW(app.Get(Startup), GWL_STYLE) & WS_VISIBLE));
    REQUIRE(!(GetWindowLongPtrW(app.Get(Desktop), GWL_STYLE) & WS_VISIBLE));
    app.Set(Directory, L"D:\\Applications\\ChatGPT Launcher");
    app.Set(Extra, L"--label=\"中文 空格\"");
    REQUIRE(app.Options().directory == L"D:\\Applications\\ChatGPT Launcher");
    REQUIRE(app.Text(Preview).find(L"--label=\"中文 空格\"") != std::wstring::npos);
    REQUIRE(Capture(app, setup::Join(folder, L"setup-advanced.png").c_str()));
    const UINT originalDpi = app.dpi;
    app.dpi = 144; app.Theme(1);
    SetWindowPos(app.window, nullptr, 0, 0, 1080, 1218, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    app.Layout();
    REQUIRE(FooterAligned(app));
    REQUIRE(PartialSurfaceMatches(app, app.body));
    REQUIRE(Capture(app, setup::Join(folder, L"setup-dark-150.png").c_str()));
    for (UINT scale : {96u, 120u, 144u, 192u}) {
        app.dpi = scale; app.Theme(0); app.motionEnabled = false;
        SetWindowPos(app.window, nullptr, 0, 0, app.S(620), app.S(812), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        app.Layout();
        REQUIRE(LabelsFit(app) && FooterAligned(app));
        app.Command(Advanced, BN_CLICKED);
        REQUIRE(!app.advanced && LabelsFit(app));
        if (scale == 192) REQUIRE(Capture(app, setup::Join(folder, L"setup-narrow-200.png").c_str()));
        const bool proxyEnabled = app.Checked(Proxy);
        app.Check(Proxy, true); app.Refresh(false);
        REQUIRE(LabelsFit(app));
        REQUIRE(PartialSurfaceMatches(app, app.body));
        RECT row{}, question{};
        GetWindowRect(app.Get(CodexEnv), &row); GetWindowRect(app.Get(CodexEnvHelp), &question);
        HDC measure = GetDC(app.Get(CodexEnv)); HGDIOBJ previousFont = SelectObject(measure, app.fonts[0]); SIZE label{};
        const auto caption = app.Text(CodexEnv);
        GetTextExtentPoint32W(measure, caption.c_str(), static_cast<int>(caption.size()), &label);
        SelectObject(measure, previousFont); ReleaseDC(app.Get(CodexEnv), measure);
        REQUIRE(question.left >= row.left + label.cx && question.right <= row.right - app.S(62));
        REQUIRE(abs((row.top + row.bottom) - (question.top + question.bottom)) <= 1);
        if (scale == 192) REQUIRE(Capture(app, setup::Join(folder, L"setup-env-narrow-200.png").c_str()));
        app.Check(Proxy, proxyEnabled); app.Refresh(false);
        app.Command(Advanced, BN_CLICKED);
    }
    app.dpi = originalDpi; app.Theme(0); app.motionEnabled = false;
    SetWindowPos(app.window, nullptr, 0, 0, 720, 812, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    app.Command(Advanced, BN_CLICKED);
    REQUIRE(!app.advanced && app.Options().directory == L"D:\\Applications\\ChatGPT Launcher");
    REQUIRE(!IsWindowVisible(app.Get(AddProgram)) && !IsWindowVisible(app.Get(OpenCompanions)));
    REQUIRE(app.Text(Preview).find(L"--label=\"中文 空格\"") != std::wstring::npos);
    // Reproduce short-window scrolling and verify movement without rebuilding the layout.
    SetWindowPos(app.window, nullptr, 0, 0, 720, 510, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    app.Layout();
    REQUIRE(FooterAligned(app));
    const unsigned layouts = app.layoutPasses;
    RECT before{}, after{}; GetWindowRect(app.Get(Preview), &before);
    const auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < 300; ++i) app.ScrollTo(i % 2 ? 0 : 160);
    app.ScrollTo(160); GetWindowRect(app.Get(Preview), &after);
    REQUIRE(app.layoutPasses == layouts && before.top - after.top == 160);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    REQUIRE(PartialSurfaceMatches(app, app.body));
    REQUIRE(Capture(app, setup::Join(folder, L"setup-scroll.png").c_str()));
    const std::wstring savedFooter = app.Text(Footer);
    app.Set(Footer, L"当前部署目录无法写入。请在高级设置中选择另一个目录，原文件不会被覆盖。");
    REQUIRE(Capture(app, setup::Join(folder, L"setup-footer-message.png").c_str()));
    app.Set(Footer, savedFooter);
    // Existing saved preferences override first-run defaults.
    setup::Loaded saved; saved.hasSettings = true; saved.options.directory = root;
    saved.options.startup = false; saved.options.silent = false;
    app.RestoreOptions(saved);
    REQUIRE(!app.Checked(Startup) && !app.Checked(Silent) && app.Text(Preview).empty());
    REQUIRE(app.Text(State).find(L"启动器缺失") != std::wstring::npos);
    saved.deployed = true; saved.deployedVersion = L"2.3.4.5";
    app.RestoreOptions(saved);
    REQUIRE(app.Text(State).find(L"已部署 v2.3.4.5") == 0);
    app.Set(Directory, setup::Join(root, L"not-saved")); app.Refresh(true);
    REQUIRE(app.Text(State).find(L"已部署 v2.3.4.5") == 0); // Editing does not pretend the new directory is deployed.
    saved.deployedVersion.clear(); app.RestoreOptions(saved);
    REQUIRE(app.Text(State).find(L"版本无法识别") != std::wstring::npos);
    saved.deployed = false; app.RestoreOptions(saved);
    REQUIRE(!IsWindowEnabled(app.Get(Silent)));
    REQUIRE(!disableCalls && !settingsCalls && !reminderCalls); // UI edits alone do not change the OS.
    REQUIRE(!codexCloseCalls);
    // Exercise the actual worker and file commit; only registry/Settings/reminder endpoints are replaced.
    HANDLE payloadFile = CreateFileW(setup::Join(folder, L"..\\outputs\\ChatGPTProxyLauncher.exe").c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(payloadFile != INVALID_HANDLE_VALUE);
    std::vector<BYTE> payload(GetFileSize(payloadFile, nullptr)); DWORD read = 0;
    REQUIRE(ReadFile(payloadFile, payload.data(), static_cast<DWORD>(payload.size()), &read, nullptr));
    CloseHandle(payloadFile); REQUIRE(read == payload.size());
    app.payload = {payload.data(), payload.size()};
    app.Check(Startup, true);
    app.Check(Proxy, true); app.Set(Port, L"12345"); app.Refresh(true);
    SendMessageW(app.Get(Desktop), BM_CLICK, 0, 0);
    failWorkerTimer = true;
    app.Command(ApplyButton, BN_CLICKED);
    REQUIRE(!app.busy && !app.worker.joinable() && !app.pendingSave);
    failWorkerTimer = false;
    dropCompletionMessages = true;
    app.Command(ApplyButton, BN_CLICKED); REQUIRE(WaitForSave(app));
    dropCompletionMessages = false;
    REQUIRE(!app.pendingSave && !app.worker.joinable() && !KillTimer(app.window, WorkerTimer));
    SendMessageW(app.window, SavedMessage, 0, 0);
    SendMessageW(app.window, SavedMessage, 0, 0); // Duplicate notifications carry no pointer/ownership.
    REQUIRE(app.Checked(Desktop) && IsWindowEnabled(app.Get(Desktop)));
    REQUIRE(GetFileAttributesW(app.paths.codexEnvFile.c_str()) != INVALID_FILE_ATTRIBUTES);
    REQUIRE(storedCodexEnv == 1 && app.Checked(CodexEnv));
    REQUIRE(codexCloseCalls == 1 && envSavedBeforeClose && app.Text(Footer).find(L"已退出 ChatGPT") != std::wstring::npos);
    setup::Loaded versionState; REQUIRE(setup::Load(app.paths, versionState) && !versionState.deployedVersion.empty());
    REQUIRE(app.Checked(CloudCodex) && versionState.options.cloudCodex);
    REQUIRE(app.Text(State).find(L"已部署 v" + versionState.deployedVersion) == 0);
    app.ScrollTo(0);
    REQUIRE(Capture(app, setup::Join(folder, L"setup-version.png").c_str()));
    REQUIRE(lastDialog.find(L"重新打开 ChatGPT") != std::wstring::npos && app.Text(Footer).find(L"重新打开 ChatGPT") != std::wstring::npos);
    setup::Link desktopLink;
    REQUIRE(setup::ReadLink(app.paths.desktopLink, desktopLink) && desktopLink.target == app.savedTarget);
    REQUIRE(disableCalls == 1 && settingsCalls == 1 && reminderCalls == 1);
    REQUIRE(settingsAfterReminder && !app.busy && !app.dirty && app.savedThisSession);
    REQUIRE(!IsWindowEnabled(app.Get(Silent)) && !app.Checked(Silent));
    REQUIRE(!IsWindowEnabled(app.Get(ApplyButton)) && app.Text(ApplyButton) == L"已保存");
    REQUIRE(IsWindowEnabled(app.Get(CloseButton)) && app.Text(CloseButton) == L"完成");
    REQUIRE(GetFocus() == app.Get(CloseButton));
    app.Command(ApplyButton, BN_CLICKED);
    REQUIRE(!app.busy && disableCalls == 1 && settingsCalls == 1 && reminderCalls == 1);
    // Manual startup review is advisory, and edits after it do not repeat the reminder.
    app.Set(Extra, L"--test-option"); app.Refresh(true);
    SendMessageW(app.Get(CodexEnv), BM_CLICK, 0, 0);
    SendMessageW(app.Get(CloudCodex), BM_CLICK, 0, 0);
    REQUIRE(IsWindowEnabled(app.Get(ApplyButton)));
    app.Command(ApplyButton, BN_CLICKED);
    REQUIRE(app.busy && !IsWindowEnabled(app.Get(CloudCodex)) && !IsWindowEnabled(app.Get(CloudCodexHelp)));
    REQUIRE(WaitForSave(app));
    REQUIRE(disableCalls == 1 && settingsCalls == 1 && reminderCalls == 1 && !app.dirty);
    REQUIRE(!app.Checked(CodexEnv) && storedCodexEnv == 0);
    REQUIRE(!app.Checked(CloudCodex) && IsWindowEnabled(app.Get(CloudCodex)));
    REQUIRE(setup::Load(app.paths, versionState) && !versionState.options.cloudCodex);
    REQUIRE(codexCloseCalls == 1);
    // A preference failure must not undo the completed deployment or flip the visible choice.
    envWriteResult = ERROR_ACCESS_DENIED;
    SendMessageW(app.Get(ProtocolSocks), BM_CLICK, 0, 0);
    SendMessageW(app.Get(CodexEnv), BM_CLICK, 0, 0);
    app.Command(ApplyButton, BN_CLICKED); REQUIRE(WaitForSave(app));
    REQUIRE(app.Checked(CodexEnv) && storedCodexEnv == 0 && !app.dirty);
    REQUIRE(!app.Checked(CloudCodex) && !IsWindowEnabled(app.Get(CloudCodex)));
    REQUIRE(setup::Load(app.paths, versionState) && versionState.options.protocol == L"socks5" && !versionState.options.cloudCodex);
    REQUIRE(app.Text(Footer).find(L"未能记住") != std::wstring::npos);
    envWriteResult = ERROR_SUCCESS;
    REQUIRE(setup::ReadLink(app.paths.desktopLink, desktopLink) && desktopLink.arguments == app.Text(Preview));
    SendMessageW(app.Get(Desktop), BM_CLICK, 0, 0);
    setup::Loaded deployed; REQUIRE(setup::Load(app.paths, deployed) && deployed.deployed && deployed.options.startup);
    app.Check(Startup, false); app.Refresh(true);
    closeResult = setup::ChatGPTCloseResult::NeedsManualExit;
    app.Command(ApplyButton, BN_CLICKED); REQUIRE(WaitForSave(app));
    REQUIRE(app.Text(Footer).find(L"请手动退出") != std::wstring::npos && !app.dirty);
    REQUIRE(disableCalls == 1 && settingsCalls == 1 && reminderCalls == 1);
    REQUIRE(!app.Checked(Desktop) && GetFileAttributesW(app.paths.desktopLink.c_str()) == INVALID_FILE_ATTRIBUTES);
    app.Check(Startup, true); app.Refresh(true); app.payload = {};
    const unsigned closeBeforeFailure = codexCloseCalls;
    app.Command(ApplyButton, BN_CLICKED); REQUIRE(WaitForSave(app));
    REQUIRE(codexCloseCalls == closeBeforeFailure);
    REQUIRE(GetFocus() == app.Get(ApplyButton));
    REQUIRE(disableCalls == 1 && settingsCalls == 1 && reminderCalls == 2);
    REQUIRE(!IsWindowEnabled(app.Get(Silent)) && !app.Checked(Silent));
    REQUIRE(folderCalls == 0); // Neither success nor unrelated errors open Explorer.
    // Actual EXE ownership failure propagates its directory through the worker to the UI.
    const std::wstring conflictDirectory = setup::Join(root, L"冲突 目录");
    REQUIRE(CreateDirectoryW(conflictDirectory.c_str(), nullptr));
    HANDLE foreign = CreateFileW(setup::Join(conflictDirectory, setup::LauncherName).c_str(), GENERIC_WRITE,
        0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(foreign != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    const BOOL wrote = WriteFile(foreign, "test", 4, &written, nullptr); CloseHandle(foreign);
    REQUIRE(wrote && written == 4);
    app.payload = {payload.data(), payload.size()}; app.Set(Directory, conflictDirectory);
    app.Command(ApplyButton, BN_CLICKED); REQUIRE(WaitForSave(app));
    REQUIRE(folderCalls == 1 && lastFolder == conflictDirectory && folderRequestValid);
    REQUIRE(disableCalls == 1 && settingsCalls == 1);
    // Shortcut location and Explorer failure are passed through without parsing error text.
    auto failure = std::make_unique<Completion>();
    const std::wstring shortcutDirectory = setup::Join(root, L"启动 文件夹");
    failure->result = {ERROR_ALREADY_EXISTS, L"Shortcut conflict", shortcutDirectory};
    openFolderSucceeds = false;
    const unsigned dialogsBefore = reminderCalls;
    app.FinishSave(std::move(failure));
    REQUIRE(folderCalls == 2 && lastFolder == shortcutDirectory && folderRequestValid);
    REQUIRE(reminderCalls == dialogsBefore + 2 && lastDialog.find(shortcutDirectory) != std::wstring::npos);
    REQUIRE(lastDialog.find(L"无法打开文件夹") != std::wstring::npos);
    // Even an ERROR_ALREADY_EXISTS without an ownership location must not open a folder.
    ShowSetupError(app.window, {ERROR_ALREADY_EXISTS, L"Other error"}, L"Test");
    REQUIRE(folderCalls == 2);
    // A Settings launch failure must never trap an already successful deployment.
    auto savedWithSettingsFailure = std::make_unique<Completion>();
    savedWithSettingsFailure->checkStartup = true;
    settingsError = ERROR_ACCESS_DENIED;
    app.FinishSave(std::move(savedWithSettingsFailure));
    REQUIRE(!app.busy && !app.dirty && IsWindowEnabled(app.Get(CloseButton)));
    REQUIRE(app.Text(CloseButton) == L"完成" && app.Text(ApplyButton) == L"已保存");
    REQUIRE(lastDialog.find(L"配置已保存") != std::wstring::npos);
    const unsigned finalReminders = reminderCalls, finalSettings = settingsCalls;
    app.Command(ApplyButton, BN_CLICKED);
    REQUIRE(!app.busy && reminderCalls == finalReminders && settingsCalls == finalSettings);
    REQUIRE(GetFocus() == app.Get(CloseButton));
    MSG finishKey{}; finishKey.hwnd = GetFocus(); finishKey.message = WM_KEYDOWN; finishKey.wParam = VK_RETURN;
    REQUIRE(IsDialogMessageW(app.window, &finishKey));
    REQUIRE(!IsWindow(app.window) && reminderCalls == finalReminders);
    {
        automation::Handle proxyEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        automation::Handle proxyStarted(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        automation::Handle saveEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        automation::Handle saveStarted(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        REQUIRE(proxyEvent && proxyStarted && saveEvent && saveStarted);
        automation::Handle checkStarted(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        REQUIRE(checkStarted);
        // All event handles outlive the worker-owning app, including on an early return.
        App closingApp; closingApp.instance = app.instance; closingApp.paths = app.paths; closingApp.payload = app.payload;
        REQUIRE(CreateWindowExW(0, L"SetupTestWindow", L"Worker lifetime test", WS_OVERLAPPEDWINDOW,
            -20000, -20000, 720, 812, nullptr, nullptr, app.instance, &closingApp));
        proxyGate = proxyEvent.value; proxyEntered = proxyStarted.value;
        saveGate = saveEvent.value; saveEntered = saveStarted.value;
        closingApp.Check(Proxy, true); closingApp.Check(CodexEnv, true); closingApp.Check(Startup, false);
        closingApp.Set(Directory, root); closingApp.Set(Port, L"");
        closingApp.DetectPort(); REQUIRE(closingApp.detectingPort);
        closingApp.Set(Port, L"12345"); closingApp.BeginSave(); REQUIRE(closingApp.busy);
        updateGate = proxyGate; updateEntered = checkStarted.value;
        closingApp.CheckUpdates(false);
        HANDLE workerStartedEvents[]{proxyEntered, saveEntered, updateEntered};
        REQUIRE(WaitForMultipleObjects(3, workerStartedEvents, TRUE, 5000) == WAIT_OBJECT_0);
        std::thread releaseWorkers([&] {
            const auto deadline = GetTickCount64() + 2000;
            while (!closingApp.stopUpdates.load() && GetTickCount64() < deadline) Sleep(1);
            SetEvent(proxyGate); SetEvent(saveGate);
        });
        DestroyWindow(closingApp.window); // System/owner teardown may bypass WM_CLOSE's busy guard.
        releaseWorkers.join();
        REQUIRE(closingApp.closing && !closingApp.window && !closingApp.pendingSave);
        REQUIRE(!closingApp.worker.joinable() && !closingApp.portWorker.joinable());
        REQUIRE(!closingApp.updateWorker.joinable() && closingApp.stopUpdates.load());
        REQUIRE(!updateTimedOut && updateCancelled);
        updateGate = updateEntered = proxyGate = proxyEntered = saveGate = saveEntered = nullptr;
    }
    puts("PASS worker ownership: lost messages, duplicate notifications, timer failure, idle timer cleanup and concurrent save/detection/update during window teardown");
    REQUIRE(GuiInstanceTests() == 0);
    printf("PASS UI defaults, button repaint after captions/styles/state and 120 toggles, live preview, secondary page, retained fields, 301 scrolls without relayout (%lld ms), saved-state restore and Settings handoff (mocked)\n", milliseconds);
    puts("PASS dirty-region buffers and pixel-identical partial/full surface painting across themes, scaling and scrolling");
    puts("PASS save focus: successful completion selects Done, failures select Save, Enter closes after success");
    puts("PASS unavailable silent switch stays disabled across edits, restore and save success/failure; Tab skips it and saved values are retained");
    puts("PASS three font sizes, interruptible 150 ms motion, stopped idle timer, reduced motion and high contrast");
    puts("PASS dark default, independent theme preference and write failure (mock registry); owner-drawn protocol selection, arrows, Space, Tab stops and rendering");
    puts("PASS Codex env defaults, expansion, help hit target/text, 100-200 percent layout, isolated save, preference persistence/failure and restart reminder");
    puts("PASS deployed version display, unknown/missing state, unsaved path changes and refresh after actual isolated deployment");
    puts("PASS configurator version, protocol/address tooltips and close request only after successful env save, opt-out and failed-save exclusion (mock close)");
    printf("PASS conflict folder handoff, Unicode/spaces, unrelated errors and Explorer failure fallback (mocked)\n");
    printf("PASS saved state, one startup reminder per session, repeat-save no-op, later edits, Settings-after-reminder and failure recovery\n");
    printf("PASS owner-draw synchronous dispatch, preserved style through Tab/default-button changes, Enter/Space, balanced footer at 100/150 percent and short windows\n");
    {
        App localized; localized.instance = app.instance; localized.paths = app.paths;
        localized.compatibility = true;
        REQUIRE(CreateWindowExW(WS_EX_CONTROLPARENT, L"SetupTestWindow", L"Isolated language test", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            -20000, -20000, 720, 812, nullptr, nullptr, localized.instance, &localized));
        ShowWindow(localized.window, SW_SHOWNOACTIVATE);
        REQUIRE(LanguageTests(localized, folder) == 0);
        localized.isolatedPreview = true; localized.Refresh(false);
        const auto beforeProject = folderCalls;
        localized.Command(ReportButton, BN_CLICKED);
        REQUIRE(!IsWindowEnabled(localized.Get(ReportButton)) && folderCalls == beforeProject);
        localized.Command(ProjectButton, BN_CLICKED);
        REQUIRE(!IsWindowEnabled(localized.Get(ProjectButton)) && folderCalls == beforeProject && !localized.projectPulse);
        const auto beforeTheme = themeWrites;
        const auto beforeLanguage = languageMenuCalls;
        localized.Command(ThemeToggle, BN_CLICKED); localized.Command(LanguageButton, BN_CLICKED);
        localized.Command(ApplyButton, BN_CLICKED); localized.Command(AddProgram, BN_CLICKED);
        localized.Command(OpenCompanions, BN_CLICKED); localized.DetectPort();
        REQUIRE(themeWrites == beforeTheme && languageMenuCalls == beforeLanguage && !localized.busy && !localized.detectingPort);
        REQUIRE(!IsWindowEnabled(localized.Get(ApplyButton)) && !IsWindowEnabled(localized.Get(Port)) && !IsWindowEnabled(localized.Get(CloudCodex)));
        puts("PASS compatibility labels/layout in three languages and isolated preview blocks writes/system actions");
    }
    return 0;
}
static int RunBaseline(PCWSTR folder) {
    // Use the same native UI and the existing system-operation substitutes.
    App app; app.instance = GetModuleHandleW(nullptr);
    const auto root = setup::Join(folder, L"ui-baseline-" + std::to_wstring(GetCurrentProcessId()));
    app.paths = {root, setup::Join(root, L"startup.lnk"), setup::Join(root, L"settings.lnk"),
        setup::Join(root, L"desktop.lnk"), setup::Join(root, L"codex.env"),
        setup::Join(root, L"legacy-startup.lnk"), setup::Join(root, L"legacy-desktop.lnk")};
    WNDCLASSEXW cls{}; cls.cbSize = sizeof(cls); cls.hInstance = app.instance;
    cls.lpfnWndProc = WindowProc; cls.lpszClassName = L"SetupBaselineWindow";
    REQUIRE(RegisterClassExW(&cls));
    cls.lpfnWndProc = BodyProc; cls.lpszClassName = L"ChatGPTSetupBody";
    REQUIRE(RegisterClassExW(&cls));
    REQUIRE(CreateWindowExW(WS_EX_CONTROLPARENT, L"SetupBaselineWindow", L"Isolated native baseline",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, -20000, -20000, 640, 600, nullptr, nullptr, app.instance, &app));
    ShowWindow(app.window, SW_SHOWNOACTIVATE); UpdateWindow(app.window);
    FILETIME created{}, exited{}, kernel{}, user{}, painted{};
    REQUIRE(GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user));
    GetSystemTimeAsFileTime(&painted);
    auto ticks = [](FILETIME t) { return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    const auto ready = (ticks(painted) - ticks(created)) / 10000;
    const auto deadline = GetTickCount64() + 60000;
    while (GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        const auto now = GetTickCount64();
        if (now < deadline) MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(deadline - now), QS_ALLINPUT);
    }
    PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory);
    REQUIRE(K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)));
    REQUIRE(!app.busy && !app.detectingPort && proxyCalls == 0 && disableCalls == 0 && codexCloseCalls == 0);
    REQUIRE(!KillTimer(app.window, WorkerTimer));
    REQUIRE(GetFileAttributesW(root.c_str()) == INVALID_FILE_ATTRIBUTES);
    DestroyWindow(app.window);
    printf("{\"readyMs\":%llu,\"idleSeconds\":60,\"workingSetBytes\":%zu,\"privateBytes\":%zu,\"businessTimer\":false}\n",
        ready, memory.WorkingSetSize, memory.PrivateUsage);
    return 0;
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 2 && !(argc == 3 && !wcscmp(argv[2], L"--benchmark"))) return 2;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput input; ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 3;
    BufferedPaintInit();
    const int result = argc == 3 ? RunBaseline(argv[1]) : RunTests(argv[1]);
    BufferedPaintUnInit(); Gdiplus::GdiplusShutdown(token); CoUninitialize();
    return result;
}
