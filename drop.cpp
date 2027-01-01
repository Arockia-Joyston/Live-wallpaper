#include "ui.h"

#include <ole2.h>
#include <shellapi.h>
#include <new>

namespace {

class WallpaperDrop final : public IDropTarget {
public:
    explicit WallpaperDrop(HWND controller) : controller_(controller) {}
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IDropTarget)) { *out = nullptr; return E_NOINTERFACE; }
        *out = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG left = --references_;
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override {
        auto format = FileFormat();
        files_ = data && data->QueryGetData(&format) == S_OK;
        return SetEffect(effect);
    }
    STDMETHODIMP DragOver(DWORD, POINTL, DWORD* effect) override { return SetEffect(effect); }
    STDMETHODIMP DragLeave() override { files_ = false; return S_OK; }
    STDMETHODIMP Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) override {
        if (!effect) return E_POINTER;
        const bool copy = data && (*effect & DROPEFFECT_COPY);
        *effect = DROPEFFECT_NONE;
        files_ = false;
        if (!copy) return S_OK;
        auto format = FileFormat();
        STGMEDIUM medium{};
        if (SUCCEEDED(data->GetData(&format, &medium))) {
            if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal &&
                AcceptWallpaperDrop(controller_, static_cast<HDROP>(medium.hGlobal))) *effect = DROPEFFECT_COPY;
            ReleaseStgMedium(&medium);
        }
        return S_OK;
    }
private:
    static FORMATETC FileFormat() { return {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }
    HRESULT SetEffect(DWORD* effect) const {
        if (!effect) return E_POINTER;
        *effect = files_ ? (*effect & DROPEFFECT_COPY) : DROPEFFECT_NONE;
        return S_OK;
    }
    HWND controller_;
    ULONG references_ = 1;
    bool files_ = false;
};

} // namespace

bool AttachWallpaperDrop(HWND window, HWND controller) {
    auto* drop = new (std::nothrow) WallpaperDrop(controller);
    if (!drop) return false;
    const HRESULT result = RegisterDragDrop(window, drop);
    drop->Release();
    return SUCCEEDED(result);
}

void DetachWallpaperDrop(HWND window) {
    const HRESULT result = RevokeDragDrop(window);
    if (FAILED(result) && result != DRAGDROP_E_NOTREGISTERED) OutputDebugStringW(L"Motile: could not revoke drop target\n");
}
