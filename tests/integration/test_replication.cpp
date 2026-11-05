// tests/integration/test_replication.cpp
//
// Stage 8 Integration Tests: Primary-Backup Replication Experiments
//
// Tests:
//   1. Semi-Sync Replication across 3 nodes (Primary Node 1, Followers Node 2 & Node 3)
//   2. Tolerate 1 Follower Failure: Primary + 1 Follower = 2/3 (Quorum), writes succeed
//   3. Minority Failure: 2 Followers down -> Primary alone has 1/3 (< Quorum), writes blocked
//   4. Asynchronous replication vs Synchronous replication semantics

#include "../unit/test_framework.hpp"
#include "cluster/replication_manager.hpp"
#include "cluster/cluster_config.hpp"
#include "rpc/rpc_server.hpp"
#include "state_machine/kv_store.hpp"

#include <thread>
#include <chrono>

using namespace kv;

class ReplicationDispatcher : public rpc::RpcDispatcher {
public:
    explicit ReplicationDispatcher(std::shared_ptr<ReplicationManager> mgr)
        : mgr_{std::move(mgr)} {}

    rpc::RequestVoteReply handle_request_vote(const rpc::RequestVoteArgs& args) override {
        return {args.term, false};
    }

    rpc::AppendEntriesReply handle_append_entries(const rpc::AppendEntriesArgs& args) override {
        return mgr_->handle_follower_append(args);
    }

private:
    std::shared_ptr<ReplicationManager> mgr_;
};

struct TestClusterNode {
    uint32_t                            id;
    std::shared_ptr<KVStore>            store;
    std::shared_ptr<ReplicationManager> repl_mgr;
    std::unique_ptr<rpc::RpcServer>     rpc_server;

    TestClusterNode(uint32_t node_id, const ClusterConfig& cfg, ReplicationMode mode)
        : id{node_id}, store{std::make_shared<KVStore>()}
    {
        repl_mgr = std::make_shared<ReplicationManager>(id, cfg, store, mode);
        auto disp = std::make_shared<ReplicationDispatcher>(repl_mgr);
        const auto& endpoint = cfg.get_node(id);
        rpc_server = std::make_unique<rpc::RpcServer>(endpoint.peer_port, disp);
        rpc_server->start();
    }

    void stop() {
        if (rpc_server) {
            rpc_server->stop();
            rpc_server.reset();
        }
    }

    ~TestClusterNode() {
        stop();
    }
};

TEST(replication_semi_sync_quorum) {
    ClusterConfig cfg;
    cfg.add_node({1, "127.0.0.1", 9201, 19201});
    cfg.add_node({2, "127.0.0.1", 9202, 19202});
    cfg.add_node({3, "127.0.0.1", 9203, 19203});

    TestClusterNode node1(1, cfg, ReplicationMode::SEMI_SYNC);
    TestClusterNode node2(2, cfg, ReplicationMode::SEMI_SYNC);
    TestClusterNode node3(3, cfg, ReplicationMode::SEMI_SYNC);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // [Test 1] Normal 3-node write on primary (Node 1)
    bool ok = node1.repl_mgr->replicate_and_apply("SET:color:blue");
    EXPECT_TRUE(ok);

    // Verify all nodes converged
    EXPECT_EQ(*node1.store->get("color"), "blue");
    EXPECT_EQ(*node2.store->get("color"), "blue");
    EXPECT_EQ(*node3.store->get("color"), "blue");

    // [Test 2] Follower 3 crashes (Node 1 + Node 2 = 2/3 Quorum)
    node3.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    ok = node1.repl_mgr->replicate_and_apply("SET:city:tokyo");
    EXPECT_TRUE(ok); // 2 ACKs out of 2 needed quorum -> Success
    EXPECT_EQ(*node1.store->get("city"), "tokyo");
    EXPECT_EQ(*node2.store->get("city"), "tokyo");

    // [Test 3] Follower 2 also crashes (Node 1 alone = 1/3 < 2 Quorum)
    node2.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    ok = node1.repl_mgr->replicate_and_apply("SET:status:blocked");
    EXPECT_FALSE(ok); // Failed quorum! State should NOT commit
    EXPECT_FALSE(node1.store->exists("status"));
}

int main() {
    return test::run_all_tests();
}
