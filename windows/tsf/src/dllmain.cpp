// DLL entry point, COM class factory and registration for the Chime TSF text service.
//
// Registration registers three things:
//   1. the COM in-proc server (`CLSID\{…}\InprocServer32`),
//   2. the CTF text-service keys (`HKLM\SOFTWARE\Microsoft\CTF\TIP\{CLSID}\…`),
//   3. the zh-CN language profile, so the service shows up in the Windows language list.
//
// Run `regsvr32 chime_tsf.dll` from an **elevated** prompt (HKLM), then sign out and back in:
// TSF builds its service list at logon.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <msctf.h>
#include <olectl.h>

#include <new>
#include <string>

#include "chime_ids.h"
#include "tsf_service.h"

const CLSID CLSID_ChimeTextService = {0x6e1f9a21,
                                      0x8c4b,
                                      0x4c57,
                                      {0x9d, 0x0e, 0x1b, 0x7c, 0x6a, 0x9e, 0x4f, 0x31}};

const GUID GUID_ChimeProfile = {0x3b7d2f55,
                                0x1a46,
                                0x4c1d,
                                {0x9f, 0x8e, 0x2d, 0x4a, 0x7b, 0x6c, 0x0e, 0x22}};

namespace {

HINSTANCE g_instance = nullptr;
LONG g_object_count = 0;

class CChimeClassFactory final : public IClassFactory {
public:
    CChimeClassFactory() : ref_count_(1) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_INVALIDARG;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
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

    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override {
        if (ppv == nullptr) {
            return E_INVALIDARG;
        }
        *ppv = nullptr;
        if (outer != nullptr) {
            return CLASS_E_NOAGGREGATION;
        }
        auto* service = new (std::nothrow) CChimeTextService();
        if (service == nullptr) {
            return E_OUTOFMEMORY;
        }
        const HRESULT hr = service->QueryInterface(riid, ppv);
        service->Release();
        return hr;
    }

    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            InterlockedIncrement(&g_object_count);
        } else {
            InterlockedDecrement(&g_object_count);
        }
        return S_OK;
    }

private:
    ~CChimeClassFactory() = default;
    LONG ref_count_;
};

// `RegDeleteTreeW` exists in advapi32 since Vista but is missing from the mingw-w64 headers, so the
// recursive delete is done here instead of relying on an undeclared import.
LSTATUS DeleteRegTreeLocal(HKEY root, const wchar_t* path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path, 0, KEY_READ | KEY_WRITE, &key) != ERROR_SUCCESS) {
        return ERROR_FILE_NOT_FOUND;
    }
    wchar_t name[512];
    for (;;) {
        DWORD size = ARRAYSIZE(name);
        if (RegEnumKeyExW(key, 0, name, &size, nullptr, nullptr, nullptr, nullptr) !=
            ERROR_SUCCESS) {
            break;
        }
        DeleteRegTreeLocal(key, name);
    }
    RegCloseKey(key);
    return RegDeleteKeyW(root, path);
}

bool SetRegString(HKEY root, const wchar_t* path, const wchar_t* name, const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return false;
    }
    const LSTATUS status =
        RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool SetRegDword(HKEY root, const wchar_t* path, const wchar_t* name, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, path, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return false;
    }
    const LSTATUS status = RegSetValueExW(key, name, 0, REG_DWORD,
                                          reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

std::wstring ModulePath() {
    wchar_t buffer[MAX_PATH * 2]{};
    GetModuleFileNameW(g_instance, buffer, ARRAYSIZE(buffer));
    return std::wstring(buffer);
}

void RegisterComServer(const std::wstring& dll_path) {
    const std::wstring clsid_key = std::wstring(L"CLSID\\") + CHIME_CLSID_STR;
    SetRegString(HKEY_CLASSES_ROOT, clsid_key.c_str(), nullptr, L"Chime 拼音输入法");
    const std::wstring inproc = clsid_key + L"\\InprocServer32";
    SetRegString(HKEY_CLASSES_ROOT, inproc.c_str(), nullptr, dll_path);
    SetRegString(HKEY_CLASSES_ROOT, inproc.c_str(), L"ThreadingModel", L"Apartment");
}

void RegisterTipKeys() {
    const std::wstring tip = std::wstring(L"SOFTWARE\\Microsoft\\CTF\\TIP\\") + CHIME_CLSID_STR;
    // The language profile must exist under the TIP before TSF will load the service.
    const std::wstring profile =
        tip + L"\\LanguageProfile\\0x00000804\\{3B7D2F55-1A46-4C1D-9F8E-2D4A7B6C0E22}";
    SetRegString(HKEY_LOCAL_MACHINE, profile.c_str(), L"Description", CHIME_DESCRIPTION);
    SetRegDword(HKEY_LOCAL_MACHINE, profile.c_str(), L"Enable", 1);
    SetRegDword(HKEY_LOCAL_MACHINE, profile.c_str(), L"IconIndex", 0);
    SetRegString(HKEY_LOCAL_MACHINE, tip.c_str(), nullptr, CHIME_DESCRIPTION);
}

// Best effort: ask CTF to enable the profile immediately instead of waiting for the next logon.
void EnableProfileNow() {
    ITfInputProcessorProfiles* profiles = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfInputProcessorProfiles,
                                reinterpret_cast<void**>(&profiles))) ||
        profiles == nullptr) {
        return;
    }
    profiles->AddLanguageProfile(CLSID_ChimeTextService, CHIME_LANGID, GUID_ChimeProfile,
                                 CHIME_PROFILE_NAME, static_cast<ULONG>(wcslen(CHIME_PROFILE_NAME)),
                                 nullptr, 0, 0);
    profiles->EnableLanguageProfile(CLSID_ChimeTextService, CHIME_LANGID, GUID_ChimeProfile, TRUE);
    profiles->Release();
}

// Without the keyboard category entry TSF enumerates the profile with a zero catid, so it never
// appears as a keyboard input method and Win+Space / activation ignores it.
void RegisterCategoryNow() {
    ITfCategoryMgr* category_mgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITfCategoryMgr,
                                   reinterpret_cast<void**>(&category_mgr))) &&
        category_mgr != nullptr) {
        category_mgr->RegisterCategory(CLSID_ChimeTextService, GUID_TFCAT_TIP_KEYBOARD,
                                       CLSID_ChimeTextService);
        category_mgr->Release();
    }
}

void UnregisterCategoryNow() {
    ITfCategoryMgr* category_mgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITfCategoryMgr,
                                   reinterpret_cast<void**>(&category_mgr))) &&
        category_mgr != nullptr) {
        category_mgr->UnregisterCategory(CLSID_ChimeTextService, GUID_TFCAT_TIP_KEYBOARD,
                                         CLSID_ChimeTextService);
        category_mgr->Release();
    }
}

}  // namespace

// ------------------------------------------------------------- DllMain

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_instance = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

// --------------------------------------------------------- COM exports

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (ppv == nullptr) {
        return E_INVALIDARG;
    }
    if (!IsEqualCLSID(rclsid, CLSID_ChimeTextService)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    auto* factory = new (std::nothrow) CChimeClassFactory();
    if (factory == nullptr) {
        return E_OUTOFMEMORY;
    }
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return g_object_count == 0 ? S_OK : S_FALSE;
}

// ------------------------------------------------------- registration

STDAPI DllRegisterServer() {
    const std::wstring dll_path = ModulePath();
    RegisterComServer(dll_path);
    RegisterTipKeys();
    EnableProfileNow();
    RegisterCategoryNow();
    return S_OK;
}

STDAPI DllUnregisterServer() {
    const std::wstring clsid_key = std::wstring(L"CLSID\\") + CHIME_CLSID_STR;
    DeleteRegTreeLocal(HKEY_CLASSES_ROOT, clsid_key.c_str());
    const std::wstring tip = std::wstring(L"SOFTWARE\\Microsoft\\CTF\\TIP\\") + CHIME_CLSID_STR;
    DeleteRegTreeLocal(HKEY_LOCAL_MACHINE, tip.c_str());

    UnregisterCategoryNow();

    ITfInputProcessorProfiles* profiles = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ITfInputProcessorProfiles,
                                   reinterpret_cast<void**>(&profiles))) &&
        profiles != nullptr) {
        profiles->RemoveLanguageProfile(CLSID_ChimeTextService, CHIME_LANGID, GUID_ChimeProfile);
        profiles->Release();
    }
    return S_OK;
}
