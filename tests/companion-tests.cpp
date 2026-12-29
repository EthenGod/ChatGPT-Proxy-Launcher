// SPDX-License-Identifier: GPL-3.0-only
#include "../src/AutomationIO.h"

// Simulate a slow environment snapshot without sleeping or depending on enumeration order.
static thread_local ULONGLONG dispatchClock = 0, environmentReadyAt = 0;
static thread_local unsigned environmentReads = 0;
static ULONGLONG WINAPI TestDispatchClock() { return dispatchClock ? dispatchClock : GetTickCount64(); }
static LPWCH WINAPI TestDispatchEnvironment() {
    ++environmentReads;
    if (environmentReadyAt) dispatchClock = environmentReadyAt;
    return GetEnvironmentStringsW();
}
#define GetTickCount64 TestDispatchClock
#define GetEnvironmentStringsW TestDispatchEnvironment
#include "../src/StartupApps.cpp"
#undef GetEnvironmentStringsW
#undef GetTickCount64
#include "../src/ChatGPTProxyLauncher.cpp"
#include "../src/SetupCore.h"
#include <chrono>
#include <cstdio>
#include <thread>

// Exercise the production dispatch and CreateProcess functions in isolated folders.
void RepairTaskbarShortcut(PCWSTR) noexcept {}
// This suite imports the launcher's process builder, not its automation entry points.
std::wstring chain::RootDirectory() { return {}; }
void chain::NotifyLaunch(const RunOptions&, notice::Stage, DWORD,const automation::Json*,DWORD) noexcept {}
automation::Json chain::Run(RunOptions&, PCWSTR, companions::Start) { return {}; }
int chain::Invocation::Parse(PCWSTR raw) noexcept { forwarded = raw; return 0; }
int chain::Invocation::Info() noexcept { return 20; }
int chain::Invocation::Finish(DWORD, automation::Json*) noexcept { return 70; }
#define REQUIRE(c) do { if (!(c)) { printf("FAIL companion line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static unsigned attempts = 0, started = 0;
static DWORD CountStart(PCWSTR exe, PCWSTR args, PCWSTR cwd, int show, PWSTR environment) {
    ++attempts;
    DWORD result = StartApplication(exe, args, cwd, show, environment);
    if (!result) ++started;
    return result;
}
static bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
static bool Touch(PCWSTR path) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h); return true;
}
static bool WriteScript(const std::wstring& path, const char* contents) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0, size = static_cast<DWORD>(strlen(contents));
    const bool ok = WriteFile(h, contents, size, &written, nullptr) && size == written;
    CloseHandle(h); return ok;
}
static bool MakeShortcut(const std::wstring& path, const std::wstring& target, PCWSTR args, const std::wstring& cwd) {
    Microsoft::WRL::ComPtr<IShellLinkW> shell; Microsoft::WRL::ComPtr<IPersistFile> persist;
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(target.c_str());
    if (!item) return false;
    const bool bound = SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell)))
        && SUCCEEDED(shell->SetIDList(item));
    CoTaskMemFree(item);
    return bound && SUCCEEDED(shell->SetArguments(args))
        && SUCCEEDED(shell->SetWorkingDirectory(cwd.c_str()))
        && SUCCEEDED(shell->QueryInterface(IID_PPV_ARGS(&persist))) && SUCCEEDED(persist->Save(path.c_str(), TRUE));
}
static int Scripts(const std::wstring& root, PCWSTR self) {
    setup::Paths paths{setup::Join(root, L"scripts"), {}, {}, {}};
    std::wstring folder;
    REQUIRE(setup::EnsureCompanionFolder(paths, folder));
    const auto bat = setup::Join(folder, L"直接 & %PATH% !.BAT"), cmd = setup::Join(root, L"工具 & %TEMP% !.CmD");
    const auto ps = setup::Join(root, L"插件 ' & 空格.PS1"), lnk = setup::Join(root, L"自定义入口.LNK");
    REQUIRE(WriteScript(bat, "@echo off\r\n> bat.ok echo ok\r\n"));
    REQUIRE(WriteScript(cmd, "@echo off\r\n> cmd.ok echo ok\r\n"));
    REQUIRE(WriteScript(ps, "param([string]$value)\r\nif ($value -ceq 'two words') { Set-Content -LiteralPath ps.ok -Value ok }\r\n"));
    REQUIRE(setup::AddCompanionProgram(paths, bat));
    const auto addCmd = setup::AddCompanionProgram(paths, cmd);
    if (!addCmd) printf("Add CMD failed: %lu\n", addCmd.code);
    REQUIRE(addCmd);
    const auto plainPS = setup::Join(folder, L"direct.ps1");
    REQUIRE(WriteScript(plainPS, "Set-Content -LiteralPath direct-ps.ok -Value ok\r\n"));
    REQUIRE(MakeShortcut(lnk, ps, L"\"two words\"", folder));
    REQUIRE(setup::AddCompanionProgram(paths, lnk) && setup::AddCompanionProgram(paths, lnk));
    const auto imported = setup::Join(folder, L"自定义入口.lnk");
    setup::Link info;
    REQUIRE(setup::ReadLink(imported, info) && info.target == ps && info.arguments == L"\"two words\"" && info.directory == folder);
    REQUIRE(MakeShortcut(lnk, ps, L"\"different settings\"", folder));
    REQUIRE(!setup::AddCompanionProgram(paths, lnk));
    REQUIRE(MakeShortcut(lnk, cmd, L"& echo unexpected", folder));
    REQUIRE(!setup::AddCompanionProgram(paths, lnk));
    REQUIRE(MakeShortcut(setup::Join(folder, L"unsupported-args.lnk"), cmd, L"& echo unexpected", folder));
    // Local unsigned fixtures only. This sets policy for this isolated test process and its children.
    // The production launcher never sets or overrides execution policy.
    REQUIRE(SetEnvironmentVariableW(L"PSExecutionPolicyPreference", L"RemoteSigned"));
    attempts = started = 0;
    companions::RunFolder(folder, self, CountStart);
    REQUIRE(attempts == 4 && started == 4);
    const auto end = GetTickCount64() + 15000;
    auto done = [&] { return Exists(setup::Join(folder, L"bat.ok")) && Exists(setup::Join(root, L"cmd.ok"))
        && Exists(setup::Join(folder, L"ps.ok")) && Exists(setup::Join(folder, L"direct-ps.ok")); };
    while (!done() && GetTickCount64() < end) Sleep(20);
    REQUIRE(done());
    puts("PASS BAT/CMD/PS1 dispatch, literal paths with special characters, LNK import, preserved arguments and working directory, collision protection.");
    return 0;
}
struct Invocation { std::wstring host, args, cwd; };
static std::vector<Invocation> invocations;
static DWORD Record(PCWSTR host, PCWSTR args, PCWSTR cwd, int, PWSTR) {
    invocations.push_back({host, args, cwd ? cwd : L""});
    return 0;
}
static int MoreFormats(const std::wstring& root, PCWSTR self, bool liveWsh) {
    setup::Paths paths{setup::Join(root, L"more"), {}, {}, {}};
    std::wstring folder;
    REQUIRE(setup::EnsureCompanionFolder(paths, folder));
    const auto bin = setup::Join(root, L"fixture runtimes");
    REQUIRE(CreateDirectoryW(bin.c_str(), nullptr));
    // Never depend on, install or run a real third-party runtime in the standard test suite.
    REQUIRE(SetEnvironmentVariableW(L"PATH", L".;relative"));
    const auto python = setup::Join(root, L"plugin.test.PY");
    REQUIRE(Touch(python.c_str()));
    auto missing = setup::AddCompanionProgram(paths, python);
    REQUIRE(!missing && missing.message.find(L"python.exe") != std::wstring::npos);
    REQUIRE(!Exists(setup::Join(folder, L"plugin.test.lnk")));
    for (PCWSTR name : {L"python.exe", L"pythonw.exe", L"node.exe", L"java.exe"})
        REQUIRE(Touch(setup::Join(bin, name).c_str()));
    const auto first = setup::Join(root, L"优先 目录");
    const auto firstNode = setup::Join(first, L"node.exe");
    REQUIRE(CreateDirectoryW(first.c_str(), nullptr) && Touch(firstNode.c_str()));
    const auto search = L";.;relative;\"\";\"" + first + L"\";;" + bin + L";";
    REQUIRE(SetEnvironmentVariableW(L"PATH", search.c_str()));
    REQUIRE(companions::FindHost(companions::Kind::Node) == firstNode);
    REQUIRE(companions::FindHost(companions::Kind::Python) == setup::Join(bin, L"python.exe"));
    REQUIRE(SetEnvironmentVariableW(L"PATH", (L"\"" + first + L";" + bin + L"\"").c_str()));
    REQUIRE(companions::FindHost(companions::Kind::Node).empty());
    REQUIRE(SetEnvironmentVariableW(L"PATH", (L".;\"" + bin + L"\"").c_str()));
    struct Case { PCWSTR file; PCWSTR host; PCWSTR prefix; };
    const Case cases[] = {
        {L"plugin.test.PY", L"python.exe", L""}, {L"gui.PyW", L"pythonw.exe", L""},
        {L"common.cjs", L"node.exe", L""}, {L"module.MJS", L"node.exe", L""},
        {L"插件 & app.jar", L"java.exe", L"-jar "}
    };
    for (auto& c : cases) {
        auto path = setup::Join(root, c.file);
        if (path != python) REQUIRE(Touch(path.c_str()));
        REQUIRE(setup::AddCompanionProgram(paths, path));
    }
    REQUIRE(Exists(setup::Join(folder, L"plugin.test.lnk")));
    const auto custom = setup::Join(root, L"custom.lnk");
    REQUIRE(MakeShortcut(custom, python, L"\"中文 参数\" \"\"", bin));
    REQUIRE(setup::AddCompanionProgram(paths, custom));
    const auto longArgs = std::wstring(8192, L'x') + L" \"中文 参数\" \"\"";
    REQUIRE(MakeShortcut(setup::Join(folder, L"long.lnk"), python, longArgs.c_str(), L""));
    const auto stale = setup::Join(root, L"moved.py");
    REQUIRE(Touch(stale.c_str()) && setup::AddCompanionProgram(paths, stale));
    REQUIRE(MoveFileW(stale.c_str(), setup::Join(root, L"renamed.py").c_str()));
    companions::RunFolder(folder, self, Record);
    REQUIRE(invocations.size() == 7);
    auto found = [&](const std::wstring& host, const std::wstring& args, const std::wstring& cwd) {
        for (const auto& call : invocations) if (call.host == host && call.args == args && call.cwd == cwd) return true;
        return false;
    };
    for (const auto& c : cases) REQUIRE(found(setup::Join(bin, c.host),
        std::wstring(c.prefix) + L"\"" + setup::Join(root, c.file) + L"\"", root));
    REQUIRE(found(setup::Join(bin,L"python.exe"), L"\"" + python + L"\" \"中文 参数\" \"\"", bin));
    REQUIRE(found(setup::Join(bin,L"python.exe"), L"\"" + python + L"\" " + longArgs, root));
    REQUIRE(SetEnvironmentVariableW(L"PATH", L".;relative")); // Runtime removed after deployment.
    invocations.clear();
    environmentReads = 0;
    companions::RunFolder(folder, self, Record);
    REQUIRE(invocations.empty() && !environmentReads);
    REQUIRE(Touch(setup::Join(folder, L"survives.exe").c_str()));
    companions::RunFolder(folder, self, Record);
    REQUIRE(environmentReads == 1);
    REQUIRE(invocations.size() == 1 && invocations.front().host == setup::Join(folder, L"survives.exe"));
    puts("PASS Python/PYW, Node CJS/MJS and Java JAR: isolated PATH discovery, command lines, missing runtime, preserved link parameters.");

    const auto wsh = companions::FindHost(companions::Kind::Wsh);
    if (wsh.empty()) { REQUIRE(!liveWsh); return 0; }
    setup::Paths windows{setup::Join(root, L"WSH"), {}, {}, {}};
    REQUIRE(setup::EnsureCompanionFolder(windows, folder));
    const auto vb = setup::Join(root, L"中文 & 测试.VbS");
    const auto js = setup::Join(folder, L"classic.Js");
    const auto wsf = setup::Join(root, L"job.WSF");
    REQUIRE(WriteScript(vb, "If WScript.Arguments.Count = 1 Then\r\nIf WScript.Arguments(0) = \"two words\" Then\r\nSet f = CreateObject(\"Scripting.FileSystemObject\").CreateTextFile(\"vb.ok\")\r\nf.Close\r\nEnd If\r\nEnd If\r\n"));
    REQUIRE(WriteScript(js, "new ActiveXObject('Scripting.FileSystemObject').CreateTextFile('js.ok').Close();"));
    REQUIRE(WriteScript(wsf, "<?xml version=\"1.0\"?>\r\n<job id=\"main\">\r\n<script language=\"JScript\">\r\nnew ActiveXObject('Scripting.FileSystemObject').CreateTextFile('wsf.ok').Close();\r\n</script>\r\n</job>"));
    REQUIRE(MakeShortcut(custom, vb, L"\"two words\"", folder));
    REQUIRE(setup::AddCompanionProgram(windows, custom) && setup::AddCompanionProgram(windows, wsf));
    invocations.clear();
    companions::RunFolder(folder, self, Record);
    REQUIRE(invocations.size() == 3 && found(wsh, L"//Nologo \"" + vb + L"\" \"two words\"", folder)
        && found(wsh, L"//Nologo \"" + js + L"\"", folder) && found(wsh, L"//Nologo \"" + wsf + L"\"", root));
    if (liveWsh) {
        companions::RunFolder(folder, self, CountStart);
        const auto until = GetTickCount64() + 10000;
        auto done = [&] { return Exists(setup::Join(folder, L"vb.ok")) && Exists(setup::Join(folder, L"js.ok")) && Exists(setup::Join(root, L"wsf.ok")); };
        while (!done() && GetTickCount64() < until) Sleep(20);
        REQUIRE(done());
        puts("PASS live WScript: VBScript, JScript and WSF fixtures completed with expected args and cwd.");
    }
    return 0;
}
static PCWSTR ChildValue(PCWSTR environment, PCWSTR name) {
    const size_t n = wcslen(name);
    for (auto p = environment; p && *p; p += wcslen(p) + 1)
        if (!_wcsnicmp(p, name, n) && p[n] == L'=') return p + n + 1;
    return L"";
}
static unsigned isolatedCalls = 0;
static DWORD CheckBatch(PCWSTR, PCWSTR args, PCWSTR cwd, int, PWSTR environment) {
    wchar_t parent[32]{};
    if (cwd && !wcscmp(args, companions::BatchCommand) &&
        !wcscmp(ChildValue(environment, companions::Guard), L"1") &&
        setup::Join(cwd, L"测试 & %PATH%.cmd") == ChildValue(environment, companions::BatchPath) &&
        GetEnvironmentVariableW(companions::BatchPath, parent, _countof(parent)) == 6 && !wcscmp(parent, L"parent") &&
        !GetEnvironmentVariableW(companions::Guard, parent, _countof(parent)))
        ++isolatedCalls;
    return ERROR_ACCESS_DENIED;
}
static DWORD NestedDispatch(PCWSTR host, PCWSTR args, PCWSTR cwd, int show, PWSTR environment) {
    CheckBatch(host, args, cwd, show, environment);
    if (cwd) {
        // The first callback is suspended while another thread dispatches from the same folder.
        std::thread nested([cwd] { companions::RunFolder(cwd, L"ChatGPT.exe", CheckBatch); });
        nested.join();
    }
    CheckBatch(host, args, cwd, show, environment);
    throw std::bad_alloc();
}
static int IsolatedEnvironment(const std::wstring& root) {
    const auto folder = setup::Join(root, L"environment");
    REQUIRE(CreateDirectoryW(folder.c_str(), nullptr));
    REQUIRE(Touch(setup::Join(folder, L"测试 & %PATH%.cmd").c_str()));
    REQUIRE(SetEnvironmentVariableW(companions::BatchPath, L"parent"));
    companions::BatchEnvironment batch;
    for (const auto& path : {L"C:\\a.cmd", L"C:\\aa.cmd", L"D:\\中文.cmd", L"C:\\b.bat",
                             L"C:\\很长的批处理 & %PATH% (script).cmd", L"C:\\c.cmd"}) {
        const auto expected = native::Environment({{companions::Guard, L"1"}, {companions::BatchPath, path}});
        REQUIRE(batch.For(path) == expected);
    }
    // Only exercise the buffer here. Never submit the synthetic paths to cmd.
    companions::BatchEnvironment rotating;
    const auto* original = rotating.For(L"").data();
    REQUIRE(original == rotating.For(L"C:\\short.cmd").data());
    const std::wstring longPath(8192, L'测'), maximum(32767, L'x');
    for (PCWSTR path : {L"C:\\short.cmd", L"", longPath.c_str(), maximum.c_str(), L"",
                        maximum.c_str(), L"C:\\a.bat", longPath.c_str(), L""}) {
        const auto expected = native::Environment({{companions::Guard, L"1"}, {companions::BatchPath, path}});
        const auto& actual = rotating.For(path);
        REQUIRE(actual == expected && actual.size() >= 2 && !actual.back() && !actual[actual.size() - 2]);
    }
    try { companions::RunFolder(folder, L"ChatGPT.exe", NestedDispatch); REQUIRE(false); }
    catch (const std::bad_alloc&) {}
    wchar_t value[32]{};
    REQUIRE(isolatedCalls == 3);
    REQUIRE(GetEnvironmentVariableW(companions::BatchPath, value, _countof(value)) == 6 && !wcscmp(value, L"parent"));
    REQUIRE(!GetEnvironmentVariableW(companions::Guard, value, _countof(value)));
    REQUIRE(SetEnvironmentVariableW(companions::BatchPath, nullptr));
    puts("PASS child-only batch paths and recursion guards across nested dispatch and allocation failure");
    return 0;
}

struct BudgetObserver final : companions::Observer {
    unsigned allowed = 0, exhausted = 0;
    std::vector<DWORD> errors;
    bool Allow(std::wstring_view) override { ++allowed; return true; }
    void Report(PCWSTR, DWORD error) override { errors.push_back(error); }
    void BudgetExhausted() override { ++exhausted; }
};
// Exercise the Shell buffer contract independently of filesystem path limits.
struct LinkFields {
    std::wstring target, cwd, args;
    static HRESULT Copy(const std::wstring& value, PWSTR out, int capacity) {
        if (capacity != 32768) return E_INVALIDARG;
        if (value.empty()) return S_FALSE; // No output, including no NUL.
        std::copy_n(value.c_str(), std::min(value.size() + 1, static_cast<size_t>(capacity)), out);
        return S_OK;
    }
    HRESULT GetPath(PWSTR p, int n, WIN32_FIND_DATAW*, DWORD) { return Copy(target, p, n); }
    HRESULT GetWorkingDirectory(PWSTR p, int n) { return Copy(cwd, p, n); }
    HRESULT GetArguments(PWSTR p, int n) { return Copy(args, p, n); }
};
static DWORD NestedShortcut(PCWSTR host, PCWSTR args, PCWSTR cwd, int show, PWSTR environment) {
    if (cwd) companions::RunFolder(cwd, L"ChatGPT.exe", Record);
    return Record(host, args, cwd, show, environment);
}
static int ShortcutReads(const std::wstring& root) {
    std::vector<wchar_t> text;
    LinkFields link{L"C:\\a.exe", L"C:\\work", std::wstring(32767, L'长')};
    PCWSTR target = nullptr, args = nullptr, cwd = nullptr;
    auto read = [&] { return companions::ReadShortcut(&link, text, target, args, cwd); };
    REQUIRE(read() && link.target == target && link.args == args && link.cwd == cwd);
    REQUIRE(text.size() == 32768 + 2 * MAX_PATH);
    link.target.assign(32767, L't');
    link.cwd.assign(32767, L'd');
    REQUIRE(read() && link.target == target && link.args == args && link.cwd == cwd);
    for (auto field : {&link.target, &link.cwd, &link.args}) {
        field->push_back(L'x'); // Full field with no terminator must be rejected.
        REQUIRE(!read());
        field->pop_back();
    }
    link = {};
    REQUIRE(!read());
    link.target = L"C:\\b.exe";
    REQUIRE(read() && link.target == target && !cwd && !*args);

    const auto outer = setup::Join(root, L"links"), inner = setup::Join(root, L"nested-links");
    const auto a = setup::Join(root, L"较长名称.exe"), b = setup::Join(root, L"b.exe");
    const auto tail = std::wstring(8192, L'x') + L" \"中文 参数\" \"\"";
    REQUIRE(CreateDirectoryW(outer.c_str(), nullptr) && CreateDirectoryW(inner.c_str(), nullptr));
    REQUIRE(Touch(a.c_str()) && Touch(b.c_str()));
    REQUIRE(MakeShortcut(setup::Join(outer, L"long.lnk"), a, tail.c_str(), inner));
    REQUIRE(MakeShortcut(setup::Join(outer, L"short.lnk"), b, L"", L""));
    REQUIRE(MakeShortcut(setup::Join(inner, L"inner.lnk"), b, L"nested", L""));
    REQUIRE(Touch(setup::Join(outer, L"broken.lnk").c_str()));
    BudgetObserver observer;
    companions::RunFolder(outer, L"ChatGPT.exe", NestedShortcut, &observer);
    REQUIRE(observer.allowed == 2 && observer.errors.size() == 3 && !observer.exhausted);
    REQUIRE(std::count(observer.errors.begin(), observer.errors.end(), DWORD{ERROR_BAD_FORMAT}) == 1);
    REQUIRE(invocations.size() == 3);
    unsigned matched = 0;
    for (const auto& call : invocations) {
        if (call.host == a && call.args == tail && call.cwd == inner) matched |= 1;
        if (call.host == b && call.args.empty() && call.cwd.empty()) matched |= 2;
        if (call.host == b && call.args == L"nested" && call.cwd.empty()) matched |= 4;
    }
    REQUIRE(matched == 7);
    invocations.clear();
    puts("PASS full-capacity shortcut fields, empty properties, broken links and nested shortcut dispatch");
    return 0;
}
static unsigned budgetStarts = 0;
static DWORD BudgetStart(PCWSTR, PCWSTR, PCWSTR, int, PWSTR) {
    return ++budgetStarts == 1 ? ERROR_TIMEOUT : ERROR_SUCCESS;
}
static int DispatchBudget(const std::wstring& root) {
    constexpr ULONGLONG deadline = 100;
    environmentReadyAt = deadline;
    for (PCWSTR ext : {L"exe", L"cmd", L"ps1"}) {
        const auto folder = setup::Join(root, std::wstring(L"deadline-") + ext);
        REQUIRE(CreateDirectoryW(folder.c_str(), nullptr));
        REQUIRE(Touch(setup::Join(folder, std::wstring(L"last.") + ext).c_str()));
        dispatchClock = deadline - 1;
        BudgetObserver last;
        companions::RunFolder(folder, L"ChatGPT.exe", BudgetStart, &last, deadline);
        REQUIRE(dispatchClock == deadline && last.allowed == 1 && last.exhausted == 1);
        REQUIRE(last.errors.empty() && !budgetStarts);
    }
    const auto folder = setup::Join(root, L"deadline-exe");
    REQUIRE(Touch(setup::Join(folder, L"another.exe").c_str()));
    dispatchClock = deadline;
    REQUIRE(!companions::HasEntries(folder, deadline));
    dispatchClock = deadline - 1;
    REQUIRE(companions::HasEntries(folder, deadline));
    companions::RunFolder(folder, L"ChatGPT.exe", BudgetStart, nullptr, deadline);
    REQUIRE(!budgetStarts);
    dispatchClock = deadline - 1;
    BudgetObserver first;
    companions::RunFolder(folder, L"ChatGPT.exe", BudgetStart, &first, deadline);
    REQUIRE(first.allowed == 1 && first.exhausted == 1 && first.errors.empty() && !budgetStarts);

    // A Win32 timeout from an attempted launch must not cancel the next entry.
    environmentReadyAt = 0;
    dispatchClock = deadline - 1;
    BudgetObserver running;
    companions::RunFolder(folder, L"ChatGPT.exe", BudgetStart, &running, deadline);
    dispatchClock = 0;
    REQUIRE(running.allowed == 2 && !running.exhausted && budgetStarts == 2);
    REQUIRE(running.errors.size() == 2 && running.errors[0] == ERROR_TIMEOUT && !running.errors[1]);
    puts("PASS ordinary launch deadline after preparation, final entry, no observer and per-entry timeout");
    return 0;
}

static int Suite(PCWSTR work, PCWSTR self, bool liveWsh) {
    const auto root = setup::Join(work, L"companion-test-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(GetCurrentProcessId()));
    REQUIRE(CreateDirectoryW(root.c_str(), nullptr));
    setup::Paths paths{root, {}, {}, {}};
    std::wstring folder = setup::Join(root, companions::Folder);
    auto measure = [&] {
        const auto begin = std::chrono::steady_clock::now();
        for (int i = 0; i < 500; ++i) companions::RunFolder(folder, self, CountStart);
        return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count() / 500;
    };
    const auto missingUs = measure();
    REQUIRE(!Exists(folder) && !attempts);
    REQUIRE(setup::EnsureCompanionFolder(paths, folder));
    const auto emptyUs = measure();
    REQUIRE(!attempts);
    const auto direct = setup::Join(folder, L"直接启动.exe");
    const auto external = setup::Join(root, L"外部 工具.exe");
    const auto shortcut = setup::Join(folder, L"外部 工具.lnk");
    const auto working = setup::Join(root, L"工作 目录");
    REQUIRE(CreateDirectoryW(working.c_str(), nullptr));
    REQUIRE(CopyFileW(self, direct.c_str(), TRUE) && CopyFileW(self, external.c_str(), TRUE));
    REQUIRE(setup::AddCompanionProgram(paths, external) && setup::AddCompanionProgram(paths, external));
    setup::Link link;
    REQUIRE(setup::ReadLink(shortcut, link) && link.target == external && link.directory == root);
    REQUIRE(setup::AddCompanionProgram(paths, direct) && !Exists(setup::Join(folder, L"直接启动.lnk")));
    const auto other = setup::Join(working, L"外部 工具.exe");
    REQUIRE(CopyFileW(self, other.c_str(), TRUE));
    REQUIRE(!setup::AddCompanionProgram(paths, other));
    REQUIRE(setup::ReadLink(shortcut, link) && link.target == external);
    {
        Microsoft::WRL::ComPtr<IShellLinkW> shell; Microsoft::WRL::ComPtr<IPersistFile> persist;
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell))));
        REQUIRE(SUCCEEDED(shell->QueryInterface(IID_PPV_ARGS(&persist))));
        REQUIRE(SUCCEEDED(persist->Load(shortcut.c_str(), STGM_READ)));
        REQUIRE(SUCCEEDED(shell->SetArguments(L"--probe \"中文 参数\" \"\"")));
        REQUIRE(SUCCEEDED(shell->SetWorkingDirectory(working.c_str())));
        REQUIRE(SUCCEEDED(persist->Save(shortcut.c_str(), TRUE)));
    }
    // A program parked by the setup switch must not be dispatched.
    const auto nested = setup::Join(folder, companions::DisabledFolder);
    REQUIRE(CreateDirectoryW(nested.c_str(), nullptr));
    REQUIRE(Touch(setup::Join(nested, L"nested.exe").c_str()));
    REQUIRE(Touch(setup::Join(folder, L"broken.lnk").c_str()));
    REQUIRE(Touch(setup::Join(folder, L"readme.txt").c_str()));
    REQUIRE(Touch(setup::Join(folder, L"bad.exe").c_str()));
    REQUIRE(Touch(setup::Join(folder, L"ChatGPTProxyLauncher.exe").c_str()));
    REQUIRE(Touch(setup::Join(folder, L"ChatGPTLauncherNotice.exe").c_str()));
    REQUIRE(!setup::AddCompanionProgram(paths, setup::Join(folder, L"readme.txt")));
    REQUIRE(SetEnvironmentVariableW(companions::Guard, L"1"));
    companions::RunFolder(folder, self, CountStart);
    REQUIRE(!attempts);
    REQUIRE(SetEnvironmentVariableW(companions::Guard, nullptr));
    companions::RunFolder(folder, self, CountStart);
    REQUIRE(attempts == 3 && started == 2);
    const auto end = GetTickCount64() + 10000;
    while ((!Exists(setup::Join(folder, L"direct.ok")) || !Exists(setup::Join(working, L"link.ok"))) && GetTickCount64() < end) Sleep(10);
    REQUIRE(Exists(setup::Join(folder, L"direct.ok")) && Exists(setup::Join(working, L"link.ok")));
    printf("PASS companion EXE and shortcut launched isolated children; args, cwd, collision, filtering and recursion guard. Missing/empty folder checks: %.1f/%.1f us mean (500 calls; excludes known-folder lookup and process startup).\n", missingUs, emptyUs);
    REQUIRE(IsolatedEnvironment(root) == 0);
    REQUIRE(DispatchBudget(root) == 0);
    REQUIRE(ShortcutReads(root) == 0);
    int result = Scripts(root, self);
    return result ? result : MoreFormats(root, self, liveWsh);
}
int wmain(int argc, wchar_t** argv) {
    if (argc == 2 || (argc == 3 && !wcscmp(argv[2], L"--live-wsh"))) {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
        std::wstring self(32768, L'\0');
        const DWORD n = GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
        const int result = n && n < self.size() ? Suite(argv[1], self.c_str(), argc == 3) : 2;
        CoUninitialize(); return result;
    }
    wchar_t guard[2]{};
    if (GetEnvironmentVariableW(companions::Guard, guard, 2) != 1) return 2;
    if (argc == 1) return Touch(L"direct.ok") ? 0 : 2;
    return argc == 4 && !wcscmp(argv[1], L"--probe") && !wcscmp(argv[2], L"中文 参数") && !*argv[3] && Touch(L"link.ok") ? 0 : 2;
}
