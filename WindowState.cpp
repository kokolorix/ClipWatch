/**
 * @file WindowState.cpp
 * @brief Implementation of the window state persistence.
 */

#include "pch.h"
#include "framework.h"
#include "WindowState.h"
#include "Json.h"
#include "PdfPreview.h"

#include <ShlObj.h>
#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <utility>

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")

namespace
{
    /// Sub directory below %LOCALAPPDATA% used for all ClipWatch settings.
    constexpr wchar_t kSettingsFolder[] = L"ClipWatch";

    /// File name of the window state file.
    constexpr wchar_t kSettingsFile[] = L"window.json";

    /// Smallest window size accepted from the settings file, in pixels.
    constexpr int kMinWindowWidth  = 200;
    constexpr int kMinWindowHeight = 150;

    /// Sentinel for "no value in the settings file".
    constexpr int kMissing = std::numeric_limits<int>::min();

    /// The hotkey text is ASCII (GlobalHotkey::Format); the JSON strings are UTF-8.
    std::string ToAscii(const std::wstring& text)
    {
        std::string result;
        result.reserve(text.size());
        for (const wchar_t c : text)
        {
            result += c < 0x80 ? static_cast<char>(c) : '?';
        }
        return result;
    }

    std::wstring FromAscii(const std::string& text)
    {
        std::wstring result;
        result.reserve(text.size());
        for (const char c : text)
        {
            result += static_cast<wchar_t>(static_cast<unsigned char>(c));
        }
        return result;
    }

    /// XPath expressions may contain any character; the JSON strings are UTF-8.
    std::string Utf8FromWide(const std::wstring& text)
    {
        if (text.empty())
        {
            return {};
        }
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                             nullptr, nullptr);
        std::string result(static_cast<std::size_t>(std::max(size, 0)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr,
                            nullptr);
        return result;
    }

    std::wstring WideFromUtf8(const std::string& text)
    {
        if (text.empty())
        {
            return {};
        }
        const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring result(static_cast<std::size_t>(std::max(size, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
        return result;
    }

    /// Names of XPathInput in the settings file.
    constexpr std::pair<XPathInput, const char*> kXPathInputNames[] = {
        { XPathInput::Auto, "auto" }, { XPathInput::Xml, "xml" }, { XPathInput::Json, "json" }, { XPathInput::Text, "text" },
    };

    /// Names of DockSide in the settings file.
    constexpr std::pair<DockSide, const char*> kDockSideNames[] = {
        { DockSide::Left, "left" }, { DockSide::Top, "top" }, { DockSide::Right, "right" }, { DockSide::Bottom, "bottom" },
    };

    /// Expressions read from the file at most; FilterWindow keeps fewer.
    constexpr std::size_t kMaxXPathHistory = 100;

    /// Reads the geometry below @p prefix ("window", "xpath.window"); @p state is unchanged if it is incomplete.
    bool ReadGeometry(const Json::Value& document, const std::string& prefix, WindowState& state)
    {
        WindowState loaded;
        loaded.x         = document.GetInt(prefix + ".x", kMissing);
        loaded.y         = document.GetInt(prefix + ".y", kMissing);
        loaded.width     = document.GetInt(prefix + ".width", kMissing);
        loaded.height    = document.GetInt(prefix + ".height", kMissing);
        loaded.maximized = document.GetBoolean(prefix + ".maximized", false);

        if (loaded.x == kMissing || loaded.y == kMissing ||
            loaded.width == kMissing || loaded.height == kMissing)
        {
            return false;
        }

        if (loaded.width < kMinWindowWidth || loaded.height < kMinWindowHeight)
        {
            return false;
        }

        state = loaded;
        return true;
    }

    /// Writes the geometry into the object @p target.
    void WriteGeometry(Json::Value& target, const WindowState& state)
    {
        target.Set("x", state.x);
        target.Set("y", state.y);
        target.Set("width", state.width);
        target.Set("height", state.height);
        target.Set("maximized", state.maximized);
    }
}

std::filesystem::path GetSettingsFilePath()
{
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &folder)))
    {
        return {};
    }

    std::filesystem::path path(folder);
    CoTaskMemFree(folder);

    path /= kSettingsFolder;
    path /= kSettingsFile;
    return path;
}

bool LoadWindowState(WindowState& state)
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return false;
    }

    const Json::ParseResult document = Json::ParseFile(path);
    if (!document)
    {
        return false;
    }

    return ReadGeometry(document.value, "window", state);
}
/**
 * 
 */
bool SaveWindowState(const WindowState& state)
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return false;
    }

    // Keep unrelated settings that may already live in the file.
    Json::ParseResult document = Json::ParseFile(path);
    Json::Value root = document ? std::move(document.value) : Json::Value();
    if (!root.IsObject())
    {
        root = Json::Value::Object{};
    }

    Json::Value* window = root.Find("window");
    if (window == nullptr || !window->IsObject())
    {
        window = &root.Set("window", Json::Value::Object{});
    }

    WriteGeometry(*window, state);

    return Json::SaveFile(path, root);
}

ViewSettings LoadViewSettings()
{
    ViewSettings settings;

    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return settings;
    }

    const Json::ParseResult document = Json::ParseFile(path);
    if (document)
    {
        settings.formatting = document.value.GetBoolean("view.formatting", settings.formatting);
        settings.webPages   = document.value.GetBoolean("view.webPages", settings.webPages);
        settings.wordWrap   = document.value.GetBoolean("view.wordWrap", settings.wordWrap);
        settings.miniMap    = document.value.GetBoolean("view.miniMap", settings.miniMap);
        settings.miniMapWidth = document.value.GetInt("view.miniMapWidth", settings.miniMapWidth);
        settings.statusBar  = document.value.GetBoolean("view.statusBar", settings.statusBar);
        SymbolOptions& symbols = settings.symbols;
        symbols.spaceTab     = document.value.GetBoolean("view.showSpaceTab", symbols.spaceTab);
        symbols.endOfLine    = document.value.GetBoolean("view.showEndOfLine", symbols.endOfLine);
        symbols.nonPrinting  = document.value.GetBoolean("view.showNonPrinting", symbols.nonPrinting);
        symbols.controlChars = document.value.GetBoolean("view.showControlChars", symbols.controlChars);
        symbols.indentGuide  = document.value.GetBoolean("view.showIndentGuide", symbols.indentGuide);
        symbols.wrapSymbol   = document.value.GetBoolean("view.showWrapSymbol", symbols.wrapSymbol);
        settings.tabWidth   = document.value.GetInt("view.tabWidth", settings.tabWidth);
        settings.toolbarLabels = document.value.GetBoolean("view.toolbarLabels", settings.toolbarLabels);
        settings.zoom       = document.value.GetInt("view.zoom", settings.zoom);
        settings.singleInstance = document.value.GetBoolean("view.singleInstance", settings.singleInstance);
        settings.startInTray = document.value.GetBoolean("view.startInTray", settings.startInTray);
        settings.trayNotifications = document.value.GetBoolean("view.trayNotifications", settings.trayNotifications);
        settings.checkForUpdates = document.value.GetBoolean("view.checkForUpdates", settings.checkForUpdates);
        settings.closeToTray = document.value.GetBoolean("view.closeToTray", settings.closeToTray);
        settings.minimizeToTray = document.value.GetBoolean("view.minimizeToTray", settings.minimizeToTray);
        settings.guidBraces = document.value.GetBoolean("view.guidBraces", settings.guidBraces);
        settings.guidUppercase = document.value.GetBoolean("view.guidUppercase", settings.guidUppercase);
        // Any number in range is accepted, not only those the menu offers.
        settings.pdfPreviewPages = static_cast<unsigned>(std::clamp(
            document.value.GetInt("view.pdfPreviewPages", static_cast<int>(settings.pdfPreviewPages)), 0,
            static_cast<int>(kMaxPdfPreviewPages)));
        settings.hotkey.enabled = document.value.GetBoolean("view.hotkeyEnabled", settings.hotkey.enabled);
        // Unreadable text (edited by hand) keeps the default combination.
        GlobalHotkey::Parse(FromAscii(document.value.GetString("view.hotkey", ToAscii(GlobalHotkey::Format(settings.hotkey)))),
                            settings.hotkey);
        settings.theme      = Theme::ModeFromName(document.value.GetString("view.theme", Theme::ModeName(settings.theme)),
                                                  settings.theme);
        {
            // Anything else (edited by hand) keeps the default.
            const std::string touch = document.value.GetString("view.touchMode", "auto");
            settings.touchMode = touch == "on" ? TouchMode::On : touch == "off" ? TouchMode::Off : TouchMode::Automatic;
        }

        if (const Json::Value* docks = document.value.FindPath("view.hiddenDocks"))
        {
            if (const Json::Value::Array* list = docks->AsArray())
            {
                settings.hiddenDocks = 0;
                for (const Json::Value& item : *list)
                {
                    const std::string* name = item.AsString();
                    for (const auto& [value, sideName] : kDockSideNames)
                    {
                        if (name != nullptr && *name == sideName)
                        {
                            settings.hiddenDocks |= 1u << static_cast<unsigned>(value);
                        }
                    }
                }
            }
        }

        // A list of level numbers, readable in the file: [ 2, 3 ].
        if (const Json::Value* levels = document.value.FindPath("view.foldedLevels"))
        {
            if (const Json::Value::Array* list = levels->AsArray())
            {
                settings.foldedLevels = 0;
                for (const Json::Value& item : *list)
                {
                    const std::optional<double> level = item.AsNumber();
                    if (level && *level >= 1 && *level <= 31)
                    {
                        settings.foldedLevels |= 1u << (static_cast<int>(*level) - 1);
                    }
                }
            }
        }
    }
    return settings;
}

bool SaveViewSettings(const ViewSettings& settings)
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return false;
    }

    // Keep the window geometry and anything else already in the file.
    Json::ParseResult document = Json::ParseFile(path);
    Json::Value root = document ? std::move(document.value) : Json::Value();
    if (!root.IsObject())
    {
        root = Json::Value::Object{};
    }

    Json::Value* view = root.Find("view");
    if (view == nullptr || !view->IsObject())
    {
        view = &root.Set("view", Json::Value::Object{});
    }

    view->Set("formatting", settings.formatting);
    view->Set("webPages", settings.webPages);
    view->Set("wordWrap", settings.wordWrap);
    view->Set("miniMap", settings.miniMap);
    view->Set("miniMapWidth", settings.miniMapWidth);
    view->Set("statusBar", settings.statusBar);
    view->Set("showSpaceTab", settings.symbols.spaceTab);
    view->Set("showEndOfLine", settings.symbols.endOfLine);
    view->Set("showNonPrinting", settings.symbols.nonPrinting);
    view->Set("showControlChars", settings.symbols.controlChars);
    view->Set("showIndentGuide", settings.symbols.indentGuide);
    view->Set("showWrapSymbol", settings.symbols.wrapSymbol);
    view->Set("tabWidth", settings.tabWidth);
    view->Set("toolbarLabels", settings.toolbarLabels);
    view->Set("zoom", settings.zoom);
    view->Set("theme", Theme::ModeName(settings.theme));
    view->Set("touchMode", settings.touchMode == TouchMode::On    ? "on"
                           : settings.touchMode == TouchMode::Off ? "off"
                                                                  : "auto");
    view->Set("singleInstance", settings.singleInstance);
    view->Set("startInTray", settings.startInTray);
    view->Set("trayNotifications", settings.trayNotifications);
    view->Set("checkForUpdates", settings.checkForUpdates);
    view->Set("closeToTray", settings.closeToTray);
    view->Set("minimizeToTray", settings.minimizeToTray);
    view->Set("pdfPreviewPages", static_cast<int>(settings.pdfPreviewPages));
    view->Set("guidBraces", settings.guidBraces);
    view->Set("guidUppercase", settings.guidUppercase);
    view->Set("hotkey", ToAscii(GlobalHotkey::Format(settings.hotkey)));
    view->Set("hotkeyEnabled", settings.hotkey.enabled);

    Json::Value::Array levels;
    for (int level = 1; level <= 31; ++level)
    {
        if ((settings.foldedLevels & (1u << (level - 1))) != 0)
        {
            levels.emplace_back(level);
        }
    }
    view->Set("foldedLevels", std::move(levels));

    Json::Value::Array docks;
    for (const auto& [value, name] : kDockSideNames)
    {
        if ((settings.hiddenDocks & (1u << static_cast<unsigned>(value))) != 0)
        {
            docks.emplace_back(name);
        }
    }
    view->Set("hiddenDocks", std::move(docks));

    return Json::SaveFile(path, root);
}

namespace
{
    /// Reads "dock", "dockSize", "floating" and "window" below @p prefix ("xpath", "explorer").
    void ReadDock(const Json::Value& document, const std::string& prefix, DockState& dock)
    {
        ReadGeometry(document, prefix + ".window", dock.window);
        const std::string side = document.GetString(prefix + ".dock", "");
        for (const auto& [value, name] : kDockSideNames)
        {
            if (side == name)
            {
                dock.side = value;
            }
        }
        dock.size = std::clamp(document.GetInt(prefix + ".dockSize", dock.size), 0, 10000);
        dock.floating = document.GetBoolean(prefix + ".floating", dock.floating);
    }

    /// Writes what ReadDock reads into the object @p target.
    void WriteDock(Json::Value& target, const DockState& dock)
    {
        for (const auto& [value, name] : kDockSideNames)
        {
            if (dock.side == value)
            {
                target.Set("dock", name);
            }
        }
        target.Set("dockSize", dock.size);
        target.Set("floating", dock.floating);
        if (dock.window.HasGeometry())
        {
            WriteGeometry(target.Set("window", Json::Value::Object{}), dock.window);
        }
    }

    /// The settings file's root object, with everything in it; an empty object if there is none.
    Json::Value LoadRoot(const std::filesystem::path& path)
    {
        Json::ParseResult document = Json::ParseFile(path);
        Json::Value root = document ? std::move(document.value) : Json::Value();
        if (!root.IsObject())
        {
            root = Json::Value::Object{};
        }
        return root;
    }
}

ExplorerSettings LoadExplorerSettings()
{
    ExplorerSettings settings;
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return settings;
    }
    const Json::ParseResult document = Json::ParseFile(path);
    if (!document)
    {
        return settings;
    }
    settings.matchCase = document.value.GetBoolean("explorer.matchCase", settings.matchCase);
    settings.filterRegex = document.value.GetBoolean("explorer.filterRegex", settings.filterRegex);
    settings.filterMatchCase = document.value.GetBoolean("explorer.filterMatchCase", settings.filterMatchCase);
    settings.flat = document.value.GetBoolean("explorer.flat", settings.flat);
    settings.wholeWord = document.value.GetBoolean("explorer.wholeWord", settings.wholeWord);
    settings.searchRegex = document.value.GetBoolean("explorer.searchRegex", settings.searchRegex);
    settings.open = document.value.GetBoolean("explorer.open", settings.open);
    ReadDock(document.value, "explorer", settings.dock);
    if (const Json::Value* roots = document.value.FindPath("explorer.roots"))
    {
        if (const Json::Value::Array* list = roots->AsArray())
        {
            for (const Json::Value& item : *list)
            {
                if (const std::string* root = item.AsString(); root != nullptr && !root->empty())
                {
                    settings.roots.emplace_back(WideFromUtf8(*root));
                }
            }
        }
    }
    return settings;
}

bool SaveExplorerSettings(const ExplorerSettings& settings)
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return false;
    }
    // Keep the window geometry, the view settings and anything else in the file.
    Json::Value root = LoadRoot(path);
    Json::Value& explorer = root.Set("explorer", Json::Value::Object{});
    Json::Value::Array roots;
    for (const std::filesystem::path& item : settings.roots)
    {
        roots.emplace_back(Utf8FromWide(item.wstring()));
    }
    explorer.Set("roots", std::move(roots));
    explorer.Set("matchCase", settings.matchCase);
    explorer.Set("filterRegex", settings.filterRegex);
    explorer.Set("filterMatchCase", settings.filterMatchCase);
    explorer.Set("flat", settings.flat);
    explorer.Set("wholeWord", settings.wholeWord);
    explorer.Set("searchRegex", settings.searchRegex);
    explorer.Set("open", settings.open);
    WriteDock(explorer, settings.dock);
    return Json::SaveFile(path, root);
}

TranslationSettings LoadTranslationSettings()
{
    TranslationSettings settings;
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return settings;
    }
    const Json::ParseResult document = Json::ParseFile(path);
    if (!document)
    {
        return settings;
    }
    if (const std::string language = document.value.GetString("translation.language", ""); !language.empty())
    {
        settings.language = WideFromUtf8(language);
    }
    if (const std::string model = document.value.GetString("translation.model", ""); !model.empty())
    {
        settings.model = WideFromUtf8(model);
    }
    ReadDock(document.value, "translation", settings.dock);
    return settings;
}

bool SaveTranslationSettings(const TranslationSettings& settings)
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return false;
    }
    // Keep the window geometry, the view settings and anything else in the file.
    Json::Value root = LoadRoot(path);
    Json::Value& translation = root.Set("translation", Json::Value::Object{});
    translation.Set("language", Utf8FromWide(settings.language));
    translation.Set("model", Utf8FromWide(settings.model));
    WriteDock(translation, settings.dock);
    return Json::SaveFile(path, root);
}

std::wstring LoadClaudeUsageAddress()
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return kClaudeUsageAddress;
    }
    const Json::ParseResult document = Json::ParseFile(path);
    if (document)
    {
        if (const std::string address = document.value.GetString("claudeUsage.address", ""); !address.empty())
        {
            return WideFromUtf8(address);
        }
    }
    return kClaudeUsageAddress;
}

bool SaveClaudeUsageAddress(const std::wstring& address)
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return false;
    }
    Json::Value root = LoadRoot(path);
    Json::Value& usage = root.Set("claudeUsage", Json::Value::Object{});
    usage.Set("address", Utf8FromWide(address));
    return Json::SaveFile(path, root);
}

XPathSettings LoadXPathSettings()
{
    XPathSettings settings;

    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return settings;
    }

    const Json::ParseResult document = Json::ParseFile(path);
    if (!document)
    {
        return settings;
    }

    settings.anyNamespace = document.value.GetBoolean("xpath.anyNamespace", settings.anyNamespace);
    ReadGeometry(document.value, "xpath.window", settings.dock.window);
    const std::string side = document.value.GetString("xpath.dock", "right");
    for (const auto& [value, name] : kDockSideNames)
    {
        if (side == name)
        {
            settings.dock.side = value;
        }
    }
    settings.dock.size = std::clamp(document.value.GetInt("xpath.dockSize", 0), 0, 10000);
    settings.dock.floating = document.value.GetBoolean("xpath.floating", false);
    const std::string input = document.value.GetString("xpath.input", "auto");
    for (const auto& [value, name] : kXPathInputNames)
    {
        if (input == name)
        {
            settings.input = value;
        }
    }
    if (const Json::Value* history = document.value.FindPath("xpath.history"))
    {
        if (const Json::Value::Array* list = history->AsArray())
        {
            for (const Json::Value& item : *list)
            {
                const std::string* expression = item.AsString();
                if (expression != nullptr && !expression->empty() && settings.history.size() < kMaxXPathHistory)
                {
                    settings.history.push_back(WideFromUtf8(*expression));
                }
            }
        }
    }
    return settings;
}

bool SaveXPathSettings(const XPathSettings& settings)
{
    const std::filesystem::path path = GetSettingsFilePath();
    if (path.empty())
    {
        return false;
    }

    // Keep the window geometry, the view settings and anything else in the file.
    Json::ParseResult document = Json::ParseFile(path);
    Json::Value root = document ? std::move(document.value) : Json::Value();
    if (!root.IsObject())
    {
        root = Json::Value::Object{};
    }

    Json::Value* xpath = root.Find("xpath");
    if (xpath == nullptr || !xpath->IsObject())
    {
        xpath = &root.Set("xpath", Json::Value::Object{});
    }

    for (const auto& [value, name] : kXPathInputNames)
    {
        if (settings.input == value)
        {
            xpath->Set("input", name);
        }
    }
    xpath->Set("anyNamespace", settings.anyNamespace);

    Json::Value::Array history;
    for (const std::wstring& expression : settings.history)
    {
        history.emplace_back(Utf8FromWide(expression));
    }
    xpath->Set("history", std::move(history));

    for (const auto& [value, name] : kDockSideNames)
    {
        if (settings.dock.side == value)
        {
            xpath->Set("dock", name);
        }
    }
    xpath->Set("dockSize", settings.dock.size);
    xpath->Set("floating", settings.dock.floating);
    if (settings.dock.window.HasGeometry())
    {
        WriteGeometry(xpath->Set("window", Json::Value::Object{}), settings.dock.window);
    }

    return Json::SaveFile(path, root);
}

bool CaptureWindowState(HWND hWnd, WindowState& state)
{
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);

    if (!GetWindowPlacement(hWnd, &placement))
    {
        return false;
    }

    const RECT& normal = placement.rcNormalPosition;

    state.x         = normal.left;
    state.y         = normal.top;
    state.width     = normal.right - normal.left;
    state.height    = normal.bottom - normal.top;
    // IsZoomed: a hidden window (in the tray) reports SW_HIDE.
    state.maximized = (placement.showCmd == SW_SHOWMAXIMIZED) || IsZoomed(hWnd) ||
                      ((placement.flags & WPF_RESTORETOMAXIMIZED) != 0);

    return state.width > 0 && state.height > 0;
}

void ClampToVisibleArea(WindowState& state)
{
    if (!state.HasGeometry())
    {
        return;
    }

    const RECT bounds{ state.x,
                       state.y,
                       state.x + state.width,
                       state.y + state.height };

    HMONITOR monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &info))
    {
        return;
    }

    // RECT members are LONG; std::clamp needs all three arguments to have the
    // same type, so the work area is converted to int once.
    const int workLeft   = static_cast<int>(info.rcWork.left);
    const int workTop    = static_cast<int>(info.rcWork.top);
    const int workRight  = static_cast<int>(info.rcWork.right);
    const int workBottom = static_cast<int>(info.rcWork.bottom);

    // std::clamp requires lo <= hi, so the upper bounds are widened for work
    // areas that are smaller than the accepted minimum window size.
    state.width  = std::clamp(state.width, kMinWindowWidth,
                              std::max(kMinWindowWidth, workRight - workLeft));
    state.height = std::clamp(state.height, kMinWindowHeight,
                              std::max(kMinWindowHeight, workBottom - workTop));

    state.x = std::clamp(state.x, workLeft, std::max(workLeft, workRight - state.width));
    state.y = std::clamp(state.y, workTop, std::max(workTop, workBottom - state.height));
}
