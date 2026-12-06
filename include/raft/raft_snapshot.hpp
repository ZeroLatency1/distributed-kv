// include/raft/raft_snapshot.hpp
//
// Stage 12: Raft Snapshot & Log Compaction Persistence

#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

namespace kv::raft {

struct SnapshotData {
    uint64_t last_included_index{0};
    uint64_t last_included_term{0};
    std::vector<std::pair<std::string, std::string>> entries;
};

class RaftSnapshotPersistence {
public:
    static constexpr uint32_t MAGIC   = 0x52534E50; // "RSNP"
    static constexpr uint32_t VERSION = 1;

    explicit RaftSnapshotPersistence(std::filesystem::path dir)
        : dir_(std::move(dir)),
          enabled_(!dir_.empty()),
          snap_file_(dir_ / "raft_snapshot.bin"),
          tmp_file_(dir_ / "raft_snapshot.tmp") {
        if (enabled_) {
            std::filesystem::create_directories(dir_);
        }
    }

    [[nodiscard]] bool is_enabled() const noexcept { return enabled_; }

    bool save(const SnapshotData& snap) {
        if (!enabled_) return true;

        {
            std::ofstream out(tmp_file_, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) return false;

            write_pod(out, MAGIC);
            write_pod(out, VERSION);
            write_pod(out, snap.last_included_index);
            write_pod(out, snap.last_included_term);

            uint64_t count = static_cast<uint64_t>(snap.entries.size());
            write_pod(out, count);

            for (const auto& [k, v] : snap.entries) {
                uint32_t klen = static_cast<uint32_t>(k.size());
                uint32_t vlen = static_cast<uint32_t>(v.size());
                write_pod(out, klen);
                if (klen > 0) out.write(k.data(), klen);
                write_pod(out, vlen);
                if (vlen > 0) out.write(v.data(), vlen);
            }
            out.flush();
            if (!out.good()) return false;
        }

        int fd = ::open(tmp_file_.c_str(), O_RDONLY);
        if (fd >= 0) {
            ::fsync(fd);
            ::close(fd);
        }

        std::error_code ec;
        std::filesystem::rename(tmp_file_, snap_file_, ec);
        if (ec) return false;

        int dir_fd = ::open(dir_.c_str(), O_RDONLY | O_DIRECTORY);
        if (dir_fd >= 0) {
            ::fsync(dir_fd);
            ::close(dir_fd);
        }

        return true;
    }

    bool load(SnapshotData& out_snap) {
        if (!enabled_) return true;

        std::error_code ec;
        if (!std::filesystem::exists(snap_file_, ec)) {
            out_snap = SnapshotData{};
            return true;
        }

        std::ifstream in(snap_file_, std::ios::binary);
        if (!in.is_open()) return false;

        uint32_t magic = 0, version = 0;
        if (!read_pod(in, magic) || magic != MAGIC) return false;
        if (!read_pod(in, version) || version != VERSION) return false;

        SnapshotData snap;
        uint64_t count = 0;
        if (!read_pod(in, snap.last_included_index)) return false;
        if (!read_pod(in, snap.last_included_term)) return false;
        if (!read_pod(in, count)) return false;

        snap.entries.reserve(static_cast<size_t>(count));
        for (uint64_t i = 0; i < count; ++i) {
            uint32_t klen = 0, vlen = 0;
            if (!read_pod(in, klen)) return false;
            std::string k(klen, '\0');
            if (klen > 0 && !in.read(k.data(), klen)) return false;

            if (!read_pod(in, vlen)) return false;
            std::string v(vlen, '\0');
            if (vlen > 0 && !in.read(v.data(), vlen)) return false;

            snap.entries.emplace_back(std::move(k), std::move(v));
        }

        out_snap = std::move(snap);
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
    std::filesystem::path snap_file_;
    std::filesystem::path tmp_file_;
};

} // namespace kv::raft
