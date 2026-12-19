#include "corpus_lint.hpp"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <iostream>
#include <istream>
#include <print>
#include <random>
#include <source_location>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

namespace fs = std::filesystem;

// A new directory under the system temporary directory, removed with its contents when the
// object goes away. Tests build their scratch corpora here, so the fixtures stay read-only.
class TempDir {
public:
    TempDir() : path_(fs::temp_directory_path() / unique_name()) {
        if (!fs::create_directory(path_)) {
            throw std::runtime_error(std::format("cannot create {}", path_.string()));
        }
    }

    TempDir(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    ~TempDir() {
        try {
            fs::remove_all(path_);
        } catch (const std::exception&) {
            try {
                std::println(std::cerr, "corpus_lint_test: could not remove a temporary directory");
            } catch (const std::exception&) {
                // There is no fallback if reporting also fails during stack unwinding.
                return;
            }
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    [[nodiscard]] static std::string unique_name() {
        std::random_device random;
        const unsigned high = random();
        const unsigned low = random();
        return std::format("corpus_lint_test_{:08x}{:08x}", high, low);
    }

    fs::path path_;
};

constexpr std::string_view kOkProgram = "//! expect: ok\n//! covers: a\nfn ok() {}\n";

void write_file(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    std::print(out, "{}", text);
    if (!out) {
        throw std::runtime_error(std::format("cannot write {}", path.string()));
    }
}

// Counts failed checks and prints each one to stderr.
class Suite {
public:
    void require(bool condition, std::string_view what) {
        if (!condition) {
            ++failures_;
            std::println(std::cerr, "FAIL: {}", what);
        }
    }

    // Compare problem locations and IDs in order, leaving the full messages for targeted checks.
    std::string check_problems(std::string_view name, const fs::path& conformance,
                               const fs::path& registry,
                               std::initializer_list<std::string_view> want) {
        std::ostringstream out;
        const int code = corpus_lint::corpus_lint_run(conformance, registry, out);
        require(code == 1, std::format("{}: exit code {}, want 1", name, code));
        std::string_view remaining = out.view();
        for (const std::string_view expected : want) {
            const std::size_t end = remaining.find('\n');
            const std::string_view line = remaining.substr(0, end);
            require(line.starts_with(expected),
                    std::format("{}: got '{}', want '{}'", name, line, expected));
            if (end == std::string_view::npos) {
                break;
            }
            remaining.remove_prefix(end + 1);
        }
        require(remaining == std::format("corpus_lint: {} problem(s)\n", want.size()),
                std::format("{}: unexpected ending '{}'", name, remaining));
        return std::move(out).str();
    }

    // Checks that corpus_lint_run throws std::runtime_error with exactly this message and has
    // printed nothing by then.
    void check_throws(std::string_view name, const fs::path& conformance, const fs::path& registry,
                      std::string_view want_message) {
        std::ostringstream out;
        try {
            const int code = corpus_lint::corpus_lint_run(conformance, registry, out);
            require(false, std::format("{}: returned {}, want an exception", name, code));
        } catch (const std::runtime_error& error) {
            require(error.what() == want_message,
                    std::format("{}: message '{}', want '{}'", name, error.what(), want_message));
            require(out.view().empty(), std::format("{}: output before the exception", name));
        }
    }

    // Runs the command line with these arguments (the program name left out) and checks the exit
    // code and the exact text on both output streams.
    void check_cli(std::string_view name, std::initializer_list<std::string_view> arguments,
                   int want_code, std::string_view want_out, std::string_view want_err) {
        std::ostringstream out;
        std::ostringstream err;
        const int code = corpus_lint::run_cli(std::span(arguments), out, err);
        require(code == want_code, std::format("{}: exit code {}, want {}", name, code, want_code));
        require(out.view() == want_out, std::format("{}: stdout '{}'", name, out.view()));
        require(err.view() == want_err, std::format("{}: stderr '{}'", name, err.view()));
    }

    // Checks that read_exact throws std::runtime_error "cannot read <path>" for this stream.
    void check_read_fails(std::string_view name, std::istream& in, std::size_t size,
                          const fs::path& path) {
        try {
            const std::string text = corpus_lint::read_exact(in, size, path);
            require(false, std::format("{}: returned '{}', want an exception", name, text));
        } catch (const std::runtime_error& error) {
            const std::string want = std::format("cannot read {}", corpus_lint::generic_utf8(path));
            require(error.what() == want,
                    std::format("{}: message '{}', want '{}'", name, error.what(), want));
        }
    }

    [[nodiscard]] constexpr int failures() const noexcept { return failures_; }

private:
    int failures_ = 0;
};

void check_header_edges(Suite& suite, const fs::path& root) {
    const fs::path registry = root / "registry.md";
    write_file(registry, "| NX1234 |\n| NX123 | ignored\n| NX12345 | ignored\n| NX1234| ignored\n"
                         "| NX1234 | duplicate\n| NX1234 | again\n| NX0000 |\n");
    write_file(root / "coverage.txt", " # comment\n\nmissing-description\n\ta\tBase \n");
    write_file(root / "pass" / "tabs.nex",
               "//! expect:\tok \t\n//! covers: , a, , a,\n//! runs: slice\t  01\n");
    write_file(root / "fail" / "case" / "src" / "a.nex",
               "//! expect: NX0000 src/a:b.nex:1\n//! covers: a\n");
    write_file(root / "fail" / "overflow.nex",
               "//! expect: NX1234\t line  9999999999999999999999999\n//! covers: a\n");
    write_file(root / "fail" / "repeat.nex",
               "//! expect: NX9999 line 0\n//! expect: ok\n//! expect: ok\n"
               "//! covers: a\n//! runs: slice 1\n//! runs: slice 2\n");
    const std::string path = registry.generic_string();
    suite.check_cli(
        "header and registry boundaries", {root.string(), registry.string()}, 1,
        std::format(
            "{}:5: [registry] duplicate row for NX1234, first at line 1\n"
            "{}:6: [registry] duplicate row for NX1234, first at line 1\n"
            "coverage.txt:3: [bad-layout] a manifest line is <id> <description>, with a valid id\n"
            "pass/tabs.nex:2: [bad-header] covers has an empty id\n"
            "pass/tabs.nex:2: [bad-header] covers has an empty id\n"
            "pass/tabs.nex:2: [bad-header] covers has an empty id\n"
            "fail/case/src/a.nex:1: [bad-path] src/a:b.nex is not a .nex file of this case\n"
            "fail/overflow.nex:1: [line-out-of-range] line 1000000000000000 is outside 1 to 2 in fail/overflow.nex\n"
            "fail/repeat.nex:2: [bad-header] expect: is given more than once\n"
            "fail/repeat.nex:3: [bad-header] expect: is given more than once\n"
            "fail/repeat.nex:1: [unregistered-code] NX9999 is not in the registry\n"
            "fail/repeat.nex:1: [line-out-of-range] line 0 is outside 1 to 6 in fail/repeat.nex\n"
            "fail/repeat.nex:6: [bad-header] runs: is given more than once\n"
            "fail/repeat.nex:5: [bad-runs] runs: is allowed only in pass/\n"
            "corpus_lint: 14 problem(s)\n",
            path, path),
        "");
    for (const std::string_view value :
         {"", "ok extra", "NX1234 line 1 extra", "NX1234 file:1 extra", "NX1234 :1", "NX1234 file:",
          "NX1234 file", "NX1234 line -1", "NX123 line 1", "NX12345 line 1", "NX12x4 line 1"}) {
        suite.require(!corpus_lint::parse_expect(value), std::format("invalid expect '{}'", value));
    }
    for (const std::string_view value : {"", "slice", "slice 1 extra", "other 1", "slice -1"}) {
        suite.require(!corpus_lint::parse_slice(value), std::format("invalid runs '{}'", value));
    }
}

void check_clean_fixtures(Suite& suite, const fs::path& fixtures) {
    const std::string registry = (fixtures / "registry.md").string();
    const auto check = [&](std::string_view name, std::string_view expected) {
        suite.check_cli(name, {(fixtures / name).string(), registry}, 0, expected, "");
    };
    check("clean", "covered pass.basic: 1 program(s)\n"
                   "covered pass.rev: 2 program(s)\n"
                   "covered fail.line: 1 program(s)\n"
                   "covered fail.multi: 1 program(s)\n"
                   "covered fail.last-line: 1 program(s)\n"
                   "corpus_lint: ok (2 pass, 3 fail, 5 manifest entries)\n");
    check("crlf", "covered pass.ok: 1 program(s)\n"
                  "covered fail.multi: 1 program(s)\n"
                  "corpus_lint: ok (1 pass, 1 fail, 2 manifest entries)\n");
    check("header-order", "covered a: 4 program(s)\n"
                          "corpus_lint: ok (3 pass, 1 fail, 1 manifest entries)\n");
    check("name-chars", "covered a: 3 program(s)\n"
                        "corpus_lint: ok (2 pass, 1 fail, 1 manifest entries)\n");
    constexpr std::string_view kTwoPrograms =
        "covered a: 2 program(s)\n"
        "corpus_lint: ok (1 pass, 1 fail, 1 manifest entries)\n";
    check("covers-dup", kTwoPrograms);
    check("path-only", kTwoPrograms);
    suite.check_cli("bom", {(fixtures / "bom").string(), (fixtures / "registry-bom.md").string()},
                    0, kTwoPrograms, "");
}

void check_failing_fixtures(Suite& suite, const fs::path& fixtures) {
    const auto check = [&](std::string_view name,
                           std::initializer_list<std::string_view> problems) {
        suite.check_problems(name, fixtures / name, fixtures / "registry.md", problems);
    };
    check("crlf-range", {"fail/last.nex:1: [line-out-of-range]"});
    check("bad-layout", {"coverage.txt:2: [bad-layout]", "pass/stray.txt:1: [bad-layout]"});
    check("missing-pass", {"pass:1: [bad-layout]"});
    check("missing-fail", {"fail:1: [bad-layout]"});
    check("missing-coverage", {"coverage.txt:1: [bad-layout]", "pass/ok.nex:2: [unknown-cover]",
                               "fail/ok.nex:2: [unknown-cover]"});
    // A directory named coverage.txt is not a missing manifest, so the message must say so.
    const std::string directory_manifest = suite.check_problems(
        "manifest-is-directory", fixtures / "manifest-is-directory", fixtures / "registry.md",
        {"coverage.txt:1: [bad-layout]", "pass/ok.nex:2: [unknown-cover]",
         "fail/ok.nex:2: [unknown-cover]"});
    suite.require(directory_manifest.contains("coverage.txt is not a regular file"),
                  "manifest-is-directory: the message says coverage.txt is not a regular file");
    suite.require(!directory_manifest.contains("is missing"),
                  "manifest-is-directory: the message does not say coverage.txt is missing");
    check("bad-header", {"pass/bad.nex:3: [bad-header]"});
    check("bad-header-forms",
          {"pass/colon.nex:3: [bad-header]", "pass/empty-covers.nex:2: [bad-header]",
           "pass/repeat.nex:2: [bad-header]", "pass/runs2.nex:4: [bad-header]"});
    check("late-header", {"pass/late.nex:4: [late-header]"});
    check("late-header-cross", {"pass/multi/src/b.nex:1: [late-header]"});
    // A problem in the header file comes before the late headers of the files after it.
    check("order-cross-file",
          {"fail/dir/src/a.nex:1: [bad-expect]", "fail/dir/src/b.nex:1: [late-header]",
           "fail/dir/src/c.nex:2: [late-header]"});
    check("missing-expect", {"pass/missing.nex:1: [missing-expect]"});
    check("missing-covers", {"pass/missing.nex:1: [missing-covers]"});
    check("bad-expect", {"fail/bad.nex:1: [bad-expect]"});
    // The CR is not a line ending without its LF, so the value is "ok" plus a CR, not ok.
    check("header-lone-cr", {"pass/cr.nex:2: [bad-expect]"});
    check("bad-expect-forms",
          {"fail/dir/src/a.nex:1: [bad-expect]", "fail/path.nex:1: [bad-expect]"});
    // Only NX0306 has no line, and it has no other form.
    check("path-only-forms",
          {"fail/another_code/src/a.nex:1: [bad-expect]",
           "fail/missing_file/src/a.nex:1: [bad-path]", "fail/single.nex:1: [bad-expect]",
           "fail/single_path.nex:1: [bad-expect]", "fail/with_a_line/src/a.nex:1: [bad-expect]"});
    check("bad-runs", {"pass/runs.nex:3: [bad-runs]"});
    check("bad-runs-forms", {"pass/nonnum.nex:3: [bad-runs]", "fail/runs.nex:3: [bad-runs]"});
    check("pass-not-ok", {"pass/diag.nex:1: [pass-not-ok]"});
    check("fail-needs-code", {"fail/plain.nex:1: [fail-needs-code]"});
    check("unregistered-code", {"fail/code.nex:1: [unregistered-code]"});
    check("bad-path", {"fail/multi/src/a.nex:1: [bad-path]"});
    check("line-out-of-range", {"fail/line.nex:1: [line-out-of-range]"});
    check("unknown-cover", {"pass/cover.nex:2: [unknown-cover]"});
    check("duplicate-id", {"coverage.txt:2: [duplicate-id]"});
    check("uncovered-entry", {"coverage.txt:2: [uncovered-entry]"});
    // A program with another header problem still counts toward coverage, so
    // "b" and "c" are not reported as uncovered.
    check("coverage-despite-header",
          {"pass/bad.nex:3: [bad-header]", "fail/bad.nex:1: [bad-expect]"});
    const fs::path duplicate = fixtures / "registry-duplicate.md";
    suite.check_problems("registry", fixtures / "clean", duplicate,
                         {std::format("{}:7: [registry]", duplicate.generic_string())});
}

void check_layout(Suite& suite, const fs::path& fixtures, const fs::path& scratch) {
    const fs::path registry = fixtures / "registry.md";
    // Git cannot store an empty case directory.
    const fs::path layout_cases = scratch / "layout-cases";
    fs::copy(fixtures / "layout-cases", layout_cases, fs::copy_options::recursive);
    fs::create_directories(layout_cases / "pass" / "empty");
    suite.check_problems("layout-cases", layout_cases, registry,
                         {"pass/empty:1: [bad-layout]", "pass/mixed:1: [bad-layout]",
                          "pass/rev1only:1: [bad-layout]", "pass/txt/src/Todo.md:1: [bad-layout]",
                          "pass/txt/src/notes.txt:1: [bad-layout]"});

    // These names may not survive a checkout on every platform.
    const fs::path bad_names = scratch / "bad-names";
    write_file(bad_names / "coverage.txt", "a Base\n");
    fs::create_directories(bad_names / "fail");
    for (const fs::path& name : {fs::path("ok.nex"), fs::path("a+b.nex"), fs::path("my file.nex"),
                                 fs::path(u8"café.nex"), fs::path(u8"日本語.nex")}) {
        write_file(bad_names / "pass" / name, kOkProgram);
    }
    write_file(bad_names / "pass" / "case" / "src" / "ok.nex", kOkProgram);
    write_file(bad_names / "pass" / "case" / "src" / "my file.nex", kOkProgram);
    write_file(bad_names / "pass" / "case" / "src" / "sub dir" / "a.nex", kOkProgram);
    write_file(bad_names / "pass" / "spaced dir" / "src" / "a.nex", kOkProgram);
    const std::string names_problems = suite.check_problems(
        "bad-names", bad_names, registry,
        {"pass/a+b.nex:1: [bad-layout]", "pass/café.nex:1: [bad-layout]",
         "pass/case/src/my file.nex:1: [bad-layout]", "pass/case/src/sub dir:1: [bad-layout]",
         "pass/my file.nex:1: [bad-layout]", "pass/spaced dir:1: [bad-layout]",
         "pass/日本語.nex:1: [bad-layout]"});
    for (const std::string_view name :
         {"a+b.nex", "café.nex", "my file.nex", "sub dir", "日本語.nex"}) {
        suite.require(names_problems.contains(std::format("the name '{}' may use only", name)),
                      std::format("bad-names: the message names '{}'", name));
    }

    // A symbolic link directly in pass/ or fail/ is bad-layout, as one inside a case directory
    // is. Making a link can need a privilege (Windows) or be unimplemented (MinGW), so the test
    // says when it skips this check.
    const fs::path linked = scratch / "linked";
    fs::copy(fixtures / "clean", linked, fs::copy_options::recursive);
    std::error_code link_error;
    fs::create_symlink("basic.nex", linked / "pass" / "link.nex", link_error);
    if (!link_error) {
        fs::create_directory_symlink("multi", linked / "fail" / "multi-link", link_error);
    }
    if (link_error) {
        std::println("corpus_lint_test: skipped the symbolic link check: {}", link_error.message());
    } else {
        suite.check_problems("symlinks", linked, registry,
                             {"pass/link.nex:1: [bad-layout]", "fail/multi-link:1: [bad-layout]"});
    }
}

void check_reads(Suite& suite) {
    // A read that fails can look like the end of the file (the MSVC library returns nothing,
    // with no error flag), so an input shorter than its size is unreadable.
    const fs::path input = "input.nex";
    std::istringstream whole("abc");
    suite.require(corpus_lint::read_exact(whole, 3, input) == "abc", "read_exact: all bytes");
    std::istringstream nothing;
    suite.require(corpus_lint::read_exact(nothing, 0, input).empty(), "read_exact: empty input");
    std::istringstream truncated("ab");
    suite.check_read_fails("read_exact truncated", truncated, 3, input);
    std::istringstream silent;
    suite.check_read_fails("read_exact nothing read", silent, 1, input);
    std::istringstream broken("abc");
    broken.setstate(std::ios::badbit);
    suite.check_read_fails("read_exact bad stream", broken, 3, input);
}

void check_cli_errors(Suite& suite, const fs::path& fixtures, const fs::path& missing) {
    const fs::path registry = fixtures / "registry.md";
    const fs::path clean = fixtures / "clean";
    suite.check_throws("missing conformance directory", missing, registry,
                       std::format("not a directory: {}", corpus_lint::generic_utf8(missing)));
    suite.check_throws("missing registry", clean, missing,
                       std::format("cannot read {}", corpus_lint::generic_utf8(missing)));
    suite.check_throws("directory as registry", clean, clean,
                       std::format("cannot read {}", corpus_lint::generic_utf8(clean)));

    constexpr std::string_view kUsage = "usage: corpus_lint <conformance-dir> <registry>\n";
    const std::string clean_path = clean.string();
    const std::string registry_path = registry.string();
    const std::string missing_path = missing.string();
    suite.check_cli("cli no arguments", {}, 1, "", kUsage);
    suite.check_cli("cli one argument", {clean_path}, 1, "", kUsage);
    suite.check_cli("cli three arguments", {clean_path, registry_path, registry_path}, 1, "",
                    kUsage);
    suite.check_cli(
        "cli missing conformance directory", {missing_path, registry_path}, 1, "",
        std::format("corpus_lint: not a directory: {}\n", corpus_lint::generic_utf8(missing)));
    suite.check_cli(
        "cli missing registry", {clean_path, missing_path}, 1, "",
        std::format("corpus_lint: cannot read {}\n", corpus_lint::generic_utf8(missing)));
    suite.check_cli("cli problems", {(fixtures / "uncovered-entry").string(), registry_path}, 1,
                    "coverage.txt:2: [uncovered-entry] no program covers b\n"
                    "corpus_lint: 1 problem(s)\n",
                    "");
}

[[nodiscard]] int run_tests() {
    const fs::path fixtures =
        fs::path(std::source_location::current().file_name()).parent_path() / "fixtures";
    if (!fs::is_directory(fixtures)) {
        std::println(std::cerr, "fixtures not found: {} (run from the repository root)",
                     fixtures.string());
        return 1;
    }
    Suite suite;
    const TempDir scratch;
    check_clean_fixtures(suite, fixtures);
    check_failing_fixtures(suite, fixtures);
    check_header_edges(suite, scratch.path() / "edges");
    check_layout(suite, fixtures, scratch.path());
    check_reads(suite);
    check_cli_errors(suite, fixtures, scratch.path() / "no-such-entry");

    if (suite.failures() == 0) {
        std::println("corpus_lint_test: all checks passed");
        return 0;
    }
    std::println(std::cerr, "corpus_lint_test: {} check(s) failed", suite.failures());
    return 1;
}

}  // namespace

int main() {
    try {
        return run_tests();
    } catch (const std::exception& error) {
        std::println(std::cerr, "corpus_lint_test: {}", error.what());
        return 1;
    }
}
