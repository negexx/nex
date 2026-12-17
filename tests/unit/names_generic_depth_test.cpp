// Packages of 100,000 generic parameters (slice 4 corrective work, A2): the lookups of generic
// parameters stay near linear in work and the scopes of a type are not copied for each method.
// Slow. It has a time limit, as the earlier depth tests of the names do, but the assertions bound
// the work that the lookups did and not the time.
#include "names_fixture.hpp"
#include "names_generic_work.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <format>
#include <string>

namespace {

using names_generic_work::bisection;
using names_generic_work::Diagnostics;
using names_generic_work::earliest_generic;
using names_generic_work::Measured;
using names_generic_work::wide_body;
using names_generic_work::wide_function;
using names_generic_work::wide_lengths;
using names_generic_work::wide_struct;

constexpr std::size_t kElements = 100'000;

}  // namespace

TEST(NamesGenericDepth, FunctionOfOneHundredThousandGenericsAndParameters) {
    const Measured measured = wide_function(kElements);
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    EXPECT_EQ(measured.work.frames, 1U);
    EXPECT_EQ(measured.work.entries, kElements);
    EXPECT_EQ(measured.work.lookups, kElements);
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(kElements));
}

TEST(NamesGenericDepth, OneHundredThousandReferencesToTheEarliestGeneric) {
    const Measured measured = earliest_generic(kElements);
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    EXPECT_EQ(measured.work.lookups, 2 * kElements);
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(kElements));
}

TEST(NamesGenericDepth, OneHundredThousandArrayLengthsOfOneSignature) {
    const Measured measured = wide_lengths(kElements);
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    EXPECT_EQ(measured.work.frames, 1U);
    EXPECT_EQ(measured.work.entries, kElements);
    EXPECT_EQ(measured.length_scopes, 1U);
    EXPECT_EQ(measured.work.lookups, 2 * kElements);
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(kElements));
}

TEST(NamesGenericDepth, BodyOfOneHundredThousandUsesOfGenerics) {
    const Measured measured = wide_body(kElements);
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    EXPECT_EQ(measured.work.frames, 1U);
    EXPECT_EQ(measured.work.lookups, kElements);
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(kElements));
}

TEST(NamesGenericDepth, StructOfOneHundredThousandGenericsAndMethods) {
    const Measured measured = wide_struct(kElements, kElements, 0);
    EXPECT_EQ(measured.diagnostics, Diagnostics{});
    // The frame of the signatures and the frame of the bodies of the struct, and no copy for a
    // method.
    EXPECT_EQ(measured.work.frames, 2U);
    EXPECT_EQ(measured.work.entries, 2 * kElements);
    EXPECT_EQ(measured.length_scopes, 1U);
    EXPECT_EQ(measured.work.lookups, 2 * kElements);
    EXPECT_LE(measured.work.probes, measured.work.lookups * bisection(kElements));
}
