#include "candidate_window.h"

#include "tsf_log.h"

#include <algorithm>

namespace {

constexpr int kRowHeight = 28;
constexpr int kCellPadding = 12;
constexpr int kCornerRadius = 6;
constexpr wchar_t kWindowClass[] = L"ChimeCandidateWindow";

COLORREF kBackground = RGB(250, 250, 252);
COLORREF kBorder = RGB(206, 210, 218);
COLORREF kSelectedBackground = RGB(30, 110, 220);
COLORREF kSelectedText = RGB(255, 255, 255);
COLORREF kText = RGB(32, 34, 38);
COLORREF kIndexText = RGB(130, 134, 142);

HFONT MakeFont(int height, bool bold) {
    LOGFONTW lf{};
    lf.lfHeight = height;
    lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Microsoft YaHei UI");
    return CreateFontIndirectW(&lf);
}

}  // namespace

CandidateWindow::~CandidateWindow() {
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool CandidateWindow::EnsureCreated(HINSTANCE instance) {
    if (instance_ == nullptr) {
        if (instance != nullptr) {
            instance_ = instance;
        } else {
            // The service never forwarded the DLL's HINSTANCE; recover it from an address that is
            // known to live inside this module (the window-class name literal).
            HMODULE module = nullptr;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(&kWindowClass[0]), &module)) {
                instance_ = module;
            }
        }
    }
    if (hwnd_ != nullptr) {
        return true;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &CandidateWindow::WndProcThunk;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    const ATOM atom = RegisterClassExW(&wc);
    const DWORD register_error = GetLastError();

    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                            kWindowClass, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, instance_,
                            this);
    ChimeLog(L"candidate EnsureCreated instance=%p atom=%u register_error=%lu hwnd=%p win_error=%lu",
             instance_, static_cast<unsigned>(atom), register_error, hwnd_, GetLastError());
    return hwnd_ != nullptr;
}

LRESULT CALLBACK CandidateWindow::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        auto* self = static_cast<CandidateWindow*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
        return TRUE;
    }
    auto* self = reinterpret_cast<CandidateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return self->WndProc(msg, wp, lp);
}

LRESULT CandidateWindow::WndProc(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        Repaint();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    default:
        return DefWindowProcW(hwnd_, msg, wp, lp);
    }
}

void CandidateWindow::ResizeToContent() {
    if (hwnd_ == nullptr) {
        return;
    }
    HDC dc = GetDC(hwnd_);
    HFONT font = MakeFont(-16, false);
    HGDIOBJ old = SelectObject(dc, font);
    int width = 16;
    for (const auto& text : candidates_) {
        SIZE size{};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
        width += size.cx + kCellPadding * 2 + 20;  // room for the index label
    }
    SelectObject(dc, old);
    DeleteObject(font);
    ReleaseDC(hwnd_, dc);
    width = std::max(width, 120);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, width, kRowHeight + 8, SWP_NOMOVE | SWP_NOACTIVATE);
}

void CandidateWindow::Repaint() {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(hwnd_, &ps);
    RECT client{};
    GetClientRect(hwnd_, &client);

    HBRUSH background = CreateSolidBrush(kBackground);
    FillRect(dc, &client, background);
    DeleteObject(background);

    HPEN border = CreatePen(PS_SOLID, 1, kBorder);
    HGDIOBJ old_pen = SelectObject(dc, border);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, client.left, client.top, client.right, client.bottom, kCornerRadius,
              kCornerRadius);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(border);

    HFONT font = MakeFont(-16, false);
    HFONT index_font = MakeFont(-12, false);
    SetBkMode(dc, TRANSPARENT);

    int x = 8;
    for (size_t i = 0; i < candidates_.size(); ++i) {
        SIZE text_size{};
        HGDIOBJ old = SelectObject(dc, font);
        GetTextExtentPoint32W(dc, candidates_[i].c_str(),
                              static_cast<int>(candidates_[i].size()), &text_size);
        const int cell_width = text_size.cx + kCellPadding * 2 + 14;
        RECT cell{x, 4, x + cell_width, kRowHeight + 4};

        if (i == selected_) {
            HBRUSH highlight = CreateSolidBrush(kSelectedBackground);
            HGDIOBJ previous = SelectObject(dc, highlight);
            RoundRect(dc, cell.left, cell.top, cell.right, cell.bottom, 4, 4);
            SelectObject(dc, previous);
            DeleteObject(highlight);
        }

        wchar_t label[4];
        swprintf_s(label, L"%zu", i + 1);
        SetTextColor(dc, i == selected_ ? kSelectedText : kIndexText);
        SelectObject(dc, index_font);
        TextOutW(dc, cell.left + 6, cell.top + 6, label, static_cast<int>(wcslen(label)));

        SetTextColor(dc, i == selected_ ? kSelectedText : kText);
        SelectObject(dc, font);
        TextOutW(dc, cell.left + 6 + 14, cell.top + 3, candidates_[i].c_str(),
                 static_cast<int>(candidates_[i].size()));
        SelectObject(dc, old);
        x += cell_width;
    }

    DeleteObject(font);
    DeleteObject(index_font);
    EndPaint(hwnd_, &ps);
}

void CandidateWindow::MoveTo(POINT caret) {
    if (hwnd_ == nullptr || !visible_) {
        return;
    }
    SetWindowPos(hwnd_, HWND_TOPMOST, caret.x, caret.y, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CandidateWindow::Show(HWND owner, POINT caret, const std::vector<std::wstring>& candidates,
                           size_t selected, const std::wstring& preedit) {
    owner_ = owner;
    candidates_ = candidates;
    selected_ = std::min(selected, candidates_.empty() ? 0 : candidates_.size() - 1);
    preedit_ = preedit;
    if (!EnsureCreated(instance_)) {
        return;
    }
    ChimeLog(L"candidate Show caret=(%ld,%ld) count=%zu selected=%zu hwnd=%p", caret.x, caret.y,
             candidates_.size(), selected_, hwnd_);
    ResizeToContent();
    SetWindowPos(hwnd_, HWND_TOPMOST, caret.x, caret.y, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, TRUE);
    visible_ = true;
}

void CandidateWindow::Hide() {
    if (hwnd_ != nullptr && visible_) {
        ShowWindow(hwnd_, SW_HIDE);
    }
    visible_ = false;
}
