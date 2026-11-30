#include "explorer_tracker.hpp"
#include "log.hpp"

#include <exdisp.h>
#include <servprov.h>
#include <shlobj.h>

#include <algorithm>

namespace {

// Minimal owning COM pointer so early returns never leak references.
template <typename T>
class ComRef {
public:
    ComRef() = default;
    ComRef(const ComRef&) = delete;
    ComRef& operator=(const ComRef&) = delete;
    ~ComRef() { if (p_) p_->Release(); }

    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T** out() {
        if (p_) {
            p_->Release();
            p_ = nullptr;
        }
        return &p_;
    }
    void** outVoid() { return reinterpret_cast<void**>(out()); }

private:
    T* p_ = nullptr;
};

bool HasClass(HWND hwnd, const wchar_t* cls) {
    wchar_t buf[32] = {};
    return hwnd && GetClassNameW(hwnd, buf, static_cast<int>(std::size(buf))) > 0 && wcscmp(buf, cls) == 0;
}

// Win11 reports every tab as visible; Explorer keeps the active tab's ShellTabWindowClass on top of the Z-order.
HWND ActiveTabOf(HWND window) {
    return FindWindowExW(window, nullptr, L"ShellTabWindowClass", nullptr);
}

bool HasMultipleTabs(HWND window, HWND firstTab) {
    return firstTab && FindWindowExW(window, firstTab, L"ShellTabWindowClass", nullptr) != nullptr;
}

// A hung Explorer would block COM calls indefinitely; probe it with a bounded message first.
bool IsResponsive(HWND hwnd) {
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 300, &result) != 0;
}

bool IsUsableFolder(const std::wstring& path) {
    if (path.size() < 2) return false;
    // UNC shares: skip the attribute probe, it can stall for seconds on slow networks.
    if (path.rfind(L"\\\\", 0) == 0) return true;
    DWORD attrs = GetFileAttributesW(path.c_str());
    // Rejects .zip "folders", which a File Dialog cannot save into.
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// One Explorer tab: its IShellBrowser answers both "which tab window?" and "which folder?".
struct Tab {
    ComRef<IShellBrowser> browser;

    explicit Tab(IWebBrowser2* web) {
        ComRef<IServiceProvider> provider;
        if (SUCCEEDED(web->QueryInterface(IID_IServiceProvider, provider.outVoid()))) {
            provider->QueryService(SID_STopLevelBrowser, IID_IShellBrowser, browser.outVoid());
        }
    }

    HWND Window() const {
        HWND tab = nullptr;
        if (browser) browser->GetWindow(&tab);
        return tab;
    }

    // The folder is resolved as an IShellItem living in explorer.exe: ~0.25 ms per tab, and no shell
    // namespace extension (cloud drives, phones...) is ever loaded into QuickJump's process.
    std::wstring FolderPath() const {
        ComRef<IShellView> view;
        ComRef<IFolderView> folderView;
        ComRef<IShellItem> folder;
        if (!browser || FAILED(browser->QueryActiveShellView(view.out())) || !view) return {};
        if (FAILED(view->QueryInterface(IID_IFolderView, folderView.outVoid()))) return {};
        if (FAILED(folderView->GetFolder(IID_IShellItem, folder.outVoid())) || !folder) return {};

        PWSTR raw = nullptr; // Fails for virtual locations (Home, This PC, Libraries...)
        if (FAILED(folder->GetDisplayName(SIGDN_FILESYSPATH, &raw)) || !raw) return {};
        std::wstring path(raw);
        CoTaskMemFree(raw);
        return IsUsableFolder(path) ? path : std::wstring{};
    }
};

BOOL CALLBACK CollectExplorerWindowsProc(HWND h, LPARAM lp) {
    if (IsWindowVisible(h) && ExplorerTracker::IsExplorerWindow(h)) {
        reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
    }
    return TRUE;
}

} // namespace

bool ExplorerTracker::IsExplorerWindow(HWND hwnd) {
    return HasClass(hwnd, L"CabinetWClass") || HasClass(hwnd, L"ExploreWClass");
}

HWND ExplorerTracker::FindTopmostExplorerWindow() {
    std::vector<HWND> windows;
    EnumWindows(CollectExplorerWindowsProc, reinterpret_cast<LPARAM>(&windows));
    for (HWND h : windows) {
        if (!IsIconic(h)) return h;
    }
    // Include minimized Explorer windows only if no non-minimized window exists.
    return windows.empty() ? nullptr : windows.front();
}

bool ExplorerTracker::SamePath(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

void ExplorerTracker::Reset() {
    if (shellWindows_) {
        shellWindows_->Release();
        shellWindows_ = nullptr;
    }
}

// Calls fn(IWebBrowser2*, HWND topLevel) for each Explorer tab until fn returns false.
template <typename Fn>
void ExplorerTracker::ForEachBrowser(Fn&& fn) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!shellWindows_) {
            HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_IShellWindows,
                                          reinterpret_cast<void**>(&shellWindows_));
            if (FAILED(hr) || !shellWindows_) {
                shellWindows_ = nullptr;
                Log(L"ShellWindows unavailable (0x%08lX)", static_cast<unsigned long>(hr));
                return;
            }
        }

        long count = 0;
        if (FAILED(shellWindows_->get_Count(&count))) {
            // The cached proxy died with explorer.exe; reconnect once.
            Reset();
            continue;
        }

        for (long i = 0; i < count; ++i) {
            VARIANT index;
            VariantInit(&index);
            index.vt = VT_I4;
            index.lVal = i;

            ComRef<IDispatch> disp;
            if (FAILED(shellWindows_->Item(index, disp.out())) || !disp) continue;
            ComRef<IWebBrowser2> browser;
            if (FAILED(disp->QueryInterface(IID_IWebBrowser2, browser.outVoid()))) continue;
            SHANDLE_PTR top = 0;
            if (FAILED(browser->get_HWND(&top))) continue;
            if (!fn(browser.get(), reinterpret_cast<HWND>(top))) return;
        }
        return;
    }
}

std::wstring ExplorerTracker::ActiveFolderPath(HWND explorerHwnd) {
    HWND window = (IsExplorerWindow(explorerHwnd) && IsWindowVisible(explorerHwnd)) ? explorerHwnd : FindTopmostExplorerWindow();
    if (!window) return {};
    if (!IsResponsive(window)) {
        Log(L"Explorer window %p is not responding; skipped", window);
        return {};
    }

    HWND activeTab = ActiveTabOf(window);
    bool multiTab = HasMultipleTabs(window, activeTab);
    std::wstring path;
    ForEachBrowser([&](IWebBrowser2* web, HWND top) {
        if (top != window) return true;
        Tab tab(web);
        if (multiTab && tab.Window() != activeTab) return true;
        path = tab.FolderPath();
        return false;
    });
    return path;
}

std::vector<ExplorerFolder> ExplorerTracker::AllFolderPaths(HWND preferredWindow) {
    std::vector<HWND> order;
    EnumWindows(CollectExplorerWindowsProc, reinterpret_cast<LPARAM>(&order));
    for (HWND h : order) {
        if (!IsResponsive(h)) {
            Log(L"Explorer window %p is not responding; folder list skipped", h);
            return {};
        }
    }
    auto preferred = std::find(order.begin(), order.end(), preferredWindow);
    if (preferred != order.end()) std::rotate(order.begin(), preferred, preferred + 1);

    struct Entry {
        bool background;
        int rank;
        int index;
        ExplorerFolder folder;
    };
    std::vector<Entry> entries;
    int index = 0;
    ForEachBrowser([&](IWebBrowser2* web, HWND top) {
        auto it = std::find(order.begin(), order.end(), top);
        if (it == order.end()) return true; // Hidden or closing window
        Tab tab(web);
        HWND activeTab = ActiveTabOf(top);
        bool background = HasMultipleTabs(top, activeTab) && tab.Window() != activeTab;
        std::wstring path = tab.FolderPath();
        if (!path.empty()) {
            entries.push_back(Entry{background, static_cast<int>(it - order.begin()), index++, ExplorerFolder{top, std::move(path)}});
        }
        return true;
    });

    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.background != b.background) return !a.background;
        if (a.rank != b.rank) return a.rank < b.rank;
        return a.index < b.index;
    });

    std::vector<ExplorerFolder> result;
    for (Entry& e : entries) {
        bool duplicate = std::any_of(result.begin(), result.end(),
                                     [&](const ExplorerFolder& f) { return SamePath(f.path, e.folder.path); });
        if (!duplicate) result.push_back(std::move(e.folder));
    }
    return result;
}
