/*
 * A minimal C++ test harness.
 *
 * Copyright 2026 Titan Virtual Corp.
 * SPDX-License-Identifier: Apache-2.0
 *
 * No framework, for the same reason the C SDK has none: adding one makes a
 * dependency-free library depend on something to test itself, and every
 * candidate wants a different build system on Windows. This is ~100 lines
 * and behaves identically everywhere.
 *
 * A check records a failure and keeps going, so one run reports every broken
 * expectation rather than only the first. It is written to compile clean
 * under -Wold-style-cast and -Wconversion, which the C harness's macros are
 * not.
 */

#ifndef EVENTIUM_CPP_TEST_HARNESS_HPP
#define EVENTIUM_CPP_TEST_HARNESS_HPP

#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace evtest {

inline int &failures() {
    static int value = 0;
    return value;
}

inline int &checks() {
    static int value = 0;
    return value;
}

inline std::string &current() {
    static std::string value = "(none)";
    return value;
}

inline void fail(const char *file, int line, const std::string &detail) {
    std::printf("  FAIL %s:%d in %s\n        %s\n", file, line, current().c_str(),
                detail.c_str());
    std::fflush(stdout);
    ++failures();
}

struct Case {
    const char *name;
    std::function<void()> fn;
};

inline std::vector<Case> &registry() {
    static std::vector<Case> cases;
    return cases;
}

struct Register {
    Register(const char *name, std::function<void()> fn) {
        registry().push_back(Case{name, std::move(fn)});
    }
};

inline int run_all() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    for (const Case &test : registry()) {
        const int before = failures();
        current() = test.name;
        test.fn();
        std::printf("%s %s\n", failures() == before ? "ok  " : "FAIL", test.name);
    }
    std::printf("\n%d checks, %d failures\n", checks(), failures());
    return failures() == 0 ? 0 : 1;
}

}  // namespace evtest

#define EV_TEST(name)                                                              \
    static void name();                                                            \
    static const ::evtest::Register ev_register_##name(#name, [] { name(); });     \
    static void name()

#define EV_CHECK(condition)                                                        \
    do {                                                                           \
        ++::evtest::checks();                                                      \
        if (!(condition)) {                                                        \
            ::evtest::fail(__FILE__, __LINE__, "expected: " #condition);           \
        }                                                                          \
    } while (false)

#define EV_CHECK_MSG(condition, detail)                                            \
    do {                                                                           \
        ++::evtest::checks();                                                      \
        if (!(condition)) {                                                        \
            ::evtest::fail(__FILE__, __LINE__, (detail));                          \
        }                                                                          \
    } while (false)

#define EV_CHECK_EQ(actual, expected)                                              \
    do {                                                                           \
        ++::evtest::checks();                                                      \
        const auto ev_a = (actual);                                                \
        const auto ev_e = (expected);                                              \
        if (!(ev_a == ev_e)) {                                                     \
            ::evtest::fail(__FILE__, __LINE__,                                     \
                           std::string(#actual) + ": expected " +                  \
                               ::evtest::show(ev_e) + ", got " +                   \
                               ::evtest::show(ev_a));                              \
        }                                                                          \
    } while (false)

#define EV_CHECK_STR(actual, expected)                                             \
    do {                                                                           \
        ++::evtest::checks();                                                      \
        const std::string ev_a{(actual)};                                          \
        const std::string ev_e{(expected)};                                        \
        if (ev_a != ev_e) {                                                        \
            ::evtest::fail(__FILE__, __LINE__,                                     \
                           std::string(#actual) + ": expected \"" + ev_e +         \
                               "\", got \"" + ev_a + "\"");                        \
        }                                                                          \
    } while (false)

#define EV_CHECK_CONTAINS(haystack, needle)                                        \
    do {                                                                           \
        ++::evtest::checks();                                                      \
        const std::string ev_h{(haystack)};                                        \
        const std::string ev_n{(needle)};                                          \
        if (ev_h.find(ev_n) == std::string::npos) {                                \
            ::evtest::fail(__FILE__, __LINE__,                                     \
                           std::string(#haystack) + ": expected to contain \"" +   \
                               ev_n + "\", got \"" + ev_h + "\"");                 \
        }                                                                          \
    } while (false)

namespace evtest {

inline std::string show(bool value) { return value ? "true" : "false"; }
inline std::string show(const std::string &value) { return "\"" + value + "\""; }
inline std::string show(std::string_view value) { return "\"" + std::string(value) + "\""; }
inline std::string show(const char *value) { return value ? std::string(value) : "(null)"; }

template <class T>
inline std::string show(const T &value) {
    return std::to_string(value);
}

}  // namespace evtest

#define EV_TEST_MAIN()                                                             \
    int main() { return ::evtest::run_all(); }

#endif /* EVENTIUM_CPP_TEST_HARNESS_HPP */
