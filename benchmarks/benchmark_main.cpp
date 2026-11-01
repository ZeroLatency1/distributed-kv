// benchmarks/benchmark_main.cpp
//
// Stage 5: High-Performance Single-Node Storage & Network Benchmark
//
// Measures:
//   - Throughput: operations / second
//   - Latencies: Average, P50, P95, P99, Max (microseconds)
//   - Error counts / rates
//
// Supports configurable:
//   - Concurrency (number of client threads)
//   - Workloads: 100% GET, 100% SET, 50/50 GET/SET, 95/5 GET/SET
//   - Total operations count or duration
//   - Key space (uniform vs hot-key distribution)
//   - Value payload sizes (e.g., 64B, 1KB, 16KB)
//   - Connection reuse (keep-alive) vs reconnect per request

#include "network/frame_io.hpp"
#include "common/protocol.hpp"

#include <iostream>
#include <vector>
#include <string>
#include <string_view>
#include <thread>
#include <chrono>
#include <atomic>
#include <random>
#include <algorithm>
#include <numeric>
#include <iomanip>
#include <stdexcept>
#include <cstring>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

using namespace kv;
using namespace kv::proto;
using namespace kv::net;

// ─── Command line benchmark options ─────────────────────────────────────────

struct BenchmarkConfig {
    std::string host = "127.0.0.1";
    uint16_t    port = 9001;
    int         threads = 4;
    int         total_ops = 50000;
    std::string workload = "100_GET"; // 100_GET, 100_SET, 50_50, 95_5
    int         key_space = 10000;
    int         val_size = 64;
    bool        hot_keys = false;      // Zipf-like 80/20 distribution
};

// ─── Thread Benchmark Result ────────────────────────────────────────────────

struct ThreadMetrics {
    std::vector<uint32_t> latencies_us; // Recorded latency in microseconds
    uint64_t ops_completed = 0;
    uint64_t errors = 0;
};

// ─── Socket helper ──────────────────────────────────────────────────────────

static int connect_socket(const std::string& host, uint16_t port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) throw std::runtime_error("socket() error");

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        throw std::runtime_error("invalid host address: " + host);
    }

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        throw std::runtime_error("connect() error: " + std::string{std::strerror(errno)});
    }

    set_socket_options(fd);
    return fd;
}

// ─── Worker Thread ──────────────────────────────────────────────────────────

static void worker_run(int thread_id, const BenchmarkConfig& cfg, int ops_per_thread, ThreadMetrics& out_metrics) {
    out_metrics.latencies_us.reserve(static_cast<std::size_t>(ops_per_thread));

    std::mt19937_64 rng(1337 + static_cast<unsigned>(thread_id));
    std::uniform_int_distribution<int> op_dist(1, 100);
    std::uniform_int_distribution<int> uniform_key_dist(0, cfg.key_space - 1);
    std::uniform_int_distribution<int> hot_key_dist(0, std::max(1, cfg.key_space / 10)); // 10% keys

    std::string payload(static_cast<std::size_t>(cfg.val_size), 'x');

    int fd = -1;
    try {
        fd = connect_socket(cfg.host, cfg.port);
    } catch (const std::exception& e) {
        out_metrics.errors += static_cast<uint64_t>(ops_per_thread);
        return;
    }

    // Determine read/write ratio threshold
    int read_threshold = 100;
    if (cfg.workload == "100_SET") read_threshold = 0;
    else if (cfg.workload == "100_GET") read_threshold = 100;
    else if (cfg.workload == "50_50") read_threshold = 50;
    else if (cfg.workload == "95_5")  read_threshold = 95;

    for (int i = 0; i < ops_per_thread; ++i) {
        int key_idx = 0;
        if (cfg.hot_keys && op_dist(rng) <= 80) {
            key_idx = hot_key_dist(rng);
        } else {
            key_idx = uniform_key_dist(rng);
        }
        std::string key = "k_" + std::to_string(key_idx);

        bool is_read = (op_dist(rng) <= read_threshold);

        Request req;
        req.request_id = static_cast<uint64_t>(i + 1);
        req.op         = is_read ? Op::GET : Op::SET;
        req.key        = key;
        if (!is_read) {
            req.value  = payload;
        }

        auto start = std::chrono::steady_clock::now();
        try {
            send_request(fd, req);
            Response resp = recv_response(fd);
            if (resp.status != Status::OK && resp.status != Status::NOT_FOUND) {
                out_metrics.errors++;
            }
        } catch (...) {
            out_metrics.errors++;
            // Reconnect if broken
            ::close(fd);
            try {
                fd = connect_socket(cfg.host, cfg.port);
            } catch (...) {
                out_metrics.errors += static_cast<uint64_t>(ops_per_thread - i - 1);
                break;
            }
        }
        auto end = std::chrono::steady_clock::now();

        auto dur_us = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
        out_metrics.latencies_us.push_back(static_cast<uint32_t>(dur_us));
        out_metrics.ops_completed++;
    }

    if (fd >= 0) ::close(fd);
}

// ─── Result Reporting ───────────────────────────────────────────────────────

static void print_report(const BenchmarkConfig& cfg,
                         const std::vector<ThreadMetrics>& results,
                         std::chrono::microseconds total_duration) {
    uint64_t total_ops = 0;
    uint64_t total_errors = 0;
    std::vector<uint32_t> all_latencies;

    for (const auto& res : results) {
        total_ops += res.ops_completed;
        total_errors += res.errors;
        all_latencies.insert(all_latencies.end(), res.latencies_us.begin(), res.latencies_us.end());
    }

    double sec = total_duration.count() / 1e6;
    double throughput = (sec > 0.0) ? (static_cast<double>(total_ops) / sec) : 0.0;

    std::sort(all_latencies.begin(), all_latencies.end());

    double avg_lat = 0.0;
    if (!all_latencies.empty()) {
        double sum = std::accumulate(all_latencies.begin(), all_latencies.end(), 0.0);
        avg_lat = sum / static_cast<double>(all_latencies.size());
    }

    auto get_pct = [&](double pct) -> uint32_t {
        if (all_latencies.empty()) return 0;
        auto idx = static_cast<std::size_t>(pct * static_cast<double>(all_latencies.size() - 1));
        return all_latencies[idx];
    };

    uint32_t p50 = get_pct(0.50);
    uint32_t p95 = get_pct(0.95);
    uint32_t p99 = get_pct(0.99);
    uint32_t max_lat = all_latencies.empty() ? 0 : all_latencies.back();

    std::cout << "\n=======================================================================\n";
    std::cout << "                 DISTRIBUTED-KV BENCHMARK REPORT                      \n";
    std::cout << "=======================================================================\n";
    std::cout << std::left  << std::setw(20) << "Workload:"       << cfg.workload << "\n";
    std::cout << std::left  << std::setw(20) << "Concurrency:"    << cfg.threads << " threads\n";
    std::cout << std::left  << std::setw(20) << "Payload Size:"   << cfg.val_size << " bytes\n";
    std::cout << std::left  << std::setw(20) << "Key Distribution:" << (cfg.hot_keys ? "Hot-keys (80/20)" : "Uniform") << "\n";
    std::cout << std::left  << std::setw(20) << "Total Ops:"       << total_ops << "\n";
    std::cout << std::left  << std::setw(20) << "Duration:"        << std::fixed << std::setprecision(3) << sec << " s\n";
    std::cout << std::left  << std::setw(20) << "Throughput:"      << std::fixed << std::setprecision(1) << throughput << " ops/sec\n";
    std::cout << std::left  << std::setw(20) << "Errors:"          << total_errors << "\n";
    std::cout << "-----------------------------------------------------------------------\n";
    std::cout << "Latency Distribution:\n";
    std::cout << "  Avg : " << std::setw(8) << std::fixed << std::setprecision(2) << avg_lat << " us (" << (avg_lat / 1000.0) << " ms)\n";
    std::cout << "  P50 : " << std::setw(8) << p50 << " us (" << (p50 / 1000.0) << " ms)\n";
    std::cout << "  P95 : " << std::setw(8) << p95 << " us (" << (p95 / 1000.0) << " ms)\n";
    std::cout << "  P99 : " << std::setw(8) << p99 << " us (" << (p99 / 1000.0) << " ms)\n";
    std::cout << "  Max : " << std::setw(8) << max_lat << " us (" << (max_lat / 1000.0) << " ms)\n";
    std::cout << "=======================================================================\n\n";

    // Format single-line markdown table entry for automated reports
    // Workload | Threads | Ops/sec | Avg(ms) | P50(ms) | P95(ms) | P99(ms) | Errors
    std::cerr << "| " << cfg.workload
              << " | " << cfg.threads
              << " | " << static_cast<uint64_t>(throughput)
              << " | " << std::fixed << std::setprecision(2) << (avg_lat / 1000.0)
              << " | " << (p50 / 1000.0)
              << " | " << (p95 / 1000.0)
              << " | " << (p99 / 1000.0)
              << " | " << total_errors << " |\n";
}

// ─── CLI parsing ────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    BenchmarkConfig cfg;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg{argv[i]};
        if (arg == "--host" && i + 1 < argc)         cfg.host = argv[++i];
        else if (arg == "--port" && i + 1 < argc)     cfg.port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--threads" && i + 1 < argc)  cfg.threads = std::stoi(argv[++i]);
        else if (arg == "--ops" && i + 1 < argc)      cfg.total_ops = std::stoi(argv[++i]);
        else if (arg == "--workload" && i + 1 < argc) cfg.workload = argv[++i];
        else if (arg == "--keys" && i + 1 < argc)     cfg.key_space = std::stoi(argv[++i]);
        else if (arg == "--size" && i + 1 < argc)     cfg.val_size = std::stoi(argv[++i]);
        else if (arg == "--hot-keys")                 cfg.hot_keys = true;
    }

    std::cout << "Connecting to " << cfg.host << ":" << cfg.port
              << " with " << cfg.threads << " threads, "
              << cfg.total_ops << " ops (" << cfg.workload << ")..." << std::endl;

    // Warmup key space if doing reads
    if (cfg.workload != "100_SET") {
        try {
            int warm_fd = connect_socket(cfg.host, cfg.port);
            std::string payload(static_cast<std::size_t>(cfg.val_size), 'w');
            int preload_count = std::min(cfg.key_space, 5000);
            for (int i = 0; i < preload_count; ++i) {
                Request r{static_cast<uint64_t>(i + 1), Op::SET, "k_" + std::to_string(i), payload};
                send_request(warm_fd, r);
                recv_response(warm_fd);
            }
            ::close(warm_fd);
        } catch (const std::exception& e) {
            std::cerr << "Warmup error: " << e.what() << "\n";
        }
    }

    std::vector<ThreadMetrics> results(static_cast<std::size_t>(cfg.threads));
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(cfg.threads));

    int ops_per_thread = cfg.total_ops / cfg.threads;

    auto t_start = std::chrono::steady_clock::now();
    for (int t = 0; t < cfg.threads; ++t) {
        workers.emplace_back(worker_run, t, std::ref(cfg), ops_per_thread, std::ref(results[static_cast<std::size_t>(t)]));
    }

    for (auto& w : workers) {
        w.join();
    }
    auto t_end = std::chrono::steady_clock::now();

    auto total_dur = std::chrono::duration_cast<std::chrono::microseconds>(t_end - t_start);
    print_report(cfg, results, total_dur);

    return 0;
}
