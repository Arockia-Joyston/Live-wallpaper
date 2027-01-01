#pragma once

#include <windows.h>

namespace Theme {
constexpr COLORREF Background = RGB(15, 17, 21);
constexpr COLORREF Card = RGB(24, 27, 34);
constexpr COLORREF Border = RGB(35, 39, 51);
constexpr COLORREF Text = RGB(232, 234, 240);
constexpr COLORREF Secondary = RGB(139, 147, 167);
constexpr COLORREF Indigo = RGB(108, 123, 255);
constexpr COLORREF Teal = RGB(61, 214, 198);
constexpr COLORREF Danger = RGB(255, 92, 108);
constexpr COLORREF Warning = RGB(255, 184, 77);
constexpr int Radius = 8;
constexpr int Width = 520;
constexpr int Height = 704;
constexpr UINT HoverMilliseconds = 120;
constexpr wchar_t Font[] = L"Segoe UI Variable";
constexpr wchar_t FallbackFont[] = L"Segoe UI";
}
