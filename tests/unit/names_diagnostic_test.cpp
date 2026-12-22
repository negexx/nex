// What the resolver keeps of the diagnostics that it finds (slice 4 spec, Diagnostics; corrective
// work A3): a missing name is reported once for each module and place, at its first mention in
// source order, so the repeats are not formatted or kept. The first tests bound what is retained,
// and not the time or the memory of the process.
#include "frontend/parser.hpp"
#include "frontend/syntax_codes.hpp"
#include "names/name_codes.hpp"
#include "names/resolution.hpp"
#include "names_diagnostic_work.hpp"
#include "names_fixture.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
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
using Messages = std::vector<std::string>;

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

// The message of every diagnostic, in order.
[[nodiscard]] Messages messages(const Checked& checked) {
    return checked.resolution.diagnostics | std::views::transform(&nex::Diagnostic::message) |
           std::ranges::to<Messages>();
}

// A long type and a member of it that does not exist, mentioned that many times: one candidate is
// kept, and it is the one that a single mention keeps.
void expect_one_candidate(const Retained& one, std::size_t length, std::size_t repeats) {
    SCOPED_TRACE(repeats);
    const Checked checked = check_one(long_receiver(length, repeats));
    const Retained all = retained(checked);
    EXPECT_EQ(all.reports, one.reports);
    EXPECT_EQ(all.message_bytes, one.message_bytes);
    // The one diagnostic is at the first mention, and has the full message.
    EXPECT_EQ(reported(checked), Diagnostics{unresolved("main", 3)});
    EXPECT_EQ(messages(checked),
              Messages{std::format("`{}` has no member `bad`", std::string(length, 'A'))});
    expect_every_use_failed(checked, "bad", repeats);
}

// bad0, bad1, bad2 in turn, so that the mentions of one are apart.
[[nodiscard]] std::string calls_of_three_members(std::string_view type, std::size_t repeats) {
    std::string text = std::format("struct {0} {{ }}\nfn f(x: {0}) {{\n", type);
    for (std::size_t index = 0; index < 3 * repeats; ++index) {
        text += std::format("    x.bad{}()\n", index % 3);
    }
    return text + "}\n";
}

void expect_each_of_three_members(std::string_view type, std::size_t repeats) {
    SCOPED_TRACE(repeats);
    const Checked checked = check_one(calls_of_three_members(type, repeats));
    EXPECT_EQ(retained(checked).reports, 3U);
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("main", 3), unresolved("main", 4), unresolved("main", 5)}));
    EXPECT_EQ(messages(checked), (Messages{std::format("`{}` has no member `bad0`", type),
                                           std::format("`{}` has no member `bad1`", type),
                                           std::format("`{}` has no member `bad2`", type)}));
}

[[nodiscard]] std::string calls_on_two_types(std::string_view first, std::string_view second,
                                             std::size_t repeats) {
    std::string text = std::format("struct {0} {{ }}\nstruct {1} {{ }}\n"
                                   "fn f(a: {0}, b: {1}) {{\n",
                                   first, second);
    for (std::size_t index = 0; index < repeats; ++index) {
        text += "    a.bad()\n    b.bad()\n";
    }
    return text + "}\n";
}

void expect_one_for_each_type(std::string_view first, std::string_view second,
                              std::size_t repeats) {
    SCOPED_TRACE(repeats);
    const Checked checked = check_one(calls_on_two_types(first, second, repeats));
    EXPECT_EQ(retained(checked).reports, 2U);
    EXPECT_EQ(reported(checked), (Diagnostics{unresolved("main", 4), unresolved("main", 5)}));
    EXPECT_EQ(messages(checked), (Messages{std::format("`{}` has no member `bad`", first),
                                           std::format("`{}` has no member `bad`", second)}));
}

// Four members that do not exist, each mentioned fifty times, at lines 3 to 6.
[[nodiscard]] std::string repeated_four_members(std::string_view type) {
    std::string text = std::format("struct {0} {{ }}\nfn f(x: {0}) {{\n", type);
    for (std::size_t repeat = 0; repeat < 50; ++repeat) {
        for (std::size_t index = 0; index < 4; ++index) {
            text += std::format("    x.bad{}()\n", index);
        }
    }
    return text + "}\n";
}

// A limit that keeps every distinct member: four errors and no note.
void expect_all_four(const std::string& text, std::size_t limit) {
    SCOPED_TRACE(limit);
    const Checked checked = check({{.path = "main", .text = text}}, false, limit);
    const auto codes =
        checked.resolution.diagnostics |
        std::views::transform([](const nex::Diagnostic& each) { return each.code.text(); }) |
        std::ranges::to<std::vector>();
    EXPECT_EQ(reported(checked).size(), 4U);
    EXPECT_EQ(codes, std::vector(4, nex::names::kUnresolvedName.text()));
}

// A limit below four: that many errors, then the note that counts the others.
void expect_limited(const std::string& text, std::string_view type, std::size_t limit) {
    SCOPED_TRACE(limit);
    const Checked checked = check({{.path = "main", .text = text}}, false, limit);
    Messages expected;
    for (std::size_t index = 0; index < limit; ++index) {
        expected.push_back(std::format("`{}` has no member `bad{}`", type, index));
    }
    const std::size_t left_out = 4 - limit;
    expected.push_back(left_out == 1
                           ? std::string{"1 further error was not reported"}
                           : std::format("{} further errors were not reported", left_out));
    ASSERT_EQ(messages(checked), expected);
    // The note is at the first error that was left out.
    EXPECT_EQ(reported(checked).back().line, 3 + limit);
}

void expect_one_duplicate_message_each(std::string_view type, std::size_t repeats) {
    SCOPED_TRACE(repeats);
    std::string text = std::format("struct {} {{\n    a: u8,\n", type);
    for (std::size_t index = 0; index < repeats; ++index) {
        text += "    a: u8,\n";
    }
    text += "}\n";
    const Checked checked = check_one(text);
    const Retained all = retained(checked);
    EXPECT_EQ(all.message_bytes, 0U);
    EXPECT_EQ(all.reports, repeats);
    ASSERT_EQ(checked.resolution.diagnostics.size(), repeats);
    EXPECT_EQ(checked.resolution.diagnostics.back().message,
              std::format("`a` is already a member of `{}`", type));
}

[[nodiscard]] std::string import_of_missing_items(std::string_view path, std::size_t items) {
    std::string import = std::format("import {}.{{", path);
    for (std::size_t index = 0; index < items; ++index) {
        import += std::format("{}missing{}", index == 0 ? "" : ", ", index);
    }
    return import + "}\n";
}

void expect_no_message_for_each_item(const std::string& path, std::size_t items) {
    SCOPED_TRACE(items);
    const Checked checked = check({{.path = path, .text = "pub fn present() { }\n"},
                                   {.path = "main", .text = import_of_missing_items(path, items)}},
                                  false, 3);
    const Retained all = retained(checked);
    EXPECT_EQ(all.reports, items);
    EXPECT_EQ(all.message_bytes, 0U);
    // The limit keeps three, and the note counts the others.
    EXPECT_EQ(checked.resolution.diagnostics.size(), items > 3 ? 4U : items);
    EXPECT_EQ(checked.resolution.diagnostics.front().message,
              std::format("module `{}` has no item `missing0`", path));
}

// What a parse of the text reports under the limit.
[[nodiscard]] std::vector<nex::Diagnostic> parser_reports(std::string_view text,
                                                          std::size_t limit) {
    nex::SourceMap map;
    const auto file = map.add("src/main.nex", std::string{text});
    if (file) {
        if (auto parsed = nex::parse(map, *file, limit)) {
            return std::move(parsed->diagnostics);
        }
    }
    ADD_FAILURE() << "the parse gave no result";
    return {};
}

// What a resolution of the text reports under the limit.
[[nodiscard]] std::vector<nex::Diagnostic> resolver_reports(std::string_view text,
                                                            std::size_t limit) {
    Checked checked = check({{.path = "main", .text = std::string{text}}}, false, limit);
    return std::move(checked.resolution.diagnostics);
}

// The NX0105 note with this text, and nothing beside it.
void expect_note(const nex::Diagnostic& note, std::string_view message) {
    EXPECT_EQ(note.code.text(), nex::kErrorsNotReported.text()) << message;
    EXPECT_EQ(note.severity, nex::Severity::note) << message;
    EXPECT_EQ(note.message, message);
    EXPECT_TRUE(note.related.empty()) << message;
    EXPECT_EQ(note.help, std::nullopt) << message;
}

}  // namespace

// ----- One missing member, repeated -----

TEST(NamesDiagnostics, RepeatedMissingMemberOfALongTypeKeepsOneCandidate) {
    constexpr std::size_t kLength = 600;
    const Retained one = retained(check_one(long_receiver(kLength, 1)));
    EXPECT_EQ(one.reports, 1U);
    for (const std::size_t repeats : {2U, 3U, 10U, 100U, 1000U}) {
        expect_one_candidate(one, kLength, repeats);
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

TEST(NamesDiagnostics, DifferentMissingMembersOfOneTypeAreReportedEach) {
    const std::string name(400, 'B');
    for (const std::size_t repeats : {1U, 10U, 200U}) {
        expect_each_of_three_members(name, repeats);
    }
}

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

TEST(NamesDiagnostics, TheLimitAndTheNoteCountDistinctMissingMembersOnly) {
    const std::string name(250, 'C');
    const std::string text = repeated_four_members(name);
    for (const std::size_t limit : {0U, 4U, 5U}) {
        expect_all_four(text, limit);
    }
    for (const std::size_t limit : {1U, 2U, 3U}) {
        expect_limited(text, name, limit);
    }
}

// ----- The stages that the measured state goes through -----

// A cycle and a signature that is rejected: the measured state is the one of the public result, so
// no body is read and its mistake is in neither.
TEST(NamesDiagnostics, ACycleAndARejectedSignatureLeaveTheBodiesUnread) {
    const Checked checked =
        check({{.path = "a", .text = "import b\nfn f(x: Missing) {\n    nope()\n}\n"},
               {.path = "b", .text = "import a\n"}});
    EXPECT_TRUE(checked.resolution.signatures_rejected);
    EXPECT_EQ(reported(checked),
              (Diagnostics{unresolved("a", 2),
                           {.code = nex::names::kImportCycle.text(), .module = "b", .line = 1}}));
    EXPECT_EQ(retained(checked).reports, checked.resolution.diagnostics.size());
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

TEST(NamesDiagnostics, RepeatedDuplicateMembersOfALongTypeKeepNoMessagePerRepeat) {
    const std::string name(400, 'D');
    for (const std::size_t repeats : {1U, 100U}) {
        expect_one_duplicate_message_each(name, repeats);
    }
}

// A module with a long path, and many items of it that do not exist: one message for each item
// would hold the path again and again, so none is formatted before the limit is applied.
TEST(NamesDiagnostics, MissingItemsOfAModuleWithALongPathKeepNoMessageEach) {
    std::string path = "seg0";
    for (std::size_t index = 1; index < 200; ++index) {
        path += std::format(".seg{}", index);
    }
    for (const std::size_t items : {1U, 50U, 300U}) {
        expect_no_message_for_each_item(path, items);
    }
}

// The parser and the resolver each write their own NX0105 note (the front end ships no formatter to
// share), so both are compared with one text.
TEST(NamesDiagnostics, TheNoteOfTheResolverIsTheNoteOfTheParser) {
    // Three errors of each kind: a limit of 2 leaves one out, a limit of 1 leaves two.
    constexpr std::string_view kSyntax{"fn f( { }\nfn g( { }\nfn h( { }\n"};
    constexpr std::string_view kNames{"fn f() {\n    a()\n    b()\n    c()\n}\n"};

    struct Case {
        std::size_t limit{};
        std::string_view message;
    };

    constexpr std::array kCases{
        Case{.limit = 2, .message = "1 further error was not reported"},
        Case{.limit = 1, .message = "2 further errors were not reported"},
    };
    for (const auto& [limit, message] : kCases) {
        for (const std::vector<nex::Diagnostic>& reports :
             {parser_reports(kSyntax, limit), resolver_reports(kNames, limit)}) {
            ASSERT_EQ(reports.size(), limit + 1);
            expect_note(reports.back(), message);
        }
    }
}

// An import cycle is formatted as it is found. Under a low limit the note stands at the first
// diagnostic left out, also when that one was a message already.
TEST(NamesDiagnostics, TheNoteStandsAtTheFirstFormattedDiagnosticLeftOut) {
    const Checked checked = check({{.path = "a", .text = "import b.{x}\n"},
                                   {.path = "b", .text = "import a.{x}\n"},
                                   {.path = "c", .text = "import d.{x}\n"},
                                   {.path = "d", .text = "\nimport c.{x}\n"}},
                                  false, 1);

    const Diagnostics all = reported(checked);
    ASSERT_EQ(all.size(), 2U);
    EXPECT_EQ(all.back(),
              (Reported{.code = nex::kErrorsNotReported.text(), .module = "d", .line = 2}));
}
