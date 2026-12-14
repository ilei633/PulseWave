#pragma once

#include <cmath>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace pulse::test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

struct Registrar {
    Registrar(std::string name, std::function<void()> fn) {
        registry().push_back(TestCase{std::move(name), std::move(fn)});
    }
};

class AssertionFailure : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

inline void fail(const char* expr, const char* file, int line, const std::string& detail = {}) {
    std::ostringstream oss;
    oss << file << ":" << line << ": assertion failed: " << expr;
    if (!detail.empty()) {
        oss << " (" << detail << ")";
    }
    throw AssertionFailure(oss.str());
}

inline int run_all() {
    int passed = 0;
    int failed = 0;
    for (const auto& tc : registry()) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << "\n";
            ++passed;
        } catch (const std::exception& ex) {
            std::cout << "[FAIL] " << tc.name << " -> " << ex.what() << "\n";
            ++failed;
        }
    }
    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

}  // namespace pulse::test

#define PULSE_CONCAT_IMPL(a, b) a##b
#define PULSE_CONCAT(a, b) PULSE_CONCAT_IMPL(a, b)

#define PULSE_TEST(test_name)                                                       \
    static void PULSE_CONCAT(pulse_test_fn_, __LINE__)();                           \
    static ::pulse::test::Registrar PULSE_CONCAT(pulse_test_reg_, __LINE__)(        \
        test_name, PULSE_CONCAT(pulse_test_fn_, __LINE__));                         \
    static void PULSE_CONCAT(pulse_test_fn_, __LINE__)()

#define PULSE_EXPECT_TRUE(cond)                                                     \
    do {                                                                            \
        if (!(cond)) {                                                              \
            ::pulse::test::fail(#cond, __FILE__, __LINE__);                         \
        }                                                                           \
    } while (false)

#define PULSE_EXPECT_EQ(a, b)                                                       \
    do {                                                                            \
        const auto& _va = (a);                                                      \
        const auto& _vb = (b);                                                      \
        if (!(_va == _vb)) {                                                        \
            std::ostringstream _oss;                                                \
            _oss << "got " << _va << ", expected " << _vb;                          \
            ::pulse::test::fail(#a " == " #b, __FILE__, __LINE__, _oss.str());      \
        }                                                                           \
    } while (false)

#define PULSE_EXPECT_NEAR(a, b, eps)                                                \
    do {                                                                            \
        const double _va = static_cast<double>(a);                                  \
        const double _vb = static_cast<double>(b);                                  \
        const double _ve = static_cast<double>(eps);                                \
        if (std::fabs(_va - _vb) > _ve) {                                           \
            std::ostringstream _oss;                                                \
            _oss << "got " << _va << ", expected " << _vb << " +/- " << _ve;        \
            ::pulse::test::fail(#a " ~= " #b, __FILE__, __LINE__, _oss.str());      \
        }                                                                           \
    } while (false)
