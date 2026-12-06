# tests/unit/CMakeLists.txt

# ─── test_kv_store ────────────────────────────────────────────────────────
add_executable(test_kv_store test_kv_store.cpp)
target_include_directories(test_kv_store PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_kv_store PRIVATE kv_state_machine kv_common Threads::Threads)
add_test(NAME kv_store COMMAND test_kv_store)

# ─── test_protocol ────────────────────────────────────────────────────────
add_executable(test_protocol test_protocol.cpp)
target_include_directories(test_protocol PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_protocol PRIVATE kv_common Threads::Threads)
add_test(NAME protocol COMMAND test_protocol)

# ─── test_wal ─────────────────────────────────────────────────────────────
add_executable(test_wal test_wal.cpp)
target_include_directories(test_wal PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_wal PRIVATE kv_storage kv_state_machine kv_common Threads::Threads)
add_test(NAME wal COMMAND test_wal)

# ─── test_cluster_config ──────────────────────────────────────────────────
add_executable(test_cluster_config test_cluster_config.cpp)
target_include_directories(test_cluster_config PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_cluster_config PRIVATE kv_common Threads::Threads)
add_test(NAME cluster_config COMMAND test_cluster_config)

# ─── test_rpc ─────────────────────────────────────────────────────────────
add_executable(test_rpc test_rpc.cpp)
target_include_directories(test_rpc PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_rpc PRIVATE kv_common Threads::Threads)
add_test(NAME rpc COMMAND test_rpc)

# ─── test_raft_election ───────────────────────────────────────────────────
add_executable(test_raft_election test_raft_election.cpp)
target_include_directories(test_raft_election PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_raft_election PRIVATE kv_state_machine kv_common Threads::Threads)
add_test(NAME raft_election COMMAND test_raft_election)

# ─── test_raft_persistence ────────────────────────────────────────────────
add_executable(test_raft_persistence test_raft_persistence.cpp)
target_include_directories(test_raft_persistence PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_raft_persistence PRIVATE kv_state_machine kv_common Threads::Threads)
add_test(NAME raft_persistence COMMAND test_raft_persistence)

# ─── test_raft_snapshot ───────────────────────────────────────────────────
add_executable(test_raft_snapshot test_raft_snapshot.cpp)
target_include_directories(test_raft_snapshot PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_raft_snapshot PRIVATE kv_state_machine kv_common Threads::Threads)
add_test(NAME raft_snapshot COMMAND test_raft_snapshot)

