#include "tsf_service.h"

#include <algorithm>
#include <cwctype>

#include "chime_ids.h"
#include "tsf_log.h"

static bool ShortcutModifierDown() {
    return (GetKeyState(VK_CONTROL) & 0x8000) != 0 || (GetKeyState(VK_MENU) & 0x8000) != 0 ||
           (GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0;
}

namespace {

// Keys the shell swallows while a composition is active.
constexpr WPARAM kVkSpace = VK_SPACE;
constexpr WPARAM kVkReturn = VK_RETURN;
constexpr WPARAM kVkEscape = VK_ESCAPE;
constexpr WPARAM kVkBack = VK_BACK;

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) {
        return std::wstring();
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                         nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// One edit session: either refresh the composition text or finish it with committed text.
class CChimeEditSession final : public ITfEditSession {
public:
    CChimeEditSession(CChimeTextService* service, ITfContext* context, bool commit,
                      std::wstring text)
        : ref_count_(1), service_(service), context_(context), commit_(commit), text_(std::move(text)) {
        service_->AddRef();
        context_->AddRef();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_INVALIDARG;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppv = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_count_)); }

    STDMETHODIMP_(ULONG) Release() override {
        const LONG count = InterlockedDecrement(&ref_count_);
        if (count == 0) {
            delete this;
        }
        return static_cast<ULONG>(count);
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        if (service_ == nullptr) {
            return S_OK;
        }
        return commit_ ? service_->EndCompositionWith(context_, ec, text_)
                       : service_->UpdateComposition(context_, ec, text_);
    }

private:
    ~CChimeEditSession() {
        if (context_ != nullptr) {
            context_->Release();
        }
        if (service_ != nullptr) {
            service_->Release();
        }
    }

    LONG ref_count_;
    CChimeTextService* service_;
    ITfContext* context_;
    bool commit_;
    std::wstring text_;
};

}  // namespace

CChimeTextService::CChimeTextService() = default;

CChimeTextService::~CChimeTextService() {
    ClearComposition();
}

// ---------------------------------------------------------------- IUnknown

STDMETHODIMP CChimeTextService::QueryInterface(REFIID riid, void** ppv) {
    if (ppv == nullptr) {
        return E_INVALIDARG;
    }
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfTextInputProcessor)) {
        *ppv = static_cast<ITfTextInputProcessor*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *ppv = static_cast<ITfThreadMgrEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *ppv = static_cast<ITfKeyEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
        *ppv = static_cast<ITfCompositionSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadFocusSink)) {
        *ppv = static_cast<ITfThreadFocusSink*>(this);
    } else {
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CChimeTextService::AddRef() {
    return static_cast<ULONG>(InterlockedIncrement(&ref_count_));
}

STDMETHODIMP_(ULONG) CChimeTextService::Release() {
    const LONG count = InterlockedDecrement(&ref_count_);
    if (count == 0) {
        delete this;
    }
    return static_cast<ULONG>(count);
}

// ------------------------------------------------------- activation

STDMETHODIMP CChimeTextService::Activate(ITfThreadMgr* thread_mgr, TfClientId client_id) {
    if (thread_mgr == nullptr) {
        return E_INVALIDARG;
    }
    thread_mgr_ = thread_mgr;
    thread_mgr_->AddRef();
    client_id_ = client_id;
    ChimeLog(L"Activate tid=%lu client_id=%lu", static_cast<unsigned long>(GetCurrentThreadId()),
             static_cast<unsigned long>(client_id_));

    // Sinks are advised through `ITfSource`, not through `ITfThreadMgr` itself.
    ITfSource* source = nullptr;
    HRESULT hr = thread_mgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source));
    ChimeLog(L"Activate QI(ITfSource) hr=0x%08lx source=%p", static_cast<unsigned long>(hr),
             static_cast<void*>(source));
    if (FAILED(hr) || source == nullptr) {
        return E_FAIL;
    }
    hr = source->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this),
                            &thread_mgr_cookie_);
    ChimeLog(L"Activate AdviseSink(ThreadMgrEventSink) hr=0x%08lx cookie=%lu",
             static_cast<unsigned long>(hr), static_cast<unsigned long>(thread_mgr_cookie_));

    ITfKeystrokeMgr* keystroke_mgr = nullptr;
    hr = thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr,
                                     reinterpret_cast<void**>(&keystroke_mgr));
    ChimeLog(L"Activate QI(ITfKeystrokeMgr) hr=0x%08lx mgr=%p", static_cast<unsigned long>(hr),
             static_cast<void*>(keystroke_mgr));
    if (SUCCEEDED(hr) && keystroke_mgr != nullptr) {
        hr = keystroke_mgr->AdviseKeyEventSink(client_id_, static_cast<ITfKeyEventSink*>(this),
                                               TRUE);
        ChimeLog(L"Activate AdviseKeyEventSink hr=0x%08lx", static_cast<unsigned long>(hr));
        keystroke_mgr->Release();
    }

    // Thread-focus notifications are what let a text service dismiss its popup when the user
    // switches away.
    hr = source->AdviseSink(IID_ITfThreadFocusSink, static_cast<ITfThreadFocusSink*>(this),
                            &focus_cookie_);
    ChimeLog(L"Activate AdviseSink(ThreadFocusSink) hr=0x%08lx cookie=%lu",
             static_cast<unsigned long>(hr), static_cast<unsigned long>(focus_cookie_));
    source->Release();
    return S_OK;
}

STDMETHODIMP CChimeTextService::Deactivate() {
    ChimeLog(L"Deactivate");
    ClearComposition();
    window_.Hide();

    if (thread_mgr_ != nullptr) {
        if (client_id_ != CHIME_CLIENTID_NULL) {
            ITfKeystrokeMgr* keystroke_mgr = nullptr;
            if (SUCCEEDED(thread_mgr_->QueryInterface(
                    IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keystroke_mgr))) &&
                keystroke_mgr != nullptr) {
                keystroke_mgr->UnadviseKeyEventSink(client_id_);
                keystroke_mgr->Release();
            }
            key_sink_cookie_ = TF_INVALID_COOKIE;
        }
        ITfSource* source = nullptr;
        if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource,
                                                  reinterpret_cast<void**>(&source))) &&
            source != nullptr) {
            if (focus_cookie_ != TF_INVALID_COOKIE) {
                source->UnadviseSink(focus_cookie_);
                focus_cookie_ = TF_INVALID_COOKIE;
            }
            if (thread_mgr_cookie_ != TF_INVALID_COOKIE) {
                source->UnadviseSink(thread_mgr_cookie_);
                thread_mgr_cookie_ = TF_INVALID_COOKIE;
            }
            source->Release();
        }
        thread_mgr_->Release();
        thread_mgr_ = nullptr;
    }
    if (context_ != nullptr) {
        context_->Release();
        context_ = nullptr;
    }
    client_id_ = CHIME_CLIENTID_NULL;
    return S_OK;
}

// ------------------------------------------------- ITfThreadMgrEventSink

STDMETHODIMP CChimeTextService::OnInitDocumentMgr(ITfDocumentMgr*) {
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnUninitDocumentMgr(ITfDocumentMgr*) {
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnSetFocus(ITfDocumentMgr* focused, ITfDocumentMgr*) {
    if (context_ != nullptr) {
        context_->Release();
        context_ = nullptr;
    }
    ClearComposition();
    window_.Hide();
    pinyin_.clear();
    preedit_.clear();
    candidates_.clear();
    if (focused != nullptr) {
        focused->GetTop(&context_);
    }
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnPushContext(ITfContext* context) {
    if (context_ != nullptr) {
        context_->Release();
    }
    context_ = context;
    if (context_ != nullptr) {
        context_->AddRef();
    }
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnPopContext(ITfContext* context) {
    if (context_ == context && context_ != nullptr) {
        context_->Release();
        context_ = nullptr;
        ClearComposition();
        window_.Hide();
    }
    return S_OK;
}

// ------------------------------------------------------- ITfKeyEventSink

STDMETHODIMP CChimeTextService::OnSetFocus(BOOL /*foreground*/) {
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnTestKeyDown(ITfContext* context, WPARAM wparam, LPARAM,
                                              BOOL* eaten) {
    if (eaten == nullptr) {
        return E_INVALIDARG;
    }
    *eaten = FALSE;
    if (context == nullptr) {
        return S_OK;
    }
    if (ShortcutModifierDown()) {
        return S_OK;  // Ctrl/Alt/Win shortcuts belong to the host app
    }
    const bool composing = !pinyin_.empty();
    if (wparam >= 'A' && wparam <= 'Z') {
        *eaten = TRUE;  // letters always start/continue a composition
        return S_OK;
    }
    if (wparam == VK_OEM_7 && (GetKeyState(VK_SHIFT) & 0x8000) == 0) {
        *eaten = composing ? TRUE : FALSE;  // apostrophe separates syllables
        return S_OK;
    }
    if (composing) {
        switch (wparam) {
        case kVkSpace:
        case kVkReturn:
        case kVkEscape:
        case kVkBack:
        case VK_UP:
        case VK_DOWN:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_PRIOR:
        case VK_NEXT:
            *eaten = TRUE;
            break;
        default:
            if (wparam >= '1' && wparam <= '9') {
                *eaten = TRUE;
            }
            break;
        }
    }
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnKeyDown(ITfContext* context, WPARAM wparam, LPARAM,
                                          BOOL* eaten) {
    if (eaten == nullptr) {
        return E_INVALIDARG;
    }
    *eaten = FALSE;
    if (context == nullptr) {
        return S_OK;
    }
    if (ShortcutModifierDown()) {
        return S_OK;  // Ctrl/Alt/Win shortcuts belong to the host app
    }
    if (context_ != context) {
        OnPushContext(context);
    }
    ChimeLog(L"OnKeyDown wparam=0x%04x pinyin=[%hs]", static_cast<unsigned>(wparam),
             pinyin_.c_str());

    bool handled = false;
    if (wparam >= 'A' && wparam <= 'Z') {
        handled = HandleCharacter(context, static_cast<wchar_t>(wparam - 'A' + 'a'));
    } else if (wparam == VK_OEM_7) {
        handled = HandleCharacter(context, L'\'');
    } else if (wparam == kVkBack && !pinyin_.empty()) {
        handled = HandleBackspace(context);
    } else if ((wparam == kVkSpace || wparam == kVkReturn) && !pinyin_.empty()) {
        handled = HandleCommitSelected(context);
    } else if (wparam == kVkEscape && !pinyin_.empty()) {
        handled = HandleCancel(context);
    } else if (!pinyin_.empty() && HandleNavigation(context, wparam)) {
        handled = true;
    } else if (!pinyin_.empty() && wparam >= '1' && wparam <= '9') {
        const size_t index = wparam - '1';
        if (index < candidates_.size()) {
            CommitIndex(context, index);
            handled = true;
        }
    }
    *eaten = handled ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnTestKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* eaten) {
    if (eaten == nullptr) {
        return E_INVALIDARG;
    }
    *eaten = FALSE;
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* eaten) {
    if (eaten == nullptr) {
        return E_INVALIDARG;
    }
    *eaten = FALSE;
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnPreservedKey(ITfContext*, REFGUID, BOOL* eaten) {
    if (eaten == nullptr) {
        return E_INVALIDARG;
    }
    *eaten = FALSE;
    return S_OK;
}

// -------------------------------------------------- ITfCompositionSink

STDMETHODIMP CChimeTextService::OnCompositionTerminated(TfEditCookie, ITfComposition*) {
    // The application (or another service) ended our composition: drop our state silently.
    if (composition_ != nullptr) {
        composition_->Release();
        composition_ = nullptr;
    }
    if (composition_range_ != nullptr) {
        composition_range_->Release();
        composition_range_ = nullptr;
    }
    pinyin_.clear();
    preedit_.clear();
    candidates_.clear();
    selected_ = 0;
    window_.Hide();
    return S_OK;
}

// -------------------------------------------------- ITfThreadFocusSink

STDMETHODIMP CChimeTextService::OnSetThreadFocus() {
    return S_OK;
}

STDMETHODIMP CChimeTextService::OnKillThreadFocus() {
    window_.Hide();
    return S_OK;
}

// ------------------------------------------------------ keystroke logic

bool CChimeTextService::HandleCharacter(ITfContext* context, wchar_t ch) {
    if (pinyin_.size() >= 48) {
        return false;
    }
    // Send the raw keystrokes; the engine segments syllables itself (`jintian` -> `jin'tian`).
    pinyin_.push_back(static_cast<char>(ch));
    selected_ = 0;
    RefreshFromEngine();
    ChimeLog(L"HandleCharacter ch=%c pinyin=[%hs] preedit_len=%zu candidates=%zu", ch,
             pinyin_.c_str(), preedit_.size(), candidates_.size());
    RequestEdit(context, false, preedit_);
    UpdateCandidateWindowPosition(context);
    return true;
}

bool CChimeTextService::HandleBackspace(ITfContext* context) {
    if (pinyin_.empty()) {
        return false;
    }
    pinyin_.pop_back();
    if (!pinyin_.empty() && pinyin_.back() == '\'') {
        pinyin_.pop_back();
    }
    selected_ = 0;
    if (pinyin_.empty()) {
        ClearComposition();
        window_.Hide();
        RequestEdit(context, true, L"");
        return true;
    }
    RefreshFromEngine();
    RequestEdit(context, false, preedit_);
    UpdateCandidateWindowPosition(context);
    return true;
}

bool CChimeTextService::HandleCommitSelected(ITfContext* context) {
    if (candidates_.empty()) {
        // Nothing from the engine yet: commit the raw pinyin so keystrokes are never lost.
        const std::wstring raw = Utf8ToWide(pinyin_);
        pinyin_.clear();
        RequestEdit(context, true, raw);
        return true;
    }
    CommitIndex(context, selected_);
    return true;
}

bool CChimeTextService::HandleCancel(ITfContext* context) {
    pinyin_.clear();
    preedit_.clear();
    candidates_.clear();
    selected_ = 0;
    window_.Hide();
    RequestEdit(context, true, L"");
    return true;
}

bool CChimeTextService::HandleNavigation(ITfContext* context, WPARAM key) {
    if (candidates_.empty()) {
        return false;
    }
    const size_t page = static_cast<size_t>(CHIME_MAX_CANDIDATES);
    switch (key) {
    case VK_DOWN:
        selected_ = (selected_ + 1) % candidates_.size();
        break;
    case VK_UP:
        selected_ = (selected_ + candidates_.size() - 1) % candidates_.size();
        break;
    case VK_RIGHT:
    case VK_NEXT:
        selected_ = (std::min)(selected_ + page, candidates_.size() - 1);
        break;
    case VK_LEFT:
    case VK_PRIOR:
        selected_ = selected_ > page ? selected_ - page : 0;
        break;
    default:
        return false;
    }
    UpdateCandidateWindowPosition(context);
    return true;
}

void CChimeTextService::RefreshFromEngine() {
    if (pinyin_.empty()) {
        preedit_.clear();
        candidates_.clear();
        return;
    }
    // The daemon keeps a per-connection engine session and feeds every byte of `input` as a key,
    // so reset it first and replay the whole pinyin buffer to get a clean composition.
    client_.Reset();
    ChimeResponse response;
    const bool transport_ok = client_.Type(pinyin_, false, CHIME_WAIT_MS, &response);
    ChimeLog(L"RefreshFromEngine pinyin=[%hs] transport=%d ok=%d error=[%hs] last_error=[%hs] total=%d cands=%zu",
             pinyin_.c_str(), transport_ok ? 1 : 0, response.ok ? 1 : 0, response.error.c_str(),
             client_.last_error().c_str(), response.total, response.candidates.size());
    if (!transport_ok || !response.ok) {
        preedit_ = Utf8ToWide(pinyin_);
        candidates_.clear();
        return;
    }
    preedit_ = Utf8ToWide(response.preedit.empty() ? pinyin_ : response.preedit);
    candidates_.clear();
    for (const auto& candidate : response.candidates) {
        candidates_.push_back(Utf8ToWide(candidate.text));
    }
    engine_pending_ = response.pending;
    if (selected_ >= candidates_.size()) {
        selected_ = 0;
    }
}

void CChimeTextService::CommitIndex(ITfContext* context, size_t index) {
    const std::wstring text =
        index < candidates_.size() ? candidates_[index] : Utf8ToWide(pinyin_);
    pinyin_.clear();
    preedit_.clear();
    candidates_.clear();
    selected_ = 0;
    window_.Hide();
    RequestEdit(context, true, text);
    client_.Reset();
}

void CChimeTextService::RequestEdit(ITfContext* context, bool commit, const std::wstring& text) {
    if (context == nullptr || client_id_ == CHIME_CLIENTID_NULL) {
        return;
    }
    auto* session = new CChimeEditSession(this, context, commit, text);
    HRESULT edit_result = S_OK;
    const HRESULT hr = context->RequestEditSession(
        client_id_, session, TF_ES_SYNC | TF_ES_READWRITE, &edit_result);
    ChimeLog(L"RequestEdit commit=%d text=[%ls] hr=0x%08lx edit_result=0x%08lx", commit ? 1 : 0,
             text.c_str(), static_cast<unsigned long>(hr), static_cast<unsigned long>(edit_result));
    session->Release();
    if (FAILED(hr) && commit) {
        // Never lose the user's text: fall back to inserting at the selection.
        ITfInsertAtSelection* insert = nullptr;
        if (SUCCEEDED(context->QueryInterface(IID_ITfInsertAtSelection,
                                              reinterpret_cast<void**>(&insert))) &&
            insert != nullptr) {
            ITfRange* range = nullptr;
            // Outside an edit session the cookie is invalid, which is exactly what TF_IAS_QUERYONLY
            // asks for: the call is documented to ignore the cookie and only hand back a range.
            if (SUCCEEDED(insert->InsertTextAtSelection(TF_INVALID_EDIT_COOKIE, TF_IAS_QUERYONLY,
                                                        text.c_str(),
                                                        static_cast<ULONG>(text.size()), &range)) &&
                range != nullptr) {
                range->Release();
            }
            insert->Release();
        }
    }
}

// ------------------------------------------------------ composition edits

HRESULT CChimeTextService::UpdateComposition(ITfContext* context, TfEditCookie ec,
                                             const std::wstring& text) {
    const std::wstring shown = text.empty() ? Utf8ToWide(pinyin_) : text;
    ChimeLog(L"UpdateComposition text=[%ls] has_composition=%d has_range=%d", shown.c_str(),
             composition_ != nullptr ? 1 : 0, composition_range_ != nullptr ? 1 : 0);
    if (shown.empty()) {
        return EndCompositionWith(context, ec, L"");
    }

    if (composition_ == nullptr) {
        ITfInsertAtSelection* insert = nullptr;
        if (FAILED(context->QueryInterface(IID_ITfInsertAtSelection,
                                           reinterpret_cast<void**>(&insert))) ||
            insert == nullptr) {
            return E_FAIL;
        }
        ITfRange* range = nullptr;
        // Same signature as above: (cookie, flags, text, length, range). Query-only mode ignores the
        // cookie but the parameter is a DWORD flags slot, not a range pointer.
        HRESULT hr = insert->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, L"", 0, &range);
        insert->Release();
        ChimeLog(L"UpdateComposition InsertTextAtSelection hr=0x%08lx range=%p",
                 static_cast<unsigned long>(hr), static_cast<void*>(range));
        if (FAILED(hr) || range == nullptr) {
            return hr;
        }
        ITfContextComposition* context_composition = nullptr;
        hr = context->QueryInterface(IID_ITfContextComposition,
                                     reinterpret_cast<void**>(&context_composition));
        if (FAILED(hr) || context_composition == nullptr) {
            range->Release();
            return hr;
        }
        ITfComposition* composition = nullptr;
        hr = context_composition->StartComposition(ec, range,
                                                   static_cast<ITfCompositionSink*>(this),
                                                   &composition);
        context_composition->Release();
        ChimeLog(L"UpdateComposition StartComposition hr=0x%08lx composition=%p",
                 static_cast<unsigned long>(hr), static_cast<void*>(composition));
        if (FAILED(hr) || composition == nullptr) {
            range->Release();
            return hr;
        }
        range->Release();
        composition_ = composition;

        ITfRange* composition_range = nullptr;
        if (SUCCEEDED(composition_->GetRange(&composition_range)) && composition_range != nullptr) {
            composition_range_ = composition_range;
        }
    }

    if (composition_range_ == nullptr) {
        return E_FAIL;
    }
    // Replace the whole composition range with the new preedit text.
    const HRESULT hr_set =
        composition_range_->SetText(ec, 0, shown.c_str(), static_cast<LONG>(shown.size()));
    ChimeLog(L"UpdateComposition SetText len=%zu hr=0x%08lx", shown.size(),
             static_cast<unsigned long>(hr_set));
    return hr_set;
}

HRESULT CChimeTextService::EndCompositionWith(ITfContext* context, TfEditCookie ec,
                                              const std::wstring& text) {
    ChimeLog(L"EndCompositionWith text=[%ls] has_composition=%d", text.c_str(),
             composition_ != nullptr ? 1 : 0);
    if (composition_ != nullptr && composition_range_ != nullptr) {
        const HRESULT hr_set =
            composition_range_->SetText(ec, 0, text.c_str(), static_cast<LONG>(text.size()));
        ChimeLog(L"EndCompositionWith SetText hr=0x%08lx", static_cast<unsigned long>(hr_set));
        composition_->EndComposition(ec);
        composition_->Release();
        composition_ = nullptr;
    } else if (!text.empty()) {
        ITfInsertAtSelection* insert = nullptr;
        if (SUCCEEDED(context->QueryInterface(IID_ITfInsertAtSelection,
                                              reinterpret_cast<void**>(&insert))) &&
            insert != nullptr) {
            ITfRange* range = nullptr;
            insert->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, text.c_str(),
                                          static_cast<ULONG>(text.size()), &range);
            if (range != nullptr) {
                range->Release();
            }
            insert->Release();
        }
    }
    if (composition_range_ != nullptr) {
        composition_range_->Release();
        composition_range_ = nullptr;
    }
    return S_OK;
}

void CChimeTextService::ClearComposition() {
    if (composition_range_ != nullptr) {
        composition_range_->Release();
        composition_range_ = nullptr;
    }
    if (composition_ != nullptr) {
        composition_->Release();
        composition_ = nullptr;
    }
}

void CChimeTextService::UpdateCandidateWindowPosition(ITfContext* context) {
    if (candidates_.empty()) {
        window_.Hide();
        return;
    }
    if (context == nullptr || composition_range_ == nullptr) {
        return;
    }
    ITfContextView* view = nullptr;
    if (FAILED(context->GetActiveView(&view)) || view == nullptr) {
        return;
    }
    RECT rect{};
    BOOL clipped = FALSE;
    const HRESULT hr_ext = view->GetTextExt(TF_INVALID_COOKIE, composition_range_, &rect, &clipped);
    ChimeLog(L"UpdateCandidateWindowPosition GetTextExt hr=0x%08lx rect=(%ld,%ld,%ld,%ld) clipped=%d",
             static_cast<unsigned long>(hr_ext), rect.left, rect.top, rect.right, rect.bottom,
             clipped);
    POINT caret{0, 0};
    bool have_position = false;
    if (SUCCEEDED(hr_ext)) {
        caret = POINT{rect.left, rect.bottom + 4};
        have_position = true;
    } else {
        // TS_E_NOLAYOUT is common right after editing; fall back to the system caret if it lies
        // inside the context view, otherwise to the context view's own top-left corner.
        RECT screen_rect{};
        const bool have_screen = SUCCEEDED(view->GetScreenExt(&screen_rect));
        ChimeLog(L"UpdateCandidateWindowPosition GetScreenExt ok=%d rect=(%ld,%ld,%ld,%ld)",
                 have_screen ? 1 : 0, screen_rect.left, screen_rect.top, screen_rect.right,
                 screen_rect.bottom);
        GUITHREADINFO gti{};
        gti.cbSize = sizeof(gti);
        if (GetGUIThreadInfo(0, &gti) && gti.hwndCaret != nullptr) {
            const POINT mid{(gti.rcCaret.left + gti.rcCaret.right) / 2,
                            (gti.rcCaret.top + gti.rcCaret.bottom) / 2};
            const bool inside_screen = !have_screen || PtInRect(&screen_rect, mid);
            if (inside_screen) {
                caret = POINT{gti.rcCaret.left, gti.rcCaret.bottom + 4};
                have_position = true;
                ChimeLog(L"UpdateCandidateWindowPosition fallback caret=(%ld,%ld)", caret.x, caret.y);
            }
        }
        if (!have_position && have_screen) {
            caret = POINT{screen_rect.left + 16, screen_rect.top + 16};
            have_position = true;
            ChimeLog(L"UpdateCandidateWindowPosition fallback screenext=(%ld,%ld)", caret.x, caret.y);
        }
    }
    if (have_position) {
        window_.Show(nullptr, caret, candidates_, selected_, preedit_);
    }
    view->Release();
}
