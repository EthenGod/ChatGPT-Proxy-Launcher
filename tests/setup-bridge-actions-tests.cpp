// SPDX-License-Identifier: GPL-3.0-only
#define CGL_COUNT_WORKER_ALLOCATIONS
#include "MemoryFault.h"
#undef CGL_COUNT_WORKER_ALLOCATIONS
#include "SetupBridgeFixture.h"
#include "../src/SetupCommandLine.h"
#include "../src/DeploymentDiscovery.h"
#include "../src/SetupBridge.h"
#include "../src/SetupProgramIcons.h"
#include <shlobj.h>
#include <wrl/client.h>
#include <thread>
#include <stdexcept>
#include <cstdio>
#include <chrono>
#include <algorithm>
#include <array>
#include <atomic>

static int syntheticCommit = -1;
static bool failAfterCommit = false;
static HANDLE saveEntered = nullptr, continueSave = nullptr;
static std::wstring unprobedTarget;
static setup::ui::ProgramDrive simulatedDrive = setup::ui::ProgramDrive::Unverified;
static unsigned targetProbes = 0;
namespace setup::ui {
ProgramDrive TestProgramDrive(const std::wstring& path) {
    return path == unprobedTarget ? simulatedDrive : ClassifyProgramDrive(path);
}
}
static DWORD WINAPI ObservedAttributes(PCWSTR path) {
    if (!unprobedTarget.empty() && unprobedTarget == path) ++targetProbes;
    return GetFileAttributesW(path);
}
namespace setup {
Result UnexpectedSystemPaths(Paths&) { return {ERROR_PATH_NOT_FOUND, L"System folders unavailable"}; }
Result BridgeTestApply(const Paths& paths, const Options& options, Payload payload, std::wstring& target, bool isolated) {
    if (saveEntered) {
        SetEvent(saveEntered);
        if (WaitForSingleObject(continueSave, 30000) != WAIT_OBJECT_0) return {ERROR_TIMEOUT, L"Test save timed out"};
    }
    if (syntheticCommit >= 0) {
        Result result{ERROR_WRITE_FAULT, L"Synthetic write failure"};
        result.commit = static_cast<CommitState>(syntheticCommit);
        return result;
    }
    auto result = Apply(paths, options, payload, target, isolated);
    if (result && failAfterCommit) { memory_fault::armed = true; memory_fault::remaining = 0; }
    return result;
}
}
static std::atomic<bool> rejectShortcutApartment{false};
static std::atomic<unsigned> rejectedApartments{0};
static HRESULT WINAPI TestApartment(LPVOID reserved,DWORD flags) {
    if (rejectShortcutApartment) { ++rejectedApartments; return RPC_E_CHANGED_MODE; }
    return CoInitializeEx(reserved,flags);
}
#define CoInitializeEx TestApartment
#define Apply BridgeTestApply
#define GetPaths UnexpectedSystemPaths
#define ClassifyProgramDrive TestProgramDrive
#define GetFileAttributesW ObservedAttributes
#include "../src/CompanionManifest.h"
// Model two directory entries differing only in extension case without changing NTFS settings.
enum class Duplicate { None, Enabled, Disabled };
static Duplicate duplicateFixture = Duplicate::None;
namespace chain {
static bool TestRegistryOrder(const std::wstring& root, std::vector<Record>& records, std::vector<size_t>& order,
    RegistrationJson registration, ManifestPathFilter canRead, ManifestSnapshots* snapshots, DependencyPlan* plan) {
    if (duplicateFixture == Duplicate::None) return ReadRegistryOrder(root, records, order, registration, canRead, snapshots, plan);
    records = ReadRegistry(root, registration, canRead, snapshots);
    const auto found = std::find_if(records.begin(), records.end(), [](const auto& row) { return row.id == L"org.example.tool"; });
    if (found == records.end()) throw std::runtime_error("Missing duplicate fixture");
    auto copy = *found;
    copy.path.replace(copy.path.size() - 4, 4, L"JSON");
    if (duplicateFixture == Duplicate::Disabled) {
        copy.entry.enabled = false;
        copy.json[L"overrides"][L"enabled"] = Json(false);
    }
    records.insert(found, std::move(copy));
    return SortEntries(records, order, plan);
}
}
#define ReadRegistryOrder TestRegistryOrder
#include "../src/SetupBridge.cpp"
#undef ReadRegistryOrder
#undef GetFileAttributesW
#undef ClassifyProgramDrive
#undef GetPaths
#undef Apply
#undef CoInitializeEx

#define REQUIRE(x) do { if (!(x)) { printf("FAIL actions line %d: %s\n", __LINE__, #x); return 20; } } while (0)
static void Put(const std::wstring& path, const std::string& bytes) {
    automation::Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) throw automation::IoError(GetLastError());
    automation::WriteBytes(file.value, bytes);
}
// Same ownership and lifetime as Rust commit_mcp. The native transaction
// must compare the entire expected document and borrow all three buffers.
static int CheckCommitBuffers(const std::wstring& root) {
    constexpr size_t limit = 1024 * 1024;
    const auto path = setup::Join(root, L"config.toml");
    const std::wstring id(32, L'1');
    auto bytes = [](const std::string& s) { return reinterpret_cast<const uint8_t*>(s.data()); };
    auto wide = [](const std::wstring& s) { return reinterpret_cast<const uint16_t*>(s.c_str()); };
    std::string before(limit, 'b'), after(limit, 'a'), base(limit, 'c');
    after[1024] = '\0';
    Put(path, before);
    uint32_t commit = 0;
    const auto apply = [&] {
        return setup_bridge_commit_mcp(wide(path), wide(id), bytes(before), before.size(), bytes(after),
                                       after.size(), bytes(base), base.size(), &commit);
    };
    before.back() = 'x';
    REQUIRE(apply() == ERROR_RETRY && commit == 0);
    before.back() = 'b';
    REQUIRE(automation::ReadBytes(path, limit) == before);
    size_t allocated = 0;
    const auto start = std::chrono::steady_clock::now();
    {
        memory_fault::Scope count;
        REQUIRE(apply() == ERROR_SUCCESS && commit == 1);
        allocated = memory_fault::bytes;
    }
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - start).count();
    REQUIRE(automation::ReadBytes(path, limit) == after);
    REQUIRE(automation::ReadBytes(path + L".launcher-" + id + L".bak", limit) == base);
    printf("MCP commit 3x1MiB: allocated=%zu time_us=%lld\n", allocated, static_cast<long long>(us));
    REQUIRE(allocated < limit);
    base.push_back('x');
    REQUIRE(apply() == ERROR_INVALID_PARAMETER);
    const std::string empty;
    const std::wstring noBackup;
    REQUIRE(!setup_bridge_commit_mcp(wide(path), wide(noBackup), bytes(after), after.size(),
        bytes(empty), 0, nullptr, 0, &commit) && commit == 1);
    REQUIRE(automation::ReadBytes(path).empty());
    // Rust's Some(&[]) is a request for an empty backup, unlike None.
    const std::wstring emptyId(32, L'2');
    const std::string changed = "# restored\r\n";
    REQUIRE(!setup_bridge_commit_mcp(wide(path), wide(emptyId), bytes(empty), 0, bytes(changed),
        changed.size(), bytes(empty), 0, &commit) && commit == 1);
    REQUIRE(automation::ReadBytes(path) == changed);
    REQUIRE(automation::ReadBytes(path + L".launcher-" + emptyId + L".bak").empty());
    return 0;
}
#include "official-index-tests.h"
#include "github-program-tests.h"
static void PutTestIcon(const std::wstring& path) {
    BITMAPINFOHEADER dib{};
    dib.biSize = sizeof(dib); dib.biWidth = 16; dib.biHeight = 32; dib.biPlanes = 1; dib.biBitCount = 32;
    constexpr DWORD maskBytes = 16 * 4;
    const DWORD entry[] = {sizeof(dib) + 16 * 16 * 4 + maskBytes, 22};
    std::string bytes("\0\0\1\0\1\0\x10\x10\0\0\1\0\x20\0", 14);
    bytes.append(reinterpret_cast<const char*>(entry), sizeof(entry));
    bytes.append(reinterpret_cast<const char*>(&dib), sizeof(dib));
    for (int i = 0; i < 16 * 16; ++i) bytes.append("\x73\xA6\x21\xFF", 4);
    bytes.append(maskBytes, '\0');
    Put(path, bytes);
}
static bool SaveTestLink(const std::wstring& path, const std::wstring& target, const std::wstring& icon,
    const std::wstring& arguments = {}, const std::wstring& directory = {}, PCWSTR marker = nullptr) {
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
        && SUCCEEDED(link->SetPath(target.c_str())) && SUCCEEDED(link->SetArguments(arguments.c_str()))
        && SUCCEEDED(link->SetWorkingDirectory(directory.c_str()))
        && (!marker || SUCCEEDED(link->SetDescription(marker)))
        && (icon.empty() || SUCCEEDED(link->SetIconLocation(icon.c_str(), 0)))
        && SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(path.c_str(), TRUE));
}
static int CheckShortcutGroup(const std::wstring& root, const std::wstring& target, const std::wstring& icon) {
    const auto folder=setup::Join(root,L"mixed-links");
    REQUIRE(CreateDirectoryW(folder.c_str(),nullptr));
    // A full group plus a short tail. Different arguments expose reordered or stale reads.
    for (size_t i=0;i<ShortcutGroup::Limit+3;++i) {
        const auto number=std::to_wstring(1000+i);
        const auto path=setup::Join(folder,number+L".lnk");
        if (i==5) Put(path,"broken");
        else REQUIRE(SaveTestLink(path,target,(i % 2) ? icon : L"",number,root));
    }
    Put(setup::Join(folder,L"zz-last.cmd"),"");
    ProgramList serial, parallel;
    rejectShortcutApartment=true;
    ListFolder(folder,{},serial,true);
    rejectShortcutApartment=false;
    ListFolder(folder,{},parallel,true);
    REQUIRE(!serial.incomplete && !parallel.incomplete && parallel.entries.array.size()==ShortcutGroup::Limit+4);
    REQUIRE(automation::SameJson(serial.entries,parallel.entries));
    for (size_t i=0;i<parallel.entries.array.size();++i) {
        const auto& row=parallel.entries.array[i];
        const auto& name=row.At(L"name").String();
        if (name==L"zz-last.cmd") continue;
        if (name==L"1005.lnk") {
            REQUIRE(row.At(L"status").String()==L"unavailable" && row.At(L"arguments").String().empty());
            continue;
        }
        const auto& args=row.At(L"arguments").String();
        REQUIRE(args+L".lnk"==name && row.At(L"status").String()==L"ordinary");
        const auto& source=parallel.icons.at(i);
        REQUIRE(source.target==target && source.shortcut.path==((std::stoi(args) % 2) ? icon : L""));
    }
    ProgramList filtered;
    ListFolder(folder,{target},filtered,true);
    REQUIRE(!filtered.incomplete && filtered.entries.array.size()==2);
    printf("PASS shortcut group order, broken link, duplicate filtering, COM fallback attempts %u\n", rejectedApartments.load());
    return 0;
}
static uint32_t CallAction(uint32_t action, const Json& request, const std::string* paths, Json& reply, uint32_t& commit) {
    const auto input = automation::WriteJson(request);
    SetupBridgeBuffer buffer{};
    const auto code = setup_bridge_action(action, reinterpret_cast<const uint8_t*>(input.data()), input.size(),
        paths ? reinterpret_cast<const uint8_t*>(paths->data()) : nullptr, paths ? paths->size() : 0, 0, &buffer, &commit);
    memory_fault::armed = false;
    memory_fault::countWorkers = false; // Exclude the test's response parser.
    reply = buffer.data ? automation::ParseJson({reinterpret_cast<char*>(buffer.data), buffer.length}, MaxResponseBytes) : Json{};
    memory_fault::watchedAllocation = buffer.data; memory_fault::watchedReleased = false;
    const bool hadBuffer = buffer.data != nullptr;
    setup_bridge_free(&buffer);
    if (hadBuffer && !memory_fault::watchedReleased) throw automation::Invalid("response-leak");
    return code;
}
static int CheckRootIcons(const setup::Paths& paths, const std::wstring& other, bool same, PCWSTR payload) {
    std::wstring folder;
    REQUIRE(setup::EnsureCompanionFolder(paths, folder));
    const auto script = setup::Join(folder, L"plain.ps1");
    const auto icon = setup::Join(other, L"test.ico"), exe = setup::Join(other, L"icon-source.exe");
    Put(script, "# never executed"); Put(setup::Join(folder, L"type.exe"), "");
    PutTestIcon(icon);
    REQUIRE(CopyFileW(payload, exe.c_str(), TRUE));
    REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
    const bool linked = SaveTestLink(setup::Join(folder, L"custom.lnk"), script, icon)
        && SaveTestLink(setup::Join(folder, L"target.lnk"), exe, L"");
    CoUninitialize();
    REQUIRE(linked);
    const auto locations = BridgeTestPathJson(paths);
    Json list; uint32_t commit = 0;
    REQUIRE(CallAction(SETUP_LIST_PROGRAMS, Json::Object(), &locations, list, commit) == 0 && !commit);
    std::map<std::wstring, long long> icons;
    for (const auto& row : list.At(L"entries").array) {
        REQUIRE(row.At(L"status").text == L"ordinary");
        icons.emplace(row.At(L"name").text, row.At(L"icon").Integer(0, 1024));
    }
    // Within the root, both resources load. Outside it, each row reuses its file-type icon.
    REQUIRE((icons.at(L"custom.lnk") != icons.at(L"plain.ps1")) == same);
    REQUIRE((icons.at(L"target.lnk") != icons.at(L"type.exe")) == same);
    return 0;
}
static int CheckRootPair(const std::wstring& root, const std::wstring& other, bool same, PCWSTR payload) {
    const auto paths = BridgeTestPaths(root), peer = BridgeTestPaths(other);
    REQUIRE(CheckRootIcons(paths, other, same, payload) == 0);
    const auto locations = BridgeTestPathJson(paths);
    auto pick = Json::Object(); pick[L"testSelection"] = Json(other);
    Json reply; uint32_t commit = 0;
    const uint32_t selectionCode = same ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    REQUIRE(CallAction(SETUP_DIRECTORY, pick, &locations, reply, commit) == selectionCode);
    if (same) REQUIRE(reply.At(L"path").text == other);
    setup::Options options;
    options.directory = other; options.codexEnv = false;
    if (!same) {
        REQUIRE(CallAction(SETUP_SAVE, Options(options), &locations, reply, commit) == ERROR_INVALID_DATA && !commit);
        REQUIRE(GetFileAttributesW(setup::Join(other, setup::LauncherName).c_str()) == INVALID_FILE_ATTRIBUTES);
        options.directory = root;
    }
    // Hold a real GUI save at the entry to Apply while the headless entry attempts a deployment.
    const auto request = Options(options);
    const auto resultPath = setup::Join(other, L"concurrent-result.json");
    const auto tail = L"--headless deploy --base defaults --startup off --desktop off --codex-env leave --official-startup leave --directory "
        + automation::Quote(other) + L" --result " + automation::Quote(resultPath);
    automation::Handle entered(CreateEventW(nullptr, TRUE, FALSE, nullptr)), resume(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    REQUIRE(entered && resume);
    saveEntered = entered.value; continueSave = resume.value;
    uint32_t saved = ERROR_GEN_FAILURE;
    std::thread writer([&] {
        try { saved = CallAction(SETUP_SAVE, request, &locations, reply, commit); }
        catch (...) { saved = ERROR_INVALID_DATA; }
    });
    const bool ready = WaitForSingleObject(entered.value, 10000) == WAIT_OBJECT_0;
    const int exitCode = ready ? setup::RunSetupCommandLine(GetModuleHandleW(nullptr), tail, &peer, IsolatedStartup) : -1;
    SetEvent(resume.value); writer.join(); saveEntered = continueSave = nullptr;
    REQUIRE(ready && saved == 0 && commit == 1 && exitCode == (same ? 31 : 0));
    const auto result = automation::ParseJson(automation::ReadBytes(resultPath));
    REQUIRE(result.At(L"code").text == (same ? L"busy" : L"deployed") && result.At(L"committed").Bool() == !same);
    REQUIRE(GetFileAttributesW(setup::Join(root, setup::LauncherName).c_str()) != INVALID_FILE_ATTRIBUTES);
    REQUIRE(GetFileAttributesW(setup::Join(other, setup::LauncherName).c_str()) != INVALID_FILE_ATTRIBUTES);
    return 0;
}
static bool SettingsPipe(bool wrongToken) {
    std::wstring sid;
    if (automation::CurrentUserSid(sid)) return false;
    chain::Entry entry;
    entry.id=L"test.local."+std::to_wstring(GetCurrentProcessId());
    entry.version=L"1.0.0";
    entry.kind=companions::Kind::Exe;
    entry.target.resize(32768);
    const DWORD size = GetModuleFileNameW(nullptr, entry.target.data(), static_cast<DWORD>(entry.target.size()));
    if (!size || size >= entry.target.size()) return false;
    entry.target.resize(size);
    const auto name=L"\\\\.\\pipe\\ChatGPTLauncher."+sid+L"."+entry.id;
    automation::Handle server(CreateNamedPipeW(name.c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE|PIPE_READMODE_MESSAGE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,4096,4096,500,nullptr));
    if (!server) return false;
    bool received=false;
    std::thread responder([&]{
        if (!ConnectNamedPipe(server.value,nullptr) && GetLastError()!=ERROR_PIPE_CONNECTED) return;
        char bytes[4096]; DWORD count=0;
        if (!ReadFile(server.value,bytes,sizeof(bytes),&count,nullptr)) return;
        const auto body=automation::ParseJson({bytes,count});
        received=body.At(L"operation").String()==L"apply" && body.At(L"values").At(L"visible").Bool();
        auto response=Json::Object();
        response[L"token"]=wrongToken?Json(L"stale"):body.At(L"token");
        response[L"applied"]=Json(true);
        response[L"revision"]=body.At(L"revision"); response[L"version"]=body.At(L"version");
        const auto reply=automation::WriteJson(response);
        WriteFile(server.value,reply.data(),static_cast<DWORD>(reply.size()),&count,nullptr);
    });
    auto values=Json::Object(); values[L"visible"]=Json(true);
    const bool applied=setup::programs::ApplyLive(entry,L"rev",values,false);
    if (!applied) CancelSynchronousIo(responder.native_handle());
    responder.join();
    return received && applied!=wrongToken;
}

static int CheckRedirectedImport(PCWSTR root) {
    const auto paths = BridgeTestPaths(root);
    const auto attributes = GetFileAttributesW(paths.defaultDirectory.c_str());
    REQUIRE(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT));
    // The parent must be refused even when the leaf is absent on the other side.
    bool refused = false;
    try { (void)automation::CheckPlainPath(setup::Join(paths.defaultDirectory, L"missing.json")); }
    catch (const automation::Invalid& error) { refused = std::string_view(error.what()) == "redirected-path"; }
    REQUIRE(refused);
    const auto source = setup::Join(root, L"sample.exe");
    REQUIRE(GetFileAttributesW(source.c_str()) != INVALID_FILE_ATTRIBUTES);
    auto pick = Json::Object(); pick[L"testSelection"] = Json(source);
    const auto request = automation::WriteJson(pick), locations = BridgeTestPathJson(paths);
    SetupBridgeBuffer output{};
    uint32_t commit = 0;
    const auto code = setup_bridge_action(SETUP_ADD_PROGRAM, reinterpret_cast<const uint8_t*>(request.data()), request.size(),
        reinterpret_cast<const uint8_t*>(locations.data()), locations.size(), 0, &output, &commit);
    const bool empty = !output.data && !output.length;
    setup_bridge_free(&output);
    REQUIRE(code == ERROR_INVALID_DATA && commit == 0 && empty);
    return 0;
}
int wmain(int argc, wchar_t** argv) {
    try {
        l10n::Select(L"zh-CN");
        if (argc == 3 && !wcscmp(argv[1], L"--signed-fixture")) return CheckIndexInterop(argv[2]);
        if (argc == 5 && !wcscmp(argv[1], L"--check-root-alias")) return CheckRootPair(argv[2], argv[3], true, argv[4]);
        if (argc == 5 && !wcscmp(argv[1], L"--check-root-siblings")) return CheckRootPair(argv[2], argv[3], false, argv[4]);
        const bool measureUpdates = argc == 4 && !wcscmp(argv[3], L"--benchmark-updates");
        const bool measurePrograms = argc == 4 && !wcscmp(argv[3], L"--benchmark-programs");
        if (argc != 3 && !measureUpdates && !measurePrograms) return 2;
        const auto measure = [measureUpdates, measurePrograms](const char* label, auto&& action, bool countWorkers = false) {
            if (!measureUpdates && !measurePrograms) return true;
            constexpr int runs = 12;
            std::array<long long, runs> times{};
            size_t calls = 0, bytes = 0;
            ULONG64 before = 0, after = 0;
            memory_fault::totalCalls = 0;
            memory_fault::totalBytes = 0;
            if (!QueryProcessCycleTime(GetCurrentProcess(), &before)) return false;
            for (auto& time : times) {
                memory_fault::countWorkers = countWorkers;
                const auto start = std::chrono::steady_clock::now();
                memory_fault::Scope scope;
                if (!action()) return false;
                time = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
                calls += memory_fault::calls;
                bytes += memory_fault::bytes;
            }
            if (!QueryProcessCycleTime(GetCurrentProcess(), &after)) return false;
            if (countWorkers) {
                calls = memory_fault::totalCalls.load();
                bytes = memory_fault::totalBytes.load();
            }
            std::sort(times.begin(), times.end());
            printf("%s %s median_us=%lld allocations=%zu bytes=%zu process_cycles=%llu\n",
                measurePrograms ? "PROGRAMS" : "UPDATE", label, times[runs/2], calls/runs, bytes/runs, (after-before)/runs);
            return true;
        };
        const bool benchmark = !wcscmp(argv[1], L"--benchmark-verification");
        if (benchmark || !wcscmp(argv[1], L"--verify-package")) {
            const auto& catalog = setup::programs::EmbeddedCatalog();
            chain::ManifestSnapshot snapshot;
            const auto entry = chain::ReadManifest(setup::Join(argv[2], L"companion.json"), Json::Object(), nullptr, &snapshot);
            setup::LinkIcon icon;
            chain::display::Snapshot labels;
            chain::display::Read(entry, argv[2], icon, &labels);
            const auto& build = catalog.programs.at(entry.id).at(entry.version);
            const auto check = [&] { return setup::programs::MatchesBuild(build, entry, Json::Object(), snapshot, labels, argv[2]); };
            REQUIRE(check());
            if (benchmark) {
                using namespace std::chrono;
                const auto start = steady_clock::now();
                for (int i = 0; i < 300; ++i) REQUIRE(check());
                printf("300 full package checks: %lld us\n", static_cast<long long>(
                    duration_cast<microseconds>(steady_clock::now() - start).count()));
            }
            puts("PASS verified package (read only)");
            return 0;
        }
        if (!wcscmp(argv[1], L"--check-redirected-import")) return CheckRedirectedImport(argv[2]);
        const auto root = setup::Join(argv[1], L"bridge-actions-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        REQUIRE(CreateDirectoryW(root.c_str(), nullptr));
        if (!measurePrograms && !measureUpdates) REQUIRE(!CheckCommitBuffers(root));
        auto paths = BridgeTestPaths(root);
        const auto pathJson = BridgeTestPathJson(paths);
        setup::Options options; options.directory = paths.defaultDirectory; options.proxy = true; options.port = L"7890";
        options.extra = L"\"\" \"中文 参数\" \"quote\\\"end\"";
        Json reply;
        uint32_t commit = 0;
        auto call = [&](uint32_t action, const Json& request, bool useSystemPaths = false) {
            return CallAction(action, request, useSystemPaths ? nullptr : &pathJson, reply, commit);
        };
        if (measurePrograms) {
            std::wstring folder;
            REQUIRE(setup::EnsureCompanionFolder(paths, folder));
            for (int i = 0; i < 192; ++i)
                Put(setup::Join(folder, L"sample-" + std::to_wstring(1000 + i) + L".cmd"), "");
            const auto list = [&] {
                return call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && !commit && !reply.At(L"incomplete").Bool()
                    && reply.At(L"entries").array.size() == 192;
            };
            REQUIRE(list() && measure("list-192", list));
            {
                REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
                struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
                Json rows = Json::Array();
                rows.array.push_back(Json::Object());
                rows.array.front()[L"path"] = Json(setup::Join(folder, L"sample-1000.cmd"));
                const std::vector<setup::ui::ProgramIconSource> sources(1);
                const auto icons = [&] {
                    size_t budget = MaxResponseBytes;
                    const auto images = setup::ui::ProgramIcons(rows, sources, budget, root);
                    return images.array.size() == 1 && rows.array.front().At(L"icon").Integer(0,0) == 0;
                };
                REQUIRE(icons());
                REQUIRE(measure("type-icon-x16", [&] {
                    for (unsigned i = 0; i < 16; ++i) if (!icons()) return false;
                    return true;
                }));
                // Real Shell links. Measure both reuse of an icon and a distinct target per row.
                for (const bool distinct : {false, true}) {
                    const auto fixture = setup::Join(root, distinct ? L"distinct" : L"links");
                    REQUIRE(CreateDirectoryW(fixture.c_str(), nullptr));
                    const auto linked = BridgeTestPaths(fixture);
                    const auto locations = BridgeTestPathJson(linked);
                    std::wstring shortcuts;
                    REQUIRE(setup::EnsureCompanionFolder(linked, shortcuts));
                    const auto first = setup::Join(shortcuts, L"sample-1000.lnk");
                    const auto args = L"--probe \"中文 参数\" \"\"";
                    for (int i = 0; i < 192; ++i) {
                        const auto name = L"sample-" + std::to_wstring(1000 + i);
                        const auto path = setup::Join(shortcuts, name + L".lnk");
                        if (!i || distinct) {
                            const auto target = setup::Join(fixture, name + L".exe");
                            Put(target, "");
                            REQUIRE(SaveTestLink(path, target, L"", args, fixture));
                        } else REQUIRE(CopyFileW(first.c_str(), path.c_str(), TRUE));
                    }
                    const auto links = [&] {
                        return CallAction(SETUP_LIST_PROGRAMS, Json::Object(), &locations, reply, commit) == 0 && !commit
                            && !reply.At(L"incomplete").Bool() && reply.At(L"entries").array.size() == 192
                            && reply.At(L"entries").array.back().At(L"arguments").String() == args;
                    };
                    REQUIRE(links() && measure(distinct ? "distinct-links-192" : "links-192", links, true));
                }
            }
            return 0;
        }
        REQUIRE(SettingsPipe(false) && SettingsPipe(true));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && commit == 0);
        REQUIRE(reply.At(L"entries").array.empty() && !reply.At(L"incomplete").Bool());
        auto arbitrary = Json::Object(); arbitrary[L"path"] = Json(root);
        REQUIRE(call(SETUP_LIST_PROGRAMS, arbitrary) != 0);
        REQUIRE(call(SETUP_VALIDATE, Options(options)) == 0 && reply.At(L"valid").Bool());
        REQUIRE(reply.At(L"arguments").String().find(options.extra) != std::wstring::npos);
        const auto preview = automation::WriteJson(reply);
        // Even without Windows folders or an STA, preview must return the same result.
        REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
        const auto previewCode = call(SETUP_VALIDATE, Options(options), true);
        CoUninitialize();
        REQUIRE(previewCode == 0 && commit == 0 && automation::WriteJson(reply) == preview);
        for (const auto& bad : {L"\"unclosed", L"bad\nline"}) {
            auto invalid = options; invalid.extra = bad;
            REQUIRE(call(SETUP_VALIDATE, Options(invalid)) == 0 && !reply.At(L"valid").Bool());
        }
        auto invalid = options; invalid.extra.assign(setup::MaxArguments + 1, L'x');
        REQUIRE(call(SETUP_VALIDATE, Options(invalid)) == 0 && !reply.At(L"valid").Bool());
        invalid = options; invalid.port = L"65536";
        REQUIRE(call(SETUP_VALIDATE, Options(invalid)) == 0 && !reply.At(L"valid").Bool());
        REQUIRE(reply.At(L"nativeError").Integer(0, MAXDWORD) == ERROR_INVALID_PARAMETER);
        auto detection = Json::Object(); detection[L"protocol"] = Json(L"http"); detection[L"host"] = Json(L"127.0.0.1");
        REQUIRE(call(SETUP_DETECT, detection) == 0 && reply.At(L"port").String() == L"7897" && !reply.At(L"source").String().empty());
        detection[L"protocol"] = Json(L"https");
        REQUIRE(call(SETUP_DETECT, detection) == 0 && reply.At(L"port").String().empty() && reply.At(L"source").String().empty() && !reply.At(L"message").String().empty());
        auto malformed = Options(options); malformed[L"startup"] = Json(L"true");
        REQUIRE(call(SETUP_SAVE, malformed) != 0 && commit == 0);
        malformed = Options(options); malformed[L"extraKey"] = Json(true);
        REQUIRE(call(SETUP_SAVE, malformed) != 0 && commit == 0);
        malformed = Options(options); malformed[L"fallback"] = Json(L"unknown");
        REQUIRE(call(SETUP_SAVE, malformed) != 0 && commit == 0);
        REQUIRE(GetFileAttributesW(paths.defaultDirectory.c_str()) == INVALID_FILE_ATTRIBUTES);
        auto legacyRequest = Options(options);
        legacyRequest.object.erase(L"cloudCodex");
        legacyRequest.object.erase(L"fallback");
        REQUIRE(call(SETUP_SAVE, legacyRequest) == 0 && commit == 1);
        REQUIRE(reply.At(L"options").At(L"cloudCodex").Bool());
        REQUIRE(reply.At(L"options").At(L"fallback").String() == L"stop");
        REQUIRE(reply.At(L"commit").String() == L"saved");
        REQUIRE(reply.At(L"tasks").array.size() == 1 && reply.At(L"tasks").array[0].String() == L"restart");
        auto env = automation::ReadBytes(paths.codexEnvFile);
        REQUIRE(env.find("7890") != std::string::npos);
        {
            auto local=Json::Object();
            const auto link=automation::ReadBytes(paths.settingsLink);
            local[L"directory"]=Json(paths.defaultDirectory);
            local[L"from"]=Json(L"0.0.1");
            REQUIRE(call(SETUP_LOCAL_UPDATE,local)!=0 && commit==0);
            local[L"from"]=Json(L"" APP_RELEASE_VERSION);
            REQUIRE(call(SETUP_LOCAL_UPDATE,local)==0 && commit==1);
            REQUIRE(reply.At(L"version").String()==L"" APP_RELEASE_VERSION);
            REQUIRE(!reply.At(L"pendingUpdate").Bool() && !reply.At(L"checkerFailed").Bool());
            REQUIRE(measure("local", [&] { return call(SETUP_LOCAL_UPDATE,local)==0 && commit==1; }));
            REQUIRE(measure("discovery", [&] {
                return automation::ReadDeploymentInfo(paths.defaultDirectory,paths.settingsLink).At(L"state").String()==L"managed";
            }));
            REQUIRE(measure("absent", [&] { return !setup::PendingUpdate(paths); }));
            local[L"directory"]=Json(setup::Join(paths.defaultDirectory,L"Draft"));
            REQUIRE(call(SETUP_LOCAL_UPDATE,local)!=0 && !commit);
            REQUIRE(automation::ReadBytes(paths.settingsLink)==link && automation::ReadBytes(paths.codexEnvFile)==env);
            REQUIRE(call(SETUP_QUERY_UPDATE,Json::Object())==ERROR_ACCESS_DENIED);
            auto stale=Options(options);
            stale[L"downgradeFrom"]=Json(L"9.9.9"); stale[L"downgradeTarget"]=Json(paths.defaultDirectory);
            REQUIRE(call(SETUP_SAVE,stale)==0 && !commit && reply.At(L"nativeError").Integer(0,MAXDWORD)==ERROR_RETRY
                && automation::ReadBytes(paths.settingsLink)==link);
        }
        // Follow the normal save and reload paths for both independent choices.
        const std::string sentinel = "KEEP_MATRIX=yes\r\n";
        for (const bool writeEnv : {false, true}) {
            for (const bool cloud : {false, true}) {
                auto selected = options;
                selected.codexEnv = writeEnv;
                selected.cloudCodex = cloud;
                selected.fallback = cloud ? launch::Fallback::AppId : launch::Fallback::Direct;
                Put(paths.codexEnvFile, sentinel);
                REQUIRE(call(SETUP_SAVE, Options(selected)) == 0 && commit == 1);
                REQUIRE(reply.At(L"tasks").array.empty() == !writeEnv);
                const auto bytes = automation::ReadBytes(paths.codexEnvFile);
                REQUIRE(writeEnv ? bytes.find("HTTPS_PROXY=http://127.0.0.1:7890") != bytes.npos : bytes == sentinel);
                REQUIRE(bytes.find("NODE_USE_ENV_PROXY") == bytes.npos);
                SetupBridgeBuffer buffer{};
                REQUIRE(setup_bridge_read_state(reinterpret_cast<const uint8_t*>(pathJson.data()), pathJson.size(), &buffer) == 0);
                const auto state = automation::ParseJson({reinterpret_cast<const char*>(buffer.data), buffer.length});
                setup_bridge_free(&buffer);
                REQUIRE(state.At(L"options").At(L"cloudCodex").Bool() == cloud);
                REQUIRE(state.At(L"options").At(L"fallback").String() == launch::Name(selected.fallback));
                REQUIRE(state.At(L"options").At(L"codexEnv").Bool() == writeEnv);
                REQUIRE(state.At(L"options").At(L"extra").String() == options.extra);
            }
        }
        const auto envWithUnmanaged = std::string("KEEP_ME=yes\r\n") + env;
        { HANDLE file = CreateFileW(paths.codexEnvFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
          REQUIRE(file != INVALID_HANDLE_VALUE); automation::Handle owned(file); automation::WriteBytes(file, envWithUnmanaged); }
        options.port = L"7891"; failAfterCommit = true;
        REQUIRE(call(SETUP_SAVE, Options(options)) == ERROR_NOT_ENOUGH_MEMORY && commit == 1);
        REQUIRE(reply.type == Json::Type::Null);
        REQUIRE(automation::ReadBytes(paths.codexEnvFile).find("7891") != std::string::npos);
        REQUIRE(automation::ReadBytes(paths.codexEnvFile).find("KEEP_ME=yes") != std::string::npos);
        failAfterCommit = false;
        for (int value : {0, 2, 3}) {
            syntheticCommit = value;
            REQUIRE(call(SETUP_SAVE, Options(options)) == 0 && commit == static_cast<uint32_t>(value));
            REQUIRE(reply.At(L"commit").String() == (value == 0 ? L"not-started" : value == 2 ? L"rolled-back" : L"rollback-incomplete"));
        }
        syntheticCommit = -1;
        // Hold the same user lock on another thread. No write may enter while it is held.
        HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr), release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        REQUIRE(entered && release);
        std::thread holder([&] { automation::UserLock lock; lock.AcquireForSetup(paths, true); SetEvent(entered); WaitForSingleObject(release, 10000); });
        WaitForSingleObject(entered, 10000);
        const auto blocked = call(SETUP_SAVE, Options(options));
        SetEvent(release); holder.join(); CloseHandle(entered); CloseHandle(release);
        REQUIRE(blocked == ERROR_BUSY && commit == 0);
        // Native selection imports the original .lnk bytes, including quoted arguments.
        const auto target = setup::Join(root, L"tool.exe"), shortcut = setup::Join(root, L"工具.lnk");
        REQUIRE(CopyFileW(argv[2], target.c_str(), TRUE));
        REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
        const auto iconPath = setup::Join(root, L"custom.ico");
        PutTestIcon(iconPath);
        REQUIRE(SaveTestLink(shortcut, target, iconPath, options.extra, root));
        REQUIRE(CheckShortcutGroup(root,target,iconPath)==0);
        {
            // The same buffer must not carry fields across a long, unreadable or newly changed link.
            setup::LinkReader reader;
            setup::Link value;
            setup::LinkIcon icon;
            const auto alternate=setup::Join(root,L"changed.lnk");
            const auto tail=std::wstring(8192,L'x')+options.extra;
            REQUIRE(SaveTestLink(alternate,target,iconPath,tail,root));
            REQUIRE(reader.Read(alternate,value,true,&icon) && value.arguments==tail && icon.path==iconPath);
            const auto unreadable=setup::Join(root,L"invalid.lnk");
            Put(unreadable,"invalid");
            REQUIRE(!reader.Read(unreadable,value,true,&icon));
            REQUIRE(SaveTestLink(alternate,target,L""));
            {
                memory_fault::Scope count;
                REQUIRE(reader.Read(alternate,value,true,&icon) && memory_fault::bytes<65536);
            }
            REQUIRE(value.target==target && value.arguments.empty() && value.directory.empty() && value.description.empty());
            REQUIRE(icon.path.empty() && !icon.index);
            REQUIRE(reader.Read(shortcut,value,true,&icon) && value.arguments==options.extra && icon.path==iconPath);
        }
        {
            // The last usable MAX_PATH character triggers an unambiguous full-capacity reread.
            const auto link=setup::Join(root,L"edge.lnk");
            const auto name=std::wstring(setup::LauncherName);
            const auto prefix=root.size()+name.size()+2;
            REQUIRE(prefix<MAX_PATH-1);
            const auto edge=setup::Join(setup::Join(root,std::wstring(MAX_PATH-1-prefix,L'q')),name);
            REQUIRE(edge.size()==MAX_PATH-1 && SaveTestLink(link,edge,L"",L"",L"",setup::Marker));
            const auto state=automation::ReadDeploymentInfo(paths.defaultDirectory,link);
            REQUIRE(state.At(L"state").String()==L"missing" && automation::SamePath(state.At(L"launcherPath").String(),edge));
        }
        CoUninitialize();
        auto pick = Json::Object(); pick[L"testSelection"] = Json(shortcut);
        REQUIRE(call(SETUP_ADD_PROGRAM, pick) == 0 && commit == 1);
        REQUIRE(reply.At(L"entry").At(L"path").String() == shortcut);
        REQUIRE(reply.At(L"entry").At(L"arguments").String() == options.extra);
        REQUIRE(automation::ReadBytes(shortcut) == automation::ReadBytes(setup::Join(setup::Join(paths.defaultDirectory, companions::Folder), L"工具.lnk")));
        REQUIRE(call(SETUP_ADD_PROGRAM, pick) == 0); // Idempotent import.
        const auto folder = setup::Join(paths.defaultDirectory, companions::Folder);
        const auto registry = setup::Join(paths.defaultDirectory, automation::contract::RegistryFolder);
        REQUIRE(CreateDirectoryW(registry.c_str(), nullptr));
        const auto toggle = [&](PCWSTR name, bool enabled) {
            if (call(SETUP_LIST_PROGRAMS, Json::Object())) throw std::runtime_error("list failed");
            for (const auto& row : reply.At(L"entries").array) {
                if (row.At(L"name").text != name || !row.Has(L"revision")) continue;
                auto change = Json::Object();
                change[L"revision"] = row.At(L"revision");
                change[L"key"] = row.At(L"revision").text.rfind(L"reg:", 0) == 0 ? row.At(L"id") : row.At(L"name");
                change[L"enabled"] = Json(enabled);
                return change;
            }
            throw std::runtime_error("toggle missing");
        };
        const auto parked = setup::Join(folder, companions::DisabledFolder);
        {
            const auto link = setup::Join(folder, L"工具.lnk");
            const auto backup = setup::Join(parked, L"工具.lnk");
            const auto original = automation::ReadBytes(link);
            auto off = toggle(L"工具.lnk", false);
            auto bad = off;
            bad[L"key"] = Json(L"..\\工具.lnk");
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, bad) != 0 && !commit);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, off) == 0 && commit == 1);
            REQUIRE(GetFileAttributesW(link.c_str()) == INVALID_FILE_ATTRIBUTES && automation::ReadBytes(backup) == original);
            REQUIRE(call(SETUP_ADD_PROGRAM, pick) != 0 && !commit);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"工具.lnk", true)) == 0 && commit == 1);
            REQUIRE(automation::ReadBytes(link) == original && automation::ReadBytes(shortcut) == original);
        }
        {
            const auto reg = setup::Join(registry, L"io.github.ethengod.chatroute.json");
            constexpr PCWSTR prefix = L"0123456789abcdef01234567-";
            for (const auto suffix : {L"1-nn", L"65535-rq", L"7890-nq", L"123-rn"})
                REQUIRE(setup::chatroute::ManagedFolder(std::wstring(prefix) + suffix));
            for (const auto suffix : {L"0-nn", L"01-rq", L"65536-nq", L"8080-qq", L"-rn", L"x-rn"})
                REQUIRE(!setup::chatroute::ManagedFolder(std::wstring(prefix) + suffix));
            auto add = automation::ParseJson(R"({"remove":false,"port":1080,"rtc":true,"quic":false})");
            auto remove = automation::ParseJson(R"({"remove":true,"port":0,"rtc":false,"quic":false})");
            auto bad = add;
            bad[L"path"] = Json(root);
            REQUIRE(call(SETUP_CHATROUTE, bad) != 0 && !commit);
            for (int port : {0, 65536}) {
                bad = add; bad[L"port"] = Json::Number(port);
                REQUIRE(call(SETUP_CHATROUTE, bad) != 0 && !commit);
            }
            REQUIRE(GetFileAttributesW(reg.c_str()) == INVALID_FILE_ATTRIBUTES);
            bad=add;
            bad[L"udpRoute"]=Json(L"node-secret");
            REQUIRE(call(SETUP_CHATROUTE,bad)!=0 && !commit);
            const auto fallback=L"uot1-"+std::wstring(64,L'a');
            bad[L"udpRoute"]=Json(fallback);
            bad[L"rtc"]=Json(false);
            REQUIRE(call(SETUP_CHATROUTE,bad)!=0 && !commit);
            // Missing means the new default. Explicit empty still means native only.
            REQUIRE(call(SETUP_CHATROUTE,add)==0 && commit==1);
            const auto firstRoute=automation::ParseJson(automation::ReadBytes(reg));
            const auto automatic=automation::ParseJson(automation::ReadBytes(firstRoute.At(L"manifestPath").String()));
            REQUIRE(automatic.At(L"settings").array[3].At(L"default").String()==L"uot1");
            REQUIRE(call(SETUP_CHATROUTE,remove)==0 && commit==1);
            add[L"udpRoute"]=Json(L"");
            REQUIRE(call(SETUP_CHATROUTE, add) == 0 && commit == 1);
            auto recordBytes = automation::ReadBytes(reg);
            auto installed = automation::ParseJson(recordBytes);
            const auto package = installed.At(L"manifestPath").String();
            const auto definition = automation::ParseJson(automation::ReadBytes(package));
            {
                auto request=Json::Object();
                request[L"id"]=definition.At(L"id");
                request[L"revision"]=Json(setup::programs::RegistrationRevision(installed));
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && reply.At(L"fields").array.size()==4);
                REQUIRE(reply.At(L"values").At(L"udpRoute").String().empty());
                request[L"manifest"]=reply.At(L"manifest");
                request[L"values"]=reply.At(L"values");
                request[L"restart"]=Json(false);
                request[L"values"][L"socksPort"]=Json::Number(0);
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)!=0 && !commit && automation::ReadBytes(reg)==recordBytes);
                request[L"values"][L"socksPort"]=Json::Number(2201);
                request[L"values"][L"udpRoute"]=Json(L"uot1-incomplete");
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)!=0 && !commit && automation::ReadBytes(reg)==recordBytes);
                request[L"values"][L"udpRoute"]=Json(fallback);
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && commit==1 && reply.At(L"state").String()==L"pending");
                REQUIRE(automation::ParseJson(automation::ReadBytes(reg)).At(L"overrides").At(L"settings").At(L"udpRoute").String()==fallback);
                const auto updated=reply.At(L"revision");
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==ERROR_RETRY && !commit);
                request[L"revision"]=updated;
                request[L"values"][L"socksPort"]=Json::Number(1080);
                request[L"values"][L"udpRoute"]=Json(L"");
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && commit==1 && automation::ReadBytes(reg)==recordBytes);
            }
            // A saved 0.6.0 policy, including native only, wins over the new default.
            {
                auto prior=definition;
                prior[L"version"]=Json(L"0.6.0");
                Put(package,automation::WriteJson(prior));
                auto request=Json::Object();
                request[L"id"]=definition.At(L"id");
                request[L"revision"]=Json(setup::programs::RegistrationRevision(installed));
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && reply.At(L"upgrade").Bool() && !commit);
                REQUIRE(reply.At(L"values").At(L"udpRoute").String().empty());
                auto old=installed;
                old[L"overrides"][L"settings"]=Json::Object();
                old[L"overrides"][L"settings"][L"udpRoute"]=Json(fallback);
                Put(reg,automation::WriteJson(old));
                request[L"revision"]=Json(setup::programs::RegistrationRevision(old));
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && reply.At(L"upgrade").Bool() && !commit);
                REQUIRE(reply.At(L"values").At(L"udpRoute").String()==fallback);
                Put(package,automation::WriteJson(definition));
                Put(reg,recordBytes);
            }
            // A 0.5 package can have active overrides. Fold edits into the new
            // defaults in the same registration write and preserve disabled.
            {
                auto prior=definition;
                prior[L"version"]=Json(L"0.5.3");
                prior[L"settings"].array.pop_back();
                Put(package,automation::WriteJson(prior));
                auto old=installed;
                old[L"overrides"][L"enabled"]=Json(false);
                old[L"overrides"][L"settings"]=automation::ParseJson(R"({"socksPort":2048})");
                Put(reg,automation::WriteJson(old));
                auto request=Json::Object();
                request[L"id"]=definition.At(L"id");
                request[L"revision"]=Json(setup::programs::RegistrationRevision(old));
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && reply.At(L"upgrade").Bool() && !commit);
                REQUIRE(reply.At(L"values").At(L"socksPort").Integer(1,65535)==2048);
                REQUIRE(reply.At(L"values").At(L"udpRoute").String()==L"uot1");
                request[L"manifest"]=reply.At(L"manifest");
                request[L"values"]=reply.At(L"values");
                request[L"values"][L"socksPort"]=Json::Number(2203);
                request[L"values"][L"udpRoute"]=Json(fallback);
                request[L"restart"]=Json(false);
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && commit && reply.At(L"upgraded").Bool());
                const auto updated=automation::ParseJson(automation::ReadBytes(reg));
                REQUIRE(!updated.At(L"overrides").At(L"enabled").Bool() && !updated.At(L"overrides").Has(L"settings"));
                const auto next=automation::ParseJson(automation::ReadBytes(updated.At(L"manifestPath").String()));
                REQUIRE(next.At(L"settings").array[0].At(L"default").Integer(1,65535)==2203);
                REQUIRE(next.At(L"settings").array[3].At(L"default").String()==fallback);
                Put(package,automation::WriteJson(definition));
                Put(reg,recordBytes);
            }
            // A legacy package remains untouched until the user explicitly saves.
            {
                auto legacy=definition;
                legacy[L"schemaVersion"]=Json::Number(1);
                legacy[L"version"]=Json(L"0.4.0");
                legacy.object.erase(L"settings"); legacy.object.erase(L"priority");
                auto& cfg=legacy[L"config"];
                cfg[L"socksPort"]=Json::Number(1080); cfg[L"rtcSocksPort"]=Json::Number(1080);
                cfg[L"quicSocksPort"]=Json::Number(0);
                Put(package,automation::WriteJson(legacy));
                auto old=installed;
                old[L"overrides"][L"enabled"]=Json(false);
                Put(reg,automation::WriteJson(old));
                auto request=Json::Object();
                request[L"id"]=definition.At(L"id");
                request[L"revision"]=Json(setup::programs::RegistrationRevision(old));
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && reply.At(L"upgrade").Bool() && !commit);
                request[L"manifest"]=reply.At(L"manifest");
                request[L"values"]=reply.At(L"values");
                request[L"values"][L"socksPort"]=Json::Number(2202);
                request[L"restart"]=Json(false);
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && commit && reply.At(L"upgraded").Bool());
                const auto upgraded=automation::ParseJson(automation::ReadBytes(reg));
                REQUIRE(!upgraded.At(L"overrides").At(L"enabled").Bool());
                const auto next=automation::ParseJson(automation::ReadBytes(upgraded.At(L"manifestPath").String()));
                REQUIRE(next.At(L"settings").array[0].At(L"default").Integer(1,65535)==2202);
                Put(package,automation::WriteJson(definition));
                Put(reg,recordBytes);
            }
            const auto& config = definition.At(L"config");
            const auto& defaults = definition.At(L"settings").array;
            REQUIRE(defaults[0].At(L"default").Integer(1,65535)==1080 && defaults[1].At(L"default").Bool());
            REQUIRE(!defaults[2].At(L"default").Bool() && config.At(L"requestElevation").Bool());
            REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0);
            const auto& entries = reply.At(L"entries").array;
            REQUIRE(std::count_if(entries.begin(), entries.end(), [](const auto& row) {
                return row.At(L"id").String() == L"io.github.ethengod.chatroute" && row.At(L"status").String() == L"adapted";
            }) == 1);
            // Matching ID, version and presentation cannot authenticate the inert test files.
            REQUIRE(std::none_of(entries.begin(), entries.end(), [](const auto& row) { return row.Has(L"verification"); }));
            // Keep these tests valid if the public catalog revokes this build or version.
            const auto fixture = setup::chatroute::Asset(104, true);
            const auto digest = Json(setup::programs::Sha256(fixture));
            const auto originalManifest = automation::ParseJson(setup::chatroute::Asset(107, true));
            auto build = Json::Object();
            for (const auto key : {L"id", L"name", L"version"}) build[key] = originalManifest.At(key);
            build[L"entry"] = originalManifest.At(L"entry").At(L"path");
            build[L"manifestSha256"] = Json(setup::programs::Sha256(automation::WriteJson(originalManifest)));
            build[L"displaySha256"] = Json(setup::programs::Sha256(setup::chatroute::Asset(108, true)));
            build[L"files"] = Json::Object();
            build[L"files"][L"sdk/WinDivert.dll"] = digest;
            build[L"entrySha256"] = digest;
            REQUIRE(CheckSources(paths.defaultDirectory,root,package,build,fixture) == 0);
            const auto resource = setup::chatroute::Asset(109, false);
            REQUIRE(!setup::programs::ApprovedCatalog(resource).url.empty());
            REQUIRE(setup::programs::ApprovedCatalog(resource + " ").url.empty());
            REQUIRE(setup::programs::ApprovedCatalog(resource.substr(0, resource.size() - 1)).url.empty());
            auto edited = resource;
            const auto commitAt = edited.find("\"commit\":\"") + 10;
            REQUIRE(commitAt < edited.size());
            edited[commitAt] = edited[commitAt] == 'a' ? 'b' : 'a';
            REQUIRE(setup::programs::ApprovedCatalog(edited).url.empty());
            auto snapshot = automation::ParseJson(resource);
            auto& items = snapshot[L"catalog"][L"programs"].array;
            items = {build};
            auto catalog = setup::programs::LoadCatalog(snapshot);
            REQUIRE(!catalog.url.empty() && catalog.url == setup::programs::EmbeddedCatalog().url);
            const auto verified = [&]() {
                ProgramList programs;
                std::vector<std::wstring> targets;
                ListRegistered(paths.defaultDirectory, programs, targets, root, catalog);
                return programs.entries.array.size() == 1 && programs.entries.array[0].Has(L"verification") &&
                    programs.entries.array[0].At(L"verification").String() == catalog.url;
            };
            REQUIRE(verified());
            auto change = installed;
            change[L"overrides"][L"enabled"] = Json(false);
            Put(reg, automation::WriteJson(change));
            REQUIRE(verified());
            change[L"overrides"][L"arguments"] = Json::Array();
            Put(reg, automation::WriteJson(change));
            REQUIRE(!verified());
            Put(reg, recordBytes);
            const auto base = automation::ParentPath(package);
            const auto exe = setup::Join(base, L"ChatRoute.exe");
            const auto dll = setup::Join(base, L"sdk\\WinDivert.dll");
            const auto ui = setup::Join(base, L"companion.ui.json");
            const auto labels = automation::ReadBytes(ui);
            {
                chain::ManifestSnapshots snapshots;
                snapshots.try_emplace(installed.At(L"id").String());
                const auto records = chain::ReadRegistry(paths.defaultDirectory, chain::RegistrationJson::Keep, nullptr, &snapshots);
                REQUIRE(records.size() == 1 && records.front().error.empty());
                chain::display::Snapshot display;
                setup::LinkIcon icon;
                chain::display::Read(records.front().entry, root, icon, &display);
                REQUIRE(display.bytes == labels);
                for (const auto* path : {reg.c_str(), package.c_str(), ui.c_str()}) {
                    automation::Handle writer(CreateFileW(path, GENERIC_WRITE | DELETE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
                    REQUIRE(!writer && GetLastError() == ERROR_SHARING_VIOLATION);
                }
            }
            const auto alias = setup::Join(base, L"ui-hardlink-test.json");
            REQUIRE(CreateHardLinkW(alias.c_str(), ui.c_str(), nullptr));
            REQUIRE(!verified());
            REQUIRE(DeleteFileW(alias.c_str()) && verified());
            {
                automation::Handle writer(CreateFileW(dll.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                REQUIRE(writer && !verified());
            }
            {
                automation::Handle locked;
                REQUIRE(setup::programs::MatchesFile(exe, base, digest.String(), locked));
                automation::Handle writer(CreateFileW(exe.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                REQUIRE(!writer && GetLastError() == ERROR_SHARING_VIOLATION);
            }
            items[0][L"files"] = Json::Object();
            catalog = setup::programs::LoadCatalog(snapshot);
            REQUIRE(!verified());
            items = {build};
            catalog = setup::programs::LoadCatalog(snapshot);
            REQUIRE(verified());
            Put(exe, "substituted"); REQUIRE(!verified()); Put(exe, fixture);
            Put(dll, "substituted"); REQUIRE(!verified()); Put(dll, fixture);
            auto spoof = automation::ParseJson(labels);
            spoof[L"verification"] = Json(catalog.url);
            spoof[L"developer"] = Json(L"Other");
            Put(ui, automation::WriteJson(spoof)); REQUIRE(!verified()); Put(ui, labels);
            const auto original = automation::ReadBytes(package);
            auto changed = definition;
            changed[L"settings"].array[3][L"default"]=Json(fallback);
            Put(package, automation::WriteJson(changed)); REQUIRE(verified());
            changed[L"settings"].array[3][L"default"]=Json(L"uot1-malformed");
            Put(package, automation::WriteJson(changed)); REQUIRE(!verified());
            changed=definition;
            changed[L"settings"].array[0][L"default"] = Json::Number(8123);
            Put(package, automation::WriteJson(changed)); REQUIRE(verified());
            changed[L"settings"].array[0][L"default"] = Json::Number(65536);
            Put(package, automation::WriteJson(changed)); REQUIRE(!verified());
            changed = definition;
            changed[L"entry"][L"arguments"] = Json::Array();
            Put(package, automation::WriteJson(changed)); REQUIRE(!verified());
            changed = definition;
            changed[L"version"] = Json(L"999.0.1");
            Put(package, automation::WriteJson(changed)); REQUIRE(!verified());
            Put(package, original); REQUIRE(verified());
            items.clear();
            catalog = setup::programs::LoadCatalog(snapshot);
            REQUIRE(!verified());
            items = {build, build};
            catalog = setup::programs::LoadCatalog(snapshot);
            REQUIRE(!verified());
            items = {build};
            snapshot[L"commit"] = Json(L"main");
            catalog = setup::programs::LoadCatalog(snapshot);
            REQUIRE(!verified());
            auto link = Json::Object();
            link[L"id"] = Json(setup::chatroute::Id);
            link[L"field"] = Json(L"verification");
            link[L"url"] = Json(setup::programs::EmbeddedCatalog().url + L"?changed");
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, link) == ERROR_RETRY);
            link[L"url"] = Json(setup::programs::EmbeddedCatalog().url);
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, link) == ERROR_RETRY);
            REQUIRE(call(SETUP_CHATROUTE, add) == ERROR_ALREADY_EXISTS && !commit);
            REQUIRE(automation::ReadBytes(reg) == recordBytes);
            const auto definitionBytes = automation::ReadBytes(package);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"ChatRoute", false)) == 0 && commit == 1);
            REQUIRE(!automation::ParseJson(automation::ReadBytes(reg)).At(L"overrides").At(L"enabled").Bool());
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"ChatRoute", true)) == 0 && commit == 1);
            REQUIRE(automation::ParseJson(automation::ReadBytes(reg)).At(L"overrides").At(L"enabled").Bool());
            REQUIRE(automation::ReadBytes(package) == definitionBytes);
            installed[L"manifestPath"] = Json(setup::Join(root, L"foreign.json"));
            Put(reg, automation::WriteJson(installed));
            REQUIRE(call(SETUP_CHATROUTE, remove) == ERROR_ALREADY_EXISTS && !commit);
            // A manually registered package may also be inside the ChatRoute root.
            const auto manual = setup::Join(paths.defaultDirectory, L"ChatRoute\\manual");
            REQUIRE(CreateDirectoryW(manual.c_str(), nullptr));
            const auto manualFile = setup::Join(manual, L"companion.json");
            Put(manualFile, definitionBytes);
            installed[L"manifestPath"] = Json(manualFile);
            const auto imported = automation::WriteJson(installed);
            Put(reg, imported);
            REQUIRE(call(SETUP_CHATROUTE, remove) == ERROR_ALREADY_EXISTS && !commit);
            REQUIRE(automation::ReadBytes(reg) == imported);
            Put(reg, recordBytes);
            REQUIRE(call(SETUP_CHATROUTE, remove) == 0 && commit == 1);
            REQUIRE(call(SETUP_CHATROUTE, add) == 0 && commit == 1 && automation::ReadBytes(reg) == recordBytes);
            REQUIRE(call(SETUP_CHATROUTE, remove) == 0 && commit == 1);
            Put(package, "different file");
            REQUIRE(call(SETUP_CHATROUTE, add) != 0 && !commit);
            REQUIRE(automation::ReadBytes(package) == "different file" && GetFileAttributesW(reg.c_str()) == INVALID_FILE_ATTRIBUTES);
        }
        {
            const auto checkReg=setup::Join(registry,std::wstring(updates::CheckerId)+L".json");
            Put(checkReg,"foreign");
            REQUIRE(!setup::ProvisionUpdate(paths,nullptr,true) && setup::PendingUpdate(paths));
            REQUIRE(automation::ReadBytes(checkReg)=="foreign");
            REQUIRE(DeleteFileW(checkReg.c_str()));
            REQUIRE(call(SETUP_LOCAL_UPDATE,automation::ParseJson(R"({"retry":true})"))==0 && commit==1);
            REQUIRE(!setup::PendingUpdate(paths));
            const auto first=automation::ReadBytes(checkReg);
            const auto checker=chain::ReadManifest(automation::ParseJson(first).At(L"manifestPath").String());
            REQUIRE(checker.priority==chain::Priority::Low && checker.config.At(L"hours").String()==L"24" &&
                checker.config.At(L"channel").String()==L"important");
            REQUIRE(setup::ProvisionUpdate(paths,nullptr,true) && automation::ReadBytes(checkReg)==first);
            REQUIRE(measure("checker", [&] { return setup::ProvisionUpdate(paths,nullptr,true); }));
            REQUIRE(measure("pending", [&] { return !setup::PendingUpdate(paths); }));
            {
                const auto statePath=setup::Join(paths.defaultDirectory,L"update-install.json");
                const auto originalState=automation::ReadBytes(statePath,4096);
                // A partial install may fit when read but overflow after adding three digests.
                auto padded=automation::ParseJson(originalState);
                padded[L"padding"]=Json(L"");
                const auto used=automation::JsonSize(padded);
                REQUIRE(used<4096);
                padded[L"padding"]=Json(std::wstring(4096-used,L'x'));
                const auto exact=automation::WriteJson(padded);
                REQUIRE(exact.size()==4096);
                padded[L"files"]=Json::Object();
                padded[L"padding"].text.push_back(L'x');
                const auto partial=automation::WriteJson(padded);
                REQUIRE(partial.size()<4096);
                Put(statePath,partial);
                REQUIRE(!setup::ProvisionUpdate(paths,nullptr,true));
                REQUIRE(automation::ReadBytes(statePath,4096)==partial && automation::ReadBytes(checkReg)==first);
                // The final state fits, but adding the first digest before replacing the
                // longer UTF-8 value would make a retry record too large.
                auto partialState=automation::ParseJson(originalState);
                partialState[L"files"].object.erase(updates::CheckerFile);
                partialState[L"files"][L"companion.json"]=Json(std::wstring(63,L'中'));
                partialState[L"padding"]=Json(L"");
                const auto partialSize=automation::JsonSize(partialState);
                REQUIRE(partialSize<4096);
                partialState[L"padding"]=Json(std::wstring(4096-partialSize,L'x'));
                const auto mixed=automation::WriteJson(partialState);
                REQUIRE(mixed.size()==4096);
                Put(statePath,mixed);
                REQUIRE(!setup::ProvisionUpdate(paths,nullptr,true) && automation::ReadBytes(statePath,4096)==mixed);
                Put(statePath,"");
                REQUIRE(!setup::ProvisionUpdate(paths,nullptr,true) && automation::ReadBytes(statePath).empty());
                Put(statePath,exact);
                REQUIRE(setup::ProvisionUpdate(paths,nullptr,true) && automation::ReadBytes(statePath,4096)==exact);
                Put(statePath,originalState);

                // A file blocking the registry directory is not a deliberate uninstall.
                auto obstructed=paths;
                obstructed.defaultDirectory=setup::Join(root,L"blocked");
                REQUIRE(CreateDirectoryW(obstructed.defaultDirectory.c_str(),nullptr));
                const auto obstacle=setup::Join(obstructed.defaultDirectory,automation::contract::RegistryFolder);
                Put(obstacle,"keep");
                Put(setup::Join(obstructed.defaultDirectory,L"update-install.json"),originalState);
                REQUIRE(!setup::ProvisionUpdate(obstructed,nullptr,true) && automation::ReadBytes(obstacle)=="keep");
                REQUIRE(GetFileAttributesW(updates::Directory(obstructed.defaultDirectory).c_str())==INVALID_FILE_ATTRIBUTES);
            }
            {
                // A matching recorded digest is not sufficient. Even the very last byte must match.
                const auto file=updates::Image(paths.defaultDirectory);
                const auto original=automation::ReadBytes(file,8*1024*1024);
                REQUIRE(!original.empty());
                auto changed=original;
                changed.back()^=1;
                Put(file,changed);
                REQUIRE(!setup::ProvisionUpdate(paths,nullptr,true) && setup::PendingUpdate(paths));
                REQUIRE(automation::ReadBytes(file,8*1024*1024)==changed && automation::ReadBytes(checkReg)==first);
                Put(file,original);
                REQUIRE(setup::ProvisionUpdate(paths,nullptr,true) && !setup::PendingUpdate(paths));
            }
            {
                auto request=Json::Object();
                request[L"id"]=Json(updates::CheckerId);
                request[L"revision"]=Json(setup::programs::RegistrationRevision(automation::ParseJson(first)));
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && !commit && !reply.Has(L"checkedAt") && !reply.Has(L"failedChecks"));
                REQUIRE(measure("settings", [&] { return call(SETUP_PROGRAM_SETTINGS,request)==0 && !commit; }));
                request[L"manifest"]=reply.At(L"manifest");
                request[L"values"]=reply.At(L"values");
                const auto defaults=request.At(L"values");
                request[L"restart"]=Json(false);
                request[L"values"][L"channel"]=Json(L"preview");
                request[L"values"][L"hours"]=Json(L"5");
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)!=0 && !commit && automation::ReadBytes(checkReg)==first);
                request[L"values"][L"hours"]=Json(L"72");
                const auto discoveryPath=setup::Join(paths.defaultDirectory,automation::contract::DiscoveryFile);
                const auto discoveryBytes=automation::ReadBytes(discoveryPath);
                auto older=automation::ParseJson(discoveryBytes);
                older[L"capabilities"]=Json::Array();
                Put(discoveryPath,automation::WriteJson(older));
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==ERROR_REVISION_MISMATCH && !commit && automation::ReadBytes(checkReg)==first);
                Put(discoveryPath,discoveryBytes);
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && commit && reply.At(L"state").String()==L"next");
                const auto updated=reply.At(L"revision");
                REQUIRE(setup::ProvisionUpdate(paths,nullptr,true));
                const auto record=automation::ParseJson(automation::ReadBytes(checkReg));
                const auto entry=chain::ReadRegisteredEntry(updates::CheckerId,record.At(L"manifestPath").String(),record.At(L"overrides"));
                const auto schedule=updates::ParseSchedule(entry.config);
                REQUIRE(schedule.preview && !schedule.important && schedule.hours==72);
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==ERROR_RETRY && !commit);
                request[L"revision"]=updated;
                request[L"values"]=defaults;
                REQUIRE(call(SETUP_PROGRAM_SETTINGS,request)==0 && commit && automation::ReadBytes(checkReg)==first);
            }
            auto off=automation::ParseJson(first);
            off[L"overrides"][L"enabled"]=Json(false);
            Put(checkReg,automation::WriteJson(off));
            REQUIRE(setup::ProvisionUpdate(paths,nullptr,true) && automation::ReadBytes(checkReg)==automation::WriteJson(off));
            REQUIRE(DeleteFileW(checkReg.c_str()));
            REQUIRE(setup::ProvisionUpdate(paths,nullptr,true) && GetFileAttributesW(checkReg.c_str())==INVALID_FILE_ATTRIBUTES);
            REQUIRE(call(SETUP_LOCAL_UPDATE,automation::ParseJson(R"({"retry":true})"))==ERROR_RETRY && commit==0);
        }
        const auto manifest = setup::Join(root, L"tool.json");
        auto spec = automation::ParseJson(R"({"schemaVersion":1,"id":"org.example.tool","name":"Example Tool","version":"1.0.0","requires":[],"entry":{"runtime":"exe","path":"tool.exe"},"readiness":{"mode":"exit-code"}})");
        Put(manifest, automation::WriteJson(spec));
        auto record = automation::ParseJson(R"({"schemaVersion":1,"managedBy":"ChatGPTProxyLauncher","id":"org.example.tool","overrides":{}})");
        record[L"manifestPath"] = Json(manifest);
        const auto registration = setup::Join(registry, L"org.example.tool.json");
        Put(registration, automation::WriteJson(record));
        Put(setup::Join(folder, L"ordinary.ps1"), "# never executed");
        Put(setup::Join(folder, L"unregistered.json"), automation::WriteJson(spec));
        const auto nested = setup::Join(folder, L"nested");
        REQUIRE(CreateDirectoryW(nested.c_str(), nullptr));
        Put(setup::Join(nested, L"nested.ps1"), "# never executed");
        Put(setup::Join(registry, L"org.example.broken.json"), "not JSON");
        auto listed = [&](PCWSTR name, PCWSTR status) {
            const auto& rows = reply.At(L"entries").array;
            return std::any_of(rows.begin(), rows.end(), [&](const auto& row) {
                return row.At(L"name").text == name && row.At(L"status").text == status;
            });
        };
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && commit == 0 && !reply.At(L"incomplete").Bool());
        REQUIRE(reply.At(L"entries").array.size() == 3 && listed(L"Example Tool", L"adapted")
            && listed(L"ordinary.ps1", L"ordinary") && listed(L"org.example.broken", L"invalid"));
        const auto imageOf = [&](PCWSTR name) -> std::wstring {
            const auto& icons = reply.At(L"icons").array;
            for (const auto& row : reply.At(L"entries").array) {
                if (row.At(L"name").text == name && row.Has(L"icon"))
                    return icons.at(static_cast<size_t>(row.At(L"icon").Integer(0, 1024))).text;
            }
            return {};
        };
        const auto exeImage = imageOf(L"Example Tool"), typeImage = imageOf(L"ordinary.ps1");
        REQUIRE(exeImage.find(L"iVBORw0KGgo") == 0 && typeImage.find(L"iVBORw0KGgo") == 0 && exeImage != typeImage);
        {
            const auto ui = setup::Join(root, L"tool.ui.json");
            PutTestIcon(setup::Join(root, L"brand.ico"));
            auto display = automation::ParseJson(R"({"schemaVersion":1,"id":"org.example.tool","displayName":"Tool Plus","description":"Details","developer":"Author","icon":"brand.ico","projectUrl":"https://example.org/tool","issuesUrl":"https://example.org/tool/issues","translations":{"zh-CN":{"displayName":"工具","description":"说明"}}})");
            const auto readDisplay = [&]() {
                if (call(SETUP_LIST_PROGRAMS, Json::Object()) != 0 || reply.At(L"incomplete").Bool()) return Json{};
                for (const auto& row : reply.At(L"entries").array)
                    if (row.At(L"id").text == L"org.example.tool" && row.At(L"status").text == L"adapted") return row.At(L"display");
                return Json{};
            };
            REQUIRE(readDisplay().At(L"version").String() == L"1.0.0");
            Put(ui, automation::WriteJson(display));
            auto details = readDisplay();
            REQUIRE(details.At(L"displayName").String() == L"Tool Plus" && details.At(L"developer").String() == L"Author");
            REQUIRE(details.At(L"translations").At(L"zh-CN").At(L"description").String() == L"说明");
            REQUIRE(imageOf(L"Example Tool").find(L"iVBORw0KGgo") == 0 && imageOf(L"Example Tool") != exeImage);
            auto open = automation::ParseJson(R"({"id":"org.example.tool","field":"issuesUrl","url":"https://example.org/tool/issues"})");
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == 0 && !commit);
            for (auto conflict : {Duplicate::Enabled, Duplicate::Disabled}) {
                duplicateFixture = conflict;
                REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"incomplete").Bool());
                REQUIRE(listed(L"ordinary.ps1", L"ordinary") && listed(L"工具.lnk", L"ordinary"));
                for (const auto& file : {registration, setup::Join(registry, L"org.example.tool.JSON")}) {
                    const auto& rows = reply.At(L"entries").array;
                    REQUIRE(std::count_if(rows.begin(), rows.end(), [&](const auto& row) {
                        return row.At(L"id").text == file && row.At(L"status").text == L"invalid"
                            && !row.Has(L"revision") && !row.Has(L"candidate") && !row.Has(L"verification");
                    }) == 1);
                }
                REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == ERROR_RETRY && !commit);
            }
            duplicateFixture = Duplicate::None;
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == 0 && !commit);
            open[L"requireVerified"] = Json(true);
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == ERROR_RETRY);
            open[L"requireVerified"] = Json(false);
            open[L"field"] = Json(L"projectUrl");
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == ERROR_RETRY);
            open[L"url"] = display.At(L"projectUrl");
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == 0);
            display[L"projectUrl"] = Json(L"https://example.org/changed");
            display[L"developer"] = Json(L"Bad\u202ename");
            display[L"description"] = Json(std::wstring(513, L'a'));
            display[L"icon"] = Json(L"..\\brand.ico");
            Put(ui, automation::WriteJson(display));
            REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == ERROR_RETRY);
            details = readDisplay();
            REQUIRE(!details.Has(L"developer") && !details.Has(L"description") && imageOf(L"Example Tool") == exeImage);
            for (PCWSTR url : {L"file:///app.exe", L"http://example.org", L"https://user@example.org/",
                    L"https://example.org\\foo", L"https://127.0.0.1/", L"https://test.example:44/", L"https://x.example/\" /cmd"}) {
                display[L"projectUrl"] = Json(url);
                Put(ui, automation::WriteJson(display));
                REQUIRE(!readDisplay().Has(L"projectUrl"));
                open[L"url"] = Json(url);
                REQUIRE(call(SETUP_OPEN_PROGRAM_LINK, open) == ERROR_INVALID_PARAMETER);
            }
            display[L"id"] = Json(L"org.example.unrelated");
            Put(ui, automation::WriteJson(display));
            REQUIRE(readDisplay().object.size() == 1);
            Put(ui, "not json");
            REQUIRE(readDisplay().object.size() == 1);
            Put(ui, std::string(8193, ' '));
            REQUIRE(readDisplay().object.size() == 1);
        }
        {
            const auto original = setup::Join(folder, L"ordinary.ps1");
            const auto backup = setup::Join(parked, L"ordinary.ps1");
            auto off = toggle(L"ordinary.ps1", false);
            Put(original, "# changed after listing");
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, off) == ERROR_RETRY && !commit);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"ordinary.ps1", false)) == 0 && commit == 1);
            const auto on = toggle(L"ordinary.ps1", true);
            REQUIRE(listed(L"ordinary.ps1", L"disabled"));
            Put(original, "# name taken");
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, on) != 0 && !commit);
            REQUIRE(automation::ReadBytes(original) == "# name taken" && automation::ReadBytes(backup) == "# changed after listing");
            REQUIRE(MoveFileW(original.c_str(), setup::Join(nested, L"saved.ps1").c_str()));
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, on) == 0 && commit == 1);
            REQUIRE(automation::ReadBytes(original) == "# changed after listing");
        }
        unprobedTarget = manifest;
        simulatedDrive = setup::ui::ProgramDrive::Unverified;
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"incomplete").Bool());
        REQUIRE(listed(L"org.example.tool", L"unavailable") && listed(L"工具.lnk", L"ordinary") && !targetProbes);
        unprobedTarget.clear();
        const auto policy = setup::Join(paths.defaultDirectory, automation::contract::PolicyFile);
        Put(policy, "invalid policy");
        unprobedTarget = target;
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"incomplete").Bool());
        REQUIRE(listed(L"工具.lnk", L"ordinary") && listed(L"Example Tool", L"invalid") && !targetProbes);
        simulatedDrive = setup::ui::ProgramDrive::Missing;
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"工具.lnk", L"unavailable") && !targetProbes);
        unprobedTarget.clear();
        Put(policy, R"({"schemaVersion":1,"budgetMs":30000,"feedback":"quiet"})");
        auto second = spec, other = record;
        second[L"id"] = Json(L"org.example.other"); second[L"name"] = Json(L"Other Tool");
        second[L"entry"][L"path"] = Json(L"other.exe");
        REQUIRE(CopyFileW(target.c_str(), setup::Join(root, L"other.exe").c_str(), TRUE));
        second[L"dependsOn"] = automation::ParseJson(R"([{"id":"org.example.tool"}])");
        const auto secondManifest = setup::Join(root, L"other.json");
        Put(secondManifest, automation::WriteJson(second));
        other[L"id"] = Json(L"org.example.other"); other[L"manifestPath"] = Json(secondManifest);
        const auto secondRegistration = setup::Join(registry, L"org.example.other.json");
        Put(secondRegistration, automation::WriteJson(other));
        {
            const auto stale = toggle(L"Example Tool", false);
            auto edited = record;
            auto overrides = automation::ParseJson(R"({"arguments":["","a b","中文"],"config":{"flag":true},"timeoutMs":2000,"maxAttempts":1})");
            edited[L"overrides"] = overrides;
            Put(registration, automation::WriteJson(edited));
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, stale) == ERROR_RETRY && !commit);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"Example Tool", false)) == 0 && commit == 1);
            overrides[L"enabled"] = Json(false);
            REQUIRE(automation::WriteJson(automation::ParseJson(automation::ReadBytes(registration)).At(L"overrides")) == automation::WriteJson(overrides));
            const auto on = toggle(L"Example Tool", true);
            REQUIRE(listed(L"Other Tool", L"dependency-blocked") && listed(L"Example Tool", L"adapted-disabled"));
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"Other Tool", false)) == 0 && commit == 1);
            const auto dependent = toggle(L"Other Tool", true);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, dependent) == ERROR_DEPENDENCY_NOT_FOUND && !commit);
            // A duplicate shortcut must not be silently enabled alongside a registered extension.
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, on) == ERROR_ALREADY_EXISTS && !commit);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"工具.lnk", false)) == 0 && commit == 1);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, on) == 0 && commit == 1);
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, dependent) == 0 && commit == 1);
            overrides[L"enabled"] = Json(true);
            REQUIRE(automation::WriteJson(automation::ParseJson(automation::ReadBytes(registration)).At(L"overrides")) == automation::WriteJson(overrides));
            REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"Other Tool", L"adapted"));
            REQUIRE(call(SETUP_SET_PROGRAM_ENABLED, toggle(L"工具.lnk", true)) == ERROR_ALREADY_EXISTS && !commit);
            REQUIRE(MoveFileW(setup::Join(parked, L"工具.lnk").c_str(), setup::Join(folder, L"工具.lnk").c_str()));
            Put(registration, automation::WriteJson(record));
        }
        for (const auto dependency : {L"org.example.missing", L"org.example.broken"}) {
            auto needs = spec;
            auto deps = second.At(L"dependsOn");
            deps.array[0][L"id"] = Json(dependency);
            needs[L"dependsOn"] = std::move(deps);
            Put(manifest, automation::WriteJson(needs));
            REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && !reply.At(L"incomplete").Bool());
            REQUIRE(listed(L"Example Tool", L"dependency-blocked") && listed(L"Other Tool", L"dependency-blocked"));
            REQUIRE(!listed(L"工具.lnk", L"ordinary")); // The runner still suppresses this duplicate.
        }
        Put(manifest, automation::WriteJson(spec));
        auto versioned = second;
        versioned[L"dependsOn"].array[0][L"minimumVersion"] = Json(L"1.0.1");
        Put(secondManifest, automation::WriteJson(versioned));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"Other Tool", L"dependency-blocked"));
        versioned[L"dependsOn"].array[0][L"minimumVersion"] = Json(L"1.0.0");
        Put(secondManifest, automation::WriteJson(versioned));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"Other Tool", L"adapted"));
        auto disabled = record; disabled[L"overrides"][L"enabled"] = Json(false);
        Put(registration, automation::WriteJson(disabled));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"Other Tool", L"dependency-blocked"));
        Put(registration, automation::WriteJson(record));
        unprobedTarget = manifest; simulatedDrive = setup::ui::ProgramDrive::Unverified;
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"incomplete").Bool());
        REQUIRE(listed(L"Other Tool", L"adapted") && listed(L"工具.lnk", L"ordinary") && !targetProbes);
        unprobedTarget.clear();
        auto cyclic = spec;
        cyclic[L"dependsOn"] = automation::ParseJson(R"([{"id":"org.example.other"}])");
        Put(manifest, automation::WriteJson(cyclic));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"incomplete").Bool());
        REQUIRE(listed(L"工具.lnk", L"ordinary") && listed(L"Example Tool", L"invalid"));
        REQUIRE(DeleteFileW(secondRegistration.c_str()));
        Put(manifest, automation::WriteJson(spec));
        record[L"overrides"][L"enabled"] = Json(false); Put(registration, automation::WriteJson(record));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"entries").array.size() == 4);
        REQUIRE(listed(L"Example Tool", L"adapted-disabled") && listed(L"工具.lnk", L"ordinary"));
        const auto linkImage = imageOf(L"工具.lnk");
        REQUIRE(linkImage.find(L"iVBORw0KGgo") == 0 && linkImage != exeImage && imageOf(L"Example Tool") == exeImage);
        REQUIRE(MoveFileW(iconPath.c_str(), setup::Join(root, L"moved.ico").c_str()));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && imageOf(L"工具.lnk") == exeImage);
        // Disabled records on an offline drive need no package reads to remain visible.
        unprobedTarget = manifest;
        simulatedDrive = setup::ui::ProgramDrive::Unverified;
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"org.example.tool", L"disabled"));
        unprobedTarget.clear();
        auto hosted = spec;
        hosted[L"entry"][L"runtime"] = Json(L"powershell");
        hosted[L"entry"][L"path"] = Json(L"disabled.ps1");
        hosted[L"entry"][L"hostPath"] = Json(target);
        Put(setup::Join(root, L"disabled.ps1"), "# never executed");
        Put(manifest, automation::WriteJson(hosted));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"Example Tool", L"adapted-disabled"));
        unprobedTarget = target;
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"org.example.tool", L"disabled") && !targetProbes);
        record[L"overrides"][L"enabled"] = Json(true); Put(registration, automation::WriteJson(record));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"incomplete").Bool());
        REQUIRE(listed(L"org.example.tool", L"unavailable") && listed(L"工具.lnk", L"ordinary") && !targetProbes);
        record[L"overrides"][L"enabled"] = Json(false); Put(registration, automation::WriteJson(record));
        unprobedTarget.clear();
        spec[L"id"] = Json(L"org.example.different"); Put(manifest, automation::WriteJson(spec));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"org.example.tool", L"disabled"));
        record[L"overrides"][L"enabled"] = Json(true); Put(registration, automation::WriteJson(record));
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && listed(L"org.example.tool", L"invalid") && listed(L"工具.lnk", L"ordinary"));
        for (unsigned i = 0; i < 256; ++i) Put(setup::Join(folder, L"item-" + std::to_wstring(i) + L".ps1"), "");
        REQUIRE(call(SETUP_LIST_PROGRAMS, Json::Object()) == 0 && reply.At(L"incomplete").Bool() && listed(L"org.example.broken", L"invalid"));
        REQUIRE(reply.At(L"entries").array.size() >= 256 && reply.At(L"icons").array.size() < 8);
        pick[L"testSelection"] = Json(argv[2]);
        REQUIRE(call(SETUP_ADD_PROGRAM, pick) != 0 && commit == 0); // Outside harness root.
        pick[L"testSelection"] = Json(L"");
        REQUIRE(call(SETUP_DIRECTORY, pick) == 0 && reply.At(L"path").String().empty());
        auto prefs = Json::Object(); prefs[L"dark"] = Json(false); prefs[L"language"] = Json(L"ja-JP");
        REQUIRE(call(SETUP_PREFERENCES, prefs) == 0 && reply.At(L"preferences").At(L"resolvedLanguage").String() == L"ja-JP");
        prefs[L"language"] = Json(L"bad"); REQUIRE(call(SETUP_PREFERENCES, prefs) != 0);
        auto location = Json::Object(); location[L"location"] = Json(L"windows");
        auto addExe = Json::Object(); addExe[L"testSelection"] = Json(target);
        REQUIRE(call(SETUP_ADD_PROGRAM, addExe) == 0 && commit == 1);
        const auto originalLink = automation::ReadBytes(setup::CompanionShortcutPath(folder, target));
        const auto sameName = setup::Join(nested, L"tool.exe");
        REQUIRE(CopyFileW(target.c_str(), sameName.c_str(), TRUE));
        addExe[L"testSelection"] = Json(sameName);
        REQUIRE(call(SETUP_ADD_PROGRAM, addExe) == ERROR_ALREADY_EXISTS && !commit && reply.At(L"conflictDirectory").String() == folder);
        auto programFolder = Json::Object(); programFolder[L"location"] = Json(L"program-conflict");
        REQUIRE(call(SETUP_OPEN_LOCATION, programFolder) == 0 && !commit);
        programFolder[L"path"] = Json(root);
        REQUIRE(call(SETUP_OPEN_LOCATION, programFolder) == ERROR_INVALID_DATA);
        REQUIRE(automation::ReadBytes(setup::CompanionShortcutPath(folder, target)) == originalLink);
        REQUIRE(call(SETUP_OPEN_LOCATION, location) == 0); // No real Settings process.
        location[L"location"] = Json(L"report");
        REQUIRE(call(SETUP_OPEN_LOCATION, location) == 0 && !commit);
        REQUIRE(call(SETUP_OPEN_LOCATION, automation::ParseJson(R"({"location":"report","body":"secret"})")) != 0);
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"status"})")) == 0);
        REQUIRE(reply.At(L"recording").Bool() && reply.At(L"history").String().empty());
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"disable"})")) == 0);
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"history"})")) == 0);
        REQUIRE(!reply.At(L"recording").Bool() && reply.At(L"status").String()==L"off" && reply.At(L"history").String().empty());
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"enable"})")) == 0 && reply.At(L"recording").Bool());
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"history"})")) == 0 && reply.At(L"history").String().empty());
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"history","path":"test"})")) != 0);
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"upload"})")) != 0);
        REQUIRE(call(SETUP_FEEDBACK, automation::ParseJson(R"({"operation":"disable"})")) == 0 && !reply.At(L"recording").Bool());
        location[L"location"] = Json(L"project");
        REQUIRE(call(SETUP_OPEN_LOCATION, location) == 0 && !commit); // No real browser.
        REQUIRE(call(SETUP_OPEN_LOCATION, automation::ParseJson(R"({"location":"project","url":"https://example.org/"})")) != 0);
        location[L"location"] = Json(L"https://example.org/");
        REQUIRE(call(SETUP_OPEN_LOCATION, location) != 0);
        location[L"location"] = Json(L"cmd.exe"); REQUIRE(call(SETUP_OPEN_LOCATION, location) != 0);
        location[L"location"] = Json(L"conflict");
        REQUIRE(call(SETUP_OPEN_LOCATION, location) == ERROR_NOT_FOUND);
        REQUIRE(CopyFileW(shortcut.c_str(), paths.settingsLink.c_str(), FALSE));
        SetupBridgeBuffer conflict{};
        REQUIRE(setup_bridge_read_state(reinterpret_cast<const uint8_t*>(pathJson.data()), pathJson.size(), &conflict) == ERROR_ALREADY_EXISTS);
        const auto error = automation::ParseJson({reinterpret_cast<char*>(conflict.data), conflict.length});
        setup_bridge_free(&conflict);
        REQUIRE(error.At(L"nativeError").Integer(0, MAXDWORD) == ERROR_ALREADY_EXISTS
            && error.At(L"conflictDirectory").String() == paths.defaultDirectory && !error.At(L"message").String().empty());
        REQUIRE(call(SETUP_SAVE, Options(options)) == ERROR_ALREADY_EXISTS && !commit);
        REQUIRE(reply.At(L"conflictDirectory").String() == paths.defaultDirectory && reply.At(L"commit").String() == L"not-started");
        REQUIRE(automation::ReadBytes(paths.settingsLink) == automation::ReadBytes(shortcut));
        REQUIRE(call(SETUP_OPEN_LOCATION, location) == 0 && !commit);
        location[L"path"] = Json(root);
        REQUIRE(call(SETUP_OPEN_LOCATION, location) == ERROR_INVALID_DATA);
        puts("PASS bridge actions: native validation, commit states, committed response OOM, isolated save/env preservation, user lock, original shortcut import, cancellation, preferences and fixed locations");
        return 0;
    } catch (...) { memory_fault::armed = false; puts("FAIL bridge action exception"); return 50; }
}
