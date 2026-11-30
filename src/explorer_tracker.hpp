#pragma once

#include <windows.h>
#include <string>
#include <vector>

struct IShellWindows;

struct ExplorerFolder {
    HWND window = nullptr;
    std::wstring path;
};

class ExplorerTracker {
public:
    ExplorerTracker() = default;
    ExplorerTracker(const ExplorerTracker&) = delete;
    ExplorerTracker& operator=(const ExplorerTracker&) = delete;
    ~ExplorerTracker() { Reset(); }

    // Returns true if hwnd is a Windows File Explorer top-level window (CabinetWClass / ExploreWClass).
    static bool IsExplorerWindow(HWND hwnd);

    // Finds the topmost visible Explorer window in Z-order (non-minimized preferred), or nullptr if none.
    static HWND FindTopmostExplorerWindow();

    // Filesystem path of the active tab of explorerHwnd (topmost Explorer window when null/invalid).
    // Empty when that tab shows a virtual location (Home, This PC, Libraries...) or Explorer is not responding.
    std::wstring ActiveFolderPath(HWND explorerHwnd);

    // Every filesystem folder open in any Explorer window or tab, deduplicated and ordered:
    // active tabs first (preferredWindow, then by Z-order), followed by background tabs.
    std::vector<ExplorerFolder> AllFolderPaths(HWND preferredWindow);

    // Drops the cached ShellWindows connection; it is re-created on demand (e.g. after explorer.exe restarts).
    void Reset();

    // Case-insensitive path equality (NTFS semantics).
    static bool SamePath(const std::wstring& a, const std::wstring& b);

private:
    template <typename Fn>
    void ForEachBrowser(Fn&& fn);

    IShellWindows* shellWindows_ = nullptr;
};
