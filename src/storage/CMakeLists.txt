# src/storage/CMakeLists.txt
add_library(kv_storage STATIC
    wal.cpp
)
target_include_directories(kv_storage PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(kv_storage PUBLIC kv_common)
