#include "ui.h"

#include "preview.h"
#include "player.h"
#include "render_cpu.h"
#include "resource.h"
#include "theme.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <new>
#include <wchar.h>
#include <windowsx.h>

namespace {

constexpr wchar_t kVolumeClass[] = L"Motile.Volume";
constexpr UINT_PTR kHoverTimer = 1;
constexpr UINT kTiles = kPreviewCount - 1;
constexpr int kWidth = Theme::Width;

enum class Style { Text, Secondary, Status, Button, Primary, Link, Switch, Segment, Choice, Tile, Slider, Edit };
struct Control {
    int id;
    Style style;
    int x, y, width, height;
    const wchar_t* text;
};

constexpr Control kControls[] = {
    {IDC_STATUS, Style::Status, 237, 9, 267, 28, L"Idle"},
    {IDC_VIDEO_NAME, Style::Text, 172, 69, 320, 21, L"Choose an MP4 wallpaper"},
    {IDC_VIDEO_DETAILS, Style::Secondary, 172, 91, 186, 20, L""},
    {IDC_CLEAR_VIDEO, Style::Button, 359, 91, 54, 24, L"Stop"},
    {IDC_CHANGE_VIDEO, Style::Primary, 419, 91, 73, 24, L"Change"},
    {IDC_NOTICE, Style::Secondary, 172, 116, 320, 30, L""},
    {IDC_LIBRARY_REMOVE, Style::Button, 357, 164, 73, 21, L"Remove"},
    {IDC_LIBRARY_PREV, Style::Button, 436, 164, 26, 21, L"\u2039"},
    {IDC_LIBRARY_NEXT, Style::Button, 466, 164, 26, 21, L"\u203A"},
    {IDC_LIBRARY_FIRST, Style::Tile, 28, 190, 80, 45, L""},
    {IDC_LIBRARY_FIRST + 1, Style::Tile, 124, 190, 80, 45, L""},
    {IDC_LIBRARY_FIRST + 2, Style::Tile, 220, 190, 80, 45, L""},
    {IDC_LIBRARY_FIRST + 3, Style::Tile, 316, 190, 80, 45, L""},
    {IDC_LIBRARY_ADD, Style::Tile, 28, 190, 80, 45, L"Add video"},
    {0, Style::Text, 28, 282, 69, 22, L"Fit mode"},
    {IDC_FIT, Style::Choice, 98, 282, 109, 22, L"Fit mode"},
    {0, Style::Text, 230, 282, 88, 22, L"Frame rate"},
    {IDC_FPS_FIRST, Style::Segment, 320, 282, 43, 22, L"15"},
    {IDC_FPS_FIRST + 1, Style::Segment, 363, 282, 43, 22, L"24"},
    {IDC_FPS_FIRST + 2, Style::Segment, 406, 282, 43, 22, L"30"},
    {IDC_FPS_FIRST + 3, Style::Segment, 449, 282, 43, 22, L"60"},
    {0, Style::Text, 28, 307, 69, 22, L"Volume"},
    {IDC_VOLUME, Style::Slider, 98, 307, 216, 22, L"Volume"},
    {IDC_VOLUME_VALUE, Style::Secondary, 320, 307, 84, 22, L"100%"},
    {IDC_MUTE, Style::Switch, 407, 307, 85, 22, L"Mute"},
    {IDC_RULE_COVER, Style::Switch, 28, 368, 214, 22, L"Desktop covered"},
    {IDC_RULE_GAME, Style::Switch, 263, 368, 229, 22, L"Gaming or presentation"},
    {IDC_RULE_LOCKED, Style::Switch, 28, 392, 214, 22, L"Session locked"},
    {IDC_RULE_DISPLAY, Style::Switch, 263, 392, 229, 22, L"Display off or lid closed"},
    {IDC_RULE_REMOTE, Style::Switch, 28, 416, 214, 22, L"Remote session"},
    {IDC_RULE_IDLE, Style::Switch, 263, 416, 229, 22, L"Deep idle after 60 seconds"},
    {0, Style::Secondary, 28, 440, 78, 22, L"On battery"},
    {IDC_RULE_BATTERY, Style::Choice, 108, 440, 134, 22, L"On battery"},
    {0, Style::Secondary, 263, 440, 100, 22, L"Battery Saver"},
    {IDC_RULE_SAVER, Style::Choice, 366, 440, 126, 22, L"Battery Saver"},
    {IDC_RULE_LISTED, Style::Switch, 28, 464, 181, 22, L"Pause for these apps"},
    {IDC_RULE_APPS, Style::Edit, 218, 466, 273, 18, L"game.exe, editor.exe"},
    {0, Style::Text, 28, 524, 114, 22, L"Profile"},
    {IDC_PROFILE_FIRST, Style::Segment, 143, 524, 116, 22, L"Eco"},
    {IDC_PROFILE_FIRST + 1, Style::Segment, 259, 524, 116, 22, L"Balanced"},
    {IDC_PROFILE_FIRST + 2, Style::Segment, 375, 524, 117, 22, L"Quality"},
    {0, Style::Text, 28, 548, 114, 22, L"Render engine"},
    {IDC_ENGINE_AUTO, Style::Segment, 143, 548, 100, 22, L"Auto"},
    {IDC_ENGINE_CPU, Style::Segment, 243, 548, 116, 22, L"CPU only"},
    {IDC_ENGINE_GPU, Style::Segment, 359, 548, 133, 22, L"Integrated GPU"},
    {0, Style::Secondary, 28, 572, 77, 22, L"Resolution"},
    {IDC_RESOLUTION, Style::Choice, 111, 572, 77, 22, L"Resolution"},
    {IDC_ACTIVE_ENGINE, Style::Secondary, 201, 572, 291, 22, L"CPU only"},
    {IDC_AUTOSTART, Style::Switch, 268, 623, 224, 22, L"Start with Windows"},
    {IDC_MONITOR_MODE, Style::Choice, 28, 652, 464, 24, L"Same video on all monitors"},
    {IDC_MONITOR_DISPLAY, Style::Choice, 28, 682, 222, 22, L"Display"},
    {IDC_MONITOR_VIDEO, Style::Choice, 260, 682, 232, 22, L"Use the default video"},
    {IDC_REMOVE_REGISTRY, Style::Link, 28, 681, 240, 20, L"Remove Motile's registry entries"}
};
constexpr const wchar_t* kFitNames[] = {L"Fill", L"Fit", L"Stretch", L"Center"};
constexpr const wchar_t* kResolutionNames[] = {L"Auto", L"100%", L"75%", L"50%"};
constexpr const wchar_t* kBatteryNames[] = {L"Do nothing", L"Limit to 15 fps", L"Pause"};

struct Item {
    HWND window = nullptr;
    WNDPROC original = nullptr;
    bool selected = false;
    bool hover = false;
    BYTE from = 0;
    ULONGLONG hoverAt = 0;
};
struct Page {
    HWND window = nullptr, controller = nullptr, tooltip = nullptr;
    HFONT body = nullptr, secondaryFont = nullptr, heading = nullptr, displayFont = nullptr;
    HICON brandIcon = nullptr;
    HBRUSH background = nullptr, card = nullptr, field = nullptr;
    UINT dpi = 96;
    int scroll = 0;
    UINT page = 0, libraryCount = 0, activeSlot = kLibraryCapacity, selectedSlot = kLibraryCapacity, selectedTile = 0;
    UINT slots[kTiles]{kLibraryCapacity, kLibraryCapacity, kLibraryCapacity, kLibraryCapacity};
    UINT fit = 0, resolution = 0, volume = 100;
    UINT displayCount = 0, displayIndex = 0;
    int menuWidth = 132;
    bool perMonitor = false;
    DisplayOutput displays[kMaxDisplays]{};
    bool audio = false, animation = false, editorReady = false, previewDirty = false, closing = false, opening = false;
    PowerOptions power;
    wchar_t activePath[kVideoPathChars]{};
    wchar_t selectedPath[kVideoPathChars]{};
    Item items[ARRAYSIZE(kControls)];
    PreviewImage previews[kPreviewCount];
};

Page* page;
PreviewBatch* previewBatch;
bool discardBatch;
const wchar_t* chosenVideo;
const PowerOptions* chosenPower;

int min(int a, int b) { return a < b ? a : b; }
int max(int a, int b) { return a > b ? a : b; }
int Px(int value) { return MulDiv(value, page->dpi, 96); }
RECT Box(int x, int y, int width, int height) {
    return {Px(x), Px(y) - page->scroll, Px(x + width), Px(y + height) - page->scroll};
}
const wchar_t* FileName(const wchar_t* path) {
    const wchar_t* tail = wcsrchr(path, L'\\');
    return tail ? tail + 1 : path;
}
Item* FindItem(int id) {
    for (UINT i = 0; i < ARRAYSIZE(kControls); ++i) if (kControls[i].id == id) return &page->items[i];
    return nullptr;
}
void SetText(int id, const wchar_t* text) {
    const HWND window = GetDlgItem(page->window, id);
    wchar_t old[1024];
    GetWindowTextW(window, old, ARRAYSIZE(old));
    if (wcscmp(old, text)) SetWindowTextW(window, text);
}
void Select(int id, bool selected) {
    auto* item = FindItem(id);
    if (item && item->selected != selected) {
        item->selected = selected;
        InvalidateRect(item->window, nullptr, FALSE);
    }
}
void Command(UiCommand command, LPARAM value = 0) {
    SendMessageW(page->controller, kUiCommandMessage, static_cast<WPARAM>(command), value);
}
bool SubmitPath(HWND controller, UiCommand command, const wchar_t* path) {
    const wchar_t* before = chosenVideo;
    chosenVideo = path;
    const bool result = SendMessageW(controller, kUiCommandMessage, static_cast<WPARAM>(command), 0) != 0;
    chosenVideo = before;
    return result;
}

void Fill(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void Round(HDC dc, const RECT& rect, COLORREF color, int radius) {
    const HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const HGDIOBJ pen = SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, color);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius * 2, radius * 2);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}
COLORREF Blend(COLORREF a, COLORREF b, UINT mix) {
    return RGB((GetRValue(a) * (255 - mix) + GetRValue(b) * mix) / 255,
               (GetGValue(a) * (255 - mix) + GetGValue(b) * mix) / 255,
               (GetBValue(a) * (255 - mix) + GetBValue(b) * mix) / 255);
}
void Gradient(HDC dc, const RECT& rect, int radius, UINT highlight = 0) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;
    const int saved = SaveDC(dc);
    if (!saved) return;
    const HRGN region = CreateRoundRectRgn(rect.left, rect.top, rect.right + 1, rect.bottom + 1, radius * 2, radius * 2);
    if (region) ExtSelectClipRgn(dc, region, RGN_AND);
    const COLORREF a = Blend(Theme::Indigo, Theme::Text, highlight / 6);
    const COLORREF b = Blend(Theme::Teal, Theme::Text, highlight / 6);
    TRIVERTEX points[] = {
        {rect.left, rect.top, static_cast<COLOR16>(GetRValue(a) << 8), static_cast<COLOR16>(GetGValue(a) << 8),
         static_cast<COLOR16>(GetBValue(a) << 8), 0},
        {rect.right, rect.bottom, static_cast<COLOR16>(GetRValue(b) << 8), static_cast<COLOR16>(GetGValue(b) << 8),
         static_cast<COLOR16>(GetBValue(b) << 8), 0}
    };
    GRADIENT_RECT mesh{0, 1};
    if (!GdiGradientFill(dc, points, ARRAYSIZE(points), &mesh, 1, GRADIENT_FILL_RECT_H)) Fill(dc, rect, a);
    RestoreDC(dc, saved);
    if (region) DeleteObject(region);
}
void Text(HDC dc, RECT rect, const wchar_t* text, HFONT font, COLORREF color,
          UINT format = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS) {
    const HGDIOBJ prior = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &rect, format | DT_NOPREFIX);
    if (prior && prior != HGDI_ERROR) SelectObject(dc, prior);
}
void Ring(HDC dc, RECT rect) {
    const HGDIOBJ pen = GetStockObject(DC_PEN);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    SetDCPenColor(dc, Theme::Teal);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, Px(8), Px(8));
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
}
void Chevron(HDC dc, int x, int y, COLORREF color) {
    const POINT points[] = {{x - Px(4), y - Px(2)}, {x, y + Px(2)}, {x + Px(4), y - Px(2)}};
    const HGDIOBJ previous = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, color);
    Polyline(dc, points, ARRAYSIZE(points));
    SelectObject(dc, previous);
}
void Preview(HDC dc, RECT rect, const PreviewImage& image, bool large) {
    Round(dc, rect, Theme::Border, Px(5));
    BITMAP bitmap{};
    if (image.bitmap && GetObjectW(image.bitmap, sizeof(bitmap), &bitmap) == sizeof(bitmap) &&
        bitmap.bmWidth > 0 && bitmap.bmHeight > 0) {
        const HDC source = CreateCompatibleDC(dc);
        if (source) {
            const HGDIOBJ previous = SelectObject(source, image.bitmap);
            if (previous && previous != HGDI_ERROR) {
                const int width = rect.right - rect.left, height = rect.bottom - rect.top;
                const int croppedW = min(bitmap.bmWidth, MulDiv(bitmap.bmHeight, width, height));
                const int croppedH = min(bitmap.bmHeight, MulDiv(bitmap.bmWidth, height, width));
                const int saved = SaveDC(dc);
                const HRGN clip = saved ? CreateRoundRectRgn(rect.left, rect.top, rect.right + 1, rect.bottom + 1, Px(10), Px(10)) : nullptr;
                if (clip) ExtSelectClipRgn(dc, clip, RGN_AND);
                SetStretchBltMode(dc, HALFTONE);
                SetBrushOrgEx(dc, 0, 0, nullptr);
                StretchBlt(dc, rect.left, rect.top, width, height, source, (bitmap.bmWidth - croppedW) / 2,
                           (bitmap.bmHeight - croppedH) / 2, croppedW, croppedH, SRCCOPY);
                if (saved) RestoreDC(dc, saved);
                if (clip) DeleteObject(clip);
                SelectObject(source, previous);
            }
            DeleteDC(source);
        }
        return;
    }
    if (image.state == PreviewState::Missing) {
        Text(dc, rect, large ? L"File not found" : L"Missing file", page->secondaryFont, Theme::Warning, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    } else {
        const int x = (rect.left + rect.right) / 2, y = (rect.top + rect.bottom) / 2;
        const POINT triangle[] = {{x - Px(4), y - Px(6)}, {x + Px(6), y}, {x - Px(4), y + Px(6)}};
        const auto oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
        const auto oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc, Theme::Secondary);
        Polygon(dc, triangle, ARRAYSIZE(triangle));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
    }
}
UINT Hover(const Item& item, ULONGLONG now) {
    const ULONGLONG elapsed = now - item.hoverAt;
    const UINT target = item.hover ? 255 : 0;
    if (elapsed >= Theme::HoverMilliseconds) return target;
    const int step = static_cast<int>(elapsed);
    return static_cast<UINT>(item.from + (static_cast<int>(target) - item.from) * step /
                             static_cast<int>(Theme::HoverMilliseconds));
}

void DrawControl(HDC dc, RECT rect, UINT index) {
    const auto& control = kControls[index];
    auto& item = page->items[index];
    const bool enabled = IsWindowEnabled(item.window) != FALSE;
    const COLORREF color = enabled ? Theme::Text : Theme::Secondary;
    const UINT hover = enabled ? Hover(item, GetTickCount64()) : 0;
    wchar_t label[1024];
    GetWindowTextW(item.window, label, ARRAYSIZE(label));
    FillRect(dc, &rect, control.style == Style::Status || control.style == Style::Link ? page->background : page->card);
    switch (control.style) {
    case Style::Text:
        Text(dc, rect, label, page->body, color);
        break;
    case Style::Secondary:
        Text(dc, rect, label, page->secondaryFont, control.id == IDC_NOTICE && *label ? Theme::Warning : Theme::Secondary,
             control.id == IDC_NOTICE ? DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL : DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        break;
    case Style::Status: {
        const COLORREF dot = wcscmp(label, L"Playing") == 0 ? Theme::Teal :
            wcsncmp(label, L"Paused", 6) == 0 ? Theme::Warning : Theme::Secondary;
        Round(dc, rect, Theme::Card, Px(Theme::Radius));
        const int y = (rect.bottom + rect.top) / 2, x = rect.left + Px(10);
        Round(dc, {x, y - Px(3), x + Px(7), y + Px(4)}, dot, Px(4));
        rect.left += Px(23);
        rect.right -= Px(8);
        Text(dc, rect, label, page->secondaryFont, color);
        break;
    }
    case Style::Primary:
        Gradient(dc, rect, Px(5), hover);
        Text(dc, rect, label, page->secondaryFont, Theme::Background, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        break;
    case Style::Button:
    case Style::Segment:
    case Style::Choice: {
        const int radius = Px(control.style == Style::Segment ? 3 : 5);
        if (control.style == Style::Segment) { rect.left += 1; rect.right -= 1; }
        Round(dc, rect, Blend(item.selected ? RGB(47, 54, 75) : Theme::Border, RGB(62, 69, 91), hover), radius);
        if (control.style == Style::Choice) {
            Chevron(dc, rect.right - Px(12), (rect.top + rect.bottom) / 2, Theme::Text);
            rect.left += Px(6);
            rect.right -= Px(21);
        }
        Text(dc, rect, label, page->secondaryFont, color, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
             (control.style == Style::Choice ? DT_LEFT : DT_CENTER));
        if (item.selected) {
            const int center = (rect.left + rect.right) / 2;
            Fill(dc, {center - Px(6), rect.bottom - Px(2), center + Px(6), rect.bottom - Px(1)}, Theme::Teal);
        }
        break;
    }
    case Style::Switch: {
        if (hover) Round(dc, rect, Blend(Theme::Card, Theme::Border, hover), Px(4));
        const int y = (rect.top + rect.bottom) / 2;
        const int right = rect.right - Px(3), track = right - Px(30);
        const RECT toggle{track, y - Px(7), right, y + Px(7)};
        if (item.selected && enabled) Gradient(dc, toggle, Px(7), hover);
        else Round(dc, toggle, Blend(Theme::Border, RGB(67, 77, 105), hover), Px(7));
        const int thumb = item.selected ? right - Px(12) : track + Px(3);
        Round(dc, {thumb, y - Px(4), thumb + Px(9), y + Px(5)}, item.selected && enabled ? Theme::Background :
              enabled ? Theme::Text : Theme::Secondary, Px(5));
        rect.left += Px(4);
        rect.right = track - Px(5);
        Text(dc, rect, label, page->secondaryFont, color);
        break;
    }
        case Style::Tile:
        if (control.id == IDC_LIBRARY_ADD) {
            Round(dc, rect, Blend(Theme::Border, RGB(57, 64, 86), hover), Px(5));
            Text(dc, rect, L"+", page->displayFont, Theme::Text, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        } else {
            RECT image = rect;
            const int inset = max(1, Px(2));
            const UINT slot = control.id - IDC_LIBRARY_FIRST;
            const bool selected = page->slots[slot] < kLibraryCapacity && page->slots[slot] == page->selectedSlot;
            if (item.selected || selected) {
                if (item.selected) Gradient(dc, rect, Px(5), hover);
                else Round(dc, rect, Theme::Indigo, Px(5));
                InflateRect(&image, -inset, -inset);
            }
            Preview(dc, image, page->previews[slot + 1], false);
            if (hover && !item.selected && !selected) Ring(dc, rect);
        }
        break;
    case Style::Link:
        Text(dc, rect, label, page->secondaryFont, Blend(Theme::Secondary, Theme::Text, hover));
        break;
    case Style::Edit:
    case Style::Slider:
        break;
    }
    if (item.window == GetFocus() && control.style != Style::Edit &&
        control.style != Style::Text && control.style != Style::Secondary && control.style != Style::Status) {
        InflateRect(&rect, -1, -1);
        Ring(dc, rect);
    }
}

void ClearImages() {
    for (auto& image : page->previews) {
        if (image.bitmap) DeleteObject(image.bitmap);
        image = {};
    }
}
void LaunchPreviews() {
    if (!page || page->closing || page->opening || !page->previewDirty || previewBatch) return;
    const wchar_t* paths[kPreviewCount] = {page->activePath};
    for (UINT i = 0; i < kTiles; ++i) paths[i + 1] = LibraryVideo(page->slots[i]);
    page->previewDirty = false;
    discardBatch = false;
    if (*paths[0] || paths[1]) previewBatch = StartPreviewBatch(page->controller, paths, CapturePlayerPreview(paths[0]));
}

void CloseTooltip() {
    if (page->tooltip) DestroyWindow(page->tooltip);
    page->tooltip = nullptr;
}
void Tooltip(HWND control, const wchar_t* label) {
    CloseTooltip();
    RECT area{};
    if (!GetWindowRect(control, &area)) return;
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(control, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    HDC dc = GetDC(control);
    if (!dc) return;
    RECT text{0, 0, Px(340), 0};
    const auto oldFont = SelectObject(dc, page->secondaryFont);
    DrawTextW(dc, label, -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    if (oldFont && oldFont != HGDI_ERROR) SelectObject(dc, oldFont);
    ReleaseDC(control, dc);
    const int width = min(text.right + Px(16), Px(364));
    const int height = text.bottom + Px(10);
    page->tooltip = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", label,
        WS_POPUP | WS_BORDER | SS_CENTER | SS_NOPREFIX, min(area.left, monitor.rcWork.right - width),
        area.bottom + height < monitor.rcWork.bottom ? area.bottom + Px(3) : area.top - height - Px(3),
        width, height, page->window, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (page->tooltip) {
        SendMessageW(page->tooltip, WM_SETFONT, reinterpret_cast<WPARAM>(page->secondaryFont), FALSE);
        ShowWindow(page->tooltip, SW_SHOWNOACTIVATE);
    }
}

int DisplayPadding() { return page->displayCount > 1 ? 60 : 0; }
int ContentHeight() { return Px(Theme::Height + DisplayPadding()); }
int ControlY(const Control& item) { return item.y + (item.id == IDC_REMOVE_REGISTRY ? DisplayPadding() : 0); }
void Layout() {
    RECT client{};
    if (!GetClientRect(page->window, &client)) return;
    SCROLLINFO bars{sizeof(bars), SIF_RANGE | SIF_PAGE | SIF_POS, 0, ContentHeight() - 1,
                    static_cast<UINT>(client.bottom), page->scroll};
    SetScrollInfo(page->window, SB_VERT, &bars, TRUE);
    page->scroll = GetScrollPos(page->window, SB_VERT);
    for (UINT i = 0; i < ARRAYSIZE(kControls); ++i) {
        const auto& entry = kControls[i];
        int x = entry.x;
        if (entry.id == IDC_LIBRARY_ADD) {
            UINT slot = 0;
            while (slot < kTiles && page->slots[slot] != kLibraryCapacity) ++slot;
            x += static_cast<int>(slot) * 96;
        }
        const RECT rect = Box(x, ControlY(entry), entry.width, entry.height);
        SetWindowPos(page->items[i].window, nullptr, rect.left, rect.top, rect.right - rect.left,
                     rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOZORDER);
    }
    InvalidateRect(page->window, nullptr, FALSE);
}
void Scroll(int position) {
    if (page->scroll == position) return;
    CloseTooltip();
    page->scroll = position;
    Layout();
}
void Reveal(UINT index) {
    RECT client{};
    if (!GetClientRect(page->window, &client)) return;
    const Control& entry = kControls[index];
    const RECT area = Box(0, ControlY(entry), 1, entry.height);
    if (area.top < 0) Scroll(page->scroll + area.top - Px(4));
    else if (area.bottom > client.bottom) Scroll(page->scroll + area.bottom - client.bottom + Px(4));
}

void CommitAppList() {
    if (!page->editorReady || page->closing) return;
    PowerOptions options = page->power;
    GetDlgItemTextW(page->window, IDC_RULE_APPS, options.apps, ARRAYSIZE(options.apps));
    if (wcscmp(options.apps, page->power.apps)) {
        chosenPower = &options;
        Command(UiCommand::PowerChanged);
        chosenPower = nullptr;
    }
}
void ApplyPower(const PowerOptions& options) {
    chosenPower = &options;
    Command(UiCommand::PowerChanged);
    chosenPower = nullptr;
}
int Choice(UINT id, const wchar_t* const* names, UINT count, UINT current, int menuWidth = 132) {
    const HMENU menu = CreatePopupMenu();
    if (!menu) return -1;
    for (UINT i = 0; i < count; ++i) {
        AppendMenuW(menu, MF_OWNERDRAW | (current == i ? MF_CHECKED : 0), i + 1,
                    reinterpret_cast<LPCWSTR>(names[i]));
    }
    RECT rect{};
    GetWindowRect(GetDlgItem(page->window, id), &rect);
    TPMPARAMS position{sizeof(position), rect};
    page->menuWidth = menuWidth;
    const UINT result = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY, rect.left, rect.bottom, page->window, &position);
    if (page) page->menuWidth = 132;
    DestroyMenu(menu);
    return result ? static_cast<int>(result - 1) : -1;
}
void BrowseVideo() {
    const HWND window = page->window;
    const HWND controller = page->controller;
    auto* path = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, kVideoPathChars * sizeof(wchar_t)));
    if (!path) return;
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = window;
    picker.lpstrFilter = L"MP4 video (*.mp4)\0*.mp4\0";
    picker.lpstrFile = path;
    picker.nMaxFile = kVideoPathChars;
    picker.lpstrTitle = L"Choose a local MP4 wallpaper";
    picker.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (GetOpenFileNameW(&picker)) SubmitPath(controller, UiCommand::ChangeVideo, path);
    else if (CommDlgExtendedError() && IsWindow(window)) SetDlgItemTextW(window, IDC_NOTICE, L"Windows could not open the file picker.");
    HeapFree(GetProcessHeap(), 0, path);
}
void LibraryMenu(UINT tile, POINT point) {
    if (tile >= kTiles || page->slots[tile] == kLibraryCapacity) return;
    const UINT slot = page->slots[tile];
    const HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"Play wallpaper");
    AppendMenuW(menu, MF_STRING, 2, L"Remove from library");
    const UINT action = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                        point.x, point.y, page->window, nullptr);
    DestroyMenu(menu);
    if (page && action) Command(action == 1 ? UiCommand::SelectLibraryVideo : UiCommand::RemoveLibraryVideo, slot);
}
void ChangeVolume(int value) {
    const UINT volume = static_cast<UINT>(max(0, min(100, value)));
    if (volume != page->volume) Command(UiCommand::VolumeChanged, volume);
}
void DragVolume(HWND window, int x) {
    RECT client{};
    if (GetClientRect(window, &client) && client.right > Px(16)) {
        ChangeVolume(MulDiv(x - Px(8), 100, client.right - Px(16)));
    }
}

void SelectLibrarySlot(UINT slot) {
    const wchar_t* path = LibraryVideo(slot);
    if (!path) {
        page->selectedSlot = kLibraryCapacity;
        page->selectedPath[0] = L'\0';
    } else {
        page->selectedSlot = slot;
        wcscpy_s(page->selectedPath, path);
    }
    bool visible = false;
    for (UINT tile = 0; tile < kTiles; ++tile) {
        if (page->slots[tile] < kLibraryCapacity && page->slots[tile] == page->selectedSlot) {
            page->selectedTile = tile;
            visible = true;
        }
        InvalidateRect(GetDlgItem(page->window, IDC_LIBRARY_FIRST + tile), nullptr, FALSE);
    }
    EnableWindow(GetDlgItem(page->window, IDC_LIBRARY_REMOVE), visible);
}

LRESULT CALLBACK ItemProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    const auto index = static_cast<UINT>(GetWindowLongPtrW(window, GWLP_USERDATA));
    Item& item = page->items[index];
    const auto& control = kControls[index];
    const WNDPROC original = item.original;
    const bool slider = control.style == Style::Slider;
    switch (message) {
    case WM_SETTEXT: {
        const LRESULT result = CallWindowProcW(original, window, message, wParam, lParam);
        if (control.style != Style::Edit) InvalidateRect(window, nullptr, FALSE);
        return result;
    }
    case WM_MOUSEMOVE:
        if (slider && GetCapture() == window) DragVolume(window, GET_X_LPARAM(lParam));
        if (control.style != Style::Text && control.style != Style::Secondary && control.style != Style::Status && !item.hover) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_HOVER, window, HOVER_DEFAULT};
            TrackMouseEvent(&track);
            const ULONGLONG now = GetTickCount64();
            item.from = static_cast<BYTE>(Hover(item, now));
            item.hoverAt = now;
            item.hover = true;
            page->animation = SetTimer(page->window, kHoverTimer, 16, nullptr) != 0;
            InvalidateRect(window, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE: {
        CloseTooltip();
        if (item.hover) {
            const ULONGLONG now = GetTickCount64();
            item.from = static_cast<BYTE>(Hover(item, now));
            item.hoverAt = now;
            item.hover = false;
            page->animation = SetTimer(page->window, kHoverTimer, 16, nullptr) != 0;
        }
        break;
    }
    case WM_MOUSEHOVER:
        if (control.id >= IDC_LIBRARY_FIRST && control.id < IDC_LIBRARY_FIRST + static_cast<int>(kTiles)) {
            const UINT tile = control.id - IDC_LIBRARY_FIRST;
            const wchar_t* path = LibraryVideo(page->slots[tile]);
            if (path) Tooltip(window, FileName(path));
        }
        break;
    case WM_SETFOCUS:
        Reveal(index);
        if (control.id >= IDC_LIBRARY_FIRST && control.id < IDC_LIBRARY_FIRST + static_cast<int>(kTiles)) {
            const UINT slot = page->slots[control.id - IDC_LIBRARY_FIRST];
            if (slot < kLibraryCapacity) SelectLibrarySlot(slot);
        }
        if (control.style == Style::Edit) InvalidateRect(page->window, nullptr, FALSE);
        InvalidateRect(window, nullptr, FALSE);
        break;
    case WM_KILLFOCUS:
        if (control.style == Style::Edit) InvalidateRect(page->window, nullptr, FALSE);
        InvalidateRect(window, nullptr, FALSE);
        break;
    case WM_CONTEXTMENU:
        if (control.id >= IDC_LIBRARY_FIRST && control.id < IDC_LIBRARY_FIRST + static_cast<int>(kTiles)) {
            const UINT slot = page->slots[control.id - IDC_LIBRARY_FIRST];
            if (slot < kLibraryCapacity) SelectLibrarySlot(slot);
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (point.x == -1 && point.y == -1) {
                RECT rect{};
                GetWindowRect(window, &rect);
                point = {rect.left, rect.bottom};
            }
            LibraryMenu(control.id - IDC_LIBRARY_FIRST, point);
            return 0;
        }
        break;
    case WM_GETDLGCODE:
        if (slider || control.style == Style::Segment) return DLGC_WANTARROWS | (slider ? 0 : DLGC_BUTTON);
        if (control.id >= IDC_LIBRARY_FIRST && control.id < IDC_LIBRARY_FIRST + static_cast<int>(kTiles))
            return DLGC_WANTARROWS | DLGC_BUTTON;
        break;
    case WM_KEYDOWN:
        if (slider) {
            const int volume = static_cast<int>(page->volume);
            switch (wParam) {
            case VK_LEFT: case VK_DOWN: ChangeVolume(volume - 1); return 0;
            case VK_RIGHT: case VK_UP: ChangeVolume(volume + 1); return 0;
            case VK_PRIOR: ChangeVolume(volume + 10); return 0;
            case VK_NEXT: ChangeVolume(volume - 10); return 0;
            case VK_HOME: ChangeVolume(0); return 0;
            case VK_END: ChangeVolume(100); return 0;
            }
        } else if (control.style == Style::Segment && (wParam == VK_LEFT || wParam == VK_RIGHT)) {
            const HWND next = GetDlgItem(page->window, control.id + (wParam == VK_RIGHT ? 1 : -1));
            if (index > 0 && next && IsWindowEnabled(next)) {
                const UINT adjacent = static_cast<UINT>(GetWindowLongPtrW(next, GWLP_USERDATA));
                if (adjacent < ARRAYSIZE(kControls) && kControls[adjacent].style == Style::Segment &&
                    kControls[adjacent].y == control.y) SetFocus(next);
            }
            return 0;
        } else if (control.id >= IDC_LIBRARY_FIRST && control.id < IDC_LIBRARY_FIRST + static_cast<int>(kTiles) &&
                   (wParam == VK_LEFT || wParam == VK_RIGHT)) {
            const int adjacentId = control.id + (wParam == VK_RIGHT ? 1 : -1);
            if (adjacentId >= IDC_LIBRARY_FIRST && adjacentId < IDC_LIBRARY_FIRST + static_cast<int>(kTiles)) {
                const HWND next = GetDlgItem(page->window, adjacentId);
                if (next && IsWindowVisible(next)) SetFocus(next);
            }
            return 0;
        } else if (wParam == VK_DELETE && control.id >= IDC_LIBRARY_FIRST &&
                   control.id < IDC_LIBRARY_FIRST + static_cast<int>(kTiles)) {
            Command(UiCommand::RemoveLibraryVideo, page->slots[control.id - IDC_LIBRARY_FIRST]);
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        if (slider) { SetFocus(window); SetCapture(window); DragVolume(window, GET_X_LPARAM(lParam)); return 0; }
        break;
    case WM_LBUTTONUP:
        if (slider) {
            if (GetCapture() == window) { ReleaseCapture(); DragVolume(window, GET_X_LPARAM(lParam)); }
            return 0;
        }
        break;
    case WM_PAINT:
        if (control.style == Style::Edit && window != GetFocus() && !GetWindowTextLengthW(window)) {
            PAINTSTRUCT paint{};
            const HDC dc = BeginPaint(window, &paint);
            RECT rect{};
            if (dc && GetClientRect(window, &rect)) {
                FillRect(dc, &rect, page->field);
                rect.left += Px(4);
                Text(dc, rect, control.text, page->secondaryFont, Theme::Secondary);
            }
            EndPaint(window, &paint);
            return 0;
        }
        if (slider || control.style == Style::Text || control.style == Style::Secondary || control.style == Style::Status) {
            PAINTSTRUCT paint{};
            const HDC dc = BeginPaint(window, &paint);
            RECT rect{};
            if (dc && GetClientRect(window, &rect)) {
                if (slider) {
                    FillRect(dc, &rect, page->card);
                    const int y = rect.bottom / 2, length = rect.right - Px(16);
                    const int x = Px(8) + MulDiv(length, page->volume, 100);
                    const RECT track{Px(8), y - Px(2), rect.right - Px(8), y + Px(2)};
                    Round(dc, track, Theme::Border, Px(2));
                    if (page->audio) Gradient(dc, {track.left, track.top, x, track.bottom}, Px(2));
                    Round(dc, {x - Px(5), y - Px(5), x + Px(5), y + Px(5)},
                          page->audio ? Theme::Text : Theme::Secondary, Px(5));
                    if (window == GetFocus()) Ring(dc, rect);
                } else DrawControl(dc, rect, index);
            }
            EndPaint(window, &paint);
            return 0;
        }
        break;
    case WM_ERASEBKGND:
        if (control.style != Style::Edit) return 1;
        break;
    case BM_GETCHECK:
        if (control.style == Style::Switch || control.style == Style::Segment) return item.selected ? BST_CHECKED : BST_UNCHECKED;
        break;
    }
    return CallWindowProcW(original, window, message, wParam, lParam);
}

bool CreateControls(HWND window) {
    for (UINT i = 0; i < ARRAYSIZE(kControls); ++i) {
        const auto& item = kControls[i];
        const bool label = item.style == Style::Text || item.style == Style::Secondary || item.style == Style::Status;
        const bool edit = item.style == Style::Edit;
        const bool slider = item.style == Style::Slider;
        const wchar_t* type = label ? L"STATIC" : edit ? L"EDIT" : slider ? kVolumeClass : L"BUTTON";
        const bool monitorChoice = item.id >= IDC_MONITOR_MODE && item.id <= IDC_MONITOR_VIDEO;
        const DWORD style = WS_CHILD | (monitorChoice ? 0 : WS_VISIBLE) | (label ? SS_LEFT : WS_TABSTOP |
                           (edit ? ES_AUTOHSCROLL : slider ? 0 : BS_OWNERDRAW));
        auto& child = page->items[i];
        child.window = CreateWindowExW(0, type, edit ? L"" : item.text, style, 0, 0, 1, 1,
                                       window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(item.id)), GetModuleHandleW(nullptr), nullptr);
        if (!child.window) return false;
        SetWindowLongPtrW(child.window, GWLP_USERDATA, i);
        child.original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(child.window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ItemProc)));
        if (!child.original) return false;
    }
    const HWND edit = GetDlgItem(window, IDC_RULE_APPS);
    SendMessageW(edit, EM_SETLIMITTEXT, ARRAYSIZE(page->power.apps) - 1, 0);
    return true;
}

int CALLBACK FontFound(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *reinterpret_cast<bool*>(found) = true;
    return 0;
}
void LoadFonts() {
    LOGFONTW font{};
    wcscpy_s(font.lfFaceName, Theme::Font);
    font.lfCharSet = DEFAULT_CHARSET;
    const HDC dc = GetDC(page->window);
    if (dc) {
        bool found = false;
        EnumFontFamiliesExW(dc, &font, FontFound, reinterpret_cast<LPARAM>(&found), 0);
        ReleaseDC(page->window, dc);
        if (!found) wcscpy_s(font.lfFaceName, Theme::FallbackFont);
    }
    font.lfQuality = CLEARTYPE_QUALITY;
    HFONT* fonts[] = {&page->body, &page->secondaryFont, &page->heading, &page->displayFont};
    constexpr int points[] = {12, 11, 12, 20};
    for (UINT i = 0; i < ARRAYSIZE(fonts); ++i) {
        font.lfHeight = -MulDiv(points[i], page->dpi, 72);
        font.lfWeight = i >= 2 ? FW_SEMIBOLD : FW_NORMAL;
        const HFONT previous = *fonts[i];
        *fonts[i] = CreateFontIndirectW(&font);
        if (i == 1) {
            SendDlgItemMessageW(page->window, IDC_RULE_APPS, WM_SETFONT, reinterpret_cast<WPARAM>(*fonts[i]), TRUE);
            SendDlgItemMessageW(page->window, IDC_RULE_APPS, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                               MAKELPARAM(Px(4), Px(4)));
        }
        if (previous) DeleteObject(previous);
    }
}
void ApplyBackdrop(HWND window) {
    const HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dwm) return;
    #pragma warning(suppress: 4191)
    const auto set = reinterpret_cast<decltype(&DwmSetWindowAttribute)>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (set) {
        const BOOL dark = TRUE;
        const DWORD rounded = DWMWCP_ROUND, mica = DWMSBT_MAINWINDOW;
        if (FAILED(set(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark))) &&
            FAILED(set(window, 19, &dark, sizeof(dark)))) OutputDebugStringW(L"Motile: dark title bar unavailable\n");
        if (FAILED(set(window, DWMWA_WINDOW_CORNER_PREFERENCE, &rounded, sizeof(rounded))))
            OutputDebugStringW(L"Motile: rounded corners unavailable\n");
        if (FAILED(set(window, DWMWA_SYSTEMBACKDROP_TYPE, &mica, sizeof(mica))))
            OutputDebugStringW(L"Motile: using the solid settings background\n");
    }
    FreeLibrary(dwm);
}
UINT Dpi(HWND window) {
    #pragma warning(suppress: 4191)
    const auto get = reinterpret_cast<UINT (WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    return get ? get(window) : 96;
}
void SizeWindow(const RECT* suggested) {
    MONITORINFO monitor{sizeof(monitor)};
    const HMONITOR display = suggested ? MonitorFromRect(suggested, MONITOR_DEFAULTTONEAREST) :
                                         MonitorFromWindow(page->window, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(display, &monitor)) return;
    const RECT work = monitor.rcWork;
    RECT size{0, 0, Px(kWidth), ContentHeight()};
    DWORD style = static_cast<DWORD>(GetWindowLongPtrW(page->window, GWL_STYLE)) & ~WS_VSCROLL;
    const DWORD ex = static_cast<DWORD>(GetWindowLongPtrW(page->window, GWL_EXSTYLE));
    #pragma warning(suppress: 4191)
    const auto adjust = reinterpret_cast<BOOL (WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT)>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
    if (adjust) adjust(&size, style, FALSE, ex, page->dpi);
    else AdjustWindowRectEx(&size, style, FALSE, ex);
    const int height = min(size.bottom - size.top, work.bottom - work.top);
    const bool scroll = height < size.bottom - size.top;
    if (scroll) style |= WS_VSCROLL;
    SetWindowLongPtrW(page->window, GWL_STYLE, style);
    const int width = min(size.right - size.left + (scroll ? Px(17) : 0), work.right - work.left);
    const int x = suggested ? max(work.left, min(work.right - width, suggested->left)) : (work.left + work.right - width) / 2;
    const int y = suggested ? max(work.top, min(work.bottom - height, suggested->top)) : (work.top + work.bottom - height) / 2;
    SetWindowPos(page->window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    Layout();
}

void PaintWordmark(HDC dc) {
    const RECT icon = Box(16, 5, 32, 32);
    if (page->brandIcon) DrawIconEx(dc, icon.left, icon.top, page->brandIcon,
                                    icon.right - icon.left, icon.bottom - icon.top, 0, nullptr, DI_NORMAL);

    constexpr int scale = 4;
    constexpr int width = 104, height = 28;
    constexpr POINT letters[] = {
        // M
        {3, 24}, {3, 3}, {12, 14}, {21, 3}, {21, 24},
        // o
        {35, 8}, {40, 8}, {43, 11}, {43, 16}, {43, 21}, {40, 24}, {35, 24},
        {30, 24}, {27, 21}, {27, 16}, {27, 11}, {30, 8}, {35, 8},
        // t
        {50, 4}, {50, 18}, {50, 23}, {53, 25}, {58, 23}, {46, 9}, {57, 9},
        // i, l
        {64, 10}, {64, 24}, {73, 3}, {73, 19}, {73, 23}, {75, 24}, {78, 24},
        // e
        {99, 16}, {83, 16}, {83, 11}, {86, 8}, {91, 8}, {96, 8}, {99, 11}, {99, 16},
        {83, 16}, {83, 21}, {86, 24}, {91, 24}, {94, 24}, {97, 23}, {99, 21}
    };
    constexpr BYTE m = PT_MOVETO, l = PT_LINETO, b = PT_BEZIERTO;
    constexpr BYTE commands[] = {
        m, l, l, l, l,
        m, b, b, b, b, b, b, b, b, b, b, b, b | PT_CLOSEFIGURE,
        m, l, b, b, b, m, l,
        m, l, m, l, b, b, b,
        m, l, b, b, b, b, b, b, m, b, b, b, b, b, b
    };
    static_assert(ARRAYSIZE(letters) == ARRAYSIZE(commands));
    constexpr POINT glint[] = {{64, 0}, {65, 3}, {68, 4}, {65, 5}, {64, 8}, {63, 5}, {60, 4}, {63, 3}};

    const RECT label = Box(54, 7, width, height);
    const HDC art = CreateCompatibleDC(dc);
    const HBITMAP bitmap = art ? CreateCompatibleBitmap(dc, width * scale, height * scale) : nullptr;
    const HGDIOBJ oldBitmap = bitmap ? SelectObject(art, bitmap) : nullptr;
    bool painted = false;
    if (oldBitmap && oldBitmap != HGDI_ERROR) {
        const RECT bounds{0, 0, width * scale, height * scale};
        FillRect(art, &bounds, page->background);
        const LOGBRUSH ink{BS_SOLID, Theme::Text, 0};
        const HPEN stroke = ExtCreatePen(PS_GEOMETRIC | PS_ENDCAP_ROUND | PS_JOIN_ROUND, 13, &ink, 0, nullptr);
        if (stroke) {
            const HGDIOBJ oldPen = SelectObject(art, stroke);
            POINT curves[ARRAYSIZE(letters)];
            for (UINT i = 0; i < ARRAYSIZE(curves); ++i)
                curves[i] = {letters[i].x * scale, letters[i].y * scale};
            const BOOL drawn = PolyDraw(art, curves, commands, ARRAYSIZE(curves));
            SelectObject(art, oldPen);
            DeleteObject(stroke);

            const HGDIOBJ oldBrush = SelectObject(art, GetStockObject(DC_BRUSH));
            const HGDIOBJ plainPen = SelectObject(art, GetStockObject(NULL_PEN));
            SetDCBrushColor(art, Theme::Teal);
            POINT sparkle[ARRAYSIZE(glint)];
            for (UINT i = 0; i < ARRAYSIZE(sparkle); ++i)
                sparkle[i] = {glint[i].x * scale, glint[i].y * scale};
            Polygon(art, sparkle, ARRAYSIZE(sparkle));
            SelectObject(art, plainPen);
            SelectObject(art, oldBrush);

            if (drawn) {
                const int saved = SaveDC(dc);
                if (saved) {
                    SetStretchBltMode(dc, HALFTONE);
                    SetBrushOrgEx(dc, 0, 0, nullptr);
                    painted = StretchBlt(dc, label.left, label.top, label.right - label.left,
                                         label.bottom - label.top, art, 0, 0, bounds.right, bounds.bottom, SRCCOPY) != FALSE;
                    RestoreDC(dc, saved);
                }
            }
        }
        SelectObject(art, oldBitmap);
    }
    if (bitmap) DeleteObject(bitmap);
    if (art) DeleteDC(art);
    if (!painted) Text(dc, label, L"Motile", page->displayFont, Theme::Text);
}

void PaintPage(HWND window) {
    PAINTSTRUCT paint{};
    const HDC dc = BeginPaint(window, &paint);
    if (dc) {
        FillRect(dc, &paint.rcPaint, page->background);
        RECT header = Box(16, 5, 142, 32);
        RECT dirty{};
        if (IntersectRect(&dirty, &paint.rcPaint, &header)) PaintWordmark(dc);
        constexpr struct Card { int y, height; const wchar_t* name; } cards[] = {
            {43, 105, L"Now playing"}, {158, 88, L"Library"}, {256, 78, L"Playback"},
            {344, 146, L"Smart pause"}, {500, 102, L"Performance"}, {612, 42, L"System"}
        };
        for (const auto& card : cards) {
            Round(dc, Box(16, card.y, 488, card.height + (card.y == 612 ? DisplayPadding() : 0)), Theme::Card, Px(Theme::Radius));
            Text(dc, Box(card.y == 43 ? 172 : 28, card.y + 3, 167, card.y == 612 ? 34 : 21),
                 card.y == 43 && page->perMonitor ? L"Default video" : card.name, page->heading, Theme::Text);
        }
        Preview(dc, Box(28, 58, 128, 72), page->previews[0], true);
        const RECT editor = Box(216, 464, 277, 22);
        Round(dc, editor, Theme::Border, Px(5));
        if (GetFocus() == GetDlgItem(window, IDC_RULE_APPS)) Ring(dc, editor);
        Text(dc, Box(28, 660 + DisplayPadding(), 420, 20), L"0.1.0  \u00b7  No internet. No telemetry. No ads.", page->secondaryFont, Theme::Secondary);
    }
    EndPaint(window, &paint);
}
void RefreshLibrary(bool navigate) {
    const UINT previousSelected = page->selectedSlot;
    page->libraryCount = 0;
    UINT activeIndex = 0;
    for (UINT i = 0; i < kLibraryCapacity; ++i) {
        if (!LibraryVideo(i)) continue;
        if (i == page->activeSlot) activeIndex = page->libraryCount;
        ++page->libraryCount;
    }
    const UINT last = page->libraryCount ? (page->libraryCount - 1) / kTiles : 0;
    if (navigate && page->activeSlot != kLibraryCapacity) page->page = activeIndex / kTiles;
    page->page = min(page->page, last);
    UINT slots[kTiles]{kLibraryCapacity, kLibraryCapacity, kLibraryCapacity, kLibraryCapacity};
    for (UINT i = 0, ordinal = 0; i < kLibraryCapacity; ++i) {
        const wchar_t* path = LibraryVideo(i);
        if (!path) continue;
        const UINT position = ordinal++;
        if (position / kTiles == page->page) slots[position % kTiles] = i;
    }
    bool changed = navigate;
    for (UINT tile = 0; tile < kTiles; ++tile) {
        changed |= page->slots[tile] != slots[tile];
        page->slots[tile] = slots[tile];
        const int id = IDC_LIBRARY_FIRST + tile;
        const wchar_t* path = LibraryVideo(slots[tile]);
        SetText(id, path ? FileName(path) : L"");
        HWND control = GetDlgItem(page->window, id);
        if (!path && GetFocus() == control) SetFocus(GetDlgItem(page->window, IDC_LIBRARY_ADD));
        ShowWindow(control, path ? SW_SHOWNA : SW_HIDE);
        Select(id, slots[tile] < kLibraryCapacity && slots[tile] == page->activeSlot);
    }
    if (navigate) {
        if (page->activeSlot < kLibraryCapacity) {
            page->selectedSlot = page->activeSlot;
            wcscpy_s(page->selectedPath, LibraryVideo(page->activeSlot));
        } else if (page->selectedPath[0]) {
            const UINT found = FindLibraryVideo(page->selectedPath);
            page->selectedSlot = found;
            if (found == kLibraryCapacity) page->selectedPath[0] = L'\0';
        }
    } else {
        const UINT found = page->selectedPath[0] ? FindLibraryVideo(page->selectedPath) : kLibraryCapacity;
        if (found < kLibraryCapacity) {
            page->selectedSlot = found;
        } else if (page->selectedPath[0]) {
            if (page->activeSlot < kLibraryCapacity && activeIndex / kTiles == page->page) {
                page->selectedSlot = page->activeSlot;
                wcscpy_s(page->selectedPath, LibraryVideo(page->activeSlot));
            } else {
                UINT fallback = kLibraryCapacity;
                for (UINT tile = min(page->selectedTile, kTiles - 1); ; --tile) {
                    if (page->slots[tile] < kLibraryCapacity) { fallback = page->slots[tile]; break; }
                    if (tile == 0) break;
                }
                page->selectedSlot = fallback;
                if (fallback < kLibraryCapacity) wcscpy_s(page->selectedPath, LibraryVideo(fallback));
                else page->selectedPath[0] = L'\0';
            }
        }
    }
    bool removeEnabled = false;
    for (UINT tile = 0; tile < kTiles; ++tile) {
        if (page->slots[tile] < kLibraryCapacity && page->slots[tile] == page->selectedSlot) {
            page->selectedTile = tile;
            removeEnabled = true;
        }
        if (previousSelected != page->selectedSlot) {
            InvalidateRect(GetDlgItem(page->window, IDC_LIBRARY_FIRST + tile), nullptr, FALSE);
        }
    }
    EnableWindow(GetDlgItem(page->window, IDC_LIBRARY_PREV), page->page > 0);
    EnableWindow(GetDlgItem(page->window, IDC_LIBRARY_NEXT), page->page < last);
    EnableWindow(GetDlgItem(page->window, IDC_LIBRARY_REMOVE), removeEnabled);
    if (changed) {
        ClearImages();
        page->previewDirty = true;
        discardBatch = previewBatch != nullptr;
        CancelPreviewBatch(previewBatch);
        LaunchPreviews();
        Layout();
    }
}

void DisplayName(UINT index, wchar_t (&label)[160]) {
    const auto& output = page->displays[index];
    swprintf_s(label, L"%u. %ls%ls", index + 1, output.name, output.primary ? L" (primary)" : L"");
}

UINT DisplaySelection(UINT index) {
    if (index >= page->displayCount) return kLibraryCapacity;
    auto* path = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, kVideoPathChars * sizeof(wchar_t)));
    if (!path) return kLibraryCapacity;
    const UINT selected = ReadMonitorVideo(page->displays[index].identity, path, kVideoPathChars) ? FindLibraryVideo(path) : kLibraryCapacity;
    HeapFree(GetProcessHeap(), 0, path);
    return selected;
}

void ChooseDisplay(UINT id) {
    if (page->displayCount < 2) return;
    if (id == IDC_MONITOR_MODE) {
        constexpr const wchar_t* modes[] = {L"Same video on all monitors", L"Different video per monitor"};
        const int selected = Choice(id, modes, ARRAYSIZE(modes), page->perMonitor ? 1u : 0u, 287);
        if (page && selected >= 0 && (selected != 0) != page->perMonitor) Command(UiCommand::MonitorModeChanged, selected);
        return;
    }
    if (!page->perMonitor || page->displayIndex >= page->displayCount) return;
    if (id == IDC_MONITOR_DISPLAY) {
        wchar_t labels[kMaxDisplays][160]{};
        const wchar_t* options[kMaxDisplays]{};
        UINT64 identities[kMaxDisplays]{};
        for (UINT i = 0; i < page->displayCount; ++i) {
            DisplayName(i, labels[i]);
            options[i] = labels[i];
            identities[i] = page->displays[i].identity;
        }
        const int selected = Choice(id, options, page->displayCount, page->displayIndex, 287);
        if (!page || selected < 0) return;
        for (UINT i = 0; i < page->displayCount; ++i) {
            if (page->displays[i].identity != identities[selected]) continue;
            page->displayIndex = i;
            RefreshDisplayOptions(page->perMonitor, page->displays, page->displayCount);
            break;
        }
        return;
    }
    const UINT64 identity = page->displays[page->displayIndex].identity;
    const UINT active = DisplaySelection(page->displayIndex);
    const wchar_t* options[kLibraryCapacity + 1] = {L"Use the default video"};
    wchar_t labels[kLibraryCapacity][128]{};
    UINT slots[kLibraryCapacity + 1] = {kLibraryCapacity};
    UINT used = 1, current = 0;
    for (UINT slot = 0; slot < kLibraryCapacity; ++slot) {
        const wchar_t* path = LibraryVideo(slot);
        if (!path) continue;
        lstrcpynW(labels[slot], FileName(path), ARRAYSIZE(labels[slot]));
        if (slot == active) current = used;
        slots[used] = slot;
        options[used++] = labels[slot];
    }
    const int selected = Choice(id, options, used, current, 287);
    if (!page || selected < 0 || static_cast<UINT>(selected) == current) return;
    for (UINT i = 0; i < page->displayCount; ++i) {
        if (page->displays[i].identity == identity) { Command(UiCommand::MonitorVideoChanged, MAKELPARAM(i, slots[selected])); break; }
    }
}

void Click(UINT id) {
    if (id >= IDC_FPS_FIRST && id < IDC_FPS_FIRST + ARRAYSIZE(kFrameRates)) {
        Command(UiCommand::FpsChanged, id - IDC_FPS_FIRST);
    } else if (id >= IDC_PROFILE_FIRST && id < IDC_PROFILE_FIRST + ARRAYSIZE(kProfileNames)) {
        Command(UiCommand::ProfileChanged, id - IDC_PROFILE_FIRST);
    } else if (id >= IDC_ENGINE_AUTO && id <= IDC_ENGINE_GPU) {
        if (IsWindowEnabled(GetDlgItem(page->window, id))) Command(UiCommand::EngineChanged, id - IDC_ENGINE_AUTO);
    } else if (id >= IDC_LIBRARY_FIRST && id < IDC_LIBRARY_FIRST + kTiles) {
        const UINT slot = page->slots[id - IDC_LIBRARY_FIRST];
        if (GetKeyState(VK_CONTROL) < 0) SelectLibrarySlot(slot);
        else Command(UiCommand::SelectLibraryVideo, slot);
    } else {
        switch (id) {
        case IDC_CHANGE_VIDEO: case IDC_LIBRARY_ADD: BrowseVideo(); break;
        case IDC_CLEAR_VIDEO: Command(UiCommand::ClearVideo); break;
        case IDC_LIBRARY_REMOVE:
            if (IsWindowEnabled(GetDlgItem(page->window, IDC_LIBRARY_REMOVE)) && page->selectedSlot < kLibraryCapacity)
                Command(UiCommand::RemoveLibraryVideo, page->selectedSlot);
            break;
        case IDC_LIBRARY_PREV: if (page->page) { --page->page; RefreshLibrary(false); } break;
        case IDC_LIBRARY_NEXT:
            if ((page->page + 1) * kTiles < page->libraryCount) { ++page->page; RefreshLibrary(false); }
            break;
        case IDC_MUTE:
            if (page->audio) Command(UiCommand::MuteChanged, !FindItem(IDC_MUTE)->selected);
            break;
        case IDC_AUTOSTART: Command(UiCommand::StartWithWindowsChanged, !FindItem(IDC_AUTOSTART)->selected); break;
        case IDC_REMOVE_REGISTRY: Command(UiCommand::RemoveRegistry); break;
        case IDC_MONITOR_MODE: case IDC_MONITOR_DISPLAY: case IDC_MONITOR_VIDEO: ChooseDisplay(id); break;
        case IDC_FIT: {
            const int selected = Choice(id, kFitNames, ARRAYSIZE(kFitNames), page->fit);
            if (selected >= 0 && page) Command(UiCommand::FitChanged, selected);
            break;
        }
        case IDC_RESOLUTION: {
            const int selected = Choice(id, kResolutionNames, ARRAYSIZE(kResolutionNames), page->resolution);
            if (selected >= 0 && page) Command(UiCommand::ResolutionChanged, selected);
            break;
        }
        case IDC_RULE_BATTERY: case IDC_RULE_SAVER: {
            const bool battery = id == IDC_RULE_BATTERY;
            const UINT current = static_cast<UINT>(battery ? page->power.onBattery : page->power.onSaver);
            const int selected = Choice(id, kBatteryNames, ARRAYSIZE(kBatteryNames), current);
            if (selected >= 0 && page) {
                PowerOptions options = page->power;
                (battery ? options.onBattery : options.onSaver) = static_cast<BatteryAction>(selected);
                ApplyPower(options);
            }
            break;
        }
        default:
            if (id >= IDC_RULE_COVER && id <= IDC_RULE_IDLE) {
                constexpr UINT rules[] = {PauseCovered, PauseGaming, PauseListed, PauseLocked, PauseDisplayOff, PauseRemote, PauseDeepIdle};
                PowerOptions options = page->power;
                options.rules ^= rules[id - IDC_RULE_COVER];
                ApplyPower(options);
            }
            break;
        }
    }
}

INT_PTR CALLBACK SettingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_INITDIALOG:
        page->window = window;
        page->dpi = Dpi(window);
        page->background = CreateSolidBrush(Theme::Background);
        page->card = CreateSolidBrush(Theme::Card);
        page->field = CreateSolidBrush(Theme::Border);
        if (!page->background || !page->card || !page->field || !CreateControls(window)) { DestroyWindow(window); return FALSE; }
        LoadFonts();
        ApplyBackdrop(window);
        SizeWindow(nullptr);
        AttachWallpaperDrop(window, page->controller);
        return TRUE;
    case WM_PAINT: PaintPage(window); return TRUE;
    case WM_ERASEBKGND: return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        SetBkColor(reinterpret_cast<HDC>(wParam), Theme::Border);
        SetTextColor(reinterpret_cast<HDC>(wParam), Theme::Text);
        return reinterpret_cast<INT_PTR>(page->field);
    case WM_DRAWITEM: {
        auto& draw = *reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (draw.CtlType == ODT_MENU) {
            Fill(draw.hDC, draw.rcItem, draw.itemState & ODS_SELECTED ? Theme::Border : Theme::Card);
            RECT rect = draw.rcItem;
            rect.left += Px(20);
            rect.right -= Px(8);
            if (draw.itemState & ODS_CHECKED) {
                const RECT marker{draw.rcItem.left + Px(6), rect.top, rect.left, rect.bottom};
                Text(draw.hDC, marker, L"\u2022", page->secondaryFont, Theme::Teal);
            }
            Text(draw.hDC, rect, reinterpret_cast<const wchar_t*>(draw.itemData), page->secondaryFont, Theme::Text);
        } else {
            const UINT index = static_cast<UINT>(GetWindowLongPtrW(draw.hwndItem, GWLP_USERDATA));
            if (index < ARRAYSIZE(kControls)) DrawControl(draw.hDC, draw.rcItem, index);
        }
        return TRUE;
    }
    case WM_MEASUREITEM: {
        auto& measure = *reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (measure.CtlType != ODT_MENU) break;
        measure.itemWidth = Px(page->menuWidth);
        measure.itemHeight = Px(26);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDCANCEL) { SendMessageW(window, WM_CLOSE, 0, 0); return TRUE; }
        if (LOWORD(wParam) == IDC_RULE_APPS && HIWORD(wParam) == EN_KILLFOCUS) { CommitAppList(); return TRUE; }
        if (HIWORD(wParam) == BN_CLICKED && lParam) { Click(LOWORD(wParam)); return TRUE; }
        break;
    case WM_CLOSE:
        CommitAppList();
        DestroyWindow(window);
        return TRUE;
    case WM_DROPFILES:
        AcceptWallpaperDrop(page->controller, reinterpret_cast<HDROP>(wParam));
        DragFinish(reinterpret_cast<HDROP>(wParam));
        return TRUE;
    case WM_DPICHANGED:
        CloseTooltip();
        page->dpi = HIWORD(wParam);
        LoadFonts();
        SizeWindow(reinterpret_cast<const RECT*>(lParam));
        return TRUE;
    case WM_DISPLAYCHANGE: {
        RECT bounds{};
        if (GetWindowRect(window, &bounds)) SizeWindow(&bounds);
        return TRUE;
    }
    case WM_VSCROLL: {
        SCROLLINFO scroll{sizeof(scroll), SIF_TRACKPOS};
        GetScrollInfo(window, SB_VERT, &scroll);
        const int old = page->scroll;
        switch (LOWORD(wParam)) {
        case SB_LINEUP: Scroll(old - Px(28)); break;
        case SB_LINEDOWN: Scroll(old + Px(28)); break;
        case SB_PAGEUP: case SB_PAGEDOWN: {
            RECT client{};
            GetClientRect(window, &client);
            Scroll(old + (LOWORD(wParam) == SB_PAGEUP ? -client.bottom : client.bottom));
            break;
        }
        case SB_THUMBTRACK: case SB_THUMBPOSITION: Scroll(scroll.nTrackPos); break;
        case SB_TOP: Scroll(0); break;
        case SB_BOTTOM: Scroll(ContentHeight()); break;
        }
        return TRUE;
    }
    case WM_MOUSEWHEEL:
        if (GetWindowLongPtrW(window, GWL_STYLE) & WS_VSCROLL)
            Scroll(page->scroll - MulDiv(GET_WHEEL_DELTA_WPARAM(wParam), Px(56), WHEEL_DELTA));
        return TRUE;
    case WM_MOUSEMOVE:
    case WM_MOUSEHOVER: {
        const HWND gpu = GetDlgItem(window, IDC_ENGINE_GPU);
        RECT box{};
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(window, &point);
        if (gpu && !IsWindowEnabled(gpu) && GetWindowRect(gpu, &box) && PtInRect(&box, point)) {
            if (message == WM_MOUSEHOVER) Tooltip(gpu, L"An approved integrated GPU must drive all monitors of an active video.");
            else if (!page->tooltip) {
                TRACKMOUSEEVENT track{sizeof(track), TME_HOVER | TME_LEAVE, window, HOVER_DEFAULT};
                TrackMouseEvent(&track);
            }
        } else CloseTooltip();
        return TRUE;
    }
    case WM_MOUSELEAVE: CloseTooltip(); return TRUE;
    case WM_TIMER:
        if (wParam == kHoverTimer) {
            const ULONGLONG now = GetTickCount64();
            bool active = false;
            for (auto& item : page->items) {
                if (!item.hoverAt) continue;
                if (now - item.hoverAt >= Theme::HoverMilliseconds) item.hoverAt = 0;
                else active = true;
                InvalidateRect(item.window, nullptr, FALSE);
            }
            if (!active) { KillTimer(window, kHoverTimer); page->animation = false; }
            return TRUE;
        }
        break;
    case WM_DESTROY:
        page->closing = true;
        DetachWallpaperDrop(window);
        CloseTooltip();
        ClearImages();
        discardBatch = previewBatch != nullptr;
        CancelPreviewBatch(previewBatch);
        if (page->animation) KillTimer(window, kHoverTimer);
        return TRUE;
    case WM_NCDESTROY:
        if (page->background) DeleteObject(page->background);
        if (page->card) DeleteObject(page->card);
        if (page->field) DeleteObject(page->field);
        if (page->body) DeleteObject(page->body);
        if (page->secondaryFont) DeleteObject(page->secondaryFont);
        if (page->heading) DeleteObject(page->heading);
        if (page->displayFont) DeleteObject(page->displayFont);
        delete page;
        page = nullptr;
        break;
    }
    return FALSE;
}

} // namespace

bool OpenSettings(HINSTANCE instance, HWND controller, HICON smallIcon, HICON largeIcon,
                  const Settings& settings, const wchar_t* status, const wchar_t* warning) {
    if (!page) {
        WNDCLASSW volume{};
        volume.hInstance = instance;
        volume.lpfnWndProc = DefWindowProcW;
        volume.lpszClassName = kVolumeClass;
        if (!RegisterClassW(&volume) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        page = new (std::nothrow) Page{};
        if (!page) return false;
        page->controller = controller;
        page->brandIcon = largeIcon ? largeIcon : smallIcon;
        const HWND window = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_SETTINGS), controller, SettingsProc, 0);
        if (!window || !page) {
            delete page;
            page = nullptr;
            MessageBoxW(controller, L"Motile could not open its settings window.", L"Motile", MB_OK | MB_ICONWARNING);
            return false;
        }
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(largeIcon));
    }
    RefreshSettings(settings, status, warning);
    ShowWindow(page->window, IsIconic(page->window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(page->window);
    return true;
}

void RefreshSettings(const Settings& settings, const wchar_t* status, const wchar_t* warning) {
    if (!page || page->closing) return;
    page->opening = !settings.perMonitor && wcscmp(status, L"Opening video") == 0;
    if (!page->editorReady || wcscmp(page->power.apps, settings.power.apps)) SetText(IDC_RULE_APPS, settings.power.apps);
    page->editorReady = true;
    page->power = settings.power;
    const bool newVideo = wcscmp(page->activePath, settings.videoPath) != 0;
    if (newVideo) wcscpy_s(page->activePath, settings.videoPath);
    page->activeSlot = FindLibraryVideo(settings.videoPath);
    RefreshLibrary(newVideo);
    SetText(IDC_STATUS, status);
    SetText(IDC_NOTICE, warning);
    SetText(IDC_VIDEO_NAME, settings.videoPath[0] ? FileName(settings.videoPath) : L"Choose an MP4 wallpaper");
    EnableWindow(GetDlgItem(page->window, IDC_CLEAR_VIDEO), settings.videoPath[0] != L'\0');
    page->fit = static_cast<UINT>(settings.fit);
    SetText(IDC_FIT, kFitNames[page->fit]);
    for (UINT i = 0; i < ARRAYSIZE(kResolutions); ++i) if (kResolutions[i] == settings.resolution) page->resolution = i;
    SetText(IDC_RESOLUTION, kResolutionNames[page->resolution]);
    for (UINT i = 0; i < ARRAYSIZE(kFrameRates); ++i) Select(IDC_FPS_FIRST + i, settings.fps == kFrameRates[i]);
    for (UINT i = 0; i < ARRAYSIZE(kProfileNames); ++i) Select(IDC_PROFILE_FIRST + i, static_cast<UINT>(settings.profile) == i);
    for (UINT i = 0; i <= IDC_ENGINE_GPU - IDC_ENGINE_AUTO; ++i) Select(IDC_ENGINE_AUTO + i, static_cast<UINT>(settings.engine) == i);
    Select(IDC_MUTE, settings.muted);
    Select(IDC_AUTOSTART, StartsWithWindows());
    constexpr UINT bits[] = {PauseCovered, PauseGaming, PauseListed, PauseLocked, PauseDisplayOff, PauseRemote, PauseDeepIdle};
    for (UINT i = 0; i < ARRAYSIZE(bits); ++i) Select(IDC_RULE_COVER + i, (settings.power.rules & bits[i]) != 0);
    SetText(IDC_RULE_BATTERY, kBatteryNames[static_cast<UINT>(settings.power.onBattery)]);
    SetText(IDC_RULE_SAVER, kBatteryNames[static_cast<UINT>(settings.power.onSaver)]);
    if (settings.volume != page->volume) {
        page->volume = settings.volume;
        InvalidateRect(GetDlgItem(page->window, IDC_VOLUME), nullptr, FALSE);
    }
    wchar_t volume[16];
    swprintf_s(volume, L"%u%%", settings.volume);
    SetText(IDC_VOLUME_VALUE, volume);
    LaunchPreviews();
}

void RefreshDisplayOptions(bool perMonitor, const DisplayOutput* outputs, UINT count) {
    if (!page || page->closing || count > kMaxDisplays) return;
    const bool resized = (page->displayCount > 1) != (count > 1);
    const bool modeChanged = page->perMonitor != perMonitor;
    const UINT64 selected = page->displayIndex < page->displayCount ? page->displays[page->displayIndex].identity : 0;
    if (count && outputs != page->displays) memcpy(page->displays, outputs, count * sizeof(outputs[0]));
    page->displayCount = count;
    page->perMonitor = perMonitor;
    page->displayIndex = 0;
    for (UINT i = 0; i < count; ++i) if (page->displays[i].identity == selected) { page->displayIndex = i; break; }
    for (int id = IDC_MONITOR_MODE; id <= IDC_MONITOR_VIDEO; ++id) {
        const HWND control = GetDlgItem(page->window, id);
        const bool visible = count > 1;
        if (!visible && GetFocus() == control) SetFocus(GetDlgItem(page->window, IDC_AUTOSTART));
        ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE);
        EnableWindow(control, visible && (id == IDC_MONITOR_MODE || perMonitor));
    }
    if (count > 1) {
        SetText(IDC_MONITOR_MODE, perMonitor ? L"Different video per monitor" : L"Same video on all monitors");
        wchar_t name[160];
        DisplayName(page->displayIndex, name);
        SetText(IDC_MONITOR_DISPLAY, name);
        const wchar_t* video = LibraryVideo(DisplaySelection(page->displayIndex));
        SetText(IDC_MONITOR_VIDEO, video ? FileName(video) : L"Use the default video");
    }
    if (resized) {
        RECT bounds{};
        if (GetWindowRect(page->window, &bounds)) SizeWindow(&bounds);
    } else if (modeChanged) InvalidateRect(page->window, nullptr, FALSE);
}

void RefreshVideoDetails(UINT width, UINT height, UINT fps, const wchar_t* engine, bool audio,
                         bool integratedAvailable, UINT effectiveFps, Resolution effectiveResolution, bool deepIdle) {
    if (!page) return;
    wchar_t details[192]{};
    if (width && height) swprintf_s(details, L"%u \u00d7 %u  \u00b7  %u fps", width, height, fps);
    SetText(IDC_VIDEO_DETAILS, details);
    if (deepIdle) swprintf_s(details, L"%ls \u00b7 Deep idle", engine);
    else if (effectiveFps && effectiveResolution != Resolution::Auto)
        swprintf_s(details, L"%ls \u00b7 %u fps cap \u00b7 %u%%", engine, effectiveFps, static_cast<UINT>(effectiveResolution));
    else wcscpy_s(details, engine);
    SetText(IDC_ACTIVE_ENGINE, details);
    page->audio = audio;
    EnableWindow(GetDlgItem(page->window, IDC_MUTE), audio);
    EnableWindow(GetDlgItem(page->window, IDC_VOLUME), audio);
    EnableWindow(GetDlgItem(page->window, IDC_ENGINE_GPU), integratedAvailable);
    if (!audio) SetText(IDC_VOLUME_VALUE, L"Video only");
    InvalidateRect(GetDlgItem(page->window, IDC_VOLUME), nullptr, FALSE);
}

void HandlePreviewReady() {
    if (!FinishPreviewBatch(previewBatch, page && !page->closing && !discardBatch ? page->previews : nullptr)) return;
    if (!page || page->closing) return;
    for (UINT i = 0; i < kTiles; ++i) InvalidateRect(GetDlgItem(page->window, IDC_LIBRARY_FIRST + i), nullptr, FALSE);
    RECT preview = Box(28, 58, 128, 72);
    InvalidateRect(page->window, &preview, FALSE);
    LaunchPreviews();
}
void CloseSettings() {
    if (page && IsWindow(page->window)) DestroyWindow(page->window);
    ClosePreviewBatch(previewBatch);
}
bool HandleSettingsMessage(MSG& message) {
    if (!page || page->closing) return false;
    if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN &&
        message.hwnd == GetDlgItem(page->window, IDC_RULE_APPS)) { CommitAppList(); return true; }
    return IsDialogMessageW(page->window, &message) != FALSE;
}
const wchar_t* ChosenVideoPath() { return chosenVideo; }
const PowerOptions* ChosenPowerOptions() { return chosenPower; }

bool AcceptWallpaperDrop(HWND controller, HDROP files) {
    const UINT count = DragQueryFileW(files, 0xFFFFFFFF, nullptr, 0);
    bool any = false;
    bool validFile = false;
    auto* path = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, kVideoPathChars * sizeof(wchar_t)));
    if (!path) return false;
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(files, i, nullptr, 0);
        if (!length || length >= kVideoPathChars - 1 || DragQueryFileW(files, i, path, kVideoPathChars) != length ||
            !IsLocalMp4Path(path)) continue;
        const DWORD attributes = GetFileAttributesW(path);
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE |
            FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))) continue;
        validFile = true;
        if (SubmitPath(controller, any ? UiCommand::AddLibraryVideo : UiCommand::ChangeVideo, path)) any = true;
    }
    HeapFree(GetProcessHeap(), 0, path);
    if (!validFile && page) SetText(IDC_NOTICE, L"Drop an MP4 from a local drive.");
    return any;
}
