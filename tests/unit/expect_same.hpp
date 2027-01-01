// Shared by the tests that compare many values: EXPECT_EQ as a call, so that a list of them is not
// counted as a list of branches. A failure names the line of the call.
#pragma once

#include <gtest/gtest.h>

#include <source_location>
#include <string_view>
#include <type_traits>

// With what was compared, where the line does not say it.
template <typename T>
void expect_same(const T& found, const std::type_identity_t<T>& expected,
                 std::string_view what = {},
                 std::source_location at = std::source_location::current()) {
    const ::testing::ScopedTrace trace{at.file_name(), static_cast<int>(at.line()), what};
    EXPECT_EQ(found, expected);
}

// A text, whichever type holds each side.
inline void expect_same(std::string_view found, std::string_view expected,
                        std::string_view what = {},
                        std::source_location at = std::source_location::current()) {
    expect_same<std::string_view>(found, expected, what, at);
}
