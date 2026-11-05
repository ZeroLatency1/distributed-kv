// include/rpc/rpc_message.hpp
//
// Stage 7: Node-to-Node RPC Message Types & Serialization
//
// Strictly decoupled from client protocol (common/protocol.hpp).
// Used for internal node-to-node consensus messages (Raft RequestVote, AppendEntries, InstallSnapshot).
//
// Framing Format:
//   magic (2B, 0x5250 'RP') | msg_len (4B, big-endian) | msg_type (1B) | payload (N bytes)

#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include <stdexcept>
#include <sstream>

namespace kv::rpc {

constexpr uint16_t RPC_MAGIC = 0x5250; // 'R','P'
constexpr uint32_t MAX_RPC_PAYLOAD = 16u * 1024u * 1024u; // 16 MiB (snapshots)

enum class MessageType : uint8_t {
    REQUEST_VOTE_REQ      = 1,
    REQUEST_VOTE_RESP     = 2,
    APPEND_ENTRIES_REQ    = 3,
    APPEND_ENTRIES_RESP   = 4,
    INSTALL_SNAPSHOT_REQ  = 5,
    INSTALL_SNAPSHOT_RESP = 6,
    HEARTBEAT_PING        = 7,
    HEARTBEAT_PONG        = 8
};

// ─── Raft Log Entry representation ──────────────────────────────────────────

struct LogEntry {
    uint64_t    term{0};
    uint64_t    index{0};
    std::string command; // serialized state machine transition, e.g. "SET:k:v"
};

// ─── RequestVote RPC ────────────────────────────────────────────────────────

struct RequestVoteArgs {
    uint64_t term{0};
    uint32_t candidate_id{0};
    uint64_t last_log_index{0};
    uint64_t last_log_term{0};
};

struct RequestVoteReply {
    uint64_t term{0};
    bool     vote_granted{false};
};

// ─── AppendEntries RPC ──────────────────────────────────────────────────────

struct AppendEntriesArgs {
    uint64_t             term{0};
    uint32_t             leader_id{0};
    uint64_t             prev_log_index{0};
    uint64_t             prev_log_term{0};
    std::vector<LogEntry> entries;
    uint64_t             leader_commit{0};
};

struct AppendEntriesReply {
    uint64_t term{0};
    bool     success{false};
    uint64_t match_index{0}; // For rapid log conflict resolution
};

// ─── InstallSnapshot RPC ────────────────────────────────────────────────────

struct InstallSnapshotArgs {
    uint64_t             term{0};
    uint32_t             leader_id{0};
    uint64_t             last_included_index{0};
    uint64_t             last_included_term{0};
    std::vector<uint8_t> data;
};

struct InstallSnapshotReply {
    uint64_t term{0};
};

// ─── Serialization Helpers ──────────────────────────────────────────────────

inline void serialize_u32(std::vector<uint8_t>& buf, uint32_t val) {
    buf.push_back(static_cast<uint8_t>((val >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >>  8) & 0xFF));
    buf.push_back(static_cast<uint8_t>( val        & 0xFF));
}

inline void serialize_u64(std::vector<uint8_t>& buf, uint64_t val) {
    for (int i = 7; i >= 0; --i) {
        buf.push_back(static_cast<uint8_t>((val >> (i * 8)) & 0xFF));
    }
}

inline void serialize_string(std::vector<uint8_t>& buf, const std::string& str) {
    serialize_u32(buf, static_cast<uint32_t>(str.size()));
    buf.insert(buf.end(), str.begin(), str.end());
}

inline uint32_t deserialize_u32(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 4 > end) throw std::runtime_error("RPC: unexpected EOF in u32");
    uint32_t val = (static_cast<uint32_t>(ptr[0]) << 24) |
                   (static_cast<uint32_t>(ptr[1]) << 16) |
                   (static_cast<uint32_t>(ptr[2]) <<  8) |
                    static_cast<uint32_t>(ptr[3]);
    ptr += 4;
    return val;
}

inline uint64_t deserialize_u64(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 8 > end) throw std::runtime_error("RPC: unexpected EOF in u64");
    uint64_t val = 0;
    for (int i = 0; i < 8; ++i) {
        val = (val << 8) | static_cast<uint64_t>(ptr[i]);
    }
    ptr += 8;
    return val;
}

inline std::string deserialize_string(const uint8_t*& ptr, const uint8_t* end) {
    uint32_t len = deserialize_u32(ptr, end);
    if (ptr + len > end) throw std::runtime_error("RPC: unexpected EOF in string");
    std::string str(reinterpret_cast<const char*>(ptr), len);
    ptr += len;
    return str;
}

// ─── Encode Functions ───────────────────────────────────────────────────────

inline std::vector<uint8_t> encode_request_vote_args(const RequestVoteArgs& a) {
    std::vector<uint8_t> b;
    serialize_u64(b, a.term);
    serialize_u32(b, a.candidate_id);
    serialize_u64(b, a.last_log_index);
    serialize_u64(b, a.last_log_term);
    return b;
}

inline RequestVoteArgs decode_request_vote_args(const uint8_t* data, size_t len) {
    const uint8_t* ptr = data;
    const uint8_t* end = data + len;
    RequestVoteArgs a;
    a.term = deserialize_u64(ptr, end);
    a.candidate_id = deserialize_u32(ptr, end);
    a.last_log_index = deserialize_u64(ptr, end);
    a.last_log_term = deserialize_u64(ptr, end);
    return a;
}

inline std::vector<uint8_t> encode_request_vote_reply(const RequestVoteReply& r) {
    std::vector<uint8_t> b;
    serialize_u64(b, r.term);
    b.push_back(r.vote_granted ? 1 : 0);
    return b;
}

inline RequestVoteReply decode_request_vote_reply(const uint8_t* data, size_t len) {
    const uint8_t* ptr = data;
    const uint8_t* end = data + len;
    RequestVoteReply r;
    r.term = deserialize_u64(ptr, end);
    if (ptr >= end) throw std::runtime_error("RPC: missing vote_granted byte");
    r.vote_granted = (*ptr++ != 0);
    return r;
}

inline std::vector<uint8_t> encode_append_entries_args(const AppendEntriesArgs& a) {
    std::vector<uint8_t> b;
    serialize_u64(b, a.term);
    serialize_u32(b, a.leader_id);
    serialize_u64(b, a.prev_log_index);
    serialize_u64(b, a.prev_log_term);
    serialize_u64(b, a.leader_commit);
    serialize_u32(b, static_cast<uint32_t>(a.entries.size()));
    for (const auto& e : a.entries) {
        serialize_u64(b, e.term);
        serialize_u64(b, e.index);
        serialize_string(b, e.command);
    }
    return b;
}

inline AppendEntriesArgs decode_append_entries_args(const uint8_t* data, size_t len) {
    const uint8_t* ptr = data;
    const uint8_t* end = data + len;
    AppendEntriesArgs a;
    a.term = deserialize_u64(ptr, end);
    a.leader_id = deserialize_u32(ptr, end);
    a.prev_log_index = deserialize_u64(ptr, end);
    a.prev_log_term = deserialize_u64(ptr, end);
    a.leader_commit = deserialize_u64(ptr, end);
    uint32_t count = deserialize_u32(ptr, end);
    a.entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        LogEntry e;
        e.term = deserialize_u64(ptr, end);
        e.index = deserialize_u64(ptr, end);
        e.command = deserialize_string(ptr, end);
        a.entries.push_back(std::move(e));
    }
    return a;
}

inline std::vector<uint8_t> encode_append_entries_reply(const AppendEntriesReply& r) {
    std::vector<uint8_t> b;
    serialize_u64(b, r.term);
    b.push_back(r.success ? 1 : 0);
    serialize_u64(b, r.match_index);
    return b;
}

inline AppendEntriesReply decode_append_entries_reply(const uint8_t* data, size_t len) {
    const uint8_t* ptr = data;
    const uint8_t* end = data + len;
    AppendEntriesReply r;
    r.term = deserialize_u64(ptr, end);
    if (ptr >= end) throw std::runtime_error("RPC: missing success byte");
    r.success = (*ptr++ != 0);
    r.match_index = deserialize_u64(ptr, end);
    return r;
}

// ─── RPC Frame Wrapping ─────────────────────────────────────────────────────

inline std::vector<uint8_t> wrap_rpc_frame(MessageType type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> frame;
    frame.reserve(7 + payload.size());
    // Magic: 0x52, 0x50
    frame.push_back(static_cast<uint8_t>((RPC_MAGIC >> 8) & 0xFF));
    frame.push_back(static_cast<uint8_t>( RPC_MAGIC        & 0xFF));
    // Length: uint32 BE (payload + 1 byte for MessageType)
    uint32_t total_len = static_cast<uint32_t>(payload.size() + 1);
    serialize_u32(frame, total_len);
    // Message Type
    frame.push_back(static_cast<uint8_t>(type));
    // Payload
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

} // namespace kv::rpc
