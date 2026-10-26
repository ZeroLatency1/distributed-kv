// tests/unit/test_framework.hpp
//
// Minimal test framework — no external dependencies.
//
// Design: macros record failures; main() at the end of each test file
// calls run_all_tests() which reports and returns an appropriate exit code.
//
// We intentionally avoid Google Test / Catch2 for Stage 0/1:
//   - Zero setup complexity
//   - Every line is understandable
//   - Easy to replace later if needed

#pragma once

#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace test {

struct TestCase {
    std::string             name;
    std::function<void()>   fn;
};

// Global registry
inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> v;
    return v;
}

inline int failures = 0;
inline int passes   = 0;

// Assertion helper — print source location on failure
inline void assert_true(bool condition, const char* expr,
                        const char* file, int line) {
    if (!condition) {
        ++failures;
        std::cerr << "  FAIL: " << expr
                  << " [" << file << ":" << line << "]\n";
    } else {
        ++passes;
    }
}

#define EXPECT_TRUE(expr)  \
    test::assert_true(!!(expr), #expr, __FILE__, __LINE__)

#define EXPECT_FALSE(expr) \
    test::assert_true(!(expr), "!(" #expr ")", __FILE__, __LINE__)

#define EXPECT_EQ(a, b)    \
    test::assert_true((a) == (b), #a " == " #b, __FILE__, __LINE__)

#define EXPECT_NE(a, b)    \
    test::assert_true((a) != (b), #a " != " #b, __FILE__, __LINE__)

#define EXPECT_THROWS(expr) \
    do { \
        bool threw = false; \
        try { (expr); } catch (...) { threw = true; } \
        test::assert_true(threw, "throws: " #expr, __FILE__, __LINE__); \
    } while (false)

// Register a test case
#define TEST(name) \
    static void test_##name(); \
    static bool _reg_##name = (test::registry().push_back({#name, test_##name}), true); \
    static void test_##name()

// Run all registered tests; returns 0 if all pass, 1 if any fail
inline int run_all_tests() {
    std::cout << "Running " << registry().size() << " tests...\n";
    for (auto& tc : registry()) {
        std::cout << "[RUN ] " << tc.name << '\n';
        int before = failures;
        tc.fn();
        if (failures == before) {
            std::cout << "[PASS] " << tc.name << '\n';
        } else {
            std::cout << "[FAIL] " << tc.name << '\n';
        }
    }
    std::cout << "\nResults: " << passes << " passed, " << failures << " failed\n";
    return failures > 0 ? 1 : 0;
}

} // namespace test
