#include "dialog_switcher.hpp"

#include <shlobj.h>
#include <cwchar>
#include <iterator>

namespace {

constexpr int kAddressEditId = 0xA205;  // Address band ComboBoxEx32 / ComboBox / Edit
constexpr int kFilenameComboId = 0x47C; // cmb13: "File name:" (Open dialogs, legacy dialogs)
constexpr int kFolderEditId = 0x480;    // edt1: "Folder:" box of the modern folder picker
constexpr int kBrowseTreeId = 0x3741;   // Old-style SHBrowseForFolder tree

constexpr UINT kSendTimeoutMs = 1000;

bool HasClass(HWND hwnd, const wchar_t* cls) {
    wchar_t buf[64] = {};
    return hwnd && GetClassNameW(hwnd, buf, static_cast<int>(std::size(buf))) > 0 && wcscmp(buf, cls) == 0;
}

// Cross-process sends never block indefinitely: a busy or hung target must not freeze QuickJump.
struct Sender {
    bool denied = false;

    bool Send(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT timeoutMs = kSendTimeoutMs) {
        DWORD_PTR result = 0;
        SetLastError(ERROR_SUCCESS);
        if (SendMessageTimeoutW(hwnd, msg, wp, lp, SMTO_ABORTIFHUNG | SMTO_BLOCK, timeoutMs, &result)) return true;
        if (GetLastError() == ERROR_ACCESS_DENIED) denied = true;
        return false;
    }

    std::wstring GetText(HWND hwnd) {
        wchar_t buf[1024] = {};
        if (!Send(hwnd, WM_GETTEXT, std::size(buf), reinterpret_cast<LPARAM>(buf))) return {};
        return buf;
    }

    SwitchResult Fail() const { return denied ? SwitchResult::AccessDenied : SwitchResult::Failed; }
};

std::wstring NormalizeFolderPath(std::wstring path) {
    auto junk = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'"'; };
    while (!path.empty() && junk(path.back())) path.pop_back();
    size_t start = 0;
    while (start < path.size() && junk(path[start])) ++start;
    path.erase(0, start);

    if (path.size() == 2 && path[1] == L':') {
        path.push_back(L'\\');
    } else if (path.size() > 3 && path.back() == L'\\') {
        path.pop_back();
    }
    return path;
}

// Modern dialogs: the address bar edit navigates on Enter even while the breadcrumb is showing.
// Enter is *sent* straight to the edit; a posted Enter would go through IsDialogMessage,
// which can press the dialog's default (Save/Open) button instead.
SwitchResult NavigateViaAddressBar(HWND addressEdit, const std::wstring& path) {
    Sender s;
    if (!s.Send(addressEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(path.c_str()))) return s.Fail();
    if (!s.Send(addressEdit, WM_KEYDOWN, VK_RETURN, 0x001C0001, 3000)) return s.Fail();
    s.Send(addressEdit, WM_KEYUP, VK_RETURN, 0xC01C0001);
    return SwitchResult::Ok;
}

// Legacy dialogs: typing a folder path into the file name box and pressing OK navigates there.
// The dialog then restores the name it was *opened* with, so the user's typed name is put back afterwards.
SwitchResult NavigateViaFilenameBox(HWND dlg, HWND filenameEdit, const std::wstring& path) {
    if (!filenameEdit || !IsWindow(filenameEdit)) return SwitchResult::Failed;
    Sender s;
    std::wstring saved = s.GetText(filenameEdit);
    if (s.denied) return SwitchResult::AccessDenied;

    // Trailing backslash makes the dialog treat the text as a folder to open, never as a file to accept.
    std::wstring navPath = path;
    if (navPath.back() != L'\\') navPath.push_back(L'\\');
    if (!s.Send(filenameEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(navPath.c_str()))) return s.Fail();

    // Posted: if the app shows an unexpected prompt, its modal loop cannot block QuickJump.
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(dlg, IDOK)));

    std::wstring current = navPath;
    for (int waited = 0; waited < 500 && current == navPath && IsWindow(filenameEdit); waited += 10) {
        Sleep(10);
        current = s.GetText(filenameEdit);
    }
    if (IsWindow(filenameEdit) && current != saved) {
        s.Send(filenameEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(saved.c_str()));
    }
    return SwitchResult::Ok;
}

// BFFM_SETSELECTIONW takes a string pointer, so the path must live in the dialog's own address space.
SwitchResult SelectInBrowseDialog(HWND dlg, const std::wstring& path) {
    DWORD pid = 0;
    GetWindowThreadProcessId(dlg, &pid);
    HANDLE proc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_WRITE, FALSE, pid);
    if (!proc) return GetLastError() == ERROR_ACCESS_DENIED ? SwitchResult::AccessDenied : SwitchResult::Failed;

    size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    SwitchResult result = SwitchResult::Failed;
    if (remote && WriteProcessMemory(proc, remote, path.c_str(), bytes, nullptr)) {
        Sender s;
        if (s.Send(dlg, BFFM_SETSELECTIONW, TRUE, reinterpret_cast<LPARAM>(remote))) {
            result = SwitchResult::Ok;
        } else {
            result = s.Fail();
            remote = nullptr; // Dialog may still read it later; leaking one page beats crashing the app.
        }
    }
    if (remote) VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    return result;
}

struct DialogScanCtx {
    HWND dlg = nullptr;
    bool hasDuiView = false;
    bool hasShellDefView = false;
    bool hasBrowseTree = false;
    HWND addressEdit = nullptr;
    HWND filenameEdit = nullptr;
};

BOOL CALLBACK EnumDialogChildProc(HWND c, LPARAM lp) {
    auto* s = reinterpret_cast<DialogScanCtx*>(lp);
    wchar_t cls[64] = {};
    if (GetClassNameW(c, cls, static_cast<int>(std::size(cls))) <= 0) return TRUE;

    if (wcscmp(cls, L"DUIViewWndClassName") == 0) {
        s->hasDuiView = true;
    } else if (wcscmp(cls, L"SHELLDLL_DefView") == 0) {
        s->hasShellDefView = true;
    } else if (wcscmp(cls, L"SHBrowseForFolder ShellNameSpace Control") == 0) {
        s->hasBrowseTree = true;
    } else if (wcscmp(cls, L"SysTreeView32") == 0 && GetDlgCtrlID(c) == kBrowseTreeId && GetParent(c) == s->dlg) {
        s->hasBrowseTree = true;
    } else if (wcscmp(cls, L"Edit") == 0) {
        int id = GetDlgCtrlID(c);
        HWND parent = GetParent(c);
        if (id == kAddressEditId) {
            s->addressEdit = c;
        } else if (!s->filenameEdit) {
            if (parent == s->dlg && id == kFolderEditId) {
                s->filenameEdit = c; // Folder picker / old-style edt1
            } else if (HasClass(parent, L"ComboBox")) {
                HWND grand = GetParent(parent);
                if (HasClass(grand, L"FloatNotifySink") ||                                     // Modern Save
                    (HasClass(grand, L"ComboBoxEx32") && GetDlgCtrlID(grand) == kFilenameComboId) || // Open / legacy
                    (grand == s->dlg && GetDlgCtrlID(parent) == kFilenameComboId)) {
                    s->filenameEdit = c;
                }
            }
        }
    }
    return TRUE;
}

} // namespace

bool DialogSwitcher::IsDialogWindow(HWND hwnd) {
    return HasClass(hwnd, L"#32770");
}

DialogControls DialogSwitcher::InspectDialog(HWND hwnd) {
    DialogControls info;
    if (!IsDialogWindow(hwnd) || !IsWindowVisible(hwnd)) return info;

    // Class names, IDs and parents only: no messages are sent, so this never blocks on the dialog's app.
    DialogScanCtx ctx;
    ctx.dlg = hwnd;
    EnumChildWindows(hwnd, EnumDialogChildProc, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.hasBrowseTree) {
        info.kind = DialogKind::BrowseForFolder;
    } else if (ctx.hasDuiView && (ctx.addressEdit || ctx.hasShellDefView)) {
        info.kind = DialogKind::ModernFileDialog;
        info.addressEdit = ctx.addressEdit;
        info.filenameEdit = ctx.filenameEdit;
    } else if (!ctx.hasDuiView && ctx.hasShellDefView && ctx.filenameEdit) {
        info.kind = DialogKind::LegacyFileDialog;
        info.filenameEdit = ctx.filenameEdit;
    }
    return info;
}

bool DialogSwitcher::IsFileDialog(HWND hwnd) {
    return InspectDialog(hwnd).kind != DialogKind::None;
}

SwitchResult DialogSwitcher::SwitchFolder(HWND dlg, const std::wstring& folderPath, bool focusFilenameAfterJump) {
    std::wstring normalized = NormalizeFolderPath(folderPath);
    if (normalized.empty()) return SwitchResult::Failed;

    DialogControls ctrl = InspectDialog(dlg);
    SwitchResult result = SwitchResult::NotFileDialog;
    switch (ctrl.kind) {
    case DialogKind::BrowseForFolder:
        return SelectInBrowseDialog(dlg, normalized);
    case DialogKind::ModernFileDialog:
        result = ctrl.addressEdit ? NavigateViaAddressBar(ctrl.addressEdit, normalized)
                                  : NavigateViaFilenameBox(dlg, ctrl.filenameEdit, normalized);
        break;
    case DialogKind::LegacyFileDialog:
        result = NavigateViaFilenameBox(dlg, ctrl.filenameEdit, normalized);
        break;
    case DialogKind::None:
        return SwitchResult::NotFileDialog;
    }

    // Only when the dialog is active: otherwise its own activation logic restores the previous focus anyway.
    if (result == SwitchResult::Ok && focusFilenameAfterJump && ctrl.filenameEdit && GetForegroundWindow() == dlg) {
        PostMessageW(dlg, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(ctrl.filenameEdit), TRUE);
    }
    return result;
}
