// include/network/frame_io.hpp
//
// Frame-level I/O built on top of socket_utils.
//
// A "frame" = 6-byte header (magic + length) + payload bytes.
// See include/common/protocol.hpp for the full wire format description.
//
// These functions are stateless helpers; they operate on a single file
// descriptor and buffer.  The TcpServer and the kv-client both use them.

#pragma once

#include "network/socket_utils.hpp"
#include "common/protocol.hpp"

#include <vector>
#include <cstdint>
#include <stdexcept>

namespace kv::net {

// ─── read_frame ───────────────────────────────────────────────────────────
//
// Reads one complete frame from `fd`.
// Returns the payload bytes (header is consumed/validated here).
//
// Steps:
//   1. Read 6-byte header.
//   2. Validate magic bytes → detect wrong client / stream misalignment.
//   3. Read `length` payload bytes.
//   4. Return payload.
//
// Throws: PeerClosedError, SocketError, std::runtime_error.

inline std::vector<uint8_t> read_frame(int fd) {
    // 1. Read header
    uint8_t header[proto::HEADER_SIZE];
    recv_exact(fd, header, proto::HEADER_SIZE);

    // 2. Validate magic
    uint16_t magic = (static_cast<uint16_t>(header[0]) << 8) | header[1];
    if (magic != proto::MAGIC) {
        throw std::runtime_error("invalid frame magic — wrong client or stream misalignment");
    }

    // 3. Read length (big-endian uint32)
    uint32_t length = (static_cast<uint32_t>(header[2]) << 24)
                    | (static_cast<uint32_t>(header[3]) << 16)
                    | (static_cast<uint32_t>(header[4]) <<  8)
                    |  static_cast<uint32_t>(header[5]);

    if (length > proto::MAX_PAYLOAD) {
        throw std::runtime_error("frame length exceeds MAX_PAYLOAD — possible attack or bug");
    }

    // 4. Read payload
    std::vector<uint8_t> payload(length);
    if (length > 0) {
        recv_exact(fd, payload.data(), length);
    }
    return payload;
}

// ─── write_frame ──────────────────────────────────────────────────────────
//
// Serialises `payload` into a framed message and sends it over `fd`.

inline void write_frame(int fd, const std::vector<uint8_t>& payload) {
    auto frame = proto::build_frame(payload);
    send_exact(fd, frame.data(), frame.size());
}

// ─── Convenience wrappers ─────────────────────────────────────────────────

inline void send_request(int fd, const proto::Request& req) {
    write_frame(fd, proto::serialise_request(req));
}

inline proto::Request recv_request(int fd) {
    auto payload = read_frame(fd);
    return proto::deserialise_request(payload);
}

inline void send_response(int fd, const proto::Response& resp) {
    write_frame(fd, proto::serialise_response(resp));
}

inline proto::Response recv_response(int fd) {
    auto payload = read_frame(fd);
    return proto::deserialise_response(payload);
}

} // namespace kv::net
