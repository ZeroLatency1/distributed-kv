// include/raft/raft_types.hpp
//
// Stage 9: Raft Consensus Core Types & Timing Parameters

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <chrono>

namespace kv::raft {

enum class Role : uint8_t {
    FOLLOWER  = 0,
    CANDIDATE = 1,
    LEADER    = 2
};

inline std::string_view role_to_string(Role r) noexcept {
    switch (r) {
        case Role::FOLLOWER:  return "FOLLOWER";
        case Role::CANDIDATE: return "CANDIDATE";
        case Role::LEADER:    return "LEADER";
        default:              return "UNKNOWN";
    }
}

// Timing parameters (calibrated for low-latency local cluster)
constexpr std::chrono::milliseconds HEARTBEAT_INTERVAL{50};
constexpr std::chrono::milliseconds ELECTION_TIMEOUT_MIN{150};
constexpr std::chrono::milliseconds ELECTION_TIMEOUT_MAX{300};
constexpr std::chrono::milliseconds RPC_TIMEOUT{100};

// Client proposal outcome
enum class ProposeStatus : uint8_t {
    SUCCESS             = 0,
    NOT_LEADER          = 1,
    TIMEOUT             = 2,
    SHUTTING_DOWN       = 3,
    LEADER_TRANSITIONED = 4
};

struct ProposeResult {
    ProposeStatus status{ProposeStatus::NOT_LEADER};
    uint32_t      leader_id{0};       // Hint for client redirection
    uint64_t      log_index{0};
    uint64_t      term{0};
    std::string   response_value;
};

} // namespace kv::raft
