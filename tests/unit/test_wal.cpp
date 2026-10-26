// tests/unit/test_wal.cpp
//
// Comprehensive unit tests for WriteAheadLog (WAL).
// Tests cover:
//   - Normal append and replay
//   - In-memory state reconstruction
//   - Handling torn / incomplete records at EOF
//   - Handling corrupt CRC / bit-flips
//   - Handling bad magic bytes
//   - Truncation of torn tail upon recovery and resumption of appends

#include "test_framework.hpp"
#include "storage/wal.hpp"
#include "state_machine/kv_store.hpp"

#include <filesystem>
#include <fstream>
#include <vector>
#include <string>

using namespace kv;

namespace fs = std::filesystem;

static const std::string TEST_DIR = "/tmp/wal_test_" + std::to_string(getpid());

struct WalDirCleanup {
    WalDirCleanup() {
        fs::remove_all(TEST_DIR);
        fs::create_directories(TEST_DIR);
    }
    ~WalDirCleanup() {
        fs::remove_all(TEST_DIR);
    }
};

// ─── Basic append and replay ──────────────────────────────────────────────

TEST(wal_append_and_recover_clean) {
    WalDirCleanup cleanup;
    std::string wal_path = TEST_DIR + "/clean.wal";

    {
        WriteAheadLog wal(wal_path);
        EXPECT_EQ(wal.next_lsn(), 0u);
        wal.append_set("k1", "v1");
        wal.append_set("k2", "v2");
        wal.append_delete("k1");
        wal.append_set("k3", "v3");
        EXPECT_EQ(wal.next_lsn(), 4u);
    }

    // Reopen and replay
    {
        WriteAheadLog wal(wal_path);
        KVStore store;
        std::size_t count = wal.recover([&](const WalRecord& r) {
            if (r.type == WalRecordType::SET) store.set(r.key, r.value);
            if (r.type == WalRecordType::DELETE) store.del(r.key);
        });

        EXPECT_EQ(count, 4u);
        EXPECT_EQ(wal.next_lsn(), 4u);
        EXPECT_FALSE(store.exists("k1"));
        EXPECT_EQ(*store.get("k2"), "v2");
        EXPECT_EQ(*store.get("k3"), "v3");
    }
}

// ─── Crash & recovery simulation ──────────────────────────────────────────

TEST(wal_crash_recovery_state_reconstruction) {
    WalDirCleanup cleanup;
    std::string wal_path = TEST_DIR + "/crash_recon.wal";

    // 1. Initial process run
    {
        WriteAheadLog wal(wal_path);
        for (int i = 0; i < 50; ++i) {
            wal.append_set("key" + std::to_string(i), "val" + std::to_string(i));
        }
        for (int i = 0; i < 10; ++i) {
            wal.append_delete("key" + std::to_string(i));
        }
    }

    // 2. Simulate restarted process
    {
        WriteAheadLog wal(wal_path);
        KVStore store;
        std::size_t count = wal.recover([&](const WalRecord& r) {
            if (r.type == WalRecordType::SET) store.set(r.key, r.value);
            if (r.type == WalRecordType::DELETE) store.del(r.key);
        });

        EXPECT_EQ(count, 60u);
        EXPECT_EQ(store.size(), 40u);
        for (int i = 0; i < 10; ++i) {
            EXPECT_FALSE(store.exists("key" + std::to_string(i)));
        }
        for (int i = 10; i < 50; ++i) {
            EXPECT_TRUE(store.exists("key" + std::to_string(i)));
            EXPECT_EQ(*store.get("key" + std::to_string(i)), "val" + std::to_string(i));
        }
    }
}

// ─── Torn / incomplete record at EOF ──────────────────────────────────────

TEST(wal_torn_write_incomplete_record) {
    WalDirCleanup cleanup;
    std::string wal_path = TEST_DIR + "/torn.wal";

    {
        WriteAheadLog wal(wal_path);
        wal.append_set("alpha", "111");
        wal.append_set("beta", "222");
    }

    // Append partial bytes simulating a crash mid-write
    {
        std::ofstream out(wal_path, std::ios::binary | std::ios::app);
        uint8_t garbage[] = {0x57, 0x41, 0x4C, 0x01, 0x00, 0x00}; // partial header
        out.write(reinterpret_cast<const char*>(garbage), sizeof(garbage));
    }

    // Recovery must recover the 2 valid records, discard the partial tail, and truncate the file
    {
        WriteAheadLog wal(wal_path);
        KVStore store;
        std::size_t count = wal.recover([&](const WalRecord& r) {
            if (r.type == WalRecordType::SET) store.set(r.key, r.value);
        });

        EXPECT_EQ(count, 2u);
        EXPECT_EQ(*store.get("alpha"), "111");
        EXPECT_EQ(*store.get("beta"), "222");

        // Verify that subsequent writes succeed on the now-clean file
        wal.append_set("gamma", "333");
    }

    // Re-verify after new write
    {
        WriteAheadLog wal(wal_path);
        KVStore store;
        std::size_t count = wal.recover([&](const WalRecord& r) {
            if (r.type == WalRecordType::SET) store.set(r.key, r.value);
        });
        EXPECT_EQ(count, 3u);
        EXPECT_EQ(*store.get("gamma"), "333");
    }
}

// ─── Corrupt record (CRC mismatch) ────────────────────────────────────────

TEST(wal_corrupt_record_crc_mismatch) {
    WalDirCleanup cleanup;
    std::string wal_path = TEST_DIR + "/corrupt_crc.wal";

    {
        WriteAheadLog wal(wal_path);
        wal.append_set("k1", "v1");
        wal.append_set("k2", "v2");
    }

    // Tamper with a byte in the second record
    {
        std::fstream file(wal_path, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(-6, std::ios::end); // flip byte inside the second record
        char b = 0x7F;
        file.write(&b, 1);
    }

    // Recovery must recover record 1, reject record 2 (bad CRC), and truncate
    {
        WriteAheadLog wal(wal_path);
        KVStore store;
        std::size_t count = wal.recover([&](const WalRecord& r) {
            if (r.type == WalRecordType::SET) store.set(r.key, r.value);
        });

        EXPECT_EQ(count, 1u);
        EXPECT_EQ(*store.get("k1"), "v1");
        EXPECT_FALSE(store.exists("k2"));
    }
}

// ─── Bad magic bytes ──────────────────────────────────────────────────────

TEST(wal_bad_magic) {
    WalDirCleanup cleanup;
    std::string wal_path = TEST_DIR + "/bad_magic.wal";

    {
        WriteAheadLog wal(wal_path);
        wal.append_set("first", "data");
    }

    // Append a record header with bad magic bytes
    {
        std::ofstream out(wal_path, std::ios::binary | std::ios::app);
        uint8_t bad_hdr[25] = {0xDE, 0xAD, 0xBE, 0xEF}; // Bad magic
        out.write(reinterpret_cast<const char*>(bad_hdr), sizeof(bad_hdr));
    }

    {
        WriteAheadLog wal(wal_path);
        KVStore store;
        std::size_t count = wal.recover([&](const WalRecord& r) {
            if (r.type == WalRecordType::SET) store.set(r.key, r.value);
        });

        EXPECT_EQ(count, 1u);
        EXPECT_EQ(*store.get("first"), "data");
    }
}

int main() {
    return test::run_all_tests();
}
