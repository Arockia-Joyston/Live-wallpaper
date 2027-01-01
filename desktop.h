#pragma once

#include <windows.h>

using DesktopPainter = bool (*)(HDC dc, const RECT& area, LONG width, LONG height, HMONITOR monitor);
using DesktopReady = bool (*)(HMONITOR monitor);

constexpr UINT kMaxDisplays = 32;
struct DisplayOutput {
    HMONITOR monitor;
    RECT bounds;
    UINT64 identity;
    bool primary;
    wchar_t name[128];
};

UINT ReadDisplays(DisplayOutput (&outputs)[kMaxDisplays]);

struct DesktopTarget {
    HWND window;
    HMONITOR monitor;
    UINT width;
    UINT height;
    bool covered;
};

bool AttachDesktop(HINSTANCE instance, DesktopPainter painter = nullptr, bool show = true);
bool RevealDesktop(DesktopReady ready = nullptr);
DesktopTarget* CopyDesktopTargets(UINT& count);
bool SetDesktopCoverage(HRGN covered);
void RepaintDesktop(DesktopReady ready = nullptr);
void DetachDesktop();
