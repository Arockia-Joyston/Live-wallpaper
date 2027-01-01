#include "render_cpu.h"

#include <mferror.h>
#include <codecapi.h>
#include <emmintrin.h>
#include <new>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

namespace {

constexpr UINT kMaxFrameSide = 16384;
constexpr DWORD kVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr DWORD kAllStreams = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);

template<typename T> T SystemExport(HMODULE module, const char* name) {
    #pragma warning(suppress: 4191)
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

bool IsLocalMp4(const wchar_t* path) {
    const wchar_t* drive = wcsncmp(path, L"\\\\?\\", 4) == 0 ? path + 4 : path;
    if (!((drive[0] >= L'A' && drive[0] <= L'Z') || (drive[0] >= L'a' && drive[0] <= L'z')) ||
        drive[1] != L':' || drive[2] != L'\\' || wcschr(drive + 2, L':')) return false;
    const wchar_t* extension = wcsrchr(drive, L'.');
    if (!extension || CompareStringOrdinal(extension, -1, L".mp4", -1, TRUE) != CSTR_EQUAL) return false;
    const wchar_t root[] = {drive[0], L':', L'\\', L'\0'};
    const UINT type = GetDriveTypeW(root);
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM || type == DRIVE_RAMDISK;
}

void ReadPair(IMFAttributes* type, REFGUID key, UINT& first, UINT& second) {
    UINT64 value = 0;
    if (SUCCEEDED(type->GetUINT64(key, &value))) {
        const UINT a = static_cast<UINT>(value >> 32);
        const UINT b = static_cast<UINT>(value);
        if (a != 0 && b != 0) { first = a; second = b; }
    }
}

struct Dib {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    DWORD* pixels = nullptr;
    ~Dib() { Clear(); }
    void Clear() {
        if (previous && previous != HGDI_ERROR) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        dc = nullptr;
        bitmap = nullptr;
        previous = nullptr;
        pixels = nullptr;
    }
    bool Create(LONG width, LONG height) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap || !bits) return false;
        pixels = static_cast<DWORD*>(bits);
        memset(pixels, 0, static_cast<SIZE_T>(width) * height * sizeof(*pixels));
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        previous = SelectObject(dc, bitmap);
        return previous && previous != HGDI_ERROR;
    }
};

class Nv12Lock {
public:
    ~Nv12Lock() {
        if (twoDimensional_) {
            const HRESULT unlocked = view_->Unlock2D();
            if (FAILED(unlocked)) OutputDebugStringW(L"Motile: NV12 2D unlock failed\n");
        } else if (locked_) {
            const HRESULT unlocked = buffer_->Unlock();
            if (FAILED(unlocked)) OutputDebugStringW(L"Motile: NV12 buffer unlock failed\n");
        }
    }
    bool Lock(IMFSample* sample, const VideoFormat& format) {
        DWORD count = 0;
        HRESULT hr = sample->GetBufferCount(&count);
        if (FAILED(hr) || !count) return false;
        hr = count == 1 ? sample->GetBufferByIndex(0, buffer_.Put()) : sample->ConvertToContiguousBuffer(buffer_.Put());
        if (FAILED(hr)) return false;
        BYTE* start = nullptr;
        DWORD length = 0;
        hr = buffer_->QueryInterface(IID_PPV_ARGS(view_.Put()));
        if (SUCCEEDED(hr)) {
            hr = view_->Lock2DSize(MF2DBuffer_LockFlags_Read, &data, &stride, &start, &length);
            twoDimensional_ = SUCCEEDED(hr);
        }
        if (!twoDimensional_) {
            hr = buffer_->Lock(&data, nullptr, &length);
            if (FAILED(hr)) return false;
            locked_ = true;
            start = data;
            stride = format.stride;
        }
        if (!data || !start || stride < static_cast<LONG>(format.width) || stride % 2) return false;
        const uintptr_t beginning = reinterpret_cast<uintptr_t>(start);
        const uintptr_t scanline = reinterpret_cast<uintptr_t>(data);
        if (scanline < beginning || scanline - beginning > length) return false;
        const UINT64 offset = static_cast<UINT64>(stride) * format.height;
        if (offset + offset / 2 > length - (scanline - beginning)) return false;
        chroma = data + static_cast<SIZE_T>(offset);
        return true;
    }

    BYTE* data = nullptr;
    BYTE* chroma = nullptr;
    LONG stride = 0;
private:
    MfPtr<IMFMediaBuffer> buffer_;
    MfPtr<IMF2DBuffer2> view_;
    bool twoDimensional_ = false;
    bool locked_ = false;
};

struct ColorTable {
    int y[256], red[256], blue[256], greenU[256], greenV[256];
    short yOffset, yc, rc, bc, guc, gvc;
    void Set(bool bt709, bool fullRange) {
        const int r = fullRange ? (bt709 ? 403 : 359) : (bt709 ? 459 : 409);
        const int b = fullRange ? (bt709 ? 475 : 454) : (bt709 ? 541 : 516);
        const int gu = fullRange ? (bt709 ? 48 : 88) : (bt709 ? 55 : 100);
        const int gv = fullRange ? (bt709 ? 120 : 183) : (bt709 ? 136 : 208);
        yOffset = fullRange ? 0 : 16;
        yc = fullRange ? 64 : 75;
        rc = static_cast<short>((r + 2) / 4);
        bc = static_cast<short>((b + 2) / 4);
        guc = static_cast<short>(-(gu + 2) / 4);
        gvc = static_cast<short>(-(gv + 2) / 4);
        for (int i = 0; i < 256; ++i) {
            const int c = i - 128;
            const int brightness = fullRange ? i : (i > 16 ? i - 16 : 0);
            y[i] = brightness * (fullRange ? 256 : 298) + 128;
            red[i] = r * c;
            blue[i] = b * c;
            greenU[i] = -gu * c;
            greenV[i] = -gv * c;
        }
    }
};

void ConvertEight(__m128i y, __m128i u, __m128i v, const ColorTable& color, DWORD* output) {
    y = _mm_max_epi16(_mm_sub_epi16(y, _mm_set1_epi16(color.yOffset)), _mm_setzero_si128());
    y = _mm_add_epi16(_mm_mullo_epi16(y, _mm_set1_epi16(color.yc)), _mm_set1_epi16(32));
    const __m128i r = _mm_srai_epi16(_mm_adds_epi16(y, _mm_mullo_epi16(v, _mm_set1_epi16(color.rc))), 6);
    const __m128i b = _mm_srai_epi16(_mm_adds_epi16(y, _mm_mullo_epi16(u, _mm_set1_epi16(color.bc))), 6);
    const __m128i green = _mm_add_epi16(_mm_mullo_epi16(u, _mm_set1_epi16(color.guc)),
                                        _mm_mullo_epi16(v, _mm_set1_epi16(color.gvc)));
    const __m128i g = _mm_srai_epi16(_mm_adds_epi16(y, green), 6);
    const __m128i bg = _mm_unpacklo_epi8(_mm_packus_epi16(b, b), _mm_packus_epi16(g, g));
    const __m128i ra = _mm_unpacklo_epi8(_mm_packus_epi16(r, r), _mm_setzero_si128());
    _mm_storeu_si128(reinterpret_cast<__m128i*>(output), _mm_unpacklo_epi16(bg, ra));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(output + 4), _mm_unpackhi_epi16(bg, ra));
}

void ConvertSixteen(const BYTE* luma, const BYTE* chroma, const ColorTable& color, DWORD* output) {
    const __m128i y = _mm_loadu_si128(reinterpret_cast<const __m128i*>(luma));
    const __m128i uv = _mm_loadu_si128(reinterpret_cast<const __m128i*>(chroma));
    const __m128i midpoint = _mm_set1_epi16(128);
    const __m128i u = _mm_sub_epi16(_mm_and_si128(uv, _mm_set1_epi16(255)), midpoint);
    const __m128i v = _mm_sub_epi16(_mm_srli_epi16(uv, 8), midpoint);
    ConvertEight(_mm_unpacklo_epi8(y, _mm_setzero_si128()), _mm_unpacklo_epi16(u, u), _mm_unpacklo_epi16(v, v), color, output);
    ConvertEight(_mm_unpackhi_epi8(y, _mm_setzero_si128()), _mm_unpackhi_epi16(u, u), _mm_unpackhi_epi16(v, v), color, output + 8);
}

void ConvertEightHalf(const BYTE* luma, const BYTE* chroma, const ColorTable& color, DWORD* output) {
    const __m128i y = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(luma)), _mm_set1_epi16(255));
    const __m128i uv = _mm_loadu_si128(reinterpret_cast<const __m128i*>(chroma));
    const __m128i midpoint = _mm_set1_epi16(128);
    const __m128i u = _mm_sub_epi16(_mm_and_si128(uv, _mm_set1_epi16(255)), midpoint);
    const __m128i v = _mm_sub_epi16(_mm_srli_epi16(uv, 8), midpoint);
    ConvertEight(y, u, v, color, output);
}

void ConvertEightScaled(const BYTE* luma, const BYTE* chroma, const UINT* xMap, const ColorTable& color, DWORD* output) {
    const __m128i y = _mm_set_epi16(
        luma[xMap[7]], luma[xMap[6]], luma[xMap[5]], luma[xMap[4]],
        luma[xMap[3]], luma[xMap[2]], luma[xMap[1]], luma[xMap[0]]);
    const __m128i uRaw = _mm_set_epi16(
        chroma[xMap[7] & ~1u], chroma[xMap[6] & ~1u], chroma[xMap[5] & ~1u], chroma[xMap[4] & ~1u],
        chroma[xMap[3] & ~1u], chroma[xMap[2] & ~1u], chroma[xMap[1] & ~1u], chroma[xMap[0] & ~1u]);
    const __m128i vRaw = _mm_set_epi16(
        chroma[xMap[7] | 1u], chroma[xMap[6] | 1u], chroma[xMap[5] | 1u], chroma[xMap[4] | 1u],
        chroma[xMap[3] | 1u], chroma[xMap[2] | 1u], chroma[xMap[1] | 1u], chroma[xMap[0] | 1u]);
    const __m128i midpoint = _mm_set1_epi16(128);
    ConvertEight(y, _mm_sub_epi16(uRaw, midpoint), _mm_sub_epi16(vRaw, midpoint), color, output);
}

void TuneDecoder(IMFSourceReader* reader) {
    MfPtr<IMFTransform> decoder;
    MfPtr<IMFAttributes> attributes;
    if (FAILED(reader->GetServiceForStream(kVideoStream, GUID{}, IID_PPV_ARGS(decoder.Put()))) ||
        FAILED(decoder->GetAttributes(attributes.Put()))) return;
    const HRESULT threads = attributes->SetUINT32(CODECAPI_AVDecNumWorkerThreads, 2);
    if (FAILED(threads)) OutputDebugStringW(L"Motile: decoder thread count override unavailable\n");
    const HRESULT samples = attributes->SetUINT32(MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT, 3);
    if (FAILED(samples)) OutputDebugStringW(L"Motile: decoder output pool override unavailable\n");
    const HRESULT priority = attributes->SetUINT32(CODECAPI_AVPriorityControl,
                                                    static_cast<UINT32>(THREAD_PRIORITY_BELOW_NORMAL));
    if (FAILED(priority)) OutputDebugStringW(L"Motile: decoder thread priority override unavailable\n");
}

DWORD ColorByte(int scaled) {
    const int value = scaled >> 8;
    return static_cast<DWORD>(value < 0 ? 0 : value > 255 ? 255 : value);
}

LONG Positive(LONG value) { return value > 0 ? value : 1; }

void FitRects(const VideoFormat& f, FitMode fit, LONG width, LONG height, RECT& src, RECT& dst) {
    src = f.aperture;
    dst = {0, 0, width, height};
    const LONG sourceWidth = src.right - src.left;
    const LONG sourceHeight = src.bottom - src.top;
    const LONGLONG aspectX = static_cast<LONGLONG>(sourceWidth) * f.aspectNumerator;
    const LONGLONG aspectY = static_cast<LONGLONG>(sourceHeight) * f.aspectDenominator;
    if (fit == FitMode::Center) {
        const LONG w = sourceWidth < width ? sourceWidth : width;
        const LONG h = sourceHeight < height ? sourceHeight : height;
        src.left += (sourceWidth - w) / 2;
        src.top += (sourceHeight - h) / 2;
        src.right = src.left + w;
        src.bottom = src.top + h;
        dst = {(width - w) / 2, (height - h) / 2, (width + w) / 2, (height + h) / 2};
    } else if (fit == FitMode::Fit) {
        if (aspectX * height > aspectY * width) {
            const LONG h = Positive(static_cast<LONG>(width * aspectY / aspectX));
            dst.top = (height - h) / 2;
            dst.bottom = dst.top + h;
        } else {
            const LONG w = Positive(static_cast<LONG>(height * aspectX / aspectY));
            dst.left = (width - w) / 2;
            dst.right = dst.left + w;
        }
    } else if (fit == FitMode::Fill) {
        if (aspectX * height > aspectY * width) {
            const LONG w = Positive(static_cast<LONG>(static_cast<LONGLONG>(width) * sourceHeight *
                f.aspectDenominator / (static_cast<LONGLONG>(height) * f.aspectNumerator)));
            src.left += (sourceWidth - w) / 2;
            src.right = src.left + w;
        } else {
            const LONG h = Positive(static_cast<LONG>(static_cast<LONGLONG>(height) * sourceWidth *
                f.aspectNumerator / (static_cast<LONGLONG>(width) * f.aspectDenominator)));
            src.top += (sourceHeight - h) / 2;
            src.bottom = src.top + h;
        }
    }
}

} // namespace

bool IsLocalMp4Path(const wchar_t* path) { return IsLocalMp4(path); }

void ComputeFitRects(const VideoFormat& format, FitMode fit, LONG width, LONG height, RECT& source, RECT& destination) {
    FitRects(format, fit, width, height, source, destination);
}

CpuReader::~CpuReader() {
    reader_.Reset();
    stream_.Reset();
    if (shutdown_ && FAILED(shutdown_())) OutputDebugStringW(L"Motile: Media Foundation shutdown failed\n");
    if (readWrite_) FreeLibrary(readWrite_);
    if (platform_) FreeLibrary(platform_);
}

HRESULT CpuReader::Open(const wchar_t* path) {
    if (!IsLocalMp4(path)) return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    platform_ = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!platform_) return HRESULT_FROM_WIN32(GetLastError());
    readWrite_ = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!readWrite_) return HRESULT_FROM_WIN32(GetLastError());

    const auto startup = SystemExport<decltype(&MFStartup)>(platform_, "MFStartup");
    const auto shutdown = SystemExport<decltype(&MFShutdown)>(platform_, "MFShutdown");
    const auto createAttributes = SystemExport<decltype(&MFCreateAttributes)>(platform_, "MFCreateAttributes");
    const auto createFile = SystemExport<decltype(&MFCreateFile)>(platform_, "MFCreateFile");
    const auto createType = SystemExport<decltype(&MFCreateMediaType)>(platform_, "MFCreateMediaType");
    const auto createReader = SystemExport<decltype(&MFCreateSourceReaderFromByteStream)>(
        readWrite_, "MFCreateSourceReaderFromByteStream");
    if (!startup || !shutdown || !createAttributes || !createFile || !createType || !createReader) {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }
    HRESULT hr = startup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) return hr;
    shutdown_ = shutdown;

    MfPtr<IMFAttributes> options;
    if (FAILED(hr = createAttributes(options.Put(), 5)) ||
        FAILED(hr = options->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE)) ||
        FAILED(hr = options->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE)) ||
        FAILED(hr = options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, FALSE)) ||
        FAILED(hr = options->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, FALSE)) ||
        FAILED(hr = options->SetUINT32(MF_LOW_LATENCY, TRUE)) ||
        FAILED(hr = createFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, path, stream_.Put()))) {
        return hr;
    }
    MfPtr<IMFAttributes> streamAttributes;
    if (FAILED(hr = stream_->QueryInterface(IID_PPV_ARGS(streamAttributes.Put()))) ||
        FAILED(hr = streamAttributes->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"video/mp4")) ||
        FAILED(hr = createReader(stream_.Get(), options.Get(), reader_.Put())) ||
        FAILED(hr = reader_->SetStreamSelection(kAllStreams, FALSE)) ||
        FAILED(hr = reader_->SetStreamSelection(kVideoStream, TRUE))) {
        return hr;
    }

    MfPtr<IMFMediaType> native;
    GUID codec{};
    if (FAILED(hr = reader_->GetNativeMediaType(kVideoStream, 0, native.Put())) ||
        FAILED(hr = native->GetGUID(MF_MT_SUBTYPE, &codec))) return hr;
    if (codec != MFVideoFormat_H264 && codec != MFVideoFormat_H264_ES) return MF_E_INVALIDMEDIATYPE;

    MfPtr<IMFMediaType> output;
    if (FAILED(hr = createType(output.Put())) || FAILED(hr = output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(hr = output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12)) ||
        FAILED(hr = reader_->SetCurrentMediaType(kVideoStream, nullptr, output.Get()))) return hr;
    TuneDecoder(reader_.Get());
    return ReadFormat();
}

HRESULT CpuReader::ReadFormat() {
    MfPtr<IMFMediaType> type;
    GUID subtype{};
    HRESULT hr = reader_->GetCurrentMediaType(kVideoStream, type.Put());
    if (FAILED(hr) || FAILED(hr = type->GetGUID(MF_MT_SUBTYPE, &subtype))) return hr;
    if (subtype != MFVideoFormat_NV12) return MF_E_INVALIDMEDIATYPE;
    VideoFormat f;
    ReadPair(type.Get(), MF_MT_FRAME_SIZE, f.width, f.height);
    if (f.width < 2 || f.height < 2 || f.width > kMaxFrameSide || f.height > kMaxFrameSide ||
        f.width % 2 || f.height % 2) return MF_E_INVALIDMEDIATYPE;
    ReadPair(type.Get(), MF_MT_FRAME_RATE, f.rateNumerator, f.rateDenominator);
    ReadPair(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, f.aspectNumerator, f.aspectDenominator);
    UINT32 data = f.width;
    if (FAILED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &data))) data = f.width;
    f.stride = static_cast<LONG>(data);
    f.aperture = {0, 0, static_cast<LONG>(f.width), static_cast<LONG>(f.height)};
    MFVideoArea area{};
    UINT32 length = 0;
    if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area), &length)) &&
        length == sizeof(area) && area.OffsetX.value >= 0 && area.OffsetY.value >= 0 &&
        area.Area.cx > 0 && area.Area.cy > 0 && area.Area.cx <= f.aperture.right - area.OffsetX.value &&
        area.Area.cy <= f.aperture.bottom - area.OffsetY.value) {
        f.aperture = {area.OffsetX.value, area.OffsetY.value,
                      area.OffsetX.value + area.Area.cx, area.OffsetY.value + area.Area.cy};
    }
    if (f.aspectNumerator > 65535 || f.aspectDenominator > 65535) f.aspectNumerator = f.aspectDenominator = 1;
    f.bt709 = SUCCEEDED(type->GetUINT32(MF_MT_YUV_MATRIX, &data)) ? data == MFVideoTransferMatrix_BT709 : f.height >= 720;
    f.fullRange = SUCCEEDED(type->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &data)) && data == MFNominalRange_0_255;
    format_ = f;
    return S_OK;
}

HRESULT CpuReader::Read(DWORD& flags, LONGLONG& time, MfPtr<IMFSample>& sample) {
    const HRESULT hr = reader_->ReadSample(kVideoStream, 0, nullptr, &flags, &time, sample.Put());
    if (FAILED(hr)) return hr;
    if (flags & MF_SOURCE_READERF_ERROR) return E_FAIL;
    return (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) ? ReadFormat() : S_OK;
}

HRESULT CpuReader::Rewind() {
    return Seek(0);
}

HRESULT CpuReader::Seek(LONGLONG time) {
    PROPVARIANT position{};
    position.vt = VT_I8;
    position.hVal.QuadPart = time;
    return reader_->SetCurrentPosition(GUID{}, position);
}

struct CpuFrames::Target {
    Target* next = nullptr;
    LONG width = 0, height = 0, liteWidth = 0, liteHeight = 0;
    Dib output;
    RECT source{}, dest{};
    UINT* xMap = nullptr;
    ColorTable color;
    bool covered = false;

    ~Target() {
        if (xMap) HeapFree(GetProcessHeap(), 0, xMap);
    }

    bool Prepare(const VideoFormat& video, FitMode fit, UINT percent) {
        liteWidth = Positive(width * static_cast<LONG>(percent) / 100);
        liteHeight = Positive(height * static_cast<LONG>(percent) / 100);
        RECT outputRect{};
        FitRects(video, fit, width, height, source, outputRect);
        dest = outputRect;
        dest.left = dest.left * liteWidth / width;
        dest.right = dest.right * liteWidth / width;
        dest.top = dest.top * liteHeight / height;
        dest.bottom = dest.bottom * liteHeight / height;
        if (dest.left >= liteWidth) dest.left = liteWidth - 1;
        if (dest.top >= liteHeight) dest.top = liteHeight - 1;
        if (dest.right <= dest.left) dest.right = dest.left + 1;
        if (dest.bottom <= dest.top) dest.bottom = dest.top + 1;
        if (dest.right > liteWidth) dest.right = liteWidth;
        if (dest.bottom > liteHeight) dest.bottom = liteHeight;
        const LONG drawWidth = dest.right - dest.left;
        xMap = static_cast<UINT*>(HeapAlloc(GetProcessHeap(), 0, static_cast<SIZE_T>(drawWidth) * sizeof(*xMap)));
        if (!xMap || !output.Create(liteWidth, liteHeight)) return false;
        for (LONG x = 0; x < drawWidth; ++x) {
            xMap[x] = static_cast<UINT>(source.left + x * (source.right - source.left) / drawWidth);
        }
        color.Set(video.bt709, video.fullRange);
        return true;
    }

    void ConvertRow(const Nv12Lock& input, LONG sy, DWORD* out) const {
        const LONG drawWidth = dest.right - dest.left;
        const LONG sourceWidth = source.right - source.left;
        const BYTE* luma = input.data + static_cast<SIZE_T>(sy) * input.stride;
        const BYTE* uv = input.chroma + static_cast<SIZE_T>(sy / 2) * input.stride;
        LONG x = 0;
        if (sourceWidth == drawWidth && (source.left & 1) == 0) {
            for (; x + 16 <= drawWidth; x += 16) {
                const LONG offset = source.left + x;
                ConvertSixteen(luma + offset, uv + offset, color, out + x);
            }
        } else if (sourceWidth == drawWidth * 2 && (source.left & 1) == 0) {
            for (; x + 8 <= drawWidth; x += 8) {
                const LONG offset = source.left + x * 2;
                ConvertEightHalf(luma + offset, uv + offset, color, out + x);
            }
        } else {
            for (; x + 8 <= drawWidth; x += 8) {
                ConvertEightScaled(luma, uv, xMap + x, color, out + x);
            }
        }
        for (; x < drawWidth; ++x) {
            const UINT sx = xMap[x];
            const BYTE u = uv[sx & ~1u];
            const BYTE v = uv[sx | 1u];
            const int value = color.y[luma[sx]];
            out[x] = ColorByte(value + color.blue[u]) | (ColorByte(value + color.greenU[u] + color.greenV[v]) << 8) |
                     (ColorByte(value + color.red[v]) << 16);
        }
    }

    void Render(const Nv12Lock& input) {
        const LONG drawHeight = dest.bottom - dest.top;
        for (LONG y = 0; y < drawHeight; ++y) {
            const LONG sy = source.top + y * (source.bottom - source.top) / drawHeight;
            ConvertRow(input, sy, output.pixels + static_cast<SIZE_T>(dest.top + y) * liteWidth + dest.left);
        }
    }
};

HBITMAP DecodeCpuThumbnail(const wchar_t* path, HANDLE cancelled) {
    CpuReader reader;
    if (FAILED(reader.Open(path))) return nullptr;
    MfPtr<IMFSample> sample;
    for (UINT read = 0; read < 16 && WaitForSingleObject(cancelled, 0) == WAIT_TIMEOUT; ++read) {
        DWORD flags = 0;
        LONGLONG time = 0;
        if (FAILED(reader.Read(flags, time, sample)) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) break;
        if (!sample.Get()) continue;
        CpuFrames::Target target{};
        target.width = 192;
        target.height = 108;
        Nv12Lock input;
        if (!input.Lock(sample.Get(), reader.Format()) || !target.Prepare(reader.Format(), FitMode::Fill, 100)) break;
        target.Render(input);
        if (SelectObject(target.output.dc, target.output.previous) == HGDI_ERROR) break;
        target.output.previous = nullptr;
        const HBITMAP result = target.output.bitmap;
        target.output.bitmap = nullptr;
        return result;
    }
    return nullptr;
}

CpuFrames::~CpuFrames() { Clear(); }

void CpuFrames::Clear() {
    while (targets_) {
        Target* target = targets_;
        targets_ = target->next;
        target->~Target();
        HeapFree(GetProcessHeap(), 0, target);
    }
}

BOOL CALLBACK CpuFrames::AddMonitor(HMONITOR, HDC, LPRECT bounds, LPARAM parameter) {
    auto& frames = *reinterpret_cast<CpuFrames*>(parameter);
    return frames.AddSize(bounds->right - bounds->left, bounds->bottom - bounds->top);
}

bool CpuFrames::AddSize(LONG width, LONG height) {
    if (width <= 0 || height <= 0 || width > static_cast<LONG>(kMaxFrameSide) || height > static_cast<LONG>(kMaxFrameSide)) return FALSE;
    for (const Target* target = targets_; target; target = target->next) {
        if (target->width == width && target->height == height) return TRUE;
    }
    void* memory = HeapAlloc(GetProcessHeap(), 0, sizeof(Target));
    if (!memory) return FALSE;
    auto* target = new (memory) Target{};
    target->width = width;
    target->height = height;
    target->next = targets_;
    targets_ = target;
    return TRUE;
}

bool CpuFrames::Render(IMFSample* sample, const VideoFormat& video, const Settings& settings,
                       const DesktopTarget* layout, UINT layoutCount) {
    if (targets_ && (video.width != preparedFormat_.width || video.height != preparedFormat_.height ||
        !EqualRect(&video.aperture, &preparedFormat_.aperture) || video.aspectNumerator != preparedFormat_.aspectNumerator ||
        video.aspectDenominator != preparedFormat_.aspectDenominator || video.bt709 != preparedFormat_.bt709 ||
        video.fullRange != preparedFormat_.fullRange)) {
        Clear();
    }
    if (!targets_) {
        if (layoutCount) {
            for (UINT i = 0; i < layoutCount; ++i) {
                if (!AddSize(static_cast<LONG>(layout[i].width), static_cast<LONG>(layout[i].height))) return false;
            }
        } else if (!EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(this)) || !targets_) return false;
        for (Target* target = targets_; target; target = target->next) {
            if (!target->Prepare(video, settings.fit, static_cast<UINT>(EffectiveResolution(settings)))) return false;
        }
        preparedFormat_ = video;
    }
    Nv12Lock input;
    if (!input.Lock(sample, video)) return false;
    for (Target* target = targets_; target; target = target->next) {
        if (!target->covered) target->Render(input);
    }
    return true;
}

void CpuFrames::ApplyCoverage(const DesktopTarget* monitors, UINT count) {
    for (Target* frame = targets_; frame; frame = frame->next) {
        bool matched = false;
        bool covered = true;
        for (UINT i = 0; i < count; ++i) {
            if (monitors[i].width == static_cast<UINT>(frame->width) && monitors[i].height == static_cast<UINT>(frame->height)) {
                matched = true;
                covered &= monitors[i].covered;
            }
        }
        frame->covered = matched && covered;
    }
}

bool CpuFrames::Paint(HDC dc, const RECT& area, LONG width, LONG height) const {
    for (const Target* target = targets_; target; target = target->next) {
        if (target->width != width || target->height != height) continue;
        if (target->liteWidth == width && target->liteHeight == height) {
            return BitBlt(dc, area.left, area.top, area.right - area.left, area.bottom - area.top,
                          target->output.dc, area.left, area.top, SRCCOPY) && GdiFlush();
        }
        const int saved = SaveDC(dc);
        if (!saved) return false;
        IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);
        SetStretchBltMode(dc, COLORONCOLOR);
        const bool ok = StretchBlt(dc, 0, 0, width, height, target->output.dc, 0, 0,
                                   target->liteWidth, target->liteHeight, SRCCOPY) != FALSE;
        RestoreDC(dc, saved);
        return ok && GdiFlush();
    }
    return false;
}

HBITMAP CpuFrames::CapturePreview() const {
    if (!targets_ || !targets_->output.dc) return nullptr;
    constexpr LONG width = 192, height = 108;
    const auto& frame = *targets_;
    Dib preview;
    if (!preview.Create(width, height)) return nullptr;
    const LONG fitWidth = MulDiv(frame.liteHeight, width, height);
    const LONG fitHeight = MulDiv(frame.liteWidth, height, width);
    const LONG sourceWidth = fitWidth < frame.liteWidth ? fitWidth : frame.liteWidth;
    const LONG sourceHeight = fitHeight < frame.liteHeight ? fitHeight : frame.liteHeight;
    SetStretchBltMode(preview.dc, COLORONCOLOR);
    if (!StretchBlt(preview.dc, 0, 0, width, height, frame.output.dc, (frame.liteWidth - sourceWidth) / 2,
                    (frame.liteHeight - sourceHeight) / 2, sourceWidth, sourceHeight, SRCCOPY) || !GdiFlush()) return nullptr;
    const HGDIOBJ selected = SelectObject(preview.dc, preview.previous);
    if (!selected || selected == HGDI_ERROR) return nullptr;
    const HBITMAP bitmap = preview.bitmap;
    preview.previous = nullptr;
    preview.bitmap = nullptr;
    return bitmap;
}
