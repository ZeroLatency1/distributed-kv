#!/usr/bin/env bash
# scripts/test_crash_recovery.sh
#
# End-to-end crash recovery test:
# 1. Start server with persistent WAL directory
# 2. Issue SET and DELETE mutations via real TCP client
# 3. Simulate sudden ungraceful crash (SIGKILL -9)
# 4. Verify process died instantly
# 5. Start new server pointing at the same WAL directory
# 6. Verify recovered state matches exact expected state

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

SERVER="./build/debug/src/kv-server"
CLIENT="./build/debug/client/kv-client"
DATA_DIR="/tmp/kv_crash_e2e_$$"
PORT=9099

rm -rf "$DATA_DIR"
mkdir -p "$DATA_DIR"

echo "=================================================="
echo " Stage 4: End-to-End Crash Recovery Test"
echo "=================================================="

echo "[1] Starting kv-server with data-dir: $DATA_DIR on port $PORT"
$SERVER --port $PORT --data-dir "$DATA_DIR" > "$DATA_DIR/server_1.log" 2>&1 &
PID=$!
sleep 0.3

echo "[2] Writing test dataset via TCP client..."
$CLIENT --port $PORT SET hero "Geralt"
$CLIENT --port $PORT SET game "Witcher"
$CLIENT --port $PORT SET score "99"
$CLIENT --port $PORT SET temp "delete_me"
$CLIENT --port $PORT DELETE temp

echo "[3] Verifying writes before crash..."
VAL_HERO=$($CLIENT --port $PORT GET hero)
VAL_TEMP=$($CLIENT --port $PORT GET temp)
test "$VAL_HERO" = "Geralt"
test "$VAL_TEMP" = "(nil)"
echo "    Verified in-memory state before crash."

echo "[4] SIMULATING HARD CRASH (kill -9 $PID)..."
kill -9 $PID || true
wait $PID 2>/dev/null || true
sleep 0.2

echo "[5] Restarting kv-server on same data-dir: $DATA_DIR..."
$SERVER --port $PORT --data-dir "$DATA_DIR" > "$DATA_DIR/server_2.log" 2>&1 &
NEW_PID=$!
sleep 0.3

echo "[6] Querying recovered state via TCP client..."
REC_HERO=$($CLIENT --port $PORT GET hero)
REC_GAME=$($CLIENT --port $PORT GET game)
REC_SCORE=$($CLIENT --port $PORT GET score)
REC_TEMP=$($CLIENT --port $PORT GET temp)

echo "    hero  : $REC_HERO (expected: Geralt)"
echo "    game  : $REC_GAME (expected: Witcher)"
echo "    score : $REC_SCORE (expected: 99)"
echo "    temp  : $REC_TEMP (expected: (nil))"

test "$REC_HERO" = "Geralt"
test "$REC_GAME" = "Witcher"
test "$REC_SCORE" = "99"
test "$REC_TEMP" = "(nil)"

echo "[7] Adding new write after recovery..."
$CLIENT --port $PORT SET quest "find_ciri"
REC_QUEST=$($CLIENT --port $PORT GET quest)
test "$REC_QUEST" = "find_ciri"
echo "    quest : $REC_QUEST (expected: find_ciri)"

echo "[8] Stopping server..."
kill $NEW_PID
wait $NEW_PID 2>/dev/null || true

echo "Server logs from recovery:"
grep -E "WAL|recovery|replayed" "$DATA_DIR/server_2.log" || true

rm -rf "$DATA_DIR"
echo "=================================================="
echo " ✅ CRASH RECOVERY TEST PASSED SUCCESSFULLY"
echo "=================================================="
