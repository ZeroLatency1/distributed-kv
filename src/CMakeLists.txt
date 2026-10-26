# src/CMakeLists.txt
# Each subdirectory builds a static library that higher-level targets link against.

add_subdirectory(common)
add_subdirectory(network)
add_subdirectory(storage)
add_subdirectory(state_machine)

# ─── KV Server executable ─────────────────────────────────────────────────────
add_executable(kv-server
    server_main.cpp
)

target_link_libraries(kv-server
    PRIVATE
        kv_network
        kv_storage
        kv_state_machine
        kv_common
        Threads::Threads
)
