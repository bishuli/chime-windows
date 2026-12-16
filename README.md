# chime-windows

Windows port of [Chime](https://github.com/tyrchen/chime) — an offline Chinese neural pinyin input
method. Upstream runs on macOS 14+ / Apple Silicon (Rust engine + Metal inference + Swift
InputMethodKit). This repository holds the **Windows three-piece** that replaces the macOS shell and
the Metal dependency:

| Piece | What it is | State |
|---|---|---|
| `windows/tsf/` | TSF text service DLL (C++): composition, keystroke routing, candidate popup | builds, COM lifetime verified |
| `crates/runtime/`, `crates/cpu/` | Portable `Bi12lBackend` contract + CPU inference backend (4/8-bit grouped affine, AVX2/i16 kernels) | tested (37 tests) |
| `apps/headless/` | `chime-headless`: single-instance engine daemon, line-delimited JSON over IPC | tested, runs on real 146 MB weights |
| `crates/neural/`, `crates/core/`, `crates/ffi/` | Changed files only: feature flags split `metal` / `cpu`, object-safe engine traits, rerank cap | tested on `--features cpu` |

Engine, dictionary and weights are **not** reimplemented. The Windows shell never loads a model: it
speaks the daemon's JSON protocol and lets `chime-headless.exe` own `user_store.db` as the single
writer.

## Layout

```text
windows/tsf/            TSF shell (C++20, no WRL, no C++/WinRT)
  src/chime_ids.h       CLSID, language-profile GUID, LangID, endpoint path, 30 ms key budget
  src/dllmain.cpp       class factory, DllGetClassObject, regsvr32 registration
  src/tsf_service.*     ITfTextInputProcessor / ThreadMgrEventSink / KeyEventSink / CompositionSink
  src/daemon_client.*   winsock2 line-JSON client for the engine daemon
  src/candidate_window.* non-activating GDI popup
  selftest.c            COM lifetime smoke test (run under wine or on Windows)
  build-mingw.sh        cross build from Linux (mingw-w64)
  build.bat, CMakeLists.txt  MSVC build on Windows
crates/runtime/         Bi12lBackend trait + mock + contract tests
crates/cpu/             CPU reference backend: quantisation, Qwen3 forward, AVX2/i16 kernels
apps/headless/          engine daemon (one-shot / --serve / --client)
docs/PORTING-PLAN.md    design decisions, measurements, what was cut and why
```

`crates/neural/`, `crates/core/`, `crates/ffi/` contain **only the files that differ from
upstream**; drop them over a checkout of `tyrchen/chime` at `8bca229` to reproduce the build.
`Cargo.toml.workspace-reference` is upstream's workspace manifest with the two new members added.

## Build

### Windows shell (cross, Linux)

```bash
sudo apt-get install -y --no-install-recommends g++-mingw-w64-x86-64
windows/tsf/build-mingw.sh
# -> windows/tsf/build-mingw/chime_tsf.dll  (PE32+ x64, GUI subsystem, ~1.13 MB)
```

The script asserts two things before it reports success: all four COM exports are present, and the
import table contains no `libstdc++-6.dll` / `libgcc_s_seh-1.dll` / `libwinpthread-1.dll` (the DLL
is injected into `explorer.exe` and must not need a runtime).

### Windows shell (MSVC)

```bat
windows\tsf\build.bat
regsvr32 chime_tsf.dll     :: elevated; then sign out and back in
```

### Engine daemon

```bash
cargo build --release -p chime-headless
chime-headless --serve --data-dir %LOCALAPPDATA%\Chime --resources .\chime-model
chime-headless --client --input "jintian" --data-dir %LOCALAPPDATA%\Chime
```

`--resources` needs `core.imedict` and `neural/` side by side (from the upstream
`Chime-v0.41.1-macos-arm64.zip` release; the weights are data and platform-independent).

## Verified vs. not

Verified on this machine (Linux x86-64, no Windows SDK):

- `chime_tsf.dll` compiles and links; four exports; no non-system imports (`objdump -p`).
- Loaded by wine 6.0.3: `LoadLibrary` → `DllGetClassObject` → `CreateInstance` →
  `QueryInterface` answers `ITfTextInputProcessor` / `ITfKeyEventSink`, refuses `IClassFactory`
  (`E_NOINTERFACE`), refcount returns `DllCanUnloadNow` to `S_OK`.
- Rust side: `cargo test` green for `chime-runtime` (11), `chime-cpu` (26), `chime-neural --features
  cpu` (10), `chime-core --features neural-cpu` (40), `chime-headless` (9).
- The daemon answers on real 4-bit weights: `jintian` → 149 candidates, top-1 「今天」, first screen
  in 12–31 ms; full burst 0.86 s on a 1-physical-core VM.
- Protocol conformance: the exact request lines the C++ client emits are parsed by
  `proto::Request` in `apps/headless/tests/windows_client_protocol.rs`.

Not verified — needs a real Windows machine:

- TSF behaviour inside `explorer.exe`: composition rendering, candidate positioning, key stealing,
  language-bar activation.
- The daemon round trip from the DLL (`winsock2` → `%LOCALAPPDATA%\Chime\daemon.json`).
- MSVC build (the mingw path is the one that was executed).

## Deliberate scope cuts

Neural rerank on the key path (needs a GPU backend; the CPU reference takes ~1 s per full burst),
`ITfCandidateListUIElement` integration (touch keyboard, UI Automation), voice/rewrite (Metal-only
upstream), smart punctuation, full-width toggle, nightly self-evolution, Tier-2 rerank, installer and
rollback. See `docs/PORTING-PLAN.md`.

## Licence

MIT OR Apache-2.0, same as upstream. `LICENSE-MIT` and `LICENSE-APACHE` are upstream's files; the
upstream copyright notice in `NOTICE` still applies to the engine and to every file copied from
`tyrchen/chime`. Windows-specific files (`windows/tsf/**`, `crates/runtime/**`, `crates/cpu/**`,
`apps/headless/**`) are new work under the same dual licence.
