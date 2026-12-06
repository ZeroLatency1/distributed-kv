// include/raft/raft_persistence.hpp
//
// Stage 10: Raft State Persistence
//
// Persists Raft's durable state (currentTerm, votedFor, log[]) to disk using
// atomic write-to-temp + fsync + rename + dir fsync so a crash mid-write
// never corrupts the previous valid state.

#pragma once

#include "rpc/rpc_message.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

namespace kv::raft {

class RaftPersistence {
public:
    static constexpr uint32_t MAGIC   = 0x52414654; // "RAFT"
    static constexpr uint32_t VERSION = 1;

    explicit RaftPersistence(std::filesystem::path dir)
        : dir_(std::move(dir)),
          enabled_(!dir_.empty()),
          state_file_(dir_ / "raft_state.bin"),
          tmp_file_(dir_ / "raft_state.tmp") {
        if (enabled_) {
            std::filesystem::create_directories(dir_);
        }
    }

    [[nodiscard]] bool is_enabled() const noexcept {
        return enabled_;
    }

    // Atomically persist currentTerm, votedFor, and the full log.
    bool save(uint64_t current_term,
              uint32_t voted_for,
              const std::vector<rpc::LogEntry>& entries) {
        if (!enabled_) return true;

        {
            std::ofstream out(tmp_file_, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) return false;

            write_pod(out, MAGIC);
            write_pod(out, VERSION);
            write_pod(out, current_term);
            write_pod(out, voted_for);

            uint64_t count = static_cast<uint64_t>(entries.size());
            write_pod(out, count);

            for (const auto& e : entries) {
                write_pod(out, e.term);
                write_pod(out, e.index);
                uint32_t cmd_len = static_cast<uint32_t>(e.command.size());
                write_pod(out, cmd_len);
                if (cmd_len > 0) {
                    out.write(e.command.data(), cmd_len);
                }
            }
            out.flush();
            if (!out.good()) return false;
        }

        // fsync temp file
        int fd = ::open(tmp_file_.c_str(), O_RDONLY);
        if (fd >= 0) {
            ::fsync(fd);
            ::close(fd);
        }

        // Atomic rename over state_file_
        std::error_code ec;
        std::filesystem::rename(tmp_file_, state_file_, ec);
        if (ec) return false;

        // fsync parent directory so the rename is durable
        int dir_fd = ::open(dir_.c_str(), O_RDONLY | O_DIRECTORY);
        if (dir_fd >= 0) {
            ::fsync(dir_fd);
            ::close(dir_fd);
        }

        return true;
    }

    // Load persisted state. Returns true if loaded or if no state file exists yet
    // (fresh node). Returns false only on format/IO error.
    bool load(uint64_t& out_term,
              uint32_t& out_voted_for,
              std::vector<rpc::LogEntry>& out_entries) {
        if (!enabled_) return true;

        std::error_code ec;
        if (!std::filesystem::exists(state_file_, ec)) {
            out_term = 0;
            out_voted_for = 0;
            out_entries.clear();
            return true;
        }

        std::ifstream in(state_file_, std::ios::binary);
        if (!in.is_open()) return false;

        uint32_t magic = 0;
        uint32_t version = 0;
        if (!read_pod(in, magic) || magic != MAGIC) return false;
        if (!read_pod(in, version) || version != VERSION) return false;

        uint64_t term = 0;
        uint32_t voted_for = 0;
        uint64_t count = 0;
        if (!read_pod(in, term)) return false;
        if (!read_pod(in, voted_for)) return false;
        if (!read_pod(in, count)) return false;

        std::vector<rpc::LogEntry> entries;
        entries.reserve(static_cast<size_t>(count));
        for (uint64_t i = 0; i < count; ++i) {
            rpc::LogEntry e;
            uint32_t cmd_len = 0;
            if (!read_pod(in, e.term)) return false;
            if (!read_pod(in, e.index)) return false;
            if (!read_pod(in, cmd_len)) return false;
            if (cmd_len > 0) {
                e.command.resize(cmd_len);
                if (!in.read(e.command.data(), cmd_len)) return false;
            }
            entries.push_back(std::move(e));
        }

        out_term = term;
        out_voted_for = voted_for;
        out_entries = std::move(entries);
        return true;
    }

private:
    template <typename T>
    static void write_pod(std::ostream& os, const T& val) {
        os.write(reinterpret_cast<const char*>(&val), sizeof(T));
    }

    template <typename T>
    static bool read_pod(std::istream& is, T& val) {
        return static_cast<bool>(is.read(reinterpret_cast<char*>(&val), sizeof(T)));
    }

    std::filesystem::path dir_;
    bool enabled_{false};
    std::filesystem::path state_file_;
    std::filesystem::path tmp_file_;
};

} // namespace kv::raft
