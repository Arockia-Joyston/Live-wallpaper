#include "tray_drop.h"

#include "ui.h"

#include <shellapi.h>

namespace {

constexpr wchar_t kTargetClass[] = L"Motile.TrayDrop";
struct TrayDrop {
    HINSTANCE instance;
    HWND controller, target, capture;
    UINT icon;
    HWINEVENTHOOK captureHook, dragHook, trayEvents;
    UINT_PTR settleTimer;
    UINT settleRemaining;
    UINT settleTicks;
    RECT lastRect;
    bool dragging;
};
TrayDrop tray{};

void StopSettleTimer() {
    if (tray.settleTimer) {
        KillTimer(nullptr, tray.settleTimer);
        tray.settleTimer = 0;
    }
    tray.settleRemaining = 0;
    tray.settleTicks = 0;
    tray.lastRect = {};
}

void HideTarget() {
    if (tray.target) ShowWindow(tray.target, SW_HIDE);
}

void CALLBACK SettleTimer(HWND, UINT, UINT_PTR, DWORD) {
    if (!tray.controller || (!tray.dragging && !tray.capture) || !tray.settleRemaining || tray.settleTicks >= 30) {
        StopSettleTimer();
        if (!tray.dragging && !tray.capture) RefreshTrayDrop();
        return;
    }
    --tray.settleRemaining;
    ++tray.settleTicks;
    RefreshTrayDrop();
    if (!tray.settleRemaining || tray.settleTicks >= 30) StopSettleTimer();
}

void StartSettleTimer() {
    tray.settleRemaining = 12;
    tray.settleTicks = 0;
    if (!tray.settleTimer) tray.settleTimer = SetTimer(nullptr, 0, 50, SettleTimer);
}

LRESULT CALLBACK TargetProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (!(wParam & (MK_LBUTTON | MK_RBUTTON))) {
            tray.capture = nullptr;
            tray.dragging = false;
            StopSettleTimer();
            HideTarget();
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        if (dc) FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        EndPaint(window, &paint);
        return 0;
    }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool ShellTrayWindow(HWND window) {
    wchar_t name[64];
    if (!GetClassNameW(window, name, ARRAYSIZE(name))) return false;
    if (lstrcmpW(name, L"Shell_TrayWnd") == 0 || lstrcmpW(name, L"Shell_SecondaryTrayWnd") == 0 ||
        lstrcmpW(name, L"NotifyIconOverflowWindow") == 0 || lstrcmpW(name, L"TopLevelWindowForOverflowXamlIsland") == 0) {
        DWORD shellProcess = 0, owner = 0;
        GetWindowThreadProcessId(GetShellWindow(), &shellProcess);
        GetWindowThreadProcessId(window, &owner);
        return owner && shellProcess == owner;
    }
    return false;
}

void CALLBACK ShellEvent(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD) {
    if (window && ShellTrayWindow(GetAncestor(window, GA_ROOT))) {
        if (tray.dragging || tray.capture) StartSettleTimer();
        RefreshTrayDrop();
    }
}

void CALLBACK DragEvent(HWINEVENTHOOK, DWORD event, HWND source, LONG, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_DRAGDROPSTART) tray.dragging = true;
    if (event == EVENT_SYSTEM_DRAGDROPEND) tray.dragging = false;
    if (event == EVENT_SYSTEM_CAPTUREEND && tray.capture == source) tray.capture = nullptr;
    if (event == EVENT_SYSTEM_CAPTURESTART && source && GetAsyncKeyState(VK_LBUTTON) < 0) {
        wchar_t name[48];
        if (GetClassNameW(source, name, ARRAYSIZE(name)) && lstrcmpW(name, L"CLIPBRDWNDCLASS") == 0) tray.capture = source;
    }
    RefreshTrayDrop();
}

} // namespace

void StartTrayDrop(HINSTANCE instance, HWND controller, UINT icon) {
    tray.instance = instance;
    tray.controller = controller;
    tray.icon = icon;
    WNDCLASSW window{};
    window.hInstance = instance;
    window.lpfnWndProc = TargetProc;
    window.lpszClassName = kTargetClass;
    if (!RegisterClassW(&window) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { tray = {}; return; }
    constexpr DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    tray.captureHook = SetWinEventHook(EVENT_SYSTEM_CAPTURESTART, EVENT_SYSTEM_CAPTUREEND, nullptr, DragEvent, 0, 0, flags);
    tray.dragHook = SetWinEventHook(EVENT_SYSTEM_DRAGDROPSTART, EVENT_SYSTEM_DRAGDROPEND, nullptr, DragEvent, 0, 0, flags);
}

void RefreshTrayDrop() {
    if (!tray.controller || (!tray.dragging && !tray.capture)) {
        StopSettleTimer();
        HideTarget();
        if (tray.trayEvents) UnhookWinEvent(tray.trayEvents);
        tray.trayEvents = nullptr;
        return;
    }
    if (!tray.trayEvents) {
        DWORD shell = 0;
        GetWindowThreadProcessId(GetShellWindow(), &shell);
        if (shell) tray.trayEvents = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                                     ShellEvent, shell, 0, WINEVENT_OUTOFCONTEXT);
    }
    const NOTIFYICONIDENTIFIER icon{sizeof(icon), tray.controller, tray.icon, {}};
    RECT rect{};
    if (Shell_NotifyIconGetRect(&icon, &rect) != S_OK || IsRectEmpty(&rect)) { HideTarget(); return; }
    if (tray.settleTimer && !EqualRect(&rect, &tray.lastRect)) {
        tray.lastRect = rect;
        if (tray.settleRemaining < 6) tray.settleRemaining = 6;
    }
    RECT previous{};
    if (tray.target && IsWindowVisible(tray.target) && GetWindowRect(tray.target, &previous) && EqualRect(&rect, &previous)) return;
    HideTarget();
    const POINT center{rect.left + (rect.right - rect.left) / 2, rect.top + (rect.bottom - rect.top) / 2};
    if (!MonitorFromPoint(center, MONITOR_DEFAULTTONULL) || !ShellTrayWindow(GetAncestor(WindowFromPoint(center), GA_ROOT))) return;
    if (!tray.target) {
        const HWND target = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TOPMOST,
            kTargetClass, L"Motile", WS_POPUP, 0, 0, 0, 0, tray.controller, nullptr, tray.instance, nullptr);
        if (!target) return;
        if (!SetLayeredWindowAttributes(target, 0, 1, LWA_ALPHA) || !AttachWallpaperDrop(target, tray.controller)) {
            DestroyWindow(target);
            return;
        }
        tray.target = target;
    }
    SetWindowPos(tray.target, HWND_TOPMOST, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void StopTrayDrop() {
    StopSettleTimer();
    if (tray.captureHook) UnhookWinEvent(tray.captureHook);
    if (tray.dragHook) UnhookWinEvent(tray.dragHook);
    if (tray.trayEvents) UnhookWinEvent(tray.trayEvents);
    if (tray.target) {
        DetachWallpaperDrop(tray.target);
        DestroyWindow(tray.target);
    }
    tray = {};
}
