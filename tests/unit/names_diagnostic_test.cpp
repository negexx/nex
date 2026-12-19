// What the resolver keeps of the diagnostics that it finds (slice 4 spec, Diagnostics; corrective
// work A3): a missing name is reported once for each module and place, at its first mention in
// source order, so the repeats are not formatted or kept. The first tests bound what is retained,
// and not the time or the memory of the process.
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names_diagnostic_work.hpp"
#include "names_fixture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using names_diagnostic_work::long_receiver;
using names_diagnostic_work::Retained;
using names_diagnostic_work::retained;
using names_fixture::check;
using names_fixture::check_one;
using names_fixture::Checked;
using names_fixture::Reported;
using names_fixture::reported;
using names_fixture::use_of;
using Diagnostics = std::vector<Reported>;

[[nodiscard]] Reported unresolved(std::string module, std::uint64_t line) {
    return Reported{
        .code = nex::names::kUnresolvedName.text(), .module = std::move(module), .line = line};
}

// Every use of the word, from the first, failed.
void expect_every_use_failed(const Checked& checked, std::string_view word, std::size_t count) {
    for (std::size_t occurrence = 0; occurrence < count; ++occurrence) {
        EXPECT_EQ(use_of(checked, "main", word, occurrence).outcome,
                  nex::names::Outcome{nex::names::Failed{}})
            << word << " " << occurrence;
    }
}

}  // namespace

// ----- One missing member, repeated -----

namespace {

// So many mentions of one missing member keep what one mention keeps.
void expect_one_candidate(std::size_t length, std::size_t repeats, const Retained& one) {
    const Checked checked = check_one(long_receiver(length, repeats));
    const Retained all = retained(checked);
    EXPECT_EQ(all.reports, one.reports) << repeats;
    EXPECT_EQ(all.message_bytes, one.message_bytes) << repeats;
    // The one diagnostic is at the first mention, and has the full message.
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 3)}) << repeats;
    ASSERT_EQ(checked.resolution.diagnostics.size(), 1U) << repeats;
    EXPECT_EQ(checked.resolution.diagnostics.front().message,
              std::format("`{}` has no member `bad`", std::string(length, 'A')))
        << repeats;
    expect_every_use_failed(checked, "bad", repeats);
}

}  // namespace

TEST(NamesDiagnostics, RepeatedMissingMemberOfALongTypeKeepsOneCandidate) {
    constexpr std::size_t kLength = 600;
    const Retained one = retained(check_one(long_receiver(kLength, 1)));
    EXPECT_EQ(one.reports, 1U);
    for (const std::size_t repeats : {2U, 3U, 10U, 100U, 1000U}) {
        expect_one_candidate(kLength, repeats, one);
    }
}

TEST(NamesDiagnostics, RepeatedMissingMemberKeepsOneCandidateWhateverTheLimit) {
    const std::string text = long_receiver(300, 200);
    for (const std::size_t limit : {0U, 1U, 2U, 5U}) {
        const Checked checked = check({{.path = "main", .text = text}}, false, limit);
        EXPECT_EQ(retained(checked).reports, 1U) << limit;
        EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 3)}) << limit;
    }
}

namespace {

// Three missing members of one type, each mentioned so often, are three diagnostics.
void expect_three_members(const std::string& name, std::size_t repeats) {
    std::string text = std::format("struct {0} {{ }}\nfn f(x: {0}) {{\n", name);
    // bad0, bad1, bad2 in turn, so that the mentions of one are apart.
    for (std::size_t index = 0; index < 3 * repeats; ++index) {
        text += std::format("    x.bad{}()\n", index % 3);
    }
    text += "}\n";
    const Checked checked = check_one(text);
    EXPECT_EQ(retained(checked).reports, 3U) << repeats;
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("main", 3), unresolved("main", 4), unresolved("main", 5)}))
        << repeats;
    ASSERT_EQ(checked.resolution.diagnostics.size(), 3U) << repeats;
    for (std::size_t index = 0; index < 3; ++index) {
        EXPECT_EQ(checked.resolution.diagnostics[index].message,
                  std::format("`{}` has no member `bad{}`", name, index))
            << repeats << " " << index;
    }
}

}  // namespace

TEST(NamesDiagnostics, DifferentMissingMembersOfOneTypeAreReportedEach) {
    const std::string name(400, 'B');
    for (const std::size_t repeats : {1U, 10U, 200U}) {
        expect_three_members(name, repeats);
    }
}

namespace {

// One member that two types lack, mentioned so often, is a diagnostic for each type.
void expect_one_for_each_type(const std::string& first, const std::string& second,
                              std::size_t repeats) {
    std::string text = std::format("struct {0} {{ }}\nstruct {1} {{ }}\n"
                                   "fn f(a: {0}, b: {1}) {{\n",
                                   first, second);
    for (std::size_t index = 0; index < repeats; ++index) {
        text += "    a.bad()\n    b.bad()\n";
    }
    text += "}\n";
    const Checked checked = check_one(text);
    EXPECT_EQ(retained(checked).reports, 2U) << repeats;
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 4), unresolved("main", 5)}))
        << repeats;
    ASSERT_EQ(checked.resolution.diagnostics.size(), 2U) << repeats;
    EXPECT_EQ(checked.resolution.diagnostics[0].message,
              std::format("`{}` has no member `bad`", first));
    EXPECT_EQ(checked.resolution.diagnostics[1].message,
              std::format("`{}` has no member `bad`", second));
}

}  // namespace

TEST(NamesDiagnostics, SameMissingMemberOfDifferentTypesIsReportedForEach) {
    const std::string first(300, 'A');
    const std::string second(300, 'B');
    for (const std::size_t repeats : {1U, 10U, 200U}) {
        expect_one_for_each_type(first, second, repeats);
    }
}

// ----- One missing name, found by different stages -----

// The array length of a signature is resolved after the types of the signature, but it comes first
// in the source: its mention is the one that is reported.
TEST(NamesDiagnostics, FirstMentionInSourceOrderWinsOverTheStageThatFoundItFirst) {
    const Checked checked = check_one("struct S {\n"
                                      "    a: [u8; Nope.size],\n"
                                      "    b: Nope,\n"
                                      "    c: Nope,\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 2)});
    EXPECT_EQ(retained(checked).reports, 1U);
    EXPECT_TRUE(checked.resolution.signatures_rejected);
    expect_every_use_failed(checked, "Nope", 3);
}

TEST(NamesDiagnostics, AnEarlierMentionFoundByALaterStageReplacesALaterOne) {
    const Checked checked = check_one("fn f() {\n"
                                      "    Nope()\n"
                                      "}\n"
                                      "const c: Nope = 1\n");
    // The constant is resolved with the signatures, before the body, and comes later in the source:
    // the body has the first mention.
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 2)});
    EXPECT_EQ(retained(checked).reports, 1U);
}

TEST(NamesDiagnostics, ASignatureMentionThatIsDroppedStillRejectsTheSignatures) {
    const std::string text = "type A = Nope\n"
                             "fn f(a: Nope) {\n"
                             "    missing()\n"
                             "}\n";
    const Checked checked = check_one(text);
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 1)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
    EXPECT_EQ(retained(checked).reports, 1U);
    // The body is not resolved, so `missing` is not reported.
    EXPECT_EQ(checked.resolution.diagnostics.size(), 1U);
}

TEST(NamesDiagnostics, ASignatureMentionBeforeABodyMentionIsKeptAndRejects) {
    const Checked checked = check_one("fn f(a: Nope) { }\n"
                                      "fn g() {\n"
                                      "    Nope()\n"
                                      "}\n");
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 1)});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
}

// ----- The help of the retained mention -----

namespace {

constexpr std::string_view kMethod{"struct C {\n"
                                   "    fn a() -> u8 {\n"
                                   "        return 1\n"
                                   "    }\n"
                                   "    fn b() -> u8 {\n"
                                   "        return a()\n"
                                   "    }\n"
                                   "}\n"};
constexpr std::string_view kFreeFunction{"fn g() -> u8 {\n"
                                         "    return a()\n"
                                         "}\n"};

}  // namespace

TEST(NamesDiagnostics, TheHelpIsThatOfTheMentionThatIsKept) {
    // The method comes first: its mention has the help.
    const Checked with_help = check_one(std::string{kMethod} + std::string{kFreeFunction});
    ASSERT_EQ(with_help.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(reported(with_help), Diagnostics{unresolved("main", 6)});
    EXPECT_EQ(with_help.resolution.diagnostics.front().help,
              std::optional<std::string>{"write self.a() to call the method"});

    // The function comes first, and has none, whatever the method that follows says.
    const Checked without_help = check_one(std::string{kFreeFunction} + std::string{kMethod});
    ASSERT_EQ(without_help.resolution.diagnostics.size(), 1U);
    EXPECT_EQ(reported(without_help), Diagnostics{unresolved("main", 2)});
    EXPECT_EQ(without_help.resolution.diagnostics.front().help, std::nullopt);
}

// ----- The limit counts what is left after the repeats -----

namespace {

// A limit that leaves no error out: the four are kept and there is no note.
void expect_all_four(const std::string& text, std::size_t limit) {
    const Checked checked = check({{.path = "main", .text = text}}, false, limit);
    EXPECT_EQ(reported(checked).size(), 4U) << limit;
    for (const nex::Diagnostic& diagnostic : checked.resolution.diagnostics) {
        EXPECT_EQ(diagnostic.code.text(), nex::names::kUnresolvedName.text()) << limit;
    }
}

}  // namespace

namespace {

// A limit below four keeps the first of them and a note that counts the others.
void expect_cut_at(const std::string& text, const std::string& name, std::size_t limit) {
    const Checked checked = check({{.path = "main", .text = text}}, false, limit);
    ASSERT_EQ(checked.resolution.diagnostics.size(), limit + 1) << limit;
    const std::size_t left_out = 4 - limit;
    const nex::Diagnostic& note = checked.resolution.diagnostics.back();
    EXPECT_EQ(note.message, left_out == 1
                                ? std::string{"1 further error was not reported"}
                                : std::format("{} further errors were not reported", left_out))
        << limit;
    // The note is at the first error that was left out.
    EXPECT_EQ(reported(checked).back().line, 3 + limit) << limit;
    for (std::size_t index = 0; index < limit; ++index) {
        EXPECT_EQ(checked.resolution.diagnostics[index].message,
                  std::format("`{}` has no member `bad{}`", name, index))
            << limit << " " << index;
    }
}

}  // namespace

TEST(NamesDiagnostics, TheLimitAndTheNoteCountDistinctMissingMembersOnly) {
    const std::string name(250, 'C');
    std::string text = std::format("struct {0} {{ }}\nfn f(x: {0}) {{\n", name);
    for (std::size_t repeat = 0; repeat < 50; ++repeat) {
        for (std::size_t index = 0; index < 4; ++index) {
            text += std::format("    x.bad{}()\n", index);
        }
    }
    text += "}\n";
    // Four distinct members, at lines 3 to 6.
    for (const std::size_t limit : {0U, 4U, 5U}) {
        expect_all_four(text, limit);
    }
    for (const std::size_t limit : {1U, 2U, 3U}) {
        expect_cut_at(text, name, limit);
    }
}

// ----- What is formatted -----

TEST(NamesDiagnostics, OnlyTheDiagnosticsThatSurviveCarryAMessage) {
    // One missing member, repeated: one candidate, and no formatted message.
    const Retained all = retained(check_one(long_receiver(500, 300)));
    EXPECT_EQ(all.reports, 1U);
    EXPECT_EQ(all.message_bytes, 0U);
}

TEST(NamesDiagnostics, RepeatedPrivateMemberKeepsNoMessagePerUse) {
    const std::string name(400, 'P');
    for (const std::size_t repeats : {1U, 100U}) {
        std::string other = "fn f(s: S) {\n";
        for (std::size_t index = 0; index < repeats; ++index) {
            other += std::format("    print(s.{})\n", name);
        }
        other += "}\n";
        const Checked checked = check({{.path = "a", .text = "pub struct S { " + name + ": u8 }\n"},
                                       {.path = "main", .text = "import a.{S}\n" + other}});
        const Retained all = retained(checked);
        EXPECT_EQ(all.message_bytes, 0U) << repeats;
        EXPECT_EQ(all.reports, repeats) << repeats;
        EXPECT_EQ(reported(checked).size(), repeats) << repeats;
    }
}

namespace {

// So many repeats of a member are as many reports, none with a message yet.
void expect_duplicates_without_messages(const std::string& name, std::size_t repeats) {
    std::string text = std::format("struct {} {{\n    a: u8,\n", name);
    for (std::size_t index = 0; index < repeats; ++index) {
        text += "    a: u8,\n";
    }
    text += "}\n";
    const Checked checked = check_one(text);
    const Retained all = retained(checked);
    EXPECT_EQ(all.message_bytes, 0U) << repeats;
    EXPECT_EQ(all.reports, repeats) << repeats;
    ASSERT_EQ(checked.resolution.diagnostics.size(), repeats) << repeats;
    EXPECT_EQ(checked.resolution.diagnostics.back().message,
              std::format("`a` is already a member of `{}`", name))
        << repeats;
}

}  // namespace

TEST(NamesDiagnostics, RepeatedDuplicateMembersOfALongTypeKeepNoMessagePerRepeat) {
    const std::string name(400, 'D');
    for (const std::size_t repeats : {1U, 100U}) {
        expect_duplicates_without_messages(name, repeats);
    }
}

namespace {

// So many items that the module of the path does not have, under a limit of three.
void expect_missing_items(const std::string& path, std::size_t items) {
    std::string import = std::format("import {}.{{", path);
    for (std::size_t index = 0; index < items; ++index) {
        import += std::format("{}missing{}", index == 0 ? "" : ", ", index);
    }
    import += "}\n";
    const Checked checked =
        check({{.path = path, .text = "pub fn present() { }\n"}, {.path = "main", .text = import}},
              false, 3);
    const Retained all = retained(checked);
    EXPECT_EQ(all.reports, items) << items;
    EXPECT_EQ(all.message_bytes, 0U) << items;
    // The limit keeps three, and the note counts the others.
    EXPECT_EQ(checked.resolution.diagnostics.size(), items > 3 ? 4U : items) << items;
    EXPECT_EQ(checked.resolution.diagnostics.front().message,
              std::format("module `{}` has no item `missing0`", path))
        << items;
}

}  // namespace

// A module with a long path, and many items of it that do not exist: one message for each item
// would hold the path again and again, so none is formatted before the limit is applied.
TEST(NamesDiagnostics, MissingItemsOfAModuleWithALongPathKeepNoMessageEach) {
    std::string path = "seg0";
    for (std::size_t index = 1; index < 200; ++index) {
        path += std::format(".seg{}", index);
    }
    for (const std::size_t items : {1U, 50U, 300U}) {
        expect_missing_items(path, items);
    }
}
