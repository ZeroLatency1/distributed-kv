cmake_minimum_required(VERSION 3.28)
project(distributed-kv VERSION 0.1.0 LANGUAGES CXX)

# ─── C++20 ───────────────────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)          # -std=c++20, not -std=gnu++20

# ─── Compiler warnings ───────────────────────────────────────────────────────
add_compile_options(
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wnon-virtual-dtor
    -Wold-style-cast
    -Wcast-align
    -Wunused
    -Woverloaded-virtual
    -Wconversion
    -Wsign-conversion
    -Wmisleading-indentation
    -Wduplicated-cond
    -Wduplicated-branches
    -Wlogical-op
    -Wnull-dereference
    -Wdouble-promotion
    -Wformat=2
    -Wimplicit-fallthrough
)

# ─── Build-type defaults ──────────────────────────────────────────────────────
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C++ standard: ${CMAKE_CXX_STANDARD}")

# ─── Sanitizer option ─────────────────────────────────────────────────────────
option(ENABLE_ASAN   "Enable AddressSanitizer"         OFF)
option(ENABLE_UBSAN  "Enable UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN   "Enable ThreadSanitizer"          OFF)

if(ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
    message(STATUS "AddressSanitizer: ON")
endif()

if(ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined)
    add_link_options(-fsanitize=undefined)
    message(STATUS "UndefinedBehaviorSanitizer: ON")
endif()

if(ENABLE_TSAN)
    if(ENABLE_ASAN)
        message(FATAL_ERROR "ASAN and TSAN cannot be used together")
    endif()
    add_compile_options(-fsanitize=thread)
    add_link_options(-fsanitize=thread)
    message(STATUS "ThreadSanitizer: ON")
endif()

# ─── Include paths ────────────────────────────────────────────────────────────
include_directories(${CMAKE_SOURCE_DIR}/include)

# ─── Threads (required for std::thread, std::mutex etc.) ─────────────────────
find_package(Threads REQUIRED)

# ─── Subdirectories ───────────────────────────────────────────────────────────
enable_testing()
add_subdirectory(src)
add_subdirectory(client)
add_subdirectory(tests)
add_subdirectory(benchmarks)

# ─── Print config summary ─────────────────────────────────────────────────────
message(STATUS "──────────────────────────────────────────")
message(STATUS "distributed-kv configuration")
message(STATUS "  Build type : ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++        : ${CMAKE_CXX_STANDARD}")
message(STATUS "  ASAN       : ${ENABLE_ASAN}")
message(STATUS "  UBSAN      : ${ENABLE_UBSAN}")
message(STATUS "  TSAN       : ${ENABLE_TSAN}")
message(STATUS "──────────────────────────────────────────")
