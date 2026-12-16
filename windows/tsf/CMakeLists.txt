# Chime TSF text service (Windows shell).
#
# Build from a "x64 Native Tools Command Prompt for VS 2022", or just run `build.bat`, which finds
# the toolchain through vswhere and calls this file.
#
#   cmake -S windows/tsf -B build-tsf -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-tsf
#
# Output: build-tsf/chime_tsf.dll (x64). Register with an elevated `regsvr32 chime_tsf.dll`.
cmake_minimum_required(VERSION 3.20)
project(chime_tsf LANGUAGES CXX RC)

# Two supported toolchains:
#   * MSVC on Windows            -> windows\tsf\build.bat   (the shipping path)
#   * mingw-w64, cross or native -> windows/tsf/build-mingw.sh (checked in CI/on Linux)
if(NOT MSVC AND NOT (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU"))
  message(FATAL_ERROR
    "Needs either MSVC or mingw-w64 (msctf.h + COM import libs). Plain Linux g++ cannot build this.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(chime_tsf SHARED
  src/dllmain.cpp
  src/tsf_service.cpp
  src/daemon_client.cpp
  src/candidate_window.cpp
  src/chime_tsf.rc
  src/chime_tsf.def  # MSVC turns a .def listed here into the DLL's export table
)

target_include_directories(chime_tsf PRIVATE src)
target_compile_definitions(chime_tsf PRIVATE
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
)
if(MSVC)
  target_compile_options(chime_tsf PRIVATE /W4 /permissive- /utf-8 /EHsc)
else()
  target_compile_options(chime_tsf PRIVATE -Wall -Wextra -Wno-unknown-pragmas -Wno-attributes)
  # No libstdc++/libgcc at runtime: the DLL is injected into explorer.exe and must not need them.
  target_link_options(chime_tsf PRIVATE -static-libgcc -static-libstdc++ -Wl,--subsystem,windows)
  target_compile_definitions(chime_tsf PRIVATE _WIN32_WINNT=0x0601 WINVER=0x0601)
endif()

# ole32/oleaut32: COM. uuid: CLSID/IID symbols from msctf.h. ws2_32: daemon socket.
target_link_libraries(chime_tsf PRIVATE ole32 oleaut32 uuid ws2_32 user32 gdi32 advapi32)

set_target_properties(chime_tsf PROPERTIES
  PREFIX ""
  OUTPUT_NAME "chime_tsf"
  # A TSF service is loaded into explorer.exe and every host app: keep the export table explicit.
  WINDOWS_EXPORT_ALL_SYMBOLS OFF
)

# xxd-style embedding is unnecessary: the engine lives in a separate process (chime-headless.exe).
install(TARGETS chime_tsf RUNTIME DESTINATION .)
