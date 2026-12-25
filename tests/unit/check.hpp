#pragma once
#include <iostream>

// Minimal assertion that stays active in Release builds.
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::cerr << __FILE__ << ':' << __LINE__ << " failed: " #condition << std::endl;       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (false)

#define CHECK_THROWS(expression)                                                                   \
    do {                                                                                           \
        bool thrown = false;                                                                       \
        try {                                                                                      \
            static_cast<void>(expression);                                                         \
        } catch (const std::exception &) {                                                         \
            thrown = true;                                                                         \
        }                                                                                          \
        CHECK(thrown);                                                                             \
    } while (false)
