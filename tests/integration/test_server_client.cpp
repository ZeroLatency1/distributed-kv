// tests/integration/test_server_client.cpp
//
// Integration test: starts a real TcpServer on port 19001,
// connects with a socket client, sends framed requests, and verifies responses.
//
// This test exercises the full path:
//   client socket → TCP → TcpServer → RequestHandler → KVStore → response
//
// It does NOT use the kv-client binary — it talks directly with the protocol
// to give us fine-grained control over exactly what bytes we send.

#include "../unit/test_framework.hpp"
#include "network/tcp_server.hpp"
#include "network/frame_io.hpp"
#include "network/request_handler.hpp"
#include "state_machine/kv_store.hpp"
#include "common/protocol.hpp"

#include <thread>
#include <chrono>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

using namespace kv;
using namespace kv::proto;
using namespace kv::net;

// ─── Test helpers ─────────────────────────────────────────────────────────

static constexpr uint16_t TEST_PORT = 19001;

struct ServerFixture {
    std::shared_ptr<KVStore>        store;
    std::shared_ptr<RequestHandler> handler;
    TcpServer*                      server;

    ServerFixture() {
        store   = std::make_shared<KVStore>();
        handler = std::make_shared<RequestHandler>(store);
        server  = new TcpServer{TEST_PORT, handler};
        server->start();
        // Give the accept loop a moment to be ready
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ~ServerFixture() {
        server->stop();
        delete server;
    }
};

static int connect_to_server() {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(TEST_PORT);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        throw std::runtime_error("integration test: cannot connect to server");
    }
    set_socket_options(fd);
    return fd;
}

static Response send_and_recv(int fd, const Request& req) {
    send_request(fd, req);
    return recv_response(fd);
}

// ─── Tests ────────────────────────────────────────────────────────────────

TEST(server_set_get_roundtrip) {
    ServerFixture fixture;
    int fd = connect_to_server();

    // SET
    Request req;
    req.request_id = 1; req.op = Op::SET; req.key = "name"; req.value = "alice";
    auto resp = send_and_recv(fd, req);
    EXPECT_EQ(resp.status, Status::OK);

    // GET
    req.request_id = 2; req.op = Op::GET; req.key = "name";
    resp = send_and_recv(fd, req);
    EXPECT_EQ(resp.status, Status::OK);
    EXPECT_EQ(resp.value, "alice");

    ::close(fd);
}

TEST(server_get_missing) {
    ServerFixture fixture;
    int fd = connect_to_server();

    Request req;
    req.request_id = 1; req.op = Op::GET; req.key = "ghost";
    auto resp = send_and_recv(fd, req);
    EXPECT_EQ(resp.status, Status::NOT_FOUND);

    ::close(fd);
}

TEST(server_delete) {
    ServerFixture fixture;
    int fd = connect_to_server();

    // SET then DELETE then GET
    Request req;
    req.request_id = 1; req.op = Op::SET; req.key = "tmp"; req.value = "val";
    send_and_recv(fd, req);

    req.request_id = 2; req.op = Op::DELETE; req.key = "tmp";
    auto resp = send_and_recv(fd, req);
    EXPECT_EQ(resp.status, Status::OK);

    req.request_id = 3; req.op = Op::GET; req.key = "tmp";
    resp = send_and_recv(fd, req);
    EXPECT_EQ(resp.status, Status::NOT_FOUND);

    ::close(fd);
}

TEST(server_exists) {
    ServerFixture fixture;
    int fd = connect_to_server();

    Request req;
    req.request_id = 1; req.op = Op::SET; req.key = "x"; req.value = "1";
    send_and_recv(fd, req);

    req.request_id = 2; req.op = Op::EXISTS; req.key = "x";
    auto resp = send_and_recv(fd, req);
    EXPECT_EQ(resp.status, Status::OK);
    EXPECT_EQ(resp.value, "1");

    req.request_id = 3; req.op = Op::EXISTS; req.key = "missing";
    resp = send_and_recv(fd, req);
    EXPECT_EQ(resp.value, "0");

    ::close(fd);
}

TEST(server_multiple_requests_one_connection) {
    // Verify pipelining works: 100 requests on one connection.
    ServerFixture fixture;
    int fd = connect_to_server();

    for (int i = 0; i < 100; ++i) {
        Request req;
        req.request_id = static_cast<uint64_t>(i);
        req.op    = Op::SET;
        req.key   = "key_" + std::to_string(i);
        req.value = "val_" + std::to_string(i);
        auto resp = send_and_recv(fd, req);
        EXPECT_EQ(resp.status, Status::OK);
        EXPECT_EQ(resp.request_id, static_cast<uint64_t>(i));
    }
    ::close(fd);
}

TEST(server_multiple_simultaneous_clients) {
    // 8 clients each doing 50 SET+GET pairs concurrently
    ServerFixture fixture;
    std::atomic<int> errors{0};
    std::vector<std::thread> threads;

    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&errors, t] {
            try {
                int fd = connect_to_server();
                for (int i = 0; i < 50; ++i) {
                    std::string key = "t" + std::to_string(t) + "_k" + std::to_string(i);
                    std::string val = "v" + std::to_string(i);

                    Request req;
                    req.request_id = static_cast<uint64_t>(t * 100 + i);
                    req.op    = Op::SET; req.key = key; req.value = val;
                    auto resp = send_and_recv(fd, req);
                    if (resp.status != Status::OK) errors.fetch_add(1);

                    req.op = Op::GET;
                    resp = send_and_recv(fd, req);
                    if (resp.status != Status::OK || resp.value != val) errors.fetch_add(1);
                }
                ::close(fd);
            } catch (...) { errors.fetch_add(1); }
        });
    }
    for (auto& t : threads) t.join();
    EXPECT_EQ(errors.load(), 0);
}

int main() {
    return test::run_all_tests();
}
