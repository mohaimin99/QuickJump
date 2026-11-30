#pragma once

#include <windows.h>
#include <string>

enum class DialogKind {
    None,
    ModernFileDialog, // IFileDialog (Vista+): Open, Save As, folder picker
    LegacyFileDialog, // GetOpenFileName/GetSaveFileName with hooks or templates
    BrowseForFolder,  // SHBrowseForFolder tree dialog
};

struct DialogControls {
    DialogKind kind = DialogKind::None;
    HWND addressEdit = nullptr;  // Modern: address bar edit; accepts a path + Enter even while hidden
    HWND filenameEdit = nullptr; // "File name:" / "Folder:" box
};

enum class SwitchResult {
    Ok,
    NotFileDialog,
    AccessDenied, // Dialog belongs to an elevated process (UIPI blocks our messages)
    Failed,       // Dialog busy, hung, or closed mid-way
};

class DialogSwitcher {
public:
    static DialogControls InspectDialog(HWND hwnd);
    static bool IsFileDialog(HWND hwnd);
    static bool IsDialogWindow(HWND hwnd); // Class #32770 (file dialog or not)

    // Switches the given File Dialog to folderPath while preserving any typed filename.
    // Never presses Save/Open and never depends on mouse, keyboard state or focus.
    static SwitchResult SwitchFolder(HWND dlg, const std::wstring& folderPath, bool focusFilenameAfterJump);
};
