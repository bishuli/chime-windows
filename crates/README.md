# Rust side: how these files relate to upstream

`tyrchen/chime` is the engine. This repository does **not** fork it. Instead, the Windows work is an
*overlay*: a set of new crates plus a handful of edited files that you drop over a checkout of the
upstream commit the port was built against.

Upstream base: `tyrchen/chime` at `8bca229fea148a56c97ecc478b405a6c72493fec` (v0.41.1, 2026-12-14).

## Contents of the overlay

```text
crates/runtime/     new  - Bi12lBackend contract, mock backend, contract tests
crates/cpu/         new  - CPU reference backend (4/8-bit affine, Qwen3 forward, AVX2 i16 kernels)
apps/headless/      new  - chime-headless: one-shot / --serve / --client engine daemon
crates/neural/      edit - engine.rs (object-safe traits), Cargo.toml features, beam_decoder,
                           worker, voice_rescue, tests/real_bundle_cpu.rs
crates/core/        edit - platform-agnostic neural feature gate (88 cfg sites)
crates/ffi/         edit - Cargo.toml features renamed to match
Cargo.toml.workspace-reference  upstream workspace manifest + the two new members
```

The overlay lives in `chime-windows-rust-overlay.zip` in the release assets / the project drive,
because pushing ~680 KB of Rust through the GitHub file API is not practical. Apply it with:

```bash
git clone https://github.com/tyrchen/chime && cd chime
git checkout 8bca229
unzip /path/to/chime-windows-rust-overlay.zip -d .
cargo test --release -p chime-cpu -p chime-runtime
cargo test --release -p chime-neural --no-default-features --features cpu
cargo test --release -p chime-core --no-default-features --features neural-cpu
cargo test --release -p chime-headless
```

## Why the feature flags changed

Upstream gated the neural path on a single `neural-mlx` feature, which is meaningless on Windows. The
split is now:

| Feature | Meaning |
|---|---|
| `neural` | "this build has a neural backend" (marker, no implementation) |
| `neural-metal` | default; Apple Silicon, requires `chime-metal` (objc2) |
| `neural-cpu` | portable; pulls `chime-runtime` + `chime-cpu` |

`chime-neural` must be depended on with `default-features = false` in CPU builds: otherwise `metal`
stays on and `chime-metal`'s objc2 `compile_error!` fires on Linux and Windows.

## Architecture notes

- `Bi12lBackend` was made object-safe (no associated `Eagle` type): `Box<dyn EagleHead>` + `as_any`.
  `BeamLmBackend` takes `&dyn` instead of a generic parameter, so the decoder no longer mono-
morphises over the backend and a runtime-selected backend is possible.
- `KvCache` keeps the last hidden row: a 100 % prefix-cache hit skips the forward pass entirely.
  This also fixed a `len - d` underflow that panicked the worker mid-keystroke.
- Rerank depth is capped (`CHIME_CPU_RERANK_CAP`, default 20) because the decoder only consumes the
  top 10 bonuses — the rest was wasted compute.
- `score_candidates` zero-centres its inputs, so a single-candidate call always returns 0.0. That is
  upstream semantics, not a regression.
