# benchmarks/CMakeLists.txt

add_executable(kv-bench
    benchmark_main.cpp
)

target_link_libraries(kv-bench
    PRIVATE
        kv_network
        kv_common
        Threads::Threads
)
