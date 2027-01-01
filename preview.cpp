#include "preview.h"

#include "render_cpu.h"
#include "ui.h"

#include <shobjidl.h>
#include <shlobj.h>
#include <new>
#include <wchar.h>

struct PreviewBatch {
    HWND controller;
    HANDLE cancel;
    LONG references = 2;
    LONG complete = 0;
    wchar_t* paths[kPreviewCount]{};
    PreviewImage images[kPreviewCount]{};
    HBITMAP currentFrame = nullptr;
};

namespace {

void Release(PreviewBatch* batch) {
    if (InterlockedDecrement(&batch->references)) return;
    for (UINT i = 0; i < kPreviewCount; ++i) {
        if (batch->paths[i]) HeapFree(GetProcessHeap(), 0, batch->paths[i]);
        if (batch->images[i].bitmap) DeleteObject(batch->images[i].bitmap);
    }
    if (batch->cancel) CloseHandle(batch->cancel);
    if (batch->currentFrame) DeleteObject(batch->currentFrame);
    delete batch;
}

PreviewImage MakePreview(const wchar_t* path, HANDLE cancel, HBITMAP currentFrame) {
    if (!IsLocalMp4Path(path)) return {nullptr, PreviewState::Missing};
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        return {nullptr, error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_NOT_READY
            ? PreviewState::Missing : PreviewState::Unavailable};
    }
    if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_REPARSE_POINT |
                      FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) {
        return {nullptr, PreviewState::Unavailable};
    }
    HBITMAP bitmap = nullptr;
    MfPtr<IShellItemImageFactory> factory;
    // Uncached Shell video extraction can choose a GPU outside Motile's whitelist.
    if (SUCCEEDED(SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(factory.Put())))) {
        const auto flags = static_cast<SIIGBF>(SIIGBF_THUMBNAILONLY | SIIGBF_INCACHEONLY);
        if (FAILED(factory->GetImage({192, 108}, flags, &bitmap)) && bitmap) {
            DeleteObject(bitmap);
            bitmap = nullptr;
        }
    }
    if (!bitmap && WaitForSingleObject(cancel, 0) == WAIT_TIMEOUT)
        bitmap = currentFrame ? currentFrame : DecodeCpuThumbnail(path, cancel);
    return {bitmap, bitmap ? PreviewState::Ready : PreviewState::Unavailable};
}

DWORD WINAPI ReadPreviews(void* context) {
    auto* batch = static_cast<PreviewBatch*>(context);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(initialized)) {
        for (UINT i = 0; i < kPreviewCount && WaitForSingleObject(batch->cancel, 0) == WAIT_TIMEOUT; ++i) {
            if (!batch->paths[i]) continue;
            UINT same = 0;
            while (same < i && (!batch->paths[same] || wcscmp(batch->paths[i], batch->paths[same]))) ++same;
            if (same == i) {
                batch->images[i] = MakePreview(batch->paths[i], batch->cancel, i == 0 ? batch->currentFrame : nullptr);
                if (batch->images[i].bitmap == batch->currentFrame) batch->currentFrame = nullptr;
            }
            else {
                const PreviewImage earlier = batch->images[same];
                batch->images[i] = {earlier.bitmap ? static_cast<HBITMAP>(CopyImage(earlier.bitmap, IMAGE_BITMAP, 0, 0,
                                                                                   LR_CREATEDIBSECTION)) : nullptr, earlier.state};
            }
        }
        CoUninitialize();
    }
    const HWND controller = batch->controller;
    InterlockedExchange(&batch->complete, 1);
    PostMessageW(controller, kPreviewMessage, 0, 0);
    Release(batch);
    return 0;
}

} // namespace

PreviewBatch* StartPreviewBatch(HWND controller, const wchar_t* const (&paths)[kPreviewCount], HBITMAP currentFrame) {
    auto* batch = new (std::nothrow) PreviewBatch{controller, CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!batch) { if (currentFrame) DeleteObject(currentFrame); return nullptr; }
    batch->currentFrame = currentFrame;
    for (UINT i = 0; i < kPreviewCount; ++i) {
        if (!paths[i] || !*paths[i]) continue;
        const SIZE_T bytes = (wcslen(paths[i]) + 1) * sizeof(wchar_t);
        batch->paths[i] = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, bytes));
        if (batch->paths[i]) memcpy(batch->paths[i], paths[i], bytes);
    }
    const HANDLE thread = batch->cancel ? CreateThread(nullptr, 0, ReadPreviews, batch, 0, nullptr) : nullptr;
    if (thread) {
        CloseHandle(thread);
        return batch;
    }
    Release(batch);
    Release(batch);
    return nullptr;
}

void CancelPreviewBatch(PreviewBatch* batch) { if (batch) SetEvent(batch->cancel); }

void ClosePreviewBatch(PreviewBatch*& batch) {
    if (!batch) return;
    CancelPreviewBatch(batch);
    Release(batch);
    batch = nullptr;
}

bool FinishPreviewBatch(PreviewBatch*& batch, PreviewImage* images) {
    if (!batch || !InterlockedCompareExchange(&batch->complete, 0, 0)) return false;
    if (images) {
        for (UINT i = 0; i < kPreviewCount; ++i) {
            images[i] = batch->images[i];
            batch->images[i] = {};
        }
    }
    ClosePreviewBatch(batch);
    return true;
}
