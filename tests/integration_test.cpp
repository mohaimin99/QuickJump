#include "../src/config.hpp"
#include "../src/dialog_switcher.hpp"
#include "../src/explorer_tracker.hpp"

#include <windows.h>
#include <shobjidl.h>

#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>

namespace {

struct FindDlgCtx { DWORD pid; HWND found; };

BOOL CALLBACK FindProcessDialogProc(HWND h, LPARAM lp) {
    auto* c = reinterpret_cast<FindDlgCtx*>(lp);
    DWORD wpid = 0;
    GetWindowThreadProcessId(h, &wpid);
    if (wpid == c->pid && IsWindowVisible(h)) {
        wchar_t cls[64] = {};
        GetClassNameW(h, cls, 63);
        if (wcscmp(cls, L"#32770") == 0) {
            c->found = h;
            return FALSE;
        }
    }
    return TRUE;
}

HWND FindProcessDialog(DWORD pid) {
    FindDlgCtx ctx{pid, nullptr};
    EnumWindows(FindProcessDialogProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

std::wstring GetBreadcrumbText(HWND dlg) {
    DialogControls ctrl = DialogSwitcher::InspectDialog(dlg);
    if (!ctrl.breadcrumbToolbar) return {};
    wchar_t buf[512] = {};
    GetWindowTextW(ctrl.breadcrumbToolbar, buf, 511);
    return buf;
}

std::wstring GetFilenameText(HWND dlg) {
    DialogControls ctrl = DialogSwitcher::InspectDialog(dlg);
    if (!ctrl.filenameEdit) return {};
    wchar_t buf[512] = {};
    GetWindowTextW(ctrl.filenameEdit, buf, 511);
    return buf;
}

void TestHotkeyAndConfig() {
    HotkeySpec spec;
    assert(ParseHotkeyString(L"Ctrl+G", spec));
    assert(spec.IsValid());
    assert(spec.modifiers == (MOD_CONTROL | MOD_NOREPEAT));
    assert(spec.vk == 'G');

    assert(ParseHotkeyString(L"ctrl + shift + alt + F10", spec));
    assert(spec.IsValid());
    assert(spec.modifiers == (MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_NOREPEAT));
    assert(spec.vk == VK_F10);

    assert(ParseHotkeyString(L"   ", spec));
    assert(!spec.IsValid());

    assert(!ParseHotkeyString(L"Ctrl+NotAValidKeyName", spec));

    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring iniPath = std::wstring(tempDir) + L"quickjump_test_cfg.ini";
    DeleteFileW(iniPath.c_str());

    AppConfig defCfg = LoadOrCreateConfig(iniPath);
    assert(defCfg.clickSwitch == true);
    assert(defCfg.showTrayIcon == true);
    assert(defCfg.focusFilenameAfterJump == true);
    assert(defCfg.jumpActiveHotkey.vk == 'G');

    WritePrivateProfileStringW(L"General", L"click_switch", L"false", iniPath.c_str());
    WritePrivateProfileStringW(L"General", L"click_switch_timeout_ms", L"2500", iniPath.c_str());
    WritePrivateProfileStringW(L"Hotkeys", L"jump_active", L"Alt+J", iniPath.c_str());

    AppConfig customCfg = LoadOrCreateConfig(iniPath);
    assert(customCfg.clickSwitch == false);
    assert(customCfg.clickSwitchTimeoutMs == 2500);
    assert(customCfg.jumpActiveHotkey.vk == 'J');
    assert(customCfg.jumpActiveHotkey.modifiers == (MOD_ALT | MOD_NOREPEAT));

    DeleteFileW(iniPath.c_str());
    wprintf(L"[PASS] Hotkey & INI config tests\n");
}

void TestSaveDialogSwitching() {
    std::atomic<bool> done{false};
    std::thread ui([&]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IFileSaveDialog* pfsd = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfsd)))) {
            pfsd->SetFileName(L"my_important_file.txt");
            pfsd->Show(nullptr);
            pfsd->Release();
        }
        done = true;
        CoUninitialize();
    });

    HWND dlg = nullptr;
    for (int i = 0; i < 100 && !done; ++i) {
        Sleep(40);
        dlg = FindProcessDialog(GetCurrentProcessId());
        if (dlg && DialogSwitcher::IsFileDialog(dlg)) break;
        dlg = nullptr;
    }
    assert(dlg != nullptr);
    Sleep(150);

    DialogControls ctrl = DialogSwitcher::InspectDialog(dlg);
    assert(ctrl.kind == DialogKind::ModernFileDialog);
    assert(GetFilenameText(dlg) == L"my_important_file.txt");

    assert(DialogSwitcher::SwitchFolder(dlg, L"D:\\Code\\QuickJump", true));
    Sleep(200);
    std::wstring tb1 = GetBreadcrumbText(dlg);
    wprintf(L"  SaveDialog Jump 1 -> breadcrumb=\"%ls\", filename=\"%ls\"\n",
            tb1.c_str(), GetFilenameText(dlg).c_str());
    assert(tb1.find(L"QuickJump") != std::wstring::npos);
    assert(GetFilenameText(dlg) == L"my_important_file.txt");

    assert(DialogSwitcher::SwitchFolder(dlg, L"C:\\Windows", true));
    Sleep(200);
    std::wstring tb2 = GetBreadcrumbText(dlg);
    wprintf(L"  SaveDialog Jump 2 -> breadcrumb=\"%ls\", filename=\"%ls\"\n",
            tb2.c_str(), GetFilenameText(dlg).c_str());
    assert(tb2.find(L"Windows") != std::wstring::npos);
    assert(GetFilenameText(dlg) == L"my_important_file.txt");

    PostMessageW(dlg, WM_CLOSE, 0, 0);
    ui.join();
    wprintf(L"[PASS] IFileSaveDialog switching & filename preservation\n");
}

void TestFolderPickerSwitching() {
    std::atomic<bool> done{false};
    std::thread ui([&]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IFileOpenDialog* pfod = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfod)))) {
            DWORD opts = 0;
            pfod->GetOptions(&opts);
            pfod->SetOptions(opts | FOS_PICKFOLDERS);
            pfod->Show(nullptr);
            pfod->Release();
        }
        done = true;
        CoUninitialize();
    });

    HWND dlg = nullptr;
    for (int i = 0; i < 100 && !done; ++i) {
        Sleep(40);
        dlg = FindProcessDialog(GetCurrentProcessId());
        if (dlg && DialogSwitcher::IsFileDialog(dlg)) break;
        dlg = nullptr;
    }
    assert(dlg != nullptr);
    Sleep(150);

    assert(DialogSwitcher::SwitchFolder(dlg, L"D:\\Code\\QuickJump", true));
    Sleep(200);
    // Ensure folder picker stayed open (did not submit/close!) and navigated
    assert(IsWindow(dlg));
    std::wstring tb = GetBreadcrumbText(dlg);
    wprintf(L"  FolderPicker Jump -> breadcrumb=\"%ls\" (stillOpen=%d)\n", tb.c_str(), IsWindow(dlg));
    assert(tb.find(L"QuickJump") != std::wstring::npos);

    PostMessageW(dlg, WM_CLOSE, 0, 0);
    ui.join();
    wprintf(L"[PASS] IFileOpenDialog (FOS_PICKFOLDERS) switching\n");
}

void TestNonFileDialogRejected() {
    std::atomic<bool> done{false};
    std::thread ui([&]() {
        MessageBoxW(nullptr, L"Not a file dialog", L"QuickJump Test", MB_OK);
        done = true;
    });

    HWND dlg = nullptr;
    for (int i = 0; i < 100 && !done; ++i) {
        Sleep(30);
        dlg = FindProcessDialog(GetCurrentProcessId());
        if (dlg) break;
    }
    assert(dlg != nullptr);
    assert(!DialogSwitcher::IsFileDialog(dlg));
    PostMessageW(dlg, WM_CLOSE, 0, 0);
    ui.join();
    wprintf(L"[PASS] Non-file #32770 dialog rejection\n");
}

} // namespace

int wmain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    TestHotkeyAndConfig();
    TestSaveDialogSwitching();
    TestFolderPickerSwitching();
    TestNonFileDialogRejected();
    CoUninitialize();
    wprintf(L"ALL INTEGRATION TESTS PASSED\n");
    return 0;
}
