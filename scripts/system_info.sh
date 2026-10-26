#!/usr/bin/env bash
# scripts/system_info.sh
#
# Prints a summary of the build environment.
# Run this to verify your toolchain before building.
#
# Usage: bash scripts/system_info.sh

set -euo pipefail

hr() { printf '%s\n' "────────────────────────────────────────"; }

hr
echo "  distributed-kv — Environment Report"
hr

echo ""
echo "── OS ───────────────────────────────────────"
uname -a
if command -v lsb_release &>/dev/null; then
    lsb_release -a 2>/dev/null
fi

echo ""
echo "── CPU ──────────────────────────────────────"
grep -m1 'model name' /proc/cpuinfo || echo "n/a"
echo "Logical CPUs: $(nproc)"

echo ""
echo "── RAM ──────────────────────────────────────"
free -h

echo ""
echo "── Compiler ─────────────────────────────────"
if command -v g++ &>/dev/null; then
    g++ --version
else
    echo "g++ not found"
fi

echo ""
echo "── CMake ────────────────────────────────────"
if command -v cmake &>/dev/null; then
    cmake --version | head -1
else
    echo "cmake not found"
fi

echo ""
echo "── Git ──────────────────────────────────────"
git --version 2>/dev/null || echo "git not found"

echo ""
echo "── Debugger ─────────────────────────────────"
if command -v gdb &>/dev/null; then
    gdb --version | head -1
else
    echo "gdb not found"
fi

echo ""
echo "── Sanitizers ───────────────────────────────"
# Test ASAN
if echo 'int main(){}' | g++ -fsanitize=address -x c++ - -o /tmp/_asan_test 2>/dev/null; then
    rm -f /tmp/_asan_test
    echo "AddressSanitizer:          OK"
else
    echo "AddressSanitizer:          NOT AVAILABLE"
fi

# Test UBSAN
if echo 'int main(){}' | g++ -fsanitize=undefined -x c++ - -o /tmp/_ubsan_test 2>/dev/null; then
    rm -f /tmp/_ubsan_test
    echo "UndefinedBehaviorSanitizer: OK"
else
    echo "UndefinedBehaviorSanitizer: NOT AVAILABLE"
fi

# Test TSAN
if echo 'int main(){}' | g++ -fsanitize=thread -x c++ - -o /tmp/_tsan_test 2>/dev/null; then
    rm -f /tmp/_tsan_test
    echo "ThreadSanitizer:           OK"
else
    echo "ThreadSanitizer:           NOT AVAILABLE"
fi

echo ""
echo "── Network / Debug tools ─────────────────────"
for tool in ss netstat nc curl tcpdump strace ltrace; do
    path=$(command -v "$tool" 2>/dev/null) && echo "$tool: $path" || echo "$tool: NOT FOUND"
done

echo ""
echo "── perf ─────────────────────────────────────"
if command -v perf &>/dev/null; then
    perf --version
else
    echo "perf not available (expected under WSL2)"
fi

echo ""
hr
echo "  System check complete."
hr
