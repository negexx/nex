// The conformance corpus as native code (NAT-AGREE): corpus_list.hpp has every program that the
// checker accepts, the listed ones are built and run in both profiles against the interpreter, and
// the number of all cases that must agree is pinned.
#include "accepted_programs.hpp"
#include "analysis/ownership/ownership.hpp"
#include "frontend/diagnostic_list.hpp"
#include "ir/ir.hpp"
#include "llvm/native.hpp"
#include "lower_fixture.hpp"
#include "names/package.hpp"
#include "names_fixture.hpp"
#include "native/agree_cases.hpp"
#include "native/corpus_list.hpp"
#include "native/harness.hpp"
#include "repo_root.hpp"
#include "support/diagnostic.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nex::native {
namespace {

namespace fs = std::filesystem;

using corpus::kPrograms;
using corpus::Listed;
using lower_fixture::Made;

// ----- The programs that the checker accepts -----

// The case, and for one of two revisions the revision too: "pass/a.nex" or "pass/b/rev1".
[[nodiscard]] std::string id_of(const accepted_programs::Program& program) {
    const names_fixture::Checked& checked = program.typed.checked;
    const std::string_view path =
        checked.map.path(checked.package.modules.front().tree.file()).value_or("");
    const fs::path folder = nex_test::repo_root() / "tests" / "conformance" / program.name;
    const std::string first = fs::path{path}.lexically_relative(folder).begin()->string();
    return first == "rev1" || first == "rev2" ? std::format("{}/{}", program.name, first)
                                              : program.name;
}

// Lowered as nex build does it.
[[nodiscard]] Made made_of(const names_fixture::Checked& checked) {
    std::vector<names_fixture::Module> modules;
    modules.reserve(checked.package.modules.size());
    for (const names::ParsedModule& module : checked.package.modules) {
        modules.push_back({.path = module.path,
                           .text = std::string{checked.map.text(module.tree.file()).value_or("")}});
    }
    return lower_fixture::made(std::move(modules), {.for_build = true});
}

// Calls it with the id and the lowered package of each program of the corpus, in pass/ and in
// fail/, on which every stage of nex check is silent.
template <class Visit> void for_each_accepted(const Visit& visit) {
    for (const accepted_programs::Program& program : accepted_programs::corpus()) {
        const auto& [checked, analysis] = program.typed;
        const auto found = analysis::ownership::check(
            checked.map, checked.package, checked.resolution, analysis, kNoDiagnosticLimit);
        ASSERT_TRUE(found) << found.error();
        if (found->empty()) {
            const std::string id = id_of(program);
            SCOPED_TRACE(id);
            visit(id, made_of(checked));
        }
    }
}

// ----- The list against the corpus -----

struct Found {
    std::string program;
    std::string first;  // as Listed::first
};

// nex build reports what is not lowered, and looks for what is not supported only without that.
[[nodiscard]] std::string first_diagnostic(const Made& made) {
    std::vector<Diagnostic> all = made.lowered.diagnostics;
    if (all.empty()) {
        all = unsupported(made.lowered.module);
    }
    return all.empty() ? std::string{} : std::string{all.front().code.text()};
}

// What is wrong with a list of programs. None: each program that was found is there once, with its
// first diagnostic, and nothing else is.
[[nodiscard]] Strings faults_of(std::span<const Listed> list, const std::vector<Found>& found) {
    Strings faults;
    for (const auto& [program, first] : found) {
        const auto times = std::ranges::count(list, program, &Listed::program);
        if (times != 1) {
            faults.push_back(std::format("{} is listed {} times", program, times));
            continue;
        }
        const Listed& entry = *std::ranges::find(list, program, &Listed::program);
        if (entry.first != first) {
            faults.push_back(std::format("{} gives '{}' first, and is listed with '{}'", program,
                                         first, entry.first));
        }
    }
    for (const Listed& entry : list) {
        if (!std::ranges::contains(found, entry.program, &Found::program)) {
            faults.push_back(std::format("{} is no program that is accepted", entry.program));
        }
    }
    return faults;
}

[[nodiscard]] std::vector<Found> found_programs() {
    std::vector<Found> found;
    for_each_accepted([&found](const std::string& id, const Made& made) {
        found.push_back({.program = id, .first = first_diagnostic(made)});
    });
    return found;
}

TEST(NativeCorpus, EveryAcceptedProgramIsListedOnce) {
    const std::vector<Found> found = found_programs();
    EXPECT_GE(found.size(), accepted_programs::pass_packages());
    EXPECT_EQ(faults_of(kPrograms, found), Strings{});
}

// ----- The programs that are built -----

// Every function of the program is entered by a run, or the entry says why there is none.
void expect_every_function_runs(const ir::Module& module, const Listed& entry,
                                std::span<const Case> runs) {
    EXPECT_EQ(module.functions.empty(), !entry.why_no_run.empty());
    EXPECT_EQ(module.functions.empty(), entry.runs == nullptr);
    for (const ir::Function& function : module.functions) {
        const std::string event = std::format("called {}", function.name);
        EXPECT_TRUE(std::ranges::any_of(
            runs,
            [&event](const Case& of) { return std::ranges::contains(of.expected_events, event); }))
            << "no run enters " << function.name;
    }
}

TEST(NativeCorpus, EveryBuiltProgramAgrees) {
    std::size_t built = 0;
    for_each_accepted([&built](const std::string& id, const Made& made) {
        const auto entry = std::ranges::find(kPrograms, id, &Listed::program);
        // The test before this one reports what is not in the list.
        if (entry == kPrograms.end() || !entry->first.empty()) {
            return;
        }
        ++built;
        const std::vector<Case> runs = entry->runs == nullptr ? std::vector<Case>{} : entry->runs();
        expect_every_function_runs(made.lowered.module, *entry, runs);
        if (!runs.empty()) {
            expect_agreement(made, runs);
            return;
        }
        for (const Profile profile : {Profile::debug, Profile::release}) {
            const auto program = NativeProgram::build(made, profile);
            EXPECT_TRUE(program.has_value()) << program.error();
        }
    });
    EXPECT_EQ(built, std::ranges::count(kPrograms, std::string_view{}, &Listed::first));
}

// ----- The list finds what is wrong -----

constexpr std::array kTwo{corpus::built("pass/a.nex", corpus::for_ranges),
                          corpus::out_of_scope("pass/b/rev1", corpus::kNotLowered)};

TEST(NativeCorpus, AListThatIsRightHasNoFaults) {
    EXPECT_EQ(faults_of(kTwo, {{.program = "pass/a.nex", .first = ""},
                               {.program = "pass/b/rev1", .first = "NX1001"}}),
              Strings{});
}

TEST(NativeCorpus, FindsAProgramThatIsNotListed) {
    EXPECT_EQ(faults_of(kTwo, {{.program = "pass/a.nex", .first = ""},
                               {.program = "pass/b/rev1", .first = "NX1001"},
                               {.program = "pass/b/rev2", .first = "NX1001"}}),
              Strings{"pass/b/rev2 is listed 0 times"});
}

TEST(NativeCorpus, FindsAnEntryOfNoProgram) {
    EXPECT_EQ(faults_of(kTwo, {{.program = "pass/a.nex", .first = ""}}),
              Strings{"pass/b/rev1 is no program that is accepted"});
}

TEST(NativeCorpus, FindsAnEntryThatIsThereTwice) {
    constexpr std::array kTwice{kTwo[0], kTwo[1], kTwo[0]};
    EXPECT_EQ(faults_of(kTwice, {{.program = "pass/a.nex", .first = ""},
                                 {.program = "pass/b/rev1", .first = "NX1001"}}),
              Strings{"pass/a.nex is listed 2 times"});
}

TEST(NativeCorpus, FindsAnotherFirstDiagnostic) {
    EXPECT_EQ(faults_of(kTwo, {{.program = "pass/a.nex", .first = "NX1002"},
                               {.program = "pass/b/rev1", .first = ""}}),
              (Strings{"pass/a.nex gives 'NX1002' first, and is listed with ''",
                       "pass/b/rev1 gives '' first, and is listed with 'NX1001'"}));
}

// ----- The traps of a main -----

TEST(NativeCorpus, EachKindOfTrapEndsAMain) { expect_agreement(cases::main_trap_cases()); }

// ----- The number of cases -----

[[nodiscard]] std::string text_of(std::string_view name) {
    std::ifstream file(nex_test::repo_root() / "tests" / "native" / name, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    EXPECT_FALSE(text.empty()) << name;
    return text;
}

// A change of a number here says that cases were added or taken out on purpose.
TEST(NativeCorpus, TheNumberOfAgreementCasesIsPinned) {
    Strings counted;
    for (const auto& [name, count] : cases::groups()) {
        counted.push_back(std::format("{} {}", name, count));
    }
    EXPECT_EQ(counted, (Strings{"signed_cases 160",
                                "unsigned_cases 90",
                                "value_cases 12",
                                "call_cases 10",
                                "decoder_cases 4",
                                "first_byte_cases 256",
                                "struct_cases 7",
                                "array_cases 7",
                                "view_cases 15",
                                "more_view_cases 5",
                                "enum_cases 14",
                                "result_cases 11",
                                "get_cases 7",
                                "cut_cases 169",
                                "text_cases 12",
                                "constant_cases 15",
                                "nothing_cases 3",
                                "many_cases 4",
                                "binding_programs 12",
                                "move_programs 18",
                                "temporary_programs 20",
                                "handler_programs 8",
                                "store_programs 8",
                                "part_store_programs 9",
                                "temporary_store_program 4",
                                "error_programs 11",
                                "part_programs 15",
                                "wide_tag_program 2",
                                "held_programs 4",
                                "main_trap_cases 5"}));
    std::size_t in_corpus = 0;
    for (const Listed& entry : kPrograms) {
        in_corpus += entry.runs == nullptr ? 0 : entry.runs().size();
    }
    EXPECT_EQ(in_corpus, 70U);
}

// A list of cases that no test runs, or that is not counted, would leave the number as it is. So
// each function of agree_cases.hpp that gives cases is in groups() and in a test, and no test of
// them is switched off.
TEST(NativeCorpus, EveryGroupOfCasesIsCountedAndRun) {
    const std::string source = text_of("agree_cases.hpp");
    const std::string tests = text_of("agree_test.cpp") + text_of("corpus_test.cpp");
    const std::regex gives{
        R"re(inline (?:std::vector<Case>|std::vector<FileProgram>|FileProgram) (\w+)\()re"};
    Strings declared;
    for (std::sregex_iterator at{source.begin(), source.end(), gives}, end; at != end; ++at) {
        const std::string name = (*at)[1];
        // It makes the cases of any program.
        if (name != "file_cases") {
            declared.push_back(name);
        }
    }
    Strings counted;
    std::ranges::transform(cases::groups(), std::back_inserter(counted), &cases::Group::name);
    EXPECT_EQ(counted, declared);
    for (const std::string& name : declared) {
        EXPECT_TRUE(tests.contains(std::format("cases::{}(", name))) << "no test runs " << name;
    }
    // Without the name whole, as this file is read too.
    for (const std::string& off :
         {std::format("DISABLED{}", '_'), std::format("GTEST{}SKIP", '_')}) {
        EXPECT_FALSE(tests.contains(off)) << off;
    }
}

}  // namespace
}  // namespace nex::native
