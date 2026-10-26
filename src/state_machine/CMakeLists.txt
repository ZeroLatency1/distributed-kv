# src/state_machine/CMakeLists.txt
add_library(kv_state_machine STATIC
    kv_store.cpp
)
target_include_directories(kv_state_machine PUBLIC ${CMAKE_SOURCE_DIR}/include)
