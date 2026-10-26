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
