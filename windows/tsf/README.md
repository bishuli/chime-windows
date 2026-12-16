# Chime for Windows — TSF text service

Thin C++ shell that makes the Chime engine usable as a Windows input method. It implements the TSF
contract, collects pinyin keystrokes, renders a composition, shows a candidate popup, and delegates
every linguistic decision to the `chime-headless` daemon over localhost TCP.

**What this DLL does not do:** it never loads model weights, never tokenizes, never ranks. That work
belongs to `chime-headless.exe` (see `apps/headless`), which owns `user_store.db` as its single
writer and answers in 12–31 ms for the synchronous part of a keystroke.

## Build

Requires Visual Studio 2022 (Desktop C++ workload), Windows 10 1809+ SDK, CMake 3.20+.

```bat
windows\tsf\build.bat
```

Output: `windows\tsf\build-tsf\chime_tsf.dll` (x64).

There is no MSVC-free path on Windows, but the DLL also cross-compiles from Linux with mingw-w64:

```bash
sudo apt-get install -y --no-install-recommends g++-mingw-w64-x86-64
windows/tsf/build-mingw.sh          # -> windows/tsf/build-mingw/chime_tsf.dll
```

## Install

1. Build `chime-headless.exe` for Windows: `cargo build --release -p chime-headless`.
2. Put it next to `chime-model\` (`core.imedict` + `neural\`) and start the daemon — it writes
   `%LOCALAPPDATA%\Chime\daemon.json` once ready (~6–8 s including model load):

   ```bat
   chime-headless.exe --serve --data-dir "%LOCALAPPDATA%\Chime" --resources .\chime-model
   ```

3. Register the DLL from an **elevated** prompt, then sign out and back in (TSF enumerates text
   services at logon):

   ```bat
   regsvr32 chime_tsf.dll
   ```

4. Settings → Time & language → Language → 中文(简体，中国) → Options → Keyboards → add **Chime**.
   Switch with `Win+Space`.

Uninstall: `regsvr32 /u chime_tsf.dll`.

## How a keystroke flows

```text
key -> ITfKeyEventSink::OnKeyDown (shell thread)
     -> append/pop pinyin buffer, insert syllable separators the engine expects
     -> daemon request  {"op":"type","input":"jin'tian","commit":false,"wait_ms":30}
     -> daemon answer   {"preedit":"jin'tian","candidates":[...],"pending":false}
     -> ITfEditSession: composition range := preedit, popup := candidates
Space/1-9/Enter -> {"op":"type",...,"commit":true} or the known candidate -> EndComposition
```

`wait_ms` is 30 ms on purpose: the daemon returns the lexicon-exact page immediately and sets
`pending: true` when the neural rerank is still running. Waiting longer inside `OnKeyDown` would
stall the host application's input queue.

## Deliberate scope cuts for this first drop

| Feature | Why it is out | Where it belongs |
|---|---|---|
| Neural rerank on the key path | needs a GPU backend; the CPU reference takes ~1 s per full burst | a D3D12/HLSL backend (not started) |
| Touch keyboard / accessibility tree | `ITfCandidateListUIElement` + a UI Automation provider is ~600 lines | follow-up to `candidate_window.cpp` |
| Voice, rewrite, translation | depend on the macOS-only `chime-metal` crate | after a Windows ASR backend |
| Smart punctuation, full-width toggle | small, but every rule needs a product decision | `tsf_service.cpp` |
| Nightly self-evolution, Tier-2 rerank | training and a 481 MB second-stage model | out of the first drop by design |

## Debugging

- `ChimeDaemonClient::last_error()` holds the transport failure; break in
  `CChimeTextService::HandleCharacter` to watch the round trip.
- Nothing in the language list after `regsvr32`? Check
  `HKLM\SOFTWARE\Microsoft\CTF\TIP\{6E1F9A21-8C4B-4C57-9D0E-1B7C6A9E4F31}\LanguageProfile\0x000804\{3B7D2F55-1A46-4C1D-9F8E-2D4A7B6C0E22}`
  has `Enable=1`, and that the DLL is x64 (no 32-bit host support yet).
- `selftest.exe chime_tsf.dll` checks loading, exports, factory, QI and refcounts without TSF.

## mingw-w64 notes

Four differences from the SDK headers, all handled in-tree:

| SDK symbol | mingw-w64 status | Handling |
|---|---|---|
| `msctf.h`, `ctfutb.h` | present | nothing needed |
| `ITfTextInputProcessorEx` | missing | dropped; `ITfTextInputProcessor` only |
| `TF_CLIENTID_NULL`, `TF_INVALID_EDIT_COOKIE` | missing | defined in `tsf_service.h` |
| `RegDeleteTreeW` | missing | recursive `DeleteRegTreeLocal` in `dllmain.cpp` |
