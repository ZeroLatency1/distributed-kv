# Distributed KV Store

A 3-node logically distributed key-value store built from scratch in **C++20** on Linux.

This is a serious portfolio project, not a toy Redis clone. It demonstrates genuine understanding of distributed systems, systems programming, and infrastructure engineering.

## ⚠️ Hardware Honesty

> **All three nodes run as independent processes on a single physical workstation.**
> The system demonstrates distributed protocols, Raft consensus, fault handling, and network behaviour — but does **not** provide physical-machine fault isolation.
> Network partitions are emulated, not physical. This is stated explicitly and is an intentional engineering decision given single-machine constraints.

---

## What This Project Demonstrates

| Layer | Technology |
|---|---|
| Language | C++20 (concepts, ranges, format, jthread) |
| Networking | POSIX TCP sockets, custom binary framing |
| Concurrency | std::thread, std::shared_mutex, atomics, RAII locking |
| Persistence | Write-Ahead Log (WAL), fsync, crash recovery |
| Consensus | Raft: leader election, log replication, snapshots |
| Fault tolerance | Node crashes, leader failure, network partitions |
| Observability | Structured logs, metrics, cluster control tool |
| Testing | Unit, integration, failure injection, stress tests |
| Performance | Benchmarks with P50/P95/P99 latency, throughput |

---

## Stages

| Stage | Description | Status |
|---|---|---|
| 0 | Environment + CMake skeleton | ✅ |
| 1 | Single-node in-memory KV server | ✅ |
| 2 | Real TCP framing + protocol | ✅ |
| 3 | Concurrency (thread-per-connection) | ✅ |
| 4 | Write-Ahead Log (WAL) | 🔲 |
| 5 | Single-node benchmark | 🔲 |
| 6 | Multi-node cluster | 🔲 |
| 7 | Node-to-node RPC | 🔲 |
| 8 | Primary/follower replication | 🔲 |
| 9 | Raft consensus | 🔲 |
| 10 | Raft state persistence | 🔲 |
| 11 | Replicated state machine | 🔲 |
| 12–28 | Full distributed system features | 🔲 |

---

## Quick Start

```bash
# Inspect environment
bash scripts/system_info.sh

# Build (Debug)
bash scripts/build.sh debug

# Build (Release)
bash scripts/build.sh release

# Run server
./build/debug/src/kv-server --port 9001

# Run client (in another terminal)
./build/debug/client/kv-client SET name alice
./build/debug/client/kv-client GET name
./build/debug/client/kv-client DELETE name
./build/debug/client/kv-client EXISTS name

# Run all tests
bash scripts/test.sh
```

---

## Wire Protocol

TCP is a byte stream. We frame every message explicitly:

```
┌─────────────┬──────────────┬───────────────────────┐
│  magic (2B) │  length (4B) │  payload (length bytes) │
└─────────────┴──────────────┴───────────────────────┘

Magic: 0x4B56 ('KV')
Length: big-endian uint32, max 1 MiB
Payload: newline-delimited fields
```

See [`docs/protocol.md`](docs/protocol.md) for the full specification.

---

## Consistency Model

**Stage 1–3 (single-node):** Sequential consistency. All operations are serialised through a shared_mutex. Reads reflect the most recent completed write.

**Stage 9+ (Raft):** Linearizability for writes. Read consistency depends on the read path implementation (documented in Stage 18).

---

## Failure Model

**Tolerated (with Raft):**
- Minority node crashes (up to ⌊(n-1)/2⌋ failures in an n-node cluster)
- Leader failure → automatic re-election
- Network partition affecting minority
- Message delay, loss, and reordering

**Not tolerated:**
- Majority failure (cluster cannot make progress)
- Correlated failures beyond quorum
- Byzantine failures (nodes sending malicious data)
- Physical host failure (all nodes share one host)

---

## Repository Structure

```
distributed-kv/
├── include/          # Public headers (protocol, network, storage, Raft, ...)
├── src/              # Implementation (static libraries + server binary)
├── client/           # kv-client binary
├── tests/            # Unit, integration, failure, stress tests
├── benchmarks/       # Benchmark client
├── docs/             # Architecture, protocol, Raft, consistency docs
├── scripts/          # Build, test, system_info helpers
├── configs/          # Cluster configuration files
└── results/          # Benchmark results (never invented)
```

---

## Known Limitations

1. **Single host**: Physical fault isolation requires separate machines.
2. **No TLS**: Authentication and encryption planned for Stage 28.
3. **No membership changes**: Cluster size is fixed at configuration time.
4. **Thread-per-connection**: Does not scale to thousands of simultaneous clients.
5. **No read optimization**: Reads go through the leader in the basic implementation.

---

## Building with Sanitizers

```bash
# AddressSanitizer — detects heap/stack memory errors
bash scripts/build.sh asan

# ThreadSanitizer — detects data races
bash scripts/build.sh tsan

# UndefinedBehaviorSanitizer — detects UB
bash scripts/build.sh ubsan
```

---

## Benchmark Results

Results are populated after Stage 5 and Stage 23. All values are real measurements — none are fabricated.

| Workload | Nodes | Concurrency | Ops/sec | P50 | P95 | P99 |
|---|---|---|---|---|---|---|
| *pending Stage 5* | | | | | | |

---

## Raft Consensus & Fault Tolerance (Stages 9–12)

The distributed consensus layer is implemented from scratch in C++20 under `include/raft/`:

- **Leader Election & Log Replication** (`raft_node.hpp`, `raft_log.hpp`, `raft_types.hpp`): Randomized election timeouts (150–300 ms), 50 ms heartbeats, log matching & conflict truncation, and quorum commitment (§5.4.2).
- **Durable State Persistence** (`raft_persistence.hpp`): Atomic write-to-temp + `fsync` + `rename` + directory `fsync` for `currentTerm`, `votedFor`, and `log[]`.
- **Client–Raft Integration** (`request_handler.hpp`): `SET` / `DELETE` route through `RaftNode::propose(...)`; non-leaders return `Status::NOT_LEADER` with a `leader_id` hint.
- **Snapshots & Log Compaction** (`raft_snapshot.hpp`, `raft_log.hpp`): Point-in-time `KVStore` snapshots (`RSNP` v1) and `RaftLog::compact_up_to(...)` with offset-aware indexing.

Run the full test suite (12 unit & integration tests):

```bash
cd build/debug
cmake --build . -j8
ctest --output-on-failure
```

---

## License

MIT
