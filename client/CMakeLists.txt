# client/CMakeLists.txt
add_executable(kv-client kv_client.cpp)
target_link_libraries(kv-client
    PRIVATE
        kv_network
        kv_common
        Threads::Threads
)
