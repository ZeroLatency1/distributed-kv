// tests/unit/test_protocol.cpp
//
// Unit tests for the wire protocol — serialisation, deserialisation,
// framing, and error handling.
//
// These tests run entirely in memory with no sockets.
// They verify that:
//   1. Serialise → Deserialise round-trips correctly.
//   2. Frame headers are constructed correctly (magic + length).
//   3. Malformed payloads are rejected with exceptions.
//   4. Boundary conditions are handled (empty values, max fields).

#include "test_framework.hpp"
#include "common/protocol.hpp"

#include <vector>
#include <cstdint>

using namespace kv::proto;

// ─── Request round-trip ───────────────────────────────────────────────────

TEST(serialise_deserialise_set) {
    Request req;
    req.request_id = 42;
    req.op         = Op::SET;
    req.key        = "mykey";
    req.value      = "myvalue";

    auto payload = serialise_request(req);
    auto decoded = deserialise_request(payload);

    EXPECT_EQ(decoded.request_id, 42u);
    EXPECT_EQ(decoded.op,         Op::SET);
    EXPECT_EQ(decoded.key,        "mykey");
    EXPECT_EQ(decoded.value,      "myvalue");
}

TEST(serialise_deserialise_get) {
    Request req;
    req.request_id = 7;
    req.op         = Op::GET;
    req.key        = "somekey";

    auto payload = serialise_request(req);
    auto decoded = deserialise_request(payload);

    EXPECT_EQ(decoded.request_id, 7u);
    EXPECT_EQ(decoded.op,         Op::GET);
    EXPECT_EQ(decoded.key,        "somekey");
    EXPECT_EQ(decoded.value,      "");      // not present in GET
}

TEST(serialise_deserialise_delete) {
    Request req;
    req.request_id = 99;
    req.op         = Op::DELETE;
    req.key        = "del_key";

    auto payload = serialise_request(req);
    auto decoded = deserialise_request(payload);
    EXPECT_EQ(decoded.op,  Op::DELETE);
    EXPECT_EQ(decoded.key, "del_key");
}

TEST(serialise_deserialise_exists) {
    Request req;
    req.request_id = 1;
    req.op         = Op::EXISTS;
    req.key        = "some_key";

    auto payload = serialise_request(req);
    auto decoded = deserialise_request(payload);
    EXPECT_EQ(decoded.op,  Op::EXISTS);
}

// ─── Response round-trip ──────────────────────────────────────────────────

TEST(serialise_deserialise_response_ok) {
    Response resp;
    resp.request_id = 42;
    resp.status     = Status::OK;
    resp.value      = "myvalue";

    auto payload = serialise_response(resp);
    auto decoded = deserialise_response(payload);

    EXPECT_EQ(decoded.request_id, 42u);
    EXPECT_EQ(decoded.status,     Status::OK);
    EXPECT_EQ(decoded.value,      "myvalue");
}

TEST(serialise_deserialise_response_not_found) {
    Response resp;
    resp.request_id = 5;
    resp.status     = Status::NOT_FOUND;

    auto payload = serialise_response(resp);
    auto decoded = deserialise_response(payload);

    EXPECT_EQ(decoded.status, Status::NOT_FOUND);
    EXPECT_EQ(decoded.value,  "");
}

TEST(serialise_deserialise_response_not_leader) {
    Response resp;
    resp.request_id  = 3;
    resp.status      = Status::NOT_LEADER;
    resp.leader_hint = "127.0.0.1:9002";

    auto payload = serialise_response(resp);
    auto decoded = deserialise_response(payload);

    EXPECT_EQ(decoded.status, Status::NOT_LEADER);
    EXPECT_TRUE(decoded.leader_hint.has_value());
    EXPECT_EQ(*decoded.leader_hint, "127.0.0.1:9002");
}

// ─── Frame building ───────────────────────────────────────────────────────

TEST(frame_magic_bytes) {
    std::vector<uint8_t> payload{1, 2, 3};
    auto frame = build_frame(payload);

    // Frame[0..1] = magic 0x4B, 0x56
    EXPECT_EQ(frame.size(), 6u + 3u);
    EXPECT_EQ(frame[0], 0x4Bu);
    EXPECT_EQ(frame[1], 0x56u);
}

TEST(frame_length_big_endian) {
    std::vector<uint8_t> payload(256, 0xAB);
    auto frame = build_frame(payload);

    // Length is at bytes [2..5], big-endian uint32
    uint32_t len = (static_cast<uint32_t>(frame[2]) << 24)
                 | (static_cast<uint32_t>(frame[3]) << 16)
                 | (static_cast<uint32_t>(frame[4]) <<  8)
                 |  static_cast<uint32_t>(frame[5]);
    EXPECT_EQ(len, 256u);
}

TEST(frame_payload_exceeds_max) {
    // build_frame should throw if payload > 1 MiB
    std::vector<uint8_t> huge(MAX_PAYLOAD + 1, 0);
    EXPECT_THROWS(build_frame(huge));
}

// ─── Malformed payloads ───────────────────────────────────────────────────

TEST(deserialise_request_too_few_fields) {
    // Only 2 lines — need at least 3
    std::vector<uint8_t> bad{'1', '\n', 'G', 'E', 'T', '\n'};
    EXPECT_THROWS(deserialise_request(bad));
}

TEST(deserialise_request_set_missing_value) {
    // SET needs 4 lines (id, op, key, value) — only 3 here
    std::vector<uint8_t> bad{};
    std::string s = "1\nSET\nkey\n";   // value line missing
    // Actually the 4th line IS present (empty after last \n).
    // Test with completely missing 4th line:
    s = "1\nSET\nkey";  // no trailing \n → value field absent
    bad = {s.begin(), s.end()};
    EXPECT_THROWS(deserialise_request(bad));
}

TEST(deserialise_request_unknown_op) {
    std::string s = "1\nUPSERT\nkey\n";
    std::vector<uint8_t> bad{s.begin(), s.end()};
    EXPECT_THROWS(deserialise_request(bad));
}

// ─── Op and Status round-trips ────────────────────────────────────────────

TEST(op_string_roundtrip) {
    for (auto op : {Op::SET, Op::GET, Op::DELETE, Op::EXISTS}) {
        EXPECT_EQ(str_to_op(op_to_str(op)), op);
    }
}

TEST(status_string_roundtrip) {
    for (auto s : {Status::OK, Status::NOT_FOUND, Status::ERROR, Status::NOT_LEADER}) {
        EXPECT_EQ(str_to_status(status_to_str(s)), s);
    }
}

int main() {
    return test::run_all_tests();
}
