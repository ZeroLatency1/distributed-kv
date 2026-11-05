// tests/integration/test_raft_cluster.cpp
//
// Stage 9: End-to-End 3-Node Raft Consensus Cluster Integration Tests
//
// Tests over real TCP sockets:
// 1. Dynamic leader election across 3 nodes
// 2. Client command replication & RSM execution across all nodes
// 3. Quorum commitment with 1 follower dead
// 4. Leader crash & automated re-election by surviving quorum

#include "raft/raft_node.hpp"
#include "rpc/rpc_server.hpp"
#include "state_machine/kv_store.hpp"
#include "cluster/cluster_config.hpp"
#include "common/logger.hpp"

#include <cassert>
#include <iostream>
#include <memory>
#include <vector>
#include <thread>
#include <chrono>

#define TEST(name) static void name()
#define RUN_TEST(name) do { \
    std::cout << "[RUN ] " << #name << "\n"; \
    name(); \
    std::cout << "[PASS] " << #name << "\n"; \
} while(0)

using namespace kv;
using namespace kv::raft;

struct TestRaftClusterNode {
    uint32_t                    id;
    uint16_t                    rpc_port;
    std::shared_ptr<KVStore>    kv;
    std::shared_ptr<RaftNode>   raft;
    std::unique_ptr<rpc::RpcServer> rpc_server;

    void start() {
        rpc_server->start();
        raft->start();
    }

    void stop() {
        raft->stop();
        rpc_server->stop();
    }
};

static std::unique_ptr<TestRaftClusterNode> create_cluster_node(
    uint32_t id,
    uint16_t base_rpc_port,
    const ClusterConfig& cfg) {
    
    auto node = std::make_unique<TestRaftClusterNode>();
    node->id = id;
    node->rpc_port = base_rpc_port + id;
    node->kv = std::make_shared<KVStore>();
    node->raft = std::make_shared<RaftNode>(id, cfg, node->kv);
    node->rpc_server = std::make_unique<rpc::RpcServer>(node->rpc_port, node->raft);
    return node;
}

// Helper to wait until cluster elects a stable leader
static uint32_t wait_for_leader(const std::vector<TestRaftClusterNode*>& nodes, std::chrono::milliseconds timeout = std::chrono::milliseconds(3000)) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        uint32_t leader_id = 0;
        size_t leader_count = 0;

        for (auto* n : nodes) {
            if (n->raft->role() == Role::LEADER) {
                leader_id = n->id;
                leader_count++;
            }
        }

        // Exactly one leader
        if (leader_count == 1) {
            return leader_id;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return 0; // Timeout
}

TEST(test_dynamic_leader_election_and_heartbeats) {
    ClusterConfig cfg;
    uint16_t base_port = 19400;
    cfg.add_node(NodeEndpoint{.node_id = 1, .host = "127.0.0.1", .client_port = 9401, .peer_port = static_cast<uint16_t>(base_port + 1)});
    cfg.add_node(NodeEndpoint{.node_id = 2, .host = "127.0.0.1", .client_port = 9402, .peer_port = static_cast<uint16_t>(base_port + 2)});
    cfg.add_node(NodeEndpoint{.node_id = 3, .host = "127.0.0.1", .client_port = 9403, .peer_port = static_cast<uint16_t>(base_port + 3)});

    auto n1 = create_cluster_node(1, base_port, cfg);
    auto n2 = create_cluster_node(2, base_port, cfg);
    auto n3 = create_cluster_node(3, base_port, cfg);

    n1->start();
    n2->start();
    n3->start();

    std::vector<TestRaftClusterNode*> nodes{n1.get(), n2.get(), n3.get()};
    uint32_t leader_id = wait_for_leader(nodes);
    assert(leader_id != 0);
    std::cout << ">>> Cluster successfully elected Leader Node " << leader_id << " <<<\n";

    // Verify exactly one leader
    size_t leaders = 0;
    size_t followers = 0;
    for (auto* n : nodes) {
        if (n->raft->role() == Role::LEADER) leaders++;
        if (n->raft->role() == Role::FOLLOWER) followers++;
    }
    assert(leaders == 1);
    assert(followers == 2);

    // Let heartbeats run for 300ms to verify leadership stability (no spurious re-elections)
    uint64_t initial_term = nodes[leader_id - 1]->raft->current_term();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    assert(nodes[leader_id - 1]->raft->role() == Role::LEADER);
    assert(nodes[leader_id - 1]->raft->current_term() == initial_term);

    n1->stop();
    n2->stop();
    n3->stop();
}

TEST(test_replicated_state_machine_proposal) {
    ClusterConfig cfg;
    uint16_t base_port = 19410;
    cfg.add_node(NodeEndpoint{.node_id = 1, .host = "127.0.0.1", .client_port = 9411, .peer_port = static_cast<uint16_t>(base_port + 1)});
    cfg.add_node(NodeEndpoint{.node_id = 2, .host = "127.0.0.1", .client_port = 9412, .peer_port = static_cast<uint16_t>(base_port + 2)});
    cfg.add_node(NodeEndpoint{.node_id = 3, .host = "127.0.0.1", .client_port = 9413, .peer_port = static_cast<uint16_t>(base_port + 3)});

    auto n1 = create_cluster_node(1, base_port, cfg);
    auto n2 = create_cluster_node(2, base_port, cfg);
    auto n3 = create_cluster_node(3, base_port, cfg);

    n1->start();
    n2->start();
    n3->start();

    std::vector<TestRaftClusterNode*> nodes{n1.get(), n2.get(), n3.get()};
    uint32_t leader_id = wait_for_leader(nodes);
    assert(leader_id != 0);

    auto leader_node = nodes[leader_id - 1];

    // Propose SET command to leader
    auto res = leader_node->raft->propose("SET:language:cpp20");
    assert(res.status == ProposeStatus::SUCCESS);
    assert(res.log_index == 1);

    // Give apply threads a moment to execute committed state transition
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    // Verify all 3 nodes have language == cpp20 in their in-memory KV state machine!
    for (auto* n : nodes) {
        auto val = n->kv->get("language");
        assert(val.has_value());
        assert(*val == "cpp20");
        assert(n->raft->commit_index() >= 1);
    }
    std::cout << ">>> Verified RSM state machine applied command on all 3 nodes! <<<\n";

    // Propose a second command
    auto res2 = leader_node->raft->propose("SET:distributed:consensus");
    assert(res2.status == ProposeStatus::SUCCESS);
    assert(res2.log_index == 2);

    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    for (auto* n : nodes) {
        auto val = n->kv->get("distributed");
        assert(val.has_value());
        assert(*val == "consensus");
    }

    n1->stop();
    n2->stop();
    n3->stop();
}

TEST(test_quorum_survival_one_follower_failure) {
    ClusterConfig cfg;
    uint16_t base_port = 19420;
    cfg.add_node(NodeEndpoint{.node_id = 1, .host = "127.0.0.1", .client_port = 9421, .peer_port = static_cast<uint16_t>(base_port + 1)});
    cfg.add_node(NodeEndpoint{.node_id = 2, .host = "127.0.0.1", .client_port = 9422, .peer_port = static_cast<uint16_t>(base_port + 2)});
    cfg.add_node(NodeEndpoint{.node_id = 3, .host = "127.0.0.1", .client_port = 9423, .peer_port = static_cast<uint16_t>(base_port + 3)});

    auto n1 = create_cluster_node(1, base_port, cfg);
    auto n2 = create_cluster_node(2, base_port, cfg);
    auto n3 = create_cluster_node(3, base_port, cfg);

    n1->start();
    n2->start();
    n3->start();

    std::vector<TestRaftClusterNode*> nodes{n1.get(), n2.get(), n3.get()};
    uint32_t leader_id = wait_for_leader(nodes);
    assert(leader_id != 0);

    // Pick a follower to kill
    uint32_t dead_follower_id = 0;
    for (auto* n : nodes) {
        if (n->id != leader_id) {
            dead_follower_id = n->id;
            break;
        }
    }
    assert(dead_follower_id != 0);
    std::cout << ">>> Killing Follower Node " << dead_follower_id << " to test quorum survival <<<\n";
    nodes[dead_follower_id - 1]->stop();

    // Give socket drop time to settle
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Propose to leader: with 2 surviving nodes out of 3, quorum (2/3) is intact!
    auto leader_node = nodes[leader_id - 1];
    auto res = leader_node->raft->propose("SET:quorum:intact");
    assert(res.status == ProposeStatus::SUCCESS);

    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    // Surviving nodes must have the committed value
    for (auto* n : nodes) {
        if (n->id != dead_follower_id) {
            auto val = n->kv->get("quorum");
            assert(val.has_value());
            assert(*val == "intact");
        }
    }
    std::cout << ">>> Quorum replication succeeded despite 1 follower failure! <<<\n";

    for (auto* n : nodes) {
        if (n->id != dead_follower_id) {
            n->stop();
        }
    }
}

TEST(test_leader_crash_and_automatic_reelection) {
    ClusterConfig cfg;
    uint16_t base_port = 19430;
    cfg.add_node(NodeEndpoint{.node_id = 1, .host = "127.0.0.1", .client_port = 9431, .peer_port = static_cast<uint16_t>(base_port + 1)});
    cfg.add_node(NodeEndpoint{.node_id = 2, .host = "127.0.0.1", .client_port = 9432, .peer_port = static_cast<uint16_t>(base_port + 2)});
    cfg.add_node(NodeEndpoint{.node_id = 3, .host = "127.0.0.1", .client_port = 9433, .peer_port = static_cast<uint16_t>(base_port + 3)});

    auto n1 = create_cluster_node(1, base_port, cfg);
    auto n2 = create_cluster_node(2, base_port, cfg);
    auto n3 = create_cluster_node(3, base_port, cfg);

    n1->start();
    n2->start();
    n3->start();

    std::vector<TestRaftClusterNode*> all_nodes{n1.get(), n2.get(), n3.get()};
    uint32_t old_leader_id = wait_for_leader(all_nodes);
    assert(old_leader_id != 0);
    uint64_t old_term = all_nodes[old_leader_id - 1]->raft->current_term();

    std::cout << ">>> Crashing Leader Node " << old_leader_id << " (term " << old_term << ") <<<\n";
    all_nodes[old_leader_id - 1]->stop();

    // Build list of surviving followers
    std::vector<TestRaftClusterNode*> surviving;
    for (auto* n : all_nodes) {
        if (n->id != old_leader_id) {
            surviving.push_back(n);
        }
    }
    assert(surviving.size() == 2);

    // Wait for surviving followers to detect heartbeat loss and elect a new leader
    uint32_t new_leader_id = wait_for_leader(surviving, std::chrono::milliseconds(4000));
    assert(new_leader_id != 0);
    assert(new_leader_id != old_leader_id);

    auto new_leader = all_nodes[new_leader_id - 1];
    uint64_t new_term = new_leader->raft->current_term();
    assert(new_term > old_term);

    std::cout << ">>> Surviving nodes successfully elected new Leader Node " << new_leader_id
              << " for term " << new_term << "! <<<\n";

    // Propose to new leader
    auto res = new_leader->raft->propose("SET:new_era:active");
    assert(res.status == ProposeStatus::SUCCESS);

    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    for (auto* s : surviving) {
        auto val = s->kv->get("new_era");
        assert(val.has_value());
        assert(*val == "active");
    }

    for (auto* s : surviving) {
        s->stop();
    }
}

int main() {
    std::cout << "Running Raft Cluster Integration Tests...\n";
    RUN_TEST(test_dynamic_leader_election_and_heartbeats);
    RUN_TEST(test_replicated_state_machine_proposal);
    RUN_TEST(test_quorum_survival_one_follower_failure);
    RUN_TEST(test_leader_crash_and_automatic_reelection);
    std::cout << "All Raft Cluster Integration Tests Passed!\n";
    return 0;
}
