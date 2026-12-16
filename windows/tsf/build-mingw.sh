#!/usr/bin/env bash
# Cross-compile the Chime TSF text service to a Windows x64 DLL from Linux.
#
#   sudo apt-get install -y --no-install-recommends g++-mingw-w64-x86-64 binutils-mingw-w64-x86-64
#   windows/tsf/build-mingw.sh
#
# Output: windows/tsf/build-mingw/chime_tsf.dll  (PE32+, GUI subsystem, x64)
#
# Why this script exists next to build.bat: the MSVC path is what ships, but the mingw path is what
# makes the shell *compilable and checkable* on a machine without a Windows SDK. Both produce the
# same four exports. Differences are documented in README.md ("mingw-w64 notes").
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="${here}/build-mingw"
# Deliberately not `CXX`: many Linux shells export CXX=g++ for host builds, which would silently
# compile against the Linux headers and fail on every Windows include.
cxx="${CHIME_MINGW_CXX:-x86_64-w64-mingw32-g++}"
windres="${WINDRES:-x86_64-w64-mingw32-windres}"
objdump="${OBJDUMP:-x86_64-w64-mingw32-objdump}"

if ! command -v "${cxx}" >/dev/null 2>&1; then
  echo "[chime] ${cxx} not found. Install it with:" >&2
  echo "        sudo apt-get install -y --no-install-recommends g++-mingw-w64-x86-64" >&2
  exit 1
fi

mkdir -p "${out}"

echo "[chime] resources"
"${windres}" -I "${here}/src" "${here}/src/chime_tsf.rc" -O coff -o "${out}/chime_tsf.res"

echo "[chime] compiling + linking"
"${cxx}" -std=c++20 -O2 -shared \
  -Wall -Wextra -Wno-unknown-pragmas \
  -DUNICODE -D_UNICODE -DNOMINMAX -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 \
  -static-libgcc -static-libstdc++ \
  -Wl,--subsystem,windows \
  -I "${here}/src" \
  "${here}/src/dllmain.cpp" \
  "${here}/src/tsf_service.cpp" \
  "${here}/src/daemon_client.cpp" \
  "${here}/src/candidate_window.cpp" \
  "${here}/src/chime_tsf.def" \
  "${out}/chime_tsf.res" \
  -o "${out}/chime_tsf.dll" \
  -lole32 -loleaut32 -luuid -lws2_32 -luser32 -lgdi32 -ladvapi32 -lshell32

# Guard rails: the DLL must not drag in libstdc++/libgcc (a target machine without them would fail
# to load the text service inside explorer.exe), and all four COM exports must be present.
deps="$("${objdump}" -p "${out}/chime_tsf.dll" | awk '/DLL Name:/ {print $3}' | sort)"
for forbidden in libstdc++-6.dll libgcc_s_seh-1.dll libwinpthread-1.dll; do
  if grep -qx "${forbidden}" <<<"${deps}"; then
    echo "[chime] FAIL: depends on ${forbidden}" >&2
    exit 1
  fi
done
# Captured once: piping objdump into `grep -q` makes grep exit early, and with `pipefail` that
# SIGPIPE would be misread as "symbol missing".
pe_headers="$("${objdump}" -p "${out}/chime_tsf.dll")"
for symbol in DllGetClassObject DllCanUnloadNow DllRegisterServer DllUnregisterServer; do
  if ! grep -qw "${symbol}" <<<"${pe_headers}"; then
    echo "[chime] FAIL: export ${symbol} missing" >&2
    exit 1
  fi
done

echo "[chime] OK  ${out}/chime_tsf.dll  ($(stat -c %s "${out}/chime_tsf.dll") bytes)"
echo "[chime] import table: $(tr '\n' ' ' <<<"${deps}")"
