// tests/unit/test_cluster_config.cpp
//
// Unit tests for ClusterConfig parsing, topology validation, and quorum logic.

#include "test_framework.hpp"
#include "cluster/cluster_config.hpp"

#include <fstream>
#include <filesystem>
#include <unistd.h>

using namespace kv;
namespace fs = std::filesystem;

static const std::string TEST_CONF_DIR = "/tmp/test_cluster_conf_" + std::to_string(getpid());

TEST(cluster_config_parse_valid) {
    fs::create_directories(TEST_CONF_DIR);
    std::string path = TEST_CONF_DIR + "/test_3node.conf";
    {
        std::ofstream out(path);
        out << "[node.1]\n"
            << "host = 127.0.0.1\n"
            << "client_port = 9001\n"
            << "peer_port = 10001\n\n"
            << "[node.2]\n"
            << "host = 127.0.0.1\n"
            << "client_port = 9002\n"
            << "peer_port = 10002\n\n"
            << "[node.3]\n"
            << "host = 127.0.0.1\n"
            << "client_port = 9003\n"
            << "peer_port = 10003\n";
    }

    auto cfg = ClusterConfig::load_from_file(path);
    EXPECT_EQ(cfg.cluster_size(), 3u);
    EXPECT_EQ(cfg.quorum_size(), 2u); // (3/2) + 1 = 2

    EXPECT_TRUE(cfg.has_node(1));
    EXPECT_TRUE(cfg.has_node(2));
    EXPECT_TRUE(cfg.has_node(3));
    EXPECT_FALSE(cfg.has_node(4));

    const auto& n1 = cfg.get_node(1);
    EXPECT_EQ(n1.node_id, 1u);
    EXPECT_EQ(n1.client_port, 9001u);
    EXPECT_EQ(n1.peer_port, 10001u);

    // Verify peers for node 1
    auto peers = cfg.peers_for(1);
    EXPECT_EQ(peers.size(), 2u);
    EXPECT_EQ(peers[0].node_id, 2u);
    EXPECT_EQ(peers[1].node_id, 3u);

    fs::remove_all(TEST_CONF_DIR);
}

TEST(cluster_config_quorum_calculations) {
    ClusterConfig c1; // 1 node
    c1.add_node({1, "127.0.0.1", 9001, 10001});
    EXPECT_EQ(c1.quorum_size(), 1u);

    ClusterConfig c3; // 3 nodes
    c3.add_node({1, "127.0.0.1", 9001, 10001});
    c3.add_node({2, "127.0.0.1", 9002, 10002});
    c3.add_node({3, "127.0.0.1", 9003, 10003});
    EXPECT_EQ(c3.quorum_size(), 2u);

    ClusterConfig c5; // 5 nodes
    c5.add_node({1, "127.0.0.1", 9001, 10001});
    c5.add_node({2, "127.0.0.1", 9002, 10002});
    c5.add_node({3, "127.0.0.1", 9003, 10003});
    c5.add_node({4, "127.0.0.1", 9004, 10004});
    c5.add_node({5, "127.0.0.1", 9005, 10005});
    EXPECT_EQ(c5.quorum_size(), 3u); // (5/2) + 1 = 3
}

TEST(cluster_config_reject_duplicate_port) {
    ClusterConfig cfg;
    cfg.add_node({1, "127.0.0.1", 9001, 10001});
    // Node 2 attempts to bind to same client port 9001 on 127.0.0.1
    EXPECT_THROWS(cfg.add_node({2, "127.0.0.1", 9001, 10002}));
}

int main() {
    return test::run_all_tests();
}
