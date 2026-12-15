// The conformance corpus, parsed in process (slice 3, step 9). The test walks
// tests/conformance/pass and fail as docs/contracts/conformance-corpus.md lays them out: a case is
// a `.nex` file or a directory of them, and the header file of a case is its first `.nex` file in
// byte order of the path below the case. Its `//! expect:` line says what the case gives. Every
// file of every case is parsed (through parse_checked, so each tree is validated and each parse is
// repeated), and:
//   - a pass/ file gives no diagnostic;
//   - a fail/ case that expects a code other than NX0101 to NX0103 is a semantic program, and the
//     parser is silent on all of its files;
//   - a fail/ case that expects NX0101 to NX0103 is a syntax program: its named file gives exactly
//     one diagnostic, with that code, on that line, and its other files give none.
// The corpus has 106 cases in 121 files.
#include "file_text.hpp"
#include "frontend/syntax_codes.hpp"
#include "parse_fixture.hpp"
#include "program_rows.hpp"
#include "support/diagnostic.hpp"
#include "support/source_map.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;

// ----- Reading the corpus -----

struct CorpusFile {
    std::string path;  // below the case directory with `/`, or the file name of a single-file case
    std::string text;
};

// What the header of a case expects.
struct Expectation {
    bool ok = false;
    std::uint16_t code = 0;  // the number of the code, 0 for none
    std::string path;        // the file that the diagnostic is on; empty for a single-file case
    std::size_t line = 0;
};

struct CorpusCase {
    std::string id;  // pass/<name> or fail/<name>
    bool pass = false;
    std::vector<CorpusFile> files;  // in byte order of the path: the first is the header file
    Expectation expectation;
    // What went wrong in reading the case: a file that cannot be read, an entry that is no case.
    // The tests report each, so that a corpus that is not read in full cannot pass.
    std::vector<std::string> load_problems;
};

[[nodiscard]] std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t begin = 0;
    while (begin < text.size()) {
        std::size_t end = text.find('\n', begin);
        end = end == std::string_view::npos ? text.size() : end;
        std::string_view line = text.substr(begin, end - begin);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        begin = end + 1;
    }
    return lines;
}

[[nodiscard]] std::vector<std::string_view> words_of(std::string_view text) {
    std::vector<std::string_view> words;
    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::size_t end = std::min(text.find(' ', begin), text.size());
        if (end > begin) {
            words.push_back(text.substr(begin, end - begin));
        }
        begin = end + 1;
    }
    return words;
}

[[nodiscard]] std::optional<std::size_t> number_of(std::string_view text) {
    std::size_t value = 0;
    if (text.empty()) {
        return std::nullopt;
    }
    for (const char digit : text) {
        if (digit < '0' || digit > '9') {
            return std::nullopt;
        }
        value = (value * 10U) + static_cast<std::size_t>(digit - '0');
    }
    return value;
}

// `ok`, `NXnnnn line N` (a single file) or `NXnnnn <path>:N` (a directory case).
[[nodiscard]] std::optional<Expectation> parse_expectation(std::string_view value) {
    const std::vector<std::string_view> words = words_of(value);
    if (words.size() == 1 && words.front() == "ok") {
        return Expectation{.ok = true, .code = 0, .path = "", .line = 0};
    }
    if (words.size() == 3 && words[1] == "line") {
        const auto code = nex::DiagnosticCode::parse(words[0]);
        const auto line = number_of(words[2]);
        if (code && line) {
            return Expectation{.ok = false, .code = code->number(), .path = "", .line = *line};
        }
    }
    if (words.size() == 2) {
        const std::size_t colon = words[1].rfind(':');
        const auto code = nex::DiagnosticCode::parse(words[0]);
        if (colon != std::string_view::npos && code) {
            const auto line = number_of(words[1].substr(colon + 1));
            if (line) {
                return Expectation{.ok = false,
                                   .code = code->number(),
                                   .path = std::string{words[1].substr(0, colon)},
                                   .line = *line};
            }
        }
    }
    return std::nullopt;
}

// The expectation of the header: the value of the `//! expect:` line in the run of `//! ` lines at
// the start of the header file. A byte order mark at the start is ignored.
[[nodiscard]] std::optional<Expectation> expectation_of(std::string_view header_text) {
    header_text.remove_prefix(header_text.starts_with("\xEF\xBB\xBF") ? 3U : 0U);
    for (const std::string_view line : lines_of(header_text)) {
        if (!line.starts_with("//! ")) {
            break;
        }
        constexpr std::string_view kKey = "//! expect: ";
        if (line.starts_with(kKey)) {
            return parse_expectation(line.substr(kKey.size()));
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::vector<fs::path> sorted_entries(const fs::path& directory) {
    std::vector<fs::path> entries;
    for (const fs::directory_entry& entry : fs::directory_iterator{directory}) {
        entries.push_back(entry.path());
    }
    std::ranges::sort(entries, {}, [](const fs::path& path) { return path.filename().string(); });
    return entries;
}

// What is wrong with an entry directly in pass/ or fail/, or an empty string: a case is a `.nex`
// file or a directory.
[[nodiscard]] std::string entry_problem(std::string_view id, bool directory,
                                        std::string_view extension) {
    if (directory || extension == ".nex") {
        return "";
    }
    return std::format("{}: an entry of the corpus that is neither a .nex file nor a directory",
                       id);
}

// The files of a case and what went wrong in reading them.
struct EntryFiles {
    std::vector<CorpusFile> files;
    std::vector<std::string> problems;
};

[[nodiscard]] EntryFiles files_of(std::string_view id, const fs::path& entry) {
    EntryFiles found;
    const auto add = [&found, id](const fs::path& file, std::string path) {
        const std::optional<std::string> text = nex_test::read_file_text(file);
        if (!text) {
            found.problems.push_back(
                std::format("{}: {} cannot be read in full", id, file.generic_string()));
        }
        found.files.push_back(CorpusFile{.path = std::move(path), .text = text.value_or("")});
    };
    if (fs::is_directory(entry)) {
        for (const fs::directory_entry& file : fs::recursive_directory_iterator{entry}) {
            if (file.is_regular_file() && file.path().extension() == ".nex") {
                add(file.path(), file.path().lexically_relative(entry).generic_string());
            }
        }
    } else if (entry.extension() == ".nex") {
        add(entry, entry.filename().string());
    }
    std::ranges::sort(found.files, {}, &CorpusFile::path);
    return found;
}

[[nodiscard]] std::vector<CorpusCase> load_corpus() {
    std::vector<CorpusCase> cases;
    const fs::path root = nex_test::repo_root() / "tests" / "conformance";
    for (const std::string_view part : {"pass", "fail"}) {
        for (const fs::path& entry : sorted_entries(root / part)) {
            CorpusCase program;
            program.id = std::string{part} + "/" + entry.filename().string();
            program.pass = part == "pass";
            EntryFiles read = files_of(program.id, entry);
            program.files = std::move(read.files);
            program.load_problems = std::move(read.problems);
            if (const std::string problem =
                    entry_problem(program.id, fs::is_directory(entry), entry.extension().string());
                !problem.empty()) {
                program.load_problems.push_back(problem);
            }
            if (!program.files.empty()) {
                program.expectation =
                    expectation_of(program.files.front().text).value_or(Expectation{});
            }
            cases.push_back(std::move(program));
        }
    }
    return cases;
}

// ----- What the parser must give -----

// A syntax program is a fail/ case that expects NX0101 to NX0103.
[[nodiscard]] bool is_syntax_code(std::uint16_t number) { return number >= 101 && number <= 103; }

[[nodiscard]] bool is_syntax_program(const CorpusCase& program) {
    return !program.pass && is_syntax_code(program.expectation.code);
}

// Whether the file is the one that the header of a syntax program names.
[[nodiscard]] bool is_named_file(const CorpusCase& program, const CorpusFile& file) {
    return is_syntax_program(program) &&
           (program.expectation.path.empty() ? program.files.size() == 1
                                             : program.expectation.path == file.path);
}

// TEMPORARY (step 10): the three NX0101 programs whose lexical error the parser also reports as a
// syntax error at the same offset, NX0101 then NX0102. Recovery of step 10 gives an `error` token
// no syntax diagnostic of its own, and then each of these gives the one NX0101. A program of this
// list that gives one diagnostic fails the test, so that step 10 deletes the list and this
// exception, and every syntax program is exact.
constexpr std::array<std::string_view, 3> kTemporaryDoubles{
    "fail/bad_digit_separator.nex",
    "fail/number_runs_into_letter.nex",
    "fail/unterminated_block_comment.nex",
};

[[nodiscard]] bool is_temporary_double(const CorpusCase& program) {
    return std::ranges::contains(kTemporaryDoubles, program.id);
}

[[nodiscard]] std::uint32_t begin_of(const nex::Diagnostic& diagnostic) {
    const auto* span = std::get_if<nex::Span>(&diagnostic.primary);
    return span == nullptr ? 0U : span->begin;
}

[[nodiscard]] std::string show(const std::vector<nex::Diagnostic>& diagnostics) {
    std::string text;
    for (const nex::Diagnostic& diagnostic : diagnostics) {
        text += std::format(" [{} at {}]", diagnostic.code.text(), begin_of(diagnostic));
    }
    return text;
}

// The problems of the diagnostics of the named file of a syntax program. A listed temporary double
// must give the NX0101 on the line and then NX0102 at the same offset; any other program gives
// exactly one diagnostic, with the code, on the line.
[[nodiscard]] std::vector<std::string>
named_file_problems(const CorpusCase& program, std::string_view text,
                    const std::vector<nex::Diagnostic>& diagnostics) {
    const std::uint16_t code = program.expectation.code;
    const std::string shown = show(diagnostics);
    const std::size_t wanted = is_temporary_double(program) ? 2U : 1U;
    if (diagnostics.size() != wanted) {
        const std::string temporary =
            wanted == 2U ? " (TEMPORARY list: step 10 fixes the parser and must delete the list)"
                         : "";
        return {std::format("{}: {} diagnostics, expected {}{}:{}", program.id, diagnostics.size(),
                            wanted, temporary, shown)};
    }
    std::vector<std::string> problems;
    if (diagnostics.front().code.number() != code) {
        problems.push_back(std::format("{}: the code is {}, expected NX{:04}", program.id,
                                       diagnostics.front().code.text(), code));
    }
    const std::size_t line = nex_test::line_of(text, begin_of(diagnostics.front()));
    if (line != program.expectation.line) {
        problems.push_back(
            std::format("{}: line {}, expected {}", program.id, line, program.expectation.line));
    }
    if (wanted == 2U && (diagnostics[1].code != nex::kUnexpectedToken ||
                         begin_of(diagnostics[1]) != begin_of(diagnostics[0]))) {
        problems.push_back(std::format(
            "{}: the second diagnostic is not NX0102 at the same offset:{}", program.id, shown));
    }
    return problems;
}

// The problems of one file of a case, given the diagnostics the parser gave for it.
[[nodiscard]] std::vector<std::string>
file_problems(const CorpusCase& program, const CorpusFile& file,
              const std::vector<nex::Diagnostic>& diagnostics) {
    if (is_named_file(program, file)) {
        return named_file_problems(program, file.text, diagnostics);
    }
    if (diagnostics.empty()) {
        return {};
    }
    return {std::format("{}/{}: expected no diagnostic, got{}", program.id, file.path,
                        show(diagnostics))};
}

// A syntax program must name one of its files: the path of its header is among its files, and a
// single-file case has no path. Without it no file would be held to the diagnostic.
[[nodiscard]] std::vector<std::string> naming_problems(const CorpusCase& program) {
    if (!is_syntax_program(program) ||
        std::ranges::count_if(program.files, [&program](const CorpusFile& file) {
            return is_named_file(program, file);
        }) == 1) {
        return {};
    }
    return {std::format("{}: the path '{}' of its header is not among its files", program.id,
                        program.expectation.path)};
}

[[nodiscard]] std::vector<std::string> case_problems(const CorpusCase& program) {
    std::vector<std::string> problems = program.load_problems;
    std::ranges::move(naming_problems(program), std::back_inserter(problems));
    for (const CorpusFile& file : program.files) {
        SCOPED_TRACE(program.id + "/" + file.path);
        const nex_test::Parsed parsed = nex_test::parse_checked(file.text);
        for (std::string& problem : file_problems(program, file, parsed.result.diagnostics)) {
            problems.push_back(std::move(problem));
        }
    }
    return problems;
}

[[nodiscard]] std::string joined(const std::vector<std::string>& problems) {
    std::string text;
    for (const std::string& problem : problems) {
        text += problem + "\n";
    }
    return text;
}

// ----- The corpus -----

TEST(Corpus, HasOneHundredSixCasesInOneHundredTwentyOneFiles) {
    const std::vector<CorpusCase> corpus = load_corpus();
    std::size_t files = 0;
    for (const CorpusCase& program : corpus) {
        files += program.files.size();
    }
    EXPECT_EQ(corpus.size(), 106U);
    EXPECT_EQ(files, 121U);
    EXPECT_EQ(std::ranges::count_if(corpus, [](const CorpusCase& c) { return c.pass; }), 37);
    EXPECT_EQ(std::ranges::count_if(corpus, [](const CorpusCase& c) { return !c.pass; }), 69);
}

TEST(Corpus, EveryEntryIsACaseAndEveryFileIsReadInFull) {
    for (const CorpusCase& program : load_corpus()) {
        ASSERT_TRUE(program.load_problems.empty()) << joined(program.load_problems);
    }
}

TEST(Corpus, EveryCaseHasAHeaderFileAndAReadableExpectation) {
    for (const CorpusCase& program : load_corpus()) {
        ASSERT_FALSE(program.files.empty()) << program.id;
        const Expectation& expectation = program.expectation;
        EXPECT_TRUE(expectation.ok || expectation.code != 0) << program.id;
        EXPECT_EQ(expectation.ok, program.pass) << program.id;
    }
}

// How many fail/ programs expect the code, and how many expect a code that is not a syntax code.
[[nodiscard]] std::size_t programs_expecting(const std::vector<CorpusCase>& corpus,
                                             std::uint16_t number) {
    return static_cast<std::size_t>(std::ranges::count_if(corpus, [number](const CorpusCase& c) {
        return is_syntax_program(c) && c.expectation.code == number;
    }));
}

TEST(Corpus, SevenProgramsAreSyntaxProgramsAndEveryOtherOneIsSemantic) {
    const std::vector<CorpusCase> corpus = load_corpus();
    EXPECT_EQ(programs_expecting(corpus, 101), 3U);
    EXPECT_EQ(programs_expecting(corpus, 102), 3U);
    EXPECT_EQ(programs_expecting(corpus, 103), 1U);
    const auto semantic = std::ranges::count_if(
        corpus, [](const CorpusCase& c) { return !c.pass && !is_syntax_program(c); });
    EXPECT_EQ(semantic, 62);
}

TEST(Corpus, TheTemporaryListIsExactlyTheNx0101Programs) {
    std::vector<std::string> found;
    for (const CorpusCase& program : load_corpus()) {
        if (is_syntax_program(program) && program.expectation.code == 101) {
            found.push_back(program.id);
        }
    }
    std::ranges::sort(found);
    std::vector<std::string> listed{kTemporaryDoubles.begin(), kTemporaryDoubles.end()};
    std::ranges::sort(listed);
    EXPECT_EQ(found, listed);
}

TEST(Corpus, EveryProgramGivesWhatItsHeaderExpects) {
    for (const CorpusCase& program : load_corpus()) {
        EXPECT_EQ(joined(case_problems(program)), "") << program.id;
    }
}

// ----- The checker fails when it must -----

[[nodiscard]] nex::Diagnostic diagnostic_at(nex::DiagnosticCode code, std::uint32_t begin) {
    return nex::Diagnostic{.code = code,
                           .severity = nex::Severity::error,
                           .message = "planted",
                           .primary = nex::Span{.file = {}, .begin = begin, .end = begin + 1},
                           .related = {},
                           .help = std::nullopt};
}

[[nodiscard]] CorpusCase syntax_case(std::string id, nex::DiagnosticCode code, std::size_t line) {
    return CorpusCase{.id = std::move(id),
                      .pass = false,
                      .files = {},
                      .expectation =
                          Expectation{.ok = false, .code = code.number(), .path = "", .line = line},
                      .load_problems = {}};
}

constexpr std::string_view kThreeLines = "a\nb\nc\n";

TEST(CorpusChecker, ASyntaxProgramMustGiveItsCodeOnItsLine) {
    const CorpusCase program = syntax_case("fail/x.nex", nex::kUnexpectedToken, 2);
    const CorpusFile file{.path = "x.nex", .text = std::string{kThreeLines}};
    EXPECT_TRUE(
        named_file_problems(program, file.text, {diagnostic_at(nex::kUnexpectedToken, 2)}).empty());
    EXPECT_FALSE(
        named_file_problems(program, file.text, {diagnostic_at(nex::kUnexpectedToken, 4)}).empty());
    EXPECT_FALSE(
        named_file_problems(program, file.text, {diagnostic_at(nex::kExpressionStatement, 2)})
            .empty());
    EXPECT_FALSE(named_file_problems(program, file.text, {}).empty());
}

TEST(CorpusChecker, ASecondDiagnosticOfAnOrdinarySyntaxProgramIsReported) {
    const CorpusCase program = syntax_case("fail/x.nex", nex::kUnexpectedToken, 2);
    const std::vector<std::string> problems = named_file_problems(
        program, kThreeLines,
        {diagnostic_at(nex::kUnexpectedToken, 2), diagnostic_at(nex::kUnexpectedToken, 2)});
    ASSERT_EQ(problems.size(), 1U);
    EXPECT_TRUE(problems.front().contains("2 diagnostics, expected 1"));
}

TEST(CorpusChecker, AListedProgramThatGivesOneDiagnosticFailsLoudly) {
    const CorpusCase program =
        syntax_case("fail/bad_digit_separator.nex", nex::codes::kMalformedToken, 2);
    const std::vector<std::string> problems =
        named_file_problems(program, kThreeLines, {diagnostic_at(nex::codes::kMalformedToken, 2)});
    ASSERT_EQ(problems.size(), 1U);
    EXPECT_TRUE(problems.front().contains("TEMPORARY list: step 10"));
}

TEST(CorpusChecker, AListedProgramGivesTheDoubleAtOneOffset) {
    const CorpusCase program =
        syntax_case("fail/bad_digit_separator.nex", nex::codes::kMalformedToken, 2);
    EXPECT_TRUE(named_file_problems(program, kThreeLines,
                                    {diagnostic_at(nex::codes::kMalformedToken, 2),
                                     diagnostic_at(nex::kUnexpectedToken, 2)})
                    .empty());
    EXPECT_FALSE(named_file_problems(program, kThreeLines,
                                     {diagnostic_at(nex::codes::kMalformedToken, 2),
                                      diagnostic_at(nex::kUnexpectedToken, 4)})
                     .empty());
    EXPECT_FALSE(named_file_problems(program, kThreeLines,
                                     {diagnostic_at(nex::codes::kMalformedToken, 2),
                                      diagnostic_at(nex::kExpressionStatement, 2)})
                     .empty());
}

TEST(CorpusChecker, ADiagnosticOnAFileThatIsNotNamedIsReported) {
    CorpusCase program = syntax_case("fail/dir", nex::kUnexpectedToken, 2);
    program.expectation.path = "src/a.nex";
    const CorpusFile other{.path = "src/b.nex", .text = std::string{kThreeLines}};
    program.files = {other};
    EXPECT_TRUE(file_problems(program, other, {}).empty());
    EXPECT_FALSE(file_problems(program, other, {diagnostic_at(nex::kUnexpectedToken, 2)}).empty());
}

TEST(CorpusChecker, AHeaderPathThatIsNotAmongTheFilesIsReported) {
    CorpusCase program = syntax_case("fail/dir", nex::kUnexpectedToken, 2);
    program.expectation.path = "src/a.nex";
    program.files = {CorpusFile{.path = "src/b.nex", .text = std::string{kThreeLines}}};
    const std::vector<std::string> problems = naming_problems(program);
    ASSERT_EQ(problems.size(), 1U);
    EXPECT_TRUE(problems.front().contains("src/a.nex"));
    EXPECT_FALSE(case_problems(program).empty());
    program.files.push_back(CorpusFile{.path = "src/a.nex", .text = std::string{kThreeLines}});
    EXPECT_TRUE(naming_problems(program).empty());
}

TEST(CorpusChecker, ASingleFileCaseMustHaveOneFileAndNoPath) {
    CorpusCase program = syntax_case("fail/x.nex", nex::kUnexpectedToken, 2);
    EXPECT_FALSE(naming_problems(program).empty());
    program.files = {CorpusFile{.path = "x.nex", .text = std::string{kThreeLines}}};
    EXPECT_TRUE(naming_problems(program).empty());
    program.files.push_back(CorpusFile{.path = "y.nex", .text = std::string{kThreeLines}});
    EXPECT_FALSE(naming_problems(program).empty());
}

TEST(CorpusChecker, AProblemOfLoadingACaseIsReportedWithItsName) {
    CorpusCase program = syntax_case("fail/gone.nex", nex::kUnexpectedToken, 1);
    program.load_problems = {"fail/gone.nex: tests/x cannot be read in full"};
    const std::vector<std::string> problems = case_problems(program);
    ASSERT_FALSE(problems.empty());
    EXPECT_TRUE(problems.front().contains("fail/gone.nex"));
}

TEST(CorpusChecker, AnEntryThatIsNeitherANexFileNorADirectoryIsNamed) {
    EXPECT_EQ(entry_problem("pass/a.nex", false, ".nex"), "");
    EXPECT_EQ(entry_problem("pass/dir", true, ""), "");
    EXPECT_TRUE(entry_problem("pass/notes.md", false, ".md").contains("pass/notes.md"));
    EXPECT_FALSE(entry_problem("fail/x", false, "").empty());
}

TEST(CorpusChecker, AFileThatCannotBeReadGivesNoText) {
    const fs::path missing = nex_test::repo_root() / "tests" / "conformance" / "no_such_file.nex";
    EXPECT_FALSE(nex_test::read_file_text(missing).has_value());
    EXPECT_FALSE(nex_test::read_file_text(nex_test::repo_root()).has_value());
    EXPECT_TRUE(
        nex_test::read_file_text(nex_test::repo_root() / "tests" / "conformance" / "coverage.txt")
            .has_value());
}

TEST(CorpusChecker, TheRepositoryRootIsFoundFromAnyDirectoryBelowIt) {
    const fs::path root = nex_test::repo_root();
    EXPECT_TRUE(
        fs::equivalent(nex_test::root_above(root / "tests" / "conformance" / "pass"), root));
    EXPECT_TRUE(fs::equivalent(nex_test::root_above(root), root));
    EXPECT_TRUE(nex_test::root_above(root.root_path()).empty());
}

TEST(CorpusChecker, ASemanticOrPassProgramMustBeSilent) {
    CorpusCase program = syntax_case("fail/s.nex", nex::DiagnosticCode::code<401>(), 1);
    const CorpusFile file{.path = "s.nex", .text = std::string{kThreeLines}};
    program.files = {file};
    EXPECT_TRUE(file_problems(program, file, {}).empty());
    EXPECT_FALSE(file_problems(program, file, {diagnostic_at(nex::kUnexpectedToken, 1)}).empty());
    program.pass = true;
    EXPECT_FALSE(file_problems(program, file, {diagnostic_at(nex::kUnexpectedToken, 1)}).empty());
}

TEST(CorpusChecker, TheHeaderFormsAreRead) {
    EXPECT_TRUE(parse_expectation("ok").value_or(Expectation{}).ok);
    const Expectation line = parse_expectation("NX0102 line 5").value_or(Expectation{});
    EXPECT_EQ(line.code, 102U);
    EXPECT_EQ(line.line, 5U);
    const Expectation path = parse_expectation("NX0303 src/main.nex:6").value_or(Expectation{});
    EXPECT_EQ(path.code, 303U);
    EXPECT_EQ(path.path, "src/main.nex");
    EXPECT_EQ(path.line, 6U);
    EXPECT_FALSE(parse_expectation("NX0102").has_value());
    EXPECT_FALSE(parse_expectation("NX0102 line x").has_value());
    EXPECT_TRUE(expectation_of("\xEF\xBB\xBF//! expect: ok\r\n//! covers: a\r\n")
                    .value_or(Expectation{})
                    .ok);
    EXPECT_FALSE(expectation_of("fn f() {}\n//! expect: ok\n").has_value());
}

}  // namespace
