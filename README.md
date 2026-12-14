# Distributed KV Store

A fault-tolerant, replicated key-value store implemented from scratch in C++20 on Linux.

## Execution Model

All cluster nodes run as independent OS processes on a single host communicating over loopback TCP (`127.0.0.1:9001-9003`). This setup exercises real TCP framing, node-to-node RPC, Raft consensus, and crash recovery, but does not provide physical-machine fault isolation.

## Architecture

```
Client -> TCP Server (custom binary framing) -> RequestHandler -> RaftNode -> KVStore / WAL
                                                                     |
                                                                RpcClient / RpcServer
```

| Component | Location | Responsibility |
|---|---|---|
| Protocol & Framing | `include/common/protocol.hpp`, `include/network/frame_io.hpp` | Length-prefixed binary framing (`0x4B56` magic, big-endian `uint32` length, max 1 MiB) |
| Network Server | `include/network/tcp_server.hpp`, `src/network/tcp_server.cpp` | Concurrent TCP server, connection lifecycle, request dispatch |
| State Machine | `include/state_machine/kv_store.hpp` | Thread-safe in-memory key-value store (`SET`, `GET`, `DELETE`, `EXISTS`) |
| Write-Ahead Log | `include/storage/wal.hpp`, `src/storage/wal.cpp` | Append-only WAL with CRC32 checksums, `fsync`, and crash recovery |
| Cluster & RPC | `include/cluster/cluster_config.hpp`, `include/rpc/` | Node-to-node RPC transport (`RequestVote`, `AppendEntries`) with timeouts |
| Raft Consensus | `include/raft/raft_node.hpp`, `raft_log.hpp`, `raft_types.hpp` | Randomized leader election (150-300 ms), 50 ms heartbeats, log matching, quorum commit |
| Raft Persistence | `include/raft/raft_persistence.hpp` | Atomic `tmp` + `fsync` + `rename` + dir `fsync` for `currentTerm`, `votedFor`, and `log[]` |
| Snapshots | `include/raft/raft_snapshot.hpp` | Point-in-time `KVStore` snapshots (`RSNP` v1) and `RaftLog::compact_up_to` |

## Quick Start

```bash
# Build (Debug or Release)
bash scripts/build.sh debug
bash scripts/build.sh release

# Run all 12 unit and integration tests
cd build/debug && ctest --output-on-failure

# Run single-node server and client
./build/debug/src/kv-server --port 9001
./build/debug/client/kv-client SET name alice
./build/debug/client/kv-client GET name
./build/debug/client/kv-client DELETE name
```

## Consistency & Failure Model

- **Consistency**: Linearizable writes through the Raft leader; non-leader nodes reject client requests with `Status::NOT_LEADER` and a `leader_id` hint.
- **Tolerated failures**: Minority node crashes (up to `floor((n - 1) / 2)`), leader failure with automatic re-election, and minority network partitions.
- **Not tolerated**: Majority failure, Byzantine faults, or physical host failure.

## Building with Sanitizers

```bash
bash scripts/build.sh asan   # AddressSanitizer (12/12 CTest suites passing, 0 leaks/errors)
bash scripts/build.sh tsan   # ThreadSanitizer
bash scripts/build.sh ubsan  # UndefinedBehaviorSanitizer
```

## Benchmark Results (Release Build, Loopback TCP, 50K Ops)

| Workload | Threads | Payload | Throughput | P50 Latency | P95 Latency | P99 Latency | Errors |
|---|---|---|---|---|---|---|---|
| 100% SET | 1 | 64 B | 5,506 ops/sec | 0.16 ms | 0.24 ms | 0.46 ms | 0 |
| 100% SET | 4 | 64 B | 16,431 ops/sec | 0.21 ms | 0.39 ms | 0.56 ms | 0 |
| 100% SET | 8 | 64 B | 17,234 ops/sec | 0.27 ms | 1.22 ms | 1.81 ms | 0 |
| 100% SET | 4 | 1024 B | 15,463 ops/sec | 0.23 ms | 0.41 ms | 0.58 ms | 0 |
| 100% GET | 1 | 64 B | 5,362 ops/sec | 0.17 ms | 0.25 ms | 0.40 ms | 0 |
| 100% GET | 4 | 64 B | 16,635 ops/sec | 0.21 ms | 0.39 ms | 0.58 ms | 0 |
| 100% GET | 8 | 64 B | 17,430 ops/sec | 0.27 ms | 1.20 ms | 1.78 ms | 0 |

## Repository Structure

```
distributed-kv/
├── include/      # Headers (common, network, storage, cluster, rpc, raft, state_machine)
├── src/          # Server binary and static libraries
├── client/       # kv-client CLI
├── benchmarks/   # kv-bench load generator
├── tests/        # Unit and integration tests (12 CTest targets)
├── docs/         # Protocol and Raft design notes
├── scripts/      # Build, test, and system inspection scripts
└── configs/      # Cluster configuration files
```

## License

MIT
