# src/network/CMakeLists.txt
add_library(kv_network STATIC
    tcp_server.cpp
)
target_include_directories(kv_network PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(kv_network PUBLIC kv_common kv_storage Threads::Threads)
