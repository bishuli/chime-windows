// Lightweight candidate popup: a non-activating GDI window (no DirectWrite, no UI Automation) that
// paints up to 9 candidates horizontally with the selected one highlighted.
//
// Deliberately *not* `ITfCandidateListUIElement`: that interface buys IME-level integration
// (touch keyboard, accessibility tree) but costs several hundred lines and a UIA provider. A plain
// popup is what a first Windows drop needs, and it keeps the shell under 1k lines of C++.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string>
#include <vector>

class CandidateWindow {
public:
    CandidateWindow() = default;
    ~CandidateWindow();

    CandidateWindow(const CandidateWindow&) = delete;
    CandidateWindow& operator=(const CandidateWindow&) = delete;

    // Creates the window lazily. `instance` is the DLL's HINSTANCE.
    bool EnsureCreated(HINSTANCE instance);

    // Shows the candidates under `caret` (screen coordinates of the composition start).
    void Show(HWND owner, POINT caret, const std::vector<std::wstring>& candidates,
              size_t selected, const std::wstring& preedit);

    void Hide();
    void MoveTo(POINT caret);
    bool visible() const { return visible_; }

private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(UINT msg, WPARAM wp, LPARAM lp);
    void Repaint();
    void ResizeToContent();

    HWND hwnd_ = nullptr;
    HWND owner_ = nullptr;
    HINSTANCE instance_ = nullptr;
    std::vector<std::wstring> candidates_;
    std::wstring preedit_;
    size_t selected_ = 0;
    bool visible_ = false;
};
