#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# docs/varia/varia.wasm: VARIA's engine (modules/varia/engine: the public tables, run-time waveforms) for the import
# page's audition (docs/varia/varia-worklet.js).
#   modules/varia/wasm/build.sh
# Needs a clang that targets wasm32 (Homebrew's LLVM: brew install llvm; Apple's clang has no wasm target) and an
# lld that links wasm: $WASM_LD, else wasm-ld next to $CC, else Rust's rust-lld (rustup: any toolchain), run as
# `rust-lld -flavor wasm`. CC: the clang (default /opt/homebrew/opt/llvm/bin/clang, else clang on the PATH).
# No libc: the engine is freestanding (its own math, va_math.h); the build is reproducible from these sources.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
if [ -z "$CC" ]; then
  if [ -x /opt/homebrew/opt/llvm/bin/clang ]; then CC=/opt/homebrew/opt/llvm/bin/clang; else CC=clang; fi
fi
OUT=${OUT:-$ROOT/docs/varia/varia.wasm}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
FLAGS="--target=wasm32 -O2 -std=c11 -ffp-contract=off -fno-builtin -nostdlib -ffreestanding -Wall"
$CC $FLAGS -c -o "$TMP/va_engine.o" "$HERE/../engine/va_engine.c"
$CC $FLAGS -c -o "$TMP/va_mfx.o" "$HERE/../engine/va_mfx.c"
$CC $FLAGS -c -o "$TMP/varia_wasm.o" "$HERE/varia_wasm.c"
if [ -n "$WASM_LD" ]; then LD="$WASM_LD"
elif [ -x "$(dirname "$CC")/wasm-ld" ]; then LD="$(dirname "$CC")/wasm-ld"
elif command -v wasm-ld >/dev/null 2>&1; then LD=wasm-ld
else
  RL=$(ls ~/.rustup/toolchains/*/lib/rustlib/*/bin/rust-lld 2>/dev/null | head -1)
  [ -n "$RL" ] || { echo "no wasm linker: set WASM_LD, install LLVM's lld, or rustup (rust-lld)" >&2; exit 1; }
  LIB=$(dirname "$(ls ~/.rustup/toolchains/*/lib/libLLVM*.dylib 2>/dev/null | head -1)" 2>/dev/null)
  LD="env DYLD_LIBRARY_PATH=$LIB $RL -flavor wasm"
fi
$LD --no-entry --strip-all --initial-memory=8388608 -o "$OUT" "$TMP/va_engine.o" "$TMP/va_mfx.o" "$TMP/varia_wasm.o"
ls -l "$OUT"
