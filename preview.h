#pragma once

#include <windows.h>

enum class PreviewState { Empty, Ready, Missing, Unavailable };
struct PreviewImage {
    HBITMAP bitmap = nullptr;
    PreviewState state = PreviewState::Empty;
};

constexpr UINT kPreviewCount = 5;
struct PreviewBatch;
PreviewBatch* StartPreviewBatch(HWND controller, const wchar_t* const (&paths)[kPreviewCount], HBITMAP currentFrame);
void CancelPreviewBatch(PreviewBatch* batch);
bool FinishPreviewBatch(PreviewBatch*& batch, PreviewImage* images);
void ClosePreviewBatch(PreviewBatch*& batch);
