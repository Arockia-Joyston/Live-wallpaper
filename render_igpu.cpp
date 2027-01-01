#include "render_igpu.h"

#include "gpu_select.h"

#include <d3d11_4.h>
#include <dcomp.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <mferror.h>
#include <mfmediaengine.h>
#include <new>
#include <wchar.h>

namespace {

constexpr DXGI_FORMAT kSurfaceFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr MFARGB kBorder{0, 0, 0, 255};
constexpr LONGLONG kSecond = 10000000;

template<typename T> T Export(HMODULE module, const char* name) {
    #pragma warning(suppress: 4191)
    return module ? reinterpret_cast<T>(GetProcAddress(module, name)) : nullptr;
}

struct Module {
    HMODULE handle = nullptr;
    ~Module() { if (handle) FreeLibrary(handle); }
    bool Load(const wchar_t* name) {
        handle = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return handle != nullptr;
    }
};

class Events final : public IMFMediaEngineNotify {
public:
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IMFMediaEngineNotify)) return E_NOINTERFACE;
        *out = static_cast<IMFMediaEngineNotify*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&references_)); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG count = InterlockedDecrement(&references_);
        if (!count) delete this;
        return static_cast<ULONG>(count);
    }
    STDMETHODIMP EventNotify(DWORD event, DWORD_PTR first, DWORD second) override {
        if (event == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE && first) SetEvent(reinterpret_cast<HANDLE>(first));
        if (event == MF_MEDIA_ENGINE_EVENT_ERROR || event == MF_MEDIA_ENGINE_EVENT_STREAMRENDERINGERROR) {
            const HRESULT result = static_cast<HRESULT>(second);
            InterlockedExchange(&error_, FAILED(result) ? result : MF_E_INVALIDMEDIATYPE);
        }
        if (event == MF_MEDIA_ENGINE_EVENT_RESOURCELOST) InterlockedExchange(&error_, DXGI_ERROR_DEVICE_REMOVED);
        return S_OK;
    }
    HRESULT Error() { return InterlockedCompareExchange(&error_, 0, 0); }
private:
    volatile LONG references_ = 1;
    volatile LONG error_ = S_OK;
};

class DecodeCounters {
public:
    ~DecodeCounters() { if (process_) CloseHandle(process_); }

    bool Open(const LUID& luid) {
        const HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
        const auto open = Export<PFND3DKMT_OPENADAPTERFROMLUID>(gdi, "D3DKMTOpenAdapterFromLuid");
        const auto close = Export<PFND3DKMT_CLOSEADAPTER>(gdi, "D3DKMTCloseAdapter");
        const auto query = Export<PFND3DKMT_QUERYADAPTERINFO>(gdi, "D3DKMTQueryAdapterInfo");
        statistics_ = Export<PFND3DKMT_QUERYSTATISTICS>(gdi, "D3DKMTQueryStatistics");
        if (!open || !close || !query || !statistics_) return false;
        luid_ = luid;
        D3DKMT_QUERYSTATISTICS stats{};
        stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        stats.AdapterLuid = luid_;
        if (statistics_(&stats) < 0 || stats.QueryResult.AdapterInformation.NodeCount > 256) return false;
        D3DKMT_OPENADAPTERFROMLUID adapter{luid_, 0};
        if (open(&adapter) < 0) return false;
        for (UINT node = 0; node < stats.QueryResult.AdapterInformation.NodeCount; ++node) {
            D3DKMT_NODEMETADATA metadata{};
            metadata.NodeOrdinalAndAdapterIndex = node;
            const D3DKMT_QUERYADAPTERINFO request{adapter.hAdapter, KMTQAITYPE_NODEMETADATA, &metadata, sizeof(metadata)};
            if (query(&request) >= 0 && metadata.NodeData.EngineType == DXGK_ENGINE_TYPE_VIDEO_DECODE &&
                count_ < ARRAYSIZE(nodes_)) nodes_[count_++] = node;
        }
        const D3DKMT_CLOSEADAPTER drop{adapter.hAdapter};
        if (close(&drop) < 0 || !count_) return false;
        process_ = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetCurrentProcessId());
        return process_ != nullptr;
    }

    bool Check(bool& advanced) {
        if (!Read(latest_)) return false;
        advanced = sampled_ && latest_ > previous_;
        if (!sampled_ || advanced) previous_ = latest_;
        sampled_ = true;
        return true;
    }

    void ResetBaseline() { sampled_ = false; }

private:
    bool Read(UINT64& total) const {
        total = 0;
        for (UINT i = 0; i < count_; ++i) {
            D3DKMT_QUERYSTATISTICS stats{};
            stats.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
            stats.AdapterLuid = luid_;
            stats.hProcess = process_;
            stats.QueryProcessNode.NodeId = nodes_[i];
            if (statistics_(&stats) < 0) return false;
            const LONGLONG time = stats.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
            if (time < 0) return false;
            total += static_cast<UINT64>(time);
        }
        return true;
    }
    PFND3DKMT_QUERYSTATISTICS statistics_ = nullptr;
    LUID luid_{};
    HANDLE process_ = nullptr;
    UINT nodes_[32]{};
    UINT count_ = 0;
    UINT64 previous_ = 0;
    UINT64 latest_ = 0;
    bool sampled_ = false;
};

struct Chain {
    Chain* next = nullptr;
    DesktopTarget desktop{};
    MfPtr<IDXGISwapChain1> swap;
    MfPtr<IDCompositionTarget> target;
    MfPtr<IDCompositionVisual> visual;
    MfPtr<IDCompositionScaleTransform> scale;
    RECT destination{};
    MFVideoNormalizedRect source{};
};

} // namespace

struct IntegratedPlayback::State {
    IntegratedAdapter adapter;
    Module d3d, composition, mf, automation;
    decltype(&MFShutdown) shutdown = nullptr;
    DecodeCounters counters;
    MfPtr<ID3D11Device> device;
    MfPtr<ID3D11Texture2D> probe;
    MfPtr<IDCompositionDevice> compositor;
    MfPtr<IMFDXGIDeviceManager> manager;
    MfPtr<IMFByteStream> stream;
    MfPtr<IMFMediaEngineEx> engine;
    Events* events = nullptr;
    Chain* chains = nullptr;
    double seek = 0;
    UINT volume = 0;
    bool muted = true;
    bool committed = false;
    bool topologyReset = false;

    void CloseDecoder() {
        if (engine.Get() && FAILED(engine->Shutdown())) OutputDebugStringW(L"Motile: Media Engine shutdown failed\n");
        engine.Reset();
        if (events) { events->Release(); events = nullptr; }
        stream.Reset();
        manager.Reset();
        probe.Reset();
        if (shutdown && FAILED(shutdown())) OutputDebugStringW(L"Motile: Media Foundation shutdown failed\n");
        shutdown = nullptr;
    }

    ~State() {
        CloseDecoder();
        while (chains) {
            Chain* next = chains->next;
            delete chains;
            chains = next;
        }
        if (compositor.Get() && FAILED(compositor->Commit())) OutputDebugStringW(L"Motile: composition cleanup failed\n");
        compositor.Reset();
        device.Reset();
    }
};

IntegratedPlayback::~IntegratedPlayback() { delete state_; }

HRESULT IntegratedPlayback::Open(const Settings& settings, const VideoFormat& format, LONGLONG position) {
    if (!IsLocalMp4Path(settings.videoPath)) return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    auto* state = new (std::nothrow) State{};
    if (!state) return E_OUTOFMEMORY;
    state_ = state;
    HRESULT hr = state->adapter.Find();
    if (FAILED(hr)) { notice_ = GpuNotice::NoAdapter; return hr; }
    if (!state->counters.Open(state->adapter.Description().AdapterLuid)) {
        notice_ = GpuNotice::Decoder;
        return MF_E_TOPO_CODEC_NOT_FOUND;
    }
    if (!SetPowerSavingGpuPreference(ExecutablePath())) return E_ACCESSDENIED;
    if (!state->d3d.Load(L"d3d11.dll") || !state->composition.Load(L"dcomp.dll") ||
        !state->mf.Load(L"mfplat.dll") || !state->automation.Load(L"oleaut32.dll")) return HRESULT_FROM_WIN32(GetLastError());
    const auto makeDevice = Export<decltype(&D3D11CreateDevice)>(state->d3d.handle, "D3D11CreateDevice");
    const auto makeComposition = Export<decltype(&DCompositionCreateDevice)>(state->composition.handle, "DCompositionCreateDevice");
    if (!makeDevice || !makeComposition) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    // This is the sole device creation site. The explicit adapter passed the descriptor and output gates.
    IDXGIAdapter1* const approved = state->adapter.Adapter();
    if (!approved) return DXGI_ERROR_NOT_FOUND;
    hr = makeDevice(approved, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                    D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                    nullptr, 0, D3D11_SDK_VERSION, state->device.Put(), nullptr, nullptr);
    if (FAILED(hr)) return hr;
    MfPtr<IDXGIDevice> dxgiDevice;
    MfPtr<IDXGIAdapter> actual;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(hr = state->device->QueryInterface(IID_PPV_ARGS(dxgiDevice.Put()))) ||
        FAILED(hr = dxgiDevice->GetAdapter(actual.Put())) || FAILED(hr = actual->GetDesc(&desc))) return hr;
    const LUID expected = state->adapter.Description().AdapterLuid;
    if (desc.AdapterLuid.LowPart != expected.LowPart || desc.AdapterLuid.HighPart != expected.HighPart) return E_ACCESSDENIED;
    MfPtr<ID3D11Multithread> guard;
    if (FAILED(hr = state->device->QueryInterface(IID_PPV_ARGS(guard.Put())))) return hr;
    guard->SetMultithreadProtected(TRUE);
    if (FAILED(hr = makeComposition(dxgiDevice.Get(), IID_PPV_ARGS(state->compositor.Put())))) return hr;
    return ResumeDecoder(settings, format, position);
}

void IntegratedPlayback::ReleaseDecoder() { state_->CloseDecoder(); }

HRESULT IntegratedPlayback::ResumeDecoder(const Settings& settings, const VideoFormat& format, LONGLONG position) {
    auto* state = state_;
    const auto startup = Export<decltype(&MFStartup)>(state->mf.handle, "MFStartup");
    const auto shutdown = Export<decltype(&MFShutdown)>(state->mf.handle, "MFShutdown");
    const auto makeManager = Export<decltype(&MFCreateDXGIDeviceManager)>(state->mf.handle, "MFCreateDXGIDeviceManager");
    const auto makeAttributes = Export<decltype(&MFCreateAttributes)>(state->mf.handle, "MFCreateAttributes");
    const auto makeFile = Export<decltype(&MFCreateFile)>(state->mf.handle, "MFCreateFile");
    const auto allocString = Export<decltype(&SysAllocString)>(state->automation.handle, "SysAllocString");
    const auto freeString = Export<decltype(&SysFreeString)>(state->automation.handle, "SysFreeString");
    if (!startup || !shutdown || !makeManager || !makeAttributes || !makeFile || !allocString || !freeString) {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }
    const HRESULT removed = state->device->GetDeviceRemovedReason();
    if (FAILED(removed)) return removed;
    state->counters.ResetBaseline();
    state->muted = true;
    state->volume = 0;

    UINT token = 0;
    HRESULT hr = startup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) return hr;
    state->shutdown = shutdown;
    if (FAILED(hr = makeManager(&token, state->manager.Put())) ||
        FAILED(hr = state->manager->ResetDevice(state->device.Get(), token))) return hr;

    notice_ = GpuNotice::Decoder;
    MfPtr<IMFMediaEngineClassFactory> factory;
    MfPtr<IMFAttributes> attributes, media;
    MfPtr<IMFMediaEngine> engine;
    state->events = new (std::nothrow) Events();
    if (!state->events) return E_OUTOFMEMORY;
    if (FAILED(hr = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(factory.Put()))) ||
        FAILED(hr = makeAttributes(attributes.Put(), 3)) ||
        FAILED(hr = attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, state->events)) ||
        FAILED(hr = attributes->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, state->manager.Get())) ||
        FAILED(hr = attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, kSurfaceFormat)) ||
        FAILED(hr = factory->CreateInstance(MF_MEDIA_ENGINE_DISABLE_LOCAL_PLUGINS, attributes.Get(), engine.Put())) ||
        FAILED(hr = engine->QueryInterface(IID_PPV_ARGS(state->engine.Put()))) ||
        FAILED(hr = state->engine->SetLoop(TRUE)) || FAILED(hr = state->engine->SetMuted(TRUE)) ||
        FAILED(hr = state->engine->SetVolume(0)) ||
        FAILED(hr = makeFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE,
                             settings.videoPath, state->stream.Put())) ||
        FAILED(hr = state->stream->QueryInterface(IID_PPV_ARGS(media.Put()))) ||
        FAILED(hr = media->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"video/mp4"))) {
        return hr;
    }
    const BSTR localHint = allocString(L"motile.mp4");
    if (!localHint) return E_OUTOFMEMORY;
    hr = state->engine->SetSourceFromByteStream(state->stream.Get(), localHint);
    freeString(localHint);
    if (FAILED(hr)) return hr;
    state->seek = static_cast<double>(position) / kSecond;

    D3D11_TEXTURE2D_DESC texture{};
    texture.Width = format.width < 128 ? format.width : 128;
    texture.Height = format.height < 128 ? format.height : 128;
    texture.MipLevels = 1;
    texture.ArraySize = 1;
    texture.Format = kSurfaceFormat;
    texture.SampleDesc.Count = 1;
    texture.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(hr = state->device->CreateTexture2D(&texture, nullptr, state->probe.Put()))) return hr;
    return state->engine->Play();
}

HRESULT IntegratedPlayback::Bind(const DesktopTarget* monitors, UINT count, const Settings& settings, const VideoFormat& format) {
    if (!state_ || !monitors || !count) return E_INVALIDARG;
    auto& state = *state_;
    notice_ = GpuNotice::Device;
    const UINT percent = static_cast<UINT>(EffectiveResolution(settings));
    for (UINT i = 0; i < count; ++i) {
        const DesktopTarget& monitor = monitors[i];
        if (!monitor.width || !monitor.height || !state.adapter.Drives(monitor.monitor) || !IsWindow(monitor.window)) {
            notice_ = GpuNotice::NoAdapter;
            return DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
        }
        auto* chain = new (std::nothrow) Chain{};
        if (!chain) return E_OUTOFMEMORY;
        chain->desktop = monitor;
        chain->next = state.chains;
        state.chains = chain;
        DXGI_SWAP_CHAIN_DESC1 output{};
        output.Width = (monitor.width * percent + 99) / 100;
        output.Height = (monitor.height * percent + 99) / 100;
        output.Format = kSurfaceFormat;
        output.SampleDesc.Count = 1;
        output.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        output.BufferCount = 2;
        output.Scaling = DXGI_SCALING_STRETCH;
        output.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        output.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        HRESULT hr;
        if (FAILED(hr = state.adapter.Factory()->CreateSwapChainForComposition(state.device.Get(), &output, nullptr, chain->swap.Put())) ||
            FAILED(hr = state.compositor->CreateTargetForHwnd(monitor.window, TRUE, chain->target.Put())) ||
            FAILED(hr = state.compositor->CreateVisual(chain->visual.Put())) ||
            FAILED(hr = chain->visual->SetContent(chain->swap.Get()))) return hr;
        if (output.Width != monitor.width || output.Height != monitor.height) {
            if (FAILED(hr = state.compositor->CreateScaleTransform(chain->scale.Put())) ||
                FAILED(hr = chain->scale->SetScaleX(static_cast<float>(monitor.width) / output.Width)) ||
                FAILED(hr = chain->scale->SetScaleY(static_cast<float>(monitor.height) / output.Height)) ||
                FAILED(hr = chain->visual->SetTransform(chain->scale.Get()))) return hr;
        }
        if (FAILED(hr = chain->target->SetRoot(chain->visual.Get()))) return hr;

        RECT source{}, dest{};
        const LONG width = static_cast<LONG>(monitor.width), height = static_cast<LONG>(monitor.height);
        ComputeFitRects(format, settings.fit, width, height, source, dest);
        const float sx = static_cast<float>(format.aperture.right - format.aperture.left);
        const float sy = static_cast<float>(format.aperture.bottom - format.aperture.top);
        chain->source = {static_cast<float>(source.left - format.aperture.left) / sx,
                         static_cast<float>(source.top - format.aperture.top) / sy,
                         static_cast<float>(source.right - format.aperture.left) / sx,
                         static_cast<float>(source.bottom - format.aperture.top) / sy};
        const LONG liteW = static_cast<LONG>(output.Width), liteH = static_cast<LONG>(output.Height);
        chain->destination = {dest.left * liteW / width, dest.top * liteH / height,
                              dest.right * liteW / width, dest.bottom * liteH / height};
        if (chain->destination.right <= chain->destination.left) ++chain->destination.right;
        if (chain->destination.bottom <= chain->destination.top) ++chain->destination.bottom;
    }
    return S_OK;
}

HRESULT IntegratedPlayback::Frame(bool probeOnly) {
    auto& state = *state_;
    const HRESULT error = state.events->Error();
    if (FAILED(error)) return error;
    const HRESULT removed = state.device->GetDeviceRemovedReason();
    if (FAILED(removed)) return removed;
    if (state.seek > 0 && state.engine->GetReadyState() >= MF_MEDIA_ENGINE_READY_HAVE_METADATA) {
        const double duration = state.engine->GetDuration();
        const double position = state.seek < duration ? state.seek : 0;
        state.seek = 0;
        const HRESULT seek = state.engine->SetCurrentTime(position);
        if (FAILED(seek)) return seek;
    }
    LONGLONG timestamp = 0;
    HRESULT hr = state.engine->OnVideoStreamTick(&timestamp);
    if (hr != S_OK) return hr;
    if (probeOnly || !state.chains) {
        D3D11_TEXTURE2D_DESC description{};
        state.probe->GetDesc(&description);
        const RECT area{0, 0, static_cast<LONG>(description.Width), static_cast<LONG>(description.Height)};
        return state.engine->TransferVideoFrame(state.probe.Get(), nullptr, &area, &kBorder);
    }
    if (!state.adapter.Factory()->IsCurrent()) { state.topologyReset = true; return DXGI_ERROR_DEVICE_RESET; }
    for (Chain* chain = state.chains; chain; chain = chain->next) {
        if (chain->desktop.covered) continue;
        if (MonitorFromWindow(chain->desktop.window, MONITOR_DEFAULTTONULL) != chain->desktop.monitor) {
            state.topologyReset = true;
            return DXGI_ERROR_DEVICE_RESET;
        }
        MfPtr<ID3D11Texture2D> output;
        if (FAILED(hr = chain->swap->GetBuffer(0, IID_PPV_ARGS(output.Put()))) ||
            FAILED(hr = state.engine->TransferVideoFrame(output.Get(), &chain->source, &chain->destination, &kBorder)) ||
            FAILED(hr = chain->swap->Present(0, DXGI_PRESENT_DO_NOT_WAIT))) {
            return hr == DXGI_ERROR_WAS_STILL_DRAWING ? S_FALSE : hr;
        }
    }
    if (!state.committed) {
        hr = state.compositor->Commit();
        if (FAILED(hr)) return hr;
        state.committed = true;
    }
    return S_OK;
}

bool IntegratedPlayback::HasTargets() const { return state_ && state_->chains; }
bool IntegratedPlayback::TopologyReset() const { return state_ && state_->topologyReset; }

HRESULT IntegratedPlayback::Rebind(const DesktopTarget* monitors, UINT count) {
    if (!count || !monitors) return E_INVALIDARG;
    auto& state = *state_;
    bool changed = false;
    UINT matched = 0;
    for (Chain* chain = state.chains; chain; chain = chain->next) {
        const DesktopTarget* next = nullptr;
        for (UINT i = 0; i < count; ++i) {
            if (monitors[i].monitor == chain->desktop.monitor) { next = &monitors[i]; break; }
        }
        if (!next || next->width != chain->desktop.width || next->height != chain->desktop.height) {
            state.topologyReset = true;
            return DXGI_ERROR_DEVICE_RESET;
        }
        if (next->window != chain->desktop.window) {
            if (!state.adapter.Drives(next->monitor) || !IsWindow(next->window)) {
                state.topologyReset = true;
                return DXGI_ERROR_DEVICE_RESET;
            }
            HRESULT hr = state.compositor->CreateTargetForHwnd(next->window, TRUE, chain->target.Put());
            if (FAILED(hr) || FAILED(hr = chain->target->SetRoot(chain->visual.Get()))) return hr;
            changed = true;
        }
        chain->desktop = *next;
        ++matched;
    }
    if (matched != count) { state.topologyReset = true; return DXGI_ERROR_DEVICE_RESET; }
    return changed ? state.compositor->Commit() : S_OK;
}

HRESULT IntegratedPlayback::Pause(bool paused) { return paused ? state_->engine->Pause() : state_->engine->Play(); }

HRESULT IntegratedPlayback::Audio(bool muted, UINT volume) {
    auto& state = *state_;
    HRESULT hr = S_OK;
    if (volume != state.volume) {
        hr = state.engine->SetVolume(static_cast<double>(volume) / 100.0);
        if (FAILED(hr)) return hr;
        state.volume = volume;
    }
    if (muted != state.muted) {
        hr = state.engine->SetMuted(muted ? TRUE : FALSE);
        if (SUCCEEDED(hr)) state.muted = muted;
    }
    return hr;
}

HRESULT IntegratedPlayback::VerifyDecode(bool& advanced) {
    if (state_->counters.Check(advanced)) return S_OK;
    notice_ = GpuNotice::Decoder;
    return MF_E_TOPO_CODEC_NOT_FOUND;
}

LONGLONG IntegratedPlayback::Position() const {
    if (!state_ || !state_->engine.Get()) return 0;
    const double time = state_->engine->GetCurrentTime();
    return time > 0.0 && time < 604800.0 ? static_cast<LONGLONG>(time * kSecond) : 0;
}

const wchar_t* IntegratedPlayback::Name() const { return state_->adapter.Description().Description; }

bool LostIntegratedDevice(HRESULT error) {
    return error == DXGI_ERROR_DEVICE_REMOVED || error == DXGI_ERROR_DEVICE_RESET || error == DXGI_ERROR_DEVICE_HUNG;
}
