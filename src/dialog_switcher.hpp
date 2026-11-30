#pragma once

#include <windows.h>
#include <string>

enum class DialogKind {
    None,
    ModernFileDialog,
    LegacyFileDialog,
    BrowseForFolder,
};

struct DialogControls {
    DialogKind kind = DialogKind::None;
    HWND addrEdit = nullptr;
    HWND breadcrumbToolbar = nullptr;
    HWND filenameEdit = nullptr;
};

class DialogSwitcher {
public:
    static DialogControls InspectDialog(HWND hwnd);
    static bool IsFileDialog(HWND hwnd);

    // Switches the given File Dialog to folderPath while preserving any typed filename.
    static bool SwitchFolder(HWND dlg, const std::wstring& folderPath, bool focusFilenameAfterJump);
};
