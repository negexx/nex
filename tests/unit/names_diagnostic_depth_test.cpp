// A name of 100,000 characters that fails 100,000 times (slice 4 corrective work, A3): the repeats
// of an NX0301 are not formatted or kept, and the messages that embed a long name are formatted for
// the diagnostics that survive the limit only. Slow. It has a time limit, as the earlier depth
// tests of the names do, but the assertions bound what is retained and not the time or the memory.
#include "names_diagnostic_work.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <format>
#include <string>

namespace {

using names_diagnostic_work::long_receiver;
using names_diagnostic_work::Retained;
using names_diagnostic_work::retained;
using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;

constexpr std::size_t kElements = 100'000;

}  // namespace

TEST(NamesDiagnosticDepth, OneHundredThousandMissingMembersOfATypeWithALongName) {
    const Checked checked =
        check({{.path = "main", .text = long_receiver(kElements, kElements)}}, false, 1);
    const Retained all = retained(checked);
    EXPECT_EQ(all.reports, 1U);
    EXPECT_EQ(all.message_bytes, 0U);
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(checked.resolution.diagnostics.front().message,
              std::format("`{}` has no member `bad`", std::string(kElements, 'A')));
}

TEST(NamesDiagnosticDepth, OneHundredThousandDuplicateMembersOfATypeWithALongName) {
    const std::string name(kElements, 'D');
    std::string text = std::format("struct {} {{\n    a: u8,\n", name);
    for (std::size_t index = 0; index < kElements; ++index) {
        text += "    a: u8,\n";
    }
    text += "}\n";
    const Checked checked = check({{.path = "main", .text = std::move(text)}}, false, 2);
    const Retained all = retained(checked);
    EXPECT_EQ(all.reports, kElements);
    EXPECT_EQ(all.message_bytes, 0U);
    // The two that the limit keeps, and the note.
    ASSERT_EQ(checked.resolution.diagnostics.size(), 3U);
    EXPECT_EQ(checked.resolution.diagnostics.front().message,
              std::format("`a` is already a member of `{}`", name));
}
