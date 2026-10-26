// include/common/protocol.hpp
//
// ════════════════════════════════════════════════════════════════════
//  KV-Store Wire Protocol — Stage 2 definition
// ════════════════════════════════════════════════════════════════════
//
// TCP is a byte stream, not a message stream.
// A single call to recv() may return:
//   - fewer bytes than one message  (partial read)
//   - exactly one message
//   - more than one message         (coalesced reads)
//
// We therefore frame every message explicitly.
//
// ── Frame layout (all integers big-endian) ───────────────────────────
//
//   ┌────────────┬─────────────┬──────────────── ... ──┐
//   │  magic (2) │  length (4) │  payload  (length B)  │
//   └────────────┴─────────────┴──────────────── ... ──┘
//
//   magic   : 0xKV01  → 0x4B56 0x3031  ('K','V','0','1')
//             Lets us detect misaligned streams or wrong clients quickly.
//   length  : uint32_t, number of bytes in the payload that follows.
//             Max payload: MAX_MESSAGE_BYTES (1 MiB).  Larger → error.
//   payload : a serialised Request or Response (see below).
//
// ── Payload serialisation ─────────────────────────────────────────────
//
//   Fields are separated by a single newline '\n'.
//   Values that span multiple lines are NOT supported (keys and values
//   are treated as opaque bytes but must not contain '\n').
//
//   Request payload:
//     LINE 0: request_id  (uint64, decimal text)
//     LINE 1: operation   ("SET" | "GET" | "DELETE" | "EXISTS")
//     LINE 2: key         (non-empty, no newline)
//     LINE 3: value       (only present for SET; may be empty string)
//
//   Response payload:
//     LINE 0: request_id  (same uint64 as the request)
//     LINE 1: status      ("OK" | "NOT_FOUND" | "ERROR" | "NOT_LEADER")
//     LINE 2: value       (only present when status == OK and op == GET)
//     LINE 3: [leader_hint] (only present when status == NOT_LEADER)
//
// ── Why this design? ─────────────────────────────────────────────────
//
//   1. Magic prefix lets servers reject non-KV connections fast.
//   2. Length prefix lets readers know exactly how many bytes to buffer
//      before parsing — no scanning for delimiters inside the payload.
//   3. Newline-delimited fields inside the payload are easy to parse and
//      debug with standard Unix tools (nc, hexdump, etc.).
//   4. request_id ties async responses to requests and supports
//      deduplication in later stages.
//
// ── Constants ────────────────────────────────────────────────────────

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <optional>
#include <vector>
#include <stdexcept>

namespace kv::proto {

// Frame header constants
constexpr uint16_t MAGIC         = 0x4B56;   // 'KV'
constexpr uint8_t  VERSION       = 0x01;
constexpr uint32_t MAX_PAYLOAD   = 1u << 20; // 1 MiB
constexpr std::size_t HEADER_SIZE = 6;       // 2 (magic) + 4 (length)

// ─── Operation codes ─────────────────────────────────────────────────
enum class Op : uint8_t { SET = 1, GET, DELETE, EXISTS };

inline std::string op_to_str(Op op) {
    switch (op) {
        case Op::SET:    return "SET";
        case Op::GET:    return "GET";
        case Op::DELETE: return "DELETE";
        case Op::EXISTS: return "EXISTS";
    }
    throw std::invalid_argument("unknown Op");
}

inline Op str_to_op(std::string_view s) {
    if (s == "SET")    return Op::SET;
    if (s == "GET")    return Op::GET;
    if (s == "DELETE") return Op::DELETE;
    if (s == "EXISTS") return Op::EXISTS;
    throw std::invalid_argument(std::string{"unknown op: "} + std::string{s});
}

// ─── Status codes ────────────────────────────────────────────────────
enum class Status : uint8_t {
    OK         = 0,
    NOT_FOUND  = 1,
    ERROR      = 2,
    NOT_LEADER = 3,
};

inline std::string status_to_str(Status s) {
    switch (s) {
        case Status::OK:         return "OK";
        case Status::NOT_FOUND:  return "NOT_FOUND";
        case Status::ERROR:      return "ERROR";
        case Status::NOT_LEADER: return "NOT_LEADER";
    }
    throw std::invalid_argument("unknown Status");
}

inline Status str_to_status(std::string_view s) {
    if (s == "OK")         return Status::OK;
    if (s == "NOT_FOUND")  return Status::NOT_FOUND;
    if (s == "ERROR")      return Status::ERROR;
    if (s == "NOT_LEADER") return Status::NOT_LEADER;
    throw std::invalid_argument(std::string{"unknown status: "} + std::string{s});
}

// ─── Message structures ───────────────────────────────────────────────

struct Request {
    uint64_t    request_id{0};
    Op          op{Op::GET};
    std::string key;
    std::string value;          // only meaningful for SET
};

struct Response {
    uint64_t             request_id{0};
    Status               status{Status::OK};
    std::string          value;          // populated for GET OK
    std::optional<std::string> leader_hint; // populated for NOT_LEADER
};

// ─── Serialisation ────────────────────────────────────────────────────
//
// Serialise to a payload byte vector (without frame header).

inline std::vector<uint8_t> serialise_request(const Request& req) {
    std::string payload;
    payload += std::to_string(req.request_id) + '\n';
    payload += op_to_str(req.op) + '\n';
    payload += req.key + '\n';
    if (req.op == Op::SET) {
        payload += req.value + '\n';
    }
    return {payload.begin(), payload.end()};
}

inline std::vector<uint8_t> serialise_response(const Response& resp) {
    std::string payload;
    payload += std::to_string(resp.request_id) + '\n';
    payload += status_to_str(resp.status) + '\n';
    if (resp.status == Status::OK && !resp.value.empty()) {
        payload += resp.value + '\n';
    }
    if (resp.status == Status::NOT_LEADER && resp.leader_hint) {
        payload += *resp.leader_hint + '\n';
    }
    return {payload.begin(), payload.end()};
}

// ─── Frame building ───────────────────────────────────────────────────
//
// Prepend the 6-byte frame header (magic + length) to a payload.

inline std::vector<uint8_t> build_frame(const std::vector<uint8_t>& payload) {
    if (payload.size() > MAX_PAYLOAD) {
        throw std::runtime_error("payload exceeds MAX_PAYLOAD");
    }
    auto len = static_cast<uint32_t>(payload.size());

    std::vector<uint8_t> frame;
    frame.reserve(HEADER_SIZE + payload.size());

    // Magic: two bytes 0x4B, 0x56
    frame.push_back(static_cast<uint8_t>((MAGIC >> 8) & 0xFF));
    frame.push_back(static_cast<uint8_t>( MAGIC        & 0xFF));

    // Length: big-endian uint32
    frame.push_back(static_cast<uint8_t>((len >> 24) & 0xFF));
    frame.push_back(static_cast<uint8_t>((len >> 16) & 0xFF));
    frame.push_back(static_cast<uint8_t>((len >>  8) & 0xFF));
    frame.push_back(static_cast<uint8_t>( len        & 0xFF));

    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

// ─── Deserialisation helpers ──────────────────────────────────────────

// Split a payload into newline-delimited lines.
inline std::vector<std::string> split_lines(const std::vector<uint8_t>& payload) {
    std::vector<std::string> lines;
    std::string current;
    for (uint8_t b : payload) {
        if (b == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current += static_cast<char>(b);
        }
    }
    if (!current.empty()) lines.push_back(current);
    return lines;
}

inline Request deserialise_request(const std::vector<uint8_t>& payload) {
    auto lines = split_lines(payload);
    if (lines.size() < 3) {
        throw std::runtime_error("request payload has too few fields");
    }
    Request req;
    req.request_id = std::stoull(lines[0]);
    req.op         = str_to_op(lines[1]);
    req.key        = lines[2];
    if (req.op == Op::SET) {
        if (lines.size() < 4) {
            throw std::runtime_error("SET request missing value field");
        }
        req.value = lines[3];
    }
    return req;
}

inline Response deserialise_response(const std::vector<uint8_t>& payload) {
    auto lines = split_lines(payload);
    if (lines.size() < 2) {
        throw std::runtime_error("response payload has too few fields");
    }
    Response resp;
    resp.request_id = std::stoull(lines[0]);
    resp.status     = str_to_status(lines[1]);
    if (resp.status == Status::OK && lines.size() >= 3) {
        resp.value = lines[2];
    }
    if (resp.status == Status::NOT_LEADER && lines.size() >= 3) {
        resp.leader_hint = lines[2];
    }
    return resp;
}

} // namespace kv::proto
