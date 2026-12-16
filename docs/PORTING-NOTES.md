# Porting notes

Chime for macOS is a Rust engine (phonetics → lexicon → decoder → core), a Metal inference backend
and a Swift InputMethodKit shell. The Windows port keeps the engine and replaces the last two.

## Decisions

**TSF, not IMM32, not a keyboard hook.** IMM32 is the legacy IME API; a low-level hook fights every
other input method and breaks under UIPI. TSF is what Windows 10/11 actually uses, gives a per-context
composition, and the shell can stay under 1k lines.

**Thin DLL + separate engine process.** A text service is loaded into `explorer.exe` and every host
application. Loading a 146 MB 4-bit model there would put a neural network in every process that
receives a keystroke, and two hosts would fight over `user_store.db`. So the DLL owns no state beyond
one composition, and `chime-headless` is the single writer.

**CPU reference first, D3D12/HLSL second.** `wgpu`/WGSL was rejected: it has no stable subgroup/wave
semantics, and the Metal kernels use them for the 4-bit dequant dot product. ONNX Runtime DirectML was
rejected: the custom SNLM scoring, beam search and Multi-LoRA adapters are not expressible as ONNX ops.

**Weights are data.** `model.safetensors` (146 MB, 4-bit grouped affine) and `core.imedict` (19 MB)
come from the upstream macOS release zip unchanged; nothing is retrained.

## Measured (this repository's CPU backend, 1 physical core / 2 vCPU, real weights)

| Path | Before | After |
|---|---|---|
| First screen for `jintian` | 380 ms | 12–31 ms |
| Full burst, 149 candidates | 19.2 s | 0.86 s |
| Single-token forward | 174 ms | 19–24 ms |
| `lm_head` over a 36864 vocabulary | 35 ms | 3.6 ms |

What produced it: layered KV cache (O(n²) → O(n)), AVX2 `i16` kernels, per-group `sum(x)` hoisted out
of the row loop, row-parallel matvec, batched beam forward (one weight read feeds six beams), rerank
depth capped at 20, and a zero-blocking first screen (`wait_ms = 0` default, `pending` flag).

Latency floor: one `jintian` needs 8.5 GMAC (38 beam-tokens × 225M MAC). At 9.6 GMAC/s this machine
is already at 48 % of single-core AVX2 peak, so ≥425 ms is the arithmetic limit — 10 ms requires the
GPU backend, not a better CPU kernel.

## Bug found by compiling for Windows

`ITfThreadMgr` has no `AdviseSink`; sinks must be advised through `ITfSource`.
`ITfInsertAtSelection::InsertTextAtSelection` is `(cookie, DWORD flags, text, length, range)`.
`SHGetKnownFolderPath` needs `_WIN32_WINNT >= 0x0601` before any Windows header. None of these would
have surfaced without an actual compiler for the target.

## Still open

TSF behaviour inside a real `explorer.exe` (composition rendering, candidate positioning, key
stealing, language-bar activation), the DLL → daemon round trip on Windows, an MSVC build, a
D3D12/HLSL backend, the accuracy suites (`benchmarks/*.tsv`, 1010 holdout lines — upstream's
93.76 % / 94.06 % are still unreproduced here), and an installer with version rollback.
