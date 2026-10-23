/**
 * @file GlobalHotkey.cpp
 * @brief Implementation of the global hotkey and its dialog.
 */

#include "pch.h"
#include "GlobalHotkey.h"
#include "ClipWatch.h"
#include "Log.h"
#include "Theme.h"
#include <commctrl.h>
#include <cwctype>
#include <vector>

namespace
{
    /// Keys with a name of their own; letters, digits, F- and Num digit keys are built.
    struct NamedKey
    {
        UINT key;
        const wchar_t* name;
        bool extended;  ///< Needs HOTKEYF_EXT in the hotkey control.
    };

    constexpr NamedKey kNamedKeys[] = {
        { VK_SPACE, L"Space", false },      { VK_TAB, L"Tab", false },
        { VK_RETURN, L"Enter", false },     { VK_ESCAPE, L"Esc", false },
        { VK_BACK, L"Backspace", false },   { VK_PAUSE, L"Pause", false },
        { VK_SNAPSHOT, L"PrtScn", false },  { VK_INSERT, L"Ins", true },
        { VK_DELETE, L"Del", true },        { VK_HOME, L"Home", true },
        { VK_END, L"End", true },           { VK_PRIOR, L"PgUp", true },
        { VK_NEXT, L"PgDn", true },         { VK_LEFT, L"Left", true },
        { VK_RIGHT, L"Right", true },       { VK_UP, L"Up", true },
        { VK_DOWN, L"Down", true },         { VK_ADD, L"NumAdd", false },
        { VK_SUBTRACT, L"NumSubtract", false }, { VK_MULTIPLY, L"NumMultiply", false },
        { VK_DIVIDE, L"NumDivide", true },  { VK_DECIMAL, L"NumDecimal", false },
    };

    struct Modifier
    {
        UINT flag;
        const wchar_t* name;
    };

    /// In the order Windows writes them: Win+Ctrl+Alt+Shift.
    constexpr Modifier kModifiers[] = {
        { MOD_WIN, L"Win" }, { MOD_CONTROL, L"Ctrl" }, { MOD_ALT, L"Alt" }, { MOD_SHIFT, L"Shift" },
    };

    Hotkey g_current{ 0, 0, false };
    bool g_registered = false;

    bool EqualsNoCase(std::wstring_view a, std::wstring_view b) noexcept
    {
        return a.size() == b.size() && _wcsnicmp(a.data(), b.data(), a.size()) == 0;
    }

    std::wstring_view Trim(std::wstring_view text) noexcept
    {
        while (!text.empty() && std::iswspace(text.front()))
        {
            text.remove_prefix(1);
        }
        while (!text.empty() && std::iswspace(text.back()))
        {
            text.remove_suffix(1);
        }
        return text;
    }

    std::wstring KeyName(UINT key)
    {
        if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))
        {
            return std::wstring(1, static_cast<wchar_t>(key));
        }
        if (key >= VK_F1 && key <= VK_F24)
        {
            return L"F" + std::to_wstring(key - VK_F1 + 1);
        }
        if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
        {
            return L"Num" + std::to_wstring(key - VK_NUMPAD0);
        }
        for (const NamedKey& named : kNamedKeys)
        {
            if (named.key == key)
            {
                return named.name;
            }
        }
        return L"#" + std::to_wstring(key);  // OEM keys differ between layouts
    }

    /// @return The virtual key, or 0 if @p name is none.
    UINT ParseKey(std::wstring_view name)
    {
        if (name.empty())
        {
            return 0;
        }
        if (name.size() == 1)
        {
            const wchar_t c = static_cast<wchar_t>(std::towupper(name.front()));
            return (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') ? static_cast<UINT>(c) : 0;
        }

        auto number = [](std::wstring_view digits) -> int
        {
            if (digits.empty() || digits.size() > 3)
            {
                return -1;
            }
            int value = 0;
            for (const wchar_t c : digits)
            {
                if (c < L'0' || c > L'9')
                {
                    return -1;
                }
                value = value * 10 + (c - L'0');
            }
            return value;
        };

        if (name.front() == L'#')
        {
            const int key = number(name.substr(1));
            return key > 0 && key < 255 ? static_cast<UINT>(key) : 0;
        }
        if (name.front() == L'F' || name.front() == L'f')
        {
            const int index = number(name.substr(1));
            if (index >= 1 && index <= 24)
            {
                return static_cast<UINT>(VK_F1 + index - 1);
            }
        }
        if (name.size() == 4 && EqualsNoCase(name.substr(0, 3), L"Num"))
        {
            const int digit = number(name.substr(3));
            if (digit >= 0 && digit <= 9)
            {
                return static_cast<UINT>(VK_NUMPAD0 + digit);
            }
        }
        for (const NamedKey& named : kNamedKeys)
        {
            if (EqualsNoCase(name, named.name))
            {
                return named.key;
            }
        }
        return 0;
    }

    bool IsExtendedKey(UINT key) noexcept
    {
        for (const NamedKey& named : kNamedKeys)
        {
            if (named.key == key)
            {
                return named.extended;
            }
        }
        return false;
    }

    /// State of the open dialog.
    struct DialogContext
    {
        HWND owner = nullptr;
        Hotkey hotkey;
        bool changed = false;
    };

    /// The combination as the dialog's controls show it.
    Hotkey FromControls(HWND dialog)
    {
        Hotkey hotkey;
        const LRESULT value = SendDlgItemMessageW(dialog, IDC_HOTKEY_KEY, HKM_GETHOTKEY, 0, 0);
        const BYTE flags = HIBYTE(LOWORD(value));
        hotkey.key = LOBYTE(LOWORD(value));
        hotkey.modifiers = 0;
        if (flags & HOTKEYF_CONTROL)
        {
            hotkey.modifiers |= MOD_CONTROL;
        }
        if (flags & HOTKEYF_ALT)
        {
            hotkey.modifiers |= MOD_ALT;
        }
        if (flags & HOTKEYF_SHIFT)
        {
            hotkey.modifiers |= MOD_SHIFT;
        }
        if (IsDlgButtonChecked(dialog, IDC_HOTKEY_WIN) == BST_CHECKED)
        {
            hotkey.modifiers |= MOD_WIN;
        }
        hotkey.enabled = IsDlgButtonChecked(dialog, IDC_HOTKEY_ENABLED) == BST_CHECKED;
        return hotkey;
    }

    void ToControls(HWND dialog, const Hotkey& hotkey)
    {
        BYTE flags = 0;
        if (hotkey.modifiers & MOD_CONTROL)
        {
            flags |= HOTKEYF_CONTROL;
        }
        if (hotkey.modifiers & MOD_ALT)
        {
            flags |= HOTKEYF_ALT;
        }
        if (hotkey.modifiers & MOD_SHIFT)
        {
            flags |= HOTKEYF_SHIFT;
        }
        if (IsExtendedKey(hotkey.key))
        {
            flags |= HOTKEYF_EXT;
        }
        SendDlgItemMessageW(dialog, IDC_HOTKEY_KEY, HKM_SETHOTKEY,
                            MAKEWORD(static_cast<BYTE>(hotkey.key), flags), 0);
        CheckDlgButton(dialog, IDC_HOTKEY_WIN, (hotkey.modifiers & MOD_WIN) ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_HOTKEY_ENABLED, hotkey.enabled ? BST_CHECKED : BST_UNCHECKED);
    }

    /// Greys the combination while disabled and names it below.
    void UpdateDialog(HWND dialog)
    {
        const Hotkey hotkey = FromControls(dialog);
        EnableWindow(GetDlgItem(dialog, IDC_HOTKEY_KEY), hotkey.enabled);
        EnableWindow(GetDlgItem(dialog, IDC_HOTKEY_WIN), hotkey.enabled);

        std::wstring status;
        if (!hotkey.enabled)
        {
            status = L"No global hotkey.";
        }
        else if (!hotkey.HasKey())
        {
            status = L"Press the key combination in the field above.";
        }
        else
        {
            status = L"Hotkey: " + GlobalHotkey::Format(hotkey);
        }
        SetDlgItemTextW(dialog, IDC_HOTKEY_STATUS, status.c_str());
    }

    /// @return An explanation if @p hotkey cannot be used; empty if it can.
    std::wstring Validate(const Hotkey& hotkey)
    {
        if (!hotkey.enabled)
        {
            return {};
        }
        if (!hotkey.HasKey())
        {
            return L"Press a key combination first.";
        }
        const bool functionKey = hotkey.key >= VK_F1 && hotkey.key <= VK_F24;
        if (hotkey.modifiers == 0 && !functionKey)
        {
            return L"Without Win, Ctrl or Alt this key could no longer be typed anywhere.";
        }
        if (hotkey.modifiers == MOD_SHIFT && !functionKey)
        {
            return L"Shift alone would take the key away from typing; add Win, Ctrl or Alt.";
        }
        return {};
    }

    INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* context = reinterpret_cast<DialogContext*>(GetWindowLongPtrW(dialog, DWLP_USER));

        switch (message)
        {
        case WM_INITDIALOG:
            context = reinterpret_cast<DialogContext*>(lParam);
            SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(context));
            ToControls(dialog, context->hotkey);
            UpdateDialog(dialog);
            Theme::ApplyToDialog(dialog);
            return TRUE;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
            if (LRESULT brush = 0; Theme::HandleCtlColor(message, wParam, brush))
            {
                return static_cast<INT_PTR>(brush);
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
            case IDC_HOTKEY_KEY:  // EN_CHANGE
            case IDC_HOTKEY_WIN:
            case IDC_HOTKEY_ENABLED:
                UpdateDialog(dialog);
                return TRUE;

            case IDOK:
            {
                const Hotkey chosen = FromControls(dialog);
                if (const std::wstring problem = Validate(chosen); !problem.empty())
                {
                    SetDlgItemTextW(dialog, IDC_HOTKEY_STATUS, problem.c_str());
                    SetFocus(GetDlgItem(dialog, IDC_HOTKEY_KEY));
                    return TRUE;
                }

                // A combination without key, while disabled, keeps the last one.
                Hotkey result = chosen;
                if (!result.HasKey())
                {
                    result.key = context->hotkey.key;
                    result.modifiers = context->hotkey.modifiers;
                }

                if (!GlobalHotkey::Apply(context->owner, result))
                {
                    const DWORD error = GetLastError();
                    LOG_DETAILED_MESSAGE(Warning, L"Global hotkey could not be registered",
                                         GlobalHotkey::Format(result) + L", GetLastError: " +
                                             std::to_wstring(error));
                    const std::wstring text =
                        error == ERROR_HOTKEY_ALREADY_REGISTERED
                            ? GlobalHotkey::Format(result) +
                                  L" is already used by Windows or another application. Choose another one."
                            : L"The hotkey could not be registered (error " + std::to_wstring(error) + L").";
                    SetDlgItemTextW(dialog, IDC_HOTKEY_STATUS, text.c_str());
                    SetFocus(GetDlgItem(dialog, IDC_HOTKEY_KEY));
                    return TRUE;
                }

                context->changed = !(result == context->hotkey);
                context->hotkey = result;
                EndDialog(dialog, IDOK);
                return TRUE;
            }

            case IDCANCEL:
                EndDialog(dialog, IDCANCEL);
                return TRUE;

            default:
                break;
            }
            break;

        default:
            break;
        }
        return FALSE;
    }
}

std::wstring GlobalHotkey::Format(const Hotkey& hotkey)
{
    std::wstring text;
    for (const Modifier& modifier : kModifiers)
    {
        if (hotkey.modifiers & modifier.flag)
        {
            text += modifier.name;
            text += L'+';
        }
    }
    text += hotkey.HasKey() ? KeyName(hotkey.key) : L"?";
    return text;
}

bool GlobalHotkey::Parse(std::wstring_view text, Hotkey& hotkey)
{
    std::vector<std::wstring_view> parts;
    for (std::size_t start = 0;;)
    {
        const std::size_t plus = text.find(L'+', start);
        parts.push_back(Trim(text.substr(start, plus == std::wstring_view::npos ? std::wstring_view::npos : plus - start)));
        if (plus == std::wstring_view::npos)
        {
            break;
        }
        start = plus + 1;
    }

    UINT modifiers = 0;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i)
    {
        UINT flag = 0;
        for (const Modifier& modifier : kModifiers)
        {
            if (EqualsNoCase(parts[i], modifier.name))
            {
                flag = modifier.flag;
            }
        }
        if (flag == 0 && EqualsNoCase(parts[i], L"Control"))
        {
            flag = MOD_CONTROL;
        }
        if (flag == 0)
        {
            return false;
        }
        modifiers |= flag;
    }

    const UINT key = ParseKey(parts.back());
    if (key == 0)
    {
        return false;
    }
    hotkey.modifiers = modifiers;
    hotkey.key = key;
    return true;
}

bool GlobalHotkey::Apply(HWND owner, const Hotkey& hotkey)
{
    if (owner == nullptr)
    {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return false;
    }

    const bool wasRegistered = g_registered;
    const Hotkey previous = g_current;
    if (g_registered)
    {
        UnregisterHotKey(owner, kId);
        g_registered = false;
    }

    if (!hotkey.enabled || !hotkey.HasKey())
    {
        g_current = hotkey;
        return true;
    }

    // MOD_NOREPEAT: holding the keys down toggles once, not back and forth.
    if (RegisterHotKey(owner, kId, hotkey.modifiers | MOD_NOREPEAT, hotkey.key))
    {
        g_current = hotkey;
        g_registered = true;
        return true;
    }

    const DWORD error = GetLastError();
    if (wasRegistered && RegisterHotKey(owner, kId, previous.modifiers | MOD_NOREPEAT, previous.key))
    {
        g_registered = true;
    }
    SetLastError(error);
    return false;
}

void GlobalHotkey::Unregister(HWND owner) noexcept
{
    if (g_registered && owner != nullptr)
    {
        UnregisterHotKey(owner, kId);
    }
    g_registered = false;
}

bool GlobalHotkey::IsRegistered() noexcept
{
    return g_registered;
}

const Hotkey& GlobalHotkey::Current() noexcept
{
    return g_current;
}

bool GlobalHotkey::ShowDialog(HWND parent, HWND owner, Hotkey& hotkey)
{
    DialogContext context;
    context.owner = owner;
    context.hotkey = hotkey;
    if (DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_HOTKEY), parent, DialogProc,
                        reinterpret_cast<LPARAM>(&context)) != IDOK ||
        !context.changed)
    {
        return false;
    }
    hotkey = context.hotkey;
    return true;
}
