#pragma once

#include "desktop.h"
#include "render_cpu.h"

enum class GpuNotice { None, NoAdapter, Decoder, Device, Cooldown };

class IntegratedPlayback {
public:
    IntegratedPlayback() = default;
    ~IntegratedPlayback();
    IntegratedPlayback(const IntegratedPlayback&) = delete;
    IntegratedPlayback& operator=(const IntegratedPlayback&) = delete;

    HRESULT Open(const Settings& settings, const VideoFormat& format, LONGLONG position);
    HRESULT Bind(const DesktopTarget* monitors, UINT count, const Settings& settings, const VideoFormat& format);
    HRESULT Frame(bool probeOnly = false);
    HRESULT Pause(bool paused);
    HRESULT Audio(bool muted, UINT volume);
    HRESULT VerifyDecode(bool& advanced);
    HRESULT Rebind(const DesktopTarget* monitors, UINT count);
    void ReleaseDecoder();
    HRESULT ResumeDecoder(const Settings& settings, const VideoFormat& format, LONGLONG position);
    bool HasTargets() const;
    bool TopologyReset() const;
    LONGLONG Position() const;
    const wchar_t* Name() const;
    GpuNotice Failure() const { return notice_; }
private:
    struct State;
    State* state_ = nullptr;
    GpuNotice notice_ = GpuNotice::Device;
};

bool LostIntegratedDevice(HRESULT error);
