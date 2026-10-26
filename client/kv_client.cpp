// client/kv_client.cpp
//
// Command-line KV client.
//
// Usage:
//   kv-client --host 127.0.0.1 --port 9001 SET name alice
//   kv-client --host 127.0.0.1 --port 9001 GET name
//   kv-client --host 127.0.0.1 --port 9001 DELETE name
//   kv-client --host 127.0.0.1 --port 9001 EXISTS name
//
// The client:
//   1. Opens a TCP connection to the server.
//   2. Sends exactly one framed request.
//   3. Reads exactly one framed response.
//   4. Prints the result to stdout.
//   5. Closes the connection.
//
// This is intentionally minimal.  A persistent connection mode can be
// added in Stage 3 when we explore connection reuse and pipelining.

#include "network/frame_io.hpp"
#include "common/logger.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <atomic>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

using namespace kv;
using namespace kv::proto;
using namespace kv::net;

// ─── Simple TCP connect ───────────────────────────────────────────────────

static int tcp_connect(const char* host, uint16_t port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) throw std::runtime_error(std::string{"socket(): "} + std::strerror(errno));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(port);
    if (::inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        ::close(fd);
        throw std::runtime_error(std::string{"invalid host: "} + host);
    }

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string{"connect(): "} + std::strerror(errno));
    }

    set_socket_options(fd);
    return fd;
}

// ─── CLI arg parsing ──────────────────────────────────────────────────────

struct ClientConfig {
    std::string host = "127.0.0.1";
    uint16_t    port = 9001;
    Op          op{};
    std::string key;
    std::string value;
    bool        valid = false;
};

static void print_usage() {
    std::cout << "Usage:\n"
              << "  kv-client [--host HOST] [--port PORT] <OP> <KEY> [VALUE]\n\n"
              << "Operations:\n"
              << "  SET    <key> <value>   Set a key to a value\n"
              << "  GET    <key>           Retrieve a value by key\n"
              << "  DELETE <key>           Remove a key\n"
              << "  EXISTS <key>           Check if a key exists (returns 1 or 0)\n\n"
              << "Examples:\n"
              << "  kv-client SET name alice\n"
              << "  kv-client GET name\n"
              << "  kv-client --port 9002 DELETE name\n";
}

static ClientConfig parse_args(int argc, char* argv[]) {
    ClientConfig cfg;
    int i = 1;

    while (i < argc) {
        std::string_view arg{argv[i]};
        if (arg == "--host" && i + 1 < argc) {
            cfg.host = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            cfg.port = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            std::exit(0);
        } else {
            break;  // Remaining args are the operation
        }
        ++i;
    }

    if (i >= argc) { print_usage(); return cfg; }

    std::string_view op_str{argv[i++]};
    if      (op_str == "SET")    cfg.op = Op::SET;
    else if (op_str == "GET")    cfg.op = Op::GET;
    else if (op_str == "DELETE") cfg.op = Op::DELETE;
    else if (op_str == "EXISTS") cfg.op = Op::EXISTS;
    else {
        std::cerr << "Unknown operation: " << op_str << '\n';
        print_usage();
        return cfg;
    }

    if (i >= argc) { std::cerr << "Missing key\n"; return cfg; }
    cfg.key = argv[i++];

    if (cfg.op == Op::SET) {
        if (i >= argc) { std::cerr << "SET requires a value\n"; return cfg; }
        cfg.value = argv[i++];
    }

    cfg.valid = true;
    return cfg;
}

// ─── main ─────────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    ClientConfig cfg = parse_args(argc, argv);
    if (!cfg.valid) return 1;

    // Build request — request_id = 1 for single-shot client (Stage 1)
    Request req;
    req.request_id = 1;
    req.op         = cfg.op;
    req.key        = cfg.key;
    req.value      = cfg.value;

    int fd = -1;
    try {
        fd = tcp_connect(cfg.host.c_str(), cfg.port);

        send_request(fd, req);
        Response resp = recv_response(fd);

        // Print result to stdout in a human-readable form
        switch (resp.status) {
            case Status::OK:
                if (cfg.op == Op::GET || cfg.op == Op::EXISTS) {
                    std::cout << resp.value << '\n';
                } else {
                    std::cout << "OK\n";
                }
                break;
            case Status::NOT_FOUND:
                std::cout << "(nil)\n";
                break;
            case Status::ERROR:
                std::cerr << "ERROR: " << resp.value << '\n';
                ::close(fd);
                return 2;
            case Status::NOT_LEADER:
                std::cerr << "NOT_LEADER";
                if (resp.leader_hint) std::cerr << " (leader: " << *resp.leader_hint << ")";
                std::cerr << '\n';
                ::close(fd);
                return 3;
        }

    } catch (const std::exception& ex) {
        std::cerr << "Client error: " << ex.what() << '\n';
        if (fd >= 0) ::close(fd);
        return 1;
    }

    ::close(fd);
    return 0;
}
