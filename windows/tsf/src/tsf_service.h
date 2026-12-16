// TSF text service for Chime: turns pinyin keystrokes into candidates served by `chime-headless`.
//
// Scope of this shell (first Windows drop):
//  * `ITfTextInputProcessor` + `ITfThreadMgrEventSink` + `ITfKeyEventSink` + `ITfCompositionSink`
//    + `ITfThreadFocusSink` implemented directly on raw COM (no WRL, no C++/WinRT) so the DLL stays
//    small and can be built with either MSVC or a mingw toolchain.
//  * One composition per context; pinyin is accumulated in the shell, the engine decides the text.
//  * Candidate list lives in [`CandidateWindow`] (plain popup), not `ITfCandidateListUIElement`.
//
// Not implemented on purpose (see README): voice, rewrite, smart punctuation, EAGLE ghost text,
// per-app LoRA routing — all of them need the Metal-only side cars.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <msctf.h>

#include <string>
#include <vector>

// `TF_CLIENTID_NULL` lives in the Windows SDK's msctf.h; mingw-w64 omits it, and TSF's own
// convention is simply "no client id yet".
#define CHIME_CLIENTID_NULL (static_cast<TfClientId>(0))
// Also missing from mingw-w64's msctf.h; the SDK defines it as an all-ones cookie.
#ifndef TF_INVALID_EDIT_COOKIE
#define TF_INVALID_EDIT_COOKIE (static_cast<TfEditCookie>(0))
#endif

#include "candidate_window.h"
#include "daemon_client.h"

class CChimeTextService final : public ITfTextInputProcessor,
                                public ITfThreadMgrEventSink,
                                public ITfKeyEventSink,
                                public ITfCompositionSink,
                                public ITfThreadFocusSink {
public:
    CChimeTextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor
    //
    // Only the base interface: `ITfTextInputProcessorEx` (ActivateEx) adds a flag for "restore the
    // previous composition after focus comes back", which this shell does not need, and the
    // mingw-w64 headers do not declare it. TSF falls back to `Activate` when the QI fails.
    STDMETHODIMP Activate(ITfThreadMgr* thread_mgr, TfClientId client_id) override;
    STDMETHODIMP Deactivate() override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* doc_mgr) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* doc_mgr) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* focused, ITfDocumentMgr* previous) override;
    STDMETHODIMP OnPushContext(ITfContext* context) override;
    STDMETHODIMP OnPopContext(ITfContext* context) override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL foreground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam,
                               BOOL* eaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* context, WPARAM wparam, LPARAM lparam,
                             BOOL* eaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* context, WPARAM wparam, LPARAM lparam, BOOL* eaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* context, REFGUID guid, BOOL* eaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ec, ITfComposition* composition) override;

    // ITfThreadFocusSink
    STDMETHODIMP OnSetThreadFocus() override;
    STDMETHODIMP OnKillThreadFocus() override;

    // Composition helpers. Public only because `CChimeEditSession` (file-static in the .cpp) has to
    // call them from inside `DoEditSession`, where the text service itself is not the caller.
    HRESULT UpdateComposition(ITfContext* context, TfEditCookie ec, const std::wstring& text);
    HRESULT EndCompositionWith(ITfContext* context, TfEditCookie ec, const std::wstring& text);

private:
    ~CChimeTextService();

    void ClearComposition();

    // Keystroke handling.
    bool HandleCharacter(ITfContext* context, wchar_t ch);
    bool HandleBackspace(ITfContext* context);
    bool HandleCommitSelected(ITfContext* context);
    bool HandleCancel(ITfContext* context);
    bool HandleNavigation(ITfContext* context, WPARAM key);

    // Engine round trip for the current pinyin buffer.
    void RefreshFromEngine();
    void CommitIndex(ITfContext* context, size_t index);
    void RequestEdit(ITfContext* context, bool commit, const std::wstring& text);

    // Caret position in screen coordinates (bottom-left of the composition range).
    void UpdateCandidateWindowPosition(ITfContext* context);

    ITfThreadMgr* thread_mgr_ = nullptr;
    TfClientId client_id_ = CHIME_CLIENTID_NULL;
    DWORD thread_mgr_cookie_ = TF_INVALID_COOKIE;
    DWORD key_sink_cookie_ = TF_INVALID_COOKIE;
    DWORD focus_cookie_ = TF_INVALID_COOKIE;
    ITfContext* context_ = nullptr;  // not owned; cleared on focus loss/pop
    ITfComposition* composition_ = nullptr;
    ITfRange* composition_range_ = nullptr;

    std::string pinyin_;             // ascii keystrokes accumulated for the engine
    std::wstring preedit_;           // what the engine echoed back
    std::vector<std::wstring> candidates_;
    size_t selected_ = 0;
    bool engine_pending_ = false;

    ChimeDaemonClient client_;
    CandidateWindow window_;
    LONG ref_count_ = 1;
};
