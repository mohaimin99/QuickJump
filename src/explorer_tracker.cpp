#include "explorer_tracker.hpp"

#include <exdisp.h>
#include <servprov.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <vector>

namespace {

std::wstring GetClass(HWND hwnd) {
    if (!hwnd) return {};
    wchar_t cls[128] = {};
    int len = GetClassNameW(hwnd, cls, 127);
    return len > 0 ? std::wstring(cls, len) : std::wstring{};
}

std::wstring GetTitle(HWND hwnd) {
    if (!hwnd) return {};
    wchar_t title[512] = {};
    int len = GetWindowTextW(hwnd, title, 511);
    return len > 0 ? std::wstring(title, len) : std::wstring{};
}

bool IsValidDirectoryPath(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    // Allow UNC root or slow network share prefixes if SHGetPathFromIDList succeeded.
    return path.rfind(L"\\\\", 0) == 0;
}

struct ShellTabSearchCtx {
    HWND firstVisible = nullptr;
    HWND firstAny = nullptr;
};

BOOL CALLBACK EnumShellTabChildProc(HWND child, LPARAM lp) {
    auto* c = reinterpret_cast<ShellTabSearchCtx*>(lp);
    wchar_t cls[64] = {};
    if (GetClassNameW(child, cls, 63) > 0 && wcscmp(cls, L"ShellTabWindowClass") == 0) {
        if (!c->firstAny) c->firstAny = child;
        if (IsWindowVisible(child) && !c->firstVisible) {
            c->firstVisible = child;
            return FALSE;
        }
    }
    return TRUE;
}

HWND FindActiveShellTabHwnd(HWND cabinetHwnd) {
    if (!cabinetHwnd || !IsWindow(cabinetHwnd)) return nullptr;

    ShellTabSearchCtx ctx;
    // EnumChildWindows visits children in Z-order. On Win11 22H2+, the active tab's
    // ShellTabWindowClass sits topmost / visible in Z-order among sibling tabs.
    EnumChildWindows(cabinetHwnd, EnumShellTabChildProc, reinterpret_cast<LPARAM>(&ctx));

    return ctx.firstVisible ? ctx.firstVisible : ctx.firstAny;
}

struct ShellTabCandidate {
    HWND tabHwnd = nullptr;
    std::wstring path;
    std::wstring locationName;
};

std::wstring ExtractPathFromBrowser(IWebBrowser2* pwb, HWND& outTabHwnd, std::wstring& outName) {
    outTabHwnd = nullptr;
    outName.clear();
    std::wstring result;

    BSTR bstrName = nullptr;
    if (SUCCEEDED(pwb->get_LocationName(&bstrName)) && bstrName) {
        outName.assign(bstrName, SysStringLen(bstrName));
        SysFreeString(bstrName);
    }

    IServiceProvider* psp = nullptr;
    if (SUCCEEDED(pwb->QueryInterface(IID_IServiceProvider, reinterpret_cast<void**>(&psp))) && psp) {
        IShellBrowser* psb = nullptr;
        if (SUCCEEDED(psp->QueryService(SID_STopLevelBrowser, IID_IShellBrowser, reinterpret_cast<void**>(&psb))) && psb) {
            psb->GetWindow(&outTabHwnd);

            IShellView* psv = nullptr;
            if (SUCCEEDED(psb->QueryActiveShellView(&psv)) && psv) {
                IFolderView* pfv = nullptr;
                if (SUCCEEDED(psv->QueryInterface(IID_IFolderView, reinterpret_cast<void**>(&pfv))) && pfv) {
                    IPersistFolder2* ppf = nullptr;
                    if (SUCCEEDED(pfv->GetFolder(IID_IPersistFolder2, reinterpret_cast<void**>(&ppf))) && ppf) {
                        PIDLIST_ABSOLUTE pidl = nullptr;
                        if (SUCCEEDED(ppf->GetCurFolder(&pidl)) && pidl) {
                            PWSTR fsPath = nullptr;
                            if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_FILESYSPATH, &fsPath)) && fsPath) {
                                result = fsPath;
                                CoTaskMemFree(fsPath);
                            } else {
                                wchar_t buf[MAX_PATH] = {};
                                if (SHGetPathFromIDListW(pidl, buf)) {
                                    result = buf;
                                }
                            }
                            CoTaskMemFree(pidl);
                        }
                        ppf->Release();
                    }
                    pfv->Release();
                }
                psv->Release();
            }
            psb->Release();
        }
        psp->Release();
    }

    if (result.empty()) {
        BSTR bstrUrl = nullptr;
        if (SUCCEEDED(pwb->get_LocationURL(&bstrUrl)) && bstrUrl) {
            std::wstring url(bstrUrl, SysStringLen(bstrUrl));
            SysFreeString(bstrUrl);
            if (url.rfind(L"file:///", 0) == 0 || url.rfind(L"file://", 0) == 0) {
                wchar_t converted[MAX_PATH * 2] = {};
                DWORD len = static_cast<DWORD>(std::size(converted));
                if (SUCCEEDED(PathCreateFromUrlW(url.c_str(), converted, &len, 0))) {
                    result = converted;
                }
            }
        }
    }

    return result;
}

bool TitleMatchesCandidate(const std::wstring& winTitle, const ShellTabCandidate& cand) {
    if (winTitle.empty() || cand.locationName.empty()) return false;
    // Win11 Explorer window title is "<FolderName> - File Explorer" (or localized suffix) or "<FolderName>".
    if (winTitle == cand.locationName) return true;
    return winTitle.rfind(cand.locationName + L" - ", 0) == 0;
}

} // namespace

bool ExplorerTracker::IsExplorerWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    std::wstring cls = GetClass(hwnd);
    return cls == L"CabinetWClass" || cls == L"ExploreWClass";
}

static BOOL CALLBACK EnumTopNonIconicExplorerProc(HWND h, LPARAM lp) {
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    if (ExplorerTracker::IsExplorerWindow(h)) {
        *reinterpret_cast<HWND*>(lp) = h;
        return FALSE;
    }
    return TRUE;
}

static BOOL CALLBACK EnumTopAnyExplorerProc(HWND h, LPARAM lp) {
    if (!IsWindowVisible(h)) return TRUE;
    if (ExplorerTracker::IsExplorerWindow(h)) {
        *reinterpret_cast<HWND*>(lp) = h;
        return FALSE;
    }
    return TRUE;
}

HWND ExplorerTracker::FindTopmostExplorerWindow() {
    HWND found = nullptr;
    EnumWindows(EnumTopNonIconicExplorerProc, reinterpret_cast<LPARAM>(&found));

    if (found) return found;

    // Include minimized Explorer windows only if no non-minimized window exists.
    EnumWindows(EnumTopAnyExplorerProc, reinterpret_cast<LPARAM>(&found));

    return found;
}

std::wstring ExplorerTracker::ResolveActiveFolderPath(HWND targetExplorerHwnd) {
    HWND explorerHwnd = (targetExplorerHwnd && IsExplorerWindow(targetExplorerHwnd))
                            ? targetExplorerHwnd
                            : FindTopmostExplorerWindow();
    if (!explorerHwnd) return {};

    HWND activeTabHwnd = FindActiveShellTabHwnd(explorerHwnd);

    IShellWindows* psw = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_IShellWindows, reinterpret_cast<void**>(&psw));
    if (FAILED(hr) || !psw) return {};

    long count = 0;
    psw->get_Count(&count);

    std::vector<ShellTabCandidate> candidates;
    std::wstring exactMatchPath;

    for (long i = 0; i < count; ++i) {
        VARIANT vt;
        VariantInit(&vt);
        vt.vt = VT_I4;
        vt.lVal = i;

        IDispatch* pdisp = nullptr;
        if (FAILED(psw->Item(vt, &pdisp)) || !pdisp) continue;

        IWebBrowser2* pwb = nullptr;
        if (SUCCEEDED(pdisp->QueryInterface(IID_IWebBrowser2, reinterpret_cast<void**>(&pwb))) && pwb) {
            SHANDLE_PTR hwndVal = 0;
            if (SUCCEEDED(pwb->get_HWND(&hwndVal)) && reinterpret_cast<HWND>(hwndVal) == explorerHwnd) {
                HWND tabHwnd = nullptr;
                std::wstring locName;
                std::wstring path = ExtractPathFromBrowser(pwb, tabHwnd, locName);

                if (activeTabHwnd && tabHwnd == activeTabHwnd) {
                    exactMatchPath = path;
                    pwb->Release();
                    pdisp->Release();
                    break;
                }

                candidates.push_back(ShellTabCandidate{tabHwnd, std::move(path), std::move(locName)});
            }
            pwb->Release();
        }
        pdisp->Release();
    }

    psw->Release();

    if (!exactMatchPath.empty()) {
        return IsValidDirectoryPath(exactMatchPath) ? exactMatchPath : std::wstring{};
    }

    // Fallback 1: If only one ShellWindows entry matched this CabinetWClass.
    if (candidates.size() == 1) {
        return IsValidDirectoryPath(candidates[0].path) ? candidates[0].path : std::wstring{};
    }

    // Fallback 2: Match Explorer window title against tab's LocationName.
    std::wstring winTitle = GetTitle(explorerHwnd);
    for (const auto& cand : candidates) {
        if (TitleMatchesCandidate(winTitle, cand) && IsValidDirectoryPath(cand.path)) {
            return cand.path;
        }
    }

    return {};
}
