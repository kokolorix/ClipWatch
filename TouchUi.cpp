/**
 * @file TouchUi.cpp
 * @brief Shared pieces of the touch surfaces, see TouchUi.h.
 */

#include "pch.h"
#include "TouchUi.h"
#include <windowsx.h>
#include <algorithm>
#include <cwchar>

namespace TouchUi
{
    int Scale(int value, UINT dpi) noexcept
    {
        return MulDiv(value, static_cast<int>(dpi != 0 ? dpi : 96), 96);
    }

    HFONT CreateTextFont(UINT dpi, int pixels96, int weight)
    {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        LOGFONTW description{};
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi))
        {
            description = metrics.lfMessageFont;
        }
        else
        {
            wcscpy_s(description.lfFaceName, L"Segoe UI");
            description.lfCharSet = DEFAULT_CHARSET;
        }
        description.lfHeight = -Scale(pixels96, dpi);
        description.lfWidth = 0;
        description.lfWeight = weight;
        description.lfQuality = CLEARTYPE_QUALITY;
        return CreateFontIndirectW(&description);
    }

    HFONT CreateIconFont(UINT dpi, int pixels96)
    {
        static constexpr const wchar_t* kFaces[] = { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" };
        HDC dc = CreateCompatibleDC(nullptr);
        if (dc == nullptr)
        {
            return nullptr;
        }
        // Font mapping silently substitutes missing fonts, so check the name.
        HFONT font = nullptr;
        for (const wchar_t* face : kFaces)
        {
            LOGFONTW description{};
            description.lfHeight = -Scale(pixels96, dpi);
            description.lfCharSet = DEFAULT_CHARSET;
            description.lfQuality = ANTIALIASED_QUALITY;
            wcscpy_s(description.lfFaceName, face);

            HFONT candidate = CreateFontIndirectW(&description);
            HGDIOBJ previous = SelectObject(dc, candidate);
            wchar_t actual[LF_FACESIZE]{};
            GetTextFaceW(dc, LF_FACESIZE, actual);
            SelectObject(dc, previous);
            if (_wcsicmp(actual, face) == 0)
            {
                font = candidate;
                break;
            }
            DeleteObject(candidate);
        }
        DeleteDC(dc);
        return font;
    }

    MenuText SplitMenuText(std::wstring_view text)
    {
        MenuText result;
        const std::size_t tab = text.find(L'\t');
        const std::wstring_view label = text.substr(0, tab);
        if (tab != std::wstring_view::npos)
        {
            result.shortcut.assign(text.substr(tab + 1));
        }
        result.label.reserve(label.size());
        for (std::size_t i = 0; i < label.size(); ++i)
        {
            if (label[i] == L'&')
            {
                // "&&" is a literal ampersand; a single one marks the access key.
                if (i + 1 < label.size() && label[i + 1] == L'&')
                {
                    result.label += L'&';
                    ++i;
                }
                continue;
            }
            result.label += label[i];
        }
        return result;
    }

    namespace
    {
        MenuText ReadText(HMENU menu, UINT item, BOOL byPosition)
        {
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_STRING;
            if (!GetMenuItemInfoW(menu, item, byPosition, &info) || info.cch == 0)
            {
                return {};
            }
            std::wstring text(info.cch + 1, L'\0');
            info.dwTypeData = text.data();
            info.cch = static_cast<UINT>(text.size());
            if (!GetMenuItemInfoW(menu, item, byPosition, &info))
            {
                return {};
            }
            text.resize(info.cch);
            return SplitMenuText(text);
        }
    }

    MenuText ReadMenuText(HMENU menu, UINT position)
    {
        return ReadText(menu, position, TRUE);
    }

    MenuText ReadMenuTextByCommand(HMENU menu, UINT command)
    {
        return ReadText(menu, command, FALSE);
    }

    HMENU FindSubMenuWith(HMENU menu, UINT command) noexcept
    {
        if (menu == nullptr)
        {
            return nullptr;
        }
        const int count = GetMenuItemCount(menu);
        for (int i = 0; i < count; ++i)
        {
            if (HMENU sub = GetSubMenu(menu, i))
            {
                if (HMENU found = FindSubMenuWith(sub, command))
                {
                    return found;
                }
            }
            else if (GetMenuItemID(menu, i) == command)
            {
                return menu;
            }
        }
        return nullptr;
    }

    bool IsChecked(HMENU menu, UINT command) noexcept
    {
        const UINT state = menu != nullptr ? GetMenuState(menu, command, MF_BYCOMMAND) : static_cast<UINT>(-1);
        return state != static_cast<UINT>(-1) && (state & MF_CHECKED) != 0;
    }

    bool IsEnabled(HMENU menu, UINT command) noexcept
    {
        const UINT state = menu != nullptr ? GetMenuState(menu, command, MF_BYCOMMAND) : static_cast<UINT>(-1);
        return state != static_cast<UINT>(-1) && (state & (MF_GRAYED | MF_DISABLED)) == 0;
    }

    COLORREF Blend(COLORREF base, COLORREF over, int percent) noexcept
    {
        percent = std::clamp(percent, 0, 100);
        auto mix = [percent](int a, int b) { return static_cast<BYTE>((a * (100 - percent) + b * percent) / 100); };
        return RGB(mix(GetRValue(base), GetRValue(over)), mix(GetGValue(base), GetGValue(over)),
                   mix(GetBValue(base), GetBValue(over)));
    }

    void FillRounded(HDC hdc, const RECT& rect, int radius, COLORREF colour)
    {
        HBRUSH brush = CreateSolidBrush(colour);
        HGDIOBJ previousBrush = SelectObject(hdc, brush);
        HGDIOBJ previousPen = SelectObject(hdc, GetStockObject(NULL_PEN));
        // Without a pen RoundRect leaves out the right and bottom edge.
        RoundRect(hdc, rect.left, rect.top, rect.right + 1, rect.bottom + 1, 2 * radius, 2 * radius);
        SelectObject(hdc, previousPen);
        SelectObject(hdc, previousBrush);
        DeleteObject(brush);
    }

    void FrameRounded(HDC hdc, const RECT& rect, int radius, COLORREF colour)
    {
        HPEN pen = CreatePen(PS_SOLID, 1, colour);
        HGDIOBJ previousPen = SelectObject(hdc, pen);
        HGDIOBJ previousBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        RoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, 2 * radius, 2 * radius);
        SelectObject(hdc, previousBrush);
        SelectObject(hdc, previousPen);
        DeleteObject(pen);
    }

    void DrawGlyph(HDC hdc, HFONT iconFont, wchar_t glyph, const RECT& rect, COLORREF colour)
    {
        if (iconFont == nullptr || glyph == 0)
        {
            return;
        }
        HGDIOBJ previous = SelectObject(hdc, iconFont);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, colour);
        RECT area = rect;
        DrawTextW(hdc, &glyph, 1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, previous);
    }

    void DrawToggle(HDC hdc, const RECT& rect, bool on, bool enabled, COLORREF back)
    {
        const Palette& colours = Theme::Colors();
        const int height = rect.bottom - rect.top;
        const int radius = height / 2;
        const COLORREF accent = enabled ? colours.accent : colours.grayText;
        const COLORREF line = enabled ? colours.faceText : colours.grayText;

        if (on)
        {
            FillRounded(hdc, rect, radius, accent);
        }
        else
        {
            FillRounded(hdc, rect, radius, line);
            RECT inner = rect;
            InflateRect(&inner, -1, -1);
            FillRounded(hdc, inner, radius - 1, back);
        }

        // The knob: right and in the background colour while on, left and in the line colour while off.
        const int knob = std::max(2, height - 2 * std::max(3, height / 4));
        const int margin = (height - knob) / 2;
        RECT dot{};
        dot.top = rect.top + margin;
        dot.bottom = dot.top + knob;
        dot.left = on ? rect.right - margin - knob : rect.left + margin;
        dot.right = dot.left + knob;
        FillRounded(hdc, dot, knob / 2, on ? back : line);
    }

    void DrawRadio(HDC hdc, const RECT& rect, bool on, bool enabled, COLORREF back)
    {
        const Palette& colours = Theme::Colors();
        const int size = std::min(rect.right - rect.left, rect.bottom - rect.top);
        RECT circle{ rect.left, rect.top, rect.left + size, rect.top + size };
        const COLORREF accent = enabled ? colours.accent : colours.grayText;
        const COLORREF line = enabled ? colours.faceText : colours.grayText;
        if (on)
        {
            // A ring in the accent colour around a dot in the background colour, as in Windows 11.
            FillRounded(hdc, circle, size / 2, accent);
            RECT dot = circle;
            InflateRect(&dot, -size / 4, -size / 4);
            FillRounded(hdc, dot, (dot.right - dot.left) / 2, back);
        }
        else
        {
            FillRounded(hdc, circle, size / 2, line);
            RECT inner = circle;
            InflateRect(&inner, -1, -1);
            FillRounded(hdc, inner, (inner.right - inner.left) / 2, back);
        }
    }

    bool IsTouchPointer(WPARAM wParam) noexcept
    {
        POINTER_INPUT_TYPE type = PT_POINTER;
        return GetPointerType(GET_POINTERID_WPARAM(wParam), &type) && type == PT_TOUCH;
    }

    POINT PointerClientPoint(HWND hwnd, LPARAM lParam) noexcept
    {
        POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };  // screen coordinates
        ScreenToClient(hwnd, &point);
        return point;
    }

    void DragScroll::Begin(POINT point, int offset) noexcept
    {
        m_active = true;
        m_scrolling = false;
        m_start = point;
        m_startOffset = offset;
    }

    bool DragScroll::Move(POINT point, int slop, int& offset) noexcept
    {
        if (!m_active)
        {
            return false;
        }
        if (!m_scrolling && std::abs(point.y - m_start.y) <= slop && std::abs(point.x - m_start.x) <= slop)
        {
            return false;
        }
        m_scrolling = true;
        offset = m_startOffset - (point.y - m_start.y);  // the content follows the finger
        return true;
    }

    bool DragScroll::End() noexcept
    {
        const bool tap = m_active && !m_scrolling;
        m_active = false;
        m_scrolling = false;
        return tap;
    }
}
