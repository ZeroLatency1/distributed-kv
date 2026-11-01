# Stage 5 — Single-Node Storage & Network Benchmark Report

## 1. Test Environment & Methodology

- **Host Machine**: AMD Ryzen 7 7435HS (16 logical cores @ 3.1–4.5 GHz), 11 GiB RAM
- **Operating System**: Ubuntu 24.04.4 LTS under WSL2 (Linux kernel 6.6.87.2)
- **Compiler**: GCC 13.3.0 with `-std=c++20 -O3 -DNDEBUG`
- **Network**: Loopback TCP socket (`127.0.0.1:9100`), `TCP_NODELAY` enabled
- **Benchmark Client**: Multi-threaded client (`kv-bench`) recording high-precision per-request microsecond timestamps (`std::chrono::steady_clock`) into sorted reservoirs.
- **Rule Followed**: **Never fabricate benchmark results.** All tables below report actual empirical measurements gathered from the execution of `scripts/run_benchmarks.sh`.

---

## 2. In-Memory Baseline vs Durable WAL (`fdatasync`)

Comparison at 4 client worker threads with 64-byte payloads:

| Configuration | Workload | Throughput (ops/sec) | Avg Latency | P50 (Median) | P95 Latency | P99 Latency | Error Count |
|---|---|---|---|---|---|---|---|
| **In-Memory** | 100% GET | **19,237** | 0.21 ms | 0.19 ms | 0.29 ms | 0.41 ms | 0 |
| **In-Memory** | 100% SET | **19,452** | 0.20 ms | 0.19 ms | 0.28 ms | 0.41 ms | 0 |
| **In-Memory** | 50/50 GET/SET | **19,935** | 0.20 ms | 0.19 ms | 0.28 ms | 0.41 ms | 0 |
| **In-Memory** | 95/5 GET/SET | **19,579** | 0.20 ms | 0.19 ms | 0.28 ms | 0.41 ms | 0 |
| **WAL + fdatasync** | 100% GET | **19,589** | 0.20 ms | 0.19 ms | 0.28 ms | 0.42 ms | 0 |
| **WAL + fdatasync** | 100% SET | **341** | 11.71 ms | 11.52 ms | 13.26 ms | 14.69 ms | 0 |
| **WAL + fdatasync** | 50/50 GET/SET | **722** | 5.41 ms | 0.32 ms | 11.96 ms | 13.51 ms | 0 |
| **WAL + fdatasync** | 95/5 GET/SET | **6,867** | 0.54 ms | 0.17 ms | 0.54 ms | 9.32 ms | 0 |

### Analysis: The Hardware Cost of `fdatasync`
1. **Reads are completely immune**: In-memory GET throughput is identical (~19.5k ops/sec) regardless of WAL presence because reads bypass the log entirely.
2. **Synchronous fsync penalty**: In 100% SET workloads, calling `fdatasync()` per write drops throughput from **19,452 ops/sec to 341 ops/sec** (~57× reduction). P50 latency climbs from **190 µs to 11.52 ms**.
3. **Bimodal latency under mixed workloads (50/50)**:
   - Median latency (P50) is **0.32 ms** (reads complete quickly in microseconds).
   - High percentiles (P95/P99) spike to **11.96 ms / 13.51 ms** because they capture writes blocked on the disk head flush.
4. **Takeaway for Stage 25**: Group commit (batching multiple concurrent transactions into a single `fdatasync` flush) will be the most impactful storage optimization.

---

## 3. Concurrency Scaling (In-Memory 100% GET)

Evaluating scalability of `std::shared_mutex` across varying client thread counts:

| Concurrency (Threads) | Throughput (ops/sec) | Scaling Factor | Avg Latency | P50 Latency | P95 Latency | P99 Latency |
|---|---|---|---|---|---|---|
| **1 thread** | 5,926 | 1.00× (Baseline) | 0.17 ms | 0.15 ms | 0.23 ms | 0.36 ms |
| **2 threads** | 10,619 | 1.79× | 0.19 ms | 0.18 ms | 0.25 ms | 0.45 ms |
| **4 threads** | 20,107 | 3.39× | 0.20 ms | 0.18 ms | 0.27 ms | 0.40 ms |
| **8 threads** | 29,293 | 4.94× | 0.27 ms | 0.23 ms | 0.48 ms | 0.68 ms |
| **16 threads** | **35,708** | **6.03×** | 0.44 ms | 0.31 ms | 1.09 ms | 1.65 ms |

### Analysis: Mutex & Thread Scheduling
- Scaling from 1 to 4 threads shows **near-linear speedup** (5.9k → 20.1k ops/sec) with almost zero latency degradation (P50 remains 0.15–0.18 ms).
- Scaling beyond 8 threads toward 16 threads (matching all 16 hardware logical cores) increases throughput to 35.7k ops/sec, but introduces tail latency (P99 rises from 0.40 ms to 1.65 ms) due to Linux CFS scheduler context-switching between 16 client threads and 16 server worker threads.

---

## 4. Payload Size Impact (In-Memory 50/50 Workload)

Tested with 4 threads on 50,000 requests:

| Payload Size | Throughput (ops/sec) | Bandwidth | Avg Latency | P50 Latency | P95 Latency | P99 Latency |
|---|---|---|---|---|---|---|
| **64 Bytes** | 18,581 | 1.18 MB/s | 0.21 ms | 0.20 ms | 0.30 ms | 0.47 ms |
| **1,024 Bytes (1 KB)** | 19,522 | 19.99 MB/s | 0.20 ms | 0.19 ms | 0.28 ms | 0.39 ms |
| **16,384 Bytes (16 KB)** | 12,853 | 210.58 MB/s | 0.31 ms | 0.29 ms | 0.42 ms | 0.60 ms |

### Analysis: Memory Allocation & Kernel Socket Buffers
- Payloads up to 1 KB impose virtually no latency penalty over 64 bytes because both easily fit within TCP socket buffers and typical CPU cache lines.
- At 16 KB payloads, throughput decreases from ~19.5k to ~12.8k ops/sec while transferring **>210 MB/sec** over loopback TCP. The bottleneck shifts toward buffer copying (`memcpy` and kernel socket window handling).

---

## 5. Key Locality (Uniform vs 80/20 Zipfian Distribution)

Tested with 4 threads, 50,000 requests, 50/50 GET/SET:

| Key Distribution | Throughput (ops/sec) | Avg Latency | P50 Latency | P95 Latency | P99 Latency |
|---|---|---|---|---|---|
| **Uniform (Random)** | 18,947 | 0.21 ms | 0.19 ms | 0.30 ms | 0.45 ms |
| **Hot-Keys (80/20 Zipfian)** | 18,933 | 0.21 ms | 0.20 ms | 0.29 ms | 0.46 ms |

### Analysis: In-Memory Cache Efficiency
Because the entire working set of 10,000 keys easily fits in RAM (L3 cache on Ryzen 7 7435HS is 16 MB), hot-key access patterns yield nearly identical performance to uniform random keys. This confirms that memory subsystem bandwidth is not the primary bottleneck for this in-memory dataset size.

---

## 6. Systems Interview Questions & Answers — Stage 5

**Q: Why does throughput drop by ~57× when enabling WAL persistence with synchronous `fdatasync`?**
> A network round-trip over loopback TCP takes ~150–200 microseconds. An in-memory write only updates a hash table and returns. In contrast, `fdatasync()` blocks the thread until the operating system orders the storage controller to flush its volatile write cache to non-volatile physical storage (NAND/disk). Even on modern fast NVMe SSDs under virtualization/WSL2, a cache flush barrier takes 2–10 milliseconds. Thus, a synchronous log write limits a single thread to `1 / 0.003s ≈ 333 ops/sec`.

**Q: How do production databases like RocksDB, PostgreSQL, and etcd achieve high write throughput while retaining durability?**
> They use **Group Commit**: instead of issuing an `fdatasync()` for each individual write operation, incoming writes from multiple concurrent client connections are buffered into a shared queue. A single dedicated thread writes the batch to the WAL and executes one `fdatasync()` for the entire group. This amortizes the 5–10 ms barrier over dozens or hundreds of requests.

**Q: Why does the 50/50 GET/SET workload with WAL show a low P50 latency (0.32 ms) but a high P95 latency (11.96 ms)?**
> The latency distribution is bimodal. Because GET requests only require an in-memory shared lock, roughly half the operations complete in ~200 µs. The remaining ~50% of requests are SET operations that must wait for `fdatasync()` (taking ~11–14 ms). The 50th percentile reflects the fast read operations, while percentiles >50% hit the disk flush barrier.
