// tests/unit/test_kv_store.cpp
//
// Unit tests for KVStore — the in-memory state machine.
//
// Tests are intentionally exhaustive for Stage 1:
//   - Basic operations
//   - Edge cases (empty values, overwrite, missing keys)
//   - Concurrent access (basic — ThreadSanitizer catches races)
//
// These tests run without a network connection or any I/O.

#include "test_framework.hpp"
#include "state_machine/kv_store.hpp"

#include <thread>
#include <vector>
#include <atomic>

using namespace kv;

// ─── Basic operations ─────────────────────────────────────────────────────

TEST(set_and_get) {
    KVStore store;
    store.set("name", "alice");
    auto val = store.get("name");
    EXPECT_TRUE(val.has_value());
    EXPECT_EQ(*val, "alice");
}

TEST(get_missing_key) {
    KVStore store;
    auto val = store.get("no_such_key");
    EXPECT_FALSE(val.has_value());
}

TEST(overwrite_key) {
    KVStore store;
    store.set("x", "1");
    store.set("x", "2");
    auto val = store.get("x");
    EXPECT_TRUE(val.has_value());
    EXPECT_EQ(*val, "2");
}

TEST(delete_existing_key) {
    KVStore store;
    store.set("k", "v");
    bool removed = store.del("k");
    EXPECT_TRUE(removed);
    EXPECT_FALSE(store.exists("k"));
    EXPECT_EQ(store.size(), 0u);
}

TEST(delete_missing_key) {
    KVStore store;
    bool removed = store.del("ghost");
    EXPECT_FALSE(removed);
}

TEST(exists_present) {
    KVStore store;
    store.set("alive", "yes");
    EXPECT_TRUE(store.exists("alive"));
}

TEST(exists_absent) {
    KVStore store;
    EXPECT_FALSE(store.exists("absent"));
}

TEST(empty_value) {
    KVStore store;
    store.set("k", "");
    auto val = store.get("k");
    EXPECT_TRUE(val.has_value());
    EXPECT_EQ(*val, "");
    EXPECT_TRUE(store.exists("k"));
}

TEST(multiple_keys) {
    KVStore store;
    store.set("a", "1");
    store.set("b", "2");
    store.set("c", "3");
    EXPECT_EQ(store.size(), 3u);
    EXPECT_EQ(*store.get("a"), "1");
    EXPECT_EQ(*store.get("b"), "2");
    EXPECT_EQ(*store.get("c"), "3");
}

TEST(clear) {
    KVStore store;
    store.set("x", "y");
    store.clear();
    EXPECT_EQ(store.size(), 0u);
    EXPECT_FALSE(store.exists("x"));
}

// ─── Concurrent access ────────────────────────────────────────────────────
//
// This test is a basic data-race check.  Run under ThreadSanitizer
// (cmake -DENABLE_TSAN=ON) to catch any race conditions.
//
// We:
//  - Spawn 4 writer threads each doing 1000 SETs
//  - Spawn 4 reader threads each doing 1000 GETs
//  - Verify no crash / sanitizer error

TEST(concurrent_reads_and_writes) {
    KVStore store;
    std::atomic<int> errors{0};

    constexpr int THREADS = 4;
    constexpr int OPS     = 1000;

    std::vector<std::thread> writers;
    for (int t = 0; t < THREADS; ++t) {
        writers.emplace_back([&store, &errors, t] {
            for (int i = 0; i < OPS; ++i) {
                std::string key = "key_" + std::to_string(t) + "_" + std::to_string(i);
                try {
                    store.set(key, "val");
                } catch (...) { errors.fetch_add(1); }
            }
        });
    }

    std::vector<std::thread> readers;
    for (int t = 0; t < THREADS; ++t) {
        readers.emplace_back([&store, &errors] {
            for (int i = 0; i < OPS; ++i) {
                // Key may or may not exist — both outcomes are valid
                try {
                    store.get("key_0_" + std::to_string(i));
                } catch (...) { errors.fetch_add(1); }
            }
        });
    }

    for (auto& t : writers) t.join();
    for (auto& t : readers) t.join();

    EXPECT_EQ(errors.load(), 0);
    // Writers wrote THREADS * OPS keys; verify size is in expected range
    EXPECT_TRUE(store.size() <= static_cast<std::size_t>(THREADS * OPS));
}

// ─── main ─────────────────────────────────────────────────────────────────

int main() {
    return test::run_all_tests();
}
