#pragma once

#include <dxgi1_2.h>

enum class Integration { Unknown, Discrete, Integrated };

bool AllowsIntegratedAdapter(const DXGI_ADAPTER_DESC1& description, Integration integration);
bool HasPotentialIntegratedDisplay();
bool MonitorLooksIntegrated(HMONITOR monitor);
bool GpuLibrariesResident();
bool SetPowerSavingGpuPreference(const wchar_t* executable);
bool RemoveGpuPreference(const wchar_t* executable);

class IntegratedAdapter {
public:
    IntegratedAdapter() = default;
    ~IntegratedAdapter();
    IntegratedAdapter(const IntegratedAdapter&) = delete;
    IntegratedAdapter& operator=(const IntegratedAdapter&) = delete;
    HRESULT Find();
    bool Drives(HMONITOR monitor) const;
    IDXGIAdapter1* Adapter() const { return adapter_; }
    IDXGIFactory2* Factory() const { return factory_; }
    const DXGI_ADAPTER_DESC1& Description() const { return description_; }
private:
    HMODULE dxgi_ = nullptr;
    IDXGIAdapter1* adapter_ = nullptr;
    IDXGIFactory2* factory_ = nullptr;
    DXGI_ADAPTER_DESC1 description_{};
};
