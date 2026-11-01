#!/usr/bin/env bash
# scripts/run_benchmarks.sh
#
# Automated harness for Stage 5: Single-Node Storage & Network Benchmark.
# Evaluates Release build:
#   1. In-memory baseline (no WAL fsync) across workloads
#   2. WAL durability impact across workloads (calibrated op counts for fdatasync)
#   3. Concurrency scaling (1, 2, 4, 8, 16 threads)
#   4. Value size impact (64B vs 1KB vs 16KB)
#   5. Key locality (Uniform vs 80/20 Hot keys)

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

SERVER="./build/release/src/kv-server"
BENCH="./build/release/benchmarks/kv-bench"
PORT=9100

DATA_DIR="/tmp/bench_wal_$$"
mkdir -p "$DATA_DIR"

cleanup() {
    pkill -f "kv-server.*$PORT" 2>/dev/null || true
    rm -rf "$DATA_DIR"
}
trap cleanup EXIT

echo "=========================================================================="
echo " Stage 5: Comprehensive Single-Node Benchmark Suite"
echo " Host: WSL2 Ubuntu 24.04 | Ryzen 7 7435HS | Release Build (-O3)"
echo "=========================================================================="

echo ""
echo "=========================================================================="
echo " Section A: In-Memory Baseline (Pure Network + Serialization + Memory)"
echo "=========================================================================="

$SERVER --port $PORT --no-wal > /dev/null 2>&1 &
PID=$!
sleep 0.5

echo "| Workload | Threads | Ops/sec | Avg(ms) | P50(ms) | P95(ms) | P99(ms) | Errors |"
echo "|---|---|---|---|---|---|---|---|"

$BENCH --port $PORT --threads 4 --ops 100000 --workload 100_GET
$BENCH --port $PORT --threads 4 --ops 100000 --workload 100_SET
$BENCH --port $PORT --threads 4 --ops 100000 --workload 50_50
$BENCH --port $PORT --threads 4 --ops 100000 --workload 95_5

kill $PID
wait $PID 2>/dev/null || true
sleep 0.5

echo ""
echo "=========================================================================="
echo " Section B: Durability Cost (Write-Ahead Log with fdatasync)"
echo "=========================================================================="

rm -rf "$DATA_DIR"/*
$SERVER --port $PORT --data-dir "$DATA_DIR" > /dev/null 2>&1 &
PID=$!
sleep 0.5

echo "| Workload | Threads | Ops/sec | Avg(ms) | P50(ms) | P95(ms) | P99(ms) | Errors |"
echo "|---|---|---|---|---|---|---|---|"

$BENCH --port $PORT --threads 4 --ops 50000 --workload 100_GET
$BENCH --port $PORT --threads 4 --ops 2000 --workload 100_SET
$BENCH --port $PORT --threads 4 --ops 2000 --workload 50_50
$BENCH --port $PORT --threads 4 --ops 5000 --workload 95_5

kill $PID
wait $PID 2>/dev/null || true
sleep 0.5

echo ""
echo "=========================================================================="
echo " Section C: Concurrency Scaling (In-Memory 100% GET: 1, 2, 4, 8, 16 threads)"
echo "=========================================================================="

$SERVER --port $PORT --no-wal > /dev/null 2>&1 &
PID=$!
sleep 0.5

echo "| Threads | Ops/sec | Avg(ms) | P50(ms) | P95(ms) | P99(ms) |"
echo "|---|---|---|---|---|---|"

for th in 1 2 4 8 16; do
    $BENCH --port $PORT --threads $th --ops 100000 --workload 100_GET
done

kill $PID
wait $PID 2>/dev/null || true
sleep 0.5

echo ""
echo "=========================================================================="
echo " Section D: Payload Size Impact (64B vs 1KB vs 16KB in 50/50 In-Memory)"
echo "=========================================================================="

$SERVER --port $PORT --no-wal > /dev/null 2>&1 &
PID=$!
sleep 0.5

for sz in 64 1024 16384; do
    echo "--- Payload: $sz bytes ---"
    $BENCH --port $PORT --threads 4 --ops 50000 --workload 50_50 --size $sz
done

kill $PID
wait $PID 2>/dev/null || true
sleep 0.5

echo ""
echo "=========================================================================="
echo " Section E: Key Locality (Uniform vs 80/20 Hot-keys)"
echo "=========================================================================="

$SERVER --port $PORT --no-wal > /dev/null 2>&1 &
PID=$!
sleep 0.5

echo "--- Uniform Keys ---"
$BENCH --port $PORT --threads 4 --ops 50000 --workload 50_50
echo "--- Hot-Keys (80/20 Zipfian) ---"
$BENCH --port $PORT --threads 4 --ops 50000 --workload 50_50 --hot-keys

kill $PID
wait $PID 2>/dev/null || true

echo ""
echo "✅ Stage 5 Benchmark Suite Finished."
