#pragma once

#include "settings.h"
#include "desktop.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

template<class T> class MfPtr {
public:
    MfPtr() = default;
    ~MfPtr() { Reset(); }
    MfPtr(const MfPtr&) = delete;
    MfPtr& operator=(const MfPtr&) = delete;
    T* Get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    T** Put() { Reset(); return &ptr_; }
    void Reset() { if (ptr_) ptr_->Release(); ptr_ = nullptr; }
private:
    T* ptr_ = nullptr;
};

struct VideoFormat {
    UINT width = 0;
    UINT height = 0;
    RECT aperture{};
    UINT rateNumerator = 30;
    UINT rateDenominator = 1;
    UINT aspectNumerator = 1;
    UINT aspectDenominator = 1;
    LONG stride = 0;
    bool bt709 = true;
    bool fullRange = false;
};

bool IsLocalMp4Path(const wchar_t* path);
HBITMAP DecodeCpuThumbnail(const wchar_t* path, HANDLE cancelled);
void ComputeFitRects(const VideoFormat& format, FitMode fit, LONG width, LONG height, RECT& source, RECT& destination);

class CpuReader {
public:
    CpuReader() = default;
    ~CpuReader();
    CpuReader(const CpuReader&) = delete;
    CpuReader& operator=(const CpuReader&) = delete;
    HRESULT Open(const wchar_t* path);
    HRESULT Read(DWORD& flags, LONGLONG& time, MfPtr<IMFSample>& sample);
    HRESULT Rewind();
    HRESULT Seek(LONGLONG time);
    const VideoFormat& Format() const { return format_; }
private:
    HRESULT ReadFormat();
    HMODULE platform_ = nullptr;
    HMODULE readWrite_ = nullptr;
    decltype(&MFShutdown) shutdown_ = nullptr;
    MfPtr<IMFByteStream> stream_;
    MfPtr<IMFSourceReader> reader_;
    VideoFormat format_;
};

class CpuFrames {
public:
    CpuFrames() = default;
    ~CpuFrames();
    CpuFrames(const CpuFrames&) = delete;
    CpuFrames& operator=(const CpuFrames&) = delete;
    bool Render(IMFSample* sample, const VideoFormat& format, const Settings& settings,
                const DesktopTarget* layout = nullptr, UINT layoutCount = 0);
    void ApplyCoverage(const DesktopTarget* monitors, UINT count);
    bool Paint(HDC dc, const RECT& area, LONG width, LONG height) const;
    HBITMAP CapturePreview() const;
    void Clear();
private:
    friend HBITMAP DecodeCpuThumbnail(const wchar_t* path, HANDLE cancelled);
    struct Target;
    static BOOL CALLBACK AddMonitor(HMONITOR monitor, HDC, LPRECT bounds, LPARAM parameter);
    bool AddSize(LONG width, LONG height);
    Target* targets_ = nullptr;
    VideoFormat preparedFormat_;
};
