// include/cluster/replication_manager.hpp
//
// Stage 8: Primary-Backup / Primary-Follower Replication Engine
//
// Educational milestone before full Raft:
// Implements:
//   - Synchronous replication (Primary waits for all active backups)
//   - Asynchronous replication (Primary applies locally, ships in background)
//   - Quorum-based semi-sync replication (Primary waits for majority: floor(N/2)+1)
//   - Follower failure / timeout handling
//
// Demonstrates why primary/follower alone fails to solve:
//   - Automated leader election
//   - Split-brain under partitions
//   - Safe log convergence after leader crash

#pragma once

#include "cluster/cluster_config.hpp"
#include "rpc/rpc_client.hpp"
#include "state_machine/kv_store.hpp"
#include "common/logger.hpp"

#include <memory>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <future>
#include <atomic>

namespace kv {

enum class ReplicationMode {
    SYNCHRONOUS,  // All followers must ACK before client response
    ASYNCHRONOUS, // Local apply only; followers receive updates asynchronously
    SEMI_SYNC     // Majority quorum of nodes must ACK before client response
};

class ReplicationManager {
public:
    ReplicationManager(uint32_t self_id,
                       const ClusterConfig& config,
                       std::shared_ptr<KVStore> store,
                       ReplicationMode mode = ReplicationMode::SEMI_SYNC)
        : self_id_{self_id}, config_{config}, store_{std::move(store)}, mode_{mode}, log_{"repl_mgr"}
    {
        // Initialize RPC clients for all peers
        for (const auto& peer : config_.peers_for(self_id_)) {
            peer_clients_[peer.node_id] = std::make_unique<rpc::RpcClient>(
                peer.host, peer.peer_port, std::chrono::milliseconds(200));
        }
    }

    // Primary write path: Replicate a command (e.g. "SET:key:val" or "DEL:key")
    bool replicate_and_apply(const std::string& command) {
        log_.debug("replicate_and_apply: cmd='{}' mode={}", command, static_cast<int>(mode_));

        uint64_t current_term = 1; // Stage 8 primary has fixed term
        uint64_t log_idx = ++next_index_;

        rpc::AppendEntriesArgs args;
        args.term = current_term;
        args.leader_id = self_id_;
        args.prev_log_index = log_idx - 1;
        args.entries.push_back({current_term, log_idx, command});
        args.leader_commit = log_idx;

        // Apply locally first (or after replication depending on strictness)
        if (mode_ == ReplicationMode::ASYNCHRONOUS) {
            apply_command(command);
            // Fire-and-forget in background thread
            std::thread([this, args] {
                for (auto& [peer_id, client] : peer_clients_) {
                    try {
                        client->append_entries(args);
                    } catch (...) {}
                }
            }).detach();
            return true;
        }

        // Synchronous / Semi-Sync replication: ship to peers concurrently
        std::atomic<std::size_t> acks{1}; // Self already ACKed
        std::vector<std::future<void>> futures;

        for (auto& [peer_id, client] : peer_clients_) {
            futures.push_back(std::async(std::launch::async, [&client, &acks, args] {
                try {
                    auto reply = client->append_entries(args);
                    if (reply.success) {
                        acks.fetch_add(1, std::memory_order_relaxed);
                    }
                } catch (...) {
                    // Peer unreachable / timed out
                }
            }));
        }

        for (auto& f : futures) {
            f.wait();
        }

        std::size_t needed_acks = (mode_ == ReplicationMode::SYNCHRONOUS)
                                    ? config_.cluster_size()
                                    : config_.quorum_size();

        if (acks.load() >= needed_acks) {
            // Quorum or All reached -> Commit and apply locally
            apply_command(command);
            log_.debug("replicate_and_apply succeeded: {}/{} ACKs", acks.load(), needed_acks);
            return true;
        }

        log_.warn("replicate_and_apply failed quorum: got {} ACKs, needed {}", acks.load(), needed_acks);
        return false;
    }

    // Follower apply path
    rpc::AppendEntriesReply handle_follower_append(const rpc::AppendEntriesArgs& args) {
        for (const auto& entry : args.entries) {
            apply_command(entry.command);
        }
        return {args.term, true, args.prev_log_index + args.entries.size()};
    }

    void set_mode(ReplicationMode mode) {
        mode_ = mode;
    }

    std::size_t peer_count() const {
        return peer_clients_.size();
    }

private:
    uint32_t                  self_id_;
    ClusterConfig             config_;
    std::shared_ptr<KVStore>  store_;
    ReplicationMode           mode_;
    Logger                    log_;

    uint64_t                  next_index_{0};
    std::unordered_map<uint32_t, std::unique_ptr<rpc::RpcClient>> peer_clients_;

    void apply_command(const std::string& cmd) {
        // Simple command format: "SET:key:val" or "DEL:key"
        if (cmd.rfind("SET:", 0) == 0) {
            auto first_colon = cmd.find(':', 4);
            if (first_colon != std::string::npos) {
                std::string key = cmd.substr(4, first_colon - 4);
                std::string val = cmd.substr(first_colon + 1);
                store_->set(key, val);
            }
        } else if (cmd.rfind("DEL:", 0) == 0) {
            std::string key = cmd.substr(4);
            store_->del(key);
        }
    }
};

} // namespace kv
