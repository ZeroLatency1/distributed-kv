// tests/unit/test_raft_persistence.cpp
//
// Stage 10: Unit tests for RaftPersistence & RaftNode crash-recovery

#include "raft/raft_persistence.hpp"
#include "raft/raft_node.hpp"
#include "cluster/cluster_config.hpp"
#include "state_machine/kv_store.hpp"

#include <cassert>
#include <filesystem>
#include <iostream>
#include <memory>
#include <unistd.h>

using namespace kv;
using namespace kv::raft;

static std::filesystem::path make_temp_dir(const std::string& suffix) {
    auto p = std::filesystem::temp_directory_path() /
             ("raft_persist_test_" + std::to_string(::getpid()) + "_" + suffix);
    std::filesystem::remove_all(p);
    std::filesystem::create_directories(p);
    return p;
}

static void test_empty_load() {
    auto dir = make_temp_dir("empty");
    RaftPersistence pers(dir);
    assert(pers.is_enabled());

    uint64_t term = 99;
    uint32_t voted_for = 99;
    std::vector<rpc::LogEntry> entries;
    assert(pers.load(term, voted_for, entries));
    assert(term == 0);
    assert(voted_for == 0);
    assert(entries.empty());

    std::filesystem::remove_all(dir);
}

static void test_save_and_reload() {
    auto dir = make_temp_dir("roundtrip");
    {
        RaftPersistence pers(dir);
        std::vector<rpc::LogEntry> entries = {
            {.term = 0, .index = 0, .command = ""},
            {.term = 3, .index = 1, .command = "SET k1 v1"},
            {.term = 3, .index = 2, .command = "DELETE k1"}
        };
        assert(pers.save(5, 2, entries));
    }

    {
        RaftPersistence pers(dir);
        uint64_t term = 0;
        uint32_t voted_for = 0;
        std::vector<rpc::LogEntry> entries;
        assert(pers.load(term, voted_for, entries));
        assert(term == 5);
        assert(voted_for == 2);
        assert(entries.size() == 3);
        assert(entries[1].term == 3 && entries[1].index == 1 && entries[1].command == "SET k1 v1");
        assert(entries[2].term == 3 && entries[2].index == 2 && entries[2].command == "DELETE k1");
    }

    std::filesystem::remove_all(dir);
}

static void test_raft_node_crash_recovery() {
    auto dir = make_temp_dir("node_recovery");

    ClusterConfig cfg;
    cfg.add_node({.node_id = 1, .host = "127.0.0.1", .client_port = 19101, .peer_port = 19201});
    cfg.add_node({.node_id = 2, .host = "127.0.0.1", .client_port = 19102, .peer_port = 19202});
    cfg.add_node({.node_id = 3, .host = "127.0.0.1", .client_port = 19103, .peer_port = 19203});

    // Run 1: Node 1 grants vote to Node 2 in term 4, then receives AppendEntries from Node 2
    {
        auto sm = std::make_shared<KVStore>();
        RaftNode node(1, cfg, sm, dir);

        rpc::RequestVoteArgs rv_args{
            .term = 4,
            .candidate_id = 2,
            .last_log_index = 0,
            .last_log_term = 0
        };
        auto rv_reply = node.handle_request_vote(rv_args);
        assert(rv_reply.vote_granted);
        assert(rv_reply.term == 4);

        rpc::AppendEntriesArgs ae_args{
            .term = 4,
            .leader_id = 2,
            .prev_log_index = 0,
            .prev_log_term = 0,
            .entries = {
                {.term = 4, .index = 1, .command = "SET x 42"}
            },
            .leader_commit = 1
        };
        auto ae_reply = node.handle_append_entries(ae_args);
        assert(ae_reply.success);
    }

    // Run 2: Restart Node 1 from the same persist_dir
    {
        auto sm = std::make_shared<KVStore>();
        RaftNode node(1, cfg, sm, dir);

        assert(node.current_term() == 4);

        // Node 1 already voted for Node 2 in term 4, so it must reject Node 3 in term 4
        rpc::RequestVoteArgs rv_args{
            .term = 4,
            .candidate_id = 3,
            .last_log_index = 1,
            .last_log_term = 4
        };
        auto rv_reply = node.handle_request_vote(rv_args);
        assert(!rv_reply.vote_granted);

        // Appending index 2 with prev_log_index=1, prev_log_term=4 must succeed (proving log[1] survived)
        rpc::AppendEntriesArgs ae_args{
            .term = 4,
            .leader_id = 2,
            .prev_log_index = 1,
            .prev_log_term = 4,
            .entries = {
                {.term = 4, .index = 2, .command = "SET y 99"}
            },
            .leader_commit = 2
        };
        auto ae_reply = node.handle_append_entries(ae_args);
        assert(ae_reply.success);
    }

    std::filesystem::remove_all(dir);
}

int main() {
    test_empty_load();
    test_save_and_reload();
    test_raft_node_crash_recovery();
    std::cout << "[PASS] test_raft_persistence\n";
    return 0;
}
