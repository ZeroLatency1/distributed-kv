#!/usr/bin/env bash
set -euo pipefail
cd /home/rohit/projects/distributed-kv

CLIENT=./build/debug/client/kv-client
SERVER=./build/debug/src/kv-server

# Start server in background
$SERVER --port 9001 2>/dev/null &
SERVER_PID=$!
sleep 0.3

echo "--- SET name alice ---"
$CLIENT --port 9001 SET name alice

echo "--- GET name ---"
$CLIENT --port 9001 GET name

echo "--- SET counter 100 ---"
$CLIENT --port 9001 SET counter 100

echo "--- EXISTS counter ---"
$CLIENT --port 9001 EXISTS counter

echo "--- DELETE name ---"
$CLIENT --port 9001 DELETE name

echo "--- GET name (should be nil) ---"
$CLIENT --port 9001 GET name

echo "--- EXISTS name (should be 0) ---"
$CLIENT --port 9001 EXISTS name

echo "--- EXISTS counter (should be 1) ---"
$CLIENT --port 9001 EXISTS counter

echo ""
echo "Stopping server..."
kill $SERVER_PID
wait $SERVER_PID 2>/dev/null || true
echo "Server stopped cleanly."
