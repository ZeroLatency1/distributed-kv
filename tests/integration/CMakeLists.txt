# tests/integration/CMakeLists.txt
add_executable(test_server_client test_server_client.cpp)
target_include_directories(test_server_client PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_server_client
    PRIVATE
        kv_network
        kv_state_machine
        kv_common
        Threads::Threads
)
add_test(NAME server_client COMMAND test_server_client)

add_executable(test_replication test_replication.cpp)
target_include_directories(test_replication PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_replication
    PRIVATE
        kv_network
        kv_state_machine
        kv_common
        Threads::Threads
)
add_test(NAME replication COMMAND test_replication)

add_executable(test_raft_cluster test_raft_cluster.cpp)
target_include_directories(test_raft_cluster PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_raft_cluster
    PRIVATE
        kv_network
        kv_state_machine
        kv_common
        Threads::Threads
)
add_test(NAME raft_cluster COMMAND test_raft_cluster)

add_executable(test_client_raft_integration test_client_raft_integration.cpp)
target_include_directories(test_client_raft_integration PRIVATE ${CMAKE_SOURCE_DIR}/tests/unit)
target_link_libraries(test_client_raft_integration
    PRIVATE
        kv_network
        kv_state_machine
        kv_common
        Threads::Threads
)
add_test(NAME client_raft_integration COMMAND test_client_raft_integration)

