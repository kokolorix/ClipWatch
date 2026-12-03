/**
 * @file CodeTouch.cpp
 * @brief Touch in CodeWindow: scrolling, long press selection with grippers, the touch bar.
 *
 * Scintilla knows only the mouse; Windows turns a finger into mouse messages
 * unless the window handles the WM_POINTER messages. The editor's subclass
 * passes them here: for touch they are consumed, mouse and pen go on to
 * Scintilla as before. As in a browser:
 *
 * - a finger that moves scrolls the text (locked to one axis when it starts
 *   clearly along it) and lets it glide on when it leaves the glass quickly;
 *   a touch stops the gliding;
 * - a tap is a click (caret, fold margin); a double tap selects the word,
 *   with the grippers;
 * - a finger held still for kLongPressDelay selects the word under it, or the
 *   line in the margins; moving on extends the selection by words;
 * - the selection then has two grippers below its ends, drawn over the text,
 *   and the touch bar above it: Copy, Cut and Paste while editable, Select
 *   all, the line, the sentence, the paragraph, the string or element (see
 *   SelectContent) and "..." for the whole context menu. Dragging a gripper
 *   moves its end; near the top or bottom edge the text scrolls along.
 *
 * - two fingers zoom (pinch), as Ctrl+wheel does: the font size follows
 *   their distance, the line between them stays under them; moving both
 *   scrolls. Lifting one ends it; the other is then ignored until it lifts.
 *
 * Keys, the mouse and losing the focus end the touch selection: grippers and
 * bar disappear, the selection stays.
 */

#include "pch.h"
#include "CodeWindow.h"
#include "Resource.h"
#include "Theme.h"
#include <algorithm>
#include <cmath>
#include <vector>

#pragma comment(lib, "Msimg32.lib")  // AlphaBlend

namespace
{
    constexpr wchar_t kTouchBarClass[] = L"ClipWatchCodeTouchBar";

    constexpr UINT kLongPressDelay = 500;   ///< ms the finger is held still to select.
    constexpr UINT kInertiaFrame = 10;      ///< ms between the steps of the gliding.
    constexpr UINT kAutoScrollDelay = 60;   ///< ms per line scrolled at the edge.

    // Lengths at 96 DPI.
    constexpr int kTouchSlop = 10;          ///< A finger moving less is still a tap.
    constexpr int kHandleDiameter = 22;     ///< The gripper's circle.
    constexpr int kHandleStem = 2;          ///< Width of the line from the text to the circle.
    constexpr int kHandleHitMargin = 14;    ///< Around the circle, still grips it.
    constexpr int kEdgeZone = 24;           ///< Selecting this near the edge scrolls.
    constexpr int kBarHeight = 40;
    constexpr int kBarPadding = 14;         ///< Left and right of each label.
    constexpr int kBarGap = 8;              ///< Between the selection and the bar.
    constexpr int kBarRadius = 8;

    constexpr double kInertiaTimeConstant = 325.0;  ///< ms in which the gliding slows to 37 %.
    constexpr double kMinFlingSpeed = 0.3;          ///< px/ms at 96 DPI: slower lets go without gliding.
    constexpr double kStopSpeed = 0.02;             ///< px/ms at 96 DPI: the gliding ends.
    constexpr double kStillTime = 60.0;             ///< ms without moving before letting go: no gliding.

    // Commands of the touch bar.
    enum : UINT
    {
        kTouchCopy = 1,
        kTouchCut,
        kTouchPaste,
        kTouchSelectAll,
        kTouchLine,
        kTouchSentence,
        kTouchParagraph,
        kTouchContent,
        kTouchMore,
    };

    int Scale(int value, UINT dpi) noexcept
    {
        return MulDiv(value, static_cast<int>(dpi), 96);
    }

    /// @brief Milliseconds, precise enough for the speed of a finger.
    double Now() noexcept
    {
        static const double frequency = []
        {
            LARGE_INTEGER value{};
            QueryPerformanceFrequency(&value);
            return static_cast<double>(value.QuadPart);
        }();
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        return static_cast<double>(counter.QuadPart) * 1000.0 / frequency;
    }

    /// @brief The screen point of a pointer message in @p hwnd's client coordinates.
    POINT PointerPoint(HWND hwnd, LPARAM lParam) noexcept
    {
        POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        ScreenToClient(hwnd, &point);
        return point;
    }

    bool IsEmpty(const RECT& rect) noexcept
    {
        return rect.right <= rect.left || rect.bottom <= rect.top;
    }

    /// @brief Draws a smooth filled circle of @p colour with its top left at (@p x, @p y).
    void DrawCircle(HDC hdc, int x, int y, int diameter, COLORREF colour)
    {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = diameter;
        info.bmiHeader.biHeight = -diameter;  // top down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(hdc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap == nullptr)
        {
            return;
        }

        // Coverage of each pixel by the circle, premultiplied for AlphaBlend.
        auto* pixels = static_cast<std::uint32_t*>(bits);
        const double radius = diameter / 2.0;
        for (int row = 0; row < diameter; ++row)
        {
            for (int column = 0; column < diameter; ++column)
            {
                const double distance = std::hypot(column + 0.5 - radius, row + 0.5 - radius);
                const double alpha = std::clamp(radius - distance + 0.5, 0.0, 1.0);
                const auto channel = [alpha](unsigned value)
                { return static_cast<std::uint32_t>(std::lround(value * alpha)); };
                pixels[row * diameter + column] = channel(255) << 24 | channel(GetRValue(colour)) << 16 |
                                                  channel(GetGValue(colour)) << 8 | channel(GetBValue(colour));
            }
        }

        if (HDC memory = CreateCompatibleDC(hdc))
        {
            HGDIOBJ previous = SelectObject(memory, bitmap);
            const BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            AlphaBlend(hdc, x, y, diameter, diameter, memory, 0, 0, diameter, diameter, blend);
            SelectObject(memory, previous);
            DeleteDC(memory);
        }
        DeleteObject(bitmap);
    }
}

// --- Set-up ------------------------------------------------------------------

void CodeWindow::InitTouch()
{
    // Windows would draw its press-and-hold ring and turn it into a right click.
    HWND editor = m_editor.Window();
    BOOL off = FALSE;
    SetWindowFeedbackSetting(editor, FEEDBACK_TOUCH_PRESSANDHOLD, 0, sizeof(off), &off);
    SetWindowFeedbackSetting(editor, FEEDBACK_TOUCH_RIGHTTAP, 0, sizeof(off), &off);

    HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(m_hwnd, GWLP_HINSTANCE));
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    if (!GetClassInfoExW(instance, kTouchBarClass, &windowClass))
    {
        windowClass.lpfnWndProc = TouchBarProc;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kTouchBarClass;
        RegisterClassExW(&windowClass);
    }
    // A sibling above the editor (which clips it away), so it moves with the window.
    m_touchBar = CreateWindowExW(0, kTouchBarClass, nullptr, WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, m_hwnd,
                                 nullptr, instance, this);
}

int CodeWindow::TextLeft() const
{
    int left = static_cast<int>(m_editor(SCI_GETMARGINLEFT));
    const sptr_t margins = m_editor(SCI_GETMARGINS);
    for (sptr_t margin = 0; margin < margins; ++margin)
    {
        left += static_cast<int>(m_editor(SCI_GETMARGINWIDTHN, static_cast<uptr_t>(margin)));
    }
    return left;
}

// --- Pointer messages ----------------------------------------------------------

bool CodeWindow::OnPointer(UINT message, WPARAM wParam, LPARAM lParam)
{
    const UINT32 id = GET_POINTERID_WPARAM(wParam);
    if (message == WM_POINTERCAPTURECHANGED)
    {
        if (m_touch == TouchState::None || (id != m_touchPointer && !(m_touch == TouchState::Pinching && id == m_pinchPointer)))
        {
            return false;
        }
        // Another window took the finger: nothing more from it.
        KillTimer(m_hwnd, kLongPressTimer);
        if (m_autoScrolling)
        {
            KillTimer(m_hwnd, kTouchTimer);
            m_autoScrolling = false;
        }
        m_touch = TouchState::None;
        if (m_touchSelection)
        {
            ShowTouchBar();
        }
        return true;
    }

    POINTER_INPUT_TYPE type = PT_POINTER;
    if (!GetPointerType(id, &type) || type != PT_TOUCH)
    {
        return false;  // mouse and pen: Scintilla's mouse handling
    }

    HWND editor = m_editor.Window();
    const POINT point = PointerPoint(editor, lParam);
    const UINT dpi = GetDpiForWindow(editor);
    const double now = Now();

    switch (message)
    {
    case WM_POINTERDOWN:
    {
        if (m_touch == TouchState::Pending || m_touch == TouchState::Panning)
        {
            // A second finger: pinch to zoom. Selecting and dragging a gripper ignore it.
            KillTimer(m_hwnd, kLongPressTimer);
            HideTouchBar();
            m_touch = TouchState::Pinching;
            m_pinchPointer = id;
            m_pinchLast = point;
            m_pinchDistance = std::hypot(static_cast<double>(point.x - m_touchLast.x),
                                         static_cast<double>(point.y - m_touchLast.y));
            m_pinchSize = std::max(PointSize() + Zoom(), 2);
            const double height = static_cast<double>(m_editor(SCI_TEXTHEIGHT, 0));
            m_pinchLine = static_cast<double>(m_editor(SCI_GETFIRSTVISIBLELINE)) +
                          (height > 0 ? (point.y + m_touchLast.y) / 2.0 / height : 0.0);
            return true;
        }
        if (m_touch != TouchState::None)
        {
            return true;  // a second finger while selecting, or a third one
        }
        StopInertia();
        m_touchPointer = id;
        m_touchStart = m_touchLast = point;
        m_touchTime = now;
        m_velocityX = m_velocityY = 0;
        m_panAxis = 0;
        m_panLine = static_cast<double>(m_editor(SCI_GETFIRSTVISIBLELINE));
        m_panX = static_cast<double>(m_editor(SCI_GETXOFFSET));

        if (const int handle = m_touchSelection ? HandleAt(point) : -1; handle >= 0)
        {
            const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
            const sptr_t end = m_editor(SCI_GETSELECTIONEND);
            const sptr_t moving = handle == 0 ? start : end;
            m_touchFixed = handle == 0 ? end : start;
            const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(moving));
            // Grabbed below the text: the finger's offset to the middle of the line stays.
            m_handleGrab.x = point.x - static_cast<LONG>(m_editor(SCI_POINTXFROMPOSITION, 0, moving));
            m_handleGrab.y = point.y - static_cast<LONG>(m_editor(SCI_POINTYFROMPOSITION, 0, moving) +
                                                         m_editor(SCI_TEXTHEIGHT, static_cast<uptr_t>(line)) / 2);
            m_touch = TouchState::DraggingHandle;
            HideTouchBar();
            return true;
        }
        m_touch = TouchState::Pending;
        SetTimer(m_hwnd, kLongPressTimer, kLongPressDelay, nullptr);
        return true;
    }

    case WM_POINTERUPDATE:
        if (m_touch == TouchState::Pinching)
        {
            if (id == m_touchPointer || id == m_pinchPointer)
            {
                (id == m_touchPointer ? m_touchLast : m_pinchLast) = point;
                PinchTo(m_touchLast, m_pinchLast);
            }
            return true;
        }
        if (m_touch == TouchState::None || id != m_touchPointer)
        {
            return true;
        }
        switch (m_touch)
        {
        case TouchState::Pending:
        {
            const int slop = Scale(kTouchSlop, dpi);
            const int dx = point.x - m_touchStart.x;
            const int dy = point.y - m_touchStart.y;
            if (dx * dx + dy * dy <= slop * slop)
            {
                break;
            }
            KillTimer(m_hwnd, kLongPressTimer);
            m_touch = TouchState::Panning;
            // Clearly along one axis: the other stays, as in a browser.
            m_panAxis = std::abs(dy) > 2 * std::abs(dx) ? 2 : std::abs(dx) > 2 * std::abs(dy) ? 1 : 0;
            HideTouchBar();
            m_touchLast = point;
            m_touchTime = now;
            break;
        }

        case TouchState::Panning:
        {
            // The text follows the finger.
            const double dx = m_panAxis == 2 ? 0.0 : static_cast<double>(m_touchLast.x - point.x);
            const double dy = m_panAxis == 1 ? 0.0 : static_cast<double>(m_touchLast.y - point.y);
            PanBy(dx, dy);
            if (const double elapsed = now - m_touchTime; elapsed > 0)
            {
                // Smoothed, the last moves count most.
                const double weight = std::min(1.0, elapsed / 40.0);
                m_velocityX += (dx / elapsed - m_velocityX) * weight;
                m_velocityY += (dy / elapsed - m_velocityY) * weight;
                m_touchTime = now;
            }
            m_touchLast = point;
            break;
        }

        case TouchState::Selecting:
        case TouchState::DraggingHandle:
            m_touchLast = point;
            if (m_touch == TouchState::Selecting)
            {
                ExtendSelectionTo(point);
            }
            else
            {
                DragHandleTo(point);
            }
            if (!m_autoScrolling && EdgeDirection(point) != 0)
            {
                m_autoScrolling = true;
                SetTimer(m_hwnd, kTouchTimer, kAutoScrollDelay, nullptr);
            }
            break;

        default:
            break;
        }
        return true;

    case WM_POINTERUP:
    {
        if (m_touch == TouchState::Pinching)
        {
            // One finger left: the pinch ends, the other one does nothing more.
            if (id == m_touchPointer || id == m_pinchPointer)
            {
                m_touch = TouchState::None;
                if (m_touchSelection)
                {
                    ShowTouchBar();
                }
            }
            return true;
        }
        if (m_touch == TouchState::None || id != m_touchPointer)
        {
            return true;
        }
        KillTimer(m_hwnd, kLongPressTimer);
        if (m_autoScrolling)
        {
            KillTimer(m_hwnd, kTouchTimer);
            m_autoScrolling = false;
        }
        const TouchState state = m_touch;
        m_touch = TouchState::None;
        if (IS_POINTER_CANCELED_WPARAM(wParam))
        {
            if (m_touchSelection)
            {
                ShowTouchBar();
            }
            return true;
        }

        switch (state)
        {
        case TouchState::Pending:
            OnTouchTap(point);
            break;

        case TouchState::Panning:
        {
            if (now - m_touchTime > kStillTime)
            {
                m_velocityX = m_velocityY = 0;  // held still before letting go
            }
            const double minimum = kMinFlingSpeed * dpi / 96.0;
            if (std::hypot(m_velocityX, m_velocityY) > minimum)
            {
                m_inertia = true;
                m_touchTime = now;
                SetTimer(m_hwnd, kTouchTimer, kInertiaFrame, nullptr);
            }
            else if (m_touchSelection)
            {
                ShowTouchBar();
            }
            break;
        }

        case TouchState::Selecting:
        case TouchState::DraggingHandle:
            if (HasSelection())
            {
                EnterTouchSelection();
                ShowTouchBar();
            }
            break;

        default:
            break;
        }
        return true;
    }

    default:
        return true;  // other pointer messages of a finger: no mouse emulation either
    }
}

void CodeWindow::OnLongPress()
{
    KillTimer(m_hwnd, kLongPressTimer);
    if (m_touch != TouchState::Pending)
    {
        return;
    }
    m_touch = TouchState::Selecting;
    SetFocus(m_editor.Window());

    const POINT point = m_touchStart;
    const int textLeft = TextLeft();
    sptr_t start = 0;
    sptr_t end = 0;
    if (point.x < textLeft)
    {
        // In the line numbers or the fold margin: the line.
        const sptr_t position = m_editor(SCI_POSITIONFROMPOINT, static_cast<uptr_t>(textLeft), point.y);
        const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(position));
        start = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
        end = m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line));
    }
    else
    {
        // The character under the finger, beyond the line end the last one;
        // then the run of its kind: a word, punctuation or white space.
        sptr_t character = m_editor(SCI_CHARPOSITIONFROMPOINT, static_cast<uptr_t>(point.x), point.y);
        const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(character));
        const sptr_t lineStart = m_editor(SCI_POSITIONFROMLINE, static_cast<uptr_t>(line));
        const sptr_t lineEnd = m_editor(SCI_GETLINEENDPOSITION, static_cast<uptr_t>(line));
        if (character >= lineEnd)
        {
            character = lineEnd > lineStart ? m_editor(SCI_POSITIONBEFORE, static_cast<uptr_t>(lineEnd)) : lineEnd;
        }
        if (character < lineEnd)
        {
            const sptr_t after = m_editor(SCI_POSITIONAFTER, static_cast<uptr_t>(character));
            start = m_editor(SCI_WORDSTARTPOSITION, static_cast<uptr_t>(after), 0);
            end = m_editor(SCI_WORDENDPOSITION, static_cast<uptr_t>(character), 0);
            start = std::max(start, lineStart);
            end = std::min(end, lineEnd);
        }
        else
        {
            start = end = lineStart;  // an empty line: nothing to select
        }
    }
    m_wordStart = start;
    m_wordEnd = end;
    m_editor(SCI_SETSELECTION, static_cast<uptr_t>(end), start);
    NotifySelection();
    if (end > start)
    {
        EnterTouchSelection();
    }
}

void CodeWindow::OnTouchTap(POINT point)
{
    // A tap on the selection shows or hides the bar, as in a browser.
    if (m_touchSelection)
    {
        const sptr_t character = m_editor(SCI_CHARPOSITIONFROMPOINTCLOSE, static_cast<uptr_t>(point.x), point.y);
        if (character >= m_editor(SCI_GETSELECTIONSTART) && character < m_editor(SCI_GETSELECTIONEND))
        {
            if (IsWindowVisible(m_touchBar))
            {
                HideTouchBar();
            }
            else
            {
                ShowTouchBar();
            }
            return;
        }
    }
    ExitTouchSelection();

    // Otherwise a click: the caret, the fold margin; two make a double click.
    // A finger hits less precisely than the mouse: a second tap near the
    // first clicks where the first did, so Scintilla sees a double click.
    HWND editor = m_editor.Window();
    const double now = Now();
    const int reach = Scale(2 * kTouchSlop, GetDpiForWindow(editor));
    if (now - m_lastTapTime <= GetDoubleClickTime() && std::abs(point.x - m_lastTap.x) <= reach &&
        std::abs(point.y - m_lastTap.y) <= reach)
    {
        point = m_lastTap;
        m_lastTapTime = -1e9;  // a third tap is a new click
    }
    else
    {
        m_lastTap = point;
        m_lastTapTime = now;
    }
    const LPARAM where = MAKELPARAM(point.x, point.y);
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, where);
    SendMessageW(editor, WM_LBUTTONUP, 0, where);
    if (m_editor(SCI_GETSELECTIONS) == 1 && HasSelection())
    {
        // The double tap selected a word.
        EnterTouchSelection();
        ShowTouchBar();
    }
}

void CodeWindow::OnTouchTimer()
{
    if (m_autoScrolling)
    {
        if (!AutoScroll())
        {
            KillTimer(m_hwnd, kTouchTimer);
            m_autoScrolling = false;
        }
        return;
    }
    if (!m_inertia)
    {
        KillTimer(m_hwnd, kTouchTimer);
        return;
    }

    // Exponential slowing down; the way is the integral over the step.
    const double now = Now();
    const double elapsed = std::clamp(now - m_touchTime, 0.0, 100.0);
    m_touchTime = now;
    const double decay = std::exp(-elapsed / kInertiaTimeConstant);
    const double way = kInertiaTimeConstant * (1.0 - decay);
    const unsigned blocked = PanBy(m_velocityX * way, m_velocityY * way);
    m_velocityX = (blocked & 1) != 0 ? 0.0 : m_velocityX * decay;
    m_velocityY = (blocked & 2) != 0 ? 0.0 : m_velocityY * decay;

    const double stop = kStopSpeed * GetDpiForWindow(m_editor.Window()) / 96.0;
    if (std::hypot(m_velocityX, m_velocityY) < stop)
    {
        StopInertia();
        if (m_touchSelection)
        {
            ShowTouchBar();
        }
    }
}

void CodeWindow::PinchTo(POINT first, POINT second)
{
    // The font size in the ratio of the distances, in whole points as Scintilla zooms.
    const double distance = std::hypot(static_cast<double>(second.x - first.x), static_cast<double>(second.y - first.y));
    if (m_pinchDistance > 0 && distance > 0)
    {
        const int size = static_cast<int>(std::lround(m_pinchSize * distance / m_pinchDistance));
        const int zoom = std::clamp(size - PointSize(), kMinZoom, kMaxZoom);
        if (zoom != Zoom())
        {
            SetZoom(zoom);  // SCN_ZOOM tells the parent, as for Ctrl+wheel
        }
    }

    // The line that was under the midpoint stays under it.
    const double height = static_cast<double>(m_editor(SCI_TEXTHEIGHT, 0));
    if (height > 0)
    {
        const double middle = (first.y + second.y) / 2.0;
        const auto line = std::max<sptr_t>(0, static_cast<sptr_t>(std::lround(m_pinchLine - middle / height)));
        if (line != m_editor(SCI_GETFIRSTVISIBLELINE))
        {
            m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(line));
        }
    }
}

void CodeWindow::StopInertia()
{
    if (m_inertia)
    {
        m_inertia = false;
        KillTimer(m_hwnd, kTouchTimer);
    }
}

unsigned CodeWindow::PanBy(double dx, double dy)
{
    unsigned blocked = 0;
    if (dy != 0)
    {
        // Scintilla scrolls by lines (display lines with word wrap): the
        // fraction is kept until it makes a line.
        const sptr_t first = m_editor(SCI_GETFIRSTVISIBLELINE);
        if (static_cast<sptr_t>(std::floor(m_panLine)) != first)
        {
            m_panLine = static_cast<double>(first);  // scrolled otherwise meanwhile
        }
        const double lineHeight = static_cast<double>(std::max<sptr_t>(1, m_editor(SCI_TEXTHEIGHT, 0)));
        const double wanted = m_panLine + dy / lineHeight;
        const sptr_t target = static_cast<sptr_t>(std::floor(wanted));
        if (target != first)
        {
            m_editor(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<sptr_t>(0, target)));
        }
        const sptr_t reached = m_editor(SCI_GETFIRSTVISIBLELINE);
        if (reached != target)
        {
            m_panLine = static_cast<double>(reached);  // the start or the end
            blocked |= 2;
        }
        else
        {
            m_panLine = wanted;
        }
    }

    if (dx != 0)
    {
        if (m_editor(SCI_GETWRAPMODE) != SC_WRAP_NONE)
        {
            blocked |= 1;
        }
        else
        {
            const sptr_t offset = m_editor(SCI_GETXOFFSET);
            if (std::lround(m_panX) != offset)
            {
                m_panX = static_cast<double>(offset);
            }
            RECT client{};
            GetClientRect(m_editor.Window(), &client);
            const double widest = std::max(
                0.0, static_cast<double>(m_editor(SCI_GETSCROLLWIDTH)) - (client.right - TextLeft()));
            const double wanted = m_panX + dx;
            m_panX = std::clamp(wanted, 0.0, widest);
            if (m_panX != wanted)
            {
                blocked |= 1;
            }
            if (std::lround(m_panX) != offset)
            {
                m_editor(SCI_SETXOFFSET, static_cast<uptr_t>(std::lround(m_panX)));
            }
        }
    }
    return blocked;
}

// --- Selecting -----------------------------------------------------------------

void CodeWindow::ExtendSelectionTo(POINT point)
{
    // By words, from the word pressed on.
    const sptr_t position = m_editor(SCI_POSITIONFROMPOINT, static_cast<uptr_t>(point.x), point.y);
    sptr_t anchor = m_wordStart;
    sptr_t caret = m_wordEnd;
    if (position > m_wordEnd)
    {
        caret = m_editor(SCI_WORDENDPOSITION, static_cast<uptr_t>(position), 1);
    }
    else if (position < m_wordStart)
    {
        anchor = m_wordEnd;
        caret = m_editor(SCI_WORDSTARTPOSITION, static_cast<uptr_t>(position), 1);
    }
    if (caret != m_editor(SCI_GETCURRENTPOS) || anchor != m_editor(SCI_GETANCHOR))
    {
        m_editor(SCI_SETSELECTION, static_cast<uptr_t>(caret), anchor);
        NotifySelection();
    }
}

void CodeWindow::DragHandleTo(POINT point)
{
    // The finger is below the gripped end: the text where that end would be.
    const sptr_t position = m_editor(SCI_POSITIONFROMPOINT, static_cast<uptr_t>(point.x - m_handleGrab.x),
                                     point.y - m_handleGrab.y);
    if (position != m_touchFixed && position != m_editor(SCI_GETCURRENTPOS))
    {
        // The caret follows the finger; past the other end the two swap.
        m_editor(SCI_SETSELECTION, static_cast<uptr_t>(position), m_touchFixed);
        NotifySelection();
    }
}

int CodeWindow::EdgeDirection(POINT point) const
{
    RECT client{};
    GetClientRect(m_editor.Window(), &client);
    const int zone = std::max(static_cast<int>(m_editor(SCI_TEXTHEIGHT, 0)),
                              Scale(kEdgeZone, GetDpiForWindow(m_editor.Window())));
    return point.y < client.top + zone ? -1 : point.y > client.bottom - zone ? 1 : 0;
}

bool CodeWindow::AutoScroll()
{
    if (m_touch != TouchState::Selecting && m_touch != TouchState::DraggingHandle)
    {
        return false;
    }
    const int direction = EdgeDirection(m_touchLast);
    if (direction == 0)
    {
        return false;
    }
    m_editor(SCI_LINESCROLL, 0, direction);
    if (m_touch == TouchState::Selecting)
    {
        ExtendSelectionTo(m_touchLast);
    }
    else
    {
        DragHandleTo(m_touchLast);
    }
    return true;
}

// --- Grippers ------------------------------------------------------------------

void CodeWindow::EnterTouchSelection()
{
    m_touchSelection = true;
    UpdateTouchHandles();
}

void CodeWindow::ExitTouchSelection()
{
    HideTouchBar();
    if (!m_touchSelection)
    {
        return;
    }
    m_touchSelection = false;
    for (RECT& rect : m_handleRects)
    {
        if (!IsEmpty(rect))
        {
            InvalidateRect(m_editor.Window(), &rect, FALSE);
        }
        rect = RECT{};
    }
}

void CodeWindow::UpdateTouchHandles()
{
    if (!m_touchSelection)
    {
        return;
    }
    if (m_editor(SCI_GETSELECTIONS) != 1 || !HasSelection())
    {
        // Selected otherwise (a click, a key, a rectangle): no grippers.
        if (m_touch != TouchState::Selecting && m_touch != TouchState::DraggingHandle)
        {
            ExitTouchSelection();
        }
        return;
    }

    const RECT rects[2] = { HandleRect(m_editor(SCI_GETSELECTIONSTART)), HandleRect(m_editor(SCI_GETSELECTIONEND)) };
    for (int i = 0; i < 2; ++i)
    {
        if (!EqualRect(&rects[i], &m_handleRects[i]))
        {
            if (!IsEmpty(m_handleRects[i]))
            {
                InvalidateRect(m_editor.Window(), &m_handleRects[i], FALSE);
            }
            if (!IsEmpty(rects[i]))
            {
                InvalidateRect(m_editor.Window(), &rects[i], FALSE);
            }
            m_handleRects[i] = rects[i];
        }
    }
    if (m_touchBar != nullptr && IsWindowVisible(m_touchBar))
    {
        PlaceTouchBar();
    }
}

RECT CodeWindow::HandleRect(sptr_t position) const
{
    const sptr_t line = m_editor(SCI_LINEFROMPOSITION, static_cast<uptr_t>(position));
    if (m_editor(SCI_GETLINEVISIBLE, static_cast<uptr_t>(line)) == 0)
    {
        return {};  // folded away or filtered
    }
    RECT client{};
    GetClientRect(m_editor.Window(), &client);
    const int x = static_cast<int>(m_editor(SCI_POINTXFROMPOSITION, 0, position));
    const int y = static_cast<int>(m_editor(SCI_POINTYFROMPOSITION, 0, position));
    const int height = static_cast<int>(m_editor(SCI_TEXTHEIGHT, static_cast<uptr_t>(line)));
    if (y + height <= client.top || y >= client.bottom || x < TextLeft() - 1 || x > client.right)
    {
        return {};  // scrolled away
    }
    // From the top of the line to the bottom of the circle below it.
    const int diameter = Scale(kHandleDiameter, GetDpiForWindow(m_editor.Window()));
    return RECT{ x - diameter / 2, y, x - diameter / 2 + diameter, y + height + diameter };
}

int CodeWindow::HandleAt(POINT point) const
{
    const UINT dpi = GetDpiForWindow(m_editor.Window());
    const int diameter = Scale(kHandleDiameter, dpi);
    const int margin = Scale(kHandleHitMargin, dpi);
    int found = -1;
    long nearest = 0;
    for (int i = 0; i < 2; ++i)
    {
        const RECT& rect = m_handleRects[i];
        if (IsEmpty(rect))
        {
            continue;
        }
        // The circle, generously; not the line of text above it.
        RECT grip{ rect.left - margin, rect.bottom - diameter - margin / 2, rect.right + margin, rect.bottom + margin };
        if (!PtInRect(&grip, point))
        {
            continue;
        }
        const long dx = point.x - (rect.left + rect.right) / 2;
        const long dy = point.y - (rect.bottom - diameter / 2);
        const long distance = dx * dx + dy * dy;
        if (found < 0 || distance < nearest)
        {
            found = i;
            nearest = distance;
        }
    }
    return found;
}

void CodeWindow::PaintTouchHandles() const
{
    if (!m_touchSelection)
    {
        return;
    }
    HWND editor = m_editor.Window();
    HDC hdc = GetDC(editor);
    if (hdc == nullptr)
    {
        return;
    }
    const UINT dpi = GetDpiForWindow(editor);
    const int diameter = Scale(kHandleDiameter, dpi);
    const int stem = std::max(2, Scale(kHandleStem, dpi));
    const COLORREF colour = Theme::Colors().accent;
    HBRUSH brush = CreateSolidBrush(colour);
    for (const RECT& rect : m_handleRects)
    {
        if (IsEmpty(rect))
        {
            continue;
        }
        const int centre = rect.left + diameter / 2;
        const RECT line{ centre - stem / 2, rect.top, centre - stem / 2 + stem, rect.bottom - diameter / 2 };
        FillRect(hdc, &line, brush);
        DrawCircle(hdc, rect.left, rect.bottom - diameter, diameter, colour);
    }
    DeleteObject(brush);
    ReleaseDC(editor, hdc);
}

// --- Touch bar -----------------------------------------------------------------

void CodeWindow::ShowTouchBar()
{
    if (m_touchBar == nullptr || !m_touchSelection || !HasSelection())
    {
        return;
    }

    std::vector<std::pair<UINT, std::wstring>> items;
    items.emplace_back(kTouchCopy, L"Copy");
    if (m_editable && !m_linesFiltered)
    {
        items.emplace_back(kTouchCut, L"Cut");
        if (m_editor(SCI_CANPASTE) != 0)
        {
            items.emplace_back(kTouchPaste, L"Paste");
        }
    }
    items.emplace_back(kTouchSelectAll, L"Select all");
    items.emplace_back(kTouchLine, L"Line");
    items.emplace_back(kTouchSentence, L"Sentence");
    items.emplace_back(kTouchParagraph, L"Paragraph");
    if (const ContentKind content = ContentAtSelection(); content != ContentKind::None)
    {
        items.emplace_back(kTouchContent, content == ContentKind::Element ? L"Element" : L"String");
    }
    items.emplace_back(kTouchMore, L"…");  // the whole context menu

    // As many as fit, the "..." always: the others are in its menu too.
    const UINT dpi = GetDpiForWindow(m_hwnd);
    const int padding = Scale(kBarPadding, dpi);
    RECT editor{};
    GetClientRect(m_editor.Window(), &editor);
    const int room = std::max(0, static_cast<int>(editor.right) - 2 * Scale(4, dpi));
    std::vector<int> widths;
    if (HDC hdc = GetDC(m_touchBar))
    {
        HGDIOBJ previous = SelectObject(hdc, m_findFont != nullptr ? m_findFont : GetStockObject(DEFAULT_GUI_FONT));
        for (const auto& [command, label] : items)
        {
            SIZE size{};
            GetTextExtentPoint32W(hdc, label.c_str(), static_cast<int>(label.size()), &size);
            widths.push_back(size.cx + 2 * padding);
        }
        SelectObject(hdc, previous);
        ReleaseDC(m_touchBar, hdc);
    }
    if (widths.size() != items.size())
    {
        return;
    }
    int total = 0;
    for (const int width : widths)
    {
        total += width;
    }
    while (items.size() > 2 && total > room)
    {
        const std::size_t drop = items.size() - 2;  // the last before "..."
        total -= widths[drop];
        items.erase(items.begin() + static_cast<std::ptrdiff_t>(drop));
        widths.erase(widths.begin() + static_cast<std::ptrdiff_t>(drop));
    }

    const int height = Scale(kBarHeight, dpi);
    m_touchBarItems = std::move(items);
    m_touchBarRects.clear();
    int x = 0;
    for (const int width : widths)
    {
        m_touchBarRects.push_back(RECT{ x, 0, x + width, height });
        x += width;
    }
    m_touchBarPressed = -1;

    const int radius = Scale(kBarRadius, dpi);
    SetWindowPos(m_touchBar, nullptr, 0, 0, total, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowRgn(m_touchBar, CreateRoundRectRgn(0, 0, total + 1, height + 1, radius * 2, radius * 2), TRUE);
    PlaceTouchBar();
    InvalidateRect(m_touchBar, nullptr, FALSE);
}

void CodeWindow::HideTouchBar()
{
    if (m_touchBar != nullptr && IsWindowVisible(m_touchBar))
    {
        if (GetCapture() == m_touchBar)
        {
            ReleaseCapture();
        }
        ShowWindow(m_touchBar, SW_HIDE);
    }
    m_touchBarPressed = -1;
}

void CodeWindow::PlaceTouchBar()
{
    RECT bar{};
    GetWindowRect(m_touchBar, &bar);
    const int width = bar.right - bar.left;
    const int height = bar.bottom - bar.top;

    HWND editorWindow = m_editor.Window();
    RECT editor{};
    GetClientRect(editorWindow, &editor);
    const UINT dpi = GetDpiForWindow(editorWindow);
    const int gap = Scale(kBarGap, dpi);
    const int diameter = Scale(kHandleDiameter, dpi);

    // Above the selection, else below its end's gripper, else at the edge.
    const sptr_t start = m_editor(SCI_GETSELECTIONSTART);
    const sptr_t end = m_editor(SCI_GETSELECTIONEND);
    const int startX = static_cast<int>(m_editor(SCI_POINTXFROMPOSITION, 0, start));
    const int startY = static_cast<int>(m_editor(SCI_POINTYFROMPOSITION, 0, start));
    const int endX = static_cast<int>(m_editor(SCI_POINTXFROMPOSITION, 0, end));
    const int endY = static_cast<int>(m_editor(SCI_POINTYFROMPOSITION, 0, end));
    const int lineHeight = static_cast<int>(m_editor(SCI_TEXTHEIGHT, 0));
    int y = startY - gap - height;
    if (y < editor.top)
    {
        const int below = endY + lineHeight + diameter + gap;
        y = below + height <= editor.bottom ? below : editor.top + gap;
    }
    y = std::clamp(y, static_cast<int>(editor.top), std::max(0, static_cast<int>(editor.bottom) - height));

    const int centre = startY == endY ? (startX + endX) / 2 : static_cast<int>(editor.right) / 2;
    const int x = std::clamp(centre - width / 2, 0, std::max(0, static_cast<int>(editor.right) - width));

    // Editor client to code window client coordinates.
    POINT topLeft{ x, y };
    MapWindowPoints(editorWindow, m_hwnd, &topLeft, 1);
    SetWindowPos(m_touchBar, HWND_TOP, topLeft.x, topLeft.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

int CodeWindow::TouchBarItemAt(POINT client) const
{
    for (std::size_t i = 0; i < m_touchBarRects.size(); ++i)
    {
        if (PtInRect(&m_touchBarRects[i], client))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void CodeWindow::PaintTouchBar(HDC hdc) const
{
    RECT client{};
    GetClientRect(m_touchBar, &client);
    const Palette& colours = Theme::Colors();
    const UINT dpi = GetDpiForWindow(m_touchBar);

    // Into a bitmap first: no flicker while the selection is adjusted.
    HDC memory = CreateCompatibleDC(hdc);
    HBITMAP bitmap = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    HGDIOBJ previousBitmap = SelectObject(memory, bitmap);
    HGDIOBJ previousFont = SelectObject(memory, m_findFont != nullptr ? m_findFont : GetStockObject(DEFAULT_GUI_FONT));

    FillRect(memory, &client, Theme::Brush(colours.face));
    SetBkMode(memory, TRANSPARENT);
    HPEN separator = CreatePen(PS_SOLID, 1, colours.shadow);
    HGDIOBJ previousPen = SelectObject(memory, separator);
    const int inset = Scale(10, dpi);
    for (std::size_t i = 0; i < m_touchBarItems.size() && i < m_touchBarRects.size(); ++i)
    {
        RECT rect = m_touchBarRects[i];
        if (static_cast<int>(i) == m_touchBarPressed && m_touchBarArmed)
        {
            FillRect(memory, &rect, Theme::Brush(colours.facePressed));
        }
        if (i > 0)
        {
            MoveToEx(memory, rect.left, rect.top + inset, nullptr);
            LineTo(memory, rect.left, rect.bottom - inset);
        }
        SetTextColor(memory, colours.faceText);
        const std::wstring& label = m_touchBarItems[i].second;
        DrawTextW(memory, label.c_str(), static_cast<int>(label.size()), &rect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    // The outline along the rounded region.
    const int radius = Scale(kBarRadius, dpi);
    SelectObject(memory, GetStockObject(NULL_BRUSH));
    RoundRect(memory, 0, 0, client.right, client.bottom, radius * 2, radius * 2);
    SelectObject(memory, previousPen);
    DeleteObject(separator);

    BitBlt(hdc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
    SelectObject(memory, previousFont);
    SelectObject(memory, previousBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

void CodeWindow::OnTouchBarCommand(UINT id)
{
    switch (id)
    {
    case kTouchCopy:
        // The selection stays, with its grippers; the bar has done its job.
        HideTouchBar();
        SendMessageW(GetAncestor(m_hwnd, GA_ROOT), WM_COMMAND, MAKEWPARAM(IDM_COPY, 0), 0);
        return;
    case kTouchCut:
        ExitTouchSelection();
        m_editor(SCI_CUT);
        return;
    case kTouchPaste:
        ExitTouchSelection();
        m_editor(SCI_PASTE);
        return;
    case kTouchSelectAll:
        SelectAll();
        NotifySelection();
        break;
    case kTouchLine:
        SelectLine();
        break;
    case kTouchSentence:
        SelectSentence();
        break;
    case kTouchParagraph:
        SelectParagraph();
        break;
    case kTouchContent:
        SelectContent(true);
        break;
    case kTouchMore:
    {
        // The context menu below the "...".
        RECT rect = m_touchBarRects.empty() ? RECT{} : m_touchBarRects.back();
        POINT screen{ rect.left, rect.bottom };
        ClientToScreen(m_touchBar, &screen);
        HideTouchBar();
        OnContextMenu(screen);
        break;
    }
    default:
        return;
    }
    // The new selection: grippers and bar follow.
    UpdateTouchHandles();
    ShowTouchBar();
}

LRESULT CALLBACK CodeWindow::TouchBarProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* window = reinterpret_cast<CodeWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (window == nullptr)
    {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    const POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };

    // A finger here is turned into mouse messages by Windows.
    switch (message)
    {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;  // the editor keeps the focus

    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        window->m_touchBarPressed = window->TouchBarItemAt(point);
        window->m_touchBarArmed = window->m_touchBarPressed >= 0;
        if (window->m_touchBarArmed)
        {
            SetCapture(hwnd);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_MOUSEMOVE:
        if (window->m_touchBarPressed >= 0)
        {
            const bool armed = window->TouchBarItemAt(point) == window->m_touchBarPressed;
            if (armed != window->m_touchBarArmed)
            {
                window->m_touchBarArmed = armed;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;

    case WM_LBUTTONUP:
    {
        const int pressed = window->m_touchBarPressed;
        const bool run = pressed >= 0 && window->TouchBarItemAt(point) == pressed;
        window->m_touchBarPressed = -1;
        window->m_touchBarArmed = false;
        if (GetCapture() == hwnd)
        {
            ReleaseCapture();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        if (run && static_cast<std::size_t>(pressed) < window->m_touchBarItems.size())
        {
            window->OnTouchBarCommand(window->m_touchBarItems[static_cast<std::size_t>(pressed)].first);
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (window->m_touchBarPressed >= 0 && reinterpret_cast<HWND>(lParam) != hwnd)
        {
            window->m_touchBarPressed = -1;
            window->m_touchBarArmed = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_RBUTTONUP:
    case WM_CONTEXTMENU:
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        PAINTSTRUCT paint{};
        if (HDC hdc = BeginPaint(hwnd, &paint))
        {
            window->PaintTouchBar(hdc);
            EndPaint(hwnd, &paint);
        }
        return 0;
    }

    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
