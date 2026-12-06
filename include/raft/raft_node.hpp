// include/raft/raft_node.hpp
//
// Stage 9: Raft Consensus Node Implementation
//
// Implements:
// - Leader election with randomized timers and term advancement
// - Log replication with prevLogIndex/prevLogTerm matching and conflict truncation
// - Quorum commitment and state machine application
// - rpc::RpcDispatcher interface for socket RPC handling

#pragma once

#include "raft/raft_types.hpp"
#include "raft/raft_log.hpp"
#include "raft/raft_persistence.hpp"
#include "rpc/rpc_message.hpp"
#include "rpc/rpc_client.hpp"
#include "rpc/rpc_server.hpp"
#include "cluster/cluster_config.hpp"
#include "state_machine/kv_store.hpp"
#include "common/logger.hpp"

#include <mutex>
#include <condition_variable>
#include <thread>
#include <random>
#include <map>
#include <memory>
#include <atomic>
#include <future>
#include <chrono>

namespace kv::raft {

class RaftNode : public rpc::RpcDispatcher, public std::enable_shared_from_this<RaftNode> {
public:
    RaftNode(uint32_t node_id,
             ClusterConfig cluster_cfg,
             std::shared_ptr<KVStore> state_machine,
             std::filesystem::path persist_dir = {})
        : node_id_(node_id),
          cluster_cfg_(std::move(cluster_cfg)),
          state_machine_(std::move(state_machine)),
          logger_{"raft_node_" + std::to_string(node_id)},
          rng_(std::random_device{}() ^ (node_id * 104729)) {

        if (!persist_dir.empty()) {
            persistence_ = std::make_unique<RaftPersistence>(std::move(persist_dir));
            std::vector<rpc::LogEntry> loaded_entries;
            if (persistence_->load(current_term_, voted_for_, loaded_entries)) {
                log_.load_from_vector(std::move(loaded_entries));
                logger_.info("Node {} loaded persisted state: term={}, voted_for={}, log_last_index={}",
                             node_id_, current_term_, voted_for_, log_.last_index());
            } else {
                logger_.error("Node {} failed to load persisted state!", node_id_);
            }
        }

        // Initialize peer RPC clients
        for (const auto& peer : cluster_cfg_.peers_for(node_id_)) {
            peer_clients_[peer.node_id] = std::make_shared<rpc::RpcClient>(peer.host, peer.peer_port, RPC_TIMEOUT);
        }

        reset_election_deadline_locked();
    }

    ~RaftNode() override {
        stop();
    }

    void start() {
        if (running_.exchange(true)) return;

        logger_.info("Starting RaftNode {} with {} cluster nodes", node_id_, cluster_cfg_.cluster_size());

        election_thread_  = std::thread(&RaftNode::election_loop, this);
        heartbeat_thread_ = std::thread(&RaftNode::heartbeat_loop, this);
        apply_thread_     = std::thread(&RaftNode::apply_loop, this);
    }

    void stop() {
        if (!running_.exchange(false)) return;

        logger_.info("Stopping RaftNode {}", node_id_);
        cv_timer_.notify_all();
        cv_apply_.notify_all();

        if (election_thread_.joinable())  election_thread_.join();
        if (heartbeat_thread_.joinable()) heartbeat_thread_.join();
        if (apply_thread_.joinable())     apply_thread_.join();
    }

    // ─── Observability Getters ──────────────────────────────────────────────

    [[nodiscard]] Role role() const {
        std::lock_guard lock(mutex_);
        return role_;
    }

    [[nodiscard]] uint64_t current_term() const {
        std::lock_guard lock(mutex_);
        return current_term_;
    }

    [[nodiscard]] uint32_t leader_id() const {
        std::lock_guard lock(mutex_);
        return leader_id_;
    }

    [[nodiscard]] uint64_t commit_index() const {
        std::lock_guard lock(mutex_);
        return commit_index_;
    }

    [[nodiscard]] uint64_t last_applied() const {
        std::lock_guard lock(mutex_);
        return last_applied_;
    }

    [[nodiscard]] uint64_t last_log_index() const {
        std::lock_guard lock(mutex_);
        return log_.last_index();
    }

    // ─── rpc::RpcDispatcher Interface ───────────────────────────────────────

    rpc::RequestVoteReply handle_request_vote(const rpc::RequestVoteArgs& args) override {
        std::lock_guard lock(mutex_);
        rpc::RequestVoteReply reply{.term = current_term_, .vote_granted = false};

        // 1. Rule: Reply false if term < currentTerm (§5.1)
        if (args.term < current_term_) {
            return reply;
        }

        // 2. Rule: If term > currentTerm, update term and step down to follower
        if (args.term > current_term_) {
            become_follower_locked(args.term, 0);
            persist_state_locked();
        }

        // 3. Rule: Check election restriction (§5.4.1)
        uint64_t my_last_index = log_.last_index();
        uint64_t my_last_term = log_.last_term();
        bool log_ok = (args.last_log_term > my_last_term) ||
                      (args.last_log_term == my_last_term && args.last_log_index >= my_last_index);

        // 4. Rule: Vote if voted_for is null or candidate_id, AND candidate's log is up-to-date (§5.2)
        if ((voted_for_ == 0 || voted_for_ == args.candidate_id) && log_ok) {
            voted_for_ = args.candidate_id;
            persist_state_locked();
            reply.vote_granted = true;
            reset_election_deadline_locked();
            logger_.debug("Node {} granted vote to Node {} for term {}", node_id_, args.candidate_id, current_term_);
        }

        reply.term = current_term_;
        return reply;
    }

    rpc::AppendEntriesReply handle_append_entries(const rpc::AppendEntriesArgs& args) override {
        std::lock_guard lock(mutex_);
        rpc::AppendEntriesReply reply{.term = current_term_, .success = false, .match_index = 0};

        // 1. Rule: Reply false if term < currentTerm (§5.1)
        if (args.term < current_term_) {
            return reply;
        }

        // 2. Valid leader for term >= currentTerm: acknowledge and reset election timer
        if (args.term > current_term_) {
            become_follower_locked(args.term, args.leader_id);
            persist_state_locked();
        } else if (role_ == Role::CANDIDATE) {
            become_follower_locked(args.term, args.leader_id);
        } else {
            leader_id_ = args.leader_id;
        }
        reset_election_deadline_locked();

        // 3. Rule: Reply false if log doesn't contain entry at prev_log_index matching prev_log_term (§5.3)
        if (!log_.has_index(args.prev_log_index) ||
            log_.term_at(args.prev_log_index) != args.prev_log_term) {
            reply.match_index = log_.last_index();
            return reply;
        }

        // 4. Append new entries and truncate conflicts (§5.3)
        if (!args.entries.empty()) {
            log_.append_entries_from_leader(args.entries);
            persist_state_locked();
        }

        // 5. Rule: If leader_commit > commit_index, commit_index = min(leader_commit, last_index) (§5.3)
        if (args.leader_commit > commit_index_) {
            commit_index_ = std::min(args.leader_commit, log_.last_index());
            cv_apply_.notify_all();
        }

        reply.success = true;
        reply.match_index = log_.last_index();
        reply.term = current_term_;
        return reply;
    }

    // ─── Client Command Proposal ────────────────────────────────────────────

    ProposeResult propose(std::string command) {
        uint64_t assigned_index = 0;
        uint64_t assigned_term  = 0;
        {
            std::lock_guard lock(mutex_);
            if (role_ != Role::LEADER) {
                return ProposeResult{
                    .status = ProposeStatus::NOT_LEADER,
                    .leader_id = leader_id_,
                    .log_index = 0,
                    .term = current_term_,
                    .response_value = ""
                };
            }

            assigned_term  = current_term_;
            assigned_index = log_.append(assigned_term, std::move(command));
            persist_state_locked();
            match_index_[node_id_] = assigned_index;

            logger_.debug("Leader {} appended command at index {} term {}", node_id_, assigned_index, assigned_term);
        }

        // Trigger replication immediately
        replicate_to_peers();

        // Wait for entry to be committed
        std::unique_lock lock(mutex_);
        bool committed = cv_apply_.wait_for(lock, std::chrono::milliseconds(2000), [&]() {
            return !running_ || commit_index_ >= assigned_index || current_term_ != assigned_term;
        });

        if (!running_) {
            return ProposeResult{.status = ProposeStatus::SHUTTING_DOWN, .leader_id = 0, .log_index = 0, .term = 0, .response_value = ""};
        }
        if (current_term_ != assigned_term) {
            return ProposeResult{.status = ProposeStatus::LEADER_TRANSITIONED, .leader_id = leader_id_, .log_index = 0, .term = current_term_, .response_value = ""};
        }
        if (!committed || commit_index_ < assigned_index) {
            return ProposeResult{.status = ProposeStatus::TIMEOUT, .leader_id = node_id_, .log_index = assigned_index, .term = assigned_term, .response_value = ""};
        }

        return ProposeResult{
            .status = ProposeStatus::SUCCESS,
            .leader_id = node_id_,
            .log_index = assigned_index,
            .term = assigned_term,
            .response_value = "OK"
        };
    }

    // ─── Manual Election Trigger (for testing) ──────────────────────────────

    void trigger_election() {
        std::lock_guard lock(mutex_);
        start_election_locked();
    }

private:
    void election_loop() {
        while (running_) {
            std::unique_lock lock(mutex_);
            auto now = std::chrono::steady_clock::now();
            if (now >= election_deadline_) {
                if (role_ != Role::LEADER) {
                    logger_.info("Node {} election timeout expired! Starting election.", node_id_);
                    start_election_locked();
                } else {
                    reset_election_deadline_locked();
                }
            }
            cv_timer_.wait_until(lock, election_deadline_, [&]() { return !running_; });
        }
    }

    void heartbeat_loop() {
        while (running_) {
            {
                std::lock_guard lock(mutex_);
                if (role_ == Role::LEADER) {
                    replicate_to_peers_locked();
                }
            }
            std::this_thread::sleep_for(HEARTBEAT_INTERVAL);
        }
    }

    void apply_loop() {
        while (running_) {
            std::vector<rpc::LogEntry> to_apply;
            {
                std::unique_lock lock(mutex_);
                cv_apply_.wait(lock, [&]() {
                    return !running_ || commit_index_ > last_applied_;
                });

                if (!running_) break;

                while (commit_index_ > last_applied_) {
                    ++last_applied_;
                    to_apply.push_back(log_.entry_at(last_applied_));
                }
            }

            // Apply outside of Raft mutex
            for (const auto& entry : to_apply) {
                apply_command_to_state_machine(entry.command);
            }
        }
    }

    void apply_command_to_state_machine(const std::string& cmd) {
        if (cmd.empty()) return;
        try {
            auto first_colon = cmd.find(':');
            if (first_colon == std::string::npos) return;
            std::string op = cmd.substr(0, first_colon);

            if (op == "SET") {
                auto second_colon = cmd.find(':', first_colon + 1);
                if (second_colon != std::string::npos) {
                    std::string key = cmd.substr(first_colon + 1, second_colon - (first_colon + 1));
                    std::string val = cmd.substr(second_colon + 1);
                    state_machine_->set(key, val);
                }
            } else if (op == "DEL") {
                std::string key = cmd.substr(first_colon + 1);
                state_machine_->del(key);
            }
        } catch (const std::exception& ex) {
            logger_.error("Exception applying entry to state machine: {}", ex.what());
        }
    }

    void reset_election_deadline_locked() {
        auto dist = std::uniform_int_distribution<long long>(
            ELECTION_TIMEOUT_MIN.count(), ELECTION_TIMEOUT_MAX.count());
        election_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(dist(rng_));
    }

    void become_follower_locked(uint64_t term, uint32_t leader_id) {
        role_ = Role::FOLLOWER;
        current_term_ = term;
        voted_for_ = 0;
        leader_id_ = leader_id;
        reset_election_deadline_locked();
    }

    void become_leader_locked() {
        role_ = Role::LEADER;
        leader_id_ = node_id_;
        uint64_t last_idx = log_.last_index();

        for (const auto& peer : cluster_cfg_.all_nodes()) {
            next_index_[peer.node_id]  = last_idx + 1;
            match_index_[peer.node_id] = 0;
        }
        match_index_[node_id_] = last_idx;

        logger_.info(">>> Node {} BECAME LEADER for term {} (log size: {}) <<<",
                  node_id_, current_term_, last_idx);

        replicate_to_peers_locked();
    }

    void start_election_locked() {
        role_ = Role::CANDIDATE;
        current_term_++;
        voted_for_ = node_id_;
        leader_id_ = 0;
        persist_state_locked();
        reset_election_deadline_locked();

        uint64_t term = current_term_;
        uint64_t last_idx = log_.last_index();
        uint64_t last_t   = log_.last_term();
        uint32_t my_id    = node_id_;

        logger_.info("Node {} started election for term {} (last_log_idx={}, last_log_term={})",
                  node_id_, term, last_idx, last_t);

        // If single-node cluster, instantly win election (§5.2)
        if (cluster_cfg_.cluster_size() == 1) {
            become_leader_locked();
            return;
        }

        rpc::RequestVoteArgs args{
            .term = term,
            .candidate_id = my_id,
            .last_log_index = last_idx,
            .last_log_term = last_t
        };

        auto self = shared_from_this();
        std::thread([self, args]() {
            self->broadcast_request_vote(args);
        }).detach();
    }

    void broadcast_request_vote(rpc::RequestVoteArgs args) {
        auto peers = cluster_cfg_.peers_for(node_id_);
        auto votes_received = std::make_shared<std::atomic<size_t>>(1); // Voted for self
        size_t majority = cluster_cfg_.quorum_size();

        for (const auto& peer : peers) {
            std::thread([this, self = shared_from_this(), peer, args, votes_received, majority]() {
                try {
                    auto it = peer_clients_.find(peer.node_id);
                    if (it == peer_clients_.end()) return;

                    auto reply = it->second->request_vote(args);
                    std::lock_guard lock(mutex_);

                    if (reply.term > current_term_) {
                        become_follower_locked(reply.term, 0);
                        return;
                    }

                    if (role_ == Role::CANDIDATE && reply.term == current_term_ && reply.vote_granted) {
                        size_t votes = votes_received->fetch_add(1) + 1;
                        logger_.debug("Node {} received vote from {} ({}/{} needed)",
                                   node_id_, peer.node_id, votes, majority);

                        if (votes >= majority && role_ == Role::CANDIDATE) {
                            become_leader_locked();
                        }
                    }
                } catch (...) {
                    // Node unreachable or timeout
                }
            }).detach();
        }
    }

    void replicate_to_peers() {
        std::lock_guard lock(mutex_);
        if (role_ == Role::LEADER) {
            replicate_to_peers_locked();
        }
    }

    void replicate_to_peers_locked() {
        for (const auto& peer : cluster_cfg_.peers_for(node_id_)) {
            uint64_t prev_idx = next_index_[peer.node_id] - 1;
            uint64_t prev_term = log_.term_at(prev_idx);
            auto entries = log_.slice_from(prev_idx + 1);

            rpc::AppendEntriesArgs args{
                .term = current_term_,
                .leader_id = node_id_,
                .prev_log_index = prev_idx,
                .prev_log_term = prev_term,
                .entries = std::move(entries),
                .leader_commit = commit_index_
            };

            auto self = shared_from_this();
            std::thread([self, peer, args]() {
                self->send_append_entries_to_peer(peer, args);
            }).detach();
        }
    }

    void send_append_entries_to_peer(NodeEndpoint peer, rpc::AppendEntriesArgs args) {
        try {
            auto it = peer_clients_.find(peer.node_id);
            if (it == peer_clients_.end()) return;

            auto reply = it->second->append_entries(args);
            std::lock_guard lock(mutex_);

            if (reply.term > current_term_) {
                become_follower_locked(reply.term, 0);
                return;
            }

            if (role_ != Role::LEADER || reply.term != current_term_) {
                return;
            }

            if (reply.success) {
                next_index_[peer.node_id]  = reply.match_index + 1;
                match_index_[peer.node_id] = reply.match_index;

                check_and_advance_commit_index_locked();
            } else {
                if (next_index_[peer.node_id] > 1) {
                    if (reply.match_index < next_index_[peer.node_id]) {
                        next_index_[peer.node_id] = std::max(uint64_t(1), reply.match_index + 1);
                    } else {
                        next_index_[peer.node_id]--;
                    }
                }
            }
        } catch (...) {
            // Peer unreachable
        }
    }

    void check_and_advance_commit_index_locked() {
        size_t majority = cluster_cfg_.quorum_size();

        for (uint64_t n = log_.last_index(); n > commit_index_; --n) {
            if (log_.term_at(n) != current_term_) {
                continue;
            }

            size_t match_count = 0;
            for (const auto& peer : cluster_cfg_.all_nodes()) {
                if (match_index_[peer.node_id] >= n) {
                    match_count++;
                }
            }

            if (match_count >= majority) {
                commit_index_ = n;
                logger_.debug("Leader {} advanced commitIndex to {}", node_id_, commit_index_);
                cv_apply_.notify_all();
                break;
            }
        }
    }

    // ─── Members ────────────────────────────────────────────────────────────

    const uint32_t                                 node_id_;
    const ClusterConfig                            cluster_cfg_;
    const std::shared_ptr<KVStore>                 state_machine_;
    void persist_state_locked() {
        if (persistence_ && !persistence_->save(current_term_, voted_for_, log_.all_entries())) {
            logger_.error("Node {} failed to persist Raft state!", node_id_);
        }
    }

    Logger                                         logger_;
    std::unique_ptr<RaftPersistence>               persistence_;
    std::map<uint32_t, std::shared_ptr<rpc::RpcClient>> peer_clients_;

    mutable std::mutex                             mutex_;
    std::condition_variable                        cv_timer_;
    std::condition_variable                        cv_apply_;

    Role                                           role_{Role::FOLLOWER};
    uint64_t                                       current_term_{0};
    uint32_t                                       voted_for_{0};
    uint32_t                                       leader_id_{0};
    RaftLog                                        log_;

    uint64_t                                       commit_index_{0};
    uint64_t                                       last_applied_{0};

    // Leader-only state
    std::map<uint32_t, uint64_t>                   next_index_;
    std::map<uint32_t, uint64_t>                   match_index_;

    std::chrono::steady_clock::time_point          election_deadline_;
    std::mt19937                                   rng_;

    std::atomic<bool>                              running_{false};
    std::thread                                    election_thread_;
    std::thread                                    heartbeat_thread_;
    std::thread                                    apply_thread_;
};

} // namespace kv::raft
