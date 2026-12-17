// Debug logging for the Chime TSF shell, appended to %LOCALAPPDATA%\Chime\tsf.log.
#pragma once

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <string>

inline void ChimeLog(const wchar_t* fmt, ...) {
    wchar_t* local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) || local == nullptr) {
        return;
    }
    std::wstring path(local);
    CoTaskMemFree(local);
    path += L"\\Chime\\tsf.log";
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"a, ccs=UTF-8") != 0 || file == nullptr) {
        return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    fwprintf(file, L"[%02u:%02u:%02u.%03u pid=%lu] ", st.wHour, st.wMinute, st.wSecond,
             st.wMilliseconds, static_cast<unsigned long>(GetCurrentProcessId()));
    va_list args;
    va_start(args, fmt);
    vfwprintf(file, fmt, args);
    va_end(args);
    fwprintf(file, L"\n");
    fclose(file);
}
