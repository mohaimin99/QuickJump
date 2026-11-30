// Shows one dialog in its own process so tests exercise QuickJump cross-process, exactly like real apps.
// Prints "RESULT <path>" if the dialog was accepted or "CANCEL" otherwise.
// usage: dialog_host.exe save|open|picker|legacy|browse|msgbox [--owner]
//   --owner: first shows an app window and opens the dialog only once that window is in the foreground,
//            like a user choosing "Save As" in a real app (the process then holds foreground rights).
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstdio>
#include <cwchar>

namespace {

HWND g_owner = nullptr;

UINT_PTR CALLBACK LegacyHook(HWND, UINT, WPARAM, LPARAM) { return 0; }

HWND CreateOwnerAndWaitForForeground() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"QuickJumpTestOwner";
    RegisterClassW(&wc);
    HWND owner = CreateWindowExW(0, wc.lpszClassName, L"QuickJump test app", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                 120, 120, 360, 200, nullptr, nullptr, wc.hInstance, nullptr);
    for (int i = 0; i < 2000 && GetForegroundWindow() != owner; ++i) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(5);
    }
    return owner;
}

void PrintResult(bool accepted, const wchar_t* path) {
    if (accepted) {
        wprintf(L"RESULT %ls\n", path);
    } else {
        wprintf(L"CANCEL\n");
    }
    fflush(stdout);
}

int ShowModern(bool save, bool picker) {
    IFileDialog* fd = nullptr;
    HRESULT hr = CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  save ? IID_IFileSaveDialog : IID_IFileOpenDialog, reinterpret_cast<void**>(&fd));
    if (FAILED(hr)) return 2;
    if (picker) {
        DWORD opts = 0;
        fd->GetOptions(&opts);
        fd->SetOptions(opts | FOS_PICKFOLDERS);
    } else {
        COMDLG_FILTERSPEC spec[] = {{L"Text", L"*.txt"}, {L"All", L"*.*"}};
        fd->SetFileTypes(2, spec);
        fd->SetDefaultExtension(L"txt");
    }
    if (save) fd->SetFileName(L"original_name.txt");

    bool accepted = false;
    PWSTR path = nullptr;
    if (SUCCEEDED(fd->Show(g_owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(fd->GetResult(&item))) {
            accepted = SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path));
            item->Release();
        }
    }
    PrintResult(accepted, path ? path : L"");
    if (path) CoTaskMemFree(path);
    fd->Release();
    return 0;
}

int ShowLegacy() {
    wchar_t file[4096] = L"original_name.txt";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_owner;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 4096;
    ofn.lpstrFilter = L"Text\0*.txt\0All\0*.*\0";
    // A hook procedure forces the pre-Vista Explorer-style dialog.
    ofn.Flags = OFN_EXPLORER | OFN_ENABLEHOOK | OFN_ENABLESIZING;
    ofn.lpfnHook = LegacyHook;
    bool accepted = GetSaveFileNameW(&ofn) != FALSE;
    PrintResult(accepted, file);
    return 0;
}

int ShowBrowse() {
    BROWSEINFOW bi{};
    bi.hwndOwner = g_owner;
    bi.lpszTitle = L"QuickJump test";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    wchar_t path[MAX_PATH] = {};
    bool accepted = pidl && SHGetPathFromIDListW(pidl, path);
    if (pidl) CoTaskMemFree(pidl);
    PrintResult(accepted, path);
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const wchar_t* mode = argc > 1 ? argv[1] : L"save";
    if (argc > 2 && !wcscmp(argv[2], L"--owner")) g_owner = CreateOwnerAndWaitForForeground();
    int rc = 1;
    if (!wcscmp(mode, L"save")) rc = ShowModern(true, false);
    else if (!wcscmp(mode, L"open")) rc = ShowModern(false, false);
    else if (!wcscmp(mode, L"picker")) rc = ShowModern(false, true);
    else if (!wcscmp(mode, L"legacy")) rc = ShowLegacy();
    else if (!wcscmp(mode, L"browse")) rc = ShowBrowse();
    else if (!wcscmp(mode, L"msgbox")) {
        MessageBoxW(g_owner, L"Not a file dialog", L"QuickJump test", MB_OK);
        PrintResult(false, L"");
        rc = 0;
    }
    CoUninitialize();
    return rc;
}
