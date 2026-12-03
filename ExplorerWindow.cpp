/**
 * @file ExplorerWindow.cpp
 * @brief Implementation of ExplorerWindow.
 */

#include "pch.h"
#include "ExplorerWindow.h"
#include "ClipWatch.h"
#include "Clipboard.h"
#include "DockPane.h"
#include "Log.h"
#include "Resource.h"
#include "Theme.h"
#include "TouchMenu.h"
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <thread>
#include <utility>

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Shlwapi.lib")

namespace fs = std::filesystem;

namespace
{
    constexpr wchar_t kClassName[] = L"CLIPWATCH_EXPLORER";

    /// Posted by the scanning thread; @c lParam owns a ScanBatch.
    constexpr UINT WM_APP_SCAN = WM_APP + 48;

    /// Posted after a file was selected when the explorer opened: scrolls to it once the pane has its size.
    constexpr UINT WM_APP_SHOW_SELECTION = WM_APP + 49;

    /// Child window identifiers.
    constexpr int kIdFilter = 100;
    constexpr int kIdSearch = 101;
    constexpr int kIdOption = 110;  ///< The toggles: kIdOption + Option.
    constexpr int kIdStatus = 103;
    constexpr int kIdTree = 104;

    /// Filter and search run a moment after the last key, so typing stays fluent.
    constexpr UINT_PTR kScanTimer = 1;
    constexpr UINT kScanDelay = 350;

    /// The selection is shown a moment after it changed, so the arrow keys can run through the tree.
    constexpr UINT_PTR kOpenTimer = 2;
    constexpr UINT kOpenDelay = 200;

    /// Items of a folder listed at most; the filter finds the rest.
    constexpr std::size_t kMaxChildren = 5000;

    /// Context menu commands.
    enum MenuCommand : UINT
    {
        kMenuCopy = 1,
        kMenuCopyPath,
        kMenuReveal,
        kMenuOpenFolder,
        kMenuRemoveRoot,
        kMenuRefresh,
        kMenuCollapse,
    };

    /// Settings shared by all explorers; loaded with the first one.
    ExplorerSettings s_settings;
    bool s_settingsLoaded = false;

    /// The roots were chosen by hand in this session (Open folder, dropped), not taken from the clipboard.
    bool s_rootsChosen = false;

    void LoadSettings()
    {
        if (!s_settingsLoaded)
        {
            s_settings = LoadExplorerSettings();
            s_settingsLoaded = true;
        }
    }

    [[nodiscard]] int Scale(int value, UINT dpi) noexcept
    {
        return MulDiv(value, static_cast<int>(dpi), 96);
    }

    /**
     * @brief Moves a control without letting Windows copy its old picture along.
     *
     * The splitter of the pane moves the controls on every step; copied, the
     * buttons were left half drawn. Not copied, each one draws itself anew,
     * and nothing else needs to be erased, so nothing flickers.
     */
    void PlaceControl(HWND control, int x, int y, int width, int height) noexcept
    {
        SetWindowPos(control, nullptr, x, y, std::max(0, width), std::max(0, height),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    }

    /// @brief @c true if @p a and @p b are the same name, case not counted, as the file system does.
    [[nodiscard]] bool SameName(const std::wstring& a, const std::wstring& b) noexcept
    {
        return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()),
                                    TRUE) == CSTR_EQUAL;
    }

    /**
     * @brief The names from @p root down to @p path, if @p path is @p root or lies below it.
     *
     * Compared without case, as Windows does; an empty list means @p path is @p root.
     */
    [[nodiscard]] std::optional<std::vector<std::wstring>> PartsBelow(const fs::path& root, const fs::path& path)
    {
        const fs::path base = root.lexically_normal();
        const fs::path full = path.lexically_normal();
        auto at = full.begin();
        for (const fs::path& part : base)
        {
            if (part.empty())
            {
                continue;  // the empty name after a trailing separator
            }
            if (at == full.end() || !SameName(part.wstring(), at->wstring()))
            {
                return std::nullopt;
            }
            ++at;
        }
        std::vector<std::wstring> parts;
        for (; at != full.end(); ++at)
        {
            if (!at->empty())
            {
                parts.push_back(at->wstring());
            }
        }
        return parts;
    }

    [[nodiscard]] bool SkippedFolder(const wchar_t* name) noexcept
    {
        return wcscmp(name, L".git") == 0 || wcscmp(name, L".svn") == 0 || wcscmp(name, L".hg") == 0;
    }

    /// @brief Name shown for a root: the last part, or the whole path for a drive.
    [[nodiscard]] std::wstring RootName(const fs::path& root)
    {
        const std::wstring name = root.filename().wstring();
        return name.empty() ? root.wstring() : name;
    }

    [[nodiscard]] std::wstring Lower(std::wstring text)
    {
        for (wchar_t& c : text)
        {
            c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
        }
        return text;
    }

    /// @brief A count with thousands separators, as the user's locale writes them.
    [[nodiscard]] std::wstring FormatCount(std::size_t count)
    {
        const std::wstring digits = std::to_wstring(count);
        NUMBERFMTW format{};
        wchar_t decimal[] = L".";
        wchar_t thousand[8] = L",";
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, thousand, static_cast<int>(std::size(thousand)));
        format.Grouping = 3;
        format.lpDecimalSep = decimal;
        format.lpThousandSep = thousand;
        wchar_t buffer[64]{};
        if (GetNumberFormatEx(LOCALE_NAME_USER_DEFAULT, 0, digits.c_str(), &format, buffer,
                              static_cast<int>(std::size(buffer))) > 0)
        {
            return buffer;
        }
        return digits;
    }

    [[nodiscard]] std::wstring Plural(std::size_t count, const wchar_t* one, const wchar_t* many)
    {
        return FormatCount(count) + L" " + (count == 1 ? one : many);
    }
}

std::wstring ExplorerItem::Title() const
{
    if (entry.empty())
    {
        return file.wstring();
    }
    std::wstring inside = entry;
    std::replace(inside.begin(), inside.end(), L'/', L'\\');
    return file.wstring() + L"\\" + inside;
}

// ---------------------------------------------------------------------------- creation

bool ExplorerWindow::Register(HINSTANCE instance)
{
    WNDCLASSEXW windowClass{};
    windowClass.cbSize        = sizeof(windowClass);
    windowClass.lpfnWndProc   = WindowProc;
    windowClass.hInstance     = instance;
    windowClass.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    windowClass.lpszClassName = kClassName;
    return RegisterClassExW(&windowClass) != 0;
}

HWND ExplorerWindow::Create(HWND parent, HWND main)
{
    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, kClassName, L"Explorer", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
                                parent, nullptr, hInst, main);
    if (hwnd == nullptr)
    {
        LOG_DETAILED_MESSAGE(Error, L"Explorer could not be created", L"GetLastError: " + std::to_wstring(GetLastError()));
    }
    return hwnd;
}

ExplorerWindow* ExplorerWindow::From(HWND hwnd) noexcept
{
    wchar_t className[32]{};
    if (hwnd == nullptr || GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) == 0 ||
        wcscmp(className, kClassName) != 0)
    {
        return nullptr;
    }
    return reinterpret_cast<ExplorerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

DockState ExplorerWindow::Dock()
{
    LoadSettings();
    return s_settings.dock;
}

bool ExplorerWindow::WasOpen()
{
    LoadSettings();
    return s_settings.open;
}

void ExplorerWindow::SaveDock(const DockState& state, bool open)
{
    LoadSettings();
    s_settings.dock = state;
    s_settings.open = open;
    if (!SaveExplorerSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Explorer position could not be saved", GetSettingsFilePath().wstring());
    }
}

void ExplorerWindow::SaveSettings() const
{
    LoadSettings();
    s_settings.roots = m_roots;
    s_settings.filterMatchCase = IsOn(kFilterCase);
    s_settings.filterRegex = IsOn(kFilterRegex);
    s_settings.flat = IsOn(kFlat);
    s_settings.matchCase = IsOn(kSearchCase);
    s_settings.wholeWord = IsOn(kSearchWord);
    s_settings.searchRegex = IsOn(kSearchRegex);
    if (!SaveExplorerSettings(s_settings))
    {
        LOG_DETAILED_MESSAGE(Warning, L"Explorer settings could not be saved", GetSettingsFilePath().wstring());
    }
}

LRESULT CALLBACK ExplorerWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* window = new ExplorerWindow(hwnd, static_cast<HWND>(create->lpCreateParams));
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
    }
    auto* window = reinterpret_cast<ExplorerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (window == nullptr)
    {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    if (message == WM_NCDESTROY)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete window;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return window->HandleMessage(message, wParam, lParam);
}

bool ExplorerWindow::OnCreate()
{
    LoadSettings();
    m_roots = s_settings.roots;
    CreateControls();
    const std::pair<Option, bool> options[] = {
        { kFilterCase, s_settings.filterMatchCase }, { kFilterRegex, s_settings.filterRegex },
        { kFlat, s_settings.flat },                  { kSearchCase, s_settings.matchCase },
        { kSearchWord, s_settings.wholeWord },       { kSearchRegex, s_settings.searchRegex },
    };
    for (const auto& [option, on] : options)
    {
        SendMessageW(m_options[option], BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    }

    // The system's icons, by file type: nothing is read from the files for them.
    SHFILEINFOW info{};
    m_icons = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &info, sizeof(info),
                                                          SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));
    if (m_icons != nullptr)
    {
        TreeView_SetImageList(m_tree, m_icons, TVSIL_NORMAL);
    }
    DragAcceptFiles(m_hwnd, TRUE);
    ApplyTheme();
    ShowRoots();
    LOG_MESSAGE(Info, L"Explorer opened");
    return true;
}

void ExplorerWindow::OnDestroy()
{
    CancelScan();
    KillTimer(m_hwnd, kScanTimer);
    KillTimer(m_hwnd, kOpenTimer);
    if (m_tips != nullptr)
    {
        DestroyWindow(m_tips);
        m_tips = nullptr;
    }
    if (m_tree != nullptr)
    {
        TreeView_SetImageList(m_tree, nullptr, TVSIL_NORMAL);  // the system's: not destroyed with the tree
    }
    if (m_font != nullptr)
    {
        DeleteObject(m_font);
        m_font = nullptr;
    }
    if (m_main != nullptr)
    {
        SendMessageW(m_main, WM_EXPLORER_CLOSED, reinterpret_cast<WPARAM>(m_hwnd), 0);
    }
    LOG_MESSAGE(Info, L"Explorer closed");
}

void ExplorerWindow::CreateControls()
{
    // The old font goes only once the controls have the new one.
    HFONT old = m_font;
    m_font = nullptr;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, GetDpiForWindow(m_hwnd)))
    {
        m_font = CreateFontIndirectW(&metrics.lfMessageFont);
    }
    if (m_filter != nullptr)
    {
        for (HWND control : { m_filter, m_search, m_status, m_tree })
        {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
        }
        for (HWND control : m_options)
        {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), TRUE);
        }
        if (old != nullptr)
        {
            DeleteObject(old);
        }
        return;
    }
    if (old != nullptr)
    {
        DeleteObject(old);
    }

    auto control = [&](DWORD exStyle, const wchar_t* className, const wchar_t* text, DWORD style, int id)
    {
        HWND hwnd = CreateWindowExW(exStyle, className, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, m_hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(m_font), FALSE);
        return hwnd;
    };

    m_filter = control(WS_EX_CLIENTEDGE, WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdFilter);
    m_search = control(WS_EX_CLIENTEDGE, WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdSearch);
    // The toggles of the find bar of the CodeWindow; the list one only for the filter.
    static constexpr const wchar_t* kOptionText[kOptionCount] = { L"Aa", L".*", L"\u2630", L"Aa", L"W", L".*" };
    for (std::size_t option = 0; option < kOptionCount; ++option)
    {
        m_options[option] = control(0, WC_BUTTONW, kOptionText[option], WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE,
                                    kIdOption + static_cast<int>(option));
    }
    m_status = control(0, WC_STATICW, L"", SS_LEFTNOWORDWRAP | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS, kIdStatus);
    m_tree = control(0, WC_TREEVIEWW, L"",
                     WS_TABSTOP | WS_VSCROLL | TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_INFOTIP |
                         TVS_DISABLEDRAGDROP | TVS_FULLROWSELECT | TVS_NOHSCROLL,
                     kIdTree);
    TreeView_SetExtendedStyle(m_tree, TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS,
                              TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS);

    SendMessageW(m_filter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Filter file names, e.g. *.cpp; *.h"));
    SendMessageW(m_search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search in files"));
    for (HWND field : { m_filter, m_search })
    {
        SetWindowSubclass(field, EditProc, 0, reinterpret_cast<DWORD_PTR>(this));
    }
    for (HWND field : m_options)
    {
        SetWindowSubclass(field, EditProc, 0, reinterpret_cast<DWORD_PTR>(this));
    }
    SetWindowSubclass(m_tree, TreeProc, 0, reinterpret_cast<DWORD_PTR>(this));

    m_tips = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT,
                             CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, m_hwnd, nullptr, hInst, nullptr);
    SendMessageW(m_tips, TTM_SETMAXTIPWIDTH, 0, 480);
    const std::pair<HWND, const wchar_t*> tips[] = {
        { m_filter, L"Only files and folders whose name matches, also in ZIP archives. Wildcards as in Explorer: "
                    L"* any characters, ? one, several patterns separated by ; (*.cpp; *.h). Without wildcards a "
                    L"name containing the text matches. Enter applies it at once, Escape clears it." },
        { m_search, L"Lines of text files that contain this text, in the files the filter lets through, also in "
                    L"ZIP archives. Choose a line to see it in the main window." },
        { m_options[kFilterCase], L"Match case in file names (Alt+C)" },
        { m_options[kFilterRegex], L"File name filter as a regular expression, ECMAScript syntax (Alt+R)" },
        { m_options[kFlat], L"List the files found without their folders (Alt+L)" },
        { m_options[kSearchCase], L"Match case (Alt+C)" },
        { m_options[kSearchWord], L"Whole word (Alt+W)" },
        { m_options[kSearchRegex], L"Regular expression, ECMAScript syntax (Alt+R)" },
    };
    for (const auto& [hwnd, text] : tips)
    {
        TTTOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = m_hwnd;
        tool.uId = reinterpret_cast<UINT_PTR>(hwnd);
        tool.lpszText = const_cast<LPWSTR>(text);
        SendMessageW(m_tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }
}

void ExplorerWindow::Layout()
{
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const UINT dpi = GetDpiForWindow(m_hwnd);
    const int margin = Scale(6, dpi);
    const int gap = Scale(4, dpi);
    const int width = client.right - client.left;

    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ old = SelectObject(hdc, m_font);
    TEXTMETRICW metrics{};
    GetTextMetricsW(hdc, &metrics);
    SelectObject(hdc, old);
    ReleaseDC(m_hwnd, hdc);

    const int rowHeight = metrics.tmHeight + Scale(8, dpi);
    const int fieldWidth = std::max(0, width - 2 * margin);
    const int button = rowHeight;  // square, as in the find bar
    const int step = Scale(2, dpi);
    int y = margin;

    // A field with its toggles on the right.
    auto row = [&](HWND field, std::initializer_list<Option> options)
    {
        const int buttons = static_cast<int>(options.size());
        const int fieldRight = margin + std::max(0, fieldWidth - buttons * (button + step) - gap + step);
        PlaceControl(field, margin, y, std::max(0, fieldRight - margin), rowHeight);
        int x = fieldRight + gap;
        for (const Option option : options)
        {
            PlaceControl(m_options[option], x, y, button, rowHeight);
            x += button + step;
        }
        y += rowHeight + gap;
    };
    row(m_filter, { kFilterCase, kFilterRegex, kFlat });
    row(m_search, { kSearchCase, kSearchWord, kSearchRegex });
    const int statusHeight = metrics.tmHeight + Scale(4, dpi);
    PlaceControl(m_status, margin, y, fieldWidth, statusHeight);
    y += statusHeight + gap;
    MoveWindow(m_tree, 0, y, width, std::max(0, static_cast<int>(client.bottom) - y), TRUE);
}

void ExplorerWindow::ApplyTheme()
{
    for (HWND control : { m_filter, m_search, m_status, m_tips })
    {
        Theme::ApplyToControl(control);
    }
    for (HWND control : m_options)
    {
        Theme::ApplyToControl(control);
    }
    const Palette& colours = Theme::Colors();
    SetWindowTheme(m_tree, Theme::IsDark() ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    TreeView_SetBkColor(m_tree, colours.window);
    TreeView_SetTextColor(m_tree, colours.text);
    TreeView_SetLineColor(m_tree, colours.foldBack);
    if (HWND tips = TreeView_GetToolTips(m_tree))
    {
        Theme::ApplyToControl(tips);
    }
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

bool ExplorerWindow::IsOn(Option option) const noexcept
{
    return SendMessageW(m_options[option], BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void ExplorerWindow::Toggle(Option option)
{
    SendMessageW(m_options[option], BM_SETCHECK, IsOn(option) ? BST_UNCHECKED : BST_CHECKED, 0);
    SendMessageW(m_hwnd, WM_COMMAND, MAKEWPARAM(kIdOption + static_cast<int>(option), BN_CLICKED),
                 reinterpret_cast<LPARAM>(m_options[option]));
}

ExplorerScan::Query ExplorerWindow::MakeQuery() const
{
    ExplorerScan::Query query;
    query.roots = m_roots;
    query.names = Text(m_filter);
    query.namesRegex = IsOn(kFilterRegex);
    query.namesMatchCase = IsOn(kFilterCase);
    query.content = Text(m_search);
    query.contentRegex = IsOn(kSearchRegex);
    query.matchCase = IsOn(kSearchCase);
    query.wholeWord = IsOn(kSearchWord);
    return query;
}

void ExplorerWindow::FocusNext(HWND from, bool back)
{
    const HWND order[] = { m_filter, m_options[kFilterCase], m_options[kFilterRegex], m_options[kFlat],
                           m_search, m_options[kSearchCase], m_options[kSearchWord], m_options[kSearchRegex], m_tree };
    constexpr std::size_t count = std::size(order);
    std::size_t index = 0;
    while (index < count && order[index] != from)
    {
        ++index;
    }
    const std::size_t next = index == count ? 0 : (back ? index + count - 1 : index + 1) % count;
    if (order[next] == m_filter)
    {
        FocusFilter();
    }
    else if (order[next] == m_search)
    {
        FocusSearch();
    }
    else
    {
        SetFocus(order[next]);
    }
}

void ExplorerWindow::FocusFilter() const
{
    SetFocus(m_filter);
    SendMessageW(m_filter, EM_SETSEL, 0, -1);
}

void ExplorerWindow::FocusSearch() const
{
    SetFocus(m_search);
    SendMessageW(m_search, EM_SETSEL, 0, -1);
}

std::wstring ExplorerWindow::Text(HWND control) const
{
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(control)), L'\0');
    if (!text.empty())
    {
        GetWindowTextW(control, text.data(), static_cast<int>(text.size()) + 1);
    }
    return text;
}

// ---------------------------------------------------------------------------- the tree

ExplorerWindow::Node* ExplorerWindow::NodeOf(HTREEITEM item) const
{
    if (item == nullptr)
    {
        return nullptr;
    }
    TVITEMW data{};
    data.mask = TVIF_PARAM | TVIF_HANDLE;
    data.hItem = item;
    if (!TreeView_GetItem(m_tree, &data))
    {
        return nullptr;
    }
    return reinterpret_cast<Node*>(data.lParam);
}

int ExplorerWindow::IconOf(Kind kind, const std::wstring& name, bool open) const
{
    if (m_icons == nullptr || kind == Kind::Match || kind == Kind::Note)
    {
        return -1;  // no picture: an index the list does not have
    }
    const bool folder = kind == Kind::Folder || kind == Kind::ArchiveFolder;
    const std::wstring key = folder ? (open ? L"<open>" : L"<folder>") : Lower(fs::path(name).extension().wstring());
    if (const auto found = m_iconCache.find(key); found != m_iconCache.end())
    {
        return found->second;
    }
    SHFILEINFOW info{};
    const std::wstring sample = folder ? L"folder" : L"file" + key;
    SHGetFileInfoW(sample.c_str(), folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                   SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES | (open ? SHGFI_OPENICON : 0));
    m_iconCache.emplace(key, info.iIcon);
    return info.iIcon;
}

HTREEITEM ExplorerWindow::Insert(HTREEITEM parent, Kind kind, const std::wstring& text, fs::path file,
                                 std::wstring entry, bool expanded)
{
    auto node = std::make_unique<Node>();
    node->kind = kind;
    node->file = std::move(file);
    node->entry = std::move(entry);
    Node* raw = node.get();
    m_nodes.push_back(std::move(node));

    TVINSERTSTRUCTW insert{};
    insert.hParent = parent;
    insert.hInsertAfter = TVI_LAST;
    TVITEMEXW& item = insert.itemex;
    item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_STATE | TVIF_EXPANDEDIMAGE;
    item.pszText = const_cast<LPWSTR>(text.c_str());
    item.lParam = reinterpret_cast<LPARAM>(raw);
    item.iImage = IconOf(kind, text, false);
    item.iSelectedImage = item.iImage;
    item.iExpandedImage = IconOf(kind, text, true);
    item.state = expanded ? TVIS_EXPANDED : 0;
    item.stateMask = TVIS_EXPANDED;
    // Folders get their button before their items are read.
    if (kind == Kind::Folder || kind == Kind::Archive || kind == Kind::ArchiveFolder)
    {
        item.mask |= TVIF_CHILDREN;
        item.cChildren = 1;
    }
    return reinterpret_cast<HTREEITEM>(SendMessageW(m_tree, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&insert)));
}

const ExplorerWindow::Archive* ExplorerWindow::ArchiveOf(const fs::path& file)
{
    if (const auto found = m_archives.find(file); found != m_archives.end())
    {
        return found->second.get();
    }
    auto archive = std::make_shared<Archive>();
    archive->directory = Zip::ReadDirectory(file);
    archive->tree = Zip::BuildTree(archive->directory);
    const Archive* raw = archive.get();
    m_archives.emplace(file, std::move(archive));
    return raw;
}

void ExplorerWindow::Populate(HTREEITEM item)
{
    Node* node = NodeOf(item);
    if (node == nullptr || node->populated)
    {
        return;
    }
    node->populated = true;
    SendMessageW(m_tree, WM_SETREDRAW, FALSE, 0);
    switch (node->kind)
    {
    case Kind::Folder:        PopulateFolder(item, *node); break;
    case Kind::Archive:
    case Kind::ArchiveFolder: PopulateArchive(item, *node); break;
    default: break;
    }
    if (TreeView_GetChild(m_tree, item) == nullptr)
    {
        // Empty: no button any more.
        TVITEMW data{};
        data.mask = TVIF_CHILDREN | TVIF_HANDLE;
        data.hItem = item;
        data.cChildren = 0;
        TreeView_SetItem(m_tree, &data);
    }
    SendMessageW(m_tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(m_tree, nullptr, FALSE);
}

void ExplorerWindow::PopulateFolder(HTREEITEM item, const Node& node)
{
    struct Child
    {
        std::wstring name;
        bool folder = false;
    };
    std::vector<Child> children;
    const fs::path pattern = node.file / L"*";
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                                   FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE)
    {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND)
        {
            wchar_t* text = nullptr;
            FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                           nullptr, error, 0, reinterpret_cast<LPWSTR>(&text), 0, nullptr);
            std::wstring message = text != nullptr ? text : L"The folder could not be read.";
            LocalFree(text);
            while (!message.empty() && (message.back() == L'\n' || message.back() == L'\r'))
            {
                message.pop_back();
            }
            Insert(item, Kind::Note, message, {}, {}, false);
        }
        return;
    }
    do
    {
        const bool folder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0 ||
            (folder && SkippedFolder(data.cFileName)))
        {
            continue;
        }
        children.push_back({ data.cFileName, folder });
    } while (FindNextFileW(find, &data));
    FindClose(find);

    // Folders first, then as Explorer sorts: digits by their value.
    std::sort(children.begin(), children.end(),
              [](const Child& a, const Child& b)
              {
                  if (a.folder != b.folder)
                  {
                      return a.folder;
                  }
                  return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
              });
    std::size_t count = 0;
    for (const Child& child : children)
    {
        if (count++ == kMaxChildren)
        {
            Insert(item, Kind::Note,
                   L"… and " + Plural(children.size() - kMaxChildren, L"more item", L"more items") +
                       L"; the filter finds them",
                   {}, {}, false);
            break;
        }
        const Kind kind = child.folder ? Kind::Folder : Zip::HasArchiveExtension(child.name) ? Kind::Archive : Kind::File;
        Insert(item, kind, child.name, node.file / child.name, {}, false);
    }
}

void ExplorerWindow::PopulateArchive(HTREEITEM item, const Node& node)
{
    const Archive* archive = ArchiveOf(node.file);
    if (archive->directory.entries.empty())
    {
        Insert(item, Kind::Note, archive->directory.problem.empty() ? L"The archive is empty." : archive->directory.problem,
               {}, {}, false);
        return;
    }
    const int index = node.kind == Kind::Archive ? 0 : archive->tree.Find(node.entry);
    if (index < 0)
    {
        return;
    }
    const Zip::Tree::Node& folder = archive->tree.nodes[static_cast<std::size_t>(index)];
    std::size_t count = 0;
    for (const int child : folder.children)
    {
        if (count++ == kMaxChildren)
        {
            Insert(item, Kind::Note,
                   L"… and " + Plural(folder.children.size() - kMaxChildren, L"more item", L"more items") +
                       L"; the filter finds them",
                   {}, {}, false);
            break;
        }
        const Zip::Tree::Node& entry = archive->tree.nodes[static_cast<std::size_t>(child)];
        Insert(item, entry.folder ? Kind::ArchiveFolder : Kind::ArchiveFile, entry.name, node.file, entry.path, false);
    }
    if (node.kind == Kind::Archive && !archive->directory.problem.empty())
    {
        Insert(item, Kind::Note, archive->directory.problem, {}, {}, false);
    }
}

void ExplorerWindow::ShowRoots()
{
    m_selecting = true;
    SendMessageW(m_tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(m_tree);
    m_nodes.clear();
    m_extra.clear();
    m_anchor = nullptr;
    m_scanItems.clear();
    m_scanMode = false;
    for (const fs::path& root : m_roots)
    {
        std::error_code error;
        const bool folder = fs::is_directory(root, error);
        const bool exists = folder || fs::exists(root, error);
        const Kind kind = !exists ? Kind::Note : folder ? Kind::Folder : Zip::HasArchiveExtension(root) ? Kind::Archive : Kind::File;
        const HTREEITEM item = Insert(TVI_ROOT, kind, exists ? RootName(root) : root.wstring() + L" (not found)", root, {}, false);
        if (Node* node = NodeOf(item))
        {
            node->root = true;
        }
    }
    // A single root opens at once, as a folder opened in VS Code does.
    if (m_roots.size() == 1)
    {
        if (const HTREEITEM first = TreeView_GetRoot(m_tree))
        {
            TreeView_Expand(m_tree, first, TVE_EXPAND);
        }
    }
    SendMessageW(m_tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(m_tree, nullptr, TRUE);
    m_selecting = false;
    UpdateStatus();
}

void ExplorerWindow::SetRoots(std::vector<fs::path> roots)
{
    m_roots = std::move(roots);
    m_archives.clear();
    SaveSettings();
    Rebuild();
}

void ExplorerWindow::ShowClipboardFiles(const std::vector<fs::path>& paths)
{
    const bool browsable = std::any_of(paths.begin(), paths.end(),
                                       [](const fs::path& path)
                                       {
                                           std::error_code error;
                                           return fs::is_directory(path, error) || Zip::HasArchiveExtension(path);
                                       });
    if (!browsable || paths == m_roots)
    {
        return;
    }
    LOG_DETAILED_MESSAGE(Debug, L"Explorer shows the clipboard files", std::to_wstring(paths.size()) + L" item(s)");
    SetRoots(paths);
    s_rootsChosen = false;
}

void ExplorerWindow::OpenAtClipboardFiles(const std::vector<fs::path>& paths)
{
    if (paths.empty())
    {
        return;
    }
    const bool browsable = std::any_of(paths.begin(), paths.end(),
                                       [](const fs::path& path)
                                       {
                                           std::error_code error;
                                           return fs::is_directory(path, error) || Zip::HasArchiveExtension(path);
                                       });
    if (browsable)
    {
        // As if the explorer had been open when they were copied, unless roots were chosen by hand.
        if (!s_rootsChosen)
        {
            ShowClipboardFiles(paths);
        }
        return;
    }

    // Only files: the first one is shown where it is. In one of the roots the
    // roots stay; otherwise its folder becomes the root, unless the roots were
    // chosen by hand.
    const fs::path& file = paths.front();
    if (SelectPath(file))
    {
        return;
    }
    const fs::path folder = file.parent_path();
    std::error_code error;
    if (s_rootsChosen || folder.empty() || !fs::is_directory(folder, error))
    {
        return;
    }
    LOG_DETAILED_MESSAGE(Debug, L"Explorer opens the folder of the clipboard file", file.wstring());
    SetRoots({ folder });
    SelectPath(file);
}

bool ExplorerWindow::SelectPath(const fs::path& path)
{
    if (m_scanMode)
    {
        return false;  // filter or search: the tree shows hits, not the folders
    }
    for (HTREEITEM root = TreeView_GetRoot(m_tree); root != nullptr; root = TreeView_GetNextSibling(m_tree, root))
    {
        const Node* node = NodeOf(root);
        if (node == nullptr || !node->root)
        {
            continue;
        }
        const auto parts = PartsBelow(node->file, path);
        if (!parts || (!parts->empty() && node->kind != Kind::Folder))
        {
            continue;
        }

        // Down the folders, each opened on the way.
        HTREEITEM item = root;
        for (const std::wstring& part : *parts)
        {
            Populate(item);
            HTREEITEM found = nullptr;
            for (HTREEITEM child = TreeView_GetChild(m_tree, item); child != nullptr;
                 child = TreeView_GetNextSibling(m_tree, child))
            {
                const Node* entry = NodeOf(child);
                if (entry != nullptr && (entry->kind == Kind::Folder || entry->kind == Kind::File ||
                                         entry->kind == Kind::Archive) &&
                    SameName(entry->file.filename().wstring(), part))
                {
                    found = child;
                    break;
                }
            }
            if (found == nullptr)
            {
                return false;  // gone, or one of the folders that are skipped
            }
            TreeView_Expand(m_tree, item, TVE_EXPAND);
            item = found;
        }

        m_selecting = true;
        ClearExtraSelection();
        TreeView_SelectItem(m_tree, item);
        TreeView_EnsureVisible(m_tree, item);
        m_anchor = item;
        m_selecting = false;
        PostMessageW(m_hwnd, WM_APP_SHOW_SELECTION, 0, 0);
        return true;
    }
    return false;
}

void ExplorerWindow::RemoveRoot(HTREEITEM item)
{
    const Node* node = NodeOf(item);
    if (node == nullptr || !node->root)
    {
        MessageBeep(MB_OK);
        return;
    }
    std::vector<fs::path> roots = m_roots;
    std::erase(roots, node->file);
    SetRoots(std::move(roots));
}

// ---------------------------------------------------------------------------- filter and search

void ExplorerWindow::Rebuild()
{
    KillTimer(m_hwnd, kScanTimer);
    const std::wstring names = Text(m_filter);
    const std::wstring content = Text(m_search);
    if (names.empty() && content.empty())
    {
        CancelScan();
        ShowRoots();
        return;
    }
    std::wregex namesRegex;
    std::wregex contentRegex;
    std::wstring error;
    if (!ExplorerScan::Prepare(MakeQuery(), namesRegex, contentRegex, error))
    {
        CancelScan();
        SetStatus(error, true);  // the last result stays
        return;
    }
    StartScan();
}

void ExplorerWindow::CancelScan()
{
    m_scanStop.request_stop();
    m_scanning = false;
}

void ExplorerWindow::StartScan()
{
    CancelScan();
    m_scanStop = std::stop_source();
    const unsigned generation = ++m_generation;

    m_selecting = true;
    SendMessageW(m_tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(m_tree);
    SendMessageW(m_tree, WM_SETREDRAW, TRUE, 0);
    m_selecting = false;
    m_nodes.clear();
    m_extra.clear();
    m_anchor = nullptr;
    m_scanItems.clear();
    m_scanMode = true;
    m_scanning = true;
    m_summary = {};
    m_files = 0;
    m_matchCount = 0;
    UpdateStatus();

    ExplorerScan::Query query = MakeQuery();
    LOG_DETAILED_MESSAGE(Debug, L"Explorer scan", L"names: " + query.names + L", content: " + query.content);

    // Detached, as the file inspection: a hanging network share must not block anything.
    HWND hwnd = m_hwnd;
    std::thread([hwnd, generation, query = std::move(query), stop = m_scanStop.get_token()]
    {
        Log::NameCurrentThread(L"ExplorerScan");
        auto post = [hwnd](std::unique_ptr<ScanBatch> batch)
        {
            ScanBatch* raw = batch.release();
            if (!PostMessageW(hwnd, WM_APP_SCAN, 0, reinterpret_cast<LPARAM>(raw)))
            {
                delete raw;
            }
        };
        const ExplorerScan::Summary summary = ExplorerScan::Run(query, stop,
            [&](std::vector<ExplorerScan::Hit>&& hits)
            {
                auto batch = std::make_unique<ScanBatch>();
                batch->generation = generation;
                batch->hits = std::move(hits);
                post(std::move(batch));
            });
        if (!stop.stop_requested())
        {
            auto batch = std::make_unique<ScanBatch>();
            batch->generation = generation;
            batch->done = true;
            batch->summary = summary;
            post(std::move(batch));
        }
    }).detach();
}

void ExplorerWindow::OnScanBatch(std::unique_ptr<ScanBatch> batch)
{
    if (batch->generation != m_generation || !m_scanMode)
    {
        return;
    }
    if (!batch->hits.empty())
    {
        m_selecting = true;
        SendMessageW(m_tree, WM_SETREDRAW, FALSE, 0);
        for (const ExplorerScan::Hit& hit : batch->hits)
        {
            AddHit(hit);
        }
        SendMessageW(m_tree, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(m_tree, nullptr, FALSE);
        m_selecting = false;
    }
    if (batch->done)
    {
        m_scanning = false;
        m_summary = batch->summary;
    }
    UpdateStatus();
}

void ExplorerWindow::AddHit(const ExplorerScan::Hit& hit)
{
    if (hit.root >= m_roots.size())
    {
        return;
    }
    const fs::path& root = m_roots[hit.root];
    std::wstring key = std::to_wstring(hit.root) + L"|";

    // The root, opened; its items come from the hits.
    HTREEITEM parent = nullptr;
    if (const auto found = m_scanItems.find(key); found != m_scanItems.end())
    {
        parent = found->second;
    }
    else
    {
        std::error_code error;
        const Kind kind = fs::is_directory(root, error) ? Kind::Folder : Zip::HasArchiveExtension(root) ? Kind::Archive : Kind::File;
        parent = Insert(TVI_ROOT, kind, RootName(root), root, {}, true);
        if (Node* node = NodeOf(parent))
        {
            node->root = true;
            node->populated = true;
        }
        m_scanItems.emplace(key, parent);
    }

    const std::size_t none = static_cast<std::size_t>(-1);
    if (IsOn(kFlat) && !hit.parts.empty())
    {
        // The flat list: the item right below its root, its folder in grey behind the name.
        const bool inArchive = hit.archivePart != none && hit.archivePart + 1 < hit.parts.size();
        std::wstring folder;
        for (std::size_t index = 0; index + 1 < hit.parts.size(); ++index)
        {
            key += hit.parts[index] + L"/";
            folder += (folder.empty() ? L"" : L"\\") + hit.parts[index];
        }
        key += hit.parts.back() + L"/";
        if (const auto found = m_scanItems.find(key); found != m_scanItems.end())
        {
            parent = found->second;
        }
        else
        {
            const Kind kind = hit.folder ? (inArchive ? Kind::ArchiveFolder : Kind::Folder)
                            : hit.archive ? Kind::Archive
                            : inArchive ? Kind::ArchiveFile : Kind::File;
            const std::wstring& name = hit.parts.back();
            const std::wstring text = folder.empty() ? name : name + L"  " + folder;
            parent = Insert(parent, kind, text, hit.file, hit.entry, !hit.matches.empty());
            if (Node* node = NodeOf(parent))
            {
                node->detail = folder.empty() ? 0 : name.size();
            }
            m_scanItems.emplace(key, parent);
        }
    }
    std::wstring entry;
    for (std::size_t index = 0; index < hit.parts.size() && !IsOn(kFlat); ++index)
    {
        const bool last = index + 1 == hit.parts.size();
        const bool isArchive = hit.archivePart != none && index == hit.archivePart;
        const bool inArchive = hit.archivePart != none && index > hit.archivePart;
        key += hit.parts[index] + L"/";
        if (inArchive)
        {
            entry += hit.parts[index] + L"/";
        }
        if (const auto found = m_scanItems.find(key); found != m_scanItems.end())
        {
            parent = found->second;
            if (!last)
            {
                // Found by its name before, closed; now it leads to more: open, with only the hits.
                if (Node* node = NodeOf(parent); node != nullptr && !node->populated)
                {
                    node->populated = true;
                    TreeView_Expand(m_tree, parent, TVE_EXPAND);
                }
            }
            continue;
        }

        Kind kind = Kind::Folder;
        fs::path file;
        std::wstring itemEntry;
        if (last)
        {
            kind = hit.folder ? (inArchive ? Kind::ArchiveFolder : Kind::Folder)
                 : hit.archive ? Kind::Archive
                 : inArchive ? Kind::ArchiveFile : Kind::File;
            file = hit.file;
            itemEntry = hit.entry;
        }
        else
        {
            kind = isArchive ? Kind::Archive : inArchive ? Kind::ArchiveFolder : Kind::Folder;
            fs::path path = root;
            const std::size_t end = hit.archivePart != none && index >= hit.archivePart ? hit.archivePart : index;
            for (std::size_t part = 0; part <= end; ++part)
            {
                path /= hit.parts[part];
            }
            file = std::move(path);
            itemEntry = inArchive ? entry : std::wstring();
        }
        const bool opened = !last || !hit.matches.empty();
        parent = Insert(parent, kind, hit.parts[index], std::move(file), std::move(itemEntry), opened);
        if (Node* node = NodeOf(parent))
        {
            node->populated = !last;  // a folder found by its name opens with all its items
        }
        m_scanItems.emplace(key, parent);
    }

    if (hit.matches.empty())
    {
        if (!hit.folder)
        {
            ++m_files;
        }
        return;
    }
    ++m_files;
    if (hit.parts.empty())
    {
        TreeView_Expand(m_tree, parent, TVE_EXPAND);  // the root is the file
    }
    for (const ExplorerScan::Match& match : hit.matches)
    {
        const std::wstring number = std::to_wstring(match.line + 1) + L": ";
        const HTREEITEM item = Insert(parent, Kind::Match, number + match.preview, {}, {}, false);
        if (Node* node = NodeOf(item))
        {
            node->match = match;
            node->prefix = number.size();
        }
        ++m_matchCount;
    }
}

void ExplorerWindow::SetStatus(std::wstring text, bool error)
{
    m_statusError = error;
    SetWindowTextW(m_status, text.c_str());
    InvalidateRect(m_status, nullptr, TRUE);
}

void ExplorerWindow::UpdateStatus()
{
    if (!m_scanMode)
    {
        SetStatus(m_roots.empty() ? L"Copy a folder or a ZIP archive, drop one here, or right-click: Open folder"
                                  : Plural(m_roots.size(), L"root", L"roots") +
                                        L"; filter or search to see what matches",
                  false);
        return;
    }
    const bool searching = !Text(m_search).empty();
    std::wstring text;
    if (searching)
    {
        text = m_matchCount == 0 && !m_scanning ? std::wstring(L"No results")
                                                : Plural(m_matchCount, L"result", L"results") + L" in " +
                                                      Plural(m_files, L"file", L"files");
    }
    else
    {
        text = m_files == 0 && m_scanItems.size() <= m_roots.size() && !m_scanning
                   ? std::wstring(L"Nothing matches")
                   : Plural(m_files, L"file", L"files") + L" match";
    }
    if (m_scanning)
    {
        text += L" – searching…";
    }
    else if (m_summary.limited)
    {
        text += L" (limit reached: not all are shown)";
    }
    else if (searching)
    {
        text += L", " + Plural(m_summary.searched, L"file", L"files") + L" searched";
    }
    SetStatus(std::move(text), false);
}

// ---------------------------------------------------------------------------- selection

std::vector<HTREEITEM> ExplorerWindow::SelectedItems() const
{
    std::vector<HTREEITEM> items;
    if (const HTREEITEM caret = TreeView_GetSelection(m_tree))
    {
        items.push_back(caret);
    }
    for (const HTREEITEM item : m_extra)
    {
        if (std::find(items.begin(), items.end(), item) == items.end())
        {
            items.push_back(item);
        }
    }
    return items;
}

void ExplorerWindow::ClearExtraSelection()
{
    const HTREEITEM caret = TreeView_GetSelection(m_tree);
    for (const HTREEITEM item : m_extra)
    {
        if (item != caret)
        {
            TreeView_SetItemState(m_tree, item, 0, TVIS_SELECTED);
        }
    }
    m_extra.clear();
}

void ExplorerWindow::ToggleExtra(HTREEITEM item)
{
    if (item == TreeView_GetSelection(m_tree))
    {
        return;
    }
    if (const auto found = std::find(m_extra.begin(), m_extra.end(), item); found != m_extra.end())
    {
        m_extra.erase(found);
        TreeView_SetItemState(m_tree, item, 0, TVIS_SELECTED);
        return;
    }
    m_extra.push_back(item);
    TreeView_SetItemState(m_tree, item, TVIS_SELECTED, TVIS_SELECTED);
}

void ExplorerWindow::SelectRange(HTREEITEM to)
{
    const HTREEITEM from = m_anchor != nullptr ? m_anchor : TreeView_GetSelection(m_tree);
    ClearExtraSelection();
    if (from == nullptr)
    {
        return;
    }
    bool inside = false;
    for (HTREEITEM item = TreeView_GetRoot(m_tree); item != nullptr; item = TreeView_GetNextVisible(m_tree, item))
    {
        const bool edge = item == from || item == to;
        if (edge || inside)
        {
            m_extra.push_back(item);
            TreeView_SetItemState(m_tree, item, TVIS_SELECTED, TVIS_SELECTED);
        }
        if (edge && (from != to))
        {
            if (inside)
            {
                break;
            }
            inside = true;
        }
        else if (edge)
        {
            break;
        }
    }
}

std::optional<ExplorerItem> ExplorerWindow::ItemOf(HTREEITEM item) const
{
    const Node* node = NodeOf(item);
    if (node == nullptr)
    {
        return std::nullopt;
    }
    switch (node->kind)
    {
    case Kind::Folder:
    case Kind::File:
    case Kind::Archive:
        return ExplorerItem{ node->file, {} };
    case Kind::ArchiveFolder:
    case Kind::ArchiveFile:
        return ExplorerItem{ node->file, node->entry };
    case Kind::Match:
        return ItemOf(TreeView_GetParent(m_tree, item));
    default:
        return std::nullopt;
    }
}

ExplorerSelection ExplorerWindow::Selection() const
{
    ExplorerSelection selection;
    const std::vector<HTREEITEM> items = SelectedItems();
    for (const HTREEITEM item : items)
    {
        std::optional<ExplorerItem> chosen = ItemOf(item);
        if (!chosen)
        {
            continue;
        }
        const bool known = std::any_of(selection.items.begin(), selection.items.end(),
                                       [&](const ExplorerItem& other)
                                       { return other.file == chosen->file && other.entry == chosen->entry; });
        if (!known)
        {
            selection.items.push_back(std::move(*chosen));
        }
        const Node* node = NodeOf(item);
        if (items.size() == 1 && node != nullptr && node->kind == Kind::Match)
        {
            ExplorerReveal reveal;
            reveal.line = node->match.line;
            reveal.column = node->match.column;
            reveal.length = node->match.length;
            reveal.occurrence = node->match.occurrence;
            reveal.text = node->match.text;
            selection.reveal = std::move(reveal);
        }
    }
    return selection;
}

void ExplorerWindow::OpenSelection(bool focusMain)
{
    KillTimer(m_hwnd, kOpenTimer);
    const ExplorerSelection selection = Selection();
    if (selection.items.empty())
    {
        return;
    }
    SendMessageW(m_main, WM_EXPLORER_OPEN, 0, reinterpret_cast<LPARAM>(&selection));
    if (focusMain)
    {
        SetForegroundWindow(m_main);
        SetFocus(m_main);  // the text, see MainWindow's WM_SETFOCUS
    }
}

void ExplorerWindow::CopySelection()
{
    const ExplorerSelection selection = Selection();
    if (selection.items.empty())
    {
        MessageBeep(MB_OK);
        return;
    }
    SendMessageW(m_main, WM_EXPLORER_COPY, 0, reinterpret_cast<LPARAM>(&selection));
}

void ExplorerWindow::CopyPath()
{
    const ExplorerSelection selection = Selection();
    std::wstring text;
    for (const ExplorerItem& item : selection.items)
    {
        text += (text.empty() ? L"" : L"\r\n") + item.Title();
    }
    if (text.empty() || !SetClipboardTextContent(m_hwnd, text))
    {
        MessageBeep(MB_ICONWARNING);
    }
}

void ExplorerWindow::RevealInExplorer()
{
    const ExplorerSelection selection = Selection();
    if (selection.items.empty())
    {
        MessageBeep(MB_OK);
        return;
    }
    // An entry of an archive: the archive.
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(selection.items.front().file.c_str());
    if (item == nullptr || FAILED(SHOpenFolderAndSelectItems(item, 0, nullptr, 0)))
    {
        MessageBeep(MB_ICONWARNING);
    }
    if (item != nullptr)
    {
        ILFree(item);
    }
}

void ExplorerWindow::ChooseFolder()
{
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT);
    dialog->SetTitle(L"Open folder in the explorer");
    if (FAILED(dialog->Show(GetAncestor(m_hwnd, GA_ROOT))))
    {
        return;  // cancelled
    }
    Microsoft::WRL::ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count)))
    {
        return;
    }
    std::vector<fs::path> roots;
    for (DWORD index = 0; index < count; ++index)
    {
        Microsoft::WRL::ComPtr<IShellItem> item;
        wchar_t* path = nullptr;
        if (SUCCEEDED(items->GetItemAt(index, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        {
            roots.emplace_back(path);
            CoTaskMemFree(path);
        }
    }
    if (!roots.empty())
    {
        SetRoots(std::move(roots));
        s_rootsChosen = true;
    }
}

bool ExplorerWindow::HandleCommand(int id)
{
    const HWND focus = GetFocus();
    const bool inEdit = focus == m_filter || focus == m_search;
    switch (id)
    {
    case IDM_COPY:
        if (inEdit)
        {
            SendMessageW(focus, WM_COPY, 0, 0);
        }
        else
        {
            CopySelection();
        }
        return true;
    case IDM_SELECT_ALL:
        if (inEdit)
        {
            SendMessageW(focus, EM_SETSEL, 0, -1);
        }
        return true;
    case IDM_FIND:
        // From the tree, Ctrl+F finds in the file shown for the selection;
        // the main window falls back to the search field if no text is shown.
        if (focus == m_tree)
        {
            return false;
        }
        FocusSearch();
        return true;
    case IDM_WEB_RELOAD:  // F5
        m_archives.clear();
        Rebuild();
        return true;
    case IDM_CLOSE_WINDOW:
        // Ctrl+W in the explorer closes the explorer, not its main window.
        PostMessageW(m_main, WM_COMMAND, MAKEWPARAM(IDM_EXPLORER_CLOSE, 0), 0);
        return true;
    default:
        return false;
    }
}

// ---------------------------------------------------------------------------- messages

void ExplorerWindow::OnContextMenu(POINT screen)
{
    HTREEITEM item = nullptr;
    if (screen.x == -1 && screen.y == -1)
    {
        item = TreeView_GetSelection(m_tree);
        RECT rect{};
        if (item != nullptr && TreeView_GetItemRect(m_tree, item, &rect, TRUE))
        {
            screen = { rect.left, rect.bottom };
        }
        else
        {
            screen = {};
        }
        ClientToScreen(m_tree, &screen);
    }
    else
    {
        TVHITTESTINFO hit{};
        hit.pt = screen;
        ScreenToClient(m_tree, &hit.pt);
        item = TreeView_HitTest(m_tree, &hit);
        if (item != nullptr && (hit.flags & TVHT_ONITEM) != 0)
        {
            // Not part of the selection: it becomes the selection, without showing it.
            const std::vector<HTREEITEM> selected = SelectedItems();
            if (std::find(selected.begin(), selected.end(), item) == selected.end())
            {
                m_selecting = true;
                ClearExtraSelection();
                TreeView_SelectItem(m_tree, item);
                m_selecting = false;
            }
        }
        else
        {
            item = nullptr;
        }
    }

    const Node* node = NodeOf(item);
    const bool hasItem = node != nullptr && node->kind != Kind::Note;
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr)
    {
        return;
    }
    const UINT itemState = hasItem ? MF_ENABLED : MF_GRAYED;
    AppendMenuW(menu, MF_STRING | itemState, kMenuCopy, L"&Copy\tCtrl+C");
    AppendMenuW(menu, MF_STRING | itemState, kMenuCopyPath, L"Copy &path");
    AppendMenuW(menu, MF_STRING | itemState, kMenuReveal, L"Show in File &Explorer");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuOpenFolder, L"&Open folder...");
    AppendMenuW(menu, MF_STRING | (node != nullptr && node->root ? MF_ENABLED : MF_GRAYED), kMenuRemoveRoot,
                L"&Remove from the explorer");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuRefresh, L"Re&fresh\tF5");
    AppendMenuW(menu, MF_STRING, kMenuCollapse, L"Co&llapse all");
    const UINT command = static_cast<UINT>(
        TouchMenu::TrackPopup(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, m_hwnd));
    DestroyMenu(menu);
    switch (command)
    {
    case kMenuCopy:       CopySelection(); break;
    case kMenuCopyPath:   CopyPath(); break;
    case kMenuReveal:     RevealInExplorer(); break;
    case kMenuOpenFolder: ChooseFolder(); break;
    case kMenuRemoveRoot: RemoveRoot(item); break;
    case kMenuRefresh:    m_archives.clear(); Rebuild(); break;
    case kMenuCollapse:
        for (HTREEITEM root = TreeView_GetRoot(m_tree); root != nullptr; root = TreeView_GetNextSibling(m_tree, root))
        {
            TreeView_Expand(m_tree, root, TVE_COLLAPSE);
        }
        break;
    default: break;
    }
}

LRESULT ExplorerWindow::OnCustomDraw(NMTVCUSTOMDRAW& draw)
{
    switch (draw.nmcd.dwDrawStage)
    {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
    {
        const auto* node = reinterpret_cast<const Node*>(draw.nmcd.lItemlParam);
        if (node == nullptr)
        {
            break;
        }
        if (node->kind == Kind::Note)
        {
            draw.clrText = Theme::Colors().grayText;
            return CDRF_NEWFONT;
        }
        if ((node->kind == Kind::Match || node->detail != 0) && (draw.nmcd.uItemState & CDIS_SELECTED) == 0)
        {
            return CDRF_NOTIFYPOSTPAINT;
        }
        break;
    }
    case CDDS_ITEMPOSTPAINT:
    {
        // The line again, with the line number grey and the match marked, as VS Code shows it.
        const auto* node = reinterpret_cast<const Node*>(draw.nmcd.lItemlParam);
        const auto item = reinterpret_cast<HTREEITEM>(draw.nmcd.dwItemSpec);
        RECT rect{};
        if (node == nullptr || !TreeView_GetItemRect(m_tree, item, &rect, TRUE))
        {
            break;
        }
        const Palette& colours = Theme::Colors();
        HDC hdc = draw.nmcd.hdc;
        FillRect(hdc, &rect, Theme::Brush(colours.window));
        SetBkMode(hdc, TRANSPARENT);
        if (node->kind != Kind::Match)
        {
            // The flat list: the name, then its folder in grey.
            wchar_t buffer[MAX_PATH * 2]{};
            TVITEMW info{};
            info.mask = TVIF_TEXT;
            info.hItem = item;
            info.pszText = buffer;
            info.cchTextMax = static_cast<int>(std::size(buffer));
            TreeView_GetItem(m_tree, &info);
            const std::wstring_view text(buffer);
            const std::size_t split = std::min(node->detail, text.size());
            RECT part = rect;
            part.left += 2;
            SetTextColor(hdc, colours.text);
            DrawTextW(hdc, text.data(), static_cast<int>(split), &part,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SIZE extent{};
            GetTextExtentPoint32W(hdc, text.data(), static_cast<int>(split), &extent);
            part.left += extent.cx;
            SetTextColor(hdc, colours.grayText);
            DrawTextW(hdc, text.data() + split, static_cast<int>(text.size() - split), &part,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        }
        const std::wstring number = std::to_wstring(node->match.line + 1) + L": ";
        const std::wstring& preview = node->match.preview;
        const std::size_t start = std::min(node->match.previewStart, preview.size());
        const std::size_t length = std::min(node->match.length, preview.size() - start);
        const std::pair<std::wstring_view, int> parts[] = {
            { number, 0 },
            { std::wstring_view(preview).substr(0, start), 1 },
            { std::wstring_view(preview).substr(start, length), 2 },
            { std::wstring_view(preview).substr(start + length), 1 },
        };
        SetBkMode(hdc, TRANSPARENT);
        int x = rect.left + 2;
        for (const auto& [text, style] : parts)
        {
            if (text.empty() || x >= rect.right)
            {
                continue;
            }
            SIZE extent{};
            GetTextExtentPoint32W(hdc, text.data(), static_cast<int>(text.size()), &extent);
            RECT part{ x, rect.top, std::min<LONG>(rect.right, x + extent.cx), rect.bottom };
            if (style == 2)
            {
                FillRect(hdc, &part, Theme::Brush(colours.findMatch));
            }
            SetTextColor(hdc, style == 0 ? colours.grayText : colours.text);
            DrawTextW(hdc, text.data(), static_cast<int>(text.size()), &part,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            x += extent.cx;
        }
        break;
    }
    default:
        break;
    }
    return CDRF_DODEFAULT;
}

LRESULT ExplorerWindow::OnNotify(const NMHDR& header)
{
    if (header.hwndFrom != m_tree)
    {
        return 0;
    }
    switch (header.code)
    {
    case TVN_ITEMEXPANDINGW:
    {
        const auto& view = reinterpret_cast<const NMTREEVIEWW&>(header);
        if ((view.action & TVE_EXPAND) != 0)
        {
            Populate(view.itemNew.hItem);
        }
        return FALSE;
    }
    case TVN_SELCHANGEDW:
    {
        const auto& view = reinterpret_cast<const NMTREEVIEWW&>(header);
        if (m_selecting || (view.action != TVC_BYMOUSE && view.action != TVC_BYKEYBOARD))
        {
            return 0;
        }
        ClearExtraSelection();
        m_anchor = view.itemNew.hItem;
        SetTimer(m_hwnd, kOpenTimer, kOpenDelay, nullptr);
        return 0;
    }
    case TVN_DELETEITEMW:
    {
        const auto& view = reinterpret_cast<const NMTREEVIEWW&>(header);
        std::erase(m_extra, view.itemOld.hItem);
        if (m_anchor == view.itemOld.hItem)
        {
            m_anchor = nullptr;
        }
        return 0;
    }
    case TVN_GETINFOTIPW:
    {
        auto& tip = const_cast<NMTVGETINFOTIPW&>(reinterpret_cast<const NMTVGETINFOTIPW&>(header));
        const auto* node = reinterpret_cast<const Node*>(tip.lParam);
        std::wstring text;
        if (node != nullptr && node->kind != Kind::Match && node->kind != Kind::Note)
        {
            text = ExplorerItem{ node->file, node->entry }.Title();
        }
        else if (node != nullptr && node->kind == Kind::Match)
        {
            text = L"Line " + std::to_wstring(node->match.line + 1) + L", column " + std::to_wstring(node->match.column + 1);
        }
        if (!text.empty() && tip.pszText != nullptr && tip.cchTextMax > 0)
        {
            wcsncpy_s(tip.pszText, static_cast<std::size_t>(tip.cchTextMax), text.c_str(), _TRUNCATE);
        }
        return 0;
    }
    case NM_DBLCLK:
        OpenSelection(true);
        return 0;
    case NM_RETURN:
        OpenSelection(true);
        return TRUE;
    case NM_CUSTOMDRAW:
        return OnCustomDraw(const_cast<NMTVCUSTOMDRAW&>(reinterpret_cast<const NMTVCUSTOMDRAW&>(header)));
    default:
        return 0;
    }
}

LRESULT CALLBACK ExplorerWindow::EditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data)
{
    auto* window = reinterpret_cast<ExplorerWindow*>(data);
    const bool field = hwnd == window->m_filter || hwnd == window->m_search;
    if (message == WM_KEYDOWN && !field)
    {
        // A toggle: only the keys that move on; no dialog manager does it here.
        if (wParam == VK_TAB)
        {
            window->FocusNext(hwnd, GetKeyState(VK_SHIFT) < 0);
            return 0;
        }
        if (wParam == VK_ESCAPE)
        {
            SetFocus(window->m_main);
            return 0;
        }
    }
    else if (message == WM_KEYDOWN)
    {
        switch (wParam)
        {
        case VK_RETURN:
            window->Rebuild();
            return 0;
        case VK_ESCAPE:
            if (GetWindowTextLengthW(hwnd) > 0)
            {
                SetWindowTextW(hwnd, L"");  // EN_CHANGE runs the scan
            }
            else
            {
                SetFocus(window->m_main);
            }
            return 0;
        case VK_DOWN:
            if (hwnd == window->m_filter)
            {
                window->FocusSearch();
            }
            else
            {
                SetFocus(window->m_tree);
            }
            return 0;
        case VK_UP:
            if (hwnd == window->m_search)
            {
                window->FocusFilter();
                return 0;
            }
            break;
        case VK_TAB:
            window->FocusNext(hwnd, GetKeyState(VK_SHIFT) < 0);
            return 0;
        default:
            break;
        }
    }
    else if (message == WM_SYSKEYDOWN && field)
    {
        // As in the find bar: Alt and the letter of a toggle of this field.
        const bool filter = hwnd == window->m_filter;
        switch (wParam)
        {
        case 'C': window->Toggle(filter ? kFilterCase : kSearchCase); return 0;
        case 'R': window->Toggle(filter ? kFilterRegex : kSearchRegex); return 0;
        case 'W':
            if (!filter)
            {
                window->Toggle(kSearchWord);
                return 0;
            }
            break;
        case 'L': window->Toggle(kFlat); return 0;
        default: break;
        }
    }
    else if (message == WM_CHAR && field && (wParam == L'\r' || wParam == L'\x1B' || wParam == L'\t'))
    {
        return 0;  // no beep
    }
    else if (message == WM_NCDESTROY)
    {
        RemoveWindowSubclass(hwnd, EditProc, 0);
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK ExplorerWindow::TreeProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data)
{
    auto* window = reinterpret_cast<ExplorerWindow*>(data);
    switch (message)
    {
    case WM_LBUTTONDOWN:
    {
        TVHITTESTINFO hit{};
        hit.pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        const HTREEITEM item = TreeView_HitTest(hwnd, &hit);
        if (item == nullptr || (hit.flags & TVHT_ONITEM) == 0)
        {
            break;
        }
        const bool control = (wParam & MK_CONTROL) != 0;
        const bool shift = (wParam & MK_SHIFT) != 0;
        if (control || shift)
        {
            // More than one item, as in Explorer; the caret stays where it is.
            SetFocus(hwnd);
            if (control)
            {
                window->ToggleExtra(item);
                window->m_anchor = item;
            }
            else
            {
                window->SelectRange(item);
            }
            SetTimer(window->m_hwnd, kOpenTimer, kOpenDelay, nullptr);
            return 0;
        }
        // A plain click: one item again. On the caret itself no selection change comes.
        const bool hadExtra = !window->m_extra.empty();
        window->ClearExtraSelection();
        window->m_anchor = item;
        if (hadExtra && item == TreeView_GetSelection(hwnd))
        {
            SetTimer(window->m_hwnd, kOpenTimer, kOpenDelay, nullptr);
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_TAB)
        {
            window->FocusNext(hwnd, GetKeyState(VK_SHIFT) < 0);
            return 0;
        }
        if (wParam == VK_ESCAPE)
        {
            SetFocus(window->m_main);
            return 0;
        }
        break;
    case WM_GETDLGCODE:
        return DLGC_WANTALLKEYS | DefSubclassProc(hwnd, message, wParam, lParam);
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, TreeProc, 0);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT ExplorerWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_CREATE:
        return OnCreate() ? 0 : -1;

    case WM_DESTROY:
        OnDestroy();
        return 0;

    case WM_SIZE:
        Layout();
        return 0;

    case WM_SETFOCUS:
        FocusFilter();
        return 0;

    case WM_DPICHANGED_AFTERPARENT:
        CreateControls();
        Layout();
        return 0;

    case WM_TIMER:
        if (wParam == kScanTimer)
        {
            Rebuild();
        }
        else if (wParam == kOpenTimer)
        {
            OpenSelection(false);
        }
        return 0;

    case WM_APP_SCAN:
        OnScanBatch(std::unique_ptr<ScanBatch>(reinterpret_cast<ScanBatch*>(lParam)));
        return 0;

    case WM_APP_SHOW_SELECTION:
        if (const HTREEITEM item = TreeView_GetSelection(m_tree))
        {
            TreeView_EnsureVisible(m_tree, item);
        }
        return 0;

    case WM_COMMAND:
    {
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);
        if ((id == kIdFilter || id == kIdSearch) && code == EN_CHANGE)
        {
            SetTimer(m_hwnd, kScanTimer, kScanDelay, nullptr);
            return 0;
        }
        if (id >= kIdOption && id < kIdOption + static_cast<int>(kOptionCount) && code == BN_CLICKED)
        {
            SaveSettings();
            // Only what the toggle changes: the filter's for the filter, the list for either.
            const auto option = static_cast<Option>(id - kIdOption);
            const bool filterOption = option == kFilterCase || option == kFilterRegex;
            const bool searchOption = option == kSearchCase || option == kSearchWord || option == kSearchRegex;
            if ((filterOption && GetWindowTextLengthW(m_filter) > 0) ||
                (searchOption && GetWindowTextLengthW(m_search) > 0) ||
                (option == kFlat && m_scanMode))
            {
                Rebuild();
            }
            return 0;
        }
        break;
    }

    case WM_NOTIFY:
        return OnNotify(*reinterpret_cast<const NMHDR*>(lParam));

    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wParam) == m_tree)
        {
            OnContextMenu({ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) });
            return 0;
        }
        break;

    case WM_DROPFILES:
    {
        auto drop = reinterpret_cast<HDROP>(wParam);
        std::vector<fs::path> roots;
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT index = 0; index < count; ++index)
        {
            const UINT length = DragQueryFileW(drop, index, nullptr, 0);
            std::wstring path(length, L'\0');
            DragQueryFileW(drop, index, path.data(), length + 1);
            roots.emplace_back(std::move(path));
        }
        DragFinish(drop);
        if (!roots.empty())
        {
            SetRoots(std::move(roots));
            s_rootsChosen = true;
        }
        return 0;
    }

    case WM_CTLCOLORSTATIC:
        if (reinterpret_cast<HWND>(lParam) == m_status)
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            const Palette& colours = Theme::Colors();
            SetTextColor(hdc, m_statusError ? colours.error : colours.faceText);
            SetBkColor(hdc, colours.face);
            return reinterpret_cast<LRESULT>(Theme::Brush(colours.face));
        }
        [[fallthrough]];
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
        if (LRESULT brush = 0; Theme::HandleCtlColor(message, wParam, brush))
        {
            return brush;
        }
        break;

    case WM_ERASEBKGND:
    {
        RECT client{};
        GetClientRect(m_hwnd, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, Theme::Brush(Theme::Colors().face));
        return 1;
    }

    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETNONCLIENTMETRICS)
        {
            CreateControls();
            Layout();
        }
        break;

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, message, wParam, lParam);
}
