// tests/unit/test_rpc.cpp
//
// Unit & Integration tests for Stage 7: Node-to-Node RPC Layer
// Tests cover:
//   - RequestVote serialization/deserialization
//   - AppendEntries serialization/deserialization with multiple log entries
//   - Real TCP loopback RpcServer + RpcClient
//   - RPC Timeout handling when peer is unresponsive or down

#include "test_framework.hpp"
#include "rpc/rpc_message.hpp"
#include "rpc/rpc_client.hpp"
#include "rpc/rpc_server.hpp"

#include <thread>
#include <chrono>

using namespace kv::rpc;

// ─── Test 1: RequestVote Serialization ──────────────────────────────────────

TEST(rpc_request_vote_codec) {
    RequestVoteArgs args{42, 2, 100, 3};
    auto encoded = encode_request_vote_args(args);
    auto decoded = decode_request_vote_args(encoded.data(), encoded.size());

    EXPECT_EQ(decoded.term, 42u);
    EXPECT_EQ(decoded.candidate_id, 2u);
    EXPECT_EQ(decoded.last_log_index, 100u);
    EXPECT_EQ(decoded.last_log_term, 3u);

    RequestVoteReply reply{42, true};
    auto rep_enc = encode_request_vote_reply(reply);
    auto rep_dec = decode_request_vote_reply(rep_enc.data(), rep_enc.size());
    EXPECT_EQ(rep_dec.term, 42u);
    EXPECT_TRUE(rep_dec.vote_granted);
}

// ─── Test 2: AppendEntries Serialization with Batch Entries ────────────────

TEST(rpc_append_entries_codec) {
    AppendEntriesArgs args;
    args.term = 10;
    args.leader_id = 1;
    args.prev_log_index = 50;
    args.prev_log_term = 9;
    args.leader_commit = 45;
    args.entries.push_back({10, 51, "SET:alpha:val1"});
    args.entries.push_back({10, 52, "DEL:beta"});

    auto enc = encode_append_entries_args(args);
    auto dec = decode_append_entries_args(enc.data(), enc.size());

    EXPECT_EQ(dec.term, 10u);
    EXPECT_EQ(dec.leader_id, 1u);
    EXPECT_EQ(dec.prev_log_index, 50u);
    EXPECT_EQ(dec.prev_log_term, 9u);
    EXPECT_EQ(dec.leader_commit, 45u);
    EXPECT_EQ(dec.entries.size(), 2u);
    EXPECT_EQ(dec.entries[0].command, "SET:alpha:val1");
    EXPECT_EQ(dec.entries[1].command, "DEL:beta");

    AppendEntriesReply reply{10, true, 52};
    auto rep_enc = encode_append_entries_reply(reply);
    auto rep_dec = decode_append_entries_reply(rep_enc.data(), rep_enc.size());
    EXPECT_EQ(rep_dec.term, 10u);
    EXPECT_TRUE(rep_dec.success);
    EXPECT_EQ(rep_dec.match_index, 52u);
}

// ─── Test 3: Real TCP RPC Client-Server Roundtrip ───────────────────────────

class MockDispatcher : public RpcDispatcher {
public:
    RequestVoteReply handle_request_vote(const RequestVoteArgs& args) override {
        // Grant vote if term >= 5
        return {args.term, args.term >= 5};
    }

    AppendEntriesReply handle_append_entries(const AppendEntriesArgs& args) override {
        return {args.term, true, args.prev_log_index + args.entries.size()};
    }
};

TEST(rpc_client_server_tcp_roundtrip) {
    constexpr uint16_t RPC_TEST_PORT = 19101;
    auto disp = std::make_shared<MockDispatcher>();
    RpcServer server(RPC_TEST_PORT, disp);
    server.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    RpcClient client("127.0.0.1", RPC_TEST_PORT, std::chrono::milliseconds(500));

    // RequestVote
    RequestVoteArgs rv_args{6, 1, 10, 2};
    auto rv_reply = client.request_vote(rv_args);
    EXPECT_EQ(rv_reply.term, 6u);
    EXPECT_TRUE(rv_reply.vote_granted);

    // AppendEntries
    AppendEntriesArgs ae_args;
    ae_args.term = 6;
    ae_args.leader_id = 1;
    ae_args.prev_log_index = 10;
    ae_args.entries.push_back({6, 11, "SET:foo:bar"});
    auto ae_reply = client.append_entries(ae_args);
    EXPECT_EQ(ae_reply.term, 6u);
    EXPECT_TRUE(ae_reply.success);
    EXPECT_EQ(ae_reply.match_index, 11u);

    server.stop();
}

// ─── Test 4: RPC Timeout when Node is Down ──────────────────────────────────

TEST(rpc_timeout_on_dead_node) {
    constexpr uint16_t DEAD_PORT = 19999;
    RpcClient client("127.0.0.1", DEAD_PORT, std::chrono::milliseconds(100));

    RequestVoteArgs args{1, 1, 0, 0};
    EXPECT_THROWS(client.request_vote(args));
}

int main() {
    return test::run_all_tests();
}
