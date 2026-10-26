#!/usr/bin/env bash
# scripts/test.sh
#
# Run all tests with ctest.
#
# Usage:
#   bash scripts/test.sh              → run Debug build tests
#   bash scripts/test.sh asan         → run ASAN build tests

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

MODE="${1:-debug}"

case "$MODE" in
    debug)   BUILD_DIR="build/debug"  ;;
    release) BUILD_DIR="build/release" ;;
    asan)    BUILD_DIR="build/asan"   ;;
    tsan)    BUILD_DIR="build/tsan"   ;;
    ubsan)   BUILD_DIR="build/ubsan"  ;;
    *)       echo "Unknown mode: $MODE"; exit 1 ;;
esac

if [ ! -d "$BUILD_DIR" ]; then
    echo "Build directory not found: $BUILD_DIR"
    echo "Run: bash scripts/build.sh $MODE"
    exit 1
fi

echo "Running tests in $BUILD_DIR"
ctest --test-dir "$BUILD_DIR" --output-on-failure -V
