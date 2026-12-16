/* Loads chime_tsf.dll the way COM would and asks for the text-service object.
 *
 * This is the only runtime check available without Windows: it proves the PE loads, the four
 * exports resolve, the class factory can create the object, and IUnknown/QueryInterface behave.
 * It does NOT exercise TSF itself (that needs a real thread manager inside explorer.exe).
 *
 *   x86_64-w64-mingw32-gcc -O2 -o selftest.exe selftest.c -lole32 -luuid
 *   wine selftest.exe chime_tsf.dll
 */
#include <windows.h>
#include <objbase.h>
/* msctf.h only declares the IIDs; INITGUID + initguid.h turns them into definitions. */
#define INITGUID
#include <initguid.h>
#include <msctf.h>
#include <stdio.h>

static const CLSID CLSID_Chime = {0x6e1f9a21, 0x8c4b, 0x4c57,
                                  {0x9d, 0x0e, 0x1b, 0x7c, 0x6a, 0x9e, 0x4f, 0x31}};

typedef HRESULT (WINAPI *PFN_GET_CLASS_OBJECT)(REFCLSID, REFIID, void **);
typedef HRESULT (WINAPI *PFN_CAN_UNLOAD)(void);
typedef HRESULT (WINAPI *PFN_REGISTER)(void);

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "chime_tsf.dll";
    HMODULE dll = LoadLibraryA(path);
    if (dll == NULL) {
        printf("FAIL LoadLibrary error=%lu\n", GetLastError());
        return 1;
    }
    printf("ok   LoadLibrary\n");

    PFN_GET_CLASS_OBJECT get_class = (PFN_GET_CLASS_OBJECT)GetProcAddress(dll, "DllGetClassObject");
    PFN_CAN_UNLOAD can_unload = (PFN_CAN_UNLOAD)GetProcAddress(dll, "DllCanUnloadNow");
    PFN_REGISTER reg = (PFN_REGISTER)GetProcAddress(dll, "DllRegisterServer");
    PFN_REGISTER unreg = (PFN_REGISTER)GetProcAddress(dll, "DllUnregisterServer");
    if (!get_class || !can_unload || !reg || !unreg) {
        printf("FAIL exports: get=%p can=%p reg=%p unreg=%p\n", get_class, can_unload, reg, unreg);
        return 1;
    }
    printf("ok   exports (4/4)\n");

    if (can_unload() != S_OK) {
        printf("FAIL DllCanUnloadNow should be S_OK before any object exists\n");
        return 1;
    }
    printf("ok   DllCanUnloadNow=S_OK\n");

    IClassFactory *factory = NULL;
    HRESULT hr = get_class(&CLSID_Chime, &IID_IClassFactory, (void **)&factory);
    if (FAILED(hr) || factory == NULL) {
        printf("FAIL DllGetClassObject hr=0x%08lx\n", (unsigned long)hr);
        return 1;
    }
    printf("ok   DllGetClassObject\n");

    IUnknown *service = NULL;
    hr = factory->lpVtbl->CreateInstance(factory, NULL, &IID_IUnknown, (void **)&service);
    if (FAILED(hr) || service == NULL) {
        printf("FAIL CreateInstance hr=0x%08lx\n", (unsigned long)hr);
        return 1;
    }
    printf("ok   CreateInstance(IUnknown)\n");

    /* The text service must answer both the base TIP interface and the thread-manager sink. */
    struct { const IID *iid; const char *name; } asked[] = {
        {&IID_IUnknown, "IUnknown"},
        {(const IID *)&IID_ITfTextInputProcessor, "ITfTextInputProcessor"},
        {(const IID *)&IID_ITfKeyEventSink, "ITfKeyEventSink"},
    };
    for (int i = 0; i < 3; ++i) {
        void *out = NULL;
        hr = service->lpVtbl->QueryInterface(service, asked[i].iid, &out);
        if (FAILED(hr) || out == NULL) {
            printf("FAIL QueryInterface(%s) hr=0x%08lx\n", asked[i].name, (unsigned long)hr);
            return 1;
        }
        ((IUnknown *)out)->lpVtbl->Release((IUnknown *)out);
        printf("ok   QueryInterface(%s)\n", asked[i].name);
    }

    /* An interface the shell does not implement must be refused, not crash. */
    void *junk = NULL;
    hr = service->lpVtbl->QueryInterface(service, &IID_IClassFactory, &junk);
    printf("%s QueryInterface(IClassFactory) -> 0x%08lx\n",
           hr == E_NOINTERFACE && junk == NULL ? "ok  " : "FAIL", (unsigned long)hr);
    if (hr != E_NOINTERFACE) return 1;

    service->lpVtbl->Release(service);
    factory->lpVtbl->Release(factory);
    printf("ok   released\n");

    if (can_unload() != S_OK) {
        printf("FAIL DllCanUnloadNow should be S_OK again after release\n");
        return 1;
    }
    printf("ok   DllCanUnloadNow=S_OK after release\n");
    printf("PASS\n");
    return 0;
}
