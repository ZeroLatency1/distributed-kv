// tests/integration/test_client_raft_integration.cpp
//
// Stage 11: End-to-end Client <-> RequestHandler <-> RaftNode integration test

#include "cluster/cluster_config.hpp"
#include "network/frame_io.hpp"
#include "network/request_handler.hpp"
#include "network/socket_utils.hpp"
#include "network/tcp_server.hpp"
#include "raft/raft_node.hpp"
#include "rpc/rpc_server.hpp"
#include "state_machine/kv_store.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace kv;

struct ClientRaftNode {
    uint32_t id;
    uint16_t client_port;
    uint16_t rpc_port;
    std::shared_ptr<KVStore> store;
    std::shared_ptr<raft::RaftNode> raft;
    std::unique_ptr<rpc::RpcServer> rpc_server;
    std::shared_ptr<RequestHandler> handler;
    std::unique_ptr<TcpServer> tcp_server;

    void stop() {
        if (tcp_server) tcp_server->stop();
        if (raft) raft->stop();
        if (rpc_server) rpc_server->stop();
    }
};

static proto::Response send_client_req(uint16_t port, const proto::Request& req) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    assert(::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) == 1);
    assert(::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);

    auto frame = proto::serialise_request(req);
    net::write_frame(fd, frame);

    auto resp_payload = net::read_frame(fd);
    ::close(fd);

    return proto::deserialise_response(resp_payload);
}

int main() {
    constexpr uint16_t BASE_CLIENT_PORT = 19300;
    constexpr uint16_t BASE_RPC_PORT    = 19400;

    ClusterConfig cfg;
    for (uint32_t id = 1; id <= 3; ++id) {
        cfg.add_node({
            .node_id = id,
            .host = "127.0.0.1",
            .client_port = static_cast<uint16_t>(BASE_CLIENT_PORT + id),
            .peer_port = static_cast<uint16_t>(BASE_RPC_PORT + id)
        });
    }

    std::vector<std::unique_ptr<ClientRaftNode>> nodes;
    for (uint32_t id = 1; id <= 3; ++id) {
        auto n = std::make_unique<ClientRaftNode>();
        n->id = id;
        n->client_port = static_cast<uint16_t>(BASE_CLIENT_PORT + id);
        n->rpc_port = static_cast<uint16_t>(BASE_RPC_PORT + id);
        n->store = std::make_shared<KVStore>();
        n->raft = std::make_shared<raft::RaftNode>(id, cfg, n->store);
        n->rpc_server = std::make_unique<rpc::RpcServer>(n->rpc_port, n->raft);
        n->handler = std::make_shared<RequestHandler>(n->store, nullptr, n->raft);
        n->tcp_server = std::make_unique<TcpServer>(n->client_port, n->handler);

        n->rpc_server->start();
        n->raft->start();
        n->tcp_server->start();
        nodes.push_back(std::move(n));
    }

    // Wait for leader election
    ClientRaftNode* leader = nullptr;
    ClientRaftNode* follower = nullptr;
    for (int i = 0; i < 60; ++i) {
        for (auto& n : nodes) {
            if (n->raft->role() == raft::Role::LEADER) {
                leader = n.get();
            } else {
                follower = n.get();
            }
        }
        if (leader && follower && follower->raft->leader_id() == leader->id) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    assert(leader != nullptr);
    assert(follower != nullptr);

    // 1. Sending SET to a follower must return NOT_LEADER with leader_id hint
    {
        proto::Request req{.request_id = 1, .op = proto::Op::SET, .key = "k1", .value = "v1"};
        auto resp = send_client_req(follower->client_port, req);
        assert(resp.request_id == 1);
        assert(resp.status == proto::Status::NOT_LEADER);
    }

    // 2. Sending GET to a follower must also return NOT_LEADER
    {
        proto::Request req{.request_id = 2, .op = proto::Op::GET, .key = "k1", .value = ""};
        auto resp = send_client_req(follower->client_port, req);
        assert(resp.status == proto::Status::NOT_LEADER);
    }

    // 3. Sending SET to the leader must succeed
    {
        proto::Request req{.request_id = 3, .op = proto::Op::SET, .key = "k1", .value = "v1"};
        auto resp = send_client_req(leader->client_port, req);
        assert(resp.request_id == 3);
        assert(resp.status == proto::Status::OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    // 4. Sending GET to the leader must return "v1"
    {
        proto::Request req{.request_id = 4, .op = proto::Op::GET, .key = "k1", .value = ""};
        auto resp = send_client_req(leader->client_port, req);
        assert(resp.request_id == 4);
        assert(resp.status == proto::Status::OK);
        assert(resp.value == "v1");
    }

    // 5. Sending DELETE to the leader must succeed, and subsequent GET returns NOT_FOUND
    {
        proto::Request del_req{.request_id = 5, .op = proto::Op::DELETE, .key = "k1", .value = ""};
        auto del_resp = send_client_req(leader->client_port, del_req);
        assert(del_resp.status == proto::Status::OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        proto::Request get_req{.request_id = 6, .op = proto::Op::GET, .key = "k1", .value = ""};
        auto get_resp = send_client_req(leader->client_port, get_req);
        assert(get_resp.status == proto::Status::NOT_FOUND);
    }

    for (auto& n : nodes) {
        n->stop();
    }

    std::cout << "[PASS] test_client_raft_integration\n";
    return 0;
}
