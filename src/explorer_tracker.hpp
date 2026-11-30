#pragma once

#include <windows.h>
#include <string>

class ExplorerTracker {
public:
    // Returns true if hwnd is a Windows File Explorer top-level window (CabinetWClass / ExploreWClass).
    static bool IsExplorerWindow(HWND hwnd);

    // Finds the topmost visible Explorer window in Z-order, or nullptr if none.
    static HWND FindTopmostExplorerWindow();

    // Resolves the currently active tab's filesystem path for a specific Explorer window.
    // If targetExplorerHwnd is null or invalid, falls back to the topmost Explorer window.
    // Returns empty string if no valid filesystem folder is active (e.g., virtual folders like Home).
    std::wstring ResolveActiveFolderPath(HWND targetExplorerHwnd);
};
