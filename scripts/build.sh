#!/usr/bin/env bash
# scripts/build.sh
#
# Convenience build script.  Wraps cmake configure + build.
#
# Usage:
#   bash scripts/build.sh              → Debug build
#   bash scripts/build.sh release      → Release build
#   bash scripts/build.sh asan         → Debug + AddressSanitizer
#   bash scripts/build.sh tsan         → Debug + ThreadSanitizer
#   bash scripts/build.sh ubsan        → Debug + UndefinedBehaviorSanitizer
#
# Binaries end up in build/<config>/

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

MODE="${1:-debug}"

case "$MODE" in
    debug)
        BUILD_DIR="build/debug"
        CMAKE_OPTS="-DCMAKE_BUILD_TYPE=Debug"
        ;;
    release)
        BUILD_DIR="build/release"
        CMAKE_OPTS="-DCMAKE_BUILD_TYPE=Release"
        ;;
    asan)
        BUILD_DIR="build/asan"
        CMAKE_OPTS="-DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON"
        ;;
    tsan)
        BUILD_DIR="build/tsan"
        CMAKE_OPTS="-DCMAKE_BUILD_TYPE=Debug -DENABLE_TSAN=ON"
        ;;
    ubsan)
        BUILD_DIR="build/ubsan"
        CMAKE_OPTS="-DCMAKE_BUILD_TYPE=Debug -DENABLE_UBSAN=ON"
        ;;
    *)
        echo "Unknown mode: $MODE"
        echo "Usage: $0 [debug|release|asan|tsan|ubsan]"
        exit 1
        ;;
esac

echo "Building: $MODE → $BUILD_DIR"

mkdir -p "$BUILD_DIR"
cmake -S . -B "$BUILD_DIR" $CMAKE_OPTS -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$BUILD_DIR" --parallel "$(nproc)"

echo ""
echo "Build complete: $BUILD_DIR"
echo "Binaries:"
ls -lh "$BUILD_DIR/src/kv-server" "$BUILD_DIR/client/kv-client" 2>/dev/null || true
