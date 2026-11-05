// tests/unit/test_raft_election.cpp
//
// Stage 9: Raft Leader Election & Invariants Unit Tests

#include "raft/raft_node.hpp"
#include "state_machine/kv_store.hpp"
#include "rpc/rpc_client.hpp"
#include "cluster/cluster_config.hpp"

#include <cassert>
#include <iostream>
#include <memory>

#define TEST(name) static void name()
#define RUN_TEST(name) do { \
    std::cout << "[RUN ] " << #name << "\n"; \
    name(); \
    std::cout << "[PASS] " << #name << "\n"; \
} while(0)

using namespace kv;
using namespace kv::raft;

static ClusterConfig make_3node_config() {
    ClusterConfig cfg;
    cfg.add_node(NodeEndpoint{.node_id = 1, .host = "127.0.0.1", .client_port = 9001, .peer_port = 19001});
    cfg.add_node(NodeEndpoint{.node_id = 2, .host = "127.0.0.1", .client_port = 9002, .peer_port = 19002});
    cfg.add_node(NodeEndpoint{.node_id = 3, .host = "127.0.0.1", .client_port = 9003, .peer_port = 19003});
    return cfg;
}

// Test 1: Initial state is Follower with term 0
TEST(test_initial_state) {
    auto cfg = make_3node_config();
    auto kv = std::make_shared<KVStore>();
    auto node = std::make_shared<RaftNode>(1, cfg, kv);

    assert(node->role() == Role::FOLLOWER);
    assert(node->current_term() == 0);
    assert(node->leader_id() == 0);
    assert(node->commit_index() == 0);
    assert(node->last_applied() == 0);
}

// Test 2: RequestVote term comparison and vote granting (§5.1, §5.2)
TEST(test_request_vote_rules) {
    auto cfg = make_3node_config();
    auto kv = std::make_shared<KVStore>();
    auto node = std::make_shared<RaftNode>(1, cfg, kv);

    // Rule 1: Grant vote if term > current_term and haven't voted yet
    rpc::RequestVoteArgs args1{.term = 1, .candidate_id = 2, .last_log_index = 0, .last_log_term = 0};
    auto reply1 = node->handle_request_vote(args1);
    assert(reply1.vote_granted == true);
    assert(node->current_term() == 1);

    // Rule 2: Reject votes for term < current_term (§5.1)
    rpc::RequestVoteArgs stale_args{.term = 0, .candidate_id = 3, .last_log_index = 0, .last_log_term = 0};
    auto stale_reply = node->handle_request_vote(stale_args);
    assert(stale_reply.vote_granted == false);
    assert(stale_reply.term == 1);

    // Rule 3: Cannot vote twice in same term for different candidates (§5.2)
    rpc::RequestVoteArgs args2{.term = 1, .candidate_id = 3, .last_log_index = 0, .last_log_term = 0};
    auto reply2 = node->handle_request_vote(args2);
    assert(reply2.vote_granted == false);

    // But same candidate in same term is idempotent
    auto reply2_again = node->handle_request_vote(args1);
    assert(reply2_again.vote_granted == true);
}

// Test 3: Election restriction (§5.4.1) - voter denies vote if candidate's log is less up-to-date
TEST(test_election_restriction) {
    auto cfg = make_3node_config();
    auto kv = std::make_shared<KVStore>();
    auto node = std::make_shared<RaftNode>(1, cfg, kv);

    // Replicate entries to node up to index 2 with term 2
    rpc::AppendEntriesArgs app_args{
        .term = 2,
        .leader_id = 2,
        .prev_log_index = 0,
        .prev_log_term = 0,
        .entries = {
            rpc::LogEntry{.term = 1, .index = 1, .command = "SET:k1:v1"},
            rpc::LogEntry{.term = 2, .index = 2, .command = "SET:k2:v2"}
        },
        .leader_commit = 0
    };
    auto app_reply = node->handle_append_entries(app_args);
    assert(app_reply.success == true);
    assert(node->last_log_index() == 2);
    assert(node->current_term() == 2);

    // Candidate 3 starts election for term 3, but last_log_term is only 1 (< 2)
    rpc::RequestVoteArgs weak_cand{
        .term = 3,
        .candidate_id = 3,
        .last_log_index = 5,
        .last_log_term = 1 // Stale term!
    };
    auto vote_rep = node->handle_request_vote(weak_cand);
    assert(vote_rep.vote_granted == false); // Denied by term comparison!

    // Candidate 3 with same term (2) but shorter log length (index 1 < 2)
    rpc::RequestVoteArgs shorter_cand{
        .term = 3,
        .candidate_id = 3,
        .last_log_index = 1,
        .last_log_term = 2
    };
    vote_rep = node->handle_request_vote(shorter_cand);
    assert(vote_rep.vote_granted == false); // Denied by length check!

    // Candidate 3 with equal or superior log
    rpc::RequestVoteArgs qualified_cand{
        .term = 3,
        .candidate_id = 3,
        .last_log_index = 2,
        .last_log_term = 2
    };
    vote_rep = node->handle_request_vote(qualified_cand);
    assert(vote_rep.vote_granted == true); // Granted!
}

// Test 4: AppendEntries log matching and conflict truncation (§5.3)
TEST(test_append_entries_log_matching_and_truncation) {
    auto cfg = make_3node_config();
    auto kv = std::make_shared<KVStore>();
    auto node = std::make_shared<RaftNode>(1, cfg, kv);

    // Initial entries from leader A in term 1
    rpc::AppendEntriesArgs step1{
        .term = 1,
        .leader_id = 2,
        .prev_log_index = 0,
        .prev_log_term = 0,
        .entries = {
            rpc::LogEntry{.term = 1, .index = 1, .command = "SET:a:1"},
            rpc::LogEntry{.term = 1, .index = 2, .command = "SET:b:2"},
            rpc::LogEntry{.term = 1, .index = 3, .command = "SET:c:uncommitted"}
        },
        .leader_commit = 2
    };
    auto r1 = node->handle_append_entries(step1);
    assert(r1.success == true);
    assert(node->last_log_index() == 3);
    assert(node->commit_index() == 2);

    // New leader B elected in term 2, replaces uncommitted index 3
    rpc::AppendEntriesArgs step2{
        .term = 2,
        .leader_id = 3,
        .prev_log_index = 2,
        .prev_log_term = 1,
        .entries = {
            rpc::LogEntry{.term = 2, .index = 3, .command = "SET:c:authoritative"}
        },
        .leader_commit = 3
    };
    auto r2 = node->handle_append_entries(step2);
    assert(r2.success == true);
    assert(node->last_log_index() == 3);
    assert(node->commit_index() == 3);

    // If an AppendEntries has prev_log_index with non-existent index, reject!
    rpc::AppendEntriesArgs gap{
        .term = 2,
        .leader_id = 3,
        .prev_log_index = 99,
        .prev_log_term = 2,
        .entries = {},
        .leader_commit = 3
    };
    auto r_gap = node->handle_append_entries(gap);
    assert(r_gap.success == false);
}

int main() {
    std::cout << "Running Raft Unit Tests...\n";
    RUN_TEST(test_initial_state);
    RUN_TEST(test_request_vote_rules);
    RUN_TEST(test_election_restriction);
    RUN_TEST(test_append_entries_log_matching_and_truncation);
    std::cout << "All Raft Unit Tests Passed!\n";
    return 0;
}
