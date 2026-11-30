// QuickJump integration tests. Dialogs run in a separate process (dialog_host.exe) so every message
// crosses a process boundary exactly as with real applications.
//
//   integration_test.exe                      config + dialog tests (no Explorer windows, no focus changes)
//   integration_test.exe --explorer           + opens a temp folder in Explorer and resolves it
//   integration_test.exe --e2e QuickJump.exe  + drives the real app: hotkey scoping, Click-Switch, hotkey cycling
//                                               (briefly moves keyboard focus; restores it afterwards)
#include "../src/config.hpp"
#include "../src/dialog_switcher.hpp"
#include "../src/explorer_tracker.hpp"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            wprintf(L"  [FAIL] line %d: %hs\n", __LINE__, #cond);                \
        }                                                                        \
    } while (0)

std::wstring g_exeDir;
std::wstring g_alpha; // Temp folders with distinctive leaf names, so navigation checks are unambiguous
std::wstring g_beta;

template <typename Pred>
bool WaitUntil(Pred pred, DWORD timeoutMs, DWORD stepMs = 10) {
    DWORD start = GetTickCount();
    for (;;) {
        if (pred()) return true;
        if (GetTickCount() - start >= timeoutMs) return false;
        MSG msg; // Pumped so the test's own WinEvent hook can record foreground changes
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(stepMs);
    }
}

std::wstring ClassOf(HWND h) {
    wchar_t cls[128] = {};
    GetClassNameW(h, cls, 127);
    return cls;
}

// Foreground changes as the system reported them, to tell harness glitches apart from QuickJump bugs.
std::vector<std::wstring> g_foregroundEvents;

void CALLBACK RecordForeground(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    g_foregroundEvents.push_back(ClassOf(hwnd));
}

void PrintForegroundEvents(const wchar_t* step) {
    wprintf(L"  %ls: foreground", step);
    for (const std::wstring& cls : g_foregroundEvents) wprintf(L" -> %ls", cls.c_str());
    wprintf(L"\n");
    g_foregroundEvents.clear();
}

std::wstring Text(HWND h) {
    if (!h) return {};
    wchar_t buf[1024] = {};
    DWORD_PTR r = 0;
    if (!SendMessageTimeoutW(h, WM_GETTEXT, 1024, reinterpret_cast<LPARAM>(buf), SMTO_ABORTIFHUNG, 2000, &r)) return L"<timeout>";
    return buf;
}

void SetText(HWND h, const wchar_t* text) {
    DWORD_PTR r = 0;
    SendMessageTimeoutW(h, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 2000, &r);
}

std::wstring Leaf(const std::wstring& path) {
    size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool Contains(const std::wstring& hay, const std::wstring& needle) {
    return !needle.empty() && hay.find(needle) != std::wstring::npos;
}

// Breadcrumb text ends with the folder name ("Address: D:\x\QuickJump" or "Address: Downloads").
bool EndsWith(const std::wstring& text, const std::wstring& leaf) {
    return !leaf.empty() && text.size() >= leaf.size() && text.compare(text.size() - leaf.size(), leaf.size(), leaf) == 0;
}

// ---------------------------------------------------------------- dialog host process

struct Host {
    PROCESS_INFORMATION pi{};
    HANDLE out = nullptr;
};

Host Launch(const wchar_t* mode) {
    Host h;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE write = nullptr;
    CreatePipe(&h.out, &write, &sa, 0);
    SetHandleInformation(h.out, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write;
    si.hStdError = write;
    std::wstring cmd = L"\"" + g_exeDir + L"dialog_host.exe\" " + mode;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &h.pi)) {
        wprintf(L"  cannot start dialog_host.exe (%lu)\n", GetLastError());
    }
    CloseHandle(write);
    return h;
}

// Closes any dialog still open and returns what the host printed ("CANCEL" / "RESULT <path>").
std::wstring Finish(Host& h, HWND dlg, WPARAM closeCmd = IDCANCEL) {
    if (dlg && IsWindow(dlg)) PostMessageW(dlg, WM_COMMAND, closeCmd, 0);
    if (WaitForSingleObject(h.pi.hProcess, 5000) != WAIT_OBJECT_0) TerminateProcess(h.pi.hProcess, 1);
    char buf[2048] = {};
    DWORD n = 0;
    ReadFile(h.out, buf, sizeof(buf) - 1, &n, nullptr);
    CloseHandle(h.out);
    CloseHandle(h.pi.hProcess);
    CloseHandle(h.pi.hThread);
    std::wstring s(buf, buf + n);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r')) s.pop_back();
    return s;
}

struct FindCtx {
    DWORD pid;
    const wchar_t* cls;
    HWND found;
};

BOOL CALLBACK FindWindowProc(HWND h, LPARAM lp) {
    auto* c = reinterpret_cast<FindCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == c->pid && IsWindowVisible(h) && ClassOf(h) == c->cls) {
        c->found = h;
        return FALSE;
    }
    return TRUE;
}

HWND WaitForWindow(DWORD pid, const wchar_t* cls, DWORD timeoutMs = 8000, DWORD stepMs = 10) {
    FindCtx ctx{pid, cls, nullptr};
    WaitUntil([&] {
        EnumWindows(FindWindowProc, reinterpret_cast<LPARAM>(&ctx));
        return ctx.found != nullptr;
    }, timeoutMs, stepMs);
    return ctx.found;
}

HWND WaitForDialog(DWORD pid, DWORD timeoutMs = 8000, DWORD stepMs = 10) {
    return WaitForWindow(pid, L"#32770", timeoutMs, stepMs);
}

BOOL CALLBACK FindBreadcrumbProc(HWND c, LPARAM lp) {
    if (ClassOf(c) == L"Breadcrumb Parent") {
        *reinterpret_cast<HWND*>(lp) = FindWindowExW(c, nullptr, L"ToolbarWindow32", nullptr);
        return FALSE;
    }
    return TRUE;
}

// Text describing the dialog's current folder: breadcrumb (modern) or "Save in" combo (legacy).
std::wstring CurrentFolderText(HWND dlg) {
    HWND crumb = nullptr;
    EnumChildWindows(dlg, FindBreadcrumbProc, reinterpret_cast<LPARAM>(&crumb));
    if (crumb) return Text(crumb);
    return Text(GetDlgItem(dlg, 0x471));
}

// ---------------------------------------------------------------- tests

void TestConfig() {
    HotkeySpec spec;
    CHECK(ParseHotkeyString(L"Ctrl+G", spec) && spec.vk == 'G' && spec.modifiers == (MOD_CONTROL | MOD_NOREPEAT));
    CHECK(ParseHotkeyString(L"ctrl + shift + alt + F10", spec) && spec.vk == VK_F10 &&
          spec.modifiers == (MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_NOREPEAT));
    CHECK(ParseHotkeyString(L"Win+Num5", spec) && spec.vk == VK_NUMPAD5 && (spec.modifiers & MOD_WIN));
    CHECK(ParseHotkeyString(L"Alt+Down", spec) && spec.vk == VK_DOWN);
    CHECK(ParseHotkeyString(L"   ", spec) && !spec.IsValid());
    CHECK(!ParseHotkeyString(L"Ctrl+NotAValidKeyName", spec));
    CHECK(!ParseHotkeyString(L"Ctrl+G+H", spec));
    CHECK(!ParseHotkeyString(L"Ctrl+Shift", spec));
    CHECK(!ParseHotkeyString(L"F25", spec));

    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring iniPath = std::wstring(tempDir) + L"quickjump_test_cfg.ini";
    DeleteFileW(iniPath.c_str());

    AppConfig def = LoadOrCreateConfig(iniPath);
    CHECK(GetFileAttributesW(iniPath.c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(def.clickSwitch && def.showTrayIcon && def.focusFilenameAfterJump && def.cycleOnRepeat && !def.debugLog);
    CHECK(def.jumpActiveHotkey.vk == 'G' && def.problems.empty());

    WritePrivateProfileStringW(L"General", L"click_switch", L"false", iniPath.c_str());
    WritePrivateProfileStringW(L"General", L"click_switch_timeout_ms", L"2500", iniPath.c_str());
    WritePrivateProfileStringW(L"General", L"debug_log", L"yes", iniPath.c_str());
    WritePrivateProfileStringW(L"Hotkeys", L"jump_active", L"Alt+J", iniPath.c_str());
    AppConfig custom = LoadOrCreateConfig(iniPath);
    CHECK(!custom.clickSwitch && custom.clickSwitchTimeoutMs == 2500 && custom.debugLog);
    CHECK(custom.jumpActiveHotkey.vk == 'J' && custom.jumpActiveHotkey.modifiers == (MOD_ALT | MOD_NOREPEAT));

    WritePrivateProfileStringW(L"Hotkeys", L"jump_active", L"Ctrl+Bogus", iniPath.c_str());
    AppConfig broken = LoadOrCreateConfig(iniPath);
    CHECK(broken.jumpActiveHotkey.vk == 'G');            // Falls back to the default...
    CHECK(Contains(broken.problems, L"jump_active"));   // ...and reports the bad value

    DeleteFileW(iniPath.c_str());
    wprintf(L"[done] config parsing\n");
}

void TestFileDialog(const wchar_t* mode, DialogKind expectedKind, bool typedName) {
    Host h = Launch(mode);
    HWND dlg = WaitForDialog(h.pi.dwProcessId);
    CHECK(dlg != nullptr);
    if (!dlg) {
        Finish(h, nullptr);
        return;
    }
    DWORD shown = GetTickCount();
    bool ready = WaitUntil([&] { return DialogSwitcher::IsFileDialog(dlg); }, 5000);
    CHECK(ready);
    DWORD readyMs = GetTickCount() - shown;
    Sleep(150);

    DialogControls ctrl = DialogSwitcher::InspectDialog(dlg);
    CHECK(ctrl.kind == expectedKind);
    if (typedName) {
        CHECK(ctrl.filenameEdit != nullptr);
        SetText(ctrl.filenameEdit, L"typed_by_user.txt"); // As if the user had typed a new name
    }

    for (const std::wstring* target : {&g_alpha, &g_beta}) {
        DWORD t0 = GetTickCount();
        SwitchResult r = DialogSwitcher::SwitchFolder(dlg, *target, false);
        DWORD tookMs = GetTickCount() - t0;
        CHECK(r == SwitchResult::Ok);
        bool arrived = WaitUntil([&] { return EndsWith(CurrentFolderText(dlg), Leaf(*target)); }, 4000);
        CHECK(arrived);
        Sleep(150); // Let any asynchronous dialog-side filename reset happen before checking
        CHECK(IsWindow(dlg) && IsWindowVisible(dlg));
        if (typedName) CHECK(Text(ctrl.filenameEdit) == L"typed_by_user.txt");
        wprintf(L"  %-7ls ready after %4lu ms, switch %3lu ms -> \"%ls\"\n", mode, readyMs, tookMs, CurrentFolderText(dlg).c_str());
    }

    std::wstring out = Finish(h, dlg);
    CHECK(out == L"CANCEL"); // Navigation must never accept the dialog
    wprintf(L"[done] %ls dialog\n", mode);
}

void TestBrowseForFolder() {
    Host h = Launch(L"browse");
    HWND dlg = WaitForDialog(h.pi.dwProcessId);
    CHECK(dlg && WaitUntil([&] { return DialogSwitcher::IsFileDialog(dlg); }, 5000));
    CHECK(DialogSwitcher::InspectDialog(dlg).kind == DialogKind::BrowseForFolder);
    CHECK(DialogSwitcher::SwitchFolder(dlg, g_alpha, false) == SwitchResult::Ok);
    Sleep(300);
    std::wstring out = Finish(h, dlg, IDOK); // Accept: the result shows what got selected
    CHECK(out == L"RESULT " + g_alpha);
    wprintf(L"[done] SHBrowseForFolder dialog -> %ls\n", out.c_str());
}

void TestNonFileDialogRejected() {
    Host h = Launch(L"msgbox");
    HWND dlg = WaitForDialog(h.pi.dwProcessId);
    CHECK(dlg != nullptr);
    Sleep(300);
    CHECK(!DialogSwitcher::IsFileDialog(dlg));
    CHECK(DialogSwitcher::SwitchFolder(dlg, g_alpha, false) == SwitchResult::NotFileDialog);
    Finish(h, dlg, IDOK);
    wprintf(L"[done] non-file #32770 dialog rejected\n");
}

// ---------------------------------------------------------------- Explorer

HWND OpenExplorerAt(const std::wstring& folder, ExplorerTracker& tracker) {
    ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"\"" + folder + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    HWND window = nullptr;
    WaitUntil([&] {
        for (const ExplorerFolder& f : tracker.AllFolderPaths(nullptr)) {
            if (ExplorerTracker::SamePath(f.path, folder)) {
                window = f.window;
                return true;
            }
        }
        return false;
    }, 10000, 100);
    return window;
}

// Closes the test folder's window only if it holds nothing else (never touches the user's own tabs).
void CloseExplorerIfOnlyTab(HWND window) {
    HWND first = FindWindowExW(window, nullptr, L"ShellTabWindowClass", nullptr);
    if (first && !FindWindowExW(window, first, L"ShellTabWindowClass", nullptr)) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    } else {
        wprintf(L"  note: test folder opened as a tab in an existing window; left it open\n");
    }
}

HWND TestExplorerTracker(ExplorerTracker& tracker) {
    HWND window = OpenExplorerAt(g_alpha, tracker);
    CHECK(window != nullptr);
    if (!window) return nullptr;

    // Warm numbers reflect the running app, which keeps the ShellWindows connection cached.
    tracker.AllFolderPaths(window);
    LARGE_INTEGER f, a, b, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    std::wstring active = tracker.ActiveFolderPath(window);
    QueryPerformanceCounter(&b);
    std::vector<ExplorerFolder> all = tracker.AllFolderPaths(window);
    QueryPerformanceCounter(&c);

    CHECK(ExplorerTracker::SamePath(active, g_alpha));
    CHECK(!all.empty() && ExplorerTracker::SamePath(all.front().path, g_alpha)); // Preferred window first
    wprintf(L"  active tab resolved in %.2f ms; %zu open folder(s) listed in %.2f ms:\n",
            (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart, all.size(), (c.QuadPart - b.QuadPart) * 1000.0 / f.QuadPart);
    for (const ExplorerFolder& folder : all) wprintf(L"    %ls\n", folder.path.c_str());
    wprintf(L"[done] Explorer tracking\n");
    return window;
}

// ---------------------------------------------------------------- end-to-end with the real app

void PumpFor(DWORD ms) {
    WaitUntil([] { return false; }, ms);
}

// A background test process can only force activation heuristically, and the shell (e.g. a secondary
// taskbar) sometimes takes it straight back; the activation must still hold a moment later.
bool ForceForeground(HWND hwnd) {
    for (int attempt = 0; attempt < 8; ++attempt) {
        HWND fg = GetForegroundWindow();
        DWORD fgThread = GetWindowThreadProcessId(fg, nullptr);
        DWORD me = GetCurrentThreadId();
        bool attached = fgThread && fgThread != me && AttachThreadInput(me, fgThread, TRUE);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        if (attached) AttachThreadInput(me, fgThread, FALSE);
        if (WaitUntil([&] { return GetForegroundWindow() == hwnd; }, 300)) {
            PumpFor(150);
            if (GetForegroundWindow() == hwnd) return true;
        }
    }
    return false;
}

// QuickJump owns Ctrl+G exactly when registering it ourselves fails.
bool CtrlGTakenByQuickJump() {
    if (RegisterHotKey(nullptr, 0x5150, MOD_CONTROL | MOD_NOREPEAT, 'G')) {
        UnregisterHotKey(nullptr, 0x5150);
        return false;
    }
    return GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
}

void TestEndToEnd(const std::wstring& appExe, HWND explorerAlpha, ExplorerTracker& tracker) {
    if (FindWindowW(L"QuickJumpHiddenHostWnd", nullptr)) {
        wprintf(L"  [SKIP] another QuickJump instance is running; exit it first\n");
        ++g_failures;
        return;
    }
    if (!explorerAlpha) return;

    // Private copy with a known config, so the user's quickjump.ini is never touched.
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring dir = std::wstring(tempDir) + L"QuickJumpE2E\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring exe = dir + L"QuickJump.exe";
    std::wstring ini = dir + L"quickjump.ini";
    CHECK(CopyFileW(appExe.c_str(), exe.c_str(), FALSE));
    DeleteFileW(ini.c_str());
    DeleteFileW((dir + L"quickjump.log").c_str());
    LoadOrCreateConfig(ini);
    WritePrivateProfileStringW(L"General", L"debug_log", L"true", ini.c_str());
    WritePrivateProfileStringW(L"General", L"show_tray_icon", L"false", ini.c_str());

    HWND userForeground = GetForegroundWindow();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION app{};
    std::wstring cmd = L"\"" + exe + L"\"";
    CHECK(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &app));
    HWND qj = nullptr;
    WaitUntil([&] { return (qj = FindWindowW(L"QuickJumpHiddenHostWnd", nullptr)) != nullptr; }, 5000);
    CHECK(qj != nullptr);

    HWINEVENTHOOK hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, RecordForeground,
                                         0, 0, WINEVENT_OUTOFCONTEXT);
    // Like a user choosing "Save As" in an app: the app window is active, then it opens the dialog,
    // which Windows activates before the dialog has built its controls (the old "hotkey sometimes dead" race).
    auto openDialogLikeAnApp = [&](Host& host, const wchar_t* mode) -> HWND {
        host = Launch(mode);
        HWND owner = WaitForWindow(host.pi.dwProcessId, L"QuickJumpTestOwner");
        CHECK(owner && ForceForeground(owner));
        HWND dialog = WaitForDialog(host.pi.dwProcessId, 8000, 1);
        CHECK(dialog != nullptr);
        // IFileDialog hides and re-shows itself while starting; if it doesn't reclaim focus, click it like a user would.
        if (dialog && !WaitUntil([&] { return GetForegroundWindow() == dialog; }, 1500)) CHECK(ForceForeground(dialog));
        return dialog;
    };

    // 1) New dialog: the hotkey must become active by itself.
    Host save;
    HWND dlg = openDialogLikeAnApp(save, L"save --owner");
    DWORD t0 = GetTickCount();
    bool registered = WaitUntil([] { return CtrlGTakenByQuickJump(); }, 3000, 25);
    CHECK(registered);
    wprintf(L"  hotkey active %lu ms after the new dialog was activated\n", GetTickCount() - t0);
    PrintForegroundEvents(L"1 new dialog");

    // 2) Scoped: leaving the dialog releases Ctrl+G for other apps.
    CHECK(ForceForeground(explorerAlpha));
    CHECK(WaitUntil([] { return !CtrlGTakenByQuickJump(); }, 2000, 25));
    PrintForegroundEvents(L"2 to Explorer");

    // 3) Click-Switch: dialog -> Explorer (alpha) -> dialog jumps to alpha, filename untouched.
    CHECK(ForceForeground(dlg));
    CHECK(WaitUntil([&] { return EndsWith(CurrentFolderText(dlg), Leaf(g_alpha)); }, 3000));
    CHECK(Text(DialogSwitcher::InspectDialog(dlg).filenameEdit) == L"original_name.txt");
    wprintf(L"  Click-Switch -> \"%ls\"\n", CurrentFolderText(dlg).c_str());
    PrintForegroundEvents(L"3 back to dialog");

    // 4) Hotkey presses after a jump walk through every open folder and wrap around.
    std::vector<ExplorerFolder> all = tracker.AllFolderPaths(explorerAlpha);
    size_t index = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        if (ExplorerTracker::SamePath(all[i].path, g_alpha)) index = i;
    }
    for (size_t press = 0; press < all.size(); ++press) {
        index = (index + 1) % all.size();
        PostMessageW(qj, WM_HOTKEY, 1, MAKELPARAM(MOD_CONTROL, 'G'));
        bool moved = WaitUntil([&] { return EndsWith(CurrentFolderText(dlg), Leaf(all[index].path)); }, 3000);
        CHECK(moved);
        wprintf(L"  hotkey press %zu -> \"%ls\"\n", press + 1, CurrentFolderText(dlg).c_str());
    }
    CHECK(Finish(save, dlg) == L"CANCEL");

    // 5) Hotkey on a fresh Open dialog jumps to the most recent Explorer folder (alpha).
    Host open;
    HWND dlg2 = openDialogLikeAnApp(open, L"open --owner");
    CHECK(WaitUntil([] { return CtrlGTakenByQuickJump(); }, 3000, 25));
    PostMessageW(qj, WM_HOTKEY, 1, MAKELPARAM(MOD_CONTROL, 'G'));
    CHECK(WaitUntil([&] { return EndsWith(CurrentFolderText(dlg2), Leaf(g_alpha)); }, 3000));
    wprintf(L"  hotkey on new Open dialog -> \"%ls\"\n", CurrentFolderText(dlg2).c_str());
    PrintForegroundEvents(L"5 new Open dialog");
    CHECK(Finish(open, dlg2) == L"CANCEL");
    UnhookWinEvent(hook);

    // Shut down via the new command-line switch.
    std::wstring exitCmd = L"\"" + exe + L"\" --exit";
    PROCESS_INFORMATION stopper{};
    CreateProcessW(nullptr, exitCmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &stopper);
    CHECK(WaitForSingleObject(app.hProcess, 5000) == WAIT_OBJECT_0);
    if (stopper.hProcess) {
        CloseHandle(stopper.hProcess);
        CloseHandle(stopper.hThread);
    }
    CloseHandle(app.hProcess);
    CloseHandle(app.hThread);
    if (userForeground) ForceForeground(userForeground);
    wprintf(L"[done] end-to-end (log: %lsquickjump.log)\n", dir.c_str());
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    g_exeDir = self;
    g_exeDir.resize(g_exeDir.find_last_of(L'\\') + 1);

    bool explorer = false;
    std::wstring e2eApp;
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--explorer")) explorer = true;
        if (!wcscmp(argv[i], L"--e2e") && i + 1 < argc) {
            e2eApp = argv[++i];
            explorer = true;
        }
    }

    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring root = std::wstring(tempDir) + L"QuickJumpTest";
    g_alpha = root + L"\\qj_alpha_folder";
    g_beta = root + L"\\qj_beta_folder";
    CreateDirectoryW(root.c_str(), nullptr);
    CreateDirectoryW(g_alpha.c_str(), nullptr);
    CreateDirectoryW(g_beta.c_str(), nullptr);

    TestConfig();
    TestFileDialog(L"save", DialogKind::ModernFileDialog, true);
    TestFileDialog(L"open", DialogKind::ModernFileDialog, false);
    TestFileDialog(L"picker", DialogKind::ModernFileDialog, false);
    TestFileDialog(L"legacy", DialogKind::LegacyFileDialog, true);
    TestBrowseForFolder();
    TestNonFileDialogRejected();

    if (explorer) {
        ExplorerTracker tracker;
        HWND alphaWindow = TestExplorerTracker(tracker);
        if (!e2eApp.empty()) TestEndToEnd(e2eApp, alphaWindow, tracker);
        if (alphaWindow) CloseExplorerIfOnlyTab(alphaWindow);
    }

    CoUninitialize();
    if (g_failures == 0) {
        wprintf(L"ALL INTEGRATION TESTS PASSED\n");
        return 0;
    }
    wprintf(L"%d CHECK(S) FAILED\n", g_failures);
    return 1;
}
