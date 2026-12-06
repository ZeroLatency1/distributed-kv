// tests/unit/test_raft_snapshot.cpp
//
// Stage 12: Unit tests for RaftSnapshotPersistence & RaftLog compaction

#include "raft/raft_log.hpp"
#include "raft/raft_snapshot.hpp"

#include <cassert>
#include <filesystem>
#include <iostream>
#include <unistd.h>

using namespace kv;
using namespace kv::raft;

static void test_log_compaction() {
    RaftLog log;
    assert(log.append(1, "SET:a:1") == 1);
    assert(log.append(1, "SET:b:2") == 2);
    assert(log.append(2, "SET:c:3") == 3);
    assert(log.append(2, "SET:d:4") == 4);

    assert(log.last_index() == 4);
    assert(log.last_term() == 2);

    // Compact up to index 2 (term 1)
    log.compact_up_to(2, 1);
    assert(log.snapshot_index() == 2);
    assert(log.snapshot_term() == 1);
    assert(log.last_index() == 4);
    assert(!log.has_index(1));
    assert(log.has_index(2));
    assert(log.term_at(2) == 1);
    assert(log.term_at(3) == 2);
    assert(log.entry_at(3).command == "SET:c:3");

    // slice_from(1) should start at snapshot_index + 1 = 3
    auto slice = log.slice_from(1);
    assert(slice.size() == 2);
    assert(slice[0].index == 3);
    assert(slice[1].index == 4);

    // Appending after compaction continues at index 5
    assert(log.append(3, "SET:e:5") == 5);
    assert(log.last_index() == 5);
    assert(log.term_at(5) == 3);
}

static void test_snapshot_persistence() {
    auto dir = std::filesystem::temp_directory_path() /
               ("raft_snap_test_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);

    {
        RaftSnapshotPersistence sp(dir);
        SnapshotData snap;
        snap.last_included_index = 42;
        snap.last_included_term  = 7;
        snap.entries = {{"k1", "v1"}, {"k2", "v2"}};
        assert(sp.save(snap));
    }

    {
        RaftSnapshotPersistence sp(dir);
        SnapshotData loaded;
        assert(sp.load(loaded));
        assert(loaded.last_included_index == 42);
        assert(loaded.last_included_term == 7);
        assert(loaded.entries.size() == 2);
        assert(loaded.entries[0].first == "k1" && loaded.entries[0].second == "v1");
        assert(loaded.entries[1].first == "k2" && loaded.entries[1].second == "v2");
    }

    std::filesystem::remove_all(dir);
}

int main() {
    test_log_compaction();
    test_snapshot_persistence();
    std::cout << "[PASS] test_raft_snapshot\n";
    return 0;
}
