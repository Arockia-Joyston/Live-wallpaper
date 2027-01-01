#include "rules.h"

#include "render_cpu.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <wbemidl.h>
#include <wtsapi32.h>
#include <new>
#include <string.h>
#include <wchar.h>

namespace {

constexpr GUID kPowerSource{0x5d3e9a59, 0xe9d5, 0x4b00, {0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48}};
constexpr GUID kBatterySaver{0xe00958c0, 0xc213, 0x4ace, {0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5}};
// GUID_ENERGY_SAVER_STATUS and ENERGY_SAVER_STATUS for older SDK headers.
constexpr GUID kEnergySaver{0x550e8400, 0xe29b, 0x41d4, {0xa7, 0x16, 0x44, 0x66, 0x55, 0x44, 0x00, 0x00}};
enum class EnergySaverState : DWORD { Off, Standard, HighSavings, Unknown };
constexpr GUID kConsoleDisplay{0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};
constexpr GUID kSessionDisplay{0x2b84c20e, 0xad23, 0x4ddf, {0x93, 0xdb, 0x05, 0xff, 0xbd, 0x7e, 0xfc, 0xa5}};
constexpr GUID kLidSwitch{0xba3e0f4d, 0xb817, 0x4094, {0xa2, 0xd1, 0xd5, 0x63, 0x79, 0xe6, 0xa0, 0xf3}};
constexpr const GUID* kPowerNotifications[] = {
    &kPowerSource, &kBatterySaver, &kEnergySaver, &kConsoleDisplay, &kSessionDisplay, &kLidSwitch
};
using DwmAttribute = decltype(&DwmGetWindowAttribute);

struct Rules {
    HWND window = nullptr;
    PowerOptions options;
    HWINEVENTHOOK hooks[6]{};
    HPOWERNOTIFY notifications[ARRAYSIZE(kPowerNotifications)]{};
    HMODULE dwm = nullptr;
    DwmAttribute attribute = nullptr;
    HRGN coverage = nullptr;
    HRGN windowRegion = nullptr;
    HRGN monitorRegion = nullptr;
    HRGN uncovered = nullptr;
    HANDLE processStop = nullptr;
    HANDLE listedProcess = nullptr;
    HANDLE listedExit = nullptr;
    DWORD session = 0;
    bool sessionKnown = false;
    bool sessionNotifications = false;
    bool evaluationQueued = false;
    bool monitoring = false;
    bool locked = false;
    bool remote = false;
    bool battery = false;
    bool batterySaver = false;
    EnergySaverState energySaver = EnergySaverState::Unknown;
    bool consoleOff = false;
    bool sessionOff = false;
    bool lidClosed = false;
    bool suspended = false;
};

Rules rules;

bool Enabled(UINT option) { return (rules.options.rules & option) != 0; }

void RefreshPower() {
    SYSTEM_POWER_STATUS power{};
    if (!GetSystemPowerStatus(&power)) return;
    if (power.ACLineStatus != 255) rules.battery = power.ACLineStatus == 0;
    rules.batterySaver = power.SystemStatusFlag != 0;
}

bool IsRemoteSession() {
    if (GetSystemMetrics(SM_REMOTESESSION) || GetSystemMetrics(SM_REMOTECONTROL)) return true;
    LPWSTR buffer = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION,
                                     WTSClientProtocolType, &buffer, &bytes)) return false;
    const bool remote = bytes >= sizeof(USHORT) && *reinterpret_cast<const USHORT*>(buffer) != 0;
    WTSFreeMemory(buffer);
    return remote;
}

void RefreshSession() {
    rules.remote = IsRemoteSession();
    LPWSTR buffer = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &buffer, &bytes)) return;
    if (bytes >= sizeof(WTSINFOEXW)) {
        const auto* info = reinterpret_cast<const WTSINFOEXW*>(buffer);
        if (info->Level == 1) {
            const auto& session = info->Data.WTSInfoExLevel1;
            if (session.SessionFlags == WTS_SESSIONSTATE_LOCK) rules.locked = true;
            else if (session.SessionFlags == WTS_SESSIONSTATE_UNLOCK) rules.locked = false;
            rules.remote |= session.SessionState == WTSDisconnected;
        }
    }
    WTSFreeMemory(buffer);
}

bool ShellWindow(HWND window) {
    if (window == GetShellWindow() || window == GetDesktopWindow()) return true;
    wchar_t name[48];
    if (!GetClassNameW(window, name, ARRAYSIZE(name))) return false;
    return lstrcmpW(name, L"Progman") == 0 || lstrcmpW(name, L"WorkerW") == 0 ||
           lstrcmpW(name, L"Shell_TrayWnd") == 0 || lstrcmpW(name, L"Shell_SecondaryTrayWnd") == 0;
}

bool VisibleWindowRect(HWND window, RECT& rect) {
    if (!window || !IsWindowVisible(window) || IsIconic(window) ||
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) || ShellWindow(window)) return false;
    DWORD owner = 0;
    if (!GetWindowThreadProcessId(window, &owner) || owner == GetCurrentProcessId()) return false;
    if (rules.attribute) {
        DWORD cloaked = 0;
        if (SUCCEEDED(rules.attribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
        if (SUCCEEDED(rules.attribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect))) && !IsRectEmpty(&rect)) return true;
    }
    return GetWindowRect(window, &rect) && !IsRectEmpty(&rect);
}

BOOL CALLBACK AddWindowRegion(HWND window, LPARAM) {
    RECT rect{};
    if (!VisibleWindowRect(window, rect)) return TRUE;
    return SetRectRgn(rules.windowRegion, rect.left, rect.top, rect.right, rect.bottom) &&
        CombineRgn(rules.coverage, rules.coverage, rules.windowRegion, RGN_OR) != ERROR;
}

struct CoverageScan { bool any = false; bool all = true; };

BOOL CALLBACK IsCovered(HMONITOR, HDC, LPRECT bounds, LPARAM data) {
    auto& scan = *reinterpret_cast<CoverageScan*>(data);
    scan.any = true;
    scan.all &= RegionCoversRect(rules.coverage, rules.monitorRegion, rules.uncovered, *bounds);
    return TRUE;
}

bool ForegroundLooksFullscreen() {
    const HWND window = GetForegroundWindow();
    RECT actual{};
    if (!VisibleWindowRect(window, actual)) return false;
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    if ((style & WS_CAPTION) == WS_CAPTION) return false;
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
    MONITORINFO info{sizeof(info)};
    return monitor && GetMonitorInfoW(monitor, &info) && actual.left <= info.rcMonitor.left &&
           actual.top <= info.rcMonitor.top && actual.right >= info.rcMonitor.right && actual.bottom >= info.rcMonitor.bottom;
}

bool Gaming() {
    QUERY_USER_NOTIFICATION_STATE state{};
    if (SUCCEEDED(SHQueryUserNotificationState(&state)) &&
        (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE)) return true;
    return ForegroundLooksFullscreen();
}

bool Space(wchar_t ch) { return ch == L' ' || ch == L'\t' || ch == L'"'; }

bool Listed(const wchar_t* name, const wchar_t* list) {
    const int length = lstrlenW(name);
    while (*list) {
        const wchar_t* end = list;
        while (*end && *end != L',' && *end != L';') ++end;
        const wchar_t* first = list;
        const wchar_t* last = end;
        while (first < last && Space(*first)) ++first;
        while (last > first && Space(last[-1])) --last;
        if (last - first == length && CompareStringOrdinal(first, length, name, length, TRUE) == CSTR_EQUAL) return true;
        list = *end ? end + 1 : end;
    }
    return false;
}

void CALLBACK ProcessEnded(void* window, BOOLEAN) {
    PostMessageW(static_cast<HWND>(window), kProcessWatchMessage, 0, 0);
}

void ClearListedProcess() {
    if (rules.listedExit) UnregisterWaitEx(rules.listedExit, INVALID_HANDLE_VALUE);
    if (rules.listedProcess) CloseHandle(rules.listedProcess);
    rules.listedExit = nullptr;
    rules.listedProcess = nullptr;
}

bool ListedAppRunning() {
    if (!Enabled(PauseListed) || !rules.options.apps[0]) return false;
    if (rules.listedProcess && WaitForSingleObject(rules.listedProcess, 0) == WAIT_TIMEOUT) return true;
    ClearListedProcess();
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL next = Process32FirstW(snapshot, &entry); next; next = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == GetCurrentProcessId() || !Listed(entry.szExeFile, rules.options.apps)) continue;
        DWORD session = 0;
        if (rules.sessionKnown && ProcessIdToSessionId(entry.th32ProcessID, &session) && session != rules.session) continue;
        const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, entry.th32ProcessID);
        if (process && WaitForSingleObject(process, 0) != WAIT_TIMEOUT) { CloseHandle(process); continue; }
        found = true;
        if (process) {
            rules.listedProcess = process;
            if (!RegisterWaitForSingleObject(&rules.listedExit, process, ProcessEnded, rules.window, INFINITE, WT_EXECUTEONLYONCE)) {
                ClearListedProcess();
            }
        }
        break;
    }
    CloseHandle(snapshot);
    return found;
}

class ProcessEvents final : public IWbemObjectSink {
public:
    explicit ProcessEvents(HWND target) : target_(target) {}
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IWbemObjectSink)) return E_NOINTERFACE;
        *out = static_cast<IWbemObjectSink*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG count = InterlockedDecrement(&refs_);
        if (!count) delete this;
        return static_cast<ULONG>(count);
    }
    STDMETHODIMP Indicate(LONG count, IWbemClassObject**) override {
        // Treat incoming events only as wakeups. A local process snapshot makes the decision.
        if (count > 0) PostMessageW(target_, kProcessWatchMessage, 0, 0);
        return S_OK;
    }
    STDMETHODIMP SetStatus(LONG, HRESULT, BSTR, IWbemClassObject*) override { return S_OK; }
private:
    HWND target_;
    volatile LONG refs_ = 1;
};

struct ProcessWatch {
    HWND window;
    HANDLE stop;
};

HRESULT Subscribe(IWbemServices* service, IWbemObjectSink* sink, const wchar_t* statement) {
    const BSTR language = SysAllocString(L"WQL");
    const BSTR query = SysAllocString(statement);
    const HRESULT result = language && query ? service->ExecNotificationQueryAsync(language, query, 0, nullptr, sink) : E_OUTOFMEMORY;
    SysFreeString(query);
    SysFreeString(language);
    return result;
}

void WatchProcesses(const ProcessWatch& watch) {
    MfPtr<IWbemLocator> locator;
    MfPtr<IWbemServices> service;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(locator.Put())))) return;
    const BSTR local = SysAllocString(L"ROOT\\CIMV2");
    if (!local) return;
    const HRESULT connected = locator->ConnectServer(local, nullptr, nullptr, nullptr, WBEM_FLAG_CONNECT_USE_MAX_WAIT,
                                                      nullptr, nullptr, service.Put());
    SysFreeString(local);
    if (FAILED(connected) || FAILED(CoSetProxyBlanket(service.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                                                     RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                                                     nullptr, EOAC_NONE))) return;
    auto* sink = new (std::nothrow) ProcessEvents(watch.window);
    if (!sink) return;
    const HRESULT started = Subscribe(service.Get(), sink, L"SELECT * FROM Win32_ProcessStartTrace");
    const HRESULT stopped = Subscribe(service.Get(), sink, L"SELECT * FROM Win32_ProcessStopTrace");
    if (SUCCEEDED(started) || SUCCEEDED(stopped)) {
        PostMessageW(watch.window, kProcessWatchMessage, 0, 0);
        WaitForSingleObject(watch.stop, INFINITE);
        if (FAILED(service->CancelAsyncCall(sink))) OutputDebugStringW(L"Motile: WMI subscription cleanup failed\n");
    }
    sink->Release();
}

DWORD WINAPI ProcessThread(void* argument) {
    auto* start = static_cast<ProcessWatch*>(argument);
    const ProcessWatch watch = *start;
    delete start;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(com)) {
        WatchProcesses(watch);
        CoUninitialize();
    }
    CloseHandle(watch.stop);
    return 0;
}

void UpdateProcessWatch() {
    const bool wanted = rules.monitoring && Enabled(PauseListed) && rules.options.apps[0];
    if (!wanted && rules.processStop) {
        SetEvent(rules.processStop);
        CloseHandle(rules.processStop);
        rules.processStop = nullptr;
        return;
    }
    if (!wanted || rules.processStop) return;
    const HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop) return;
    HANDLE workerStop = nullptr;
    const HANDLE process = GetCurrentProcess();
    if (!DuplicateHandle(process, stop, process, &workerStop, SYNCHRONIZE, FALSE, 0)) { CloseHandle(stop); return; }
    auto* watch = new (std::nothrow) ProcessWatch{rules.window, workerStop};
    const HANDLE thread = watch ? CreateThread(nullptr, 0, ProcessThread, watch, 0, nullptr) : nullptr;
    if (thread) {
        rules.processStop = stop;
        CloseHandle(thread);
    } else {
        delete watch;
        CloseHandle(workerStop);
        CloseHandle(stop);
    }
}

void CALLBACK WindowEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_DESKTOPSWITCH) { QueueRules(); return; }
    if (!window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    if (event == EVENT_OBJECT_DESTROY || GetAncestor(window, GA_ROOT) == window) QueueRules();
}

} // namespace

void StartRules(HWND controller, const PowerOptions& options) {
    rules.window = controller;
    rules.options = options;
    rules.sessionKnown = ProcessIdToSessionId(GetCurrentProcessId(), &rules.session) != FALSE;
    rules.coverage = CreateRectRgn(0, 0, 0, 0);
    rules.windowRegion = CreateRectRgn(0, 0, 0, 0);
    rules.monitorRegion = CreateRectRgn(0, 0, 0, 0);
    rules.uncovered = CreateRectRgn(0, 0, 0, 0);
    rules.dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (rules.dwm) {
        #pragma warning(suppress: 4191)
        rules.attribute = reinterpret_cast<DwmAttribute>(GetProcAddress(rules.dwm, "DwmGetWindowAttribute"));
    }
    constexpr DWORD events[][2] = {{EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
        {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
        {EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE}, {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
        {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED}, {EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH}};
    for (UINT i = 0; i < ARRAYSIZE(events); ++i) {
        rules.hooks[i] = SetWinEventHook(events[i][0], events[i][1], nullptr, WindowEvent, 0, 0,
                                        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    for (UINT i = 0; i < ARRAYSIZE(kPowerNotifications); ++i) {
        rules.notifications[i] = RegisterPowerSettingNotification(controller, kPowerNotifications[i], DEVICE_NOTIFY_WINDOW_HANDLE);
    }
    rules.sessionNotifications = WTSRegisterSessionNotification(controller, NOTIFY_FOR_THIS_SESSION) != FALSE;
    RefreshPower();
    RefreshSession();
    UpdateProcessWatch();
}

void ChangeRules(const PowerOptions& options) {
    if (lstrcmpW(rules.options.apps, options.apps) != 0 || !(options.rules & PauseListed)) ClearListedProcess();
    rules.options = options;
    UpdateProcessWatch();
}

void QueueRules() {
    if (rules.window && rules.monitoring && !rules.evaluationQueued) {
        rules.evaluationQueued = PostMessageW(rules.window, kRulesMessage, 0, 0) != FALSE;
    }
}

void HandleRulePower(WPARAM event, LPARAM data) {
    if (event == PBT_POWERSETTINGCHANGE) {
        struct PowerMessage { GUID setting; DWORD length; DWORD value; } power{};
        static_assert(offsetof(POWERBROADCAST_SETTING, Data) == offsetof(PowerMessage, value));
        SIZE_T bytes = 0;
        if (!data || !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(data), &power, sizeof(power), &bytes) ||
            bytes != sizeof(power) || power.length != sizeof(DWORD)) return;
        if (power.setting == kPowerSource) rules.battery = power.value == 1;
        else if (power.setting == kBatterySaver) rules.batterySaver = power.value != 0;
        else if (power.setting == kEnergySaver) {
            if (power.value > static_cast<DWORD>(EnergySaverState::HighSavings)) return;
            rules.energySaver = static_cast<EnergySaverState>(power.value);
        }
        else if (power.setting == kConsoleDisplay) rules.consoleOff = power.value == 0;
        else if (power.setting == kSessionDisplay) rules.sessionOff = power.value == 0;
        else if (power.setting == kLidSwitch) rules.lidClosed = power.value == 0;
        else return;
    } else if (event == PBT_APMSUSPEND) {
        rules.suspended = true;
    } else if (event == PBT_APMRESUMEAUTOMATIC || event == PBT_APMRESUMESUSPEND) {
        rules.suspended = false;
        RefreshPower();
    } else if (event == PBT_APMPOWERSTATUSCHANGE) {
        RefreshPower();
    } else {
        return;
    }
    QueueRules();
}

void HandleRuleSession(WPARAM event) {
    switch (event) {
    case WTS_SESSION_LOCK: rules.locked = true; break;
    case WTS_SESSION_UNLOCK: rules.locked = false; break;
    case WTS_REMOTE_CONNECT:
    case WTS_REMOTE_DISCONNECT:
    case WTS_CONSOLE_DISCONNECT: rules.remote = true; break;
    case WTS_CONSOLE_CONNECT:
    case WTS_SESSION_REMOTE_CONTROL: rules.remote = IsRemoteSession(); break;
    default: return;
    }
    QueueRules();
}

RuleDecision EvaluateRules(bool playbackEnabled) {
    rules.evaluationQueued = false;
    if (rules.monitoring != playbackEnabled) {
        rules.monitoring = playbackEnabled;
        UpdateProcessWatch();
        if (!playbackEnabled) ClearListedProcess();
    }
    if (!playbackEnabled) return {};
    const auto battery = rules.battery ? rules.options.onBattery : BatteryAction::Nothing;
    // Windows 11 can report legacy Battery Saver as off while Energy Saver is active.
    const bool saving = rules.energySaver == EnergySaverState::Unknown
        ? rules.batterySaver : rules.energySaver != EnergySaverState::Off;
    const auto saver = saving ? rules.options.onSaver : BatteryAction::Nothing;
    RuleDecision result;
    result.limitFps = battery == BatteryAction::Limit || saver == BatteryAction::Limit;
    if (Enabled(PauseLocked) && rules.locked) result.reason = PauseReason::Locked;
    else if (Enabled(PauseDisplayOff) && (rules.consoleOff || rules.sessionOff || rules.lidClosed || rules.suspended)) result.reason = PauseReason::DisplayOff;
    else if (Enabled(PauseRemote) && rules.remote) result.reason = PauseReason::Remote;
    else if (saver == BatteryAction::Pause) result.reason = PauseReason::BatterySaver;
    else if (battery == BatteryAction::Pause) result.reason = PauseReason::Battery;
    else if (ListedAppRunning()) result.reason = PauseReason::ListedApp;
    else if (Enabled(PauseGaming) && Gaming()) result.reason = PauseReason::Gaming;
    if (result.reason != PauseReason::None || !Enabled(PauseCovered)) return result;

    if (rules.coverage && rules.windowRegion && rules.monitorRegion && rules.uncovered &&
        SetRectRgn(rules.coverage, 0, 0, 0, 0) && EnumWindows(AddWindowRegion, 0)) {
        CoverageScan scan;
        if (EnumDisplayMonitors(nullptr, nullptr, IsCovered, reinterpret_cast<LPARAM>(&scan)) && scan.any) {
            result.covered = rules.coverage;
            if (scan.all) result.reason = PauseReason::Covered;
        }
    }
    return result;
}

void StopRules() {
    ClearListedProcess();
    rules.options.rules = 0;
    UpdateProcessWatch();
    for (HWINEVENTHOOK hook : rules.hooks) if (hook) UnhookWinEvent(hook);
    for (HPOWERNOTIFY notification : rules.notifications) if (notification) UnregisterPowerSettingNotification(notification);
    if (rules.sessionNotifications) WTSUnRegisterSessionNotification(rules.window);
    if (rules.coverage) DeleteObject(rules.coverage);
    if (rules.windowRegion) DeleteObject(rules.windowRegion);
    if (rules.monitorRegion) DeleteObject(rules.monitorRegion);
    if (rules.uncovered) DeleteObject(rules.uncovered);
    if (rules.dwm) FreeLibrary(rules.dwm);
    rules = {};
}
