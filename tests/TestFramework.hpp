#pragma once

#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace iyal_test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Registrar {
    Registrar(std::string name, std::function<void()> fn) {
        registry().push_back({std::move(name), std::move(fn)});
    }
};

#define IYAL_TEST(name)                                                         \
    static void test_##name();                                                  \
    static ::iyal_test::Registrar reg_##name(#name, test_##name);               \
    static void test_##name()

#define IYAL_ASSERT(cond)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::ostringstream oss;                                             \
            oss << "Assertion failed: " << #cond << " at " << __FILE__ << ":"   \
                << __LINE__;                                                    \
            throw std::runtime_error(oss.str());                                \
        }                                                                       \
    } while (0)

#define IYAL_ASSERT_EQ(a, b)                                                    \
    do {                                                                        \
        if (!((a) == (b))) {                                                    \
            std::ostringstream oss;                                             \
            oss << "Assertion failed: " << #a << " == " << #b                   \
                << " at " << __FILE__ << ":" << __LINE__;                       \
            throw std::runtime_error(oss.str());                                \
        }                                                                       \
    } while (0)

inline int runAll() {
    int passed = 0;
    int failed = 0;
    for (const auto& tc : registry()) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << "\n";
            passed++;
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << tc.name << ": " << e.what() << "\n";
            failed++;
        }
    }
    std::cout << "Summary: " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

} // namespace iyal_test
