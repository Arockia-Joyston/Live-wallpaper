#include "desktop.h"
#include "rules.h"

namespace {

constexpr wchar_t kSurfaceClass[] = L"Lumen.Wallpaper.Surface";
constexpr wchar_t kWorkerClass[] = L"WorkerW";
constexpr wchar_t kIconViewClass[] = L"SHELLDLL_DefView";
constexpr UINT kSpawnWorker = 0x052C;
constexpr UINT kShellTimeoutMs = 1000;
constexpr COLORREF kTestColor = RGB(38, 52, 92);

struct ShellLayers {
    HWND iconHost;
    HWND iconView;
    HWND raisedWorker;
    DWORD process;
};

struct MonitorPass {
    HINSTANCE instance;
    const ShellLayers& layers;
};

struct Surface {
    HWND window;
    Surface* next;
    DesktopTarget target;
};

Surface* surfaces;
ATOM surfaceClass;
DesktopPainter desktopPainter;
HWINEVENTHOOK desktopHook;
HWND desktopWatcher;
bool desktopOrderQueued;

bool ClassMatches(HWND window, const wchar_t* expected) {
    wchar_t name[32]{};
    return GetClassNameW(window, name, ARRAYSIZE(name)) > 0 && lstrcmpW(name, expected) == 0;
}

bool IsOurSurface(HWND window) {
    for (const Surface* surface = surfaces; surface; surface = surface->next) {
        if (surface->window == window) return true;
    }
    return false;
}

void CALLBACK DesktopShellEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG objectId, LONG, DWORD, DWORD) {
    if (!surfaces || !desktopWatcher || !window || desktopOrderQueued) return;
    if (objectId != OBJID_WINDOW && !(event == EVENT_OBJECT_REORDER && objectId == OBJID_CLIENT)) return;
    if (!ClassMatches(window, kWorkerClass) && !ClassMatches(window, L"Progman") &&
        !ClassMatches(window, kIconViewClass)) {
        return;
    }
    desktopOrderQueued = PostMessageW(desktopWatcher, kDesktopOrderMessage, 0, 0) != FALSE;
}

struct DisplayScan { DisplayOutput* outputs; UINT count; };

UINT64 DisplayIdentity(const wchar_t* name) {
    UINT64 hash = 14695981039346656037ull;
    for (wchar_t ch = *name; ch; ch = *++name) {
        if (ch >= L'a' && ch <= L'z') ch -= L'a' - L'A';
        hash = (hash ^ static_cast<UINT16>(ch)) * 1099511628211ull;
    }
    return hash;
}

BOOL CALLBACK ReadDisplay(HMONITOR monitor, HDC, LPRECT, LPARAM value) {
    auto& scan = *reinterpret_cast<DisplayScan*>(value);
    if (scan.count == kMaxDisplays) return TRUE;
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;
    auto& output = scan.outputs[scan.count++];
    output.monitor = monitor;
    output.bounds = info.rcMonitor;
    output.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    output.identity = DisplayIdentity(info.szDevice);
    lstrcpynW(output.name, info.szDevice, ARRAYSIZE(output.name));
    for (DWORD index = 0; ; ++index) {
        DISPLAY_DEVICEW device{sizeof(device)};
        if (!EnumDisplayDevicesW(info.szDevice, index, &device, EDD_GET_DEVICE_INTERFACE_NAME)) break;
        if (!(device.StateFlags & DISPLAY_DEVICE_ACTIVE) || !device.DeviceID[0]) continue;
        output.identity = DisplayIdentity(device.DeviceID);
        if (device.DeviceString[0]) lstrcpynW(output.name, device.DeviceString, ARRAYSIZE(output.name));
        break;
    }
    return TRUE;
}

using GetDpiContext = decltype(&GetWindowDpiAwarenessContext);
using SetDpiContext = decltype(&SetThreadDpiAwarenessContext);

class MatchParentDpi {
public:
    explicit MatchParentDpi(HWND parent) {
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (!user32) return;
        #pragma warning(suppress: 4191)
        const auto get = reinterpret_cast<GetDpiContext>(GetProcAddress(user32, "GetWindowDpiAwarenessContext"));
        if (!get) return;
        #pragma warning(suppress: 4191)
        set_ = reinterpret_cast<SetDpiContext>(GetProcAddress(user32, "SetThreadDpiAwarenessContext"));
        if (!set_) return;
        const DPI_AWARENESS_CONTEXT context = get(parent);
        if (context) previous_ = set_(context);
    }

    ~MatchParentDpi() {
        if (previous_) set_(previous_);
    }

    MatchParentDpi(const MatchParentDpi&) = delete;
    MatchParentDpi& operator=(const MatchParentDpi&) = delete;

    bool Ready() const { return !set_ || previous_; }

private:
    SetDpiContext set_ = nullptr;
    DPI_AWARENESS_CONTEXT previous_ = nullptr;
};

bool OwnedBy(HWND window, DWORD process) {
    DWORD owner = 0;
    return window && GetWindowThreadProcessId(window, &owner) != 0 && owner == process;
}

BOOL CALLBACK FindIconHost(HWND window, LPARAM parameter) {
    auto& layers = *reinterpret_cast<ShellLayers*>(parameter);
    if (!IsWindowVisible(window) || !OwnedBy(window, layers.process)) return TRUE;
    const HWND view = FindWindowExW(window, nullptr, kIconViewClass, nullptr);
    if (!OwnedBy(view, layers.process)) return TRUE;
    layers.iconHost = window;
    layers.iconView = view;
    return FALSE;
}

ShellLayers FindShellLayers(HWND progman, DWORD process) {
    ShellLayers layers{};
    layers.process = process;
    const HWND view = FindWindowExW(progman, nullptr, kIconViewClass, nullptr);
    if (OwnedBy(view, process)) {
        layers.iconHost = progman;
        layers.iconView = view;
        HWND child = view;
        while ((child = FindWindowExW(progman, child, kWorkerClass, nullptr)) != nullptr) {
            if (OwnedBy(child, process) && IsWindowVisible(child)) {
                layers.raisedWorker = child;
                break;
            }
        }
    } else {
        EnumWindows(FindIconHost, reinterpret_cast<LPARAM>(&layers));
    }
    return layers;
}

bool MonitorRectInParent(HWND parent, const RECT& monitor, RECT& placement) {
    RECT client{};
    if (!IsWindowVisible(parent) || !GetClientRect(parent, &client)) return false;

    POINT corners[] = {{monitor.left, monitor.top}, {monitor.right, monitor.bottom}};
    SetLastError(ERROR_SUCCESS);
    if (!MapWindowPoints(nullptr, parent, corners, ARRAYSIZE(corners)) && GetLastError() != ERROR_SUCCESS) {
        return false;
    }
    placement = {corners[0].x, corners[0].y, corners[1].x, corners[1].y};
    return placement.left >= client.left && placement.top >= client.top &&
           placement.right <= client.right && placement.bottom <= client.bottom &&
           placement.right > placement.left && placement.bottom > placement.top;
}

HWND FindMonitorParent(const ShellLayers& layers, const RECT& monitor, RECT& placement) {
    if (layers.raisedWorker) {
        RECT workerPlacement{};
        if (MonitorRectInParent(layers.raisedWorker, monitor, workerPlacement) &&
            MonitorRectInParent(layers.iconHost, monitor, placement)) {
            return layers.iconHost;
        }
        return nullptr;
    }

    // The classic wallpaper WorkerW is a separate top-level sibling behind the icon host.
    HWND worker = layers.iconHost;
    while ((worker = FindWindowExW(nullptr, worker, kWorkerClass, nullptr)) != nullptr) {
        if (OwnedBy(worker, layers.process) && !FindWindowExW(worker, nullptr, kIconViewClass, nullptr) &&
            MonitorRectInParent(worker, monitor, placement)) {
            return worker;
        }
    }
    return nullptr;
}

bool NeedsRaisedRestack(const ShellLayers& layers) {
    bool seenIconView = false;
    bool seenWorker = false;
    for (HWND child = GetWindow(layers.iconHost, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (child == layers.iconView) {
            seenIconView = true;
            continue;
        }
        if (IsOurSurface(child)) {
            if (!seenIconView || seenWorker) return true;
            continue;
        }
        if (seenIconView && OwnedBy(child, layers.process) && IsWindowVisible(child) &&
            ClassMatches(child, kWorkerClass)) {
            seenWorker = true;
        }
    }
    return false;
}

bool SurfaceMatchesLayout(const ShellLayers& layers, const Surface& surface) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!IsWindow(surface.window) || !GetMonitorInfoW(surface.target.monitor, &info)) return false;
    RECT actual{};
    if (!GetWindowRect(surface.window, &actual) || !EqualRect(&actual, &info.rcMonitor)) return false;
    RECT placement{};
    const HWND expectedParent = FindMonitorParent(layers, info.rcMonitor, placement);
    if (expectedParent) return GetAncestor(surface.window, GA_PARENT) == expectedParent;
    // During a raised-Progman slideshow transition, Explorer may briefly hide/swap WorkerW;
    // keep surfaces parented to Progman rather than tearing down while Progman still hosts them.
    return GetAncestor(surface.window, GA_PARENT) == layers.iconHost &&
           MonitorRectInParent(layers.iconHost, info.rcMonitor, placement);
}

void PaintSurface(HWND window, HDC dc, const RECT& bounds) {
    const auto* surface = reinterpret_cast<const Surface*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (surface && surface->target.covered) return;
    RECT client{};
    if (desktopPainter) {
        if (surface && GetClientRect(window, &client))
            desktopPainter(dc, bounds, client.right - client.left, client.bottom - client.top, surface->target.monitor);
        return;
    }
    SetDCBrushColor(dc, kTestColor);
    FillRect(dc, &bounds, reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

LRESULT CALLBACK SurfaceProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        if (dc) PaintSurface(window, dc, paint.rcPaint);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_PRINTCLIENT: {
        RECT client{};
        if (GetClientRect(window, &client)) PaintSurface(window, reinterpret_cast<HDC>(wParam), client);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateSurface(HINSTANCE instance, HWND parent, bool layered) {
    // Use Explorer's DPI context during cross-process reparenting to avoid a process DPI reset.
    MatchParentDpi dpi(parent);
    if (!dpi.Ready()) return nullptr;
    DWORD extended = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
    if (layered) extended |= WS_EX_LAYERED;
    const HWND window = CreateWindowExW(extended, kSurfaceClass, L"", WS_POPUP,
                                        0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!window) return nullptr;

    SetLastError(ERROR_SUCCESS);
    const LONG_PTR oldStyle = SetWindowLongPtrW(window, GWL_STYLE, WS_CHILD | WS_CLIPSIBLINGS);
    if (!oldStyle && GetLastError() != ERROR_SUCCESS) {
        DestroyWindow(window);
        return nullptr;
    }
    SetLastError(ERROR_SUCCESS);
    const HWND oldParent = SetParent(window, parent);
    if ((!oldParent && GetLastError() != ERROR_SUCCESS) || GetAncestor(window, GA_PARENT) != parent ||
        (layered && !SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA))) {
        DestroyWindow(window);
        return nullptr;
    }
    return window;
}

BOOL CALLBACK AttachMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM parameter) {
    const auto& pass = *reinterpret_cast<const MonitorPass*>(parameter);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;

    RECT placement{};
    const HWND parent = FindMonitorParent(pass.layers, info.rcMonitor, placement);
    if (!parent) return TRUE;
    auto* surface = static_cast<Surface*>(HeapAlloc(GetProcessHeap(), 0, sizeof(Surface)));
    if (!surface) return FALSE;
    const bool raised = pass.layers.raisedWorker != nullptr;
    surface->window = CreateSurface(pass.instance, parent, raised);
    if (!surface->window) { HeapFree(GetProcessHeap(), 0, surface); return TRUE; }

    const HWND insertAfter = raised ? pass.layers.iconView : HWND_BOTTOM;
    const UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED;
    RECT actual{};
    if (!SetWindowPos(surface->window, insertAfter, placement.left, placement.top,
                      placement.right - placement.left, placement.bottom - placement.top, flags) ||
        !GetWindowRect(surface->window, &actual) || !EqualRect(&actual, &info.rcMonitor)) {
        DestroyWindow(surface->window);
        HeapFree(GetProcessHeap(), 0, surface);
        return TRUE;
    }
    surface->target = {surface->window, monitor, static_cast<UINT>(actual.right - actual.left),
                       static_cast<UINT>(actual.bottom - actual.top), false};
    SetWindowLongPtrW(surface->window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(surface));
    surface->next = surfaces;
    surfaces = surface;
    return TRUE;
}

} // namespace

UINT ReadDisplays(DisplayOutput (&outputs)[kMaxDisplays]) {
    DisplayScan scan{outputs, 0};
    if (!EnumDisplayMonitors(nullptr, nullptr, ReadDisplay, reinterpret_cast<LPARAM>(&scan))) return 0;
    for (UINT i = 0; i < scan.count; ++i) {
        if (!outputs[i].primary) continue;
        if (i) { const DisplayOutput first = outputs[0]; outputs[0] = outputs[i]; outputs[i] = first; }
        break;
    }
    return scan.count;
}

bool AttachDesktop(HINSTANCE instance, DesktopPainter painter, bool show, HWND watcher) {
    if (surfaces) return true;
    desktopPainter = painter;
    DWORD process = 0;
    const HWND shell = GetShellWindow();
    const HWND progman = FindWindowW(L"Progman", nullptr);
    if (!shell || !GetWindowThreadProcessId(shell, &process) || !OwnedBy(progman, process)) return false;

    DWORD_PTR ignored = 0;
    if (!SendMessageTimeoutW(progman, kSpawnWorker, 0xD, 1, SMTO_ABORTIFHUNG | SMTO_BLOCK,
                            kShellTimeoutMs, &ignored)) {
        return false;
    }
    const ShellLayers layers = FindShellLayers(progman, process);
    if (!layers.iconHost || !layers.iconView) return false;

    if (!surfaceClass) {
        WNDCLASSW type{};
        type.lpfnWndProc = SurfaceProc;
        type.hInstance = instance;
        type.lpszClassName = kSurfaceClass;
        surfaceClass = RegisterClassW(&type);
        if (!surfaceClass) return false;
    }

    MonitorPass pass{instance, layers};
    if (!EnumDisplayMonitors(nullptr, nullptr, AttachMonitor, reinterpret_cast<LPARAM>(&pass)) || !surfaces) {
        DetachDesktop();
        return false;
    }
    if (watcher) {
        desktopWatcher = watcher;
        desktopOrderQueued = false;
        desktopHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_REORDER, nullptr, DesktopShellEvent,
                                      process, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    if (!show || RevealDesktop()) return true;
    DetachDesktop();
    return false;
}

bool RevealDesktop(DesktopReady ready) {
    if (!surfaces) return false;
    bool shown = false;
    for (const Surface* surface = surfaces; surface; surface = surface->next) {
        const bool wanted = !ready || ready(surface->target.monitor);
        if (wanted == (IsWindowVisible(surface->window) != FALSE)) continue;
        if (!wanted) { ShowWindow(surface->window, SW_HIDE); continue; }
        shown = true;
        if (!SetWindowPos(surface->window, nullptr, 0, 0, 0, 0,
                          SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) ||
            !IsWindowVisible(surface->window) ||
            !RedrawWindow(surface->window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW)) {
            return false;
        }
    }
    return !shown || RestackDesktop();
}

bool RestackDesktop() {
    desktopOrderQueued = false;
    if (!surfaces) return true;
    DWORD process = 0;
    const HWND shell = GetShellWindow();
    const HWND progman = FindWindowW(L"Progman", nullptr);
    if (!shell || !GetWindowThreadProcessId(shell, &process) || !OwnedBy(progman, process)) return false;
    const ShellLayers layers = FindShellLayers(progman, process);
    if (!layers.iconHost || !layers.iconView) return false;
    for (const Surface* surface = surfaces; surface; surface = surface->next) {
        if (!SurfaceMatchesLayout(layers, *surface)) return false;
    }
    if (GetAncestor(surfaces->window, GA_PARENT) != layers.iconHost || !NeedsRaisedRestack(layers)) return true;
    for (const Surface* surface = surfaces; surface; surface = surface->next) {
        if (!SetWindowPos(surface->window, layers.iconView, 0, 0, 0, 0,
                          SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER)) {
            return false;
        }
        if (IsWindowVisible(surface->window)) {
            RedrawWindow(surface->window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
    }
    return true;
}

DesktopTarget* CopyDesktopTargets(UINT& count) {
    count = 0;
    for (const Surface* surface = surfaces; surface; surface = surface->next) ++count;
    if (!count) return nullptr;
    auto* copy = static_cast<DesktopTarget*>(HeapAlloc(GetProcessHeap(), 0, count * sizeof(DesktopTarget)));
    if (!copy) { count = 0; return nullptr; }
    UINT i = 0;
    for (const Surface* surface = surfaces; surface; surface = surface->next) copy[i++] = surface->target;
    return copy;
}

void RepaintDesktop(DesktopReady ready) {
    for (const Surface* surface = surfaces; surface; surface = surface->next) {
        if (!surface->target.covered && IsWindowVisible(surface->window) && (!ready || ready(surface->target.monitor)))
            InvalidateRect(surface->window, nullptr, FALSE);
    }
}

bool SetDesktopCoverage(HRGN covered) {
    if (!surfaces) return false;
    const HRGN target = covered ? CreateRectRgn(0, 0, 0, 0) : nullptr;
    const HRGN remainder = target ? CreateRectRgn(0, 0, 0, 0) : nullptr;
    bool changed = false;
    for (Surface* surface = surfaces; surface; surface = surface->next) {
        MONITORINFO monitor{sizeof(monitor)};
        const bool paused = remainder && GetMonitorInfoW(surface->target.monitor, &monitor) &&
            RegionCoversRect(covered, target, remainder, monitor.rcMonitor);
        if (surface->target.covered == paused) continue;
        surface->target.covered = paused;
        changed = true;
        if (!paused) InvalidateRect(surface->window, nullptr, FALSE);
    }
    if (remainder) DeleteObject(remainder);
    if (target) DeleteObject(target);
    return changed;
}

void DetachDesktop() {
    if (desktopHook) {
        UnhookWinEvent(desktopHook);
        desktopHook = nullptr;
    }
    desktopWatcher = nullptr;
    desktopOrderQueued = false;
    while (surfaces) {
        Surface* surface = surfaces;
        surfaces = surface->next;
        if (surface->window && GetWindowThreadProcessId(surface->window, nullptr) == GetCurrentThreadId()) {
            DestroyWindow(surface->window);
        }
        HeapFree(GetProcessHeap(), 0, surface);
    }
    desktopPainter = nullptr;
}
