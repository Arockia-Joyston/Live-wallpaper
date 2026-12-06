#pragma once

#include <windows.h>

using DesktopPainter = bool (*)(HDC dc, const RECT& area, LONG width, LONG height);

struct DesktopTarget {
    HWND window;
    HMONITOR monitor;
    UINT width;
    UINT height;
};

bool AttachDesktop(HINSTANCE instance, DesktopPainter painter = nullptr, bool show = true);
bool RevealDesktop();
DesktopTarget* CopyDesktopTargets(UINT& count);
void RepaintDesktop();
void DetachDesktop();
