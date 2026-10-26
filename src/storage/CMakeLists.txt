# src/storage/CMakeLists.txt
# Stage 4 will add WAL here. For now a minimal placeholder.
add_library(kv_storage STATIC storage_stub.cpp)
target_include_directories(kv_storage PUBLIC ${CMAKE_SOURCE_DIR}/include)
