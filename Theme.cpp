/**
 * @file Theme.cpp
 * @brief Implementation of the light and dark appearance.
 */

#include "pch.h"
#include "Theme.h"
#include "Log.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>

#pragma comment(lib, "Dwmapi.lib")
#pragma comment(lib, "UxTheme.lib")

namespace
{
    // --- State ---------------------------------------------------------------

    ThemeMode         s_mode = ThemeMode::System;
    std::atomic<bool> s_dark{ false };
    bool              s_highContrast = false;
    Palette           s_palette{};

    // --- Undocumented uxtheme exports ------------------------------------------

    /// Values of SetPreferredAppMode (Windows 10 1903 and later).
    enum class AppMode : int
    {
        Default = 0,
        AllowDark = 1,
        ForceDark = 2,
        ForceLight = 3,
    };

    using SetPreferredAppModeFn = AppMode(WINAPI*)(AppMode);
    using AllowDarkModeForAppFn = BOOL(WINAPI*)(BOOL);  // ordinal 135 on 1809
    using AllowDarkModeForWindowFn = BOOL(WINAPI*)(HWND, BOOL);
    using FlushMenuThemesFn = void(WINAPI*)();
    using RefreshImmersiveColorPolicyStateFn = void(WINAPI*)();

    /// @brief The uxtheme functions, resolved once; null where unavailable.
    struct DarkModeApi
    {
        SetPreferredAppModeFn              setPreferredAppMode = nullptr;
        AllowDarkModeForAppFn              allowDarkModeForApp = nullptr;
        AllowDarkModeForWindowFn           allowDarkModeForWindow = nullptr;
        FlushMenuThemesFn                  flushMenuThemes = nullptr;
        RefreshImmersiveColorPolicyStateFn refreshColorPolicy = nullptr;
        DWORD                              build = 0;
    };

    /// @brief Windows build number, e.g. 22631; RtlGetVersion does not lie
    ///        like GetVersionEx without a manifest entry.
    DWORD WindowsBuild() noexcept
    {
        using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
        RTL_OSVERSIONINFOW info{};
        info.dwOSVersionInfoSize = sizeof(info);
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"))
        {
            if (auto get = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")))
            {
                if (get(&info) == 0)
                {
                    return info.dwBuildNumber;
                }
            }
        }
        return 0;
    }

    const DarkModeApi& Api()
    {
        static const DarkModeApi api = []
        {
            DarkModeApi result;
            result.build = WindowsBuild();
            // The ordinals exist since 1809 (17763); their meaning is only
            // known for these builds, so older ones get nothing.
            if (result.build < 17763)
            {
                return result;
            }
            HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (uxtheme == nullptr)
            {
                return result;
            }
            auto ordinal = [uxtheme](WORD number) { return GetProcAddress(uxtheme, MAKEINTRESOURCEA(number)); };
            if (result.build >= 18362)
            {
                result.setPreferredAppMode = reinterpret_cast<SetPreferredAppModeFn>(ordinal(135));
            }
            else
            {
                result.allowDarkModeForApp = reinterpret_cast<AllowDarkModeForAppFn>(ordinal(135));
            }
            result.allowDarkModeForWindow = reinterpret_cast<AllowDarkModeForWindowFn>(ordinal(133));
            result.flushMenuThemes = reinterpret_cast<FlushMenuThemesFn>(ordinal(136));
            result.refreshColorPolicy = reinterpret_cast<RefreshImmersiveColorPolicyStateFn>(ordinal(104));
            return result;
        }();
        return api;
    }

    /// @brief Makes popup menus (and the system menu) follow the appearance.
    void ApplyAppMode(bool dark)
    {
        const DarkModeApi& api = Api();
        if (api.setPreferredAppMode != nullptr)
        {
            api.setPreferredAppMode(dark ? AppMode::ForceDark : AppMode::ForceLight);
        }
        else if (api.allowDarkModeForApp != nullptr)
        {
            api.allowDarkModeForApp(dark ? TRUE : FALSE);
        }
        if (api.refreshColorPolicy != nullptr)
        {
            api.refreshColorPolicy();
        }
        if (api.flushMenuThemes != nullptr)
        {
            api.flushMenuThemes();
        }
    }

    void AllowDarkModeForWindow(HWND hwnd, bool dark)
    {
        if (const auto allow = Api().allowDarkModeForWindow)
        {
            allow(hwnd, dark ? TRUE : FALSE);
        }
    }

    // --- Windows settings --------------------------------------------------------

    /// @brief "Choose your app mode: Dark" in the Windows settings.
    bool SystemUsesDarkApps() noexcept
    {
        DWORD value = 1;
        DWORD size = sizeof(value);
        return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
               value == 0;
    }

    bool HighContrastOn() noexcept
    {
        HIGHCONTRASTW contrast{};
        contrast.cbSize = sizeof(contrast);
        return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
               (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }

    // --- Palettes ----------------------------------------------------------------

    /// @brief The system colours, with the code view colours ClipWatch always had.
    Palette LightPalette()
    {
        Palette p{};
        p.window                = GetSysColor(COLOR_WINDOW);
        p.text                  = GetSysColor(COLOR_WINDOWTEXT);
        p.grayText              = GetSysColor(COLOR_GRAYTEXT);
        p.shadow                = GetSysColor(COLOR_3DSHADOW);
        p.selection             = GetSysColor(COLOR_HIGHLIGHT);
        p.selectionText         = GetSysColor(COLOR_HIGHLIGHTTEXT);
        p.inactiveSelection     = GetSysColor(COLOR_BTNFACE);
        p.inactiveSelectionText = GetSysColor(COLOR_BTNTEXT);
        p.infoBack              = GetSysColor(COLOR_INFOBK);
        p.infoText              = GetSysColor(COLOR_INFOTEXT);
        p.error                 = RGB(192, 0, 0);
        p.accent                = RGB(0, 51, 153);

        p.face                  = GetSysColor(COLOR_BTNFACE);
        p.faceText              = GetSysColor(COLOR_BTNTEXT);
        p.faceHot               = GetSysColor(COLOR_HOTLIGHT);
        p.facePressed           = GetSysColor(COLOR_3DLIGHT);
        p.faceChecked           = GetSysColor(COLOR_3DLIGHT);

        p.marginBack            = RGB(245, 245, 245);
        p.lineNumber            = RGB(128, 128, 128);
        p.foldFore              = RGB(255, 255, 255);
        p.foldBack              = RGB(128, 128, 128);
        p.caretLine             = RGB(232, 242, 254);
        p.codeInactiveSelection = RGB(200, 200, 200);
        p.viewBack              = RGB(208, 224, 248);
        p.braceLight            = RGB(200, 230, 200);
        p.braceBad              = RGB(220, 0, 0);
        p.findMatch             = RGB(255, 150, 0);
        p.wordMatch             = RGB(0, 160, 0);
        p.symbol                = RGB(43, 145, 175);
        p.indentGuide           = RGB(205, 205, 205);
        return p;
    }

    /// @brief High contrast: the system colours everywhere, also in the code view.
    Palette HighContrastPalette()
    {
        Palette p = LightPalette();
        p.error                 = GetSysColor(COLOR_HOTLIGHT);
        p.accent                = GetSysColor(COLOR_HOTLIGHT);
        p.marginBack            = GetSysColor(COLOR_BTNFACE);
        p.lineNumber            = GetSysColor(COLOR_BTNTEXT);
        p.foldFore              = GetSysColor(COLOR_BTNFACE);
        p.foldBack              = GetSysColor(COLOR_BTNTEXT);
        p.caretLine             = GetSysColor(COLOR_WINDOW);
        p.codeInactiveSelection = GetSysColor(COLOR_BTNFACE);
        p.viewBack              = GetSysColor(COLOR_HIGHLIGHT);
        p.braceLight            = GetSysColor(COLOR_HIGHLIGHT);
        p.braceBad              = GetSysColor(COLOR_HOTLIGHT);
        p.symbol                = GetSysColor(COLOR_GRAYTEXT);
        p.indentGuide           = GetSysColor(COLOR_GRAYTEXT);
        return p;
    }

    /// @brief Dark colours in the spirit of Visual Studio and VS Code.
    Palette DarkPalette()
    {
        Palette p{};
        p.window                = RGB(30, 30, 30);
        p.text                  = RGB(212, 212, 212);
        p.grayText              = RGB(140, 140, 140);
        p.shadow                = RGB(80, 80, 80);
        p.selection             = RGB(38, 79, 120);
        p.selectionText         = RGB(255, 255, 255);
        p.inactiveSelection     = RGB(58, 61, 65);
        p.inactiveSelectionText = RGB(212, 212, 212);
        p.infoBack              = RGB(64, 64, 64);
        p.infoText              = RGB(230, 230, 230);
        p.error                 = RGB(244, 112, 112);
        p.accent                = RGB(120, 175, 240);

        p.face                  = RGB(43, 43, 43);
        p.faceText              = RGB(230, 230, 230);
        p.faceHot               = RGB(62, 62, 64);
        p.facePressed           = RGB(80, 80, 84);
        p.faceChecked           = RGB(52, 72, 98);

        p.marginBack            = RGB(37, 37, 38);
        p.lineNumber            = RGB(133, 133, 133);
        p.foldFore              = RGB(37, 37, 38);
        p.foldBack              = RGB(133, 133, 133);
        p.caretLine             = RGB(42, 45, 52);
        p.codeInactiveSelection = RGB(58, 61, 65);
        p.viewBack              = RGB(55, 65, 85);
        p.braceLight            = RGB(30, 80, 50);
        p.braceBad              = RGB(244, 71, 71);
        p.findMatch             = RGB(255, 150, 0);
        p.wordMatch             = RGB(80, 200, 80);
        p.symbol                = RGB(80, 140, 160);
        p.indentGuide           = RGB(70, 70, 70);
        return p;
    }

    // --- Menu bar (undocumented "UAH" messages) ------------------------------------

    constexpr UINT WM_UAHDRAWMENU = 0x0091;
    constexpr UINT WM_UAHDRAWMENUITEM = 0x0092;

    struct UAHMENU
    {
        HMENU hmenu;
        HDC   hdc;
        DWORD dwFlags;
    };

    struct UAHMENUITEMMETRICS
    {
        union
        {
            struct { DWORD cx; DWORD cy; } rgsizeBar[2];
            struct { DWORD cx; DWORD cy; } rgsizePopup[4];
        };
    };

    struct UAHMENUPOPUPMETRICS
    {
        DWORD rgcx[4];
        DWORD fUpdateMaxWidths : 2;
    };

    struct UAHMENUITEM
    {
        int                 iPosition;
        UAHMENUITEMMETRICS  umim;
        UAHMENUPOPUPMETRICS umpm;
    };

    struct UAHDRAWMENUITEM
    {
        DRAWITEMSTRUCT dis;
        UAHMENU        um;
        UAHMENUITEM    umi;
    };

    /// @brief The menu bar in window coordinates.
    bool MenuBarRect(HWND hwnd, RECT& bar)
    {
        MENUBARINFO info{};
        info.cbSize = sizeof(info);
        RECT window{};
        if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &info) || !GetWindowRect(hwnd, &window))
        {
            return false;
        }
        bar = info.rcBar;
        OffsetRect(&bar, -window.left, -window.top);
        return true;
    }

    /// @brief Covers the one pixel light line Windows draws below the menu bar.
    void PaintMenuBarLine(HWND hwnd)
    {
        if (GetMenu(hwnd) == nullptr || IsIconic(hwnd))
        {
            return;
        }
        RECT client{};
        RECT window{};
        GetClientRect(hwnd, &client);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
        GetWindowRect(hwnd, &window);
        OffsetRect(&client, -window.left, -window.top);

        RECT line = client;
        line.bottom = line.top;
        line.top -= 1;
        if (HDC dc = GetWindowDC(hwnd))
        {
            FillRect(dc, &line, Theme::Brush(s_palette.face));
            ReleaseDC(hwnd, dc);
        }
    }

    void DrawMenuBarItem(HWND hwnd, const UAHDRAWMENUITEM& item)
    {
        wchar_t text[256]{};
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_STRING;
        info.dwTypeData = text;
        info.cch = ARRAYSIZE(text) - 1;
        GetMenuItemInfoW(item.um.hmenu, static_cast<UINT>(item.umi.iPosition), TRUE, &info);

        const UINT state = item.dis.itemState;
        COLORREF back = s_palette.face;
        if ((state & (ODS_SELECTED)) != 0)
        {
            back = s_palette.facePressed;
        }
        else if ((state & ODS_HOTLIGHT) != 0)
        {
            back = s_palette.faceHot;
        }
        const bool disabled = (state & (ODS_GRAYED | ODS_DISABLED | ODS_INACTIVE)) != 0;

        RECT area = item.dis.rcItem;
        FillRect(item.um.hdc, &area, Theme::Brush(back));

        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        HFONT font = nullptr;
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, GetDpiForWindow(hwnd)))
        {
            font = CreateFontIndirectW(&metrics.lfMenuFont);
        }
        HGDIOBJ previousFont = font != nullptr ? SelectObject(item.um.hdc, font) : nullptr;
        const int previousMode = SetBkMode(item.um.hdc, TRANSPARENT);
        const COLORREF previousColour =
            SetTextColor(item.um.hdc, disabled ? s_palette.grayText : s_palette.faceText);

        UINT format = DT_CENTER | DT_SINGLELINE | DT_VCENTER;
        if ((state & ODS_NOACCEL) != 0)
        {
            format |= DT_HIDEPREFIX;
        }
        DrawTextW(item.um.hdc, text, -1, &area, format);

        SetTextColor(item.um.hdc, previousColour);
        SetBkMode(item.um.hdc, previousMode);
        if (font != nullptr)
        {
            SelectObject(item.um.hdc, previousFont);
            DeleteObject(font);
        }
    }

    /**
     * @brief Paints a list view header dark.
     *
     * The "DarkMode_ItemsView" style is not applied reliably to headers, so
     * in dark mode the header is painted here: background, captions and
     * column separators. Resizing columns keeps working, it is mouse
     * handling of the control. In light mode the control paints itself.
     */
    LRESULT CALLBACK DarkHeaderProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
    {
        switch (message)
        {
        case WM_ERASEBKGND:
            if (s_dark)
            {
                return 1;
            }
            break;

        case WM_PAINT:
            if (s_dark)
            {
                PAINTSTRUCT paint{};
                HDC dc = BeginPaint(hwnd, &paint);
                RECT client{};
                GetClientRect(hwnd, &client);
                FillRect(dc, &client, Theme::Brush(s_palette.face));

                HGDIOBJ previousFont = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0)));
                const int previousMode = SetBkMode(dc, TRANSPARENT);
                const COLORREF previousColour = SetTextColor(dc, s_palette.faceText);
                const int padding = MulDiv(6, static_cast<int>(GetDpiForWindow(hwnd)), 96);

                const int count = Header_GetItemCount(hwnd);
                for (int i = 0; i < count; ++i)
                {
                    RECT area{};
                    if (!Header_GetItemRect(hwnd, i, &area))
                    {
                        continue;
                    }
                    wchar_t text[256]{};
                    HDITEMW item{};
                    item.mask = HDI_TEXT | HDI_FORMAT;
                    item.pszText = text;
                    item.cchTextMax = ARRAYSIZE(text);
                    Header_GetItem(hwnd, i, &item);

                    RECT label = area;
                    InflateRect(&label, -padding, 0);
                    UINT format = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
                    format |= (item.fmt & HDF_RIGHT) != 0 ? DT_RIGHT : (item.fmt & HDF_CENTER) != 0 ? DT_CENTER : DT_LEFT;
                    DrawTextW(dc, text, -1, &label, format);

                    RECT separator{ area.right - 1, area.top + 2, area.right, area.bottom - 2 };
                    FillRect(dc, &separator, Theme::Brush(s_palette.shadow));
                }
                RECT bottom{ client.left, client.bottom - 1, client.right, client.bottom };
                FillRect(dc, &bottom, Theme::Brush(s_palette.shadow));

                SetTextColor(dc, previousColour);
                SetBkMode(dc, previousMode);
                SelectObject(dc, previousFont);
                EndPaint(hwnd, &paint);
                return 0;
            }
            break;

        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, DarkHeaderProc, id);
            break;

        default:
            break;
        }
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }

    /// @brief Sets the title bar colour through the documented DWM attribute.
    void SetDarkTitleBar(HWND hwnd, bool dark)
    {
        // DWMWA_USE_IMMERSIVE_DARK_MODE is 20 since 20H1, 19 before.
        const BOOL value = dark ? TRUE : FALSE;
        if (FAILED(DwmSetWindowAttribute(hwnd, 20, &value, sizeof(value))))
        {
            DwmSetWindowAttribute(hwnd, 19, &value, sizeof(value));
        }
    }

    /// @brief The class name of a window, e.g. "Button".
    std::wstring ClassOf(HWND hwnd)
    {
        wchar_t name[64]{};
        GetClassNameW(hwnd, name, ARRAYSIZE(name));
        return name;
    }
}

namespace Theme
{
    void Initialize(ThemeMode mode)
    {
        s_mode = mode;
        Update();
        ApplyAppMode(s_dark);
        LOG_DETAILED_MESSAGE(Info, L"Theme", std::wstring(s_dark ? L"dark" : L"light") + L" (setting: " +
                             (mode == ThemeMode::System ? L"system" : mode == ThemeMode::Dark ? L"dark" : L"light") +
                             (s_highContrast ? L", high contrast" : L"") + L")");
    }

    ThemeMode Mode() noexcept
    {
        return s_mode;
    }

    bool SetMode(ThemeMode mode)
    {
        s_mode = mode;
        return Update();
    }

    bool Update()
    {
        s_highContrast = HighContrastOn();
        const bool dark = !s_highContrast &&
                          (s_mode == ThemeMode::Dark || (s_mode == ThemeMode::System && SystemUsesDarkApps()));
        const Palette palette = dark ? DarkPalette() : s_highContrast ? HighContrastPalette() : LightPalette();

        const bool darkChanged = dark != s_dark;
        const bool coloursChanged = std::memcmp(&palette, &s_palette, sizeof(Palette)) != 0;
        s_palette = palette;
        s_dark = dark;
        if (darkChanged)
        {
            ApplyAppMode(dark);
            LOG_MESSAGE(Info, dark ? L"Theme switched to dark" : L"Theme switched to light");
        }
        return darkChanged || coloursChanged;
    }

    bool IsDark() noexcept
    {
        return s_dark;
    }

    const Palette& Colors() noexcept
    {
        return s_palette;
    }

    HBRUSH Brush(COLORREF colour)
    {
        // A handful of colours per palette; they live as long as the process.
        static std::unordered_map<COLORREF, HBRUSH> brushes;
        HBRUSH& brush = brushes[colour];
        if (brush == nullptr)
        {
            brush = CreateSolidBrush(colour);
        }
        return brush;
    }

    const char* ModeName(ThemeMode mode) noexcept
    {
        switch (mode)
        {
        case ThemeMode::Light: return "light";
        case ThemeMode::Dark:  return "dark";
        default:               return "system";
        }
    }

    ThemeMode ModeFromName(std::string_view name, ThemeMode fallback) noexcept
    {
        if (name == "system") return ThemeMode::System;
        if (name == "light")  return ThemeMode::Light;
        if (name == "dark")   return ThemeMode::Dark;
        return fallback;
    }

    bool IsColorSetChange(LPARAM lParam) noexcept
    {
        const auto* area = reinterpret_cast<const wchar_t*>(lParam);
        return area != nullptr && std::wcscmp(area, L"ImmersiveColorSet") == 0;
    }

    void ApplyToTopLevel(HWND hwnd)
    {
        const bool dark = s_dark;
        AllowDarkModeForWindow(hwnd, dark);
        SetDarkTitleBar(hwnd, dark);
        // Windows 10 repaints the caption only when the frame changes.
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (GetMenu(hwnd) != nullptr)
        {
            DrawMenuBar(hwnd);
        }
    }

    void ApplyToControl(HWND hwnd)
    {
        if (hwnd == nullptr)
        {
            return;
        }
        const bool dark = s_dark;
        AllowDarkModeForWindow(hwnd, dark);

        const std::wstring name = ClassOf(hwnd);
        if (_wcsicmp(name.c_str(), WC_EDITW) == 0 || _wcsicmp(name.c_str(), WC_COMBOBOXW) == 0)
        {
            SetWindowTheme(hwnd, dark ? L"DarkMode_CFD" : nullptr, nullptr);
        }
        else if (_wcsicmp(name.c_str(), WC_LISTVIEWW) == 0)
        {
            SetWindowTheme(hwnd, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
            ListView_SetBkColor(hwnd, s_palette.window);
            ListView_SetTextBkColor(hwnd, s_palette.window);
            ListView_SetTextColor(hwnd, s_palette.text);
            if (HWND header = ListView_GetHeader(hwnd))
            {
                AllowDarkModeForWindow(header, dark);
                SetWindowTheme(header, dark ? L"DarkMode_ItemsView" : nullptr, nullptr);
                // Paints itself in dark mode; installing it again only replaces it.
                SetWindowSubclass(header, DarkHeaderProc, 1, 0);
                InvalidateRect(header, nullptr, TRUE);
            }
            if (HWND tips = ListView_GetToolTips(hwnd))
            {
                ApplyToControl(tips);
            }
        }
        else
        {
            // Scroll bars of any window, buttons, tooltips.
            SetWindowTheme(hwnd, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        }
        InvalidateRect(hwnd, nullptr, TRUE);
    }

    void ApplyToDialog(HWND dialog)
    {
        ApplyToTopLevel(dialog);
        EnumChildWindows(dialog, [](HWND child, LPARAM) -> BOOL
        {
            ApplyToControl(child);
            return TRUE;
        }, 0);
    }

    bool HandleCtlColor(UINT message, WPARAM wParam, LRESULT& result)
    {
        if (!s_dark)
        {
            return false;
        }
        HDC hdc = reinterpret_cast<HDC>(wParam);
        switch (message)
        {
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            SetTextColor(hdc, s_palette.text);
            SetBkColor(hdc, s_palette.window);
            result = reinterpret_cast<LRESULT>(Brush(s_palette.window));
            return true;
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            SetTextColor(hdc, s_palette.faceText);
            SetBkColor(hdc, s_palette.face);
            result = reinterpret_cast<LRESULT>(Brush(s_palette.face));
            return true;
        default:
            return false;
        }
    }

    bool HandleListViewCustomDraw(LPARAM lParam, LRESULT& result)
    {
        const auto* header = reinterpret_cast<const NMHDR*>(lParam);
        if (!s_dark || header->code != NM_CUSTOMDRAW || _wcsicmp(ClassOf(header->hwndFrom).c_str(), WC_LISTVIEWW) != 0)
        {
            return false;
        }

        auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
        if (draw->nmcd.dwDrawStage != CDDS_PREPAINT)
        {
            return false;  // items: the list view's own colours are right
        }
        if (draw->dwItemType != LVCDI_GROUP)
        {
            // The whole control: ask for the group notifications.
            result = CDRF_NOTIFYITEMDRAW;
            return true;
        }

        // A group heading: its caption and a line to the right edge, as Explorer does.
        wchar_t text[256]{};
        LVGROUP group{};
        group.cbSize = sizeof(group);
        group.mask = LVGF_HEADER;
        group.pszHeader = text;
        group.cchHeader = ARRAYSIZE(text);
        ListView_GetGroupInfo(header->hwndFrom, static_cast<int>(draw->nmcd.dwItemSpec), &group);

        HDC dc = draw->nmcd.hdc;
        RECT area = draw->rcText;
        const int padding = MulDiv(6, static_cast<int>(GetDpiForWindow(header->hwndFrom)), 96);
        area.left += padding;

        HGDIOBJ previousFont = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(header->hwndFrom, WM_GETFONT, 0, 0)));
        const int previousMode = SetBkMode(dc, TRANSPARENT);
        const COLORREF previousColour = SetTextColor(dc, s_palette.accent);

        RECT measured = area;
        DrawTextW(dc, text, -1, &measured, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_CALCRECT);
        DrawTextW(dc, text, -1, &area, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        const int middle = (area.top + area.bottom) / 2;
        RECT line{ measured.right + padding, middle, area.right - padding, middle + 1 };
        if (line.right > line.left)
        {
            FillRect(dc, &line, Theme::Brush(s_palette.shadow));
        }

        SetTextColor(dc, previousColour);
        SetBkMode(dc, previousMode);
        SelectObject(dc, previousFont);
        result = CDRF_SKIPDEFAULT;
        return true;
    }

    bool HandleMenuBar(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
    {
        if (!s_dark)
        {
            return false;
        }
        switch (message)
        {
        case WM_UAHDRAWMENU:
        {
            const auto* menu = reinterpret_cast<const UAHMENU*>(lParam);
            RECT bar{};
            if (MenuBarRect(hwnd, bar))
            {
                FillRect(menu->hdc, &bar, Brush(s_palette.face));
            }
            result = 0;
            return true;
        }
        case WM_UAHDRAWMENUITEM:
            DrawMenuBarItem(hwnd, *reinterpret_cast<const UAHDRAWMENUITEM*>(lParam));
            result = 0;
            return true;
        case WM_NCPAINT:
        case WM_NCACTIVATE:
            result = DefWindowProcW(hwnd, message, wParam, lParam);
            PaintMenuBarLine(hwnd);
            return true;
        default:
            return false;
        }
    }
}
