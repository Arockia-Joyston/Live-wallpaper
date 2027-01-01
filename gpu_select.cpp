#include <windows.h>
#include <dxcore.h>
#include <wchar.h>

#include "gpu_select.h"
#include "render_cpu.h"

namespace {

constexpr wchar_t kPreferences[] = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
constexpr wchar_t kPowerSaving[] = L"GpuPreference=1;";
constexpr UINT kIntel = 0x8086;
constexpr UINT kAmd = 0x1002;
constexpr SIZE_T kOneGiB = 1024ull * 1024 * 1024;

bool Contains(const wchar_t* text, const wchar_t* part) {
    const int size = static_cast<int>(wcslen(part));
    const size_t length = wcslen(text);
    for (size_t i = 0; i + size <= length; ++i) {
        if (CompareStringOrdinal(text + i, size, part, size, TRUE) == CSTR_EQUAL) return true;
    }
    return false;
}

Integration ReadIntegration(IDXCoreAdapterFactory* factory, const LUID& luid) {
    if (!factory) return Integration::Unknown;
    MfPtr<IDXCoreAdapter> adapter;
    if (FAILED(factory->GetAdapterByLuid(luid, IID_PPV_ARGS(adapter.Put())))) return Integration::Discrete;
    bool hardware = false;
    bool integrated = false;
    if (FAILED(adapter->GetProperty(DXCoreAdapterProperty::IsHardware, &hardware)) || !hardware) {
        return Integration::Discrete;
    }
    if (FAILED(adapter->GetProperty(DXCoreAdapterProperty::IsIntegrated, &integrated))) return Integration::Discrete;
    return integrated ? Integration::Integrated : Integration::Discrete;
}

struct OutputCheck {
    const IntegratedAdapter& adapter;
    bool driven = false;
};

BOOL CALLBACK IsIntegratedOutput(HMONITOR monitor, HDC, LPRECT, LPARAM parameter) {
    auto& check = *reinterpret_cast<OutputCheck*>(parameter);
    if (check.adapter.Drives(monitor)) check.driven = true;
    return TRUE;
}

} // namespace

bool AllowsIntegratedAdapter(const DXGI_ADAPTER_DESC1& description, Integration integration) {
    if (description.VendorId != kIntel && description.VendorId != kAmd) return false;
    if ((description.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)) ||
        description.DedicatedVideoMemory >= kOneGiB || integration == Integration::Discrete) return false;
    if (integration == Integration::Integrated) return true;
    const wchar_t* name = description.Description;
    if (description.VendorId == kIntel) {
        return !Contains(name, L"Arc") && !Contains(name, L"MAX") && !Contains(name, L"DG1") &&
               (Contains(name, L"UHD Graphics") || Contains(name, L"HD Graphics") ||
                Contains(name, L"Iris Graphics") || Contains(name, L"Iris Plus") ||
                Contains(name, L"Iris Pro") || Contains(name, L"Iris Xe Graphics"));
    }
    return Contains(name, L"Radeon 610M") || Contains(name, L"Radeon 660M") ||
           Contains(name, L"Radeon 680M") || Contains(name, L"Radeon 740M") ||
           Contains(name, L"Radeon 760M") || Contains(name, L"Radeon 780M");
}

bool HasPotentialIntegratedDisplay() {
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    bool enumerated = false;
    for (DWORD number = 0; EnumDisplayDevicesW(nullptr, number, &device, 0); ++number) {
        enumerated = true;
        if (Contains(device.DeviceID, L"VEN_8086") || Contains(device.DeviceID, L"VEN_1002")) return true;
    }
    // Display descriptions are a UI hint. Only DXGI and DXCore can authorize a device.
    return !enumerated;
}

bool MonitorLooksIntegrated(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
    for (DWORD number = 0;; ++number) {
        DISPLAY_DEVICEW device{sizeof(device)};
        if (!EnumDisplayDevicesW(nullptr, number, &device, 0)) break;
        if (CompareStringOrdinal(device.DeviceName, -1, info.szDevice, -1, TRUE) != CSTR_EQUAL) continue;
        if (Contains(device.DeviceID, L"VEN_8086")) {
            return !Contains(device.DeviceString, L"Arc") && !Contains(device.DeviceString, L"MAX") &&
                   !Contains(device.DeviceString, L"DG1");
        }
        return Contains(device.DeviceID, L"VEN_1002") != FALSE;
    }
    return false;
}

bool GpuLibrariesResident() {
    constexpr const wchar_t* libraries[] = {L"d3d11.dll", L"d3d12.dll", L"d3d9.dll", L"dxgi.dll", L"dxcore.dll"};
    for (const wchar_t* name : libraries) if (GetModuleHandleW(name)) return true;
    return false;
}

IntegratedAdapter::~IntegratedAdapter() {
    if (adapter_) adapter_->Release();
    if (factory_) factory_->Release();
    if (dxgi_) FreeLibrary(dxgi_);
}

bool IntegratedAdapter::Drives(HMONITOR monitor) const {
    if (!adapter_ || !monitor) return false;
    for (UINT index = 0;; ++index) {
        MfPtr<IDXGIOutput> output;
        if (FAILED(adapter_->EnumOutputs(index, output.Put()))) return false;
        DXGI_OUTPUT_DESC description{};
        if (SUCCEEDED(output->GetDesc(&description)) && description.AttachedToDesktop && description.Monitor == monitor) return true;
    }
}

HRESULT IntegratedAdapter::Find() {
    dxgi_ = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dxgi_) return HRESULT_FROM_WIN32(GetLastError());
    #pragma warning(suppress: 4191)
    const auto create = reinterpret_cast<decltype(&CreateDXGIFactory1)>(GetProcAddress(dxgi_, "CreateDXGIFactory1"));
    if (!create) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    const HRESULT made = create(IID_PPV_ARGS(&factory_));
    if (FAILED(made)) return made;

    HMODULE core = LoadLibraryExW(L"dxcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    MfPtr<IDXCoreAdapterFactory> coreFactory;
    HRESULT result = DXGI_ERROR_NOT_FOUND;
    if (core) {
        using CreateCore = HRESULT (WINAPI*)(REFIID, void**);
        #pragma warning(suppress: 4191)
        const auto createCore = reinterpret_cast<CreateCore>(GetProcAddress(core, "DXCoreCreateAdapterFactory"));
        if (!createCore || FAILED(createCore(IID_PPV_ARGS(coreFactory.Put())))) {
            FreeLibrary(core);
            return DXGI_ERROR_UNSUPPORTED;
        }
    }
    for (UINT index = 0;; ++index) {
        MfPtr<IDXGIAdapter1> adapter;
        const HRESULT next = factory_->EnumAdapters1(index, adapter.Put());
        if (next == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(next)) { result = next; break; }
        DXGI_ADAPTER_DESC1 description{};
        if (FAILED(adapter->GetDesc1(&description)) || !AllowsIntegratedAdapter(description, Integration::Integrated)) continue;
        if (!AllowsIntegratedAdapter(description, ReadIntegration(coreFactory.Get(), description.AdapterLuid))) continue;
        adapter_ = adapter.Get();
        adapter_->AddRef();
        OutputCheck outputs{*this};
        if (EnumDisplayMonitors(nullptr, nullptr, IsIntegratedOutput, reinterpret_cast<LPARAM>(&outputs)) && outputs.driven) {
            description_ = description;
            result = S_OK;
            break;
        }
        adapter_->Release();
        adapter_ = nullptr;
    }
    coreFactory.Reset();
    if (core) FreeLibrary(core);
    return result;
}

bool SetPowerSavingGpuPreference(const wchar_t* executable) {
    if (!executable || !*executable) return false;
    wchar_t current[ARRAYSIZE(kPowerSaving)];
    DWORD bytes = sizeof(current);
    if (RegGetValueW(HKEY_CURRENT_USER, kPreferences, executable, RRF_RT_REG_SZ,
                     nullptr, current, &bytes) == ERROR_SUCCESS && lstrcmpW(current, kPowerSaving) == 0) {
        return true;
    }
    return RegSetKeyValueW(HKEY_CURRENT_USER, kPreferences, executable, REG_SZ,
                           kPowerSaving, sizeof(kPowerSaving)) == ERROR_SUCCESS;
}

bool RemoveGpuPreference(const wchar_t* executable) {
    if (!executable || !*executable) return false;
    const LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, kPreferences, executable);
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND;
}
