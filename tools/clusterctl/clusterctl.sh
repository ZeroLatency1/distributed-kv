#!/usr/bin/env bash
# tools/clusterctl/clusterctl.sh
#
# Cluster Control Tool for managing local 3-node distributed cluster.
#
# Commands:
#   start     - Start all 3 cluster nodes in background
#   stop      - Stop all cluster nodes
#   status    - Check health and process status of nodes
#   kill <ID> - Ungracefully terminate node (kill -9)
#   restart <ID> - Restart a node
#   logs <ID> - View stdout/stderr logs of a node
#   clean     - Stop nodes and clean data directories

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ -f "$REPO_ROOT/../../CMakeLists.txt" ]; then
    REPO_ROOT="$(cd "$REPO_ROOT/../.." && pwd)"
fi
cd "$REPO_ROOT"

CONF="$REPO_ROOT/configs/cluster_3node.conf"
SERVER="$REPO_ROOT/build/debug/src/kv-server"
CLIENT="$REPO_ROOT/build/debug/client/kv-client"
CLUSTER_DIR="/tmp/kv_cluster"
PID_DIR="$CLUSTER_DIR/pids"
LOG_DIR="$CLUSTER_DIR/logs"

mkdir -p "$PID_DIR" "$LOG_DIR"

get_client_port() {
    case "$1" in
        1) echo 9001 ;;
        2) echo 9002 ;;
        3) echo 9003 ;;
        *) echo 9001 ;;
    esac
}

start_node() {
    local id=$1
    local port=$(get_client_port "$id")
    local data_dir="$CLUSTER_DIR/node$id"
    local pid_file="$PID_DIR/node$id.pid"
    local log_file="$LOG_DIR/node$id.log"

    if [ -f "$pid_file" ] && kill -0 "$(cat "$pid_file")" 2>/dev/null; then
        echo "Node $id is already running (PID: $(cat "$pid_file"))"
        return 0
    fi

    echo "Starting Node $id (port: $port, dir: $data_dir)..."
    $SERVER --id "$id" --config "$CONF" --data-dir "$data_dir" > "$log_file" 2>&1 &
    local pid=$!
    echo "$pid" > "$pid_file"
    sleep 0.2
    if kill -0 "$pid" 2>/dev/null; then
        echo "  Node $id started successfully (PID: $pid)"
    else
        echo "  Failed to start Node $id. Check $log_file"
        return 1
    fi
}

stop_node() {
    local id=$1
    local pid_file="$PID_DIR/node$id.pid"
    if [ -f "$pid_file" ]; then
        local pid=$(cat "$pid_file")
        if kill -0 "$pid" 2>/dev/null; then
            echo "Stopping Node $id (PID: $pid)..."
            kill "$pid" 2>/dev/null || true
            for i in {1..20}; do
                if ! kill -0 "$pid" 2>/dev/null; then break; fi
                sleep 0.1
            done
            if kill -0 "$pid" 2>/dev/null; then
                kill -9 "$pid" 2>/dev/null || true
            fi
        fi
        rm -f "$pid_file"
    fi
}

kill_node() {
    local id=$1
    local pid_file="$PID_DIR/node$id.pid"
    if [ -f "$pid_file" ]; then
        local pid=$(cat "$pid_file")
        echo "Hard-killing Node $id (kill -9 $pid)..."
        kill -9 "$pid" 2>/dev/null || true
        rm -f "$pid_file"
    else
        echo "Node $id is not running."
    fi
}

check_status() {
    echo "=========================================================="
    echo "            3-NODE CLUSTER PROCESS STATUS                 "
    echo "=========================================================="
    for id in 1 2 3; do
        local pid_file="$PID_DIR/node$id.pid"
        local port=$(get_client_port "$id")
        if [ -f "$pid_file" ] && kill -0 "$(cat "$pid_file")" 2>/dev/null; then
            local pid=$(cat "$pid_file")
            # Probe TCP socket
            local probe_out=""
            if probe_out=$($CLIENT --port "$port" EXISTS probe_key 2>/dev/null); then
                echo "Node $id: RUNNING  (PID: $pid, Port: $port, TCP: RESPONSIVE)"
            else
                echo "Node $id: RUNNING  (PID: $pid, Port: $port, TCP: UNRESPONSIVE)"
            fi
        else
            echo "Node $id: STOPPED  (Port: $port)"
        fi
    done
    echo "=========================================================="
}

CMD="${1:-status}"

case "$CMD" in
    start)
        echo "Starting 3-node cluster..."
        for id in 1 2 3; do start_node "$id"; done
        check_status
        ;;
    stop)
        echo "Stopping cluster..."
        for id in 1 2 3; do stop_node "$id"; done
        echo "All nodes stopped."
        ;;
    restart)
        if [ $# -ge 2 ]; then
            stop_node "$2"
            start_node "$2"
        else
            for id in 1 2 3; do stop_node "$id"; done
            for id in 1 2 3; do start_node "$id"; done
        fi
        check_status
        ;;
    kill)
        if [ $# -lt 2 ]; then
            echo "Usage: $0 kill <node_id: 1|2|3>"
            exit 1
        fi
        kill_node "$2"
        ;;
    status)
        check_status
        ;;
    logs)
        local id="${2:-1}"
        tail -n 30 "$LOG_DIR/node$id.log"
        ;;
    clean)
        for id in 1 2 3; do stop_node "$id"; done
        rm -rf "$CLUSTER_DIR"
        echo "Cluster data directory cleaned."
        ;;
    *)
        echo "Usage: $0 {start|stop|status|restart [id]|kill <id>|logs <id>|clean}"
        exit 1
        ;;
esac
