// include/storage/wal.hpp
//
// Write-Ahead Log (WAL)
//
// ════════════════════════════════════════════════════════════
// PURPOSE
// ════════════════════════════════════════════════════════════
//
// The WAL gives the server crash recovery.
//
// Without WAL: crash → all in-memory state is lost.
// With WAL:    crash → replay WAL file on restart → reconstruct state.
//
// The fundamental WAL contract:
//   A state transition is only considered durable AFTER its WAL record
//   has been flushed to persistent storage (fsync).
//   The in-memory state machine is only updated AFTER this point.
//
// This ordering guarantees:
//   - If we crash before fsync  → record never reached disk → replay
//     will not apply the write → consistent (write is lost, but atomically)
//   - If we crash after fsync but before in-memory apply → on restart,
//     replay re-applies the record → consistent
//   - If we crash after both → on restart, replay re-applies (idempotent
//     for SET; DELETE of already-absent key is harmless) → consistent
//
// ════════════════════════════════════════════════════════════
// RECORD FORMAT
// ════════════════════════════════════════════════════════════
//
//   All multi-byte integers are big-endian.
//
//   Offset  Width  Field
//   ──────────────────────────────────────────────────────────
//   0       4      magic    = 0x57414C01  ("WAL\x01")
//   4       8      lsn      = log sequence number (uint64)
//   12      1      type     = 0x01 (SET) | 0x02 (DELETE)
//   13      4      key_len  = length of key in bytes (uint32)
//   17      key_len key
//   17+k    4      val_len  = length of value in bytes (uint32)
//                            (always 0 for DELETE records)
//   21+k    val_len value
//   21+k+v  4      crc32    = CRC32 over bytes [0 .. 21+k+v-1]
//
// Total minimum record size: 4+8+1+4+4+4 = 25 bytes + key + value
//
// ════════════════════════════════════════════════════════════
// CRASH RECOVERY
// ════════════════════════════════════════════════════════════
//
// On restart, WAL::recover() reads records until it encounters:
//   1. A record with bad magic       → stop (truncated/corrupted)
//   2. A record with bad CRC32       → stop (partial write at crash boundary)
//   3. Unexpected EOF mid-record     → stop (partial write)
//   4. End of file                   → normal termination
//
// The last record in a WAL file may be partially written if the process
// crashed between write() and fsync(), or mid-write().  We detect this
// via the CRC32 and simply stop at the first bad record — all records
// before it are valid.
//
// ════════════════════════════════════════════════════════════
// KNOWN LIMITATIONS (intentional for Stage 4)
// ════════════════════════════════════════════════════════════
//
// 1. No log compaction: the WAL grows unboundedly.
//    → Stage 19 (snapshots) will add compaction.
// 2. No WAL segmentation: one file for the entire log.
//    → Fine for Stage 4; segments are a production concern.
// 3. fsync per write: high durability, low throughput.
//    → Stage 25 (performance) will explore group commit / batching.
// 4. The WAL is written sequentially but read back entirely on recovery.
//    → Acceptable for Stage 4; production WALs stream from a checkpoint.

#pragma once

#include "common/logger.hpp"
#include "common/crc32.hpp"

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <functional>
#include <filesystem>
#include <mutex>

#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

namespace kv {

// ─── Record types ─────────────────────────────────────────────────────────

enum class WalRecordType : uint8_t {
    SET    = 0x01,
    DELETE = 0x02,
};

// ─── Decoded WAL record ───────────────────────────────────────────────────

struct WalRecord {
    uint64_t       lsn{0};
    WalRecordType  type{WalRecordType::SET};
    std::string    key;
    std::string    value;   // empty for DELETE
};

// ─── WAL class ────────────────────────────────────────────────────────────

class WriteAheadLog {
public:
    static constexpr uint32_t MAGIC   = 0x57414C01u; // "WAL\x01"
    static constexpr std::size_t HEADER_FIXED =
        4   // magic
      + 8   // lsn
      + 1   // type
      + 4   // key_len
      + 4   // val_len
      + 4;  // crc32
    // Total fixed overhead = 25 bytes per record (excluding key + value)

    // ── Constructor ────────────────────────────────────────────────────────
    //
    // Opens (or creates) the WAL file at `path`.
    // Does NOT perform recovery — call recover() explicitly.

    explicit WriteAheadLog(std::string path)
        : path_{std::move(path)}, log_{"wal"}
    {
        // Open in append+read mode so writes always go to the end.
        // O_SYNC is NOT used here — we do explicit fsync() per record,
        // which gives us control over when we pay the sync cost.
        fd_ = ::open(path_.c_str(),
                     O_RDWR | O_CREAT | O_APPEND,
                     0644);
        if (fd_ < 0) {
            throw std::runtime_error("WAL: open() failed for " + path_
                                     + ": " + std::strerror(errno));
        }
        log_.info("opened WAL file: {}", path_);
    }

    ~WriteAheadLog() {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    WriteAheadLog(const WriteAheadLog&)            = delete;
    WriteAheadLog& operator=(const WriteAheadLog&) = delete;

    // ── append_set ─────────────────────────────────────────────────────────
    //
    // Appends a SET record and fsyncs.
    // Returns the LSN assigned to this record.
    // Throws on I/O error.

    uint64_t append_set(std::string_view key, std::string_view value) {
        std::lock_guard lk{wal_mu_};
        uint64_t lsn = next_lsn_++;
        write_record(lsn, WalRecordType::SET, key, value);
        log_.debug("WAL SET lsn={} key={}", lsn, key);
        return lsn;
    }

    // ── append_delete ──────────────────────────────────────────────────────
    //
    // Appends a DELETE record and fsyncs.

    uint64_t append_delete(std::string_view key) {
        std::lock_guard lk{wal_mu_};
        uint64_t lsn = next_lsn_++;
        write_record(lsn, WalRecordType::DELETE, key, "");
        log_.debug("WAL DELETE lsn={} key={}", lsn, key);
        return lsn;
    }

    // ── recover ────────────────────────────────────────────────────────────
    //
    // Reads all valid records from the WAL and calls `apply` for each.
    // Stops at the first bad/partial record (expected after a crash).
    //
    // Usage:
    //   wal.recover([&](const WalRecord& r) {
    //       if (r.type == WalRecordType::SET)    store.set(r.key, r.value);
    //       if (r.type == WalRecordType::DELETE)  store.del(r.key);
    //       max_lsn = max(max_lsn, r.lsn);
    //   });
    //   next_lsn_ = max_lsn + 1;  // resume from after last applied LSN
    //
    // Returns: number of records successfully recovered.

    std::size_t recover(std::function<void(const WalRecord&)> apply) {
        std::lock_guard lk{wal_mu_};
        log_.info("WAL recovery starting from file: {}", path_);

        // Seek to beginning for reading
        if (::lseek(fd_, 0, SEEK_SET) < 0) {
            throw std::runtime_error("WAL: lseek failed: " + std::string{std::strerror(errno)});
        }

        std::size_t count = 0;
        uint64_t    max_lsn = 0;
        off_t       valid_offset = 0;

        while (true) {
            off_t current_offset = ::lseek(fd_, 0, SEEK_CUR);

            // ── Attempt to read one complete record ────────────────────────
            auto result = read_record();

            if (result == ReadResult::EOF_CLEAN) {
                // Normal end of file — all records processed cleanly
                valid_offset = current_offset;
                break;
            }
            if (result == ReadResult::PARTIAL || result == ReadResult::BAD_CRC
                || result == ReadResult::BAD_MAGIC) {
                // Partial write at crash boundary — truncate corrupted/incomplete tail.
                // This is expected and safe: any uncommitted torn write is discarded.
                log_.warn("WAL recovery: stopping at partial/corrupt record at offset {}, successfully recovered {} records",
                          current_offset, count);
                if (::ftruncate(fd_, valid_offset) < 0) {
                    throw std::runtime_error("WAL: ftruncate failed during recovery: " + std::string{std::strerror(errno)});
                }
                if (::lseek(fd_, valid_offset, SEEK_SET) < 0) {
                    throw std::runtime_error("WAL: lseek to valid_offset failed: " + std::string{std::strerror(errno)});
                }
                ::fdatasync(fd_);
                break;
            }

            // result == ReadResult::OK
            apply(current_record_);
            max_lsn = std::max(max_lsn, current_record_.lsn);
            valid_offset = ::lseek(fd_, 0, SEEK_CUR);
            ++count;
        }

        // Resume LSN counter from where we left off
        next_lsn_ = (count > 0) ? max_lsn + 1 : 0;
        log_.info("WAL recovery complete: {} records, next_lsn={}, valid_size={} bytes",
                  count, next_lsn_, valid_offset);
        return count;
    }

    uint64_t next_lsn() const {
        std::lock_guard lk{wal_mu_};
        return next_lsn_;
    }

    // ── file_size ──────────────────────────────────────────────────────────
    // Useful for metrics / logging

    off_t file_size() const {
        std::lock_guard lk{wal_mu_};
        struct stat st{};
        if (::fstat(fd_, &st) < 0) return -1;
        return st.st_size;
    }

private:
    std::string path_;
    int         fd_{-1};
    uint64_t    next_lsn_{0};
    Logger      log_;
    mutable std::mutex wal_mu_;

    // Buffer used during record reading (avoids per-call allocation)
    WalRecord current_record_;

    // ── write_record ───────────────────────────────────────────────────────
    //
    // Serialises and writes one record, then calls fsync().
    // This is the hot path for every mutation.
    //
    // WHY FSYNC?
    //   write() copies bytes from the application buffer to the kernel's
    //   page cache.  The kernel may hold these in memory for seconds before
    //   writing them to persistent storage (disk/SSD).
    //   If the machine loses power before the kernel flushes, the data is
    //   lost even though write() returned success.
    //   fsync() blocks until the kernel guarantees the data is on persistent
    //   storage (via the storage device's write cache flush or equivalent).
    //
    // WHY IS FSYNC EXPENSIVE?
    //   It forces a round-trip to the storage device (~100 µs for NVMe SSD,
    //   ~5 ms for spinning disk).  This caps us at ~10,000 ops/sec per fsync
    //   on NVMe, ~200 ops/sec on HDD.
    //   Production systems use group commit (batch multiple records, one fsync)
    //   to amortize this cost.

    void write_record(uint64_t lsn, WalRecordType type,
                      std::string_view key, std::string_view value)
    {
        // Build the record byte-by-byte into a vector
        std::vector<uint8_t> buf;
        buf.reserve(HEADER_FIXED + key.size() + value.size());

        auto key_len = static_cast<uint32_t>(key.size());
        auto val_len = static_cast<uint32_t>(value.size());

        // 1. Magic (4 bytes)
        push_u32(buf, MAGIC);

        // 2. LSN (8 bytes)
        push_u64(buf, lsn);

        // 3. Type (1 byte)
        buf.push_back(static_cast<uint8_t>(type));

        // 4. key_len (4 bytes)
        push_u32(buf, key_len);

        // 5. key
        buf.insert(buf.end(),
                   reinterpret_cast<const uint8_t*>(key.data()),
                   reinterpret_cast<const uint8_t*>(key.data()) + key.size());

        // 6. val_len (4 bytes)
        push_u32(buf, val_len);

        // 7. value
        buf.insert(buf.end(),
                   reinterpret_cast<const uint8_t*>(value.data()),
                   reinterpret_cast<const uint8_t*>(value.data()) + value.size());

        // 8. CRC32 over everything so far (4 bytes)
        uint32_t crc = crc32_compute(buf.data(), buf.size());
        push_u32(buf, crc);

        // Write the complete record atomically (single write call)
        write_all(buf.data(), buf.size());

        // Force to persistent storage BEFORE returning to the caller.
        // The caller will update in-memory state only after this returns.
        if (::fdatasync(fd_) < 0) {
            throw std::runtime_error("WAL: fdatasync() failed: "
                                     + std::string{std::strerror(errno)});
        }
        // Note: fdatasync() is used instead of fsync().
        // fdatasync() syncs data but not metadata (atime, mtime etc.)
        // which is slightly faster while still guaranteeing data durability.
    }

    // ── write_all ─────────────────────────────────────────────────────────
    // Loops until all bytes are written (handles EINTR + partial write).

    void write_all(const uint8_t* buf, std::size_t n) {
        std::size_t written = 0;
        while (written < n) {
            ssize_t ret = ::write(fd_, buf + written, n - written);
            if (ret < 0) {
                if (errno == EINTR) continue;
                throw std::runtime_error("WAL: write() failed: "
                                         + std::string{std::strerror(errno)});
            }
            written += static_cast<std::size_t>(ret);
        }
    }

    // ── Record reading state machine ───────────────────────────────────────

    enum class ReadResult { OK, EOF_CLEAN, PARTIAL, BAD_MAGIC, BAD_CRC };

    ReadResult read_record() {
        // ── 1. Read magic (4 bytes) ────────────────────────────────────────
        uint8_t hdr[4];
        auto r = read_exact_or_eof(hdr, 4);
        if (r == ReadEof::CLEAN_EOF) return ReadResult::EOF_CLEAN;
        if (r == ReadEof::PARTIAL)   return ReadResult::PARTIAL;

        uint32_t magic = read_u32(hdr);
        if (magic != MAGIC) {
            log_.warn("WAL: bad magic 0x{:08X} (expected 0x{:08X})", magic, MAGIC);
            return ReadResult::BAD_MAGIC;
        }

        // ── 2. Read LSN (8 bytes) ──────────────────────────────────────────
        uint8_t lsn_buf[8];
        if (read_exact_or_eof(lsn_buf, 8) != ReadEof::OK) return ReadResult::PARTIAL;
        uint64_t lsn = read_u64(lsn_buf);

        // ── 3. Read type (1 byte) ──────────────────────────────────────────
        uint8_t type_byte;
        if (read_exact_or_eof(&type_byte, 1) != ReadEof::OK) return ReadResult::PARTIAL;

        // ── 4. Read key_len (4 bytes) ─────────────────────────────────────
        uint8_t kl_buf[4];
        if (read_exact_or_eof(kl_buf, 4) != ReadEof::OK) return ReadResult::PARTIAL;
        uint32_t key_len = read_u32(kl_buf);

        // Sanity limit: keys should not be enormous
        if (key_len > 65536) {
            log_.warn("WAL: implausible key_len={}", key_len);
            return ReadResult::BAD_MAGIC; // treat as corrupt
        }

        // ── 5. Read key ────────────────────────────────────────────────────
        std::string key(key_len, '\0');
        if (key_len > 0) {
            if (read_exact_or_eof(reinterpret_cast<uint8_t*>(key.data()), key_len)
                != ReadEof::OK) return ReadResult::PARTIAL;
        }

        // ── 6. Read val_len (4 bytes) ─────────────────────────────────────
        uint8_t vl_buf[4];
        if (read_exact_or_eof(vl_buf, 4) != ReadEof::OK) return ReadResult::PARTIAL;
        uint32_t val_len = read_u32(vl_buf);

        if (val_len > (1u << 20)) {
            log_.warn("WAL: implausible val_len={}", val_len);
            return ReadResult::BAD_MAGIC;
        }

        // ── 7. Read value ──────────────────────────────────────────────────
        std::string value(val_len, '\0');
        if (val_len > 0) {
            if (read_exact_or_eof(reinterpret_cast<uint8_t*>(value.data()), val_len)
                != ReadEof::OK) return ReadResult::PARTIAL;
        }

        // ── 8. Read stored CRC32 ──────────────────────────────────────────
        uint8_t crc_buf[4];
        if (read_exact_or_eof(crc_buf, 4) != ReadEof::OK) return ReadResult::PARTIAL;
        uint32_t stored_crc = read_u32(crc_buf);

        // ── 9. Verify CRC32 ────────────────────────────────────────────────
        // Reconstruct the bytes that the CRC was computed over.
        // This duplicates the serialisation logic from write_record.
        std::vector<uint8_t> check;
        check.reserve(HEADER_FIXED - 4 + key.size() + value.size());
        push_u32(check, MAGIC);
        push_u64(check, lsn);
        check.push_back(type_byte);
        push_u32(check, key_len);
        check.insert(check.end(), key.begin(), key.end());
        push_u32(check, val_len);
        check.insert(check.end(), value.begin(), value.end());

        uint32_t computed_crc = crc32_compute(check.data(), check.size());
        if (computed_crc != stored_crc) {
            log_.warn("WAL: CRC mismatch at lsn={}: stored=0x{:08X} computed=0x{:08X}",
                      lsn, stored_crc, computed_crc);
            return ReadResult::BAD_CRC;
        }

        // ── 10. Record is valid ────────────────────────────────────────────
        current_record_.lsn   = lsn;
        current_record_.type  = static_cast<WalRecordType>(type_byte);
        current_record_.key   = std::move(key);
        current_record_.value = std::move(value);
        return ReadResult::OK;
    }

    // ── Low-level read helper ──────────────────────────────────────────────

    enum class ReadEof { OK, CLEAN_EOF, PARTIAL };

    ReadEof read_exact_or_eof(uint8_t* buf, std::size_t n) {
        std::size_t total = 0;
        while (total < n) {
            ssize_t got = ::read(fd_, buf + total, n - total);
            if (got == 0) {
                // EOF reached
                return (total == 0) ? ReadEof::CLEAN_EOF : ReadEof::PARTIAL;
            }
            if (got < 0) {
                if (errno == EINTR) continue;
                throw std::runtime_error("WAL: read() failed: "
                                         + std::string{std::strerror(errno)});
            }
            total += static_cast<std::size_t>(got);
        }
        return ReadEof::OK;
    }

    // ── Big-endian integer helpers ─────────────────────────────────────────

    static void push_u32(std::vector<uint8_t>& v, uint32_t x) {
        v.push_back(static_cast<uint8_t>((x >> 24) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 16) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >>  8) & 0xFF));
        v.push_back(static_cast<uint8_t>( x        & 0xFF));
    }

    static void push_u64(std::vector<uint8_t>& v, uint64_t x) {
        v.push_back(static_cast<uint8_t>((x >> 56) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 48) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 40) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 32) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 24) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 16) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >>  8) & 0xFF));
        v.push_back(static_cast<uint8_t>( x        & 0xFF));
    }

    static uint32_t read_u32(const uint8_t* p) {
        return (static_cast<uint32_t>(p[0]) << 24)
             | (static_cast<uint32_t>(p[1]) << 16)
             | (static_cast<uint32_t>(p[2]) <<  8)
             |  static_cast<uint32_t>(p[3]);
    }

    static uint64_t read_u64(const uint8_t* p) {
        return (static_cast<uint64_t>(p[0]) << 56)
             | (static_cast<uint64_t>(p[1]) << 48)
             | (static_cast<uint64_t>(p[2]) << 40)
             | (static_cast<uint64_t>(p[3]) << 32)
             | (static_cast<uint64_t>(p[4]) << 24)
             | (static_cast<uint64_t>(p[5]) << 16)
             | (static_cast<uint64_t>(p[6]) <<  8)
             |  static_cast<uint64_t>(p[7]);
    }
};

} // namespace kv
