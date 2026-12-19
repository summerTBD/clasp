#!/usr/bin/env sh
# Build clasp on Linux/macOS against a system or LLVM tarball CMake package.
# Usage: LLVM_DIR=/path/to/lib/cmake/llvm tools/build-linux.sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build="${CLASP_BUILD_DIR:-$root/work/api-build-linux}"
args="-S $root -B $build -DCMAKE_BUILD_TYPE=Release -DCLASP_WITH_MLIR=OFF"
if [ -n "${LLVM_DIR:-}" ]; then
    args="$args -DLLVM_DIR=$LLVM_DIR"
fi
if [ -n "${CMAKE_GENERATOR:-}" ]; then
    args="$args -G $CMAKE_GENERATOR"
elif command -v ninja >/dev/null 2>&1; then
    args="$args -G Ninja"
fi
# shellcheck disable=SC2086
cmake $args
cmake --build "$build" --target clasp -j "${CLASP_BUILD_JOBS:-2}"
cp "$build/clasp" "$root/clasp"
echo "built $root/clasp"
