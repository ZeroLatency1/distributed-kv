// src/server_main.cpp
//
// Entry point for the kv-server process.
//
// Usage:
//   kv-server --port <port>          (default: 9001)
//   kv-server --port 9001 --data-dir /tmp/kv-node1
//
// Stage 0/1: Single-node, in-memory KV store served over TCP.
// No persistence, no replication, no Raft yet.

#include "network/tcp_server.hpp"
#include "state_machine/kv_store.hpp"
#include "network/request_handler.hpp"
#include "storage/wal.hpp"
#include "cluster/cluster_config.hpp"
#include "common/logger.hpp"

#include <csignal>
#include <atomic>
#include <cstdlib>
#include <string>
#include <string_view>
#include <stdexcept>
#include <iostream>
#include <filesystem>

// ─── Global shutdown flag ────────────────────────────────────────────────────
static std::atomic<bool> g_shutdown{false};

static void signal_handler(int /*sig*/) {
    g_shutdown.store(true, std::memory_order_relaxed);
}

// ─── CLI parser ──────────────────────────────────────────────────────────────
struct Config {
    uint32_t    node_id = 1;
    uint16_t    port = 9001;
    std::string data_dir = "/tmp/kv-default";
    std::string cluster_conf = "";
    bool        enable_wal = true;
};

static Config parse_args(int argc, char* argv[]) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg{argv[i]};
        if (arg == "--id" && i + 1 < argc) {
            cfg.node_id = static_cast<uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--port" && i + 1 < argc) {
            cfg.port = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--data-dir" && i + 1 < argc) {
            cfg.data_dir = argv[++i];
        } else if (arg == "--config" && i + 1 < argc) {
            cfg.cluster_conf = argv[++i];
        } else if (arg == "--no-wal") {
            cfg.enable_wal = false;
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: kv-server [--id ID] [--port PORT] [--data-dir DIR] [--config CONF] [--no-wal]\n";
            std::exit(0);
        }
    }
    return cfg;
}

int main(int argc, char* argv[]) {
    Config cfg = parse_args(argc, argv);

    // If cluster configuration file is provided, resolve node endpoint
    kv::ClusterConfig cluster_cfg;
    if (!cfg.cluster_conf.empty()) {
        try {
            cluster_cfg = kv::ClusterConfig::load_from_file(cfg.cluster_conf);
            if (cluster_cfg.has_node(cfg.node_id)) {
                const auto& node_info = cluster_cfg.get_node(cfg.node_id);
                cfg.port = node_info.client_port;
            }
        } catch (const std::exception& e) {
            std::cerr << "Config error: " << e.what() << "\n";
            return 1;
        }
    }

    std::string comp_name = "node" + std::to_string(cfg.node_id);
    kv::Logger log{comp_name};
    log.info("Starting kv-server (node_id={}) on port {}", cfg.node_id, cfg.port);
    if (cluster_cfg.cluster_size() > 0) {
        log.info("Cluster size: {}, Quorum: {}", cluster_cfg.cluster_size(), cluster_cfg.quorum_size());
    }

    // Install signal handlers for clean shutdown
    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);

    auto store = std::make_shared<kv::KVStore>();
    std::shared_ptr<kv::WriteAheadLog> wal = nullptr;

    if (cfg.enable_wal) {
        // Prepare data directory and WAL
        std::filesystem::create_directories(cfg.data_dir);
        std::string wal_path = cfg.data_dir + "/wal.log";
        wal = std::make_shared<kv::WriteAheadLog>(wal_path);

        // Stage 4: Replay WAL to reconstruct in-memory state on startup
        log.info("Checking WAL for crash recovery: {}", wal_path);
        std::size_t recovered = wal->recover([&](const kv::WalRecord& r) {
            if (r.type == kv::WalRecordType::SET) {
                store->set(r.key, r.value);
            } else if (r.type == kv::WalRecordType::DELETE) {
                store->del(r.key);
            }
        });
        log.info("Recovery finished: replayed {} records, restored {} active keys",
                 recovered, store->size());
    } else {
        log.info("Running in in-memory mode (--no-wal requested)");
    }

    auto handler = std::make_shared<kv::RequestHandler>(store, wal);
    kv::TcpServer server{cfg.port, handler};

    server.start();
    log.info("Node {} listening on 127.0.0.1:{}", cfg.node_id, cfg.port);

    // Block until shutdown signal
    while (!g_shutdown.load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    log.info("Shutdown signal received. Stopping node {}...", cfg.node_id);
    server.stop();
    log.info("Node {} stopped cleanly.", cfg.node_id);
    return 0;
}
